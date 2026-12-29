// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A small, strict JSON (RFC 8259) reader and writer for device.json, install.json and volumes.json. Objects
//! keep their members in file order. The reader rejects what the RFC does not allow: comments, trailing
//! commas, single quotes, control characters in strings, invalid UTF-8, lone surrogates in \u escapes, leading
//! zeros, duplicate keys, and nesting deeper than 256. A UTF-8 byte order mark before the document is skipped:
//! Windows editors put one into files people edit.

#[derive(Clone, Debug, Default)]
pub enum Value {
    #[default]
    Null,
    Bool(bool),
    /// An integral number that fits an i64
    Int(i64),
    /// Any other number
    Float(f64),
    /// Its bytes: UTF-8 unless read with [`ParseOptions::any_bytes`]
    String(Vec<u8>),
    Array(Vec<Value>),
    Object(Vec<(Vec<u8>, Value)>),
}

static NULL: Value = Value::Null;

impl Value {
    pub fn is_null(&self) -> bool {
        matches!(self, Value::Null)
    }

    /// The value; `default` when it is no bool, as with the other as_* functions.
    pub fn as_bool(&self, default: bool) -> bool {
        match self {
            Value::Bool(b) => *b,
            _ => default,
        }
    }

    /// Integral numbers only.
    pub fn as_int(&self) -> Option<i64> {
        match self {
            Value::Int(i) => Some(*i),
            _ => None,
        }
    }

    pub fn as_f64(&self) -> Option<f64> {
        match self {
            Value::Int(i) => Some(*i as f64),
            Value::Float(d) => Some(*d),
            _ => None,
        }
    }

    /// A string's bytes.
    pub fn as_bytes(&self) -> Option<&[u8]> {
        match self {
            Value::String(s) => Some(s),
            _ => None,
        }
    }

    /// The elements of an array; none for anything else.
    pub fn elements(&self) -> &[Value] {
        match self {
            Value::Array(a) => a,
            _ => &[],
        }
    }

    /// The members of an object; none for anything else.
    pub fn members(&self) -> &[(Vec<u8>, Value)] {
        match self {
            Value::Object(o) => o,
            _ => &[],
        }
    }

    /// An object's member.
    pub fn find(&self, key: &[u8]) -> Option<&Value> {
        self.members().iter().find(|m| m.0 == key).map(|m| &m.1)
    }

    /// Replaces or appends an object's member; turns a null into an object. Anything else stays as it is.
    pub fn set(&mut self, key: &str, value: impl Into<Value>) {
        if self.is_null() {
            *self = Value::Object(Vec::new());
        }
        if let Value::Object(members) = self {
            let value = value.into();
            match members.iter_mut().find(|m| m.0 == key.as_bytes()) {
                Some(member) => member.1 = value,
                None => members.push((key.into(), value)),
            }
        }
    }
}

/// An object's member; null when it is missing, or when this is no object.
impl std::ops::Index<&str> for Value {
    type Output = Value;
    fn index(&self, key: &str) -> &Value {
        self.find(key.as_bytes()).unwrap_or(&NULL)
    }
}

/// An integer and a float are equal when their values are.
impl PartialEq for Value {
    fn eq(&self, other: &Value) -> bool {
        match (self, other) {
            (Value::Null, Value::Null) => true,
            (Value::Bool(a), Value::Bool(b)) => a == b,
            (Value::Int(a), Value::Int(b)) => a == b,
            (Value::Int(_) | Value::Float(_), Value::Int(_) | Value::Float(_)) => {
                self.as_f64() == other.as_f64()
            }
            (Value::String(a), Value::String(b)) => a == b,
            (Value::Array(a), Value::Array(b)) => a == b,
            (Value::Object(a), Value::Object(b)) => a == b,
            _ => false,
        }
    }
}

