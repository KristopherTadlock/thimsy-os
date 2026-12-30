// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Numbers in arguments and files, read as C's strtol and strtoull read them, and words as C++'s `>>` reads them: scripts
//! and files written for the programs in C++ mean the same to these.

/// What C's functions make of the start of a text.
struct Scanned<'a> {
    negative: bool,
    /// None: more than a u64 holds
    value: Option<u64>,
    rest: &'a [u8],
}

fn scan(text: &[u8]) -> Scanned<'_> {
    let start = text.iter().position(|c| !is_space(c)).unwrap_or(text.len());
    let (negative, digits) = match &text[start..] {
        [b'-', rest @ ..] => (true, rest),
        [b'+', rest @ ..] => (false, rest),
        rest => (false, rest),
    };
    let end = digits
        .iter()
        .position(|c| !c.is_ascii_digit())
        .unwrap_or(digits.len());
    if end == 0 {
        // No number: nothing of the text was used.
        return Scanned {
            negative: false,
            value: Some(0),
            rest: text,
        };
    }
    let value = digits[..end].iter().try_fold(0u64, |n, c| {
        n.checked_mul(10)?.checked_add(u64::from(c - b'0'))
    });
    Scanned {
        negative,
        value,
        rest: &digits[end..],
    }
}

/// strtol, base 10, of a whole text: None when something follows the number. An empty text is 0, and a number out of
/// range the nearest one, as strtol has them.
pub fn long(text: &[u8]) -> Option<i64> {
    let n = scan(text);
    let value = match n.value.and_then(|v| i64::try_from(v).ok()) {
        Some(v) if n.negative => -v,
        Some(v) => v,
        None if n.negative => i64::MIN,
        None => i64::MAX,
    };
    n.rest.is_empty().then_some(value)
}

/// strtol, base 10: the number a text starts with, whatever follows it; 0 when it starts with none.
pub fn leading_long(text: &[u8]) -> i64 {
    let n = scan(text);
    long(&text[..text.len() - n.rest.len()]).unwrap_or(0)
}

/// atoi: the number a text starts with, and 0 without one.
pub fn int(text: &[u8]) -> i32 {
    let n = scan(crate::until_nul(text));
    match n.value.and_then(|v| i64::try_from(v).ok()) {
        Some(v) if n.negative => -v as i32,
        Some(v) => v as i32,
        // The end of a long, cut to an int, as glibc has it.
        None if n.negative => i64::MIN as i32,
        None => i64::MAX as i32,
    }
}

/// strtoll, base 10, of a whole text, up to a NUL: None too when there is no number, or when it is out of range.
pub fn exact(text: &[u8]) -> Option<i64> {
    let text = crate::until_nul(text);
    let n = scan(text);
    let value = i128::from(n.value?);
    let whole = !text.is_empty() && n.rest.is_empty();
    i64::try_from(if n.negative { -value } else { value })
        .ok()
        .filter(|_| whole)
}

/// strtoull, base 10: the number and what follows it. None when it is out of range. As in C, "-1" is the largest.
pub fn unsigned_long(text: &[u8]) -> Option<(u64, &[u8])> {
    let n = scan(text);
    let value = n.value?;
    Some((
        if n.negative {
            value.wrapping_neg()
        } else {
            value
        },
        n.rest,
    ))
}

/// The number a text starts with, as strtod reads it ("12.50\n", "1e3", "inf", "nan"), but for a hexadecimal one. None when
/// it starts with none.
pub fn leading_double(text: &[u8]) -> Option<f64> {
    let start = text.iter().position(|c| !is_space(c))?;
    let text = &text[start..];
    let sign = usize::from(matches!(text, [b'-' | b'+', ..]));
    let digits = |from: usize| {
        let digits = text[from..].iter().take_while(|c| c.is_ascii_digit());
        digits.count()
    };
    let word = |word: &str| {
        let start = text[sign..].get(..word.len());
        start.is_some_and(|start| start.eq_ignore_ascii_case(word.as_bytes()))
    };
    let whole = digits(sign);
    let mut end = sign + whole;
    if word("inf") || word("nan") {
        end += 3;
    } else {
        if text.get(end) == Some(&b'.') {
            let fraction = digits(end + 1);
            if whole + fraction == 0 {
                return None;
            }
            end += 1 + fraction;
        }
        if end > sign && matches!(text.get(end), Some(b'e' | b'E')) {
            let sign = usize::from(matches!(text.get(end + 1), Some(b'-' | b'+')));
            let power = digits(end + 1 + sign);
            if power > 0 {
                end += 1 + sign + power;
            }
        }
    }
    std::str::from_utf8(&text[..end]).ok()?.parse().ok()
}

/// What C's isspace says.
fn is_space(c: &u8) -> bool {
    matches!(c, b' ' | b'\t'..=b'\r')
}

/// A text read piece by piece, as C++'s `>>` reads a stream: the white space before a piece is skipped.
pub struct Pieces<'a>(pub &'a [u8]);

