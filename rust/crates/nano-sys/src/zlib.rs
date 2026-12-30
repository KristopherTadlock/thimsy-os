// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! zlib's inflate and its CRC-32. Only for modules whose C++ used zlib, as their programs link it.

use std::ffi::{CStr, c_char, c_int, c_uint, c_ulong, c_void};

/// struct z_stream_s, on 64-bit.
#[repr(C)]
struct Stream {
    next_in: *const u8,
    avail_in: c_uint,
    total_in: c_ulong,
    next_out: *mut u8,
    avail_out: c_uint,
    total_out: c_ulong,
    msg: *const c_char,
    state: *mut c_void,
    zalloc: Option<unsafe extern "C" fn(*mut c_void, c_uint, c_uint) -> *mut c_void>,
    zfree: Option<unsafe extern "C" fn(*mut c_void, *mut c_void)>,
    opaque: *mut c_void,
    data_type: c_int,
    adler: c_ulong,
    reserved: c_ulong,
}
const _: () = assert!(size_of::<Stream>() == 112);
same_in_c!(Stream, z_stream_s, next_in, 0);
same_in_c!(Stream, z_stream_s, avail_in, 8);
same_in_c!(Stream, z_stream_s, next_out, 24);
same_in_c!(Stream, z_stream_s, avail_out, 32);
same_in_c!(Stream, z_stream_s, state, 56);
same_in_c!(Stream, z_stream_s, zalloc, 64);
same_in_c!(Stream, z_stream_s, opaque, 80);
same_in_c!(Stream, z_stream_s, adler, 96);

const Z_OK: c_int = 0;
const Z_STREAM_END: c_int = 1;
const Z_BUF_ERROR: c_int = -5;
const Z_NO_FLUSH: c_int = 0;
const MAX_WBITS: c_int = 15;
/// inflateInit2_ looks only at the first digit, and at the size of the struct.
const VERSION: &CStr = c"1";

