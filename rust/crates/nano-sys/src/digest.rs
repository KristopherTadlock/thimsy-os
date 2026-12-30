// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! libcrypto's MD5, SHA-1 and SHA-256, through its EVP functions, which BoringSSL (Android) and OpenSSL 3 (Linux) both
//! have. Only for modules whose C++ used libcrypto, as their programs link it.

use std::ffi::{c_int, c_uint, c_void};
use std::ptr::NonNull;

const EVP_MAX_MD_SIZE: usize = 64;

// Named for this crate's and nano-core's own tests: a static library leaves the choice to what links it.
#[link(name = "crypto")]
unsafe extern "C" {
    fn EVP_md5() -> *const c_void;
    fn EVP_sha1() -> *const c_void;
    fn EVP_sha256() -> *const c_void;
    fn EVP_MD_CTX_new() -> *mut c_void;
    fn EVP_MD_CTX_free(context: *mut c_void);
    fn EVP_DigestInit_ex(context: *mut c_void, kind: *const c_void, engine: *mut c_void) -> c_int;
    fn EVP_DigestUpdate(context: *mut c_void, data: *const c_void, size: usize) -> c_int;
    fn EVP_DigestFinal_ex(context: *mut c_void, digest: *mut u8, size: *mut c_uint) -> c_int;
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Md5,
    Sha1,
    Sha256,
}

struct Context(NonNull<c_void>);

impl Drop for Context {
    fn drop(&mut self) {
        // SAFETY: EVP_MD_CTX_new's, freed once.
        unsafe { EVP_MD_CTX_free(self.0.as_ptr()) };
    }
}

/// A digest over what it is given, piece after piece. Where libcrypto fails at any step (Nano loads it at its first use,
/// and it can be missing), there is none in the end.
pub struct Digest(Option<Context>);

// SAFETY: libcrypto's context is this digest's own and is not tied to a thread.
unsafe impl Send for Digest {}

impl Digest {
    pub fn new(kind: Kind) -> Self {
        // SAFETY: they take nothing and give a table that is there for good, or null.
        let kind = unsafe {
            match kind {
                Kind::Md5 => EVP_md5(),
                Kind::Sha1 => EVP_sha1(),
                Kind::Sha256 => EVP_sha256(),
            }
        };
        if kind.is_null() {
            return Self(None);
        }
        // SAFETY: it takes nothing.
        let context = NonNull::new(unsafe { EVP_MD_CTX_new() }).map(Context);
        // SAFETY: a new context, a kind that is not null, and no engine.
        let started = context.filter(|context| unsafe {
            EVP_DigestInit_ex(context.0.as_ptr(), kind, std::ptr::null_mut()) == 1
        });
        Self(started)
    }

    pub fn update(&mut self, data: &[u8]) {
        // SAFETY: a context that was started and not ended; a slice and its length.
        let taken = self.0.take().filter(|context| unsafe {
            EVP_DigestUpdate(context.0.as_ptr(), data.as_ptr().cast(), data.len()) == 1
        });
        self.0 = taken;
    }

    /// The digest's bytes; None when libcrypto failed. It is spent then.
    pub fn finish(&mut self) -> Option<Vec<u8>> {
        let context = self.0.take()?;
        let mut digest = [0; EVP_MAX_MD_SIZE];
        let mut size = 0;
        // SAFETY: a context that was started and not ended; the buffer has room for every digest.
        let done =
            unsafe { EVP_DigestFinal_ex(context.0.as_ptr(), digest.as_mut_ptr(), &mut size) == 1 };
        done.then(|| digest.get(..size as usize).map(<[u8]>::to_vec))?
    }
}

/// The digest of all of `data`.
pub fn of(kind: Kind, data: &[u8]) -> Option<Vec<u8>> {
    let mut digest = Digest::new(kind);
    digest.update(data);
    digest.finish()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hex(bytes: &[u8]) -> String {
        bytes.iter().map(|b| format!("{b:02x}")).collect()
    }

    #[test]
    fn the_digests_of_abc_in_pieces_and_whole() {
        for (kind, expected) in [
            (Kind::Md5, "900150983cd24fb0d6963f7d28e17f72"),
            (Kind::Sha1, "a9993e364706816aba3e25717850c26c9cd0d89d"),
            (
                Kind::Sha256,
                "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            ),
        ] {
            assert_eq!(hex(&of(kind, b"abc").unwrap()), expected);
            let mut digest = Digest::new(kind);
            for piece in [&b"a"[..], b"", b"bc"] {
                digest.update(piece);
            }
            assert_eq!(hex(&digest.finish().unwrap()), expected);
            assert_eq!(digest.finish(), None);
        }
    }
}
