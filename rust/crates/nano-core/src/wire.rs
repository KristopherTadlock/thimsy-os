// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! How values cross between Nano's C++ and its Rust: written one after another into one run of bytes, which the other
//! side reads in the same order. nano/NanoFfiWire.h is the C++ half and has the same kinds.
//!
//! Each value has a byte in front that says its kind, so that two sides that differ stop at once and say where, and
//! never read one value as another. Both sides are this repository's: a difference is a fault in it, not an input's,
//! and ends the program.

use std::collections::BTreeMap;

/// The kinds, as nano/NanoFfiWire.h has them.
mod kind {
    pub const BOOL: u8 = 1;
    pub const INT: u8 = 2;
    pub const FLOAT: u8 = 3;
    pub const BYTES: u8 = 4;
    pub const LIST: u8 = 5;
    pub const NOTHING: u8 = 6;
    pub const SOMETHING: u8 = 7;
}

/// What is written.
#[derive(Default)]
pub struct Out {
    bytes: Vec<u8>,
}

impl Out {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn put(&mut self, value: impl Put) {
        value.put(self);
    }

    /// The head of a list: `count` elements follow.
    pub fn list(&mut self, count: usize) {
        self.word(kind::LIST, count as u64);
    }

    pub fn into_bytes(self) -> Vec<u8> {
        self.bytes
    }

    fn word(&mut self, kind: u8, word: u64) {
        let mut one = [kind; 9];
        one[1..].copy_from_slice(&word.to_le_bytes());
        self.bytes.extend_from_slice(&one);
    }
}

/// What is read.
pub struct In<'a> {
    rest: &'a [u8],
}

impl<'a> In<'a> {
    pub fn new(bytes: &'a [u8]) -> Self {
        Self { rest: bytes }
    }

    pub fn get<T: Get<'a>>(&mut self) -> T {
        T::get(self)
    }

    /// The head of a list: how many elements follow.
    pub fn list(&mut self) -> usize {
        self.word(kind::LIST) as usize
    }

    /// Everything was read. Panics when it was not: the two sides differ.
    pub fn end(&self) {
        assert!(self.rest.is_empty(), "wire: more values than are read");
    }

    fn take(&mut self, count: usize) -> &'a [u8] {
        let (one, rest) = self
            .rest
            .split_at_checked(count)
            .expect("wire: fewer values than are read");
        self.rest = rest;
        one
    }

    fn kind(&mut self) -> u8 {
        self.take(1)[0]
    }

    fn word(&mut self, kind: u8) -> u64 {
        let found = self.kind();
        assert_eq!(found, kind, "wire: another kind of value than is read");
        let mut word = [0; 8];
        word.copy_from_slice(self.take(8));
        u64::from_le_bytes(word)
    }
}

/// A value that can be written.
pub trait Put {
    fn put(&self, out: &mut Out);
}

/// A value that can be read; `'a` for one that borrows from what is read.
pub trait Get<'a>: Sized {
    fn get(from: &mut In<'a>) -> Self;
}

impl<T: Put + ?Sized> Put for &T {
    fn put(&self, out: &mut Out) {
        (**self).put(out);
    }
}

macro_rules! ints {
    ($($t:ty)*) => { $(
        impl Put for $t {
            fn put(&self, out: &mut Out) {
                // Two's complement: a negative one comes back as itself.
                out.word(kind::INT, *self as i64 as u64);
            }
        }
        impl Get<'_> for $t {
            fn get(from: &mut In) -> Self {
                let word = from.word(kind::INT) as i64;
                let value = word as $t;
                assert_eq!(value as i64, word, "wire: a number that does not fit");
                value
            }
        }
    )* };
}
ints!(i8 u8 i16 u16 i32 u32 i64 u64 usize);

impl Put for bool {
    fn put(&self, out: &mut Out) {
        out.bytes.extend_from_slice(&[kind::BOOL, (*self).into()]);
    }
}

impl Get<'_> for bool {
    fn get(from: &mut In) -> Self {
        assert_eq!(
            from.kind(),
            kind::BOOL,
            "wire: another kind of value than a bool"
        );
        from.kind() != 0
    }
}

impl Put for f64 {
    fn put(&self, out: &mut Out) {
        out.word(kind::FLOAT, self.to_bits());
    }
}

impl Get<'_> for f64 {
    fn get(from: &mut In) -> Self {
        f64::from_bits(from.word(kind::FLOAT))
    }
}

impl Put for f32 {
    fn put(&self, out: &mut Out) {
        out.word(kind::FLOAT, f64::from(*self).to_bits());
    }
}

impl Get<'_> for f32 {
    fn get(from: &mut In) -> Self {
        f64::get(from) as f32
    }
}

