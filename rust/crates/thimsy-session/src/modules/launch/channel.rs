// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The launch channel: one ASCII message per SOCK_SEQPACKET packet, a trailing "\n" ignored. thimsy-stage's
//! core/protocol.rs has the other end and what each message means.

use std::ffi::c_int;
use std::io;
use std::os::fd::{AsRawFd, OwnedFd, RawFd};

use thimsy_base::number::Pieces;
use thimsy_base::process::{SIGCONT, SIGKILL, SIGTERM, Status};
use thimsy_base::show;
use thimsy_base::socket::{Packet, receive_packet, send_packet};
use thimsy_base::sys::{EAGAIN, EINTR, code};

use super::Active;

pub const CHANNEL_VERSION: u32 = 1;

/// The session closes the game (STAGE-2, W40-D1): the stage's ladder, or Close Game's kill at once. "close save" is a
/// power-off's or reboot's with Quick Resume on: RetroArch writes its auto state at this quit.
pub const CLOSE: &str = "close";
pub const CLOSE_SAVE: &str = "close save";
pub const CLOSE_NOW: &str = "close now";

/// What a stage says.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum FromStage {
    Hello(u32),
    /// Fork the game. With the descriptors of its stdin, stdout and stderr (0, 1, 2) that are named, in this order.
    Spawn(Vec<usize>),
    /// The answers to "freeze sleep" and "thaw sleep"; the failed ones with why
    Frozen,
    FreezeFailed(String),
    Thawed,
    ThawFailed(String),
    /// The old game is gone, the overlay kept (a switch).
    Between,
    NextFailed(String),
    /// How the session's `close` or `close save` ended (graceful, term or killed; `close now` sends none), and whether
    /// RetroArch said that its auto state is written
    Closed {
        how: String,
        saved: bool,
    },
    /// SIGTERM, SIGCONT or SIGKILL for the game, which the stage's user may not signal
    Signal(c_int),
    /// Keep Running: the game is frozen, the overlay and the rescue stopped.
    Parked,
    Unparked,
    UnparkFailed(String),
}

/// The text after the first `n` words, for a <why> that has spaces.
fn rest_after(mut text: &[u8], n: usize) -> String {
    let from = |text: &[u8], space: bool| {
        let end = text.iter().position(|c| (*c == b' ') == space);
        end.unwrap_or(text.len())
    };
    for _ in 0..n {
        text = &text[from(text, false)..];
        text = &text[from(text, true)..];
    }
    show(&text[from(text, false)..]).into_owned()
}

/// Reads a packet, or says what is wrong with it.
pub fn parse_message(packet: &[u8]) -> Result<FromStage, String> {
    let end = packet.iter().rposition(|c| !b"\r\n".contains(c));
    let packet = &packet[..end.map_or(0, |last| last + 1)];
    let mut pieces = Pieces(packet);
    let words: Vec<&[u8]> = std::iter::from_fn(|| pieces.word()).collect();
    let version = |text: &[u8]| -> Option<u32> {
        let digits = text.len() < 6 && text.iter().all(u8::is_ascii_digit);
        std::str::from_utf8(text).ok().filter(|_| digits)?.parse().ok()
    };
    let unknown = || {
        let start = &packet[..packet.len().min(40)];
        Err(format!("unknown message \"{}\"", show(start)))
    };
    Ok(match &words[..] {
        [] => return Err("empty message".into()),
        [b"hello", number] => match version(number) {
            Some(number) => FromStage::Hello(number),
            None => return unknown(),
        },
        [b"between"] => FromStage::Between,
        [b"next-failed", ..] => FromStage::NextFailed(rest_after(packet, 1)),
        [b"spawn", names @ ..] => FromStage::Spawn(parse_stdio(names)?),
        // Exactly the three signals that the stage's ladder and thaw send, by name.
        [b"signal", b"term"] => FromStage::Signal(SIGTERM),
        [b"signal", b"cont"] => FromStage::Signal(SIGCONT),
        [b"signal", b"kill"] => FromStage::Signal(SIGKILL),
        [b"closed", how @ (b"graceful" | b"term" | b"killed"), saved @ ..]
            if matches!(saved, [] | [b"saved"]) =>
        {
            FromStage::Closed {
                how: show(how).into_owned(),
                saved: !saved.is_empty(),
            }
        }
        [b"parked"] => FromStage::Parked,
        [b"unparked"] => FromStage::Unparked,
        [b"unpark-failed", ..] => FromStage::UnparkFailed(rest_after(packet, 1)),
        [b"frozen", b"sleep"] => FromStage::Frozen,
        [b"thawed", b"sleep"] => FromStage::Thawed,
        [b"freeze-failed", b"sleep", ..] => FromStage::FreezeFailed(rest_after(packet, 2)),
        [b"thaw-failed", b"sleep", ..] => FromStage::ThawFailed(rest_after(packet, 2)),
        _ => return unknown(),
    })
}

/// stdin, stdout, stderr: each at most once, in that order.
fn parse_stdio(names: &[&[u8]]) -> Result<Vec<usize>, String> {
    let mut order = [&b"stdin"[..], b"stdout", b"stderr"]
        .into_iter()
        .enumerate();
    let number = |name: &&[u8]| {
        let found = order.find(|(_, known)| known == name);
        found
            .map(|(number, _)| number)
            .ok_or_else(|| format!("spawn: bad name \"{}\"", show(name)))
    };
    names.iter().map(number).collect()
}

/// "exited <pid> code <n>" or "exited <pid> signal <n>"
pub fn exited_message(pid: i32, how: Status) -> String {
    match how {
        Status::Signaled(signal) => format!("exited {pid} signal {signal}"),
        how => format!("exited {pid} code {}", exit_status(how)),
    }
}

/// "exit 1" or "signal 9", for the log
pub(super) fn how_ended(how: Status) -> String {
    match how {
        Status::Signaled(signal) => format!("signal {signal}"),
        how => format!("exit {}", exit_status(how)),
    }
}

fn exit_status(how: Status) -> i32 {
    match how {
        Status::Exited(code) => code,
        _ => 0,
    }
}

/// One packet, without waiting. None: the other side has closed. The text of one that did not fit is "(truncated)".
pub(super) fn receive(channel: RawFd) -> io::Result<Option<Packet>> {
    let packet = loop {
        match receive_packet(channel) {
            Err(e) if code(&e) == EINTR => {}
            packet => break packet?,
        }
    };
    Ok(packet.map(|mut packet| {
        if packet.cut {
            packet.text = b"(truncated)".into();
        }
        packet
    }))
}

/// There is nothing to read now.
pub(super) fn is_dry(e: &io::Error) -> bool {
    code(e) == EAGAIN
}

impl Active {
    /// The session's end of its channel, while it is open
    pub(super) fn end(&self) -> Option<RawFd> {
        self.channel.as_ref().map(OwnedFd::as_raw_fd)
    }

    /// Tells its stage something, with copies of `fds`.
    pub(super) fn tell(&self, text: impl AsRef<[u8]>, fds: &[RawFd]) -> io::Result<()> {
        let end = self.end().ok_or(io::ErrorKind::NotConnected)?;
        loop {
            match send_packet(end, text.as_ref(), fds) {
                Err(e) if code(&e) == EINTR => {}
                sent => return sent,
            }
        }
    }

    /// The same without any. False: it could not be told.
    pub(super) fn say(&self, text: impl AsRef<[u8]>) -> bool {
        self.tell(text, &[]).is_ok()
    }
}
