// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The system's clock, and an RTC's.

use std::ffi::{c_int, c_ulong};
use std::fs::File;
use std::io;
use std::os::fd::AsRawFd;

use thimsy_base::sys::{check, ioctl_retry};

/// linux/rtc.h's struct rtc_time: as C's struct tm, without the zone.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct RtcTime {
    pub second: c_int,
    pub minute: c_int,
    pub hour: c_int,
    pub day: c_int,
    /// 0 to 11
    pub month: c_int,
    /// Since 1900
    pub year: c_int,
    /// From Sunday
    pub weekday: c_int,
    /// From 0
    pub yearday: c_int,
    pub summer: c_int,
}
const _: () = assert!(size_of::<RtcTime>() == 36);

const RTC_SET_TIME: c_ulong = 0x4024_700a;
const CLOCK_REALTIME: c_int = 0;

unsafe extern "C" {
    fn clock_settime(clock: c_int, to: *const [i64; 2]) -> c_int;
}

/// Sets the system's clock, in milliseconds since 1970.
pub fn set_clock(ms: i64) -> io::Result<()> {
    let to = [ms.div_euclid(1000), ms.rem_euclid(1000) * 1_000_000];
    // SAFETY: a struct timespec is two 64-bit numbers here, which the call reads.
    check(unsafe { clock_settime(CLOCK_REALTIME, &to) }).map(drop)
}

/// Sets the clock behind an open RTC device.
pub fn set_rtc(rtc: &File, time: &RtcTime) -> io::Result<()> {
    let time = (&raw const *time).cast_mut().cast();
    // SAFETY: RTC_SET_TIME reads one struct rtc_time and writes none.
    check(unsafe { ioctl_retry(rtc.as_raw_fd(), RTC_SET_TIME, time) }).map(drop)
}
