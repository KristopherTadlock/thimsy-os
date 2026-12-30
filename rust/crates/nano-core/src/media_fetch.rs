// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What IPTV and Internet Radio fetch, and how they read it (nano/NanoMediaFetch.h): addresses, HLS playlists, station
//! pointers (.pls, .m3u, .asx), and how a station is asked. The requests themselves go through the Http seam, in C++.

use std::fs::File;
use std::io::Read;

use crate::bytes;
use crate::bytes::{find, find_from};
use crate::http_address::{repair, scheme_length};
use crate::scan::{self, find_any, lines, until};

// ---- addresses ----

/// "http://host" of an address; empty for none.
fn scheme_and_host(url: &[u8]) -> &[u8] {
    let Some(scheme) = find(url, b"://") else {
        return &[];
    };
    &url[..find_any(url, b"/?#", scheme + 3).unwrap_or(url.len())]
}

/// The folder an address is in, with its slash.
fn folder(url: &[u8]) -> Vec<u8> {
    let base = until(url, b"?#");
    if base == scheme_and_host(base) {
        return [base, b"/"].concat(); // "http://host": the folder is its root
    }
    let slash = base.iter().rposition(|&c| c == b'/');
    base[..slash.map_or(base.len(), |at| at + 1)].to_vec()
}

/// A possibly relative reference resolved against the address its list came from, and repaired. "." and ".." are left to
/// curl, which takes them out of every address.
pub fn resolve(list: &[u8], reference: &[u8]) -> Vec<u8> {
    let mut reference = reference.to_vec();
    if repair(&mut reference) {
        return reference;
    }
    let scheme = find(&reference, b"://");
    if scheme.is_some_and(|at| find_any(&reference[..at], b"/?#", 0).is_none()) {
        return reference; // rtmp:// ...: refused by the seam
    }
    let base = if reference.starts_with(b"//") {
        let scheme = find(list, b"://").map_or(&b"https"[..], |at| &list[..at]);
        [scheme, b":"].concat()
    } else if reference.starts_with(b"/") {
        scheme_and_host(list).to_vec()
    } else if reference.starts_with(b"?") {
        until(list, b"?#").to_vec()
    } else {
        folder(list)
    };
    [base, reference].concat()
}

/// The ending of the last part of an address's path, in small letters; empty if none.
pub fn ending(url: &[u8]) -> Vec<u8> {
    let path = find(url, b"://").map_or(url, |at| &url[at + 3..]);
    let path = until(path, b"?#");
    let name = &path[path.iter().rposition(|&c| c == b'/').map_or(0, |at| at + 1)..];
    let dot = name.iter().rposition(|&c| c == b'.');
    dot.map_or(Vec::new(), |at| name[at + 1..].to_ascii_lowercase())
}

// ---- lists as text ----

/// The lines without the blanks around them, and without the NULs that some servers pad a list with.
fn text_lines(text: &[u8]) -> impl Iterator<Item = &[u8]> {
    lines(text).map(|line| bytes::trim_end(scan::trim_start(line, b" \t\r"), b" \t\r\0"))
}

