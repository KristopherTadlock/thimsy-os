// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoJson.h: a small JSON reader and writer over an ordered tree. Objects keep their members in the order of the
//! file, so that a settings file stays stable when it is written back.
//!
//! The reader has the whole grammar and no more, with a limit on depth and one on the number of values. Strings are
//! bytes: what is not UTF-8 stays as it is, since it may be a file's name.

/// Deeper arrays and objects are an error: the reader, the writer and a tree's end recurse once a level.
pub const MAX_DEPTH: u32 = 256;

#[derive(Clone, Debug, Default, PartialEq)]
pub enum Value {
    #[default]
    Null,
    Bool(bool),
    Number(f64),
    String(Vec<u8>),
    Array(Vec<Value>),
    /// In the order of the file; a name can be there twice, and the first counts.
    Object(Vec<(Vec<u8>, Value)>),
}

impl Value {
    pub fn is_null(&self) -> bool {
        matches!(self, Value::Null)
    }

    pub fn is_bool(&self) -> bool {
        matches!(self, Value::Bool(_))
    }

    pub fn is_number(&self) -> bool {
        matches!(self, Value::Number(_))
    }

    pub fn is_string(&self) -> bool {
        matches!(self, Value::String(_))
    }

    pub fn is_array(&self) -> bool {
        matches!(self, Value::Array(_))
    }

    pub fn is_object(&self) -> bool {
        matches!(self, Value::Object(_))
    }

    /// An empty object.
    pub fn object() -> Value {
        Value::Object(Vec::new())
    }

    /// An empty array.
    pub fn array() -> Value {
        Value::Array(Vec::new())
    }

    pub fn string(text: impl AsRef<[u8]>) -> Value {
        Value::String(text.as_ref().to_vec())
    }

    /// An array's elements; none for anything else.
    pub fn elements(&self) -> &[Value] {
        match self {
            Value::Array(elements) => elements,
            _ => &[],
        }
    }

    /// An object's members; none for anything else.
    pub fn members(&self) -> &[(Vec<u8>, Value)] {
        match self {
            Value::Object(members) => members,
            _ => &[],
        }
    }

    pub fn find(&self, key: impl AsRef<[u8]>) -> Option<&Value> {
        let key = key.as_ref();
        self.members().iter().find(|m| m.0 == key).map(|m| &m.1)
    }

    /// The member `key`, made if it is missing. Anything but an object becomes one.
    pub fn set(&mut self, key: impl AsRef<[u8]>) -> &mut Value {
        let key = key.as_ref();
        if !self.is_object() {
            *self = Value::object();
        }
        let Value::Object(members) = self else {
            unreachable!()
        };
        let at = members.iter().position(|m| m.0 == key);
        let at = at.unwrap_or_else(|| {
            members.push((key.to_vec(), Value::Null));
            members.len() - 1
        });
        &mut members[at].1
    }

    /// A string's bytes, or `default` for anything else.
    pub fn as_str<'a>(&'a self, default: &'a [u8]) -> &'a [u8] {
        match self {
            Value::String(text) => text,
            _ => default,
        }
    }

    pub fn as_f64(&self, default: f64) -> f64 {
        match self {
            Value::Number(number) => *number,
            Value::Bool(b) => f64::from(u8::from(*b)),
            _ => default,
        }
    }

    /// A number as an int, held to an int's range; `default` for anything else and for NaN.
    pub fn as_i32(&self, default: i32) -> i32 {
        match self {
            Value::Number(number) if !number.is_nan() => *number as i32,
            _ => default,
        }
    }

    pub fn as_bool(&self, default: bool) -> bool {
        match self {
            Value::Bool(b) => *b,
            Value::Number(number) => *number != 0.0,
            _ => default,
        }
    }

    /// The member `key` as a string; `default` when it is missing or something else, as with the next two.
    pub fn get_str<'a>(&'a self, key: impl AsRef<[u8]>, default: &'a [u8]) -> &'a [u8] {
        self.find(key).map_or(default, |v| v.as_str(default))
    }

