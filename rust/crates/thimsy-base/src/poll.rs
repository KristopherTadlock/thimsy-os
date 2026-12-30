// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! epoll, for a program that waits on many descriptors and sleeps while nothing happens.

use std::ffi::c_int;
use std::io;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd, RawFd};

use crate::sys::{O_CLOEXEC, check};

const EPOLLIN: u32 = 0x1;
const EPOLLERR: u32 = 0x8;
const EPOLLHUP: u32 = 0x10;
const EPOLLRDHUP: u32 = 0x2000;
const EPOLL_CTL_ADD: c_int = 1;
const EPOLL_CTL_DEL: c_int = 2;

/// struct epoll_event, which the PC's kernel packs and Arm's does not.
#[repr(C)]
#[cfg_attr(target_arch = "x86_64", repr(packed))]
#[derive(Clone, Copy)]
struct EpollEvent {
    events: u32,
    data: u64,
}

unsafe extern "C" {
    fn epoll_create1(flags: c_int) -> c_int;
    fn epoll_ctl(epoll: c_int, what: c_int, fd: c_int, event: *mut EpollEvent) -> c_int;
    fn epoll_wait(epoll: c_int, events: *mut EpollEvent, most: c_int, timeout: c_int) -> c_int;
}

#[derive(Clone, Copy, Debug)]
pub struct Ready {
    pub fd: RawFd,
    /// The other end has gone, or there is an error. What it sent before may still wait to be read.
    pub hung_up: bool,
}

pub struct Epoll(OwnedFd);

impl Epoll {
    pub fn new() -> io::Result<Self> {
        // SAFETY: no memory is passed.
        let fd = check(unsafe { epoll_create1(O_CLOEXEC) })?;
        // SAFETY: a new descriptor that nothing else owns.
        Ok(Self(unsafe { OwnedFd::from_raw_fd(fd) }))
    }

    /// Waits for `fd` to be readable or hung up, from now on.
    pub fn add(&self, fd: RawFd) -> io::Result<()> {
        let mut event = EpollEvent {
            events: EPOLLIN | EPOLLRDHUP,
            data: fd as u64,
        };
        // SAFETY: one event to read.
        check(unsafe { epoll_ctl(self.0.as_raw_fd(), EPOLL_CTL_ADD, fd, &mut event) }).map(drop)
    }

    pub fn remove(&self, fd: RawFd) {
        // SAFETY: the kernel takes no event to remove one.
        unsafe { epoll_ctl(self.0.as_raw_fd(), EPOLL_CTL_DEL, fd, std::ptr::null_mut()) };
    }

    /// What is ready, 16 at most; the next call tells the rest. `timeout_ms` below 0 waits forever. A signal ends the
    /// wait with an error (EINTR).
    pub fn wait(&self, timeout_ms: i32) -> io::Result<Vec<Ready>> {
        let mut events = [EpollEvent { events: 0, data: 0 }; 16];
        // SAFETY: the kernel writes as many events as the array has at most.
        let count = check(unsafe {
            epoll_wait(
                self.0.as_raw_fd(),
                events.as_mut_ptr(),
                events.len() as c_int,
                timeout_ms,
            )
        })?;
        Ok(events[..count as usize]
            .iter()
            .map(|event| Ready {
                fd: event.data as RawFd,
                hung_up: event.events & (EPOLLHUP | EPOLLRDHUP | EPOLLERR) != 0,
            })
            .collect())
    }
}
