// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The lists of Internet Radio and IPTV: reading, grouping and keeping them (nano/NanoStreamList.h), and the player's own
//! address of one.

use std::cmp::Ordering;
use std::collections::BTreeMap;
use std::fs::{File, OpenOptions, Permissions};
use std::io::{Read, Write};
use std::os::unix::fs::{MetadataExt, OpenOptionsExt, PermissionsExt, chown};

use crate::bytes;
use crate::bytes::{find, find_from};
use crate::files::{Sync, write_file};
use crate::http_address::{repair, without_login};
use crate::scan::{self, find_any, lines, until};

/// A list this old is fetched again.
const MOST_AGE_SECONDS: i64 = 24 * 60 * 60;
/// A bigger file is not read.
const LARGEST_FILE: u64 = 64 * 1024 * 1024;
const BLANK: &[u8] = b" \t\r\n";
/// A provider's address holds the player's name and password, and so do the addresses in its list: both files are for
/// Nano alone.
const PRIVATE: u32 = 0o600;

/// A station, a channel.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Entry {
    pub name: Vec<u8>,
    pub url: Vec<u8>,
    pub group: Vec<u8>,
}
crate::wire_struct!(Entry { name, url, group });

/// Part of a group: places in [`List::entries`].
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Bucket {
    pub name: Vec<u8>,
    pub entries: Vec<i32>,
}
crate::wire_struct!(Bucket { name, entries });

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Group {
    pub title: Vec<u8>,
    pub buckets: Vec<Bucket>,
    pub total: i32,
}
crate::wire_struct!(Group {
    title,
    buckets,
    total
});

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct List {
    pub entries: Vec<Entry>,
    pub groups: Vec<Group>,
}
crate::wire_struct!(List { entries, groups });

/// How a list is read.
#[derive(Clone, Debug, Default)]
pub struct Rules {
    /// An address without a name counts too, named by its host.
    pub bare_urls: bool,
    /// The group of the entries that name none.
    pub no_group: Vec<u8>,
    pub most_entries: usize,
    /// A group up to this size is one list ...
    pub flat_most: usize,
    /// ... a larger one is cut into parts of this many.
    pub chunk: usize,
}
crate::wire_struct!(Rules {
    bare_urls,
    no_group,
    most_entries,
    flat_most,
    chunk
});

pub fn trimmed(text: &[u8]) -> &[u8] {
    bytes::trim(text, BLANK)
}

/// `text` in at most `most` bytes: a longer one's beginning, and "...".
pub fn shortened(text: &[u8], most: usize) -> Vec<u8> {
    if text.len() <= most {
        return text.to_vec();
    }
    [scan::cut(text, most.saturating_sub(3)), b"..."].concat()
}

/// The address to ask: the player's own from the settings, else the standard one. One typed without "http://" gets it,
/// "HTTP://" is as good, and a blank or a quote in it is escaped. Anything else is asked as typed (and refused), never
/// quietly replaced.
pub fn address(typed: &[u8], standard: &[u8]) -> Vec<u8> {
    let typed = trimmed(typed);
    if typed.is_empty() {
        return standard.to_vec();
    }
    let scheme = find(typed, b"://").filter(|&at| find_any(&typed[..at], b"/?#.", 0).is_none());
    let mut address = if scheme.is_some() {
        typed.to_vec()
    } else {
        [b"http://", typed].concat()
    };
    repair(&mut address);
    address
}

/// Whether an address is on `site` ("twitch.tv") or a part of it ("www.twitch.tv"): its server, in any capitals, not the
/// rest of the address, where a player's own relay has the page it plays.
pub fn on_site(url: &[u8], site: &[u8]) -> bool {
    let Some(scheme) = find(url, b"://") else {
        return false;
    };
    let host = until(without_login(until(&url[scheme + 3..], b"/?#")), b":");
    let host = host.to_ascii_lowercase();
    host.strip_suffix(site)
        .is_some_and(|part| part.is_empty() || part.ends_with(b"."))
}

/// A page of YouTube or Twitch, which is no stream the video player can open.
pub fn is_video_page(url: &[u8]) -> bool {
    let sites: [&[u8]; 3] = [b"youtube.com", b"youtu.be", b"twitch.tv"];
    sites.iter().any(|site| on_site(url, site))
}

/// Whether a list saved at `saved` is due. One from the future (the clock was wrong then, or is now) is: its age would
/// say "fresh" until the clock gets there.
pub fn is_due(saved: i64, now: i64) -> bool {
    !(0..MOST_AGE_SECONDS).contains(&now.wrapping_sub(saved))
}

