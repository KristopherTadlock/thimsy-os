// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The C library's and the kernel's calls that the session alone makes, each behind a function that is safe to call, as
//! thimsy-base's sys.rs has those that more programs share. rust/abi.sh holds the numbers and structs against the
//! headers.

use std::ffi::{c_int, c_long, c_ulong};

/// Where a struct's member is, by its name in C: rust/abi.sh reads these lines and holds them against the headers.
macro_rules! same_in_c {
    ($rust:ty, $c:ident, $member:ident, $place:expr) => {
        const _: () = assert!(std::mem::offset_of!($rust, $member) == $place);
    };
}

mod clock;
mod device;
mod file;
mod mount;
mod network;
mod process;
mod text;

pub use clock::*;
pub use device::*;
pub use file::*;
pub use mount::*;
pub use network::*;
pub use process::*;
pub use text::*;

// The errors that thimsy-base's sys.rs does not have
pub const ENXIO: c_int = 6;
pub const ENODEV: c_int = 19;
pub const ENOTTY: c_int = 25;
pub const EPROTO: c_int = 71;
pub const EPROTONOSUPPORT: c_int = 93;
pub const EOPNOTSUPP: c_int = 95;
pub const ENETDOWN: c_int = 100;
pub const ENETUNREACH: c_int = 101;
pub const ECONNABORTED: c_int = 103;
pub const ECONNRESET: c_int = 104;
pub const EHOSTDOWN: c_int = 112;
pub const EINPROGRESS: c_int = 115;
pub const ENOMEDIUM: c_int = 123;
pub const EKEYEXPIRED: c_int = 127;
pub const EKEYREJECTED: c_int = 129;

// For calls that have no function of their own, in more than one of the files.
unsafe extern "C" {
    fn ioctl(fd: c_int, request: c_ulong, ...) -> c_int;
    fn syscall(number: c_long, ...) -> c_long;
}