/// A list's text behind a byte order mark (a Windows editor's) and blank lines.
fn text_of(list: &[u8]) -> &[u8] {
    scan::trim_start(
        list.strip_prefix(b"\xef\xbb\xbf").unwrap_or(list),
        b" \t\r\n",
    )
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Beginning {
    /// It begins with #EXTM3U (RFC 8216, 4.3.1.1). A page or a media file that only has the word in it does not.
    Playlist,
    Other,
    /// Too little is there to say.
    Unknown,
}
crate::wire_enum!(Beginning { Playlist = 0, Other = 1, Unknown = 2 });

/// What an answer is by the bytes that came of it.
pub fn beginning(head: &[u8]) -> Beginning {
    const TAG: &[u8] = b"#EXTM3U";
    let text = text_of(head);
    if text.starts_with(TAG) {
        Beginning::Playlist
    } else if text.len() >= TAG.len() {
        Beginning::Other
    } else {
        Beginning::Unknown
    }
}

pub fn is_playlist(text: &[u8]) -> bool {
    beginning(text) == Beginning::Playlist
}

/// An HLS playlist, not a plain M3U that names a station's addresses.
pub fn is_hls(text: &[u8]) -> bool {
    is_playlist(text) && find(text, b"\n#EXT-X-").is_some()
}

pub fn is_master(text: &[u8]) -> bool {
    find(text, b"#EXT-X-STREAM-INF").is_some()
}

/// Whether an answer's first bytes are wholly text (a list, a page). Sound has control bytes among them; a Shoutcast head
/// ("ICY 200 OK") is text, but sound follows it.
pub fn is_text(head: &[u8]) -> bool {
    let is_control = |c: &u8| c.is_ascii_control() && !matches!(c, b'\t' | b'\r' | b'\n');
    !head.is_empty() && !head.starts_with(b"ICY ") && !head.iter().any(is_control)
}

/// Whether an answer is a Shoutcast server's refusal ("ICY 401 Service Unavailable": the server is full, or has no
/// source). Its status line comes as body, so curl reports no error for it.
pub fn icy_refuses(head: &[u8]) -> bool {
    let Some((status, rest)) = head
        .strip_prefix(b"ICY ")
        .and_then(|s| s.split_at_checked(3))
    else {
        return false;
    };
    status.iter().all(u8::is_ascii_digit)
        && status[0] >= b'4'
        && !rest.first().is_some_and(u8::is_ascii_digit)
}

/// The addresses of a .pls, .m3u or .asx station pointer, in order: a station with several servers names each, and the
/// first one may be down. Empty when there is none.
pub fn station_pointers(body: &[u8], list: &[u8]) -> Vec<Vec<u8>> {
    let address = |entry: &[u8]| (scheme_length(entry) > 0).then(|| resolve(list, entry));
    let asx: Vec<_> = asx_references(body)
        .iter()
        .filter_map(|entry| address(entry))
        .collect();
    if !asx.is_empty() {
        return asx;
    }
    let entry = |line: &'_ [u8]| address(pls_file(line).unwrap_or(line));
    text_lines(body).filter_map(entry).collect()
}

/// PLS: File<number>=URL.
fn pls_file(line: &[u8]) -> Option<&[u8]> {
    let rest = line.strip_prefix(b"File").or(line.strip_prefix(b"file"))?;
    let digits = rest.iter().take_while(|c| c.is_ascii_digit()).count();
    let value = rest[digits..].strip_prefix(b"=").filter(|_| digits > 0)?;
    Some(scan::trim_start(value, b" \t"))
}

/// ASX: <ref href="URL"/>, any number on a line. The href of another tag (<moreinfo>, <banner>) is the station's web page.
fn asx_references(body: &[u8]) -> Vec<Vec<u8>> {
    let small = body.to_ascii_lowercase();
    let mut out = Vec::new();
    let mut next = find(&small, b"<ref");
    while let Some(tag) = next {
        next = find_from(&small, b"<ref", tag + 4);
        let end = find_from(&small, b">", tag);
        let Some(href) =
            find_from(&small, b"href=", tag + 4).filter(|&href| end.is_none_or(|end| href <= end))
        else {
            continue;
        };
        let Some((&quote @ (b'"' | b'\''), value)) = body[href + 5..].split_first() else {
            continue;
        };
        if let Some(close) = value.iter().position(|&c| c == quote) {
            out.push(without_references(&value[..close]));
        }
    }
    out
}

/// "&amp;" as "&", each once.
fn without_references(text: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    let mut rest = text;
    while let Some(at) = find(rest, b"&amp;") {
        out.extend_from_slice(&rest[..=at]);
        rest = &rest[at + 5..];
    }
    out.extend_from_slice(rest);
    out
}

// ---- HLS ----

/// The value of an attribute on a tag's line (`#EXT-X-...:A=1,B="x,y"`), without its quotes; empty when it is not there. A
/// name is looked for as a whole: AVERAGE-BANDWIDTH is no BANDWIDTH, and what stands inside quotes is no attribute.
pub fn attribute<'a>(line: &'a [u8], name: &[u8]) -> &'a [u8] {
    let mut rest = find(line, b":").map(|at| &line[at + 1..]);
    while let Some(text) = rest {
        let text = scan::trim_start(text, b" ,");
        let Some(equals) = text.iter().position(|&c| c == b'=') else {
            break;
        };
        let (this, value) = (&text[..equals], &text[equals + 1..]);
        let (value, behind) = match value.strip_prefix(b"\"") {
            Some(quoted) => {
                let value = until(quoted, b"\"");
                (value, &quoted[value.len()..])
            }
            None => {
                let value = until(value, b",");
                (value, &text[equals + 1 + value.len()..])
            }
        };
        if this == name {
            return value;
        }
        rest = find(behind, b",").map(|at| &behind[at + 1..]);
    }
    &[]
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Variant {
    /// As written: resolve it against the address the master came from.
    pub uri: Vec<u8>,
    /// Its AUDIO attribute ([`audio_rendition`]); empty when the sound is in it.
    pub audio_group: Vec<u8>,
}
crate::wire_struct!(Variant { uri, audio_group });

