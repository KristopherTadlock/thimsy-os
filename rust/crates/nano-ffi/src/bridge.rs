// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The one form that every function between Nano's C++ and its Rust has, and all the `unsafe` code of it. nano/NanoFfi.h
//! declares the functions, nano/NanoFfiCall.h calls them.
//!
//! The arguments are written into one run of bytes (nano_core::wire), and so is the answer. The C++ side keeps to this:
//!
//! - `in` and `size` name that much memory, readable through the call;
//! - an answer ([`Answer`]) is given back once, to `nano_ffi_free`;
//! - a [`Host`]'s `context` and `stopped` are there through the call or, for an object that keeps it, until the object's
//!   `_free` returns. Its `ask` does not throw, and may be called from the thread that made the call; from others only
//!   where the C++ that gives it says that it can be;
//! - an object is one that its `_new` returned and its `_free` has not taken, of the type the function is for. Two threads
//!   do not use it at once, but for a function that fills a buffer: any number of threads may be in those;
//! - a buffer to be filled is that much memory of the caller's own, which was written before (a vector's is), and which
//!   nobody else uses during the call.

use std::ffi::c_void;
use std::os::fd::{IntoRawFd, OwnedFd};
use std::sync::atomic::{AtomicBool, Ordering};

use nano_core::wire::{Get, In, Out, Put};

/// Bytes that Rust owns, until `nano_ffi_free`.
#[repr(C)]
pub struct Answer {
    data: *mut u8,
    size: usize,
    room: usize,
}

impl Answer {
    pub fn new(value: impl Put) -> Self {
        let mut out = Out::new();
        out.put(value);
        let mut bytes = std::mem::ManuallyDrop::new(out.into_bytes());
        Self {
            data: bytes.as_mut_ptr(),
            size: bytes.len(),
            room: bytes.capacity(),
        }
    }
}

/// `void nano_ffi_free(NanoFfiAnswer answer)`
///
/// # Safety
///
/// See the module.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nano_ffi_free(answer: Answer) {
    // SAFETY: an Answer is only made in new(), from a vector's parts, and comes back once.
    drop(unsafe { Vec::from_raw_parts(answer.data, answer.size, answer.room) });
}

/// What a host's `ask` gets as its `to`: where the answer goes, and who takes the pieces before it.
struct Asking<'a> {
    answer: Vec<u8>,
    take: &'a mut dyn FnMut(&[u8]) -> bool,
}

/// The C++ side, for what the Rust asks while it runs.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    context: *mut c_void,
    /// Answers through `nano_ffi_answer(to, bytes, size)`, once.
    ask: Option<
        unsafe extern "C" fn(
            context: *mut c_void,
            which: u32,
            asked: *const u8,
            size: usize,
            to: *mut c_void,
        ),
    >,
    /// A `std::atomic<bool>` that says when to give up; null when nobody does.
    stopped: *const AtomicBool,
}

// SAFETY: it only passes the pointers on. Where the calls may come from is the caller's to keep (see the module).
unsafe impl Send for Host {}
// SAFETY: as above.
unsafe impl Sync for Host {}

/// `void nano_ffi_answer(void* to, const uint8_t* bytes, size_t size)`, for a host's `ask`.
///
/// # Safety
///
/// `to` is what `ask` got, during that call; the bytes as the module says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nano_ffi_answer(to: *mut c_void, bytes: *const u8, size: usize) {
    // SAFETY: ask_with() below gives an Asking's address, and waits.
    let to = unsafe { &mut *to.cast::<Asking>() };
    // SAFETY: the caller's.
    to.answer.extend_from_slice(unsafe { borrow(bytes, size) });
}

/// `bool nano_ffi_piece(void* to, const uint8_t* bytes, size_t size)`, for a host's `ask` that has much to give: one
/// piece of it, as often as it likes before the answer. Nothing is copied. False: no more is wanted.
///
/// # Safety
///
/// As for [`nano_ffi_answer`], and not from inside another piece of the same `ask`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nano_ffi_piece(to: *mut c_void, bytes: *const u8, size: usize) -> bool {
    // SAFETY: as in nano_ffi_answer.
    let to = unsafe { &mut *to.cast::<Asking>() };
    // SAFETY: the caller's.
    (to.take)(unsafe { borrow(bytes, size) })
}

