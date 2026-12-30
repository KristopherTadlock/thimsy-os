// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Packets, and the times in them. The player's loop reads each packet in C++, some thousands a second:
//! nano/NanoTsPacket.h has these same fields, and tests/ts_packet.rs holds the two together.

/// The size of a packet.
pub const PACKET: usize = 188;
/// The clock's ticks.
pub const SECOND: i64 = 90000;
/// A time has 33 bits: it starts again after 26.5 hours.
pub const PTS_WRAP: i64 = 1 << 33;
/// What every packet begins with.
pub const SYNC: u8 = 0x47;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Packet<'a> {
    pub pid: i32,
    /// A section or PES begins in it.
    pub start: bool,
    /// The continuity counter.
    pub cc: u8,
    /// 1 to 184 bytes.
    pub payload: &'a [u8],
}

/// Whose packet it is.
pub fn pid_of(packet: &[u8; PACKET]) -> i32 {
    i32::from(packet[1] & 0x1f) << 8 | i32::from(packet[2])
}

/// None when it is out of step, was received with errors, or carries nothing.
pub fn read(packet: &[u8; PACKET]) -> Option<Packet<'_>> {
    if packet[0] != SYNC || packet[1] & 0x80 != 0 {
        return None;
    }
    let from = match packet[3] >> 4 & 3 {
        1 => 4,
        // The length of what stands before the payload may say up to 255.
        3 => 5 + usize::from(packet[4]),
        _ => return None,
    };
    let payload = packet.get(from..).filter(|p| !p.is_empty())?;
    Some(Packet {
        pid: pid_of(packet),
        start: packet[1] & 0x40 != 0,
        cc: packet[3] & 0x0f,
        payload,
    })
}

/// The whole packets of `bytes` in their order; what is left at the end is none.
pub fn each(bytes: &[u8]) -> impl Iterator<Item = &[u8; PACKET]> {
    bytes.as_chunks().0.iter()
}

/// The program clock (PCR, 90 kHz) in the packet, when it is on `pid` and has one.
pub fn pcr(packet: &[u8; PACKET], pid: i32) -> Option<i64> {
    if packet[0] != SYNC || packet[1] & 0x80 != 0 || pid_of(packet) != pid {
        return None;
    }
    if packet[3] & 0x20 == 0 || packet[4] < 7 || packet[5] & 0x10 == 0 {
        return None;
    }
    let at = |i: usize| i64::from(packet[i]);
    Some(at(6) << 25 | at(7) << 17 | at(8) << 9 | at(9) << 1 | at(10) >> 7)
}

/// `a` - `b` for two times less than 13 hours apart, whichever side of the counter's wrap each is on.
pub fn pts_diff(a: i64, b: i64) -> i64 {
    let ahead = a.wrapping_sub(b) & (PTS_WRAP - 1);
    if ahead >= PTS_WRAP / 2 {
        ahead - PTS_WRAP
    } else {
        ahead
    }
}

pub fn apart(a: i64, b: i64) -> i64 {
    pts_diff(a, b).abs()
}

/// The PTS (90 kHz) of the PES that begins `pes`; None when it is not one or has none.
pub fn pes_pts(pes: &[u8]) -> Option<i64> {
    let head: &[u8; 14] = pes.first_chunk()?;
    if head[..3] != [0, 0, 1] || head[6] & 0xc0 != 0x80 || head[7] & 0x80 == 0 || head[8] < 5 {
        return None;
    }
    let at = |i: usize, bits: u8| i64::from(head[9 + i] & bits);
    Some(
        at(0, 0x0e) << 29
            | at(1, 0xff) << 22
            | at(2, 0xfe) << 14
            | at(3, 0xff) << 7
            | at(4, 0xff) >> 1,
    )
}