fn no_case(a: &[u8], b: &[u8]) -> Ordering {
    a.iter()
        .map(u8::to_ascii_lowercase)
        .cmp(b.iter().map(u8::to_ascii_lowercase))
}

pub fn attribute<'a>(line: &'a [u8], name: &[u8]) -> &'a [u8] {
    let key = [name, b"=\""].concat();
    let value = find(line, &key).map(|at| &line[at + key.len()..]);
    value
        .and_then(|v| Some(&v[..v.iter().position(|&c| c == b'"')?]))
        .unwrap_or_default()
}

/// The name on an #EXTINF line: what follows the first comma after the last attribute (key="value"), so both a value and
/// the name may have commas, and the name may have quotes. Without the blanks and the "- " some lists put before it, and
/// without quotes around the whole.
pub fn name_of(line: &[u8]) -> &[u8] {
    let mut from = 0;
    while let Some(quote) = find_from(line, b"=\"", from)
        && let Some(end) = find_from(line, b"\"", quote + 2)
    {
        from = end + 1;
    }
    let Some(comma) = find_from(line, b",", from) else {
        return &[];
    };
    let mut name = trimmed(&line[comma + 1..]);
    while let Some(rest) = name.strip_prefix(b"- ") {
        name = trimmed(rest);
    }
    match name {
        [b'"', inside @ .., b'"'] => inside,
        name => name,
    }
}

/// The first characters (UTF-8) of a name, the first one a capital; "#" for no name.
pub fn lead(name: &[u8], characters: usize) -> Vec<u8> {
    let mut end = 0;
    for _ in 0..characters {
        let Some(&first) = name.get(end) else {
            break;
        };
        end += match first {
            0xf0.. => 4,
            0xe0.. => 3,
            0xc0.. => 2,
            _ => 1,
        };
    }
    let lead = &name[..end.min(name.len())];
    let Some((first, rest)) = lead.split_first() else {
        return b"#".to_vec();
    };
    [
        &[first.to_ascii_uppercase()][..],
        bytes::trim_end(rest, b" "),
    ]
    .concat()
}

/// The parts of a large group's sorted entries, each named by its first and last one's first letter. Neighbours that would
/// be named the same ("R", "R", "R": most stations are called "Radio ...") get as many letters as tell them apart.
fn cut(entries: &[Entry], sorted: &[i32], chunk: usize) -> Vec<Bucket> {
    const MOST_LETTERS: usize = 24;
    let name = |i: i32| usize::try_from(i).map_or(&[][..], |i| &entries[i].name);
    let label = |part: &[i32], letters: usize| {
        let ends = [part.first(), part.last()].map(|i| lead(i.map_or(&[], |i| name(*i)), letters));
        let [first, last] = ends;
        if first == last {
            first
        } else {
            [&first[..], b" - ", &last].concat()
        }
    };
    let parts = sorted.chunks(chunk.max(1));
    let mut out: Vec<Bucket> = parts
        .map(|part| Bucket {
            name: label(part, 1),
            entries: part.to_vec(),
        })
        .collect();
    for same in out
        .chunk_by_mut(|a, b| a.name == b.name)
        .filter(|same| same.len() > 1)
    {
        for letters in 2..=MOST_LETTERS {
            for part in same.iter_mut() {
                part.name = label(&part.entries, letters);
            }
            if same.windows(2).all(|two| two[0].name != two[1].name) {
                break;
            }
        }
    }
    out
}

/// A list without the mark that a Windows editor puts at its beginning.
fn without_mark(text: &[u8]) -> &[u8] {
    text.strip_prefix(b"\xef\xbb\xbf").unwrap_or(text)
}

/// The name of an address that has none: its host.
fn bare_name(url: &[u8]) -> &[u8] {
    let host = find(url, b"://").map_or(url, |at| until(&url[at + 3..], b"/"));
    if host.is_empty() { url } else { host }
}

/// A .pls line "<key><number>=<value>": the key in any capitals, blanks around the "=". The number stays text, so none is
/// too large.
fn pls_line<'a>(line: &'a [u8], key: &[u8]) -> Option<(&'a [u8], &'a [u8])> {
    let (name, rest) = line.split_at_checked(key.len())?;
    let digits = rest.iter().position(|c| !c.is_ascii_digit())?;
    let (number, rest) = rest.split_at(digits);
    if !name.eq_ignore_ascii_case(key) || number.is_empty() {
        return None;
    }
    let value = scan::trim_start(rest, b" \t").strip_prefix(b"=")?;
    Some((number, trimmed(value)))
}