/// Whether a variant is sound without a picture: no RESOLUTION, and CODECS names only sound.
fn is_sound_only(stream_inf: &[u8]) -> bool {
    const SOUNDS: [&[u8]; 7] = [
        b"mp4a", b"ac-3", b"ec-3", b"ac-4", b"opus", b"Opus", b"fLaC",
    ];
    let codecs = attribute(stream_inf, b"CODECS");
    if codecs.is_empty() || !attribute(stream_inf, b"RESOLUTION").is_empty() {
        return false;
    }
    let is_sound = |codec: &[u8]| {
        SOUNDS
            .iter()
            .any(|sound| scan::trim_start(codec, b" ").starts_with(sound))
    };
    codecs.split(|&c| c == b',').all(is_sound)
}

const STREAM_INF: &[u8] = b"#EXT-X-STREAM-INF:";

/// A master playlist's lowest-bandwidth variant (the most reliable choice on these devices); without a uri when the text
/// has none. With `picture` (television) a variant with sound only, as Apple's guide has every master carry for bad
/// connections, is taken only when there is no other. A variant without BANDWIDTH is taken only when it comes first (it
/// then counts as 1 bit/s and no later variant replaces it); after a variant with a bandwidth it is never picked.
pub fn lowest_variant(text: &[u8], picture: bool) -> Variant {
    // The best so far: is it only sound, and its bandwidth.
    let mut best: Option<(bool, i64)> = None;
    let mut out = Variant::default();
    let mut lines = text_lines(text).peekable();
    while let Some(line) = lines.next() {
        if !line.starts_with(STREAM_INF) {
            continue;
        }
        // The next line that is neither blank nor a tag is the variant's URI.
        while lines
            .next_if(|l| l.is_empty() || (l.starts_with(b"#") && !l.starts_with(STREAM_INF)))
            .is_some()
        {}
        let Some(uri) = lines.next_if(|l| !l.starts_with(b"#")) else {
            continue;
        };
        let bandwidth = scan::whole_number(attribute(line, b"BANDWIDTH")).0;
        let sound = picture && is_sound_only(line);
        let better = match best {
            None => true,
            Some((best_sound, _)) if best_sound != sound => best_sound,
            Some((_, least)) => bandwidth > 0 && bandwidth < least,
        };
        if better {
            best = Some((sound, bandwidth.max(1)));
            out = Variant {
                uri: uri.to_vec(),
                audio_group: attribute(line, b"AUDIO").to_vec(),
            };
        }
    }
    out
}

/// The playlist of the sound a variant keeps apart (#EXT-X-MEDIA:TYPE=AUDIO of its group): the group's default, else its
/// first. Empty when there is none, or when that sound is in the variant itself (no URI).
pub fn audio_rendition<'a>(text: &'a [u8], group: &[u8]) -> &'a [u8] {
    if group.is_empty() {
        return &[];
    }
    let of_group = |line: &&[u8]| {
        line.starts_with(b"#EXT-X-MEDIA:")
            && attribute(line, b"TYPE") == b"AUDIO"
            && attribute(line, b"GROUP-ID") == group
    };
    let mut renditions = text_lines(text).filter(of_group).peekable();
    let first = renditions.peek().copied();
    let chosen = renditions
        .find(|line| attribute(line, b"DEFAULT") == b"YES")
        .or(first);
    chosen.map_or(&[], |line| attribute(line, b"URI"))
}

/// Bytes first..=last of a file; `first` below 0: all of it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ByteRange {
    pub first: i64,
    pub last: i64,
}
crate::wire_struct!(ByteRange { first, last });

impl Default for ByteRange {
    fn default() -> Self {
        Self {
            first: -1,
            last: -1,
        }
    }
}

