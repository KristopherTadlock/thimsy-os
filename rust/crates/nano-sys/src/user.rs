// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Who this program is.

unsafe extern "C" {
    safe fn geteuid() -> u32;
}

/// Whether it may do what only root may, such as give a file to somebody.
pub fn is_root() -> bool {
    geteuid() == 0
}

#[cfg(test)]
mod tests {
    use std::os::unix::fs::MetadataExt;

    #[test]
    fn root_is_the_one_whose_processes_are_roots() {
        let owner = std::fs::metadata("/proc/self").unwrap().uid();
        assert_eq!(super::is_root(), owner == 0);
    }
}
