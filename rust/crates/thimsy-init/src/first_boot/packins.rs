// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The pack-in games (package thimsy-packins) on the new games drive, and Nano's box art index for them, which names
//! the drive's folder (/storage/<its serial>).
//!
//! The index belongs to one format of the drive, so it is written once the retype is on the card. Before the retype a
//! marker in root's /storage/.config names the serial whose index is owed, synced, so a cut between the retype and the
//! index (or a failed index write) is finished at a later boot (`recover_index`, CU-W40-D9b-2).

use std::ffi::{CStr, OsStr};
use std::fs::{DirBuilder, File, OpenOptions};
use std::io::{self, Write};
use std::os::fd::AsRawFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt};
use std::path::{Path, PathBuf};

use thimsy_base::{atomic_file, show, sys};

use super::{Call, Card, filesystem};
use crate::root::CONFIG;
use crate::values::first_line;

const PACK_INS: &str = "/usr/share/thimsy/pack-ins";
/// Where the new drive is mounted to copy them.
pub(super) const SEED: &str = "/run/thimsy/boot/firstboot.seed";
/// Nano's index folder, /data/system/nano_scrape, by its own name: /data is the root's link to the config folder's data
/// (post-build's 10-android-links.sh).
const INDEX_FOLDERS: [&CStr; 2] = [c"data", c"system"];
const INDEX_FOLDER: &CStr = c"nano_scrape";
const INDEX_FOLDER_PATH: &str = "/data/system/nano_scrape";
/// The new index is written here, in root's folder on the same filesystem, and moved in.
const INDEX_TEMP: &str = "/storage/.config/.thimsy-nano-index.tmp";
/// Root's marker: it names the drive serial whose index is still owed.
const INDEX_PENDING: &str = "/storage/.config/.thimsy-packin-index.pending";
/// The largest index that is read to see whether it has games (64 MiB).
const INDEX_MOST: u64 = 64 << 20;
/// Tells Nano to read the index again.
const RELOAD: &str = "sys.gammaos.nano.scrape_reload";
/// Nano's user and group (users.table), by number, as S00base has them: the index is Nano's file.
const NANO: &str = "1000:1000";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Seeded {
    /// The image has no pack-in games
    None,
    All,
    /// The drive is used all the same
    Partly,
}

/// Whether an index lists no game: a line has "items": \[\].
fn is_without_games(index: &[u8]) -> bool {
    const ITEMS: &[u8] = b"\"items\":";
    index.is_empty()
        || index.split(|c| *c == b'\n').any(|line| {
            line.windows(ITEMS.len())
                .enumerate()
                .filter(|(_, part)| *part == ITEMS)
                .any(|(at, _)| {
                    let blanks = |text: &[u8]| text.iter().take_while(|c| **c == b' ').count();
                    let rest = &line[at + ITEMS.len()..];
                    let rest = &rest[blanks(rest)..];
                    rest.strip_prefix(b"[")
                        .is_some_and(|rest| rest[blanks(rest)..].starts_with(b"]"))
                })
        })
}

fn replace(text: &[u8], from: &[u8], to: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    let mut rest = text;
    while let Some(at) = rest.windows(from.len()).position(|part| part == from) {
        out.extend_from_slice(&rest[..at]);
        out.extend_from_slice(to);
        rest = &rest[at + from.len()..];
    }
    out.extend_from_slice(rest);
    out
}

/// XXXX-XXXX, as `filesystem::exfat_id` writes it.
fn is_id(text: &[u8]) -> bool {
    text.len() == 9
        && text.iter().enumerate().all(|(at, c)| match at {
            4 => *c == b'-',
            _ => matches!(c, b'0'..=b'9' | b'A'..=b'F'),
        })
}

/// A folder that is open, so it stays the same one whatever its name becomes.
struct Folder(File);

impl Folder {
    fn enter(&self, name: &CStr) -> io::Result<Self> {
        let flags = sys::O_DIRECTORY | sys::O_NOFOLLOW;
        sys::open_at(self.0.as_raw_fd(), name, flags).map(|fd| Self(fd.into()))
    }

    /// Its own path, which nobody can change, for the calls and tools that take one.
    fn path(&self) -> PathBuf {
        format!("/proc/self/fd/{}", self.0.as_raw_fd()).into()
    }
}

