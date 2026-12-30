// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Numbers in arguments and files, read as C's strtol and strtoull read them: scripts and files written for the
//! programs in C++ mean the same to these.

/// What C's functions make of the start of a text.
struct Scanned<'a> {
    negative: bool,
    /// None: more than a u64 holds
    value: Option<u64>,
    rest: &'a [u8],
}

fn scan(text: &[u8]) -> Scanned<'_> {
    let start = text
        .iter()
        .position(|c| !matches!(c, b' ' | b'\t'..=b'\r'))
        .unwrap_or(text.len());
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
}