    pub fn get_i32(&self, key: impl AsRef<[u8]>, default: i32) -> i32 {
        self.find(key).map_or(default, |v| v.as_i32(default))
    }

    pub fn get_bool(&self, key: impl AsRef<[u8]>, default: bool) -> bool {
        self.find(key).map_or(default, |v| v.as_bool(default))
    }
}

/// The document in `text`, of at most `max_values` values; None when it is no JSON, is too deep or has too many. A UTF-8
/// byte order mark in front is skipped: Windows editors write one.
pub fn parse(text: &[u8], max_values: usize) -> Option<Value> {
    let (value, whole) = parse_start(text, max_values);
    whole.then_some(value)
}

/// As [`parse`], and for a text that fails with what was read of its outermost value until then: C++ callers that do not
/// look at the answer have always got that.
pub fn parse_start(text: &[u8], max_values: usize) -> (Value, bool) {
    let mut parser = Parser {
        rest: text.strip_prefix(b"\xef\xbb\xbf").unwrap_or(text),
        left: max_values,
        depth: 0,
    };
    let mut value = Value::Null;
    let whole = parser.value(&mut value).is_some() && {
        parser.skip_space();
        parser.rest.is_empty()
    };
    (value, whole)
}

struct Parser<'a> {
    rest: &'a [u8],
    /// Values still allowed.
    left: usize,
    depth: u32,
}

