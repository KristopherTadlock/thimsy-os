// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoTsPacket.h, which a player asks for each packet, against ts_read's packet: ts_packet.cpp, compiled here with
//! the computer's g++ (CXX names another), gets the packets that this gets, whole ones and damaged ones, the same at
//! every run.

use std::fmt::Write;
use std::path::Path;
use std::process::{Command, Stdio};

use nano_core::ts_read::packet::{PACKET, PTS_WRAP, SECOND, pcr, pes_pts, pts_diff, read};

/// The same numbers at every run (xorshift).
struct Random(u64);

impl Random {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }

    /// Bytes that are often a packet with a PES or a clock in it.
    fn packet(&mut self) -> [u8; PACKET] {
        let mut packet = [0; PACKET];
        packet.fill_with(|| self.next() as u8);
        if !self.next().is_multiple_of(16) {
            packet[0] = 0x47;
            packet[1] &= 0x7f;
        }
        let from = match self.next() % 4 {
            0 => 4,
            _ => {
                packet[3] |= 0x30;
                packet[4] = (self.next() % 200) as u8;
                5 + usize::from(packet[4])
            }
        };
        if let Some(pes) = packet.get_mut(from..from + 14) {
            pes[..3].copy_from_slice(&[0, 0, (!self.next().is_multiple_of(8)).into()]);
            pes[6] = pes[6] & 0x3f | 0x80;
            pes[8] %= 16;
        }
        packet
    }
}

fn answer(packet: &[u8; PACKET], pid: i32) -> String {
    let mut out = format!("{} ", pcr(packet, pid).unwrap_or(-1));
    match read(packet) {
        None => out += "none",
        Some(p) => {
            let pts = pes_pts(p.payload).unwrap_or(-1);
            let cc = p.cc;
            write!(
                out,
                "{} {} {cc} {} {pts}",
                p.pid,
                u8::from(p.start),
                p.payload.len()
            )
            .unwrap();
        }
    }
    out
}

#[test]
fn the_header_reads_a_packet_as_this_does() {
    let here = Path::new(env!("CARGO_MANIFEST_DIR"));
    let program = Path::new(env!("CARGO_TARGET_TMPDIR")).join("ts_packet");
    let compiler = std::env::var("CXX").unwrap_or_else(|_| "g++".into());
    let mut words = compiler.split_whitespace();
    let compiled = Command::new(words.next().unwrap())
        .args(words)
        .args(["-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-I"])
        .arg(here.join("../../../nano"))
        .arg(here.join("tests/ts_packet.cpp"))
        .arg("-o")
        .arg(&program)
        .status()
        .expect("a C++ compiler");
    assert!(compiled.success());

    let mut random = Random(0x9e37_79b9_7f4a_7c15);
    let mut questions = Vec::new();
    let mut answers = vec![format!("{PACKET} {SECOND} {PTS_WRAP}")];
    for i in 0..100_000_u32 {
        let packet = random.packet();
        let own = i32::from(packet[1] & 0x1f) << 8 | i32::from(packet[2]);
        let pid = if i.is_multiple_of(8) { own ^ 1 } else { own };
        let (a, b) = (random.next() as i64 >> 28, random.next() as i64 >> 28);
        questions.extend_from_slice(&packet);
        questions.extend_from_slice(&pid.to_le_bytes());
        questions.extend_from_slice(&a.to_le_bytes());
        questions.extend_from_slice(&b.to_le_bytes());
        answers.push(format!("{} {}", answer(&packet, pid), pts_diff(a, b)));
    }
    let asked = program.with_extension("in");
    std::fs::write(&asked, questions).unwrap();
    let output = Command::new(&program)
        .stdin(std::fs::File::open(&asked).unwrap())
        .stderr(Stdio::inherit())
        .output()
        .unwrap();
    assert!(output.status.success());
    let said = String::from_utf8(output.stdout).unwrap();
    let mut said = said.lines();
    for (i, answer) in answers.iter().enumerate() {
        assert_eq!(said.next(), Some(&answer[..]), "question {i}");
    }
    assert_eq!(said.next(), None);
}
