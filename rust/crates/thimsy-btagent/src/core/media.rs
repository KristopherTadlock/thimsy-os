// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Bluetooth media buttons (FEATURE-GAPS M-5; DECISIONS.md CU-BT-MEDIA-1): the Linux side of what nano-144's
//! NanoMediaBridge does in system_server. BlueZ is the [`MediaBus`] (bluez.rs on the device, a fake in the tests). The one
//! function here that touches a file is [`read_meta_file`], the reader the daemon passes in.
//!
//! Nano's side is shared code (NanoMenuMedia.cpp) and unchanged; the key formats here are written from its documented
//! behaviour, nothing of Nano is copied or linked:
//!   - a headphone's or car's button: the bridge writes one transport command to sys.gammaos.nano.media ("play", "pause",
//!     "playpause", "stop", "next", "prev"); Nano runs it on the video player when one is up, else on the music or radio
//!     queue, and clears the key;
//!   - Nano publishes its player: sys.gammaos.nano.media.state ("playing", "paused", "stopped"), .kind ("music", "radio",
//!     "video", "stream", "none"), .pos and .dur (whole seconds), and on a track change writes
//!     /data/system/nano_media_meta.json ({"title", "artist", "album", "kind", "dur"}) and then bumps .meta, a generation
//!     number. A generation whose file cannot be read shows no title, artist or album (never the last track's). The number
//!     counts from 1 again in every Nano process, and Nano exits at each game launch, so the bridge forgets the one it read
//!     whenever the player has nothing loaded: the first track after a game may carry a number seen before, and its file
//!     is read all the same (after [`TITLE_WAIT`], if the number never moves).
//!   - the file is written by a thread of Nano's own, so .state, .kind, .pos and .dur of a new track come first and its
//!     .meta some milliseconds later, longer on a busy card. The remote is told a track's title and length together: BlueZ
//!     tells it "track changed" for each Metadata, and a remote that is still asking about the first one is not told of the
//!     second, so the old title with the new length could stay for the whole song. A length that comes alone waits for the
//!     title, at most [`TITLE_WAIT`] (it may be a length found late, or the next track may have the same tags).
//!
//! BlueZ's AVRCP target talks to a registered MPRIS player (org.bluez.Media1.RegisterPlayer): it calls the player's Play,
//! Pause, Stop, Next and Previous for the remote's buttons and shows the player's PlaybackStatus, Metadata and Position on
//! it. The bridge is that player: the methods become Nano's commands, Nano's keys become the properties. Nothing is
//! forwarded while Nano has nothing loaded (kind "none"), as NanoMediaBridge keeps its session inactive then.
//!
//! Position: BlueZ counts it on from the last value while playing, so the bridge sends it with a status or track change,
//! and otherwise only when Nano's .pos is more than [`SEEK_TOLERANCE`] away from that count (a seek): Nano's once-a-second
//! .pos never wakes the remote by itself. What BlueZ asks for itself (the registration's properties, Properties.Get and
//! GetAll) gets the position as it is now, counted on the same way ([`Media::state_now`]): the value last sent would leave
//! the remote behind by however long ago that was.

use std::fs::{File, Metadata};
use std::io::{self, Read};
use std::os::fd::AsRawFd;
use std::os::unix::fs::MetadataExt;
use std::rc::Rc;

use thimsy_base::json::{self, ParseOptions};
use thimsy_base::sys::{self, O_DIRECTORY, O_NOCTTY, O_NOFOLLOW, O_NONBLOCK, O_PATH, O_RDONLY};

use super::{Ms, World};

pub mod keys {
    pub const COMMAND: &str = "sys.gammaos.nano.media";
    pub const STATE: &str = "sys.gammaos.nano.media.state";
    pub const KIND: &str = "sys.gammaos.nano.media.kind";
    pub const POS: &str = "sys.gammaos.nano.media.pos";
    pub const DUR: &str = "sys.gammaos.nano.media.dur";
    pub const META: &str = "sys.gammaos.nano.media.meta";
}

/// The metadata file Nano writes (through /data, the link to the card's writable tree, I14).
pub const META_PATH: &str = "/data/system/nano_media_meta.json";
/// The most of it that is read: Nano's own file is a few hundred bytes.
pub const META_MOST: u64 = 64 * 1024;
/// The keys the main loop watches (.pos included, for a seek).
pub const WATCHED: [&str; 5] = [keys::STATE, keys::KIND, keys::POS, keys::DUR, keys::META];

const SEEK_TOLERANCE: Ms = 2000;
pub const TITLE_WAIT: Ms = 1000;

/// What is shown of a track.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Tags {
    pub title: String,
    /// one artist (MPRIS's xesam:artist holds it as a one-element list)
    pub artist: String,
    pub album: String,
}

/// The MPRIS player BlueZ sees.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Player {
    /// Nano has something loaded (kind other than "none")
    pub active: bool,
    /// MPRIS PlaybackStatus: "Playing", "Paused", "Stopped"
    pub status: &'static str,
    pub tags: Tags,
    /// mpris:length, in microseconds
    pub length: i64,
    /// Position, in microseconds, as last sent
    pub position: i64,
}

