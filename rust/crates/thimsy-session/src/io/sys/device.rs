// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Devices: loop devices, UARTs, input nodes, block devices, and the machine's end.

use std::ffi::{c_int, c_ulong};
use std::fs::File;
use std::io;
use std::os::fd::{AsRawFd, BorrowedFd, RawFd};
use std::ptr::{self, from_mut};

use thimsy_base::sys::{check, ioctl_retry};

use super::ioctl;

// ---- Loop devices ---------------------------------------------------------------------------------------------------

const LOOP_SET_FD: c_ulong = 0x4C00;
const LOOP_CLR_FD: c_ulong = 0x4C01;
const LOOP_SET_STATUS64: c_ulong = 0x4C04;
const LOOP_SET_DIRECT_IO: c_ulong = 0x4C08;
/// Linux 5.8
const LOOP_CONFIGURE: c_ulong = 0x4C0A;
const LOOP_CTL_GET_FREE: c_ulong = 0x4C82;
pub const LO_FLAGS_READ_ONLY: u32 = 1;
pub const LO_FLAGS_AUTOCLEAR: u32 = 4;
pub const LO_FLAGS_DIRECT_IO: u32 = 16;

/// struct loop_info64.
#[repr(C)]
struct LoopInfo {
    numbers: [u64; 5],
    more: [u32; 3],
    lo_flags: u32,
    lo_file_name: [u8; 64],
    crypt_name: [u8; 64],
    crypt_key: [u8; 32],
    init: [u64; 2],
}
same_in_c!(LoopInfo, loop_info64, lo_flags, 52);
same_in_c!(LoopInfo, loop_info64, lo_file_name, 56);
const _: () = assert!(size_of::<LoopInfo>() == 232);

/// struct loop_config.
#[repr(C)]
struct LoopConfig {
    fd: u32,
    block_size: u32,
    info: LoopInfo,
    reserved: [u64; 8],
}
same_in_c!(LoopConfig, loop_config, block_size, 4);
same_in_c!(LoopConfig, loop_config, info, 8);
const _: () = assert!(size_of::<LoopConfig>() == 304);

impl LoopInfo {
    /// The file's name is for losetup -l alone: cut to fit, NUL-ended.
    fn new(flags: u32, name: &[u8]) -> Self {
        let mut info = Self {
            numbers: [0; 5],
            more: [0; 3],
            lo_flags: flags,
            lo_file_name: [0; 64],
            crypt_name: [0; 64],
            crypt_key: [0; 32],
            init: [0; 2],
        };
        let name = &name[..name.len().min(63)];
        info.lo_file_name[..name.len()].copy_from_slice(name);
        info
    }
}

/// The number of a loop device that is free now, by /dev/loop-control; another process may take it before the caller
/// does.
pub fn free_loop(control: &File) -> io::Result<c_int> {
    // SAFETY: the call takes no argument.
    check(unsafe { ioctl(control.as_raw_fd(), LOOP_CTL_GET_FREE) })
}

/// Puts a file on an open, free loop device in one call, with the LO_FLAGS_ given.
pub fn configure_loop(
    device: &File,
    file: BorrowedFd<'_>,
    name: &[u8],
    flags: u32,
) -> io::Result<()> {
    let config = LoopConfig {
        fd: file.as_raw_fd().cast_unsigned(),
        block_size: 0,
        info: LoopInfo::new(flags, name),
        reserved: [0; 8],
    };
    // SAFETY: an open descriptor and the struct that the call reads.
    let result = unsafe { ioctl(device.as_raw_fd(), LOOP_CONFIGURE, ptr::from_ref(&config)) };
    check(result).map(drop)
}

