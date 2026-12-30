// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A name's addresses, and this device's own name.

use std::ffi::{CStr, c_char, c_int, c_uint};
use std::io;
use std::net::IpAddr;
use std::ptr;

use thimsy_base::sys::check;

const EAI_NONAME: c_int = -2;
const EAI_FAIL: c_int = -4;
const AI_ADDRCONFIG: c_int = 0x20;
const AF_INET: c_int = 2;
const AF_INET6: c_int = 10;
const SOCK_STREAM: c_int = 1;

/// struct addrinfo.
#[repr(C)]
struct AddrInfo {
    ai_flags: c_int,
    ai_family: c_int,
    ai_socktype: c_int,
    ai_protocol: c_int,
    ai_addrlen: c_uint,
    ai_addr: *const u8,
    ai_canonname: *const c_char,
    ai_next: *const AddrInfo,
}
same_in_c!(AddrInfo, addrinfo, ai_socktype, 8);
same_in_c!(AddrInfo, addrinfo, ai_addrlen, 16);
same_in_c!(AddrInfo, addrinfo, ai_addr, 24);
same_in_c!(AddrInfo, addrinfo, ai_canonname, 32);
same_in_c!(AddrInfo, addrinfo, ai_next, 40);
const _: () = assert!(size_of::<AddrInfo>() == 48);

unsafe extern "C" {
    fn freeaddrinfo(found: *const AddrInfo);
    fn gai_strerror(code: c_int) -> *const c_char;
    fn getaddrinfo(
        node: *const c_char,
        service: *const c_char,
        hints: *const AddrInfo,
        found: *mut *const AddrInfo,
    ) -> c_int;
    fn sethostname(name: *const c_char, length: usize) -> c_int;
}

/// A name's addresses, in getaddrinfo's order: only of the families that this device has an address of itself. An error
/// is getaddrinfo's text. It can take as long as the name servers do.
pub fn resolve(name: &CStr) -> Result<Vec<IpAddr>, String> {
    let hints = AddrInfo {
        ai_flags: AI_ADDRCONFIG,
        ai_family: 0,
        ai_socktype: SOCK_STREAM,
        ai_protocol: 0,
        ai_addrlen: 0,
        ai_addr: ptr::null(),
        ai_canonname: ptr::null(),
        ai_next: ptr::null(),
    };
    let mut list = ptr::null();
    // SAFETY: a string with its NUL, no service, the struct of hints, and room for the list's start.
    let result = unsafe { getaddrinfo(name.as_ptr(), ptr::null(), &hints, &mut list) };
    let why = |code| {
        // SAFETY: the call takes any number and gives a string that is never freed.
        let text = unsafe { CStr::from_ptr(gai_strerror(code)) };
        text.to_string_lossy().into_owned()
    };
    if result != 0 {
        return Err(why(result));
    }
    if list.is_null() {
        return Err(why(EAI_NONAME));
    }
    let mut found = Vec::new();
    let mut at = list;
    // SAFETY: the list's entries, ended by a null, each with an address as long as its family's: struct sockaddr_in has
    // its four bytes from 4 on, struct sockaddr_in6 its sixteen from 8 on.
    unsafe {
        while let Some(entry) = at.as_ref() {
            match entry.ai_family {
                AF_INET => found.push(entry.ai_addr.add(4).cast::<[u8; 4]>().read().into()),
                AF_INET6 => found.push(entry.ai_addr.add(8).cast::<[u8; 16]>().read().into()),
                _ => {}
            }
            at = entry.ai_next;
        }
        freeaddrinfo(list);
    }
    if found.is_empty() {
        return Err(why(EAI_FAIL));
    }
    Ok(found)
}

/// The kernel's host name.
pub fn set_host_name(name: &[u8]) -> io::Result<()> {
    // SAFETY: the pointer and the length are the slice's, which the call reads.
    check(unsafe { sethostname(name.as_ptr().cast(), name.len()) }).map(drop)
}