/// The entries of a .pls: each File<n>= that is an http(s) address, named by the Title<n>= before or after it, else as a
/// bare address is. In several lists put together the numbers begin again: a number that has its file and its title, or
/// gets a second file, begins anew. No more than `most_entries` numbers are kept.
fn pls_entries(text: &[u8], rules: &Rules, skip: &mut dyn FnMut(&[u8]) -> bool) -> Vec<Entry> {
    /// Bytes: strangers write these files, and a menu row draws the name.
    const MOST_NAME: usize = 200;
    #[derive(Default)]
    struct Number {
        has_file: bool,
        has_title: bool,
        /// Its file's place in the result; None: none that can be played.
        entry: Option<usize>,
        /// Waits for its file.
        title: Vec<u8>,
    }
    let mut out: Vec<Entry> = Vec::new();
    let mut numbers: BTreeMap<&[u8], Number> = BTreeMap::new();
    for line in lines(without_mark(text)).map(trimmed) {
        if line.starts_with(b"[") {
            numbers.clear(); // [playlist]
        }
        let file = pls_line(line, b"file");
        let Some((number, value)) = file.or_else(|| pls_line(line, b"title")) else {
            continue;
        };
        if numbers.len() >= rules.most_entries && !numbers.contains_key(number) {
            continue;
        }
        let at = numbers.entry(number).or_default();
        if at.has_file && (file.is_some() || at.has_title) {
            *at = Number::default();
        }
        if file.is_none() {
            at.has_title = true;
            let title = shortened(value, MOST_NAME);
            match at.entry {
                Some(entry) => out[entry].name = title,
                None => at.title = title,
            }
            continue;
        }
        at.has_file = true;
        let mut url = value.to_vec();
        if out.len() >= rules.most_entries || !repair(&mut url) || skip(&url) {
            continue;
        }
        at.entry = Some(out.len());
        out.push(Entry {
            name: at.title.clone(),
            url,
            group: rules.no_group.clone(),
        });
    }
    for entry in out.iter_mut().filter(|e| e.name.is_empty()) {
        entry.name = bare_name(&entry.url).to_vec();
    }
    out
}

/// The entries of an .m3u.
fn m3u_entries(text: &[u8], rules: &Rules, skip: &mut dyn FnMut(&[u8]) -> bool) -> Vec<Entry> {
    let mut out: Vec<Entry> = Vec::new();
    // What an #EXTINF line says of the address after it.
    let mut said: Option<(&[u8], &[u8])> = None;
    for line in lines(without_mark(text))
        .map(trimmed)
        .filter(|line| !line.is_empty())
    {
        if out.len() >= rules.most_entries {
            break;
        }
        if line.starts_with(b"#") {
            if line.starts_with(b"#EXTINF:") {
                // "News " is no second "News".
                said = Some((name_of(line), trimmed(attribute(line, b"group-title"))));
            }
            continue;
        }
        // The line after an #EXTINF is its own, also one that cannot be played.
        let (name, group) = said.take().unwrap_or_default();
        let mut url = line.to_vec();
        if !repair(&mut url) || skip(&url) || (name.is_empty() && !rules.bare_urls) {
            continue;
        }
        let name = if name.is_empty() {
            bare_name(&url)
        } else {
            name
        }
        .to_vec();
        let group = if group.is_empty() {
            &rules.no_group
        } else {
            group
        }
        .to_vec();
        out.push(Entry { name, url, group });
    }
    out
}

/// `skip`: the links this device cannot play.
pub fn parse(text: &[u8], rules: &Rules, mut skip: impl FnMut(&[u8]) -> bool) -> List {
    let mut entries = m3u_entries(text, rules, &mut skip);
    if rules.bare_urls && entries.is_empty() {
        // No .m3u: only then is it read as a .pls.
        entries = pls_entries(text, rules, &mut skip);
    }
    let mut by_group: BTreeMap<&[u8], Vec<i32>> = BTreeMap::new();
    for (i, entry) in entries.iter().enumerate() {
        by_group.entry(&entry.group).or_default().push(i as i32);
    }
    let group = |(title, mut sorted): (&[u8], Vec<i32>)| {
        sorted.sort_by(|a, b| no_case(&entries[*a as usize].name, &entries[*b as usize].name));
        let total = sorted.len();
        let buckets = if total <= rules.flat_most {
            vec![Bucket {
                name: Vec::new(),
                entries: sorted,
            }]
        } else {
            cut(&entries, &sorted, rules.chunk)
        };
        Group {
            title: title.to_vec(),
            buckets,
            total: total as i32,
        }
    };
    let mut groups: Vec<Group> = by_group.into_iter().map(group).collect();
    groups.sort_by(|a, b| no_case(&a.title, &b.title));
    List { entries, groups }
}

