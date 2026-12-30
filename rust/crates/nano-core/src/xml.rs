// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A small XML reader for files that others write: ES-DE's themes, and later its gamelists.
//!
//! It takes and refuses what tinyxml2 does, the library that Nano's other XML goes through: people have files that are
//! not quite XML and work. Text and several elements may stand at the top, a closing tag at the top ends the document,
//! `<a></a/>` is an element `a` inside one that never ends, `<` and line ends may be in an attribute's value, and a
//! reference that is none stays as it is written. An error anywhere means no document. The tests have each of these
//! rules.
//!
//! Nothing here recurses, and the time and memory it takes grow with the size of the text alone. Names, attributes and
//! text stay where they are in the text that was read, and are decoded when they are asked for.

use std::borrow::Cow;
use std::collections::HashSet;
use std::num::NonZeroU32;
use std::ops::Range;

/// More elements inside each other than this are an error.
pub const MAX_DEPTH: usize = 498;
/// Up to this many attributes of one element are compared with each other one by one.
const FEW: usize = 16;

/// A part of the text.
#[derive(Clone, Copy, Default)]
struct Part {
    start: u32,
    end: u32,
}

impl Part {
    fn of(self, text: &[u8]) -> &[u8] {
        &text[self.start as usize..self.end as usize]
    }
}

/// What an element's text is taken from: the first thing in it that is no comment.
#[derive(Clone, Copy, Default)]
enum First {
    #[default]
    Nothing,
    Text(Part),
    Cdata(Part),
    /// An element, or a `<!...>`.
    Other,
}

/// An element, or at the first place the document itself.
#[derive(Default)]
struct Entry {
    name: Part,
    /// Where its attributes begin and end in the document's list.
    attributes: (u32, u32),
    first: First,
    child: Option<NonZeroU32>,
    next: Option<NonZeroU32>,
}

pub struct Document<'a> {
    text: &'a [u8],
    entries: Vec<Entry>,
    attributes: Vec<(Part, Part)>,
}

impl<'a> Document<'a> {
    /// None for anything that is not whole. The text ends at its first NUL.
    pub fn parse(text: &'a [u8]) -> Option<Self> {
        let end = text.iter().position(|&c| c == 0).unwrap_or(text.len());
        let text = &text[..end];
        u32::try_from(text.len()).ok()?;
        let mut reader = Reader {
            text,
            at: 0,
            document: Document {
                text,
                entries: vec![Entry::default()],
                attributes: Vec::new(),
            },
        };
        reader.skip_space();
        if reader.rest().starts_with(b"\xef\xbb\xbf") {
            reader.at += 3;
        }
        if reader.rest().is_empty() {
            return None;
        }
        reader.read()?;
        Some(reader.document)
    }

    /// The document itself, whose children are the elements at the top.
    pub fn top(&self) -> Element<'_> {
        Element {
            document: self,
            entry: &self.entries[0],
        }
    }
}

/// An element of a document.
#[derive(Clone, Copy)]
pub struct Element<'d> {
    document: &'d Document<'d>,
    entry: &'d Entry,
}

impl<'d> Element<'d> {
    fn at(self, place: Option<NonZeroU32>) -> Option<Self> {
        let entry = &self.document.entries[place?.get() as usize];
        Some(Self { entry, ..self })
    }

    pub fn name(self) -> &'d [u8] {
        self.entry.name.of(self.document.text)
    }

    /// The elements in it.
    pub fn children(self) -> impl Iterator<Item = Element<'d>> {
        std::iter::successors(self.at(self.entry.child), |one| one.at(one.entry.next))
    }

    pub fn children_named(self, name: &'static str) -> impl Iterator<Item = Element<'d>> {
        self.children()
            .filter(move |one| one.name() == name.as_bytes())
    }

    /// The first with this name.
    pub fn child(self, name: &'static str) -> Option<Element<'d>> {
        self.children_named(name).next()
    }

    pub fn attribute(self, name: &str) -> Option<Cow<'d, [u8]>> {
        let (start, end) = self.entry.attributes;
        let (_, value) = self.document.attributes[start as usize..end as usize]
            .iter()
            .find(|(one, _)| one.of(self.document.text) == name.as_bytes())?;
        Some(decoded(value.of(self.document.text), true))
    }

    /// The text it begins with, up to the first tag or comment in it. None when it begins with an element, or is empty
    /// or blank.
    pub fn text(self) -> Option<Cow<'d, [u8]>> {
        match self.entry.first {
            First::Text(part) => Some(decoded(part.of(self.document.text), true)),
            First::Cdata(part) => Some(decoded(part.of(self.document.text), false)),
            First::Nothing | First::Other => None,
        }
    }
}