// Named for this crate's and nano-core's own tests: a static library leaves the choice to what links it.
#[link(name = "z")]
unsafe extern "C" {
    fn inflateInit2_(
        stream: *mut Stream,
        bits: c_int,
        version: *const c_char,
        size: c_int,
    ) -> c_int;
    fn inflate(stream: *mut Stream, flush: c_int) -> c_int;
    fn inflateEnd(stream: *mut Stream) -> c_int;
    fn crc32(crc: c_ulong, data: *const u8, size: c_uint) -> c_ulong;
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Format {
    /// Deflated data alone, as in a zip.
    Raw,
    /// With zlib's header and check.
    Zlib,
}

/// What one [`Inflate::step`] did.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Step {
    /// Bytes of the input that were used.
    pub used: usize,
    /// Bytes that were written to the output.
    pub made: usize,
    pub state: State,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum State {
    /// Goes on with more input or more room.
    More,
    /// The stream is whole; nothing after it was used.
    End,
    /// It is damaged, or needs a dictionary. What was made before stands.
    Bad,
}

/// One stream that is inflated.
pub struct Inflate {
    /// zlib keeps the address, so it has one place for its life.
    stream: Box<Stream>,
    ended: bool,
}

// SAFETY: zlib's state is this stream's own and is not tied to a thread.
unsafe impl Send for Inflate {}

impl Inflate {
    /// None: no memory for its window (32 KB and the tables).
    pub fn new(format: Format) -> Option<Self> {
        let mut stream = Box::new(Stream {
            next_in: std::ptr::null(),
            avail_in: 0,
            total_in: 0,
            next_out: std::ptr::null_mut(),
            avail_out: 0,
            total_out: 0,
            msg: std::ptr::null(),
            state: std::ptr::null_mut(),
            zalloc: None,
            zfree: None,
            opaque: std::ptr::null_mut(),
            data_type: 0,
            adler: 0,
            reserved: 0,
        });
        let bits = match format {
            Format::Raw => -MAX_WBITS,
            Format::Zlib => MAX_WBITS,
        };
        // SAFETY: a struct of this size with no input, no allocator of its own and a version that ends with a NUL.
        let result = unsafe {
            inflateInit2_(
                &mut *stream,
                bits,
                VERSION.as_ptr(),
                size_of::<Stream>() as c_int,
            )
        };
        (result == Z_OK).then_some(Self {
            stream,
            ended: false,
        })
    }

    /// Inflates from `input` to `output` until one of them is used up or the stream ends. After [`State::End`] and
    /// [`State::Bad`] it does nothing more.
    pub fn step(&mut self, input: &[u8], output: &mut [u8]) -> Step {
        let room = |n: usize| c_uint::try_from(n).unwrap_or(c_uint::MAX);
        let (given, wanted) = (room(input.len()), room(output.len()));
        if self.ended {
            return Step {
                used: 0,
                made: 0,
                state: State::Bad,
            };
        }
        self.stream.next_in = input.as_ptr();
        self.stream.avail_in = given;
        self.stream.next_out = output.as_mut_ptr();
        self.stream.avail_out = wanted;
        // SAFETY: a stream that inflateInit2_ made and that has not moved; both slices are as long as it is told, and it
        // keeps neither pointer past the call, as the next one sets them again.
        let result = unsafe { inflate(&mut *self.stream, Z_NO_FLUSH) };
        let state = match result {
            // Z_BUF_ERROR: no progress was possible, for want of input or of room. It can go on.
            Z_OK | Z_BUF_ERROR => State::More,
            Z_STREAM_END => State::End,
            _ => State::Bad,
        };
        self.ended = state != State::More;
        Step {
            used: (given - self.stream.avail_in) as usize,
            made: (wanted - self.stream.avail_out) as usize,
            state,
        }
    }
}

impl Drop for Inflate {
    fn drop(&mut self) {
        // SAFETY: made by inflateInit2_, ended once.
        unsafe { inflateEnd(&mut *self.stream) };
    }
}

/// The CRC-32 of `data` after what gave `before` (0 at the start).
pub fn crc(before: u32, data: &[u8]) -> u32 {
    data.chunks(1 << 30).fold(before, |crc, part| {
        // SAFETY: a slice and its length, which fits.
        let crc = unsafe { crc32(crc.into(), part.as_ptr(), part.len() as c_uint) };
        crc as u32
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    const RAW: &[u8] = &[243, 75, 204, 203, 87, 240, 163, 45, 1, 0];
    const ZLIB: &[u8] = &[
        120, 218, 243, 75, 204, 203, 87, 240, 163, 45, 1, 0, 159, 110, 33, 113,
    ];

    /// Everything the stream makes, a few bytes at a time, and how it ended.
    fn all(format: Format, mut input: &[u8], piece: usize) -> (Vec<u8>, State, usize) {
        let mut inflate = Inflate::new(format).unwrap();
        let (mut out, mut buffer) = (Vec::new(), [0; 7]);
        loop {
            let step = inflate.step(&input[..piece.min(input.len())], &mut buffer);
            out.extend_from_slice(&buffer[..step.made]);
            input = &input[step.used..];
            if step.state != State::More || (step.used, step.made) == (0, 0) {
                return (out, step.state, input.len());
            }
        }
    }

    #[test]
    fn a_stream_is_inflated_in_pieces_and_its_end_is_known() {
        let text = b"Nano ".repeat(20);
        for piece in [1, 3, 100] {
            assert_eq!(all(Format::Raw, RAW, piece), (text.clone(), State::End, 0));
            let and_more = [ZLIB, b"after"].concat();
            let (out, state, left) = all(Format::Zlib, &and_more, piece);
            assert_eq!((out, state, left), (text.clone(), State::End, 5));
        }
        assert_eq!(all(Format::Raw, &RAW[..4], 100).1, State::More);
    }

    #[test]
    fn a_damaged_stream_is_bad_and_stays_so() {
        let mut damaged = ZLIB.to_vec();
        *damaged.last_mut().unwrap() ^= 1;
        assert_eq!(all(Format::Zlib, &damaged, 100).1, State::Bad);
        let mut inflate = Inflate::new(Format::Zlib).unwrap();
        assert_eq!(inflate.step(b"no", &mut [0; 8]).state, State::Bad);
        assert_eq!(inflate.step(ZLIB, &mut [0; 8]).state, State::Bad);
    }

    #[test]
    fn a_crc_goes_on_from_the_one_before() {
        assert_eq!(crc(0, b"123456789"), 0xcbf4_3926);
        assert_eq!(crc(crc(0, b"1234"), b"56789"), 0xcbf4_3926);
    }
}
