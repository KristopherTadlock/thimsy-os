// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The characters of a text that should be UTF-8 and need not be.

/// Each character, or the byte that belongs to none. A sequence that is cut, longer than its character needs, or a
/// surrogate's is that many single bytes, so it never swallows the character after it.
pub fn characters(text: &[u8]) -> Characters<'_> {
    Characters {
        valid: "".chars(),
        invalid: &[],
        rest: text,
    }
}

pub struct Characters<'a> {
    valid: std::str::Chars<'a>,
    /// What comes after `valid`, and is no text.
    invalid: &'a [u8],
    rest: &'a [u8],
}

impl Iterator for Characters<'_> {
    type Item = Result<char, u8>;

    #[inline]
    fn next(&mut self) -> Option<Self::Item> {
        loop {
            if let Some(c) = self.valid.next() {
                return Some(Ok(c));
            }
            if let Some((&byte, more)) = self.invalid.split_first() {
                self.invalid = more;
                return Some(Err(byte));
            }
            // Nearly every text is whole, which this finds out much faster than the chunks do.
            if let Ok(all) = std::str::from_utf8(self.rest) {
                self.valid = all.chars();
                self.rest = &[];
                return self.valid.next().map(Ok);
            }
            let chunk = self.rest.utf8_chunks().next()?;
            self.valid = chunk.valid().chars();
            self.invalid = chunk.invalid();
            self.rest = &self.rest[chunk.valid().len() + chunk.invalid().len()..];
        }
    }
}

#[cfg(test)]
mod tests {
    use super::characters;

    #[test]
    fn what_is_no_character_comes_byte_by_byte() {
        let all = |text| characters(text).collect::<Vec<_>>();
        assert_eq!(all("a\u{e9}\u{1f600}".as_bytes()).len(), 3);
        assert_eq!(all(b"\xe2\x82A"), [Err(0xe2), Err(0x82), Ok('A')]);
        // Too long for its character, a surrogate, past the last one.
        assert_eq!(all(b"\xc0\xaf"), [Err(0xc0), Err(0xaf)]);
        assert_eq!(all(b"\xed\xa0\x80"), [Err(0xed), Err(0xa0), Err(0x80)]);
        assert_eq!(all(b"\xf5\x80\x80\x80").len(), 4);
        assert_eq!(all(b"\xf0\x9f\x98"), [Err(0xf0), Err(0x9f), Err(0x98)]);
    }
}