/// What changed, for PropertiesChanged.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Change {
    pub status: bool,
    pub metadata: bool,
    pub position: bool,
}

pub trait MediaBus {
    /// Sent as org.freedesktop.DBus.Properties.PropertiesChanged once BlueZ has the player.
    fn player_changed(&self, player: &Player, what: Change);
}

/// MPRIS method name -> Nano's command; None when the method is not one Nano runs (Seek, SetPosition, OpenUri).
pub fn nano_command(method: &str) -> Option<&'static str> {
    Some(match method {
        "Play" => "play",
        "Pause" => "pause",
        "PlayPause" => "playpause",
        "Stop" => "stop",
        "Next" => "next",
        "Previous" => "prev",
        _ => return None,
    })
}

/// Nano's state -> MPRIS PlaybackStatus.
pub fn mpris_status(state: &[u8]) -> &'static str {
    match state {
        b"playing" => "Playing",
        b"paused" => "Paused",
        _ => "Stopped",
    }
}

/// Nano's metadata file. None when the text is not a JSON object.
pub fn parse_meta(text: &[u8]) -> Option<Tags> {
    let meta = json::parse(text, ParseOptions::default()).ok()?;
    let json::Value::Object(_) = &meta else {
        return None;
    };
    let tag =
        |name| String::from_utf8_lossy(meta[name].as_bytes().unwrap_or_default()).into_owned();
    Some(Tags {
        title: tag("title"),
        artist: tag("artist"),
        album: tag("album"),
    })
}

/// A whole-second key ("12") in microseconds; 0 for anything else.
pub fn microseconds(value: &[u8]) -> i64 {
    if value.len() > 9 || !value.iter().all(u8::is_ascii_digit) {
        return 0;
    }
    let seconds = value.iter().fold(0, |v, c| v * 10 + i64::from(c - b'0'));
    seconds * 1_000_000
}

/// A path's parts; "" and "." are dropped.
fn parts(path: &[u8]) -> impl DoubleEndedIterator<Item = Vec<u8>> {
    let parts = path.split(|c| *c == b'/').map(<[u8]>::to_vec);
    parts.filter(|part| !part.is_empty() && part != b".")
}

/// Whether the link in the folder `dir` can be followed: no other user can have made it or can swap it. The link is
/// root's (or the reader's own) and so is the folder, which no one else can write to or which is sticky (where only an
/// entry's owner or the folder's can rename or remove the entry).
fn trusted(dir: &Metadata, link: &Metadata) -> bool {
    let (me, _) = sys::effective_ids();
    let ours = |about: &Metadata| about.uid() == 0 || about.uid() == me;
    let others_write = dir.mode() & 0o022 != 0;
    let sticky = dir.mode() & 0o1000 != 0;
    ours(link) && ours(dir) && (!others_write || sticky)
}

/// Nano's metadata file for the bridge's reader: at most [`META_MOST`] bytes of a regular file.
///
/// The agent is root and the file's folder is user nano's, so the name is not trusted: it is opened without waiting (a
/// FIFO put there would otherwise stop the agent's one thread, pairing and the media buttons with it, until Bluetooth
/// restarts) and not through a link at the name, and only a regular file is read. The path is walked one part at a time,
/// each folder opened without following a link, except a link that only root (or the reader) can have made and can change
/// ([`trusted`]), such as /data (CU-REVIEW-47): nano's /data/system replaced by a link does not take root's read elsewhere.
pub fn read_meta_file(path: &[u8]) -> io::Result<Vec<u8>> {
    const MOST_LINKS: u32 = 8;
    let refused = || io::Error::from_raw_os_error(sys::ELOOP);
    let open = |dir: &File, name: &[u8], flags| {
        let name = sys::c_string(name)?;
        sys::open_at(dir.as_raw_fd(), &name, flags | O_NOFOLLOW).map(File::from)
    };
    let start = |path: &[u8]| {
        let from = if path.starts_with(b"/") { c"/" } else { c"." };
        sys::open_at(sys::AT_FDCWD, from, O_PATH | O_DIRECTORY).map(File::from)
    };
    let mut rest: Vec<_> = parts(path).rev().collect(); // the next part at the back
    let mut dir = start(path)?;
    let mut links = 0;
    let name = loop {
        let part = rest.pop().ok_or_else(refused)?;
        if rest.is_empty() {
            break part;
        }
        if part == b".." {
            return Err(refused()); // not needed by any path it is given
        }
        // With O_PATH the link itself is opened, and looked at and read as it is, whatever takes its place meanwhile. A
        // file where a folder should be fails at the next part.
        let next = open(&dir, &part, O_PATH)?;
        let about = next.metadata()?;
        if !about.is_symlink() {
            dir = next;
            continue;
        }
        links += 1;
        if links > MOST_LINKS || !trusted(&dir.metadata()?, &about) {
            return Err(refused());
        }
        let target = sys::read_link(&next)?;
        rest.extend(parts(&target).rev());
        if target.starts_with(b"/") {
            dir = start(&target)?;
        }
    };
    // O_NONBLOCK: a FIFO or a device opens at once instead of waiting for its other end.
    let file = open(&dir, &name, O_RDONLY | O_NONBLOCK | O_NOCTTY)?;
    if !file.metadata()?.is_file() {
        return Err(io::Error::from_raw_os_error(sys::EINVAL));
    }
    let mut text = Vec::new();
    file.take(META_MOST).read_to_end(&mut text)?;
    Ok(text)
}