/// The same with the calls of kernels before 5.8. LO_FLAGS_READ_ONLY is not set but follows from how the file is open.
pub fn configure_loop_in_steps(
    device: &File,
    file: BorrowedFd<'_>,
    name: &[u8],
    direct: bool,
) -> io::Result<()> {
    let device = device.as_raw_fd();
    // SAFETY: two open descriptors.
    check(unsafe { ioctl(device, LOOP_SET_FD, file.as_raw_fd()) })?;
    let info = LoopInfo::new(LO_FLAGS_AUTOCLEAR, name);
    // SAFETY: an open descriptor and the struct that the call reads.
    let result = unsafe { ioctl(device, LOOP_SET_STATUS64, ptr::from_ref(&info)) };
    if let Err(e) = check(result) {
        // SAFETY: a number.
        unsafe { ioctl(device, LOOP_CLR_FD, 0 as c_ulong) };
        return Err(e);
    }
    if direct {
        // SAFETY: a number. The kernel goes on through the page cache where the file cannot do it.
        unsafe { ioctl(device, LOOP_SET_DIRECT_IO, 1 as c_ulong) };
    }
    Ok(())
}

// ---- UARTs ----------------------------------------------------------------------------------------------------------

/// struct termios of <asm/termbits.h>: the kernel's, not the C library's. The library's functions and its B* numbers
/// changed what they mean between two versions of glibc (2.42: a B* number is the rate itself), the kernel's do not
/// change.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Termios {
    c_iflag: u32,
    c_oflag: u32,
    c_cflag: u32,
    c_lflag: u32,
    c_line: u8,
    c_cc: [u8; 19],
}
same_in_c!(Termios, termios, c_cflag, 8);
same_in_c!(Termios, termios, c_cc, 17);
const _: () = assert!(size_of::<Termios>() == 36);

const TCGETS: c_ulong = 0x5401;
const TCSETS: c_ulong = 0x5402;
const TC_IGNBRK: u32 = 0o1;
const TC_BRKINT: u32 = 0o2;
const TC_PARMRK: u32 = 0o10;
const TC_ISTRIP: u32 = 0o40;
const TC_INLCR: u32 = 0o100;
const TC_IGNCR: u32 = 0o200;
const TC_ICRNL: u32 = 0o400;
const TC_IXON: u32 = 0o2000;
const TC_OPOST: u32 = 0o1;
const TC_ISIG: u32 = 0o1;
const TC_ICANON: u32 = 0o2;
const TC_ECHO: u32 = 0o10;
const TC_ECHONL: u32 = 0o100;
const TC_IEXTEN: u32 = 0o100000;
const TC_CSIZE: u32 = 0o60;
const TC_CS8: u32 = 0o60;
const TC_PARENB: u32 = 0o400;
const TC_CLOCAL: u32 = 0o4000;
const TC_CRTSCTS: u32 = 0o20000000000;
const TC_CBAUD: u32 = 0o10017;
const TC_VTIME: usize = 5;
const TC_VMIN: usize = 6;
const TC_B9600: u32 = 0o15;
const TC_B19200: u32 = 0o16;
const TC_B38400: u32 = 0o17;
const TC_B57600: u32 = 0o10001;
const TC_B115200: u32 = 0o10002;
const TC_B230400: u32 = 0o10003;
const TC_B460800: u32 = 0o10004;
const TC_B921600: u32 = 0o10007;
const TC_B1000000: u32 = 0o10010;
const TC_B1500000: u32 = 0o10012;

/// A UART's rate, as the kernel numbers it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Baud(u32);

impl Baud {
    /// None for a rate that no UART here takes.
    pub fn new(rate: i64) -> Option<Self> {
        Some(Self(match rate {
            9600 => TC_B9600,
            19200 => TC_B19200,
            38400 => TC_B38400,
            57600 => TC_B57600,
            115_200 => TC_B115200,
            230_400 => TC_B230400,
            460_800 => TC_B460800,
            921_600 => TC_B921600,
            1_000_000 => TC_B1000000,
            1_500_000 => TC_B1500000,
            _ => return None,
        }))
    }
}