/// The list in the file. None when there is none, or nothing to play in it.
pub fn read_list(path: &[u8], rules: &Rules, skip: impl FnMut(&[u8]) -> bool) -> Option<List> {
    let file = File::open(crate::path(path)).ok()?;
    let size = file.metadata().map_or(0, |m| m.len());
    let mut text = Vec::new();
    if size <= LARGEST_FILE {
        // What came before an error counts.
        let _ = file.take(size).read_to_end(&mut text);
    }
    Some(parse(&text, rules, skip)).filter(|list| !list.entries.is_empty())
}

/// The text of a file that holds one address.
fn read_small(path: &[u8]) -> Vec<u8> {
    const MOST: u64 = 4096;
    let mut text = Vec::new();
    if let Ok(file) = File::open(crate::path(path)) {
        let _ = file.take(MOST).read_to_end(&mut text);
    }
    text
}

/// The address that the saved list came from.
pub fn read_marker(path: &[u8]) -> Vec<u8> {
    bytes::trim_end(&read_small(path), BLANK).to_vec()
}

/// One that could not be written only means another download.
fn write_marker(path: &[u8], url: &[u8]) {
    let mut options = OpenOptions::new();
    let file = options
        .write(true)
        .create(true)
        .truncate(true)
        .mode(PRIVATE)
        .open(crate::path(path));
    let _ = file.and_then(|mut file| file.write_all(url));
}

/// The longest value that a setting holds: PROPERTY_VALUE_MAX less its NUL.
const PROPERTY_BYTES: usize = 91;
/// The Http seam takes less than 4000, the keyboard 4096.
const MOST_ADDRESS: usize = 2000;

/// The address a stored value stands for: a longer one than a setting holds is the one line of `file`, and the setting
/// holds that file's path. Empty when it names the file and that is gone or cut short.
pub fn address_of(file: &[u8], value: &[u8]) -> Vec<u8> {
    if value != file {
        return value.to_vec();
    }
    let mut text = read_small(file);
    if text.pop() == Some(b'\n') {
        text
    } else {
        Vec::new()
    }
}

/// The address to ask for a stored value, by [`address`]'s rules. Without its file the player's address is lost; the value
/// itself, which is no address, is then asked and refused, so that the player is told and does not get the standard list
/// without a word.
pub fn address_to_ask(file: &[u8], value: &[u8], standard: &[u8]) -> Vec<u8> {
    let typed = address_of(file, value);
    if typed.is_empty() && value == file {
        value.to_vec()
    } else {
        address(&typed, standard)
    }
}

/// Saves the address the player typed (empty: the standard list). `old` is the stored value, `store` puts one in the
/// setting and is false when it could not. The file is written before the setting names it, and goes once the setting no
/// longer does: it holds a login. False: the address in use stays as it is.
pub fn save_address(
    file: &[u8],
    old: &[u8],
    typed: &[u8],
    mut store: impl FnMut(&[u8]) -> bool,
) -> bool {
    let forget = || {
        let _ = std::fs::remove_file(crate::path(file));
    };
    if typed.len() <= PROPERTY_BYTES {
        let stored = store(typed);
        if stored {
            forget();
        }
        return stored;
    }
    if typed.len() > MOST_ADDRESS || typed.contains(&b'\n') {
        return false;
    }
    if write_file(file, &[typed, b"\n"].concat(), PRIVATE, Sync::Folder).is_err() {
        return false;
    }
    let stored = old == file || store(file);
    if !stored {
        forget();
    }
    stored
}

/// An address on its settings row: a long one's beginning.
pub fn row_text(address: &[u8]) -> Vec<u8> {
    shortened(address, PROPERTY_BYTES)
}

/// The saved list, the name a new one arrives under, and the address the saved one came from.
#[derive(Clone, Debug, Default)]
pub struct Files {
    pub list: Vec<u8>,
    pub temp: Vec<u8>,
    pub marker: Vec<u8>,
}
crate::wire_struct!(Files { list, temp, marker });

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Outcome {
    /// The address is another one than the saved list came from.
    pub changed: bool,
    /// There is a list on the screen.
    pub shown: bool,
    /// A new list came.
    pub refreshed: bool,
    /// One was asked for and did not come ...
    pub failed: bool,
    /// ... though something answered, or the address itself is no good.
    pub answered: bool,
}
crate::wire_struct!(Outcome {
    changed,
    shown,
    refreshed,
    failed,
    answered
});