impl<'a> Pieces<'a> {
    fn take(&mut self, length: impl FnOnce(&[u8]) -> usize) -> &'a [u8] {
        let start = self.0.iter().position(|c| !is_space(c));
        let text = &self.0[start.unwrap_or(self.0.len())..];
        let (piece, rest) = text.split_at(length(text));
        self.0 = rest;
        piece
    }

    /// Up to the next white space; None at the end.
    pub fn word(&mut self) -> Option<&'a [u8]> {
        let word = self.take(|text| text.iter().position(is_space).unwrap_or(text.len()));
        (!word.is_empty()).then_some(word)
    }

    /// A number, up to the first character that is not of it: "5x" is 5, and "x" is read next. None when there is none, or
    /// one out of range.
    pub fn number(&mut self) -> Option<i64> {
        exact(self.take(|text| {
            let sign = usize::from(matches!(text, [b'-' | b'+', ..]));
            let digits = text[sign..].iter().take_while(|c| c.is_ascii_digit());
            sign + digits.count()
        }))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn long_reads_as_strtol_does() {
        for (text, want) in [
            ("0", Some(0)),
            ("42", Some(42)),
            (" \t+7", Some(7)),
            ("-3", Some(-3)),
            ("", Some(0)),
            ("x", None),
            (" ", None),
            ("-", None),
            ("5x", None),
            ("5 ", None),
            ("9223372036854775807", Some(i64::MAX)),
            ("9223372036854775808", Some(i64::MAX)),
            ("99999999999999999999999", Some(i64::MAX)),
            ("-9223372036854775808", Some(i64::MIN)),
            ("-99999999999999999999999", Some(i64::MIN)),
        ] {
            assert_eq!(long(text.as_bytes()), want, "{text:?}");
        }
    }

    #[test]
    fn leading_long_reads_as_far_as_strtol_does() {
        for (text, want) in [
            ("207 Multi-Status", 207),
            (" -3x", -3),
            ("99999999999999999999 ", i64::MAX),
            ("", 0),
            ("x7", 0),
            ("- 7", 0),
        ] {
            assert_eq!(leading_long(text.as_bytes()), want, "{text:?}");
        }
    }

    #[test]
    fn int_reads_as_atoi_does() {
        for (text, want) in [
            ("", 0),
            ("x1", 0),
            (" 29%", 29),
            ("-3\n", -3),
            ("4294967298", 2),
            ("99999999999999999999", -1),
            ("-99999999999999999999", 0),
        ] {
            assert_eq!(int(text.as_bytes()), want, "{text:?}");
        }
    }

    #[test]
    fn exact_takes_a_whole_number_in_range_alone() {
        for (text, want) in [
            ("0", Some(0)),
            (" \t+7", Some(7)),
            ("-3", Some(-3)),
            ("5\0x", Some(5)),
            ("", None),
            ("\0", None),
            (" ", None),
            ("-", None),
            ("5x", None),
            ("5 ", None),
            ("9223372036854775807", Some(i64::MAX)),
            ("9223372036854775808", None),
            ("-9223372036854775808", Some(i64::MIN)),
            ("-9223372036854775809", None),
            ("99999999999999999999999", None),
        ] {
            assert_eq!(exact(text.as_bytes()), want, "{text:?}");
        }
    }

    #[test]
    fn unsigned_long_reads_as_strtoull_does() {
        for (text, want) in [
            ("12 /x", Some((12, " /x"))),
            ("", Some((0, ""))),
            ("abc", Some((0, "abc"))),
            ("-1", Some((u64::MAX, ""))),
            ("18446744073709551615", Some((u64::MAX, ""))),
            ("18446744073709551616", None),
        ] {
            let want = want.map(|(n, rest)| (n, rest.as_bytes()));
            assert_eq!(unsigned_long(text.as_bytes()), want, "{text:?}");
        }
    }

    #[test]
    fn leading_double_reads_as_strtod_does() {
        for (text, want) in [
            ("12.50\n", Some(12.5)),
            (" \t-3.", Some(-3.0)),
            ("+.5e1x", Some(5.0)),
            ("7e", Some(7.0)),
            ("7e+", Some(7.0)),
            ("1e400", Some(f64::INFINITY)),
            ("-INFinity", Some(f64::NEG_INFINITY)),
            ("", None),
            (" ", None),
            (".", None),
            ("-", None),
            ("e5", None),
            ("x1", None),
        ] {
            assert_eq!(leading_double(text.as_bytes()), want, "{text:?}");
        }
        assert!(leading_double(b"nan").is_some_and(f64::is_nan));
    }

    #[test]
    fn pieces_are_read_as_cpp_reads_a_stream() {
        let mut p = Pieces(b" a\x0b 12x -3 +4\n\0b 9223372036854775808 7");
        assert_eq!(p.word(), Some(&b"a"[..]));
        assert_eq!(p.number(), Some(12));
        assert_eq!(p.word(), Some(&b"x"[..]));
        assert_eq!((p.number(), p.number()), (Some(-3), Some(4)));
        assert_eq!(p.word(), Some(&b"\0b"[..]));
        assert_eq!(p.number(), None);
        assert_eq!(p.word(), Some(&b"7"[..]));
        assert_eq!((p.word(), p.number()), (None, None));
        assert_eq!(Pieces(b"- 5").number(), None);
    }
}