impl Put for [u8] {
    fn put(&self, out: &mut Out) {
        out.word(kind::BYTES, self.len() as u64);
        out.bytes.extend_from_slice(self);
    }
}

impl<'a> Get<'a> for &'a [u8] {
    fn get(from: &mut In<'a>) -> Self {
        let count = from.word(kind::BYTES);
        from.take(count as usize)
    }
}

impl Put for str {
    fn put(&self, out: &mut Out) {
        self.as_bytes().put(out);
    }
}

impl Put for String {
    fn put(&self, out: &mut Out) {
        self.as_bytes().put(out);
    }
}

/// Text and other bytes, whole. A list of other things is a [`List`].
impl Put for Vec<u8> {
    fn put(&self, out: &mut Out) {
        self.as_slice().put(out);
    }
}

impl Get<'_> for Vec<u8> {
    fn get(from: &mut In) -> Self {
        <&[u8]>::get(from).to_vec()
    }
}

/// A type that a list can hold: every one but `u8`, whose lists are bytes.
pub trait Element {}

impl<T: Put + Element> Put for [T] {
    fn put(&self, out: &mut Out) {
        out.list(self.len());
        for one in self {
            one.put(out);
        }
    }
}

impl<T: Put + Element> Put for Vec<T> {
    fn put(&self, out: &mut Out) {
        self.as_slice().put(out);
    }
}

impl<'a, T: Get<'a> + Element> Get<'a> for Vec<T> {
    fn get(from: &mut In<'a>) -> Self {
        (0..from.list()).map(|_| T::get(from)).collect()
    }
}

/// A list of its pairs.
impl<K: Put, V: Put> Put for BTreeMap<K, V> {
    fn put(&self, out: &mut Out) {
        out.list(self.len());
        for pair in self {
            out.put(pair);
        }
    }
}

impl<'a, K: Get<'a> + Ord, V: Get<'a>> Get<'a> for BTreeMap<K, V> {
    fn get(from: &mut In<'a>) -> Self {
        (0..from.list()).map(|_| from.get()).collect()
    }
}

macro_rules! elements {
    ($($t:ty)*) => { $( impl Element for $t {} )* };
}
elements!(bool i16 u16 i32 u32 i64 u64 usize f32 f64 &[u8] &str String Vec<u8>);
impl<T: Element> Element for Vec<T> {}
impl<T> Element for Option<T> {}

impl<T: Put> Put for Option<T> {
    fn put(&self, out: &mut Out) {
        match self {
            None => out.bytes.push(kind::NOTHING),
            Some(value) => {
                out.bytes.push(kind::SOMETHING);
                value.put(out);
            }
        }
    }
}

impl<'a, T: Get<'a>> Get<'a> for Option<T> {
    fn get(from: &mut In<'a>) -> Self {
        match from.kind() {
            kind::NOTHING => None,
            kind::SOMETHING => Some(T::get(from)),
            other => panic!("wire: kind {other} is no option"),
        }
    }
}

macro_rules! tuples {
    ($(($($t:ident $n:tt)*))*) => { $(
        impl<$($t: Put),*> Put for ($($t,)*) {
            #[allow(unused_variables)]
            fn put(&self, out: &mut Out) {
                $( self.$n.put(out); )*
            }
        }
        impl<'a, $($t: Get<'a>),*> Get<'a> for ($($t,)*) {
            #[allow(unused_variables, clippy::unused_unit)]
            fn get(from: &mut In<'a>) -> Self {
                ($( $t::get(from), )*)
            }
        }
        impl<$($t),*> Element for ($($t,)*) {}
    )* };
}
tuples! {
    ()
    (A 0)
    (A 0 B 1)
    (A 0 B 1 C 2)
    (A 0 B 1 C 2 D 3)
    (A 0 B 1 C 2 D 3 E 4)
    (A 0 B 1 C 2 D 3 E 4 F 5)
    (A 0 B 1 C 2 D 3 E 4 F 5 G 6)
    (A 0 B 1 C 2 D 3 E 4 F 5 G 6 H 7)
}

/// A struct crosses as its fields, in this order, which is the order of its `wire` function in C++ (NanoFfiWire.h):
///
/// ```
/// # use nano_core::wire_struct;
/// #[derive(Default)]
/// pub struct Place { pub row: i32, pub name: Vec<u8> }
/// wire_struct!(Place { row, name });
/// ```
#[macro_export]
macro_rules! wire_struct {
    ($t:ident { $($field:ident),* $(,)? }) => {
        impl $crate::wire::Put for $t {
            fn put(&self, out: &mut $crate::wire::Out) {
                $( $crate::wire::Put::put(&self.$field, out); )*
            }
        }
        impl<'a> $crate::wire::Get<'a> for $t {
            fn get(from: &mut $crate::wire::In<'a>) -> Self {
                Self { $( $field: $crate::wire::Get::get(from), )* }
            }
        }
        impl $crate::wire::Element for $t {}
    };
}