macro_rules! from {
    ($($t:ty: $v:ident => $e:expr;)*) => {
        $(impl From<$t> for Value { fn from($v: $t) -> Value { $e } })*
    };
}
from! {
    bool: b => Value::Bool(b);
    i64: i => Value::Int(i);
    i32: i => Value::Int(i.into());
    u32: i => Value::Int(i.into());
    f64: d => Value::Float(d);
    &str: s => Value::String(s.into());
    &[u8]: s => Value::String(s.into());
    String: s => Value::String(s.into());
    Vec<u8>: s => Value::String(s);
    Vec<Value>: a => Value::Array(a);
}

/// Appends a code point's UTF-8; surrogates never get here.
fn push_char(out: &mut Vec<u8>, code: u32) {
    let c = char::from_u32(code).unwrap_or(char::REPLACEMENT_CHARACTER);
    out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
}

/// The first character of `text` and its length in bytes; None and 1 for an invalid, overlong or surrogate
/// sequence.
fn decode(text: &[u8]) -> (Option<char>, usize) {
    let length = match text[0] {
        0..=0x7f => 1,
        0xc0..=0xdf => 2,
        0xe0..=0xef => 3,
        0xf0..=0xf7 => 4,
        _ => return (None, 1),
    };
    let one = text
        .get(..length)
        .and_then(|bytes| std::str::from_utf8(bytes).ok())
        .and_then(|s| s.chars().next());
    (one, if one.is_some() { length } else { 1 })
}

// ---- reading -----------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, Default)]
pub struct ParseOptions {
    /// Strings may hold bytes that are no UTF-8, and keep them. For launch.json, whose strings are file names
    /// as the file system has them (an ext4 drive or a network share can hold a Latin-1 name).
    pub any_bytes: bool,
}

const MAX_DEPTH: u32 = 256;

type Why = &'static str;

struct Parser<'a> {
    text: &'a [u8],
    any_bytes: bool,
    at: usize,
}

/// Reads a whole document. An error is "line L, column C: why".
pub fn parse(text: &[u8], options: ParseOptions) -> Result<Value, String> {
    let mut parser = Parser {
        text,
        any_bytes: options.any_bytes,
        at: if text.starts_with(b"\xef\xbb\xbf") {
            3
        } else {
            0
        },
    };
    parser.document().map_err(|why| {
        let before = &text[..parser.at.min(text.len())];
        let line = before.iter().filter(|&&c| c == b'\n').count() + 1;
        let line_start = before
            .iter()
            .rposition(|&c| c == b'\n')
            .map_or(0, |n| n + 1);
        format!(
            "line {line}, column {}: {why}",
            before.len() - line_start + 1
        )
    })
}