/// "<length>[@<offset>]" (#EXT-X-BYTERANGE and #EXT-X-MAP's BYTERANGE); without an offset it begins at `next`.
pub fn byte_range(text: &[u8], next: i64) -> ByteRange {
    const MOST: i64 = i64::MAX / 2;
    let (length, rest) = scan::whole_number(text);
    let first = match rest.strip_prefix(b"@") {
        Some(offset) => scan::whole_number(offset).0,
        None => next,
    };
    if !(1..=MOST).contains(&length) || !(0..=MOST).contains(&first) {
        return ByteRange::default();
    }
    ByteRange {
        first,
        last: first + length - 1,
    }
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Segment {
    /// As written.
    pub uri: Vec<u8>,
    /// #EXT-X-BYTERANGE: a part of the file.
    pub range: ByteRange,
    /// #EXTINF
    pub seconds: f64,
    /// Under an #EXT-X-KEY with a METHOD other than NONE.
    pub encrypted: bool,
    /// #EXT-X-MAP: what a decoder needs before it (fragmented MP4); empty: nothing.
    pub map_uri: Vec<u8>,
    pub map_range: ByteRange,
}
crate::wire_struct!(Segment {
    uri,
    range,
    seconds,
    encrypted,
    map_uri,
    map_range
});

#[derive(Clone, Debug, Default, PartialEq)]
pub struct MediaPlaylist {
    /// #EXT-X-MEDIA-SEQUENCE (0 when absent): the number of the first segment.
    pub sequence: i64,
    /// #EXT-X-ENDLIST: a whole (VOD) list.
    pub is_whole: bool,
    /// In order.
    pub segments: Vec<Segment>,
}
crate::wire_struct!(MediaPlaylist {
    sequence,
    is_whole,
    segments
});

pub fn media_playlist(text: &[u8]) -> MediaPlaylist {
    let mut list = MediaPlaylist::default();
    // The next one: the key and the map stay, the rest is its own.
    let mut segment = Segment::default();
    let mut range: &[u8] = &[];
    for line in text_lines(text).filter(|line| !line.is_empty()) {
        let value = |tag: &[u8]| line.strip_prefix(tag);
        if !line.starts_with(b"#") {
            segment.uri = line.to_vec();
            if !range.is_empty() {
                let before = list.segments.last().filter(|before| before.uri == line);
                segment.range = byte_range(range, before.map_or(0, |before| before.range.last + 1));
            }
            list.segments.push(segment.clone());
            segment.range = ByteRange::default();
            segment.seconds = 0.0;
            range = &[];
        } else if let Some(seconds) = value(b"#EXTINF:") {
            segment.seconds = scan::number(seconds);
        } else if let Some(number) = value(b"#EXT-X-MEDIA-SEQUENCE:") {
            // Counted on from below: a number near the end of the range would run over it.
            list.sequence = scan::whole_number(number).0.clamp(0, i64::MAX / 2);
        } else if value(b"#EXT-X-KEY:").is_some() {
            let method = attribute(line, b"METHOD");
            segment.encrypted = !method.is_empty() && method != b"NONE";
        } else if value(b"#EXT-X-MAP:").is_some() {
            segment.map_uri = attribute(line, b"URI").to_vec();
            segment.map_range = byte_range(attribute(line, b"BYTERANGE"), 0);
        } else if let Some(part) = value(b"#EXT-X-BYTERANGE:") {
            range = part;
        } else if value(b"#EXT-X-ENDLIST").is_some() {
            list.is_whole = true;
        }
    }
    list
}

/// A live list this long is one a viewer may go back in (hours, on some channels), not the few segments around now: it is
/// entered [`LIVE_START`] before its end, not at its oldest segment.
const LONG_WINDOW: f64 = 120.0;
const LIVE_START: f64 = 30.0;

/// The segment a list just opened begins with.
pub fn first_segment(is_whole: bool, seconds: &[f64]) -> usize {
    if is_whole || seconds.iter().sum::<f64>() <= LONG_WINDOW {
        return 0;
    }
    let mut left = 0.0;
    let behind = seconds.iter().rev().take_while(|&seconds| {
        let goes_on = left < LIVE_START;
        left += seconds;
        goes_on
    });
    seconds.len() - behind.count()
}

/// The last fetched number after a live server renumbered its window (failover, encoder restart): when the whole new
/// window lies below `last` none of it would ever be fetched, so the new window's start becomes the frontier. A window
/// that only slid forward is left alone, and so is one that ends less than its own length below `last`: a server of the
/// same channel that is a little behind the one asked before. Starting that one again would show the last half minute
/// twice.
pub fn resync(last: i64, sequence: i64, segments: usize) -> i64 {
    let count = segments as i64;
    let is_below = sequence.saturating_add(count).saturating_sub(1) < last.saturating_sub(count);
    if last >= 0 && count > 0 && is_below {
        sequence.saturating_sub(1)
    } else {
        last
    }
}

/// Whether a poll's answer takes the place of the live list followed up to `last`. One cut short does when it brings
/// something new: some servers end every answer in a way that curl takes for a drop. One that brings nothing new could be
/// taken for a renumbered list ([`resync`]).
pub fn takes_over(text: &[u8], is_whole: bool, last: i64) -> bool {
    is_playlist(text)
        && (is_whole || {
            let list = media_playlist(text);
            list.sequence + list.segments.len() as i64 - 1 > last
        })
}

// ---- films ----

/// Where an MP4 film's index (its moov box) stands when it is behind the picture and the sound, as in a file not made for
/// streaming; 0 when it comes before them or when `head`, the film's first bytes, does not say.
pub fn index_behind_film(head: &[u8]) -> i64 {
    let mut at = 0;
    while let Some(&[a, b, c, d, k0, k1, k2, k3, long @ ..]) =
        head.get(at..).and_then(|h| h.first_chunk::<16>())
    {
        let size = match u32::from_be_bytes([a, b, c, d]) {
            1 => u64::from_be_bytes(long), // a box of 4 GiB or more
            size => size.into(),
        };
        let kind = [k0, k1, k2, k3];
        if size < 8 || size > i64::MAX as u64 / 2 || (at == 0 && &kind != b"ftyp") {
            return 0;
        }
        match &kind {
            b"moov" | b"moof" => return 0,
            b"mdat" => return at as i64 + size as i64,
            _ if size >= (head.len() - at) as u64 => return 0,
            _ => at += size as usize,
        }
    }
    0
}

// ---- a station ----

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Sniff {
    #[default]
    Unknown,
    Ogg,
    Aac,
}
crate::wire_enum!(Sniff { Unknown = 0, Ogg = 1, Aac = 2 });

/// Ogg: an "OggS" page anywhere (a station streams from the live point, so rarely at offset 0). AAC: an ADTS sync (0xFFF,
/// layer 00, which MP3 never has) confirmed by a second one a frame length later. Anything else (MP3, HLS) stays with the
/// extractor.
pub fn sniff(head: &[u8]) -> Sniff {
    if find(head, b"OggS").is_some() {
        return Sniff::Ogg;
    }
    let is_sync =
        |at: usize| matches!(head.get(at..), Some([0xff, second, ..]) if second & 0xf6 == 0xf0);
    let is_frame = |(at, bytes): (usize, &[u8])| {
        let length = usize::from(bytes[3] & 3) << 11
            | usize::from(bytes[4]) << 3
            | usize::from(bytes[5] >> 5);
        is_sync(at) && length >= 7 && is_sync(at + length)
    };
    if head.windows(7).enumerate().any(is_frame) {
        Sniff::Aac
    } else {
        Sniff::Unknown
    }
}

/// What came of an address that was asked for text.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Text {
    /// Empty when nothing came.
    pub body: Vec<u8>,
    /// The address that answered, after every redirect: what the entries are relative to.
    pub url: Vec<u8>,
    /// False: cut short (a time limit, a drop); the line it broke off in is taken out.
    pub is_whole: bool,
}
crate::wire_struct!(Text {
    body,
    url,
    is_whole
});

