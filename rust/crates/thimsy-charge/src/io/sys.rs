// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The calls into the kernel that only this program makes: a dumb buffer of a DRM card (<drm/drm_mode.h>) and evdev's
//! (<linux/input.h>), each behind a function that is safe to call.

use std::ffi::{c_int, c_ulong, c_void};
use std::fs::File;
use std::io;
use std::os::fd::{AsRawFd, OwnedFd, RawFd};
use std::ptr::NonNull;

use thimsy_base::kms::{self, Device, Kernel};
use thimsy_base::{sys, until_nul};

const PROT_READ_WRITE: c_int = 1 | 2;
const MAP_SHARED: c_int = 1;

unsafe extern "C" {
    fn mmap(
        at: *mut c_void,
        size: usize,
        protection: c_int,
        flags: c_int,
        fd: c_int,
        offset: i64,
    ) -> *mut c_void;
    fn munmap(at: *mut c_void, size: usize) -> c_int;
}

/// _IOC: the size of what the kernel copies is part of a request's number.
const fn request(direction: c_ulong, kind: u8, number: c_ulong, size: usize) -> c_ulong {
    direction << 30 | (size as c_ulong) << 16 | (kind as c_ulong) << 8 | number
}

const WRITE: c_ulong = 1;
const READ: c_ulong = 2;

/// A dumb buffer's request.
///
/// # Safety
///
/// The type is the kernel's struct for NUMBER, with only integers in it.
unsafe trait Request: Default {
    const NUMBER: c_ulong;
    const REQUEST: c_ulong = request(READ | WRITE, b'd', Self::NUMBER, size_of::<Self>());
}

