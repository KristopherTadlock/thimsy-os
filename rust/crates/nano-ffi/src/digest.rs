// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoDigest.h's calls.

use nano_core::digest::{self, Digest, Kind};

crate::ffi! {
    new nano_ffi_digest(kind: Kind) -> Digest {
        Digest::new(kind)
    }
    on nano_ffi_digest_update(digest: Digest; data: &[u8]) -> () {
        digest.update(data)
    }
    /// Empty when libcrypto failed.
    on nano_ffi_digest_finish(digest: Digest;) -> Vec<u8> {
        digest.finish().unwrap_or_default()
    }
    drop nano_ffi_digest_free(Digest);

    fn nano_ffi_digest_hex(bytes: &[u8], upper: bool) -> Vec<u8> {
        digest::hex(bytes, upper)
    }
    fn nano_ffi_digest_md5_hex(data: &[u8]) -> Vec<u8> {
        digest::md5_hex(data)
    }
}