/// A station as the radio opens it: the address to play and what its first bytes are.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Station {
    pub url: Vec<u8>,
    pub sniff: Sniff,
    /// An HLS list, whatever its address ends in.
    pub is_hls: bool,
}
crate::wire_struct!(Station { url, sniff, is_hls });

/// The probe asks for a stream's first bytes, so many.
pub const PROBE_BYTES: usize = 8192;

/// What asking a station needs of the network.
pub trait Network {
    /// A pointer as text. Once the caller is stopped, nothing comes of this and the next.
    fn text(&mut self, url: &[u8]) -> Text;
    /// The first [`PROBE_BYTES`] of an address, and whether they came without an error.
    fn probe(&mut self, url: &[u8]) -> (Vec<u8>, bool);
}

/// The endings of a pointer's address.
pub fn is_pointer_ending(ending: &[u8]) -> bool {
    [&b"pls"[..], b"asx", b"m3u"].contains(&ending)
}

/// Asks the station at `url`, or, for a pointer (.pls, .m3u, .asx, or a text that is one), the addresses in it until one
/// sends something: a station with several servers names each, and the first may be down. `url` itself when none did, or
/// when it is an HLS list. `most` addresses are asked for one station: a pointer that names itself comes to an end.
pub fn ask_station(url: &[u8], most: usize, network: &mut impl Network) -> Station {
    /// A pointer may lead to another one (a directory's answer to a .pls).
    const MOST_POINTERS: usize = 2;
    let mut left = most;
    let station = ask_address(url, MOST_POINTERS, network, &mut left);
    station.unwrap_or_else(|| Station {
        url: url.to_vec(),
        ..Station::default()
    })
}