/// A new file for root alone, on the card before anything names it: a power cut leaves no empty one behind.
fn write_new(path: &Path, text: &[u8]) -> io::Result<()> {
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(0o600)
        .open(path)?;
    file.write_all(text)?;
    file.sync_all()
}

/// rm -f.
fn remove(path: &Path) -> io::Result<()> {
    match std::fs::remove_file(path) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(()),
        done => done,
    }
}

impl Card<'_> {
    /// The pack-in games onto the exFAT just made, while entry 6 is still Linux reserved: nothing mounts it or scans it
    /// yet, and a power cut leaves it reserved, so the next boot formats and copies again. Android unpacks its ROM pack
    /// at the first boot the same way (mods/30-bundled-roms.sh); Linux's library is the games drive (I44), so they go
    /// there, ES-DE's lists and art in its ES-DE folder (CU-ESDE-STORE-2).
    pub(super) fn seed(&mut self) -> Seeded {
        let games = self.root.path(PACK_INS);
        if !games.join("ROMs").is_dir() {
            return Seeded::None;
        }
        let part = self.part.clone();
        self.setup_step("Copying the pack-in games.");
        self.log(&format!("copying the pack-in games onto {part}"));
        let seed = self.root.path(SEED);
        if !self.mount_seed(&seed, Some("pack-in games")) {
            return Seeded::Partly;
        }
        let mut all = true;
        let into = seed.join("");
        for folder in ["ROMs", "ES-DE"] {
            let from = games.join(folder);
            if from.is_dir() {
                let args = [OsStr::new("-r"), from.as_ref(), into.as_ref()];
                all &= self.system.run(Call::new("cp", args)).is_some();
            }
        }
        let _ = self.sync();
        self.close_seed(&seed);
        if all {
            return Seeded::All;
        }
        self.warn(&format!(
            "some pack-in games could not be copied onto {part}"
        ));
        Seeded::Partly
    }

    /// Mounts the new drive at `seed`. When it cannot, the log says what was to be copied, if that is given.
    pub(super) fn mount_seed(&mut self, seed: &Path, what: Option<&str>) -> bool {
        self.system.change(seed);
        if std::fs::create_dir_all(seed).is_err() {
            return false;
        }
        let node = self.root.path("/dev").join(&self.part);
        let args = [
            OsStr::new("-t"),
            OsStr::new("exfat"),
            node.as_ref(),
            seed.as_ref(),
        ];
        let is_mounted = self.system.run(Call::new("mount", args)).is_some();
        if !is_mounted && let Some(what) = what {
            self.warn(&format!("could not mount {} to copy the {what}", self.part));
        }
        is_mounted
    }

    /// Unmounts the new drive. A program that reads the whole of /run/thimsy goes into it as well (CU-FIRST-BOOT-20: a
    /// test image's copy of the logs did) and the unmount is refused while it has a file open, so it is tried again.
    /// Left mounted, the drive cannot be checked: thimsy-session would call the check failed and not use the drive at
    /// all in this start.
    pub(super) fn close_seed(&mut self, seed: &Path) -> bool {
        for waited in 0.. {
            if self.system.run(Call::new("umount", [seed])).is_some() {
                self.system.change(seed);
                let _ = std::fs::remove_dir(seed);
                self.seed_is_mounted = false;
                return true;
            }
            if waited >= self.settings.seed_wait {
                break;
            }
            self.system.wait();
        }
        self.seed_is_mounted = true;
        self.warn(&format!(
            "could not unmount {}: something still uses it",
            seed.display()
        ));
        false
    }

    /// The new drive's id. Read through the partition's own node, the one mkfs.exfat wrote through: the kernel keeps a
    /// cache for each block device node, so the whole disk's node may still give what the look at this sector read
    /// before the format (another program holding the disk open keeps that cache), which is no serial or an older
    /// filesystem's.
    fn drive_id(&mut self) -> Option<String> {
        let node = self.root.path("/dev").join(&self.part);
        let boot = self.read_blocks(&node, 0, 1).ok()?;
        filesystem::exfat_id(&boot)
    }

    /// The drive's id, when an index is to be written for it, and the marker for it, on the card before the retype is.
    pub(super) fn owe_index(&mut self) -> Option<String> {
        if !self.index_source().is_file() {
            return None;
        }
        let Some(id) = self.drive_id() else {
            self.warn("could not read the new drive's serial");
            return None;
        };
        let marker = self.root.path(INDEX_PENDING);
        self.system.change(&marker);
        let made = remove(&marker).and_then(|()| write_new(&marker, format!("{id}\n").as_bytes()));
        if made.is_err() || self.sync().is_err() {
            self.warn("could not mark the pack-in index as owed");
        }
        Some(id)
    }

    /// Writes the index that the marker is for, and takes the marker away.
    pub(super) fn pay_index(&mut self, id: &str) {
        if self.seed_index(id).is_some() {
            self.drop_marker();
            let _ = self.sync();
        } else {
            self.warn(
                "Nano's box art index for the pack-in games was not written; trying again at the next boot",
            );
        }
    }

    fn drop_marker(&mut self) {
        let marker = self.root.path(INDEX_PENDING);
        self.system.change(&marker);
        let _ = remove(&marker);
    }

    /// Finishes an owed index at a later boot: entry 6 is already basic data, so this format is the drive's last. The
    /// marker's serial must still be the partition's, else it names a format that is gone and is dropped.
    pub(super) fn recover_index(&mut self) {
        let marker = self.root.path(INDEX_PENDING);
        let Ok(about) = marker.symlink_metadata() else {
            return;
        };
        if !about.is_file() {
            // Root's folder and root's name: a link or a FIFO there is no marker of ours, and leaving it would block
            // the next marker's write.
            self.warn("dropping a pack-in index marker that is not a regular file");
            return self.drop_marker();
        }
        // A marker whose last byte a cut took (no newline) still names its serial.
        let pending = first_line(&marker).filter(|text| is_id(text));
        let Some(pending) = pending.and_then(|text| String::from_utf8(text).ok()) else {
            self.warn("dropping a pack-in index marker that names no drive serial");
            return self.drop_marker();
        };
        let Some(id) = self.drive_id() else {
            // Not a mismatch: the serial could not be read this boot (no node yet, a read error), so the index is still
            // owed at the next one.
            return self.warn(
                "could not read the games drive's serial for the pack-in index marker; trying again at the next boot",
            );
        };
        if id != pending {
            self.warn(&format!(
                "the pack-in index marker names {pending}, not this drive: dropping it"
            ));
            return self.drop_marker();
        }
        self.log("writing the pack-in box art index a power cut left owed");
        self.pay_index(&id);
    }

    fn index_source(&self) -> PathBuf {
        self.root.path(PACK_INS).join("nano-index.json")
    }

    /// Nano's box art index for the pack-in games (nano-index.json), @GAMES@ replaced by the new drive's folder, unless
    /// Nano already has one with games in it; Nano is then told to read it again, as Android's setup step does. Called
    /// after entry 6 is retyped and the retype is on the card: a power cut before the retype formats again at the next
    /// boot, with a new serial, and an index written for the format before would name a folder that never comes and be
    /// kept as "Nano's own".
    ///
    /// The folder and the index are nano's, with the modes Nano gives them: Nano (uid 1000) reads the index and writes
    /// it again. Root writes the new index in a folder of its own and gives it to nano there; in the index folder the
    /// old name is removed and the new file is given that name with a hard link. Neither follows a link, and a name
    /// that is there again makes the link fail. An index that is a link is not Nano's index. Whether Nano's index has
    /// games is read without following a link or waiting on a FIFO, and from a regular file alone (CU-REVIEW-47), so a
    /// name that nano changes under the read cannot hold this program. A regular file over the limit has games, and is
    /// kept.
    ///
    /// None when it was not written.
    fn seed_index(&mut self, id: &str) -> Option<()> {
        let source = self.index_source();
        if !source.is_file() {
            return Some(());
        }
        self.setup_step("Listing the pack-in games.");
        let folder = self.index_folder()?;
        // What a power cut left of an earlier one.
        let temp = self.root.path(INDEX_TEMP);
        self.system.change(&temp);
        remove(&temp).ok()?;
        let index = folder.path().join("index.json");
        let kept = match atomic_file::read_regular(index.as_os_str().as_bytes(), INDEX_MOST) {
            Ok(text) if is_without_games(&text) => None,
            Ok(_) => Some(String::new()),
            Err(_) if is_file(&index) => Some(format!(" (over {INDEX_MOST} bytes)")),
            Err(_) => None,
        };
        if let Some(why) = kept {
            self.log(&format!(
                "Nano has a box art index already{why}: the pack-in games' art stays in ES-DE's lists"
            ));
            return Some(());
        }
        let text = std::fs::read(source).ok()?;
        let text = replace(&text, b"@GAMES@", format!("/storage/{id}").as_bytes());
        let made = self.place_index(&temp, &text, &index);
        self.system.change(&temp);
        let _ = remove(&temp);
        made?;
        let args = ["set", RELOAD, &format!("pack-ins-{id}")];
        if self.system.run(Call::new("thimsy-prop", args)).is_none() {
            self.warn(&format!("could not set {RELOAD}"));
        }
        self.log(&format!(
            "Nano's box art index lists the pack-in games on /storage/{id}"
        ));
        Some(())
    }

    fn place_index(&mut self, temp: &Path, text: &[u8], index: &Path) -> Option<()> {
        self.system.change(temp);
        write_new(temp, text).ok()?;
        let args = [OsStr::new("-h"), NANO.as_ref(), temp.as_ref()];
        self.system.run(Call::new("chown", args))?;
        self.system.change(index);
        remove(index).ok()?;
        self.system.change(index);
        std::fs::hard_link(temp, index).ok()?;
        is_file(index).then_some(())
    }

    /// Nano's index folder, made when it is missing.
    ///
    /// The folder is in Nano's /data tree, which is nano's (S00base nano_owner), and Nano and its games run by now: any
    /// name in that tree can be changed to a link while this runs, and a path given to mkdir, chmod or a write would be
    /// followed with root's rights. So no path into the tree is given to anything. The config folder (root's: nano can
    /// make names in it and cannot replace it) is opened, then data and system, each without following a link. A folder
    /// that is open stays that folder whatever is renamed, and the rest is done by names inside it. nano_scrape is made
    /// 0700 at once, so no chmod follows; chown -h changes the name itself, never what a link names.
    fn index_folder(&mut self) -> Option<Folder> {
        const NOT_WRITTEN: &str = "Nano's box art index is not written";
        let config = self.root.config("");
        let Ok(top) = File::open(&config).map(Folder) else {
            self.warn(&format!("no {CONFIG}: {NOT_WRITTEN}"));
            return None;
        };
        let Ok(system) = INDEX_FOLDERS
            .iter()
            .try_fold(top, |folder, name| folder.enter(name))
        else {
            let shown = format!("{CONFIG}/data/system");
            self.warn(&if self.root.path(&shown).is_dir() {
                format!("{shown} is behind a link: {NOT_WRITTEN}")
            } else {
                format!("no {shown}: {NOT_WRITTEN}")
            });
            return None;
        };
        let name = system.path().join(show(INDEX_FOLDER.to_bytes()).as_ref());
        if name.is_symlink() {
            self.warn(&format!(
                "{CONFIG}{INDEX_FOLDER_PATH} is a link: {NOT_WRITTEN}"
            ));
            return None;
        }
        let mut is_new = false;
        if !name.is_dir() {
            self.system.change(&name);
            DirBuilder::new().mode(0o700).create(&name).ok()?;
            is_new = true;
        }
        let folder = system.enter(INDEX_FOLDER).ok()?;
        // Root's own and empty: a power cut came between the two steps, and Nano could not use it.
        if is_new || is_left_of_a_cut(&folder) {
            let args = [
                OsStr::new("-h"),
                NANO.as_ref(),
                OsStr::from_bytes(INDEX_FOLDER.to_bytes()),
            ];
            let call = Call::new("chown", args).in_folder(system.path());
            self.system.run(call)?;
        }
        Some(folder)
    }
}

fn is_left_of_a_cut(folder: &Folder) -> bool {
    let is_roots = folder
        .0
        .metadata()
        .is_ok_and(|about| about.uid() == sys::effective_ids().0 && about.mode() & 0o7777 == 0o700);
    is_roots && std::fs::read_dir(folder.path()).is_ok_and(|mut names| names.next().is_none())
}

fn is_file(path: &Path) -> bool {
    path.symlink_metadata().is_ok_and(|about| about.is_file())
}
