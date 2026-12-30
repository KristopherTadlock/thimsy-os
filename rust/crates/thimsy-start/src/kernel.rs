// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The calls into the kernel that only process 1 makes, and the framebuffer's (<linux/fb.h>), each behind a function that
//! is safe to call.

use std::ffi::{CStr, c_char, c_int, c_ulong, c_void};
use std::fs::File;
use std::io;
use std::os::fd::AsRawFd;

use thimsy_base::sys;

pub const MS_RDONLY: c_ulong = 1;
pub const MS_NOSUID: c_ulong = 2;
pub const MS_NODEV: c_ulong = 4;
pub const MS_NOEXEC: c_ulong = 8;
pub const MS_NOSYMFOLLOW: c_ulong = 256;
pub const MS_NOATIME: c_ulong = 1024;

const FBIOGET_VSCREENINFO: c_ulong = 0x4600;
const FBIOGET_FSCREENINFO: c_ulong = 0x4602;
const FBIOBLANK: c_ulong = 0x4611;

unsafe extern "C" {
    fn mount(
        what: *const c_char,
        at: *const c_char,
        kind: *const c_char,
        flags: c_ulong,
        options: *const c_void,
    ) -> c_int;
    fn reboot(how: c_int) -> c_int;
    fn sync();
    fn umount2(at: *const c_char, flags: c_int) -> c_int;
}

pub fn mount_at(
    what: &CStr,
    at: &CStr,
    kind: &CStr,
    flags: c_ulong,
    options: &CStr,
) -> io::Result<()> {
    // SAFETY: strings with their NULs, which the kernel copies.
    let done = unsafe {
        mount(
            what.as_ptr(),
            at.as_ptr(),
            kind.as_ptr(),
            flags,
            options.as_ptr().cast(),
        )
    };
    sys::check(done).map(drop)
}

/// Lets go of it as soon as nothing uses it.
pub fn unmount(at: &CStr) {
    const MNT_DETACH: c_int = 2;
    // SAFETY: a string with its NUL.
    unsafe { umount2(at.as_ptr(), MNT_DETACH) };
}

#[derive(Clone, Copy)]
pub enum Leave {
    Restart = 0x0123_4567,
    PowerOff = 0x4321_fedc,
}

/// Everything written is on its device; then the device starts again or goes off. Comes back only when the kernel refuses.
pub fn leave(how: Leave) {
    // SAFETY: neither takes any memory.
    unsafe {
        sync();
        reboot(how as c_int);
    }
}

/// Where a colour's bits are in a pixel (fb_bitfield).
#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq, Eq)]
pub struct Bits {
    pub offset: u32,
    pub length: u32,
    pub msb_right: u32,
}

/// fb_var_screeninfo
#[repr(C)]
#[derive(Default)]
pub struct VarInfo {
    pub width: u32,
    pub height: u32,
    pub virtual_size: [u32; 2],
    pub x_offset: u32,
    pub y_offset: u32,
    pub bits_per_pixel: u32,
    pub grayscale: u32,
    pub red: Bits,
    pub green: Bits,
    pub blue: Bits,
    pub transparent: Bits,
    pub rest: [u32; 20],
}

/// fb_fix_screeninfo
#[repr(C)]
#[derive(Default)]
pub struct FixInfo {
    pub id: [u8; 16],
    pub memory: c_ulong,
    pub memory_length: u32,
    pub kind: [u32; 3],
    pub steps: [u16; 3],
    pub line_length: u32,
    pub registers: c_ulong,
    pub registers_length: u32,
    pub accelerator: u32,
    pub capabilities: u16,
    pub reserved: [u16; 2],
}

const _: () = assert!(size_of::<VarInfo>() == 160 && size_of::<FixInfo>() == 80);

pub fn screen_info(screen: &File) -> io::Result<(VarInfo, FixInfo)> {
    let (mut var, mut fix) = (VarInfo::default(), FixInfo::default());
    let fd = screen.as_raw_fd();
    // SAFETY: each request writes its struct, whose size is checked above.
    sys::check(unsafe { sys::ioctl_retry(fd, FBIOGET_VSCREENINFO, (&raw mut var).cast()) })?;
    // SAFETY: as above.
    sys::check(unsafe { sys::ioctl_retry(fd, FBIOGET_FSCREENINFO, (&raw mut fix).cast()) })?;
    Ok((var, fix))
}

pub fn unblank(screen: &File) {
    // SAFETY: the argument is a number, FB_BLANK_UNBLANK, and no address.
    unsafe { sys::ioctl_retry(screen.as_raw_fd(), FBIOBLANK, std::ptr::null_mut()) };
}