/// One address of a station, and those it points to while `pointers` more may be followed. None when none sent anything.
/// `left`: how many addresses may be asked yet.
fn ask_address(
    url: &[u8],
    pointers: usize,
    network: &mut impl Network,
    left: &mut usize,
) -> Option<Station> {
    /// Of a pointer's servers so many are asked.
    const MOST_SERVERS: usize = 4;
    *left = left.checked_sub(1)?;
    let hls = Station {
        url: url.to_vec(),
        is_hls: true,
        ..Station::default()
    };
    let ending = ending(url);
    let mut to = Vec::new();
    if is_pointer_ending(&ending) {
        let pointer = network.text(url);
        if is_hls(&pointer.body) {
            return Some(hls);
        }
        to = station_pointers(&pointer.body, &pointer.url);
    }
    if to.is_empty() {
        let (head, is_fine) = network.probe(url);
        if head.is_empty() || icy_refuses(&head) {
            return None;
        }
        if is_text(&head) {
            // Many addresses do not say that they are a pointer or an HLS list: the text does. The line it was cut in is
            // left out. An .m3u8 is no pointer: its entries are pieces of sound.
            let is_cut = !is_fine || head.len() >= PROBE_BYTES;
            let text = if is_cut { whole_lines(&head) } else { &head };
            if is_hls(text) {
                return Some(hls);
            }
            if ending != b"m3u8" {
                to = station_pointers(text, url);
            }
        }
        if to.is_empty() {
            return Some(Station {
                url: url.to_vec(),
                sniff: sniff(&head),
                is_hls: false,
            });
        }
    }
    let pointers = pointers.checked_sub(1)?;
    to.iter()
        .take(MOST_SERVERS)
        .find_map(|to| ask_address(to, pointers, network, left))
}

/// `text` up to the end of its last whole line.
fn whole_lines(text: &[u8]) -> &[u8] {
    &text[..text
        .iter()
        .rposition(|&c| c == b'\n')
        .map_or(0, |at| at + 1)]
}

// ---- the lists of stations and channels ----

/// Whether the downloaded list is longer than `more_than` bytes and begins as one: an #EXTM3U or #EXTINF playlist, or
/// with `bare_urls` (the radio list) a list of http(s) addresses, "HTTP://" included.
pub fn is_list_file(path: &[u8], more_than: i64, bare_urls: bool) -> bool {
    const HEAD: u64 = 511;
    let Ok(file) = File::open(crate::path(path)) else {
        return false;
    };
    if file.metadata().map_or(-1, |m| m.len() as i64) <= more_than {
        return false;
    }
    let mut head = Vec::new();
    let _ = file.take(HEAD).read_to_end(&mut head);
    is_list_head(until(&head, b"\0"), bare_urls)
}

pub fn is_list_head(head: &[u8], bare_urls: bool) -> bool {
    let has = |text: &[u8], what: &[u8]| find(text, what).is_some();
    if has(head, b"#EXTM3U") || has(head, b"#EXTINF") {
        return true;
    }
    let small = head.to_ascii_lowercase();
    bare_urls && (has(&small, b"http://") || has(&small, b"https://"))
}

#[cfg(test)]
mod tests;