impl Host {
    /// Asks the C++ side question `which`, whose number and values both sides know.
    pub fn ask<R: for<'a> Get<'a>>(&self, which: u32, about: impl Put) -> R {
        self.ask_with(which, about, &mut |_| false)
    }

    /// As [`Host::ask`], for a question whose answer comes in pieces first: `take` gets each, until it answers false.
    /// It may ask questions itself.
    pub fn ask_with<R: for<'a> Get<'a>>(
        &self,
        which: u32,
        about: impl Put,
        take: &mut dyn FnMut(&[u8]) -> bool,
    ) -> R {
        let ask = self.ask.expect("a host that is asked has an answer");
        let mut asked = Out::new();
        asked.put(about);
        let asked = asked.into_bytes();
        let mut asking = Asking {
            answer: Vec::new(),
            take,
        };
        // SAFETY: the module says what `ask` relies on; `asking` outlives the call and nothing else touches it.
        unsafe {
            ask(
                self.context,
                which,
                asked.as_ptr(),
                asked.len(),
                (&raw mut asking).cast(),
            );
        }
        let mut answer = In::new(&asking.answer);
        let value = answer.get();
        answer.end();
        value
    }

    /// Whether the C++ side wants it to end.
    pub fn stopped(&self) -> bool {
        // SAFETY: null, or an atomic that is there as long as this host is.
        unsafe { self.stopped.as_ref() }.is_some_and(|stopped| stopped.load(Ordering::Relaxed))
    }

    /// The flag itself, for code that looks at it often.
    pub fn stop_flag(&self) -> &AtomicBool {
        static NEVER: AtomicBool = AtomicBool::new(false);
        // SAFETY: as above.
        unsafe { self.stopped.as_ref() }.unwrap_or(&NEVER)
    }
}

/// # Safety
///
/// `data` and `size` as the module says, for as long as `'a` is used.
pub unsafe fn borrow<'a>(data: *const u8, size: usize) -> &'a [u8] {
    if size == 0 {
        return &[];
    }
    // SAFETY: the caller's; it is not null when the size is not 0.
    unsafe { std::slice::from_raw_parts(data, size) }
}

/// The caller's buffer.
///
/// # Safety
///
/// `to` and `room` as the module says, for as long as `'a` is used.
pub unsafe fn borrow_mut<'a>(to: *mut u8, room: usize) -> &'a mut [u8] {
    if room == 0 {
        return &mut [];
    }
    // SAFETY: the caller's; it is not null when the room is not 0.
    unsafe { std::slice::from_raw_parts_mut(to, room) }
}

/// An object that several threads may use at once.
///
/// # Safety
///
/// `this` as the module says, for as long as `'a` is used.
pub unsafe fn shared<'a, T: Sync>(this: *const c_void) -> &'a T {
    // SAFETY: the caller's.
    unsafe { &*this.cast::<T>() }
}

/// # Safety
///
/// As for [`borrow`].
pub unsafe fn arguments<'a, T: Get<'a>>(data: *const u8, size: usize) -> T {
    // SAFETY: the caller's.
    let mut from = In::new(unsafe { borrow(data, size) });
    let value = from.get();
    from.end();
    value
}

/// The Host of a call that has one.
///
/// # Safety
///
/// `host` is null or as the module says.
pub unsafe fn host_of(host: *const Host) -> Host {
    // SAFETY: the caller's.
    unsafe { host.as_ref() }.copied().unwrap_or(Host {
        context: std::ptr::null_mut(),
        ask: None,
        stopped: std::ptr::null(),
    })
}

/// What C++ gets of something done: the number of the error, which nanoffi::done puts in errno, or 0.
pub fn error_number(result: std::io::Result<()>) -> i32 {
    result.map_or_else(|e| nano_sys::errno::number(&e), |()| 0)
}

