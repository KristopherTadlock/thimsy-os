// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Sockets that std::net does not have: SOCK_SEQPACKET ones, whose packets carry descriptors and whose peer the kernel
//! names, and netlink ones, which the kernel sends its uevents and the changes of network interfaces to.

use std::ffi::{c_int, c_uint, c_void};
use std::io;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd, RawFd};
use std::os::unix::fs::{FileTypeExt, PermissionsExt};

use crate::sys::{EINVAL, O_CLOEXEC, O_NONBLOCK, check};
use crate::{path as as_path, show};

/// The longest packet read; more of one is cut off.
pub const MAX_PACKET: usize = 512;
/// The most descriptors in one packet; the kernel closes more.
pub const MAX_FDS: usize = 4;

const AF_UNIX: u16 = 1;
const AF_NETLINK: u16 = 16;
const SOCK_DGRAM: c_int = 2;
const SOCK_SEQPACKET: c_int = 5;
/// SOCK_NONBLOCK and SOCK_CLOEXEC are the open flags' numbers.
const SOCK_FLAGS: c_int = O_NONBLOCK | O_CLOEXEC;
const SOL_SOCKET: c_int = 1;
const SO_PEERCRED: c_int = 17;
const SO_RCVBUFFORCE: c_int = 33;
const SCM_RIGHTS: c_int = 1;
const MSG_CTRUNC: c_int = 8;
const MSG_TRUNC: c_int = 0x20;
const MSG_DONTWAIT: c_int = 0x40;
const MSG_NOSIGNAL: c_int = 0x4000;
const MSG_CMSG_CLOEXEC: c_int = 0x4000_0000;
const NETLINK_ROUTE: c_int = 0;
const NETLINK_KOBJECT_UEVENT: c_int = 15;

#[repr(C)]
struct SockaddrUn {
    family: u16,
    path: [u8; 108],
}

#[repr(C)]
struct SockaddrNl {
    family: u16,
    pad: u16,
    pid: u32,
    groups: u32,
}

#[repr(C)]
struct IoVec {
    base: *mut c_void,
    length: usize,
}

/// glibc's struct msghdr on 64-bit Linux.
#[repr(C)]
struct Message {
    name: *mut c_void,
    name_length: c_uint,
    parts: *mut IoVec,
    part_count: usize,
    control: *mut c_void,
    control_length: usize,
    flags: c_int,
}

/// Room for one struct cmsghdr and its descriptors: CMSG_SPACE(MAX_FDS * 4).
#[repr(C)]
struct Control {
    /// The header and the descriptors together
    length: usize,
    level: c_int,
    kind: c_int,
    fds: [c_int; MAX_FDS],
}

const CONTROL_HEADER: usize = size_of::<Control>() - size_of::<[c_int; MAX_FDS]>();

#[repr(C)]
struct Credentials {
    pid: i32,
    uid: u32,
    gid: u32,
}

unsafe extern "C" {
    fn accept4(fd: c_int, address: *mut c_void, length: *mut c_uint, flags: c_int) -> c_int;
    fn bind(fd: c_int, address: *const c_void, length: c_uint) -> c_int;
    fn getsockopt(
        fd: c_int,
        level: c_int,
        name: c_int,
        value: *mut c_void,
        length: *mut c_uint,
    ) -> c_int;
    fn listen(fd: c_int, backlog: c_int) -> c_int;
    fn recv(fd: c_int, buffer: *mut c_void, size: usize, flags: c_int) -> isize;
    fn recvmsg(fd: c_int, message: *mut Message, flags: c_int) -> isize;
    fn sendmsg(fd: c_int, message: *const Message, flags: c_int) -> isize;
    fn sendto(
        fd: c_int,
        buffer: *const c_void,
        size: usize,
        flags: c_int,
        address: *const c_void,
        length: c_uint,
    ) -> isize;
    fn setsockopt(
        fd: c_int,
        level: c_int,
        name: c_int,
        value: *const c_void,
        length: c_uint,
    ) -> c_int;
    fn socket(family: c_int, kind: c_int, protocol: c_int) -> c_int;
    fn socketpair(family: c_int, kind: c_int, protocol: c_int, fds: *mut [c_int; 2]) -> c_int;
}