impl Parser<'_> {
    fn peek(&self) -> Option<u8> {
        self.text.get(self.at).copied()
    }

    /// Goes past `c` if it is next.
    fn take(&mut self, c: u8) -> bool {
        let there = self.peek() == Some(c);
        self.at += usize::from(there);
        there
    }

    fn skip_space(&mut self) {
        while matches!(self.peek(), Some(b' ' | b'\t' | b'\n' | b'\r')) {
            self.at += 1;
        }
    }

    fn skip_digits(&mut self) -> bool {
        let start = self.at;
        while self.peek().is_some_and(|c| c.is_ascii_digit()) {
            self.at += 1;
        }
        self.at > start
    }

    fn document(&mut self) -> Result<Value, Why> {
        self.skip_space();
        let value = self.value(0)?;
        self.skip_space();
        if self.at != self.text.len() {
            return Err("unexpected text after the document");
        }
        Ok(value)
    }

    fn value(&mut self, depth: u32) -> Result<Value, Why> {
        if depth > MAX_DEPTH {
            return Err("nesting too deep");
        }
        match self.peek().ok_or("unexpected end of input")? {
            b'n' => self.literal("null", Value::Null),
            b't' => self.literal("true", Value::Bool(true)),
            b'f' => self.literal("false", Value::Bool(false)),
            b'"' => self.string().map(Value::String),
            b'[' => self.array(depth),
            b'{' => self.object(depth),
            b'-' | b'0'..=b'9' => self.number(),
            _ => Err("unexpected character"),
        }
    }

    fn literal(&mut self, word: &str, value: Value) -> Result<Value, Why> {
        if !self.text[self.at..].starts_with(word.as_bytes()) {
            return Err("invalid literal");
        }
        self.at += word.len();
        Ok(value)
    }

    fn array(&mut self, depth: u32) -> Result<Value, Why> {
        self.at += 1;
        let mut elements = Vec::new();
        self.skip_space();
        if self.take(b']') {
            return Ok(Value::Array(elements));
        }
        loop {
            self.skip_space();
            elements.push(self.value(depth + 1)?);
            self.skip_space();
            if self.take(b',') {
                self.skip_space();
                if self.peek() == Some(b']') {
                    return Err("trailing comma in array");
                }
            } else if self.take(b']') {
                return Ok(Value::Array(elements));
            } else if self.peek().is_none() {
                return Err("unterminated array");
            } else {
                return Err("expected ',' or ']'");
            }
        }
    }

    fn object(&mut self, depth: u32) -> Result<Value, Why> {
        self.at += 1;
        let mut members: Vec<(Vec<u8>, Value)> = Vec::new();
        self.skip_space();
        if self.take(b'}') {
            return Ok(Value::Object(members));
        }
        loop {
            self.skip_space();
            match self.peek() {
                Some(b'"') => {}
                None => return Err("unterminated object"),
                Some(b'}') => return Err("trailing comma in object"),
                Some(_) => return Err("expected a string key"),
            }
            let key_at = self.at;
            let key = self.string()?;
            if members.iter().any(|m| m.0 == key) {
                self.at = key_at;
                return Err("duplicate key");
            }
            self.skip_space();
            if !self.take(b':') {
                return Err("expected ':'");
            }
            self.skip_space();
            members.push((key, self.value(depth + 1)?));
            self.skip_space();
            if self.take(b',') {
                continue;
            } else if self.take(b'}') {
                return Ok(Value::Object(members));
            } else if self.peek().is_none() {
                return Err("unterminated object");
            }
            return Err("expected ',' or '}'");
        }
    }

    fn hex4(&mut self) -> Result<u32, Why> {
        let digits = self
            .text
            .get(self.at..self.at + 4)
            .ok_or("short \\u escape")?;
        let mut code = 0;
        for &c in digits {
            let digit = char::from(c).to_digit(16);
            code = code << 4 | digit.ok_or("bad hex digit in \\u escape")?;
        }
        self.at += 4;
        Ok(code)
    }

    /// What follows "\u".
    fn escaped_code(&mut self) -> Result<u32, Why> {
        const LONE_HIGH: Why = "lone high surrogate in \\u escape";
        let code = self.hex4()?;
        match code {
            0xdc00..=0xdfff => Err("lone low surrogate in \\u escape"),
            0xd800..=0xdbff => {
                if !self.text[self.at..].starts_with(b"\\u") {
                    return Err(LONE_HIGH);
                }
                self.at += 2;
                match self.hex4()? {
                    low @ 0xdc00..=0xdfff => Ok(0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00)),
                    _ => Err(LONE_HIGH),
                }
            }
            _ => Ok(code),
        }
    }

    fn string(&mut self) -> Result<Vec<u8>, Why> {
        self.at += 1;
        let mut out = Vec::new();
        loop {
            match self.peek().ok_or("unterminated string")? {
                b'"' => {
                    self.at += 1;
                    return Ok(out);
                }
                0..=0x1f => return Err("control character in string"),
                b'\\' => {
                    self.at += 1;
                    let c = self.peek().ok_or("unterminated escape")?;
                    let plain = match c {
                        b'"' | b'\\' | b'/' => c,
                        b'b' => 8,
                        b'f' => 12,
                        b'n' => b'\n',
                        b'r' => b'\r',
                        b't' => b'\t',
                        b'u' => {
                            self.at += 1;
                            let code = self.escaped_code()?;
                            push_char(&mut out, code);
                            continue;
                        }
                        _ => return Err("invalid escape"),
                    };
                    self.at += 1;
                    out.push(plain);
                }
                _ => {
                    let rest = &self.text[self.at..];
                    let (one, length) = decode(rest);
                    if one.is_none() && !self.any_bytes {
                        return Err("invalid UTF-8 in string");
                    }
                    out.extend_from_slice(&rest[..length]);
                    self.at += length;
                }
            }
        }
    }

    fn number(&mut self) -> Result<Value, Why> {
        let start = self.at;
        self.take(b'-');
        match self.peek() {
            Some(b'0') => {
                self.at += 1;
                if self.peek().is_some_and(|c| c.is_ascii_digit()) {
                    return Err("leading zero in number");
                }
            }
            Some(b'1'..=b'9') => {
                self.skip_digits();
            }
            _ => return Err("bad number"),
        }
        let mut integral = true;
        if self.take(b'.') {
            integral = false;
            if !self.skip_digits() {
                return Err("bad fraction in number");
            }
        }
        if matches!(self.peek(), Some(b'e' | b'E')) {
            integral = false;
            self.at += 1;
            if matches!(self.peek(), Some(b'+' | b'-')) {
                self.at += 1;
            }
            if !self.skip_digits() {
                return Err("bad exponent in number");
            }
        }
        let text = std::str::from_utf8(&self.text[start..self.at]).map_err(|_| "bad number")?;
        if integral && let Ok(i) = text.parse() {
            return Ok(Value::Int(i));
        }
        match text.parse::<f64>() {
            Ok(d) if d.is_finite() => Ok(Value::Float(d)),
            _ => {
                self.at = start;
                Err("number out of range")
            }
        }
    }
}