/// A UART that passes every byte as it is (cfmakeraw), at this rate, without modem lines and flow control. Nothing is
/// done, and no error told, where its settings cannot be read.
pub fn raw_uart(fd: RawFd, baud: Baud) -> io::Result<()> {
    let mut t = Termios::default();
    // SAFETY: TCGETS fills the kernel's struct termios, which Termios is.
    if unsafe { ioctl_retry(fd, TCGETS, from_mut(&mut t).cast()) } != 0 {
        return Ok(());
    }
    t.c_iflag &=
        !(TC_IGNBRK | TC_BRKINT | TC_PARMRK | TC_ISTRIP | TC_INLCR | TC_IGNCR | TC_ICRNL | TC_IXON);
    t.c_oflag &= !TC_OPOST;
    t.c_lflag &= !(TC_ECHO | TC_ECHONL | TC_ICANON | TC_ISIG | TC_IEXTEN);
    t.c_cflag &= !(TC_CSIZE | TC_PARENB | TC_CBAUD | TC_CRTSCTS);
    t.c_cflag |= TC_CS8 | TC_CLOCAL | baud.0;
    t.c_cc[TC_VMIN] = 1;
    t.c_cc[TC_VTIME] = 0;
    // SAFETY: TCSETS reads that struct.
    check(unsafe { ioctl_retry(fd, TCSETS, from_mut(&mut t).cast()) }).map(drop)
}

// ---- Input nodes ----------------------------------------------------------------------------------------------------

const CLOCK_MONOTONIC: c_int = 1;
/// KEY_MAX / 8 + 1: a bit for each key.
const KEY_BYTES: usize = 96;
/// EVIOCGBIT(EV_KEY, KEY_BYTES), EVIOCGKEY(KEY_BYTES), EVIOCGSW(8) and EVIOCSCLOCKID
const EVIOCGBIT_KEYS: c_ulong = 0x8060_4521;
const EVIOCGKEY_ALL: c_ulong = 0x8060_4518;
const EVIOCGSW_ALL: c_ulong = 0x8008_451b;
const EVIOCSCLOCKID: c_ulong = 0x4004_45a0;

/// The keys of an evdev node, a bit for each: those it can send, and those that are down now. None when the kernel does
/// not say.
pub fn node_keys(fd: RawFd, down: bool) -> Option<[u8; KEY_BYTES]> {
    let mut bits = [0; KEY_BYTES];
    let request = if down { EVIOCGKEY_ALL } else { EVIOCGBIT_KEYS };
    // SAFETY: both requests have the array's size in them, and the kernel writes no more than that.
    let result = unsafe { ioctl_retry(fd, request, bits.as_mut_ptr().cast()) };
    (result >= 0).then_some(bits)
}

/// The switches of an evdev node that are on now, a bit for each. None when the kernel does not say.
pub fn node_switches(fd: RawFd) -> Option<u64> {
    let mut bits = 0_u64;
    // SAFETY: the request has the number's size in it, and the kernel writes no more than that.
    let result = unsafe { ioctl_retry(fd, EVIOCGSW_ALL, from_mut(&mut bits).cast()) };
    (result >= 0).then_some(bits)
}

/// An evdev node's events stamped with CLOCK_MONOTONIC from now on.
pub fn stamp_monotonic(fd: RawFd) {
    let mut clock = CLOCK_MONOTONIC;
    // SAFETY: the request reads one int.
    unsafe { ioctl_retry(fd, EVIOCSCLOCKID, (&raw mut clock).cast()) };
}

// ---- Block devices, and the end -------------------------------------------------------------------------------------

const BLKFLSBUF: c_ulong = 0x1261;
const RB_AUTOBOOT: c_int = 0x0123_4567;
const RB_POWER_OFF: c_int = 0x4321_fedc;

unsafe extern "C" {
    fn reboot(how: c_int) -> c_int;
}

/// Writes out what the kernel holds in memory of the filesystem on an open block device.
pub fn write_out_device(device: &File) -> io::Result<()> {
    // SAFETY: an open descriptor; the call takes no argument.
    check(unsafe { ioctl(device.as_raw_fd(), BLKFLSBUF, 0 as c_ulong) }).map(drop)
}

/// The kernel's own power-off or restart, at once. Returns only when it fails.
pub fn power_off_now(restart: bool) {
    // SAFETY: a number.
    unsafe { reboot(if restart { RB_AUTOBOOT } else { RB_POWER_OFF }) };
}