/// The generation of [`keys::META`] that was read last.
#[derive(Default)]
struct Generation {
    number: Vec<u8>,
    /// its file was read for what is loaded now; else the number is as it stands while nothing is loaded
    read: bool,
}

/// Reads the metadata file.
pub type Reader = Box<dyn Fn(&str) -> Option<Vec<u8>>>;

pub struct Media {
    world: Rc<dyn World>,
    bus: Rc<dyn MediaBus>,
    read: Reader,
    player: Player,
    generation: Generation,
    /// when the wait for a new track's generation ends
    title_due: Option<Ms>,
    /// when the player's position was sent
    position_at: Ms,
}

impl Media {
    pub fn new(world: Rc<dyn World>, bus: Rc<dyn MediaBus>, read: Reader) -> Self {
        Self {
            world,
            bus,
            read,
            player: Player {
                active: false,
                status: "Stopped",
                tags: Tags::default(),
                length: 0,
                position: 0,
            },
            generation: Generation::default(),
            title_due: None,
            position_at: 0,
        }
    }

    /// A remote's button (BlueZ called the player's method). True when the method is one the player offers (the call is
    /// answered with success, even when nothing is loaded and nothing is sent); false for one it does not.
    pub fn method(&self, name: &str) -> bool {
        let Some(command) = nano_command(name) else {
            return false;
        };
        if self.player.active {
            self.world.set(keys::COMMAND, command.as_bytes());
        } else {
            let line = format!("media: {name} with nothing loaded; ignored");
            self.world.log(&line);
        }
        true
    }

    /// The player as last told to the bus (its position as last sent).
    #[cfg(test)]
    pub fn state(&self) -> &Player {
        &self.player
    }

    /// Microseconds counted on from the last position sent while playing, as BlueZ counts it.
    fn counted(&self) -> i64 {
        match self.player.status {
            "Playing" => self.player.position + (self.world.now() - self.position_at) * 1000,
            _ => self.player.position,
        }
    }

    /// The player with the position as it is now, and no further than the track's length. For what BlueZ asks for itself.
    pub fn state_now(&self) -> Player {
        let mut player = self.player.clone();
        if player.status == "Playing" {
            player.position = self.counted();
            if player.length > 0 {
                player.position = player.position.min(player.length);
            }
        }
        player
    }

    /// Nano's keys may have changed: reads them, and tells the bus what changed.
    pub fn keys_changed(&mut self) {
        let now = self.world.now();
        let get = |key| self.world.get(key);
        let kind = get(keys::KIND);
        let active = !kind.is_empty() && kind != b"none";
        let mut next = Player {
            active,
            ..self.player.clone()
        };
        let mut length = 0;
        let mut position = 0;
        if active {
            next.status = mpris_status(&get(keys::STATE));
            length = microseconds(&get(keys::DUR));
            position = microseconds(&get(keys::POS));
        } else {
            next.status = "Stopped";
        }

        let number = get(keys::META);
        let moved = number != self.generation.number;
        // Something of a new track is here and its generation is not: the title is still being written.
        let mut wait = active && !moved && (!self.generation.read || length != self.player.length);
        if wait {
            let due = *self.title_due.get_or_insert(now + TITLE_WAIT);
            wait = now < due;
        }
        if !wait {
            self.title_due = None;
            next.length = length;
        }
        if !active {
            next.tags = Tags::default();
            // Nano's generation counts from 1 again in its next process (it exits at each game launch): the next track's
            // number may be one read before, so its file is read whatever the number.
            self.generation = Generation {
                number,
                read: false,
            };
        } else if !wait && (moved || !self.generation.read) {
            self.generation = Generation { number, read: true };
            let tags = (self.read)(META_PATH).and_then(|text| parse_meta(&text));
            if tags.is_none() {
                self.world.log(&format!("media: cannot read {META_PATH}"));
            }
            // Without a file that can be read the remote shows none: the last track's title is not this one's.
            next.tags = tags.unwrap_or_default();
        }

        let status = next.status != self.player.status;
        let metadata = next.tags != self.player.tags || next.length != self.player.length;
        let off = position.abs_diff(self.counted());
        let what = Change {
            status,
            metadata,
            position: status || metadata || off > SEEK_TOLERANCE.unsigned_abs() * 1000,
        };
        if what.position {
            next.position = position;
            self.position_at = now;
        }
        self.player = next;
        if what.position {
            self.bus.player_changed(&self.player, what);
        }
    }

    /// When [`Media::tick`] has something to do: a length whose title has not come.
    pub fn next_deadline(&self) -> Option<Ms> {
        self.title_due
    }

    pub fn tick(&mut self) {
        if self.title_due.is_some_and(|due| self.world.now() >= due) {
            self.keys_changed();
        }
    }
}
