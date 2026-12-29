// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! RetroArch's commands, the rules Thimsy pauses it by (docs/linux/overlay.md section 6 and 2A.8): what GET_STATUS
//! answers, and when PAUSE_TOGGLE is sent at the pause and at the close, so that a game the player paused stays paused.
//! nano/NanoRetroArchCmd.h has the same rules for Android's Nano: a change belongs in both, and tests/unit/test_rust.py
//! holds their numbers and words together.

/// RetroArch's answer to GET_STATUS (RetroArch 1.22.2 command.c): "GET_STATUS PLAYING <system>,<game>,crc32=<x>",
/// "GET_STATUS PAUSED ..." or "GET_STATUS CONTENTLESS".
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Status {
    /// Nothing, or anything else
    NoAnswer,
    Playing,
    Paused,
    Contentless,
}

impl Status {
    pub fn parse(reply: &[u8]) -> Self {
        let Some(rest) = reply.strip_prefix(b"GET_STATUS ") else {
            return Self::NoAnswer;
        };
        match rest.split(|c| b" \n\r".contains(c)).next() {
            Some(b"PLAYING") => Self::Playing,
            Some(b"PAUSED") => Self::Paused,
            Some(b"CONTENTLESS") => Self::Contentless,
            _ => Self::NoAnswer,
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::NoAnswer => "no answer",
            Self::Playing => "PLAYING",
            Self::Paused => "PAUSED",
            Self::Contentless => "CONTENTLESS",
        }
    }
}

/// PAUSE_TOGGLE at the pause only when RetroArch is playing: a game the player paused stays paused. RetroArch's own menu
/// open without a player's pause reads as PLAYING, so it is toggled too, and toggled back at the close: harmless.
pub fn toggle_at_pause(now: Status) -> bool {
    now == Status::Playing
}

/// PAUSE_TOGGLE back at the close only when Thimsy toggled it and RetroArch is still paused.
pub fn toggle_at_resume(toggled_by_us: bool, now: Status) -> bool {
    toggled_by_us && now == Status::Paused
}

/// RetroArch answers GET_STATUS as it reads it and acts on a PAUSE_TOGGLE later in that frame. One that stood still under
/// the menu reads both at once, so its first answer is PLAYING and it is paused right after (RG ARC-D, 2026-12-28: the
/// game stayed paused with the menu gone). Each question more is read a frame later, so only this many PLAYING answers in
/// a row mean that the player unpaused it.
pub const PLAYING_ANSWERS: i32 = 3;

/// Quick Resume with RetroArch's Auto Save State off (docs/linux/DECISIONS.md CU-AUTOSAVE-OFF-2, patch 0009 of
/// linux/gpl/patches/retroarch): this command, sent before the quit, makes that one quit write the auto state. No setting
/// changes. The quit then prints what came of it on a line of its own ([`saved_state`]).
pub const SAVE_ON_QUIT: &str = "THIMSY_SAVE_ON_QUIT";

/// What RetroArch said at its quit of the auto state: written, or not (a core without states, a failed write, another
/// game than the one RetroArch was started with). None: the line is about something else.
pub fn saved_state(line: &[u8]) -> Option<bool> {
    let end = line
        .iter()
        .rposition(|c| !b"\r\n".contains(c))
        .map_or(0, |at| at + 1);
    match &line[..end] {
        b"THIMSY_STATE saved" => Some(true),
        b"THIMSY_STATE none" => Some(false),
        _ => None,
    }
}