fn new_socket(family: u16, kind: c_int, protocol: c_int) -> io::Result<OwnedFd> {
    // SAFETY: no memory is passed.
    let fd = check(unsafe { socket(family.into(), kind | SOCK_FLAGS, protocol) })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

/// Any address struct as bind takes it.
fn bind_to<A>(fd: &OwnedFd, address: &A) -> io::Result<()> {
    let length = size_of::<A>() as c_uint;
    // SAFETY: the pointer and the length are the struct's.
    check(unsafe { bind(fd.as_raw_fd(), (&raw const *address).cast(), length) }).map(drop)
}

/// A packet and the descriptors that came with it, closed at an exec.
#[derive(Debug)]
pub struct Packet {
    pub text: Vec<u8>,
    pub fds: Vec<OwnedFd>,
    /// It had more text or descriptors than there is room for.
    pub cut: bool,
}

/// Two sockets that send packets to each other, closed at an exec. They wait, unless a call says not to.
pub fn packet_pair() -> io::Result<(OwnedFd, OwnedFd)> {
    let mut fds = [-1; 2];
    // SAFETY: the kernel writes the two numbers.
    check(unsafe { socketpair(AF_UNIX.into(), SOCK_SEQPACKET | O_CLOEXEC, 0, &mut fds) })?;
    // SAFETY: two new descriptors that nothing else owns.
    Ok(unsafe { (OwnedFd::from_raw_fd(fds[0]), OwnedFd::from_raw_fd(fds[1])) })
}

/// One packet, without waiting (EAGAIN when there is none). None at the end: the other side has closed.
pub fn receive_packet(fd: RawFd) -> io::Result<Option<Packet>> {
    let mut text = vec![0; MAX_PACKET];
    let mut part = IoVec {
        base: text.as_mut_ptr().cast(),
        length: text.len(),
    };
    let mut control = Control {
        length: 0,
        level: 0,
        kind: 0,
        fds: [-1; MAX_FDS],
    };
    let mut message = Message {
        name: std::ptr::null_mut(),
        name_length: 0,
        parts: &mut part,
        part_count: 1,
        control: (&raw mut control).cast(),
        control_length: size_of::<Control>(),
        flags: 0,
    };
    // SAFETY: the message names `text` and `control` with their sizes, which the kernel writes into.
    let n = unsafe { recvmsg(fd, &mut message, MSG_DONTWAIT | MSG_CMSG_CLOEXEC) };
    let n = usize::try_from(n).map_err(|_| io::Error::last_os_error())?;
    // The socket has no option set that brings another kind of control message, so there is one at most.
    let mut fds = Vec::new();
    if message.control_length >= CONTROL_HEADER
        && (control.level, control.kind) == (SOL_SOCKET, SCM_RIGHTS)
    {
        let count = (control.length - CONTROL_HEADER) / size_of::<c_int>();
        for fd in &control.fds[..count.min(MAX_FDS)] {
            // SAFETY: the kernel made it for this process with the packet, and nothing else owns it.
            fds.push(unsafe { OwnedFd::from_raw_fd(*fd) });
        }
    }
    if n == 0 {
        return Ok(None);
    }
    text.truncate(n);
    let cut = message.flags & (MSG_TRUNC | MSG_CTRUNC) != 0;
    Ok(Some(Packet { text, fds, cut }))
}

/// Sends one packet with copies of `fds`, without waiting; an error, never SIGPIPE, when the other side has gone.
pub fn send_packet(fd: RawFd, text: &[u8], fds: &[RawFd]) -> io::Result<()> {
    if fds.len() > MAX_FDS {
        return Err(io::Error::from_raw_os_error(EINVAL));
    }
    let mut part = IoVec {
        base: text.as_ptr().cast_mut().cast(),
        length: text.len(),
    };
    let length = CONTROL_HEADER + size_of_val(fds);
    let mut control = Control {
        length,
        level: SOL_SOCKET,
        kind: SCM_RIGHTS,
        fds: [0; MAX_FDS],
    };
    control.fds[..fds.len()].copy_from_slice(fds);
    let with_fds = !fds.is_empty();
    let message = Message {
        name: std::ptr::null_mut(),
        name_length: 0,
        parts: &mut part,
        part_count: 1,
        control: if with_fds {
            (&raw mut control).cast()
        } else {
            std::ptr::null_mut()
        },
        // CMSG_SPACE: up to the next 8 bytes.
        control_length: if with_fds {
            length.next_multiple_of(8)
        } else {
            0
        },
        flags: 0,
    };
    // SAFETY: the message names `text` and `control` with their sizes, which the kernel reads.
    let n = unsafe { sendmsg(fd, &message, MSG_DONTWAIT | MSG_NOSIGNAL) };
    match usize::try_from(n) {
        Ok(n) if n == text.len() => Ok(()),
        Ok(_) => Err(io::ErrorKind::WriteZero.into()),
        Err(_) => Err(io::Error::last_os_error()),
    }
}

/// Who is at the other end of a Unix socket, as the kernel saw it at the connection.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Peer {
    pub uid: u32,
    pub pid: i32,
}

pub fn peer(fd: RawFd) -> Option<Peer> {
    let mut found = Credentials {
        pid: 0,
        uid: 0,
        gid: 0,
    };
    let whole = size_of::<Credentials>() as c_uint;
    let mut length = whole;
    // SAFETY: the kernel writes one struct ucred, whose size it is given.
    let result = unsafe {
        getsockopt(
            fd,
            SOL_SOCKET,
            SO_PEERCRED,
            (&raw mut found).cast(),
            &mut length,
        )
    };
    (result == 0 && length == whole).then_some(Peer {
        uid: found.uid,
        pid: found.pid,
    })
}

