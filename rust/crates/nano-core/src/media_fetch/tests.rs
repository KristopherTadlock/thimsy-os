// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;

#[test]
fn a_reference_is_resolved_against_its_list() {
    let list = b"http://h:1/a/b.m3u8?t=/x";
    for (reference, address) in [
        (&b"c d.ts"[..], &b"http://h:1/a/c%20d.ts"[..]),
        (b"/c.ts", b"http://h:1/c.ts"),
        (b"//i/c.ts", b"http://i/c.ts"),
        (b"?u=1", b"http://h:1/a/b.m3u8?u=1"),
        (b"HTTPS://i/c", b"https://i/c"),
        (b"rtmp://i/c", b"rtmp://i/c"),
        (b"c?u=http://i", b"http://h:1/a/c?u=http://i"),
        (b"", b"http://h:1/a/"),
    ] {
        assert_eq!(
            resolve(list, reference),
            address,
            "{}",
            reference.escape_ascii()
        );
    }
    assert_eq!(resolve(b"http://h", b"c.ts"), b"http://h/c.ts");
    assert_eq!(resolve(b"", b"//i/c"), b"https://i/c");
    assert_eq!(ending(b"http://h.com/a.b/c.M3U8?x=y.ts"), b"m3u8");
    assert_eq!(ending(b"http://h.com"), b"com");
    assert_eq!(ending(b"http://h/a.b/c"), b"");
}

#[test]
fn an_attribute_is_found_by_its_whole_name() {
    let line =
        b"#EXT-X-STREAM-INF:AVERAGE-BANDWIDTH=1,NAME=\"x,BANDWIDTH=2\", BANDWIDTH=3,LAST=\"open";
    assert_eq!(attribute(line, b"BANDWIDTH"), b"3");
    assert_eq!(attribute(line, b"NAME"), b"x,BANDWIDTH=2");
    assert_eq!(attribute(line, b"LAST"), b"open");
    assert_eq!(attribute(line, b"NONE"), b"");
    for end in 0..line.len() {
        attribute(&line[..end], b"LAST");
    }
}

#[test]
fn numbers_of_any_size_make_a_playlist() {
    let text = b"#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:99999999999999999999\n#EXT-X-BYTERANGE:9223372036854775807@9\n\
        #EXTINF:1e999\na\n#EXT-X-BYTERANGE:5\nb\n#EXT-X-BYTERANGE:7\nb\n#EXT-X-BYTERANGE:-1@-1\nb\n\0\n";
    let list = media_playlist(text);
    assert_eq!((list.sequence, list.segments.len()), (i64::MAX / 2, 4));
    let ranges: Vec<_> = list
        .segments
        .iter()
        .map(|s| (s.range.first, s.range.last))
        .collect();
    assert_eq!(ranges, [(-1, -1), (0, 4), (5, 11), (-1, -1)]);
    assert!(takes_over(text, false, i64::MAX / 2 + 2));
    assert!(!takes_over(text, false, i64::MAX / 2 + 3));
    assert_eq!(resync(i64::MAX, list.sequence, 4), i64::MAX / 2 - 1);
    assert_eq!(resync(-1, 5, 4), -1);
    assert_eq!(first_segment(false, &[f64::INFINITY, 5.0, 5.0]), 0);
    assert_eq!(first_segment(false, &[10.0; 20]), 17);
    assert_eq!(first_segment(true, &[10.0; 20]), 0);
}

#[test]
fn a_films_index_is_looked_for_within_its_beginning() {
    let part = |size: u32, kind: &[u8]| [&size.to_be_bytes()[..], kind, &[0; 8]].concat();
    let film = |second: Vec<u8>| index_behind_film(&[part(16, b"ftyp"), second].concat());
    assert_eq!(film(part(500, b"mdat")), 516);
    assert_eq!(film(part(500, b"moov")), 0);
    assert_eq!(film(part(500, b"free")), 0);
    let long = |size: u64| [&1u32.to_be_bytes()[..], b"mdat", &size.to_be_bytes()].concat();
    assert_eq!(film(long(1 << 40)), (1 << 40) + 16);
    assert_eq!(film(long(u64::MAX)), 0);
    assert_eq!(film(long(7)), 0);
    assert_eq!(index_behind_film(&part(500, b"mdat")), 0, "no film");
    assert_eq!(index_behind_film(b"short"), 0);
}

