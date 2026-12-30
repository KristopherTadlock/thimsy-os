// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The share's password in this program's memory. It has no Debug or Display, so that no log line can be made of it, and
//! what held it is overwritten when it goes.

use std::ffi::CStr;
use std::fs::File;
use std::hint::black_box;
use std::io::{self, Read};

/// Nano's limit is 45 bytes.
const MOST: usize = 4096;

/// The bytes, with a NUL after them for libcurl.
pub struct Secret(Vec<u8>);

impl Default for Secret {
    fn default() -> Self {
        Self::from_bytes(b"")
    }
}

impl Secret {
    /// Of bytes from elsewhere, which stay as they are.
    pub fn from_bytes(bytes: &[u8]) -> Self {
        let mut all = Vec::with_capacity(bytes.len() + 1);
        all.extend_from_slice(bytes);
        all.push(0);
        Self(all)
    }

    /// Reads it to the end. The session writes the bytes alone; a person at a shell ends them with a newline, which a
    /// share's password never has (the session refuses one).
    pub fn read(from: &mut File) -> io::Result<Self> {
        // Room for all of it from the start: a Vec that grows leaves copies behind.
        let mut secret = Self(vec![0; MOST + 1]);
        let mut n = 0;
        loop {
            match from.read(&mut secret.0[n..]) {
                Ok(0) => break,
                Ok(more) => n += more,
                Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
                Err(e) => return Err(e),
            }
            if n > MOST {
                return Err(io::ErrorKind::FileTooLarge.into());
            }
        }
        while n > 0 && matches!(secret.0[n - 1], b'\n' | b'\r') {
            n -= 1;
            secret.0[n] = 0;
        }
        secret.0.truncate(n + 1);
        Ok(secret)
    }

    /// As C reads it: up to the first NUL.
    pub fn as_c_str(&self) -> &CStr {
        CStr::from_bytes_until_nul(&self.0).unwrap_or_default()
    }

    #[cfg(test)]
    pub fn is_empty(&self) -> bool {
        self.0.len() == 1
    }
}

impl Drop for Secret {
    fn drop(&mut self) {
        self.0.fill(0);
        // Or the compiler would leave the writes out, as nothing reads them.
        black_box(&mut self.0);
    }
}