/// Every step gives None where the text is no JSON.
impl Parser<'_> {
    fn skip_space(&mut self) {
        let space = |c: &&u8| matches!(c, b' ' | b'\t' | b'\n' | b'\r');
        let count = self.rest.iter().take_while(space).count();
        self.rest = &self.rest[count..];
    }

    fn next(&mut self) -> Option<u8> {
        let (first, rest) = self.rest.split_first()?;
        self.rest = rest;
        Some(*first)
    }

    fn take(&mut self, text: &[u8]) -> Option<()> {
        self.rest = self.rest.strip_prefix(text)?;
        Some(())
    }

    fn value(&mut self, out: &mut Value) -> Option<()> {
        self.skip_space();
        let first = *self.rest.first()?;
        self.left = self.left.checked_sub(1)?;
        match first {
            b'{' | b'[' => {
                if self.depth >= MAX_DEPTH {
                    return None;
                }
                self.depth += 1;
                let done = if first == b'{' {
                    self.object(out)
                } else {
                    self.array(out)
                };
                self.depth -= 1;
                done
            }
            b'"' => {
                let mut text = Vec::new();
                let done = self.string(&mut text);
                *out = Value::String(text);
                done
            }
            b't' => self.take(b"true").map(|()| *out = Value::Bool(true)),
            b'f' => self.take(b"false").map(|()| *out = Value::Bool(false)),
            b'n' => self.take(b"null"),
            _ => self.number().map(|number| *out = Value::Number(number)),
        }
    }

    /// `-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?` and nothing else.
    fn number(&mut self) -> Option<f64> {
        let start = self.rest;
        let _ = self.take(b"-");
        if self.take(b"0").is_none() {
            self.digits()?;
        }
        if self.take(b".").is_some() {
            self.digits()?;
        }
        if let Some(b'e' | b'E') = self.rest.first() {
            self.rest = &self.rest[1..];
            if let Some(b'+' | b'-') = self.rest.first() {
                self.rest = &self.rest[1..];
            }
            self.digits()?;
        }
        let text = &start[..start.len() - self.rest.len()];
        std::str::from_utf8(text).ok()?.parse().ok()
    }

    /// One digit or more.
    fn digits(&mut self) -> Option<()> {
        let count = self.rest.iter().take_while(|c| c.is_ascii_digit()).count();
        self.rest = &self.rest[count..];
        (count > 0).then_some(())
    }

    fn string(&mut self, out: &mut Vec<u8>) -> Option<()> {
        self.take(b"\"")?;
        loop {
            let plain = self
                .rest
                .iter()
                .position(|c| matches!(c, b'"' | b'\\'))
                .unwrap_or(self.rest.len());
            out.extend_from_slice(&self.rest[..plain]);
            self.rest = &self.rest[plain..];
            if self.next()? == b'"' {
                return Some(());
            }
            out.push(match self.next()? {
                c @ (b'"' | b'\\' | b'/') => c,
                b'b' => 0x08,
                b'f' => 0x0c,
                b'n' => b'\n',
                b'r' => b'\r',
                b't' => b'\t',
                b'u' => {
                    let c = self.escaped_char()?;
                    out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
                    continue;
                }
                _ => return None,
            });
        }
    }

    /// What follows `\u`. Half a surrogate pair is no character and becomes U+FFFD; the rest of the document is kept.
    fn escaped_char(&mut self) -> Option<char> {
        let first = self.hex4()?;
        if (0xd800..0xdc00).contains(&first)
            && self.rest.len() >= 6
            && self.rest.starts_with(b"\\u")
        {
            let before = self.rest;
            self.rest = &self.rest[2..];
            let second = self.hex4()?;
            if (0xdc00..0xe000).contains(&second) {
                return char::from_u32(0x10000 + ((first - 0xd800) << 10 | (second - 0xdc00)));
            }
            // The next escape is read on its own.
            self.rest = before;
        }
        Some(char::from_u32(first).unwrap_or(char::REPLACEMENT_CHARACTER))
    }

    fn hex4(&mut self) -> Option<u32> {
        let (digits, rest) = self.rest.split_at_checked(4)?;
        let mut code = 0;
        for digit in digits {
            code = code << 4 | char::from(*digit).to_digit(16)?;
        }
        self.rest = rest;
        Some(code)
    }

    /// After an element or a member: Some(true) when another follows, Some(false) at the end.
    fn more(&mut self, close: u8) -> Option<bool> {
        self.skip_space();
        match self.next()? {
            b',' => Some(true),
            c if c == close => Some(false),
            _ => None,
        }
    }

    fn array(&mut self, out: &mut Value) -> Option<()> {
        self.take(b"[")?;
        *out = Value::array();
        let Value::Array(elements) = out else {
            unreachable!()
        };
        self.skip_space();
        if self.take(b"]").is_some() {
            return Some(());
        }
        loop {
            let mut element = Value::Null;
            self.value(&mut element)?;
            elements.push(element);
            if !self.more(b']')? {
                return Some(());
            }
        }
    }

    fn object(&mut self, out: &mut Value) -> Option<()> {
        self.take(b"{")?;
        *out = Value::object();
        let Value::Object(members) = out else {
            unreachable!()
        };
        self.skip_space();
        if self.take(b"}").is_some() {
            return Some(());
        }
        loop {
            self.skip_space();
            let mut key = Vec::new();
            self.string(&mut key)?;
            self.skip_space();
            self.take(b":")?;
            let mut value = Value::Null;
            self.value(&mut value)?;
            members.push((key, value));
            if !self.more(b'}')? {
                return Some(());
            }
        }
    }
}

/// `value` as text. Pretty: a member or an element a line, each level two spaces further in, and a line's end at the end;
/// else as short as it can be. A number that JSON has no form for (NaN, an infinity) is null. A string's bytes are
/// written as they are.
pub fn serialize(value: &Value, pretty: bool) -> Vec<u8> {
    let mut out = Vec::new();
    write(&mut out, value, pretty.then_some(0));
    if pretty {
        out.push(b'\n');
    }
    out
}