#[test]
fn a_frame_is_one_when_the_next_one_is_behind_it() {
    let mut sound = vec![0; 40];
    sound[3..10].copy_from_slice(&[0xff, 0xf1, 0x50, 0x80, 0x02, 0x00, 0xfc]); // 16 bytes
    assert_eq!(sniff(&sound), Sniff::Unknown);
    sound[19..21].copy_from_slice(&[0xff, 0xf9]);
    assert_eq!(sniff(&sound), Sniff::Aac);
    assert_eq!(sniff(b"xxOggS"), Sniff::Ogg);
    assert_eq!(sniff(b""), Sniff::Unknown);
}

/// A web of texts: what is asked is written down.
struct Web(Vec<(&'static str, &'static [u8])>, Vec<String>);

impl Web {
    fn get(&mut self, url: &[u8]) -> Vec<u8> {
        let url = str::from_utf8(url).unwrap();
        self.1.push(url.to_owned());
        self.0
            .iter()
            .find(|page| page.0 == url)
            .map_or(Vec::new(), |page| page.1.to_vec())
    }
}

impl Network for Web {
    fn text(&mut self, url: &[u8]) -> Text {
        Text {
            body: self.get(url),
            url: url.to_vec(),
            is_whole: true,
        }
    }
    fn probe(&mut self, url: &[u8]) -> (Vec<u8>, bool) {
        (self.get(url), true)
    }
}

#[test]
fn a_stations_servers_are_asked_until_one_sends() {
    let mut web = Web(
        vec![
            (
                "http://h/a.pls",
                b"File1=http://down/\nFile2=http://full/\nFile3=http://h/b",
            ),
            ("http://full/", b"ICY 401 full\r\n\r\n"),
            ("http://h/b", b"http://h/c\n"),
            ("http://h/c", b"OggS\0"),
        ],
        Vec::new(),
    );
    let station = ask_station(b"http://h/a.pls", 8, &mut web);
    assert_eq!(
        (&station.url[..], station.sniff),
        (&b"http://h/c"[..], Sniff::Ogg)
    );
    assert_eq!(web.1.len(), 5);
}

#[test]
fn a_pointer_that_names_itself_comes_to_an_end() {
    let itself = b"http://h/a\nhttp://h/a\nhttp://h/a\nhttp://h/a\n";
    let mut web = Web(vec![("http://h/a", itself)], Vec::new());
    assert_eq!(ask_station(b"http://h/a", 8, &mut web).url, b"http://h/a");
    assert_eq!(web.1.len(), 8);
}

#[test]
fn a_page_or_a_sound_is_no_playlist() {
    assert_eq!(beginning(b" \r\n#EXT"), Beginning::Unknown);
    assert_eq!(beginning(b"\xef\xbb\xbf\n#EXTM3U"), Beginning::Playlist);
    assert_eq!(beginning(b"<html>#EXTM3U"), Beginning::Other);
    assert!(
        is_text(b"a\r\n\t\xc3") && !is_text(b"a\x7f") && !is_text(b"") && !is_text(b"ICY 200 OK")
    );
    assert!(
        icy_refuses(b"ICY 503")
            && !icy_refuses(b"ICY 200 OK")
            && !icy_refuses(b"ICY 4031")
            && !icy_refuses(b"ICY 40")
    );
}

#[test]
fn a_tag_that_is_not_closed_names_no_station() {
    let asx = b"<ASX><REF HREF=\"http://a/?x=1&amp;y=&amp;amp;\"/><ref src=x><ref href='http://b' /><ref href=\"http://c";
    assert_eq!(
        station_pointers(asx, b""),
        [&b"http://a/?x=1&y=&amp;"[..], b"http://b"]
    );
    for end in 0..asx.len() {
        station_pointers(&asx[..end], b"");
    }
}