// ---- writing -----------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, Default)]
pub struct WriteOptions {
    /// 0: compact; n: pretty, n spaces per level, "key": value
    pub indent: usize,
    /// \u-escape everything outside ASCII (surrogate pairs above U+FFFF)
    pub ascii_only: bool,
}

/// Writes a document. Non-finite numbers are written as null. Strings are expected to be UTF-8: other bytes are
/// written as they are, which only a reader with `any_bytes` takes; with `ascii_only`, as U+FFFD.
pub fn write(value: &Value, options: WriteOptions) -> Vec<u8> {
    let mut writer = Writer::new(options);
    writer.value(value);
    writer.finish()
}

/// Writes a document piece by piece.
#[derive(Debug, Default)]
pub struct Writer {
    out: Vec<u8>,
    options: WriteOptions,
    /// For each array and object that is open: whether it has something in it
    open: Vec<bool>,
    after_key: bool,
}

impl Writer {
    pub fn new(options: WriteOptions) -> Self {
        Self {
            options,
            ..Self::default()
        }
    }

    pub fn finish(self) -> Vec<u8> {
        self.out
    }

    fn new_line(&mut self) {
        if self.options.indent > 0 {
            self.out.push(b'\n');
            let spaces = self.options.indent * self.open.len();
            self.out.resize(self.out.len() + spaces, b' ');
        }
    }

    /// What goes before an element or a key.
    fn next(&mut self) {
        if std::mem::take(&mut self.after_key) {
            return;
        }
        if let Some(filled) = self.open.last_mut() {
            if std::mem::replace(filled, true) {
                self.out.push(b',');
            }
            self.new_line();
        }
    }

    pub fn null(&mut self) {
        self.next();
        self.out.extend_from_slice(b"null");
    }

    pub fn bool(&mut self, b: bool) {
        self.next();
        self.out
            .extend_from_slice(if b { b"true" } else { b"false" });
    }

    pub fn int(&mut self, i: i64) {
        self.next();
        self.out.extend_from_slice(i.to_string().as_bytes());
    }

    pub fn float(&mut self, d: f64) {
        self.next();
        let text = if d.is_finite() {
            shortest(d)
        } else {
            "null".to_owned()
        };
        self.out.extend_from_slice(text.as_bytes());
    }

