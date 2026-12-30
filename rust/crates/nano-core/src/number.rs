// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Numbers as text the way C's printf writes them, for files that the C++ wrote and other programs read.

/// `%.{digits}g`: at most so many significant digits, without the zeros at the end; with an exponent where that is
/// shorter. For a finite number.
pub fn general(number: f64, digits: usize) -> String {
    let digits = digits.max(1);
    // The exponent after rounding: 9.9999999 is 10.
    let scientific = format!("{number:.*e}", digits - 1);
    let (mantissa, exponent) = scientific
        .split_once('e')
        .expect("Rust writes an exponent here");
    let exponent: i32 = exponent.parse().expect("and a number behind it");
    let short = |text: &str| -> String {
        if text.contains('.') {
            text.trim_end_matches('0').trim_end_matches('.').into()
        } else {
            text.into()
        }
    };
    if exponent < -4 || exponent >= digits as i32 {
        let sign = if exponent < 0 { '-' } else { '+' };
        format!("{}e{sign}{:02}", short(mantissa), exponent.abs())
    } else {
        let decimals = (digits as i32 - 1 - exponent) as usize;
        short(&format!("{number:.decimals$}"))
    }
}

#[cfg(test)]
mod tests {
    use super::general;

    #[test]
    fn as_c_writes_them() {
        // Each from printf("%.6g").
        for (number, text) in [
            (0.0, "0"),
            (-0.0, "-0"),
            (0.1, "0.1"),
            (1.5, "1.5"),
            (-2.25, "-2.25"),
            (0.0001, "0.0001"),
            (0.00001234567, "1.23457e-05"),
            (123456.7, "123457"),
            (1234567.8, "1.23457e+06"),
            (999999.5, "1e+06"),
            (99999.95, "99999.9"),
            (1e15, "1e+15"),
            (1e300, "1e+300"),
            (5e-324, "4.94066e-324"),
            (2.5, "2.5"),
            (0.5, "0.5"),
            (100000.0, "100000"),
        ] {
            assert_eq!(general(number, 6), text, "{number:e}");
        }
        assert_eq!(general(0.1, 17), "0.10000000000000001");
        assert_eq!(general(1234.5, 3), "1.23e+03");
        assert_eq!(general(2.5, 1), "2");
    }
}