/// An enum without values crosses as its number, which C++'s has too:
///
/// ```
/// # use nano_core::wire_enum;
/// #[derive(Clone, Copy, Debug, PartialEq)]
/// pub enum Kind { None, Zip }
/// wire_enum!(Kind { None = 0, Zip = 1 });
/// ```
#[macro_export]
macro_rules! wire_enum {
    ($t:ident { $($name:ident = $number:literal),* $(,)? }) => {
        impl $crate::wire::Put for $t {
            fn put(&self, out: &mut $crate::wire::Out) {
                let number: i32 = match self { $( $t::$name => $number, )* };
                $crate::wire::Put::put(&number, out);
            }
        }
        impl $crate::wire::Get<'_> for $t {
            fn get(from: &mut $crate::wire::In) -> Self {
                match <i32 as $crate::wire::Get>::get(from) {
                    $( $number => $t::$name, )*
                    other => panic!("wire: {other} is no {}", stringify!($t)),
                }
            }
        }
        impl $crate::wire::Element for $t {}
    };
}

#[cfg(test)]
mod tests {
    use super::*;

    fn there_and_back<T: Put + for<'a> Get<'a>>(value: &T) -> T {
        let mut out = Out::new();
        value.put(&mut out);
        let bytes = out.into_bytes();
        let mut from = In::new(&bytes);
        let back = from.get();
        from.end();
        back
    }

    #[derive(Debug, Default, PartialEq)]
    struct Place {
        row: i32,
        name: Vec<u8>,
        near: Vec<Place>,
    }
    wire_struct!(Place { row, name, near });

    #[derive(Clone, Copy, Debug, PartialEq)]
    enum Kind {
        Plain,
        Other,
    }
    wire_enum!(Kind {
        Plain = 0,
        Other = -3
    });

    #[test]
    fn every_kind_comes_back() {
        assert_eq!(there_and_back(&-1i32), -1);
        assert_eq!(there_and_back(&i64::MIN), i64::MIN);
        assert_eq!(there_and_back(&u64::MAX), u64::MAX);
        assert_eq!(there_and_back(&200u8), 200);
        assert!(there_and_back(&true));
        assert_eq!(there_and_back(&0.1f32), 0.1);
        assert_eq!(there_and_back(&f64::MIN_POSITIVE), f64::MIN_POSITIVE);
        assert!(there_and_back(&f64::NAN).is_nan());
        assert_eq!(there_and_back(&b"a\0\xff".to_vec()), b"a\0\xff");
        assert_eq!(
            there_and_back(&vec![b"a".to_vec(), vec![]]),
            [&b"a"[..], b""]
        );
        assert_eq!(there_and_back(&Some(vec![1i32, 2])), Some(vec![1, 2]));
        assert_eq!(there_and_back(&None::<Vec<u8>>), None);
        assert_eq!(there_and_back(&(1u16, false, 2.5f64)), (1, false, 2.5));
        let map = BTreeMap::from([(b"b".to_vec(), 1i32), (b"a".to_vec(), 2)]);
        assert_eq!(there_and_back(&map), map);
        assert_eq!(
            there_and_back(&vec![Kind::Other, Kind::Plain]),
            [Kind::Other, Kind::Plain]
        );
        let place = Place {
            row: 7,
            name: b"x".to_vec(),
            near: vec![Place::default()],
        };
        assert_eq!(there_and_back(&place), place);
    }

    #[test]
    #[should_panic(expected = "another kind of value")]
    fn another_kind_ends_it() {
        let mut out = Out::new();
        out.put(1i32);
        In::new(&out.into_bytes()).get::<f64>();
    }

    #[test]
    #[should_panic(expected = "does not fit")]
    fn a_number_that_does_not_fit_ends_it() {
        let mut out = Out::new();
        out.put(300i32);
        In::new(&out.into_bytes()).get::<u8>();
    }

    #[test]
    #[should_panic(expected = "fewer values")]
    fn a_cut_text_ends_it() {
        let mut out = Out::new();
        out.put("four");
        let bytes = out.into_bytes();
        In::new(&bytes[..bytes.len() - 1]).get::<&[u8]>();
    }

    #[test]
    #[should_panic(expected = "more values")]
    fn a_value_left_over_ends_it() {
        let mut out = Out::new();
        out.put(1i32);
        In::new(&out.into_bytes()).end();
    }
}