/// A file that was opened for C++, which owns it from here on (nanoffi::opened): its descriptor, or the number of the
/// error below zero.
pub fn new_descriptor(result: std::io::Result<impl Into<OwnedFd>>) -> i32 {
    result.map_or_else(|e| -error_number(Err(e)), |file| file.into().into_raw_fd())
}

/// Functions for C++:
///
/// ```ignore
/// ffi! {
///     // NANO_FFI_CALL(nano_ffi_json_utf8)
///     fn nano_ffi_json_utf8(text: &[u8]) -> Vec<u8> { json::utf8_text(text) }
///     // With what the C++ side answers or stops:
///     fn nano_ffi_job_run(host; from: &[u8]) -> bool { ... host.ask::<bool>(1, from) ... }
///     // An object: NANO_FFI_NEW, NANO_FFI_CALL and NANO_FFI_DROP
///     new nano_ffi_book_new(host; name: &[u8]) -> Book { Book::new(name) }
///     on nano_ffi_book_look(book: Book, host; row: i32) -> bool { book.look(row) }
///     drop nano_ffi_book_free(Book);
///     // NANO_FFI_FILL: into a buffer of the C++ side's, without a copy between (large reads, pictures, sound). The
///     // answer is a number, such as how many bytes it wrote. Several threads may ask an object at once.
///     fill nano_ffi_book_read(book: Book, to; page: i64) -> i64 { book.read(page, to) }
///     fill nano_ffi_file_read(to; fd: i32, at: i64) -> i64 { ... }
/// }
/// ```
///
/// `host;` may be left out of each; `fill` has none.
#[macro_export]
macro_rules! ffi {
    () => {};
    ($(#[$doc:meta])* fn $name:ident($host:ident; $($arg:ident: $t:ty),* $(,)?) -> $r:ty $body:block $($rest:tt)*) => {
        $(#[$doc])*
        /// # Safety
        ///
        /// See [`crate::bridge`].
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(
            _this: *mut std::ffi::c_void,
            host: *const $crate::bridge::Host,
            data: *const u8,
            size: usize,
        ) -> $crate::bridge::Answer {
            // SAFETY: the C++ side keeps to what crate::bridge says.
            #[allow(unused_variables)]
            let ($host, ($($arg,)*)) = unsafe {
                ($crate::bridge::host_of(host), $crate::bridge::arguments::<($($t,)*)>(data, size))
            };
            let answer: $r = $body;
            $crate::bridge::Answer::new(answer)
        }
        $crate::ffi!($($rest)*);
    };
    ($(#[$doc:meta])* fn $name:ident($($arg:ident: $t:ty),* $(,)?) -> $r:ty $body:block $($rest:tt)*) => {
        $crate::ffi!($(#[$doc])* fn $name(_host; $($arg: $t),*) -> $r $body $($rest)*);
    };
    ($(#[$doc:meta])* new $name:ident($host:ident; $($arg:ident: $t:ty),* $(,)?) -> $r:ty $body:block $($rest:tt)*) => {
        $(#[$doc])*
        /// # Safety
        ///
        /// See [`crate::bridge`].
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(
            host: *const $crate::bridge::Host,
            data: *const u8,
            size: usize,
        ) -> *mut std::ffi::c_void {
            // SAFETY: the C++ side keeps to what crate::bridge says.
            #[allow(unused_variables)]
            let ($host, ($($arg,)*)) = unsafe {
                ($crate::bridge::host_of(host), $crate::bridge::arguments::<($($t,)*)>(data, size))
            };
            let made: $r = $body;
            Box::into_raw(Box::new(made)).cast()
        }
        $crate::ffi!($($rest)*);
    };
    ($(#[$doc:meta])* new $name:ident($($arg:ident: $t:ty),* $(,)?) -> $r:ty $body:block $($rest:tt)*) => {
        $crate::ffi!($(#[$doc])* new $name(_host; $($arg: $t),*) -> $r $body $($rest)*);
    };
    ($(#[$doc:meta])* on $name:ident($this:ident: $of:ty, $host:ident; $($arg:ident: $t:ty),* $(,)?) -> $r:ty
        $body:block $($rest:tt)*) => {
        $(#[$doc])*
        /// # Safety
        ///
        /// See [`crate::bridge`].
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(
            this: *mut std::ffi::c_void,
            host: *const $crate::bridge::Host,
            data: *const u8,
            size: usize,
        ) -> $crate::bridge::Answer {
            // SAFETY: the C++ side keeps to what crate::bridge says: the object is $of's, and only here now.
            #[allow(unused_variables)]
            let ($this, $host, ($($arg,)*)) = unsafe {
                (
                    &mut *this.cast::<$of>(),
                    $crate::bridge::host_of(host),
                    $crate::bridge::arguments::<($($t,)*)>(data, size),
                )
            };
            let answer: $r = $body;
            $crate::bridge::Answer::new(answer)
        }
        $crate::ffi!($($rest)*);
    };
    ($(#[$doc:meta])* on $name:ident($this:ident: $of:ty; $($arg:ident: $t:ty),* $(,)?) -> $r:ty $body:block $($rest:tt)*) => {
        $crate::ffi!($(#[$doc])* on $name($this: $of, _host; $($arg: $t),*) -> $r $body $($rest)*);
    };
    ($(#[$doc:meta])* fill $name:ident($this:ident: $of:ty, $to:ident; $($arg:ident: $t:ty),* $(,)?) -> i64
        $body:block $($rest:tt)*) => {
        $(#[$doc])*
        /// # Safety
        ///
        /// See [`crate::bridge`].
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(
            this: *const std::ffi::c_void,
            data: *const u8,
            size: usize,
            to: *mut u8,
            room: usize,
        ) -> i64 {
            // SAFETY: the C++ side keeps to what crate::bridge says: the object is $of's, and the buffer the caller's.
            #[allow(unused_variables)]
            let ($this, $to, ($($arg,)*)) = unsafe {
                (
                    $crate::bridge::shared::<$of>(this),
                    $crate::bridge::borrow_mut(to, room),
                    $crate::bridge::arguments::<($($t,)*)>(data, size),
                )
            };
            $body
        }
        $crate::ffi!($($rest)*);
    };
    ($(#[$doc:meta])* fill $name:ident($to:ident; $($arg:ident: $t:ty),* $(,)?) -> i64 $body:block $($rest:tt)*) => {
        $(#[$doc])*
        /// # Safety
        ///
        /// See [`crate::bridge`].
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(
            _this: *const std::ffi::c_void,
            data: *const u8,
            size: usize,
            to: *mut u8,
            room: usize,
        ) -> i64 {
            // SAFETY: the C++ side keeps to what crate::bridge says: the buffer is the caller's.
            #[allow(unused_variables)]
            let ($to, ($($arg,)*)) = unsafe {
                ($crate::bridge::borrow_mut(to, room), $crate::bridge::arguments::<($($t,)*)>(data, size))
            };
            $body
        }
        $crate::ffi!($($rest)*);
    };
    (drop $name:ident($of:ty); $($rest:tt)*) => {
        /// # Safety
        ///
        /// See [`crate::bridge`].
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(this: *mut std::ffi::c_void) {
            // SAFETY: the C++ side keeps to what crate::bridge says: this is what `new` gave, once.
            drop(unsafe { Box::from_raw(this.cast::<$of>()) });
        }
        $crate::ffi!($($rest)*);
    };
}

#[cfg(test)]
mod tests {
    //! The form itself, with the C++ side played here: nano/NanoFfiCall.h has the same steps.

    use super::*;
    use std::ptr::null_mut;

    struct Counter {
        count: i64,
        host: Host,
        dropped: Vec<u8>,
    }

    impl Drop for Counter {
        fn drop(&mut self) {
            self.host.ask::<()>(9, &self.dropped);
        }
    }

    crate::ffi! {
        fn test_join(first: &[u8], more: Vec<&[u8]>) -> Vec<u8> {
            [vec![first], more].concat().concat()
        }
        fn test_nothing() -> () {}
        fn test_asks(host; times: i32) -> (i64, bool) {
            ((0..times).map(|i| host.ask::<i64>(1, (i, "x"))).sum(), host.stopped())
        }
        /// Each number asked for comes as a piece, and as question 1 asked meanwhile.
        fn test_pieces(host; upto: i32) -> (Vec<i64>, i32) {
            let mut taken = Vec::new();
            let given = host.ask_with::<i32>(2, upto, &mut |piece| {
                taken.push(host.ask::<i64>(1, (i32::from(piece[0]), "in")));
                taken.len() < 3
            });
            (taken, given)
        }
        new test_counter_new(host; from: i64) -> Counter {
            Counter { count: from, host, dropped: b"gone".to_vec() }
        }
        on test_counter_add(counter: Counter; more: i64) -> i64 {
            counter.count += more;
            counter.count
        }
        on test_counter_ask(counter: Counter, host; more: i32) -> i64 {
            counter.count + host.ask::<i64>(1, (more, "y"))
        }
        drop test_counter_free(Counter);
        fill test_counter_fill(counter: Counter, to; from: u8) -> i64 {
            to.iter_mut().zip(from..).for_each(|(byte, value)| *byte = value);
            counter.count
        }
        fill test_fill(to; with: u8) -> i64 {
            to.fill(with);
            to.len() as i64
        }
    }

    type Function = unsafe extern "C" fn(*mut c_void, *const Host, *const u8, usize) -> Answer;

    fn call<R: for<'a> Get<'a>>(
        function: Function,
        this: *mut c_void,
        host: Option<&Host>,
        arguments: impl Put,
    ) -> R {
        let mut out = Out::new();
        out.put(arguments);
        let out = out.into_bytes();
        let host = host.map_or(std::ptr::null(), std::ptr::from_ref);
        // SAFETY: everything outlives the call, and each test gives the object that the function is for.
        unsafe {
            let answer = function(this, host, out.as_ptr(), out.len());
            let value = arguments_of(&answer);
            nano_ffi_free(answer);
            value
        }
    }

    type Fill = unsafe extern "C" fn(*const c_void, *const u8, usize, *mut u8, usize) -> i64;

    fn fill(function: Fill, this: *mut c_void, to: &mut [u8], arguments: impl Put) -> i64 {
        let mut out = Out::new();
        out.put(arguments);
        let out = out.into_bytes();
        // SAFETY: everything outlives the call, and each test gives the object that the function is for.
        unsafe { function(this, out.as_ptr(), out.len(), to.as_mut_ptr(), to.len()) }
    }

    fn arguments_of<R: for<'a> Get<'a>>(answer: &Answer) -> R {
        // SAFETY: an Answer's bytes are there until nano_ffi_free.
        unsafe { arguments(answer.data, answer.size) }
    }

    /// Writes down what it is asked, and answers question 1 with twice the number, question 2 with so many pieces and
    /// how many were wanted.
    unsafe extern "C" fn ask(
        context: *mut c_void,
        which: u32,
        asked: *const u8,
        size: usize,
        to: *mut c_void,
    ) {
        // SAFETY: host() gives this Vec, and the bytes are there through the call.
        let (heard, asked) = unsafe { (&mut *context.cast::<Vec<String>>(), borrow(asked, size)) };
        let mut asked = In::new(asked);
        let mut answer = Out::new();
        if which == 1 {
            let (number, text) = asked.get::<(i32, Vec<u8>)>();
            heard.push(format!("{number}{}", text.escape_ascii()));
            answer.put(i64::from(number) * 2);
        } else if which == 2 {
            let mut given = 0;
            for number in 0..asked.get::<i32>() {
                given = number + 1;
                // SAFETY: `to` is what this call got; the piece is there through the call.
                if !unsafe { nano_ffi_piece(to, &(number as u8), 1) } {
                    break;
                }
            }
            answer.put(given);
        } else {
            heard.push(asked.get::<Vec<u8>>().escape_ascii().to_string());
        }
        asked.end();
        let answer = answer.into_bytes();
        // SAFETY: `to` is what this call got.
        unsafe { nano_ffi_answer(to, answer.as_ptr(), answer.len()) };
    }

    fn host(heard: &mut Vec<String>, stopped: Option<&AtomicBool>) -> Host {
        Host {
            context: std::ptr::from_mut(heard).cast(),
            ask: Some(ask),
            stopped: stopped.map_or(std::ptr::null(), std::ptr::from_ref),
        }
    }

    #[test]
    fn arguments_and_an_answer() {
        let joined: Vec<u8> = call(test_join, null_mut(), None, ("a", vec!["b", "", "c"]));
        assert_eq!(joined, b"abc");
        let empty: Vec<u8> = call(test_join, null_mut(), None, ("", Vec::<&str>::new()));
        assert_eq!(empty, b"");
        // SAFETY: no arguments, as C++ writes them: nothing at all.
        let answer = unsafe { test_nothing(null_mut(), std::ptr::null(), std::ptr::null(), 0) };
        arguments_of::<()>(&answer);
        // SAFETY: once.
        unsafe { nano_ffi_free(answer) };
    }

    #[test]
    fn a_function_asks_back_and_sees_the_stop() {
        let mut heard = Vec::new();
        let stop = AtomicBool::new(false);
        let mut asked =
            |stop| call::<(i64, bool)>(test_asks, null_mut(), Some(&host(&mut heard, stop)), 4i32);
        assert_eq!(asked(None), (12, false));
        assert_eq!(asked(Some(&stop)), (12, false));
        stop.store(true, Ordering::Relaxed);
        assert_eq!(asked(Some(&stop)), (12, true));
        assert_eq!(heard[..4], ["0x", "1x", "2x", "3x"]);
        assert_eq!(heard.len(), 12);
    }

    #[test]
    fn an_answer_comes_in_pieces_until_no_more_are_wanted() {
        let mut heard = Vec::new();
        let host = host(&mut heard, None);
        let pieces =
            |upto: i32| call::<(Vec<i64>, i32)>(test_pieces, null_mut(), Some(&host), upto);
        assert_eq!(pieces(0), (vec![], 0));
        assert_eq!(pieces(2), (vec![0, 2], 2));
        assert_eq!(pieces(9), (vec![0, 2, 4], 3));
    }

    #[test]
    fn an_object_lives_until_it_is_freed() {
        let mut heard = Vec::new();
        let kept = host(&mut heard, None);
        let mut out = Out::new();
        out.put(40i64);
        let out = out.into_bytes();
        // SAFETY: `kept` outlives the object, which is freed below, once.
        let this = unsafe { test_counter_new(&kept, out.as_ptr(), out.len()) };
        assert_eq!(call::<i64>(test_counter_add, this, None, 1i64), 41);
        assert_eq!(call::<i64>(test_counter_add, this, None, 1i64), 42);
        assert_eq!(call::<i64>(test_counter_ask, this, Some(&kept), 4i32), 50);
        let mut room = [0; 4];
        assert_eq!(fill(test_counter_fill, this, &mut room[..3], 7u8), 42);
        assert_eq!(room, [7, 8, 9, 0]);
        // SAFETY: as above.
        unsafe { test_counter_free(this) };
        assert_eq!(heard, ["4y", "gone"]);
    }

    #[test]
    fn a_buffer_of_the_callers_is_filled() {
        let mut room = [0; 4];
        assert_eq!(fill(test_fill, null_mut(), &mut room[1..3], 5u8), 2);
        assert_eq!(room, [0, 5, 5, 0]);
        // SAFETY: no room, as an empty vector of C++'s has it: a null pointer.
        let none = unsafe {
            test_fill(
                null_mut(),
                [2, 0, 0, 0, 0, 0, 0, 0, 0].as_ptr(),
                9,
                null_mut(),
                0,
            )
        };
        assert_eq!(none, 0);
    }
}