/// `level`: how far in the value is when it is written pretty.
fn write(out: &mut Vec<u8>, value: &Value, level: Option<usize>) {
    match value {
        Value::Null => out.extend_from_slice(b"null"),
        Value::Bool(b) => out.extend_from_slice(if *b { b"true" } else { b"false" }),
        Value::Number(number) => write_number(out, *number),
        Value::String(text) => write_string(out, text),
        Value::Array(elements) => {
            write_all(out, elements, b"[]", level, |out, element, inner| {
                write(out, element, inner);
            });
        }
        Value::Object(members) => {
            write_all(out, members, b"{}", level, |out, (key, value), inner| {
                write_string(out, key);
                out.extend_from_slice(if inner.is_some() { b": " } else { b":" });
                write(out, value, inner);
            });
        }
    }
}

fn write_all<T>(
    out: &mut Vec<u8>,
    all: &[T],
    brackets: &[u8; 2],
    level: Option<usize>,
    one: impl Fn(&mut Vec<u8>, &T, Option<usize>),
) {
    let new_line = |out: &mut Vec<u8>, level: Option<usize>| {
        if let Some(level) = level {
            out.push(b'\n');
            out.resize(out.len() + 2 * level, b' ');
        }
    };
    out.push(brackets[0]);
    let inner = level.map(|l| l + 1);
    for (i, item) in all.iter().enumerate() {
        if i > 0 {
            out.push(b',');
        }
        new_line(out, inner);
        one(out, item, inner);
    }
    if !all.is_empty() {
        new_line(out, level);
    }
    out.push(brackets[1]);
}

fn write_string(out: &mut Vec<u8>, text: &[u8]) {
    out.push(b'"');
    for &c in text {
        match c {
            b'"' => out.extend_from_slice(b"\\\""),
            b'\\' => out.extend_from_slice(b"\\\\"),
            0x08 => out.extend_from_slice(b"\\b"),
            0x0c => out.extend_from_slice(b"\\f"),
            b'\n' => out.extend_from_slice(b"\\n"),
            b'\r' => out.extend_from_slice(b"\\r"),
            b'\t' => out.extend_from_slice(b"\\t"),
            0..0x20 => out.extend_from_slice(format!("\\u{c:04x}").as_bytes()),
            _ => out.push(c),
        }
    }
    out.push(b'"');
}

/// A whole number without a point, up to 1e15; anything else as C's `%.6g`.
fn write_number(out: &mut Vec<u8>, number: f64) {
    let text = if !number.is_finite() {
        "null".into()
    } else if number.abs() < 1e15 && number == number.trunc() {
        (number as i64).to_string()
    } else {
        crate::number::general(number, 6)
    };
    out.extend_from_slice(text.as_bytes());
}

/// `text` with U+FFFD for each byte that is no part of a UTF-8 character: for text that another program shows and reads
/// strictly (a song's old Latin-1 tag), never for a file's path.
pub fn utf8_text(text: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    for chunk in text.utf8_chunks() {
        out.extend_from_slice(chunk.valid().as_bytes());
        for _ in chunk.invalid() {
            out.extend_from_slice("\u{fffd}".as_bytes());
        }
    }
    out
}

/// A tree crosses as each value's type and what is in it, as nano/NanoJson.cpp writes and reads it.
impl crate::wire::Put for Value {
    fn put(&self, out: &mut crate::wire::Out) {
        match self {
            Value::Null => out.put(0u8),
            Value::Bool(b) => out.put((1u8, b)),
            Value::Number(number) => out.put((2u8, number)),
            Value::String(text) => out.put((3u8, text)),
            Value::Array(elements) => out.put((4u8, elements)),
            Value::Object(members) => out.put((5u8, members)),
        }
    }
}

impl crate::wire::Get<'_> for Value {
    fn get(from: &mut crate::wire::In) -> Self {
        match from.get::<u8>() {
            0 => Value::Null,
            1 => Value::Bool(from.get()),
            2 => Value::Number(from.get()),
            3 => Value::String(from.get()),
            4 => Value::Array(from.get()),
            5 => Value::Object(from.get()),
            other => panic!("wire: {other} is no JSON type"),
        }
    }
}

impl crate::wire::Element for Value {}

#[cfg(test)]
mod tests;
