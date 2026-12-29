// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy/json.h. Its Value stays C++'s own; a document crosses as its pieces, in order.

use std::ffi::c_void;

use thimsy_base::json::{self, ParseOptions, Value, WriteOptions, Writer};

use crate::{Give, Text, give};

/// A piece of a document. `text` is a string's and a key's, `integer` an int's (and a bool's, 0 or 1), `number` a
/// float's.
#[repr(C)]
pub struct Piece {
    kind: u32,
    text: Text,
    integer: i64,
    number: f64,
}

const NULL: u32 = 0;
const BOOL: u32 = 1;
const INT: u32 = 2;
const FLOAT: u32 = 3;
const STRING: u32 = 4;
const KEY: u32 = 5;
const BEGIN_ARRAY: u32 = 6;
const END_ARRAY: u32 = 7;
const BEGIN_OBJECT: u32 = 8;
const END_OBJECT: u32 = 9;

pub type TakePiece = unsafe extern "C" fn(context: *mut c_void, piece: *const Piece);

struct Sender {
    take: TakePiece,
    context: *mut c_void,
}

impl Sender {
    fn send(&self, kind: u32, text: &[u8], integer: i64, number: f64) {
        let piece = Piece {
            kind,
            text: Text::new(text),
            integer,
            number,
        };
        // SAFETY: thimsy_json_parse's caller gave the two for this; the piece outlives the call.
        unsafe { (self.take)(self.context, &piece) };
    }

    fn plain(&self, kind: u32) {
        self.send(kind, b"", 0, 0.0);
    }

    fn value(&self, value: &Value) {
        match value {
            Value::Null => self.plain(NULL),
            Value::Bool(b) => self.send(BOOL, b"", (*b).into(), 0.0),
            Value::Int(i) => self.send(INT, b"", *i, 0.0),
            Value::Float(d) => self.send(FLOAT, b"", 0, *d),
            Value::String(s) => self.send(STRING, s, 0, 0.0),
            Value::Array(elements) => {
                self.plain(BEGIN_ARRAY);
                elements.iter().for_each(|e| self.value(e));
                self.plain(END_ARRAY);
            }
            Value::Object(members) => {
                self.plain(BEGIN_OBJECT);
                for (key, value) in members {
                    self.send(KEY, key, 0, 0.0);
                    self.value(value);
                }
                self.plain(END_OBJECT);
            }
        }
    }
}

/// Gives the document's pieces to `take`, or, when it is no document, why to `error`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_json_parse(
    text: Text,
    any_bytes: bool,
    take: TakePiece,
    context: *mut c_void,
    error: Give,
    error_context: *mut c_void,
) -> bool {
    // SAFETY: the crate's rules.
    match json::parse(unsafe { text.bytes() }, ParseOptions { any_bytes }) {
        Ok(value) => {
            Sender { take, context }.value(&value);
            true
        }
        Err(why) => {
            // SAFETY: the crate's rules.
            unsafe { give(error, error_context, why.as_bytes()) };
            false
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn thimsy_json_writer_new(indent: i32, ascii_only: bool) -> *mut Writer {
    Box::into_raw(Box::new(Writer::new(WriteOptions {
        indent: indent.max(0) as usize,
        ascii_only,
    })))
}

/// The next piece. An object's or array's end belongs to its begin, and a value in an object to its key.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_json_writer_put(writer: *mut Writer, piece: *const Piece) {
    // SAFETY: the crate's rules.
    let (writer, piece) = unsafe { (&mut *writer, &*piece) };
    // SAFETY: the crate's rules.
    let text = unsafe { piece.text.bytes() };
    match piece.kind {
        BOOL => writer.bool(piece.integer != 0),
        INT => writer.int(piece.integer),
        FLOAT => writer.float(piece.number),
        STRING => writer.string(text),
        KEY => writer.key(text),
        BEGIN_ARRAY => writer.begin(b'['),
        END_ARRAY => writer.end(b']'),
        BEGIN_OBJECT => writer.begin(b'{'),
        END_OBJECT => writer.end(b'}'),
        _ => writer.null(),
    }
}

/// Gives the document to `out` and frees the writer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn thimsy_json_writer_finish(
    writer: *mut Writer,
    out: Give,
    context: *mut c_void,
) {
    // SAFETY: the crate's rules: thimsy_json_writer_new's Box, and this is its free.
    let writer = unsafe { Box::from_raw(writer) };
    // SAFETY: the crate's rules.
    unsafe { give(out, context, &writer.finish()) };
}
