// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Kernel uevents: a NETLINK_KOBJECT_UEVENT socket on a device; on fake hardware a FIFO (and a replay file read once at
//! start) carrying the same messages as text, one record per block:
//!
//! ```text
//! add@/devices/platform/mmc1/block/mmcblk1/mmcblk1p5
//! ACTION=add
//! SUBSYSTEM=block
//! DEVNAME=mmcblk1p5
//! DEVTYPE=partition
//! PARTN=5
//! <blank line>
//! ```
//!
//! Both are read by thimsy_base::uevent (the text form is turned into the kernel's NUL-separated one first).
//!
//! The subsystem filter: the session wants block and input, and session modules (core/module.rs) add the subsystems
//! they declare (drm, power_supply, extcon, udc ...). Events of any other subsystem are dropped as they are read,
//! before they are parsed (a netlink datagram's SUBSYSTEM field is found without parsing the rest), so a busy subsystem
//! nobody asked for costs one scan per event. An empty filter passes everything.

use std::collections::BTreeSet;
use std::fs::{File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::fd::{AsRawFd, OwnedFd, RawFd};
use std::os::unix::fs::OpenOptionsExt;

use thimsy_base::socket::{self, Netlink};
use thimsy_base::sys::{self as base, EAGAIN, ECONNREFUSED, EINTR, ENOBUFS};
use thimsy_base::uevent::{self, Uevent};

use super::sys;

#[derive(Clone, Debug, Default)]
pub struct SubsystemFilter(BTreeSet<Vec<u8>>);

impl SubsystemFilter {
    pub fn new<S: Into<Vec<u8>>>(wanted: impl IntoIterator<Item = S>) -> Self {
        Self(wanted.into_iter().map(Into::into).collect())
    }

    pub fn add(&mut self, subsystem: impl Into<Vec<u8>>) {
        self.0.insert(subsystem.into());
    }

    /// True when the filter is empty or names the subsystem.
    pub fn wants(&self, subsystem: &[u8]) -> bool {
        self.0.is_empty() || self.0.contains(subsystem)
    }
}

/// The SUBSYSTEM value of a raw kernel message ("ACTION@DEVPATH\0KEY=VALUE\0..."), without parsing the rest; empty when
/// it has none.
pub fn raw_subsystem(message: &[u8]) -> &[u8] {
    let mut fields = message.split(|c| *c == 0).skip(1);
    fields
        .find_map(|field| field.strip_prefix(b"SUBSYSTEM="))
        .unwrap_or_default()
}

/// Takes the complete text records (each ends with a blank line) out of the buffer; an unfinished one stays there,
/// unless `flush`. Malformed records are skipped.
pub fn parse_text_uevents(buffer: &mut Vec<u8>, flush: bool) -> Vec<Uevent> {
    let mut out = Vec::new();
    let mut rest = &buffer[..];
    while !rest.is_empty() {
        let end = rest.windows(2).position(|pair| pair == b"\n\n");
        let record;
        (record, rest) = match end {
            Some(end) => (&rest[..end], &rest[end + 2..]),
            None if flush => (rest, &[][..]),
            None => break,
        };
        let mut message = Vec::new();
        for line in record.split(|c| *c == b'\n') {
            let line = line.strip_suffix(b"\r").unwrap_or(line);
            if !line.is_empty() {
                message.extend_from_slice(line);
                message.push(0);
            }
        }
        out.extend(uevent::parse(&message));
    }
    let left = rest.len();
    buffer.drain(..buffer.len() - left);
    out
}

enum From {
    Kernel(OwnedFd),
    Fifo { file: File, pending: Vec<u8> },
}

pub struct UeventSource {
    from: From,
    pub filter: SubsystemFilter,
}

/// What a read gave: the events that the filter wants.
#[derive(Debug, Default)]
pub struct Uevents {
    pub list: Vec<Uevent>,
    /// An error that will not pass: nothing more comes.
    pub ended: bool,
}

fn why(step: &str, e: &io::Error) -> String {
    format!("{step}: {}", base::strerror(base::code(e)))
}

impl UeventSource {
    pub fn netlink() -> Result<Self, String> {
        let fd = socket::netlink(Netlink::Uevents).map_err(|e| why("socket", &e))?;
        // Not root's: the system's own limit then.
        let _ = socket::force_receive_buffer(&fd, 1 << 20);
        socket::join_groups(&fd, 1).map_err(|e| why("bind", &e))?;
        Ok(Self {
            from: From::Kernel(fd),
            filter: SubsystemFilter::default(),
        })
    }

    /// The FIFO is made when it is missing.
    pub fn fifo(path: &[u8]) -> Result<Self, String> {
        let file = thimsy_base::path(path);
        if std::fs::metadata(file).is_err() {
            sys::make_fifo(path, 0o600).map_err(|e| why("mkfifo", &e))?;
        }
        // Read and write: with a writer open the FIFO never reports the end of the file between a test's writes.
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .custom_flags(base::O_NONBLOCK)
            .open(file)
            .map_err(|e| why("open", &e))?;
        Ok(Self {
            from: From::Fifo {
                file,
                pending: Vec::new(),
            },
            filter: SubsystemFilter::default(),
        })
    }

    pub fn fd(&self) -> RawFd {
        match &self.from {
            From::Kernel(fd) => fd.as_raw_fd(),
            From::Fifo { file, .. } => file.as_raw_fd(),
        }
    }

    /// Reads what is ready, without waiting.
    pub fn read(&mut self) -> Uevents {
        let mut out = Uevents::default();
        let filter = &self.filter;
        match &mut self.from {
            From::Kernel(fd) => {
                out.ended = !read_all(
                    8192,
                    |buffer| socket::receive(fd.as_raw_fd(), buffer),
                    |message| {
                        if filter.wants(raw_subsystem(message)) {
                            out.list.extend(uevent::parse(message));
                        }
                    },
                );
            }
            From::Fifo { file, pending } => {
                out.ended = !read_all(
                    4096,
                    |buffer| file.read(buffer),
                    |part| pending.extend_from_slice(part),
                );
                if !out.ended {
                    out.list = parse_text_uevents(pending, false);
                    out.list.retain(|e| filter.wants(e.get("SUBSYSTEM")));
                }
            }
        }
        out
    }
}

/// Reads until nothing is left; false on an error.
fn read_all(
    size: usize,
    mut read: impl FnMut(&mut [u8]) -> io::Result<usize>,
    mut take: impl FnMut(&[u8]),
) -> bool {
    let mut buffer = vec![0; size];
    loop {
        match read(&mut buffer) {
            Ok(0) => return true,
            Ok(n) => take(&buffer[..n]),
            Err(e) => match base::code(&e) {
                // ENOBUFS: events were lost; D10cards-style rescans cover it.
                EINTR | ENOBUFS => {}
                code => return code == EAGAIN,
            },
        }
    }
}

/// The group udev's own listeners join: libudev-zero's monitor (UDEV_MONITOR_NLGRP in its udev_monitor.c), as a mask.
/// The kernel sends to group 1 alone.
pub const UDEV_GROUP: u32 = 0x4;

/// Where the session repeats input uevents for the programs that run (core/input_repeater.rs).
pub enum UeventSink {
    Udev(OwnedFd),
    /// Fake hardware: each message is appended to this file as a text record ([`parse_text_uevents`] reads it).
    Text(Vec<u8>),
}

impl UeventSink {
    /// Needs CAP_NET_ADMIN, which the kernel asks of whoever sends to a uevent group.
    pub fn udev() -> Result<Self, String> {
        let fd = socket::netlink(Netlink::Uevents).map_err(|e| why("socket", &e))?;
        Ok(Self::Udev(fd))
    }

    /// One message in the kernel's form. Never waits. No listener is not a failure.
    pub fn send(&self, message: &[u8]) -> Result<(), String> {
        let sent = match self {
            Self::Udev(fd) => loop {
                match socket::send_to_groups(fd.as_raw_fd(), message, UDEV_GROUP) {
                    Err(e) if base::code(&e) == EINTR => {}
                    // Sent to the group, and nobody listens (no program runs).
                    Err(e) if base::code(&e) == ECONNREFUSED => break Ok(()),
                    result => break result,
                }
            },
            Self::Text(path) => {
                let line = |c: &u8| if *c == 0 { b'\n' } else { *c };
                let mut text: Vec<u8> = message.iter().map(line).collect();
                text.push(b'\n');
                let file = OpenOptions::new()
                    .append(true)
                    .create(true)
                    .mode(0o644)
                    .open(thimsy_base::path(path));
                file.and_then(|mut file| file.write_all(&text))
            }
        };
        sent.map_err(|e| base::strerror(base::code(&e)))
    }
}
