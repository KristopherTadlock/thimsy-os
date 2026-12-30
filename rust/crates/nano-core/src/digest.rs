// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Digests and how they are written down (nano/NanoDigest.h). The digests are libcrypto's (nano_sys::digest).

pub use nano_sys::digest::{Digest, Kind, of};

crate::wire_enum!(Kind { Md5 = 0, Sha1 = 1, Sha256 = 2 });

/// Two hex digits a byte.
pub fn hex(bytes: &[u8], upper: bool) -> Vec<u8> {
    let digits = if upper {
        b"0123456789ABCDEF"
    } else {
        b"0123456789abcdef"
    };
    let digit = |half: u8| digits[usize::from(half)];
    bytes
        .iter()
        .flat_map(|b| [digit(b >> 4), digit(b & 15)])
        .collect()
}

/// Of all of `data`, in lower case; empty when libcrypto failed.
pub fn md5_hex(data: &[u8]) -> Vec<u8> {
    hex(&of(Kind::Md5, data).unwrap_or_default(), false)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_digest_is_written_as_hex() {
        assert_eq!(hex(b"\x00\x9f\xff", false), b"009fff");
        assert_eq!(hex(b"\x00\x9f\xff", true), b"009FFF");
        assert_eq!(md5_hex(b"abc"), b"900150983cd24fb0d6963f7d28e17f72");
    }
}