/// What a look at the list asks of its caller.
pub trait Screen {
    /// Downloads into a file: whether one is there, and whether something answered.
    fn fetch(&mut self, url: &[u8], file: &[u8]) -> (bool, bool);
    /// Puts a list on the screen, which came from this address.
    fn show(&mut self, from: &[u8], list: List);
    /// The menu is going: nothing of it may be used any more.
    fn quits(&mut self) -> bool;
    /// The links this device cannot play.
    fn skips(&mut self, url: &[u8]) -> bool;
}

struct Look<'a, S> {
    screen: &'a mut S,
    rules: &'a Rules,
    outcome: Outcome,
}

impl<S: Screen> Look<'_, S> {
    fn read(&mut self, file: &[u8]) -> Option<List> {
        read_list(file, self.rules, |url| self.screen.skips(url))
    }

    fn put(&mut self, from: &[u8], list: List) {
        if !self.screen.quits() {
            self.screen.show(from, list);
            self.outcome.shown = true;
        }
    }
}

/// A look at the list, on a worker thread. `on`: the address of the list that is on the screen already, empty for none.
///
/// The saved list is shown first (the network can be slow, or away), then a new one is fetched if it is due, or came from
/// another address, or has nothing to play in it. The home and the menu over a game are two programs with one saved list:
/// one that still shows the list of an address the player has changed since takes the saved one.
pub fn refresh(
    files: &Files,
    rules: &Rules,
    url: &[u8],
    now: i64,
    on: &[u8],
    screen: &mut impl Screen,
) -> Outcome {
    let make_private = |file: &[u8]| {
        let _ = std::fs::set_permissions(crate::path(file), Permissions::from_mode(PRIVATE));
    };
    // They were for everybody before.
    make_private(&files.list);
    make_private(&files.marker);
    let saved = read_marker(&files.marker);
    let changed = saved != url;
    let outcome = Outcome {
        changed,
        shown: !on.is_empty(),
        ..Outcome::default()
    };
    let mut look = Look {
        screen,
        rules,
        outcome,
    };
    let mtime = std::fs::metadata(crate::path(&files.list)).map(|m| m.mtime());
    let mut ask = changed || mtime.map_or(true, |mtime| is_due(mtime, now));
    if !changed && on != url {
        match look.read(&files.list) {
            Some(list) => look.put(url, list),
            None => ask = true,
        }
    }
    if !ask || look.screen.quits() {
        return look.outcome;
    }

    let (came, answered) = look.screen.fetch(url, &files.temp);
    look.outcome.answered = answered;
    if came
        && !look.screen.quits()
        && let Some(list) = look.read(&files.temp)
    {
        make_private(&files.temp);
        let (temp, target) = (crate::path(&files.temp), crate::path(&files.list));
        if std::fs::rename(temp, target).is_ok() {
            let _ = chown(target, Some(0), Some(0));
            // The address asked, not the setting's now: it may have changed since.
            write_marker(&files.marker, url);
        } else {
            let _ = std::fs::remove_file(temp);
        }
        look.outcome.refreshed = true;
        look.put(url, list);
        return look.outcome;
    }
    // The saved list stays.
    let _ = std::fs::remove_file(crate::path(&files.temp));
    look.outcome.failed = true;
    look.outcome.answered |= came;
    if !look.outcome.shown
        && changed
        && let Some(list) = look.read(&files.list)
    {
        look.put(&saved, list);
    }
    look.outcome
}

/// Where a row of an open menu points now: a new list may have come since the menu was made. `groups`: each title, and
/// the names of its parts. The group is None when it is gone. A part is the one at its old place when that has its name
/// ([`cut`] can give several one name), else the first with its name, else again the one at its old place.
pub fn place_of(
    groups: &[(&[u8], Vec<&[u8]>)],
    title: &[u8],
    part: &[u8],
    was: i32,
) -> Option<(usize, usize)> {
    let group = groups.iter().position(|(t, _)| *t == title)?;
    let parts = &groups[group].1;
    let there = usize::try_from(was)
        .ok()
        .filter(|&i| parts.get(i) == Some(&part));
    let named = there.or_else(|| parts.iter().position(|p| *p == part));
    let last = parts.len().saturating_sub(1);
    Some((
        group,
        named.unwrap_or_else(|| usize::try_from(was).unwrap_or(0).min(last)),
    ))
}

#[cfg(test)]
mod tests;
