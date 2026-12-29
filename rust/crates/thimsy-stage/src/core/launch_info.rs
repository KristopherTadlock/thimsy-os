// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the stage reads of /run/thimsy/launch.json (docs/linux/overlay.md 4.2 and 4.4; Nano's launcher writes it,
//! LAUNCH-NANO; the session reads the same file, SESSION-LAUNCH).
//!
//! The fields, all optional but "definition":
//!   "definition"            the emulator definition's id (NanoEmuDefs), e.g. "retroarch"
//!   "kind"                  retroarch, standalone, port or app (the session's GameInfo.kind)
//!   "argv"                  the game's argv (an array of strings)
//!   "rom"                   the content: a ROM path, or a port's launch script
//!   "display"               "kms" (v1, the default) or "wayland" (O7)
//!   "close"                 the graceful step: "retroarch" (QUIT on stdin) or "sigterm"; by default "retroarch" for kind
//!                           retroarch or an argv[0] named retroarch
//!   "close_grace_ms"        the graceful step's wait (the definition's close.grace_ms; default 3000)
//!   "close_clean"           true: the program writes the end of a finished save only as it ends, so `close now` asks it
//!                           first (the definition's close.clean; ladder.rs, Clean)
//!   "output"                the connector the game runs on (also the stage's --output)
//!   "rotation"              0, 90, 180 or 270 (the panel turn; a switch takes the new one)
//! Unknown fields are ignored, so the launcher may add more ("first_frame_timeout_s" is the overlay's: nano's
//! DisplayOverlayPlane.cpp waits for the hook, 4.5).

use thimsy_base::json::{self, ParseOptions, Value};

use super::Ms;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LaunchInfo {
    pub definition: Vec<u8>,
    pub kind: Vec<u8>,
    pub argv: Vec<Vec<u8>>,
    pub rom: Vec<u8>,
    pub display: Vec<u8>,
    pub close: Vec<u8>,
    /// LadderConfig::grace of this launch
    pub close_grace: Ms,
    /// LadderConfig::clean of this launch
    pub close_clean: bool,
    pub output: Vec<u8>,
    pub rotation: i32,
}

impl Default for LaunchInfo {
    fn default() -> Self {
        Self {
            definition: vec![],
            kind: vec![],
            argv: vec![],
            rom: vec![],
            display: b"kms".to_vec(),
            close: vec![],
            close_grace: 3000,
            close_clean: false,
            output: vec![],
            rotation: 0,
        }
    }
}

/// The last path component ("/a/b/c.sh" -> "c.sh").
pub fn base_name(path: &[u8]) -> &[u8] {
    path.rsplit(|c| *c == b'/').next().unwrap_or(path)
}

/// A string field: absent or null is an empty text; any other type is an error.
fn string(doc: &Value, key: &str) -> Result<Vec<u8>, String> {
    match &doc[key] {
        Value::Null => Ok(vec![]),
        Value::String(s) => Ok(s.clone()),
        _ => Err(format!("\"{key}\" is not a string")),
    }
}

impl LaunchInfo {
    /// Parses launch.json's text. An error when it is not a JSON object, a field has the wrong type, or "definition" is
    /// missing.
    pub fn parse(text: &[u8]) -> Result<Self, String> {
        Self::read(text).map_err(|why| format!("launch.json: {why}"))
    }

    fn read(text: &[u8]) -> Result<Self, String> {
        // A ROM's name is as the drive has it, not always UTF-8.
        let doc = json::parse(text, ParseOptions { any_bytes: true })?;
        if !matches!(doc, Value::Object(_)) {
            return Err("not an object".into());
        }
        let mut info = Self {
            definition: string(&doc, "definition")?,
            ..Self::default()
        };
        if info.definition.is_empty() {
            return Err("no \"definition\"".into());
        }
        info.kind = string(&doc, "kind")?;
        info.rom = string(&doc, "rom")?;
        let display = string(&doc, "display")?;
        if !display.is_empty() {
            info.display = display;
        }
        info.close = string(&doc, "close")?;
        if !matches!(&info.close[..], b"" | b"retroarch" | b"sigterm") {
            return Err("\"close\" is neither \"retroarch\" nor \"sigterm\"".into());
        }
        match &doc["close_grace_ms"] {
            Value::Null => {}
            Value::Int(ms @ 0..=60000) => info.close_grace = *ms,
            _ => {
                return Err(
                    "\"close_grace_ms\" is not a whole number of milliseconds (0-60000)".into(),
                );
            }
        }
        match &doc["close_clean"] {
            Value::Null => {}
            Value::Bool(clean) => info.close_clean = *clean,
            _ => return Err("\"close_clean\" is not true or false".into()),
        }
        info.output = string(&doc, "output")?;
        match &doc["argv"] {
            Value::Null => {}
            Value::Array(argv) => {
                for arg in argv {
                    let Value::String(arg) = arg else {
                        return Err("an \"argv\" entry is not a string".into());
                    };
                    info.argv.push(arg.clone());
                }
            }
            _ => return Err("\"argv\" is not an array".into()),
        }
        match &doc["rotation"] {
            Value::Null => {}
            Value::Int(turn @ (0 | 90 | 180 | 270)) => info.rotation = *turn as i32,
            _ => return Err("\"rotation\" must be 0, 90, 180 or 270".into()),
        }
        Ok(info)
    }

    /// The graceful step is RetroArch's QUIT on its stdin (and the stage makes the command pipes).
    pub fn retroarch(&self) -> bool {
        match &self.close[..] {
            b"retroarch" => true,
            b"sigterm" => false,
            _ => {
                self.kind == b"retroarch"
                    || self
                        .argv
                        .first()
                        .is_some_and(|program| base_name(program) == b"retroarch")
            }
        }
    }

    pub fn port(&self) -> bool {
        self.kind == b"port"
    }

    /// A port's launch script: rom, or else the last argv entry.
    pub fn script(&self) -> &[u8] {
        if self.rom.is_empty() {
            self.argv.last().map_or(b"", |arg| arg)
        } else {
            &self.rom
        }
    }
}