struct Reader<'a> {
    text: &'a [u8],
    at: usize,
    document: Document<'a>,
}

/// An element that has not ended yet, and the last child it has.
struct Open {
    entry: usize,
    last: Option<NonZeroU32>,
}

/// How a tag ends.
#[derive(PartialEq)]
enum End {
    /// `>`
    Plain,
    /// `/>`
    Slash,
}

impl<'a> Reader<'a> {
    fn rest(&self) -> &'a [u8] {
        &self.text[self.at..]
    }

    fn peek(&self) -> Option<u8> {
        self.text.get(self.at).copied()
    }

    /// Goes past `what` if it is next.
    fn take(&mut self, what: &[u8]) -> bool {
        let there = self.rest().starts_with(what);
        if there {
            self.at += what.len();
        }
        there
    }

    fn skip_space(&mut self) {
        let rest = self.rest();
        self.at += rest
            .iter()
            .position(|&c| !is_space(c))
            .unwrap_or(rest.len());
    }

    fn part(&self, range: Range<usize>) -> Part {
        // parse() has seen that the text's length fits.
        Part {
            start: range.start as u32,
            end: range.end as u32,
        }
    }

    /// What is before the next `end`, which is passed too. None when there is no more of it.
    fn until(&mut self, end: &[u8]) -> Option<Part> {
        let start = self.at;
        let mut from = start;
        loop {
            from += self.text[from..].iter().position(|&c| c == end[0])?;
            if self.text[from..].starts_with(end) {
                self.at = from + end.len();
                return Some(self.part(start..from));
            }
            from += 1;
        }
    }

    fn name(&mut self) -> Option<Part> {
        let rest = self.rest();
        if !rest.first().is_some_and(|&c| starts_name(c)) {
            return None;
        }
        let in_name = |&c: &u8| starts_name(c) || matches!(c, b'0'..=b'9' | b'.' | b'-');
        let size = rest.iter().position(|c| !in_name(c)).unwrap_or(rest.len());
        self.at += size;
        Some(self.part(self.at - size..self.at))
    }

    /// The document. None for an error, and what was read is no use then.
    fn read(&mut self) -> Option<()> {
        let mut open = vec![Open {
            entry: 0,
            last: None,
        }];
        // Declarations come before everything else.
        let mut may_declare = true;
        loop {
            let start = self.at;
            self.skip_space();
            if self.rest().is_empty() {
                return (open.len() == 1).then_some(());
            }
            if self.take(b"<?") {
                self.until(b"?>")?;
                if !may_declare {
                    return None;
                }
                continue;
            }
            may_declare = false;
            if self.take(b"<!--") {
                self.until(b"-->")?;
                continue;
            }
            let first = if self.take(b"<![CDATA[") {
                First::Cdata(self.until(b"]]>")?)
            } else if self.take(b"<!") {
                self.until(b">")?;
                First::Other
            } else if self.take(b"<") {
                match self.element(&mut open)? {
                    Tag::Inside => continue,
                    Tag::EndOfDocument => return Some(()),
                }
            } else {
                // The space in front belongs to it.
                self.at = start;
                let text = self.until(b"<")?;
                self.at -= 1;
                First::Text(text)
            };
            self.found(&open, first);
        }
    }

    /// Something in the element that is open.
    fn found(&mut self, open: &[Open], what: First) {
        let entry = open.last().map_or(0, |one| one.entry);
        let first = &mut self.document.entries[entry].first;
        if matches!(first, First::Nothing) {
            *first = what;
        }
    }

    /// A tag, from behind its `<`.
    fn element(&mut self, open: &mut Vec<Open>) -> Option<Tag> {
        self.skip_space();
        let closes = self.take(b"/");
        let name = self.name()?;
        let attributes = self.document.attributes.len();
        let end = self.attributes(attributes)?;
        if closes && end == End::Plain {
            self.document.attributes.truncate(attributes);
            if open.len() == 1 {
                return Some(Tag::EndOfDocument);
            }
            let opened = self.document.entries[open.pop()?.entry].name;
            return (opened.of(self.text) == name.of(self.text)).then_some(Tag::Inside);
        }

        self.found(open, First::Other);
        let entry = self.document.entries.len();
        let place = NonZeroU32::new(entry as u32);
        self.document.entries.push(Entry {
            name,
            attributes: (attributes as u32, self.document.attributes.len() as u32),
            ..Entry::default()
        });
        let parent = open.last_mut()?;
        match parent.last.replace(place?) {
            Some(last) => self.document.entries[last.get() as usize].next = place,
            None => self.document.entries[parent.entry].child = place,
        }
        if end == End::Plain {
            if open.len() > MAX_DEPTH {
                return None;
            }
            open.push(Open { entry, last: None });
        }
        Some(Tag::Inside)
    }

    /// The rest of a tag: its attributes, which go behind the `before` there are, and how it ends.
    fn attributes(&mut self, before: usize) -> Option<End> {
        let mut many = HashSet::new();
        loop {
            self.skip_space();
            if self.take(b">") {
                return Some(End::Plain);
            }
            if self.take(b"/>") {
                return Some(End::Slash);
            }
            let name = self.name()?;
            self.skip_space();
            if !self.take(b"=") {
                return None;
            }
            self.skip_space();
            let quote = self.peek().filter(|c| matches!(c, b'"' | b'\''))?;
            self.at += 1;
            let value = self.until(&[quote])?;

            let own = &self.document.attributes[before..];
            let named = name.of(self.text);
            let twice = if own.len() < FEW {
                own.iter().any(|(one, _)| one.of(self.text) == named)
            } else {
                if many.is_empty() {
                    many.extend(own.iter().map(|(one, _)| one.of(self.text)));
                }
                !many.insert(named)
            };
            if twice {
                return None;
            }
            self.document.attributes.push((name, value));
        }
    }
}