/// A socket that listens for packets at `path`, where a socket left from before is removed first. Everybody may
/// connect: who it is, the program asks of each ([`peer`]).
pub fn listen_for_packets(path: &[u8]) -> Result<OwnedFd, String> {
    let mut address = SockaddrUn {
        family: AF_UNIX,
        path: [0; 108],
    };
    let shown = show(path);
    if path.is_empty() || path.len() >= address.path.len() {
        return Err(format!("socket path too long: {shown}"));
    }
    address.path[..path.len()].copy_from_slice(path);
    let why = |what: &str, e: io::Error| {
        let reason = crate::sys::strerror(crate::sys::code(&e));
        if what == "socket" {
            format!("socket: {reason}")
        } else {
            format!("{shown}: {what}: {reason}")
        }
    };
    let fd = new_socket(AF_UNIX, SOCK_SEQPACKET, 0).map_err(|e| why("socket", e))?;
    let file = as_path(path);
    if std::fs::symlink_metadata(file).is_ok_and(|m| m.file_type().is_socket()) {
        let _ = std::fs::remove_file(file); // what is still there, bind reports
    }
    bind_to(&fd, &address).map_err(|e| why("bind", e))?;
    let _ = std::fs::set_permissions(file, PermissionsExt::from_mode(0o666));
    // SAFETY: no memory is passed.
    if let Err(e) = check(unsafe { listen(fd.as_raw_fd(), 16) }) {
        let _ = std::fs::remove_file(file);
        return Err(why("listen", e));
    }
    Ok(fd)
}

/// One connection that waits at a listening socket, non-blocking.
pub fn accept(listening: RawFd) -> io::Result<OwnedFd> {
    // SAFETY: with no room for an address the kernel writes none.
    let fd = check(unsafe {
        accept4(
            listening,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            SOCK_FLAGS,
        )
    })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

/// What a netlink socket is for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Netlink {
    /// The kernel tells of devices ([`crate::uevent`])
    Uevents,
    /// The kernel tells of network interfaces and routes
    Route,
}

impl SockaddrNl {
    /// Groups of listeners, as a mask.
    fn groups(groups: u32) -> Self {
        Self {
            family: AF_NETLINK,
            pad: 0,
            pid: 0,
            groups,
        }
    }
}

/// A netlink socket that hears nothing yet ([`join_groups`]), non-blocking.
pub fn netlink(kind: Netlink) -> io::Result<OwnedFd> {
    let protocol = match kind {
        Netlink::Uevents => NETLINK_KOBJECT_UEVENT,
        Netlink::Route => NETLINK_ROUTE,
    };
    new_socket(AF_NETLINK, SOCK_DGRAM, protocol)
}

/// Hears what is sent to these groups from now on. The kernel's own uevents and the changes of interfaces are group 1's.
pub fn join_groups(fd: &OwnedFd, groups: u32) -> io::Result<()> {
    bind_to(fd, &SockaddrNl::groups(groups))
}

/// Where the kernel tells of devices, non-blocking.
pub fn uevents() -> io::Result<OwnedFd> {
    let fd = netlink(Netlink::Uevents)?;
    join_groups(&fd, 1)?;
    Ok(fd)
}

/// Sends one message to the listeners of these groups, without waiting. ECONNREFUSED: there are none.
pub fn send_to_groups(fd: RawFd, message: &[u8], groups: u32) -> io::Result<()> {
    let to = SockaddrNl::groups(groups);
    // SAFETY: the message and the address with their sizes, which the kernel reads.
    let n = unsafe {
        sendto(
            fd,
            message.as_ptr().cast(),
            message.len(),
            MSG_DONTWAIT,
            (&raw const to).cast(),
            size_of::<SockaddrNl>() as c_uint,
        )
    };
    usize::try_from(n)
        .map(drop)
        .map_err(|_| io::Error::last_os_error())
}

/// Room for so many bytes that wait to be read, over the system's own limit (root alone may).
pub fn force_receive_buffer(fd: &OwnedFd, bytes: c_int) -> io::Result<()> {
    // SAFETY: one int, which the kernel reads.
    check(unsafe {
        setsockopt(
            fd.as_raw_fd(),
            SOL_SOCKET,
            SO_RCVBUFFORCE,
            (&raw const bytes).cast(),
            size_of::<c_int>() as c_uint,
        )
    })
    .map(drop)
}

/// One message of a datagram socket, without waiting; the bytes read.
pub fn receive(fd: RawFd, buffer: &mut [u8]) -> io::Result<usize> {
    // SAFETY: the pointer and the size are the slice's, which the kernel writes into.
    let n = unsafe { recv(fd, buffer.as_mut_ptr().cast(), buffer.len(), MSG_DONTWAIT) };
    usize::try_from(n).map_err(|_| io::Error::last_os_error())
}