macro_rules! requests {
    ($($(#[$about:meta])* $name:ident = $number:literal { $($field:ident: $type:ty,)* })*) => {$(
        $(#[$about])*
        #[repr(C)]
        #[derive(Default)]
        struct $name { $($field: $type,)* }
        // SAFETY: written after drm_mode.h; a test holds the numbers, and so the sizes, to the header's.
        unsafe impl Request for $name {
            const NUMBER: c_ulong = $number;
        }
    )*};
}

requests! {
    AddFb = 0xae {
        fb_id: u32, width: u32, height: u32, pitch: u32, bpp: u32, depth: u32, handle: u32,
    }
    CreateDumb = 0xb2 {
        height: u32, width: u32, bpp: u32, flags: u32, handle: u32, pitch: u32, size: u64,
    }
    MapDumb = 0xb3 { handle: u32, pad: u32, offset: u64, }
    DestroyDumb = 0xb4 { handle: u32, }
}

fn call<T: Request>(card: &OwnedFd, arg: &mut T) -> io::Result<()> {
    // SAFETY: the request's own struct, which holds no pointers.
    match unsafe { sys::ioctl_retry(card.as_raw_fd(), T::REQUEST, (&raw mut *arg).cast()) } {
        0 => Ok(()),
        _ => Err(io::Error::last_os_error()),
    }
}

/// An open card with one buffer of XRGB8888 pixels in this program's memory, which a framebuffer shows. All of it goes,
/// and the card is closed, at the drop.
pub struct DumbBuffer {
    card: OwnedFd,
    handle: u32,
    /// 0: none yet
    fb: u32,
    pitch: u32,
    size: usize,
    map: Option<NonNull<u32>>,
}

impl DumbBuffer {
    /// Black, on the card's file. An error says which step failed.
    pub fn new(card: OwnedFd, width: u32, height: u32) -> Result<Self, String> {
        let failed = |what| move |e: io::Error| format!("{what}: {}", crate::why(&e));
        let mut dumb = CreateDumb {
            width,
            height,
            bpp: 32,
            ..Default::default()
        };
        call(&card, &mut dumb).map_err(failed("no dumb buffer"))?;
        let mut buffer = Self {
            card,
            handle: dumb.handle,
            fb: 0,
            pitch: dumb.pitch,
            size: dumb.size as usize,
            map: None,
        };
        let mut fb = AddFb {
            width,
            height,
            pitch: dumb.pitch,
            bpp: 32,
            depth: 24,
            handle: dumb.handle,
            ..Default::default()
        };
        call(&buffer.card, &mut fb).map_err(failed("no framebuffer"))?;
        buffer.fb = fb.fb_id;
        let mut place = MapDumb {
            handle: dumb.handle,
            ..Default::default()
        };
        call(&buffer.card, &mut place).map_err(failed("cannot map the buffer"))?;
        // SAFETY: a new mapping at an address of the kernel's choice, so no memory of the program's changes.
        let map = unsafe {
            mmap(
                std::ptr::null_mut(),
                buffer.size,
                PROT_READ_WRITE,
                MAP_SHARED,
                buffer.card.as_raw_fd(),
                place.offset as i64,
            )
        };
        // MAP_FAILED is -1.
        if map.addr() == usize::MAX {
            return Err(failed("mmap")(io::Error::last_os_error()));
        }
        buffer.map = NonNull::new(map.cast());
        buffer.pixels().fill(0);
        Ok(buffer)
    }

    pub fn pixels(&mut self) -> &mut [u32] {
        match self.map {
            // SAFETY: `size` bytes that mmap gave, on a page's start, until the drop. The kernel's buffer behind them
            // is this program's alone: the display only reads it, and nothing else maps it.
            Some(map) => unsafe { std::slice::from_raw_parts_mut(map.as_ptr(), self.size / 4) },
            None => &mut [],
        }
    }

    /// Pixels from one row to the next.
    pub fn stride(&self) -> u32 {
        self.pitch / 4
    }

    /// The framebuffer's id.
    pub fn fb(&self) -> u32 {
        self.fb
    }
}

impl AsRawFd for DumbBuffer {
    /// The card's.
    fn as_raw_fd(&self) -> RawFd {
        self.card.as_raw_fd()
    }
}

impl Drop for DumbBuffer {
    fn drop(&mut self) {
        if let Some(map) = self.map {
            // SAFETY: mapped with this size, and no slice of it outlives the buffer.
            unsafe { munmap(map.as_ptr().cast(), self.size) };
        }
        if self.fb != 0 {
            let card = Device {
                fd: self.card.as_raw_fd(),
                io: &Kernel,
            };
            let _ = kms::remove_fb(card, self.fb);
        }
        let handle = self.handle;
        let _ = call(&self.card, &mut DestroyDumb { handle });
    }
}

const EVIOCGRAB: c_ulong = request(WRITE, b'E', 0x90, size_of::<c_int>());

/// The bits of every key: KEY_MAX / 8 + 1 bytes.
type KeyBits = [u8; 0x2ff / 8 + 1];

/// struct input_event on 64-bit Linux.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct InputEvent {
    time: [i64; 2],
    pub kind: u16,
    pub code: u16,
    pub value: i32,
}

/// An open /dev/input/event*. One that was to be grabbed is given back at the drop.
pub struct EventDevice {
    file: File,
    taken: bool,
}

impl EventDevice {
    pub fn new(file: File) -> Self {
        Self { file, taken: false }
    }

    /// One of the requests that fill a buffer, whose size is in the request's number.
    fn read_out(&self, number: c_ulong, out: &mut [u8]) -> io::Result<()> {
        let number = request(READ, b'E', number, out.len());
        // SAFETY: the kernel writes no more than the size in the number, which is the slice's.
        sys::check(unsafe {
            sys::ioctl_retry(self.file.as_raw_fd(), number, out.as_mut_ptr().cast())
        })
        .map(drop)
    }

    /// Empty when the device gives none.
    pub fn name(&self) -> Vec<u8> {
        let mut name = [0; 255];
        match self.read_out(0x06, &mut name) {
            Ok(()) => until_nul(&name).to_vec(),
            Err(_) => vec![],
        }
    }

    fn key_bit(&self, number: c_ulong, key: u16) -> bool {
        let mut bits: KeyBits = [0; _];
        let (byte, bit) = (usize::from(key / 8), key % 8);
        self.read_out(number, &mut bits).is_ok() && bits[byte] >> bit & 1 != 0
    }

    /// The device has this key (EVIOCGBIT(EV_KEY)).
    pub fn has_key(&self, key: u16) -> bool {
        self.key_bit(0x20 + 1, key)
    }

    /// The key is down now (EVIOCGKEY).
    pub fn key_is_down(&self, key: u16) -> bool {
        self.key_bit(0x18, key)
    }

    /// No other program gets this device's events until it is given back.
    pub fn grab(&mut self) -> io::Result<()> {
        self.taken = true;
        self.set_grab(true)
    }

    fn set_grab(&self, on: bool) -> io::Result<()> {
        let on = std::ptr::without_provenance_mut(on.into());
        // SAFETY: this request takes a number and touches no memory.
        sys::check(unsafe { sys::ioctl_retry(self.file.as_raw_fd(), EVIOCGRAB, on) }).map(drop)
    }

    /// How many events were read; None at the end of the file.
    pub fn read(&self, events: &mut [InputEvent]) -> io::Result<Option<usize>> {
        // SAFETY: the slice's own memory, and any bytes are a value of its integers.
        let bytes = unsafe {
            std::slice::from_raw_parts_mut(events.as_mut_ptr().cast(), size_of_val(events))
        };
        let n = sys::read_some(self.file.as_raw_fd(), bytes)?;
        Ok((n > 0).then_some(n / size_of::<InputEvent>()))
    }
}

impl AsRawFd for EventDevice {
    fn as_raw_fd(&self) -> RawFd {
        self.file.as_raw_fd()
    }
}

impl Drop for EventDevice {
    fn drop(&mut self) {
        if self.taken {
            let _ = self.set_grab(false);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The numbers that a C program printed from <drm/drm.h> and <linux/input.h>. Each holds its struct's size.
    #[test]
    fn the_requests_have_the_headers_numbers() {
        assert_eq!(AddFb::REQUEST, 0xc01c_64ae);
        assert_eq!(CreateDumb::REQUEST, 0xc020_64b2);
        assert_eq!(MapDumb::REQUEST, 0xc010_64b3);
        assert_eq!(DestroyDumb::REQUEST, 0xc004_64b4);
        assert_eq!(EVIOCGRAB, 0x4004_4590);
        assert_eq!(request(READ, b'E', 0x06, 255), 0x80ff_4506);
        assert_eq!(size_of::<KeyBits>(), 96);
        assert_eq!(size_of::<InputEvent>(), 24);
    }
}
