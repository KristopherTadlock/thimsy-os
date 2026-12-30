// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A media library's file, which two Nanos write (nano/NanoLibraryFile.h): one that changed since this process last read
//! or wrote it is not written over.

use std::io;
use std::os::unix::fs::MetadataExt;

use crate::files::{self, Sync};

/// When the file was last changed, in nanoseconds; -1 for none there.
pub fn stamp(path: &[u8]) -> i64 {
    std::fs::metadata(crate::path(path)).map_or(-1, |m| {
        m.mtime()
            .wrapping_mul(1_000_000_000)
            .wrapping_add(m.mtime_nsec())
    })
}

/// Puts `text` on the drive and answers with the file's new stamp. None: the file does not have the stamp `known`, and is
/// as it was.
pub fn write(path: &[u8], text: &[u8], known: i64) -> io::Result<Option<i64>> {
    if stamp(path) != known {
        return Ok(None);
    }
    files::write_file(path, text, 0o644, Sync::Folder)?;
    Ok(Some(stamp(path)))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testing::Folder;

    #[test]
    fn a_file_that_is_not_the_known_one_stays() {
        let folder = Folder::new();
        let path = folder.at("music.json");
        assert_eq!(stamp(&path), -1);
        let first = write(&path, b"one", -1).unwrap().unwrap();
        assert_eq!(stamp(&path), first);
        assert_eq!(write(&path, b"two", first - 1).unwrap(), None);
        assert_eq!(write(&path, b"two", -1).unwrap(), None);
        assert_eq!(folder.read("music.json"), b"one");
        assert!(write(&path, b"two", first).unwrap().is_some());
        assert_eq!(folder.read("music.json"), b"two");
        assert!(write(&folder.at("gone/x"), b"", -1).is_err());
    }
}