/// What a tag did.
enum Tag {
    Inside,
    EndOfDocument,
}

/// C's isspace, without a locale.
pub fn is_space(c: u8) -> bool {
    c == b' ' || (b'\t'..=b'\r').contains(&c)
}

/// Every byte of a letter outside ASCII is one of a name.
fn starts_name(c: u8) -> bool {
    c >= 0x80 || c.is_ascii_alphabetic() || c == b':' || c == b'_'
}

/// The text as it is meant: with LF as the only line end, and with the characters that `references` stand for. It ends
/// before a NUL, which a text cannot have.
fn decoded(raw: &[u8], references: bool) -> Cow<'_, [u8]> {
    let special = |&c: &u8| c == b'\r' || (c == b'&' && references);
    let Some(mut at) = raw.iter().position(special) else {
        return Cow::Borrowed(raw);
    };
    // CR LF, LF CR and CR alone are one line end each, so an LF just before is looked at again.
    at -= usize::from(at > 0 && raw[at - 1] == b'\n');
    let mut text = Vec::with_capacity(raw.len());
    text.extend_from_slice(&raw[..at]);
    while let Some(&c) = raw.get(at) {
        let next = raw.get(at + 1).copied();
        at += 1;
        match c {
            b'\r' | b'\n' => {
                at += usize::from(matches!(
                    (c, next),
                    (b'\r', Some(b'\n')) | (b'\n', Some(b'\r'))
                ));
                text.push(b'\n');
            }
            b'&' if references => match reference(&raw[at..]) {
                Some((0, _)) => break,
                Some((character, size)) => {
                    push_utf8(&mut text, character);
                    at += size;
                }
                None => text.push(b'&'),
            },
            c => text.push(c),
        }
    }
    Cow::Owned(text)
}

/// The character that a reference stands for, and its length; from behind the `&`. None: there is none.
fn reference(text: &[u8]) -> Option<(u32, usize)> {
    const NAMED: [(&[u8], u8); 5] = [
        (b"quot;", b'"'),
        (b"amp;", b'&'),
        (b"apos;", b'\''),
        (b"lt;", b'<'),
        (b"gt;", b'>'),
    ];
    let Some(number) = text.strip_prefix(b"#") else {
        let (name, character) = NAMED.iter().find(|(name, _)| text.starts_with(name))?;
        return Some(((*character).into(), name.len()));
    };
    let (digits, radix) = match number.strip_prefix(b"x") {
        Some(digits) => (digits, 16),
        None => (number, 10),
    };
    let mut character = 0u32;
    for (i, &c) in digits.iter().enumerate() {
        if c == b';' {
            return Some((character, text.len() - digits.len() + i + 1));
        }
        character = character * radix + char::from(c).to_digit(radix)?;
        if character > char::MAX.into() {
            return None;
        }
    }
    None
}

/// UTF-8, of the numbers that are no characters (surrogates) too.
fn push_utf8(text: &mut Vec<u8>, character: u32) {
    let last = |shift: u32| 0x80 | (character >> shift & 0x3f) as u8;
    match character {
        0..0x80 => text.push(character as u8),
        0x80..0x800 => text.extend([0xc0 | (character >> 6) as u8, last(0)]),
        0x800..0x10000 => text.extend([0xe0 | (character >> 12) as u8, last(6), last(0)]),
        _ => text.extend([0xf0 | (character >> 18) as u8, last(12), last(6), last(0)]),
    }
}

#[cfg(test)]
mod tests;