    pub fn string(&mut self, s: &[u8]) {
        self.next();
        self.quoted(s);
    }

    pub fn key(&mut self, key: &[u8]) {
        self.next();
        self.quoted(key);
        self.out
            .extend_from_slice(if self.options.indent > 0 { b": " } else { b":" });
        self.after_key = true;
    }

    /// `[` or `{`.
    pub fn begin(&mut self, bracket: u8) {
        self.next();
        self.out.push(bracket);
        self.open.push(false);
    }

    /// `]` or `}`.
    pub fn end(&mut self, bracket: u8) {
        if self.open.pop() == Some(true) {
            self.new_line();
        }
        self.out.push(bracket);
    }

    pub fn value(&mut self, value: &Value) {
        match value {
            Value::Null => self.null(),
            Value::Bool(b) => self.bool(*b),
            Value::Int(i) => self.int(*i),
            Value::Float(d) => self.float(*d),
            Value::String(s) => self.string(s),
            Value::Array(elements) => {
                self.begin(b'[');
                elements.iter().for_each(|e| self.value(e));
                self.end(b']');
            }
            Value::Object(members) => {
                self.begin(b'{');
                for (key, value) in members {
                    self.key(key);
                    self.value(value);
                }
                self.end(b'}');
            }
        }
    }

    fn escaped(&mut self, unit: u32) {
        self.out
            .extend_from_slice(format!("\\u{unit:04x}").as_bytes());
    }

    fn quoted(&mut self, text: &[u8]) {
        self.out.push(b'"');
        let mut rest = text;
        while let Some(&c) = rest.first() {
            let mut length = 1;
            match c {
                b'"' => self.out.extend_from_slice(b"\\\""),
                b'\\' => self.out.extend_from_slice(b"\\\\"),
                8 => self.out.extend_from_slice(b"\\b"),
                12 => self.out.extend_from_slice(b"\\f"),
                b'\n' => self.out.extend_from_slice(b"\\n"),
                b'\r' => self.out.extend_from_slice(b"\\r"),
                b'\t' => self.out.extend_from_slice(b"\\t"),
                0..=0x1f | 0x7f => self.escaped(c.into()),
                0x80.. if self.options.ascii_only => {
                    let one;
                    (one, length) = decode(rest);
                    let one = one.unwrap_or(char::REPLACEMENT_CHARACTER);
                    for unit in one.encode_utf16(&mut [0; 2]) {
                        self.escaped((*unit).into());
                    }
                }
                _ => self.out.push(c),
            }
            rest = &rest[length..];
        }
        self.out.push(b'"');
    }
}

/// The number with the fewest of 15 to 17 digits that reads back the same. As in C++, what is too large counts as the
/// largest number there is: f64::MAX alone is written with 15 digits, which no reader takes.
fn shortest(d: f64) -> String {
    let reads_back = |text: &String| {
        text.parse()
            .is_ok_and(|read: f64| read.clamp(f64::MIN, f64::MAX) == d)
    };
    (15..17)
        .map(|digits| general(d, digits))
        .find(reads_back)
        .unwrap_or_else(|| general(d, 17))
}

/// C's "%.*g": what the files in use have, so that one written again has not changed.
fn general(d: f64, digits: usize) -> String {
    let scientific = format!("{:.*e}", digits - 1, d);
    let (mantissa, exponent) = scientific.split_once('e').unwrap_or((&scientific, "0"));
    let exponent: i32 = exponent.parse().unwrap_or(0);
    let trimmed = |s: &str| match s.contains('.') {
        true => s.trim_end_matches('0').trim_end_matches('.').to_owned(),
        false => s.to_owned(),
    };
    if exponent < -4 || exponent >= digits as i32 {
        let sign = if exponent < 0 { '-' } else { '+' };
        format!("{}e{sign}{:02}", trimmed(mantissa), exponent.abs())
    } else {
        trimmed(&format!(
            "{d:.*}",
            (digits as i32 - 1 - exponent).max(0) as usize
        ))
    }
}
