// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Where each emulator keeps its folders, and which folders a microSD move may take files from (nano/NanoAppFiles.h,
//! which says what each function is for).

pub mod settings;

use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::os::unix::fs::MetadataExt;

use crate::bios_util::{
    APP_DATA, CARDS, MEDIA, app_file, canonical, is_inside, is_safe, part_after, raw_view,
};
use crate::bytes::trim_slashes;
use crate::files::is_under;

const BACKUPS: &[u8] = b"/storage/emulated/0/Nano Backup";
const ESDE: &[u8] = b"/storage/emulated/0/ES-DE";
const PPSSPP_MEMSTICK: &[u8] = b"/data/data/org.ppsspp.ppsspp/files/memstick_dir.txt";
const FLYCAST_PREFS: &[u8] =
    b"/data/data/com.flycast.emulator/shared_prefs/com.flycast.emulator_preferences.xml";
const SHARES: &[u8] = b"/mnt/shares/";

/// A path as its raw folder, links resolved as far as it exists, with no slash at its end. Every spelling that apps use
/// is mapped first: the mounts that apps see need not lead to the raw folder for root.
pub fn canon(path: &[u8]) -> Vec<u8> {
    trim_slashes(&raw_view(&canonical(&raw_view(path)))).to_vec()
}

/// [`canon`] to compare as cards (FAT, exFAT) and internal storage do: neither tells upper and lower case apart.
fn canon_lower(path: &[u8]) -> Vec<u8> {
    canon(path).to_ascii_lowercase()
}

fn is_on_a_share(path: &[u8], shares: &[&[u8]]) -> bool {
    let in_storage = path.strip_prefix(b"/storage/");
    in_storage.is_some_and(|rest| shares.iter().any(|s| !s.is_empty() && is_under(rest, s)))
}

pub fn on_share(path: &[u8], shares: &[&[u8]]) -> bool {
    path.starts_with(SHARES) || is_on_a_share(path, shares)
}

pub fn lexical(path: &[u8], shares: &[&[u8]]) -> Vec<u8> {
    let path = trim_slashes(path);
    if is_on_a_share(path, shares) {
        return [SHARES, &path[b"/storage/".len()..]].concat();
    }
    raw_view(path)
}

/// The folder and the last part of a path; a path without a slash is both.
fn split(path: &[u8]) -> (&[u8], &[u8]) {
    match path.iter().rposition(|c| *c == b'/') {
        Some(slash) => (&path[..slash], &path[slash + 1..]),
        None => (path, path),
    }
}

pub fn too_broad(source: &[u8], esde_itself: bool) -> bool {
    const STANDARD: [&[u8]; 15] = [
        b"download",
        b"dcim",
        b"pictures",
        b"music",
        b"movies",
        b"documents",
        b"android",
        b"roms",
        b"alarms",
        b"notifications",
        b"podcasts",
        b"ringtones",
        b"recordings",
        b"audiobooks",
        b"bios",
    ];
    let source = canon_lower(source);
    let is_storage = |path: &[u8]| {
        path == MEDIA
            || path
                .strip_prefix(b"/mnt/media_rw/")
                .is_some_and(|card| !card.contains(&b'/'))
    };
    if is_storage(&source)
        || matches!(
            source.as_slice(),
            b"/data/media" | b"/mnt/media_rw" | b"/" | b"/data"
        )
    {
        return true;
    }
    let (parent, name) = split(&source);
    (is_storage(parent) && STANDARD.contains(&name))
        || (parent.ends_with(b"/android") && matches!(name, b"data" | b"media" | b"obb"))
        || is_under(&canon_lower(BACKUPS), &source)
        || (!esde_itself && is_under(&canon_lower(ESDE), &source))
}

/// The root that a move's source is confined to, for the emulator `package`; None where a move may not take from.
pub fn source_root(source: &[u8], package: &[u8], root: &[u8]) -> Option<Vec<u8>> {
    let source = canon(source);
    if !is_safe(&source) {
        return None;
    }
    let below = |place: &[u8]| [root, place].concat();
    let (media, cards) = (below(MEDIA), below(CARDS));
    if is_inside(&source, &media) {
        return root_in_volume(&source, media, package);
    }
    if is_inside(&source, &cards) {
        let card = [&cards, &b"/"[..], part_after(&source, &cards)].concat();
        return is_inside(&source, &card)
            .then(|| root_in_volume(&source, card, package))
            .flatten();
    }
    let own = below(&[APP_DATA, b"/", package].concat());
    (!package.is_empty() && is_inside(&source, &own)).then_some(own)
}

/// A volume (internal storage or a card) but for its Android/data and Android/obb, in any case: of those only the
/// emulator's own folder in data, and only inside it.
fn root_in_volume(source: &[u8], volume: Vec<u8>, package: &[u8]) -> Option<Vec<u8>> {
    let parts: Vec<&[u8]> = source[volume.len() + 1..]
        .splitn(4, |c| *c == b'/')
        .collect();
    let [android, folder, rest @ ..] = parts.as_slice() else {
        return Some(volume);
    };
    if !android.eq_ignore_ascii_case(b"android") {
        return Some(volume);
    }
    if folder.eq_ignore_ascii_case(b"obb") {
        return None;
    }
    if !folder.eq_ignore_ascii_case(b"data") {
        return Some(volume);
    }
    match rest {
        [own, _] if !package.is_empty() && *own == package => {
            Some([&volume, *android, *folder, *own].join(&b'/'))
        }
        _ => None,
    }
}

/// A folder picked through Android (a content:// address) as its path, any other path as it is.
fn as_path(path: &[u8]) -> Vec<u8> {
    if path.starts_with(settings::STORAGE_TREE) {
        settings::storage_tree_dir(path)
    } else {
        path.to_vec()
    }
}

/// "primary", a card's or drive's id, or nothing.
pub fn volume_of(path: &[u8], root: &[u8]) -> Vec<u8> {
    let path = as_path(path);
    if !path.starts_with(b"/") {
        return Vec::new();
    }
    let mut path = canon(&path);
    if !root.is_empty() {
        let root = canon(root);
        if path == root {
            path = b"/".to_vec();
        } else if is_under(&path, &root) {
            path.drain(..root.len());
        }
    }
    if is_under(&path, MEDIA) {
        return b"primary".to_vec();
    }
    let card = path.strip_prefix(b"/mnt/media_rw/").unwrap_or_default();
    let id = card.split(|c| *c == b'/').next();
    id.unwrap_or_default().to_vec()
}

pub fn same_volume(a: &[u8], b: &[u8], root: &[u8]) -> bool {
    let a = volume_of(a, root);
    !a.is_empty() && a.eq_ignore_ascii_case(&volume_of(b, root))
}

/// Where an emulator's folder is, as to the card that it moves to (SdPlace).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CardPlace {
    Elsewhere,
    MovedBefore,
    LeftOnCard,
}
crate::wire_enum!(CardPlace {
    Elsewhere = 0,
    MovedBefore = 1,
    LeftOnCard = 2
});

pub fn card_place(from: &[u8], card: &[u8], root: &[u8]) -> CardPlace {
    if from.is_empty() || !same_volume(from, card, root) {
        CardPlace::Elsewhere
    } else if is_in_card_folder(from, card, b"/emulator_config") {
        CardPlace::MovedBefore
    } else {
        CardPlace::LeftOnCard
    }
}

fn is_in_card_folder(path: &[u8], card: &[u8], folder: &[u8]) -> bool {
    let folder = canon_lower(&[card, folder].concat());
    is_under(&canon_lower(&as_path(path)), &folder)
}

pub fn is_app_private_folder(path: &[u8], card: &[u8], package: &[u8], root: &[u8]) -> bool {
    !path.is_empty()
        && !package.is_empty()
        && !card.is_empty()
        && same_volume(path, card, root)
        && is_in_card_folder(path, card, &[b"/Android/data/", package].concat())
}

/// Azahar's own folders in its user folder, each with its place in `to`.
pub fn azahar_move_parts(from: &[u8], to: &[u8]) -> Vec<(Vec<u8>, Vec<u8>)> {
    // common_paths.h's CONFIG_DIR, SDMC_DIR, NAND_DIR, SYSDATA_DIR, CHEATS_DIR, DLL_DIR, DUMP_DIR, LOAD_DIR, STATES_DIR and
    // ICONS_DIR; gpu_drivers is the Android app's (GpuDriverHelper).
    const OWN: [&str; 11] = [
        "config",
        "sdmc",
        "nand",
        "sysdata",
        "cheats",
        "external_dlls",
        "dump",
        "load",
        "states",
        "icons",
        "gpu_drivers",
    ];
    let entries = std::fs::read_dir(crate::path(from)).into_iter().flatten();
    let names: Vec<Vec<u8>> = entries
        .map_while(Result::ok)
        .map(|entry| entry.file_name().into_vec())
        .collect();
    let part = |own: &str| {
        let own = own.as_bytes();
        let there = names.iter().find(|name| name.eq_ignore_ascii_case(own));
        let name = there.map_or(own, Vec::as_slice);
        ([from, b"/", name].concat(), [to, b"/", own].concat())
    };
    OWN.into_iter().map(part).collect()
}

/// The game files that a move leaves out of an emulator's folders, by extension.
pub fn game_extensions(emulator: &[u8]) -> &'static [&'static str] {
    match emulator {
        // Azahar 2127.0 added ROM bundles (a game with its updates and DLC in one file): .bcci, .bcxi, .bcia.
        b"azahar" => &[
            "3ds", "cci", "cia", "cxi", "zcci", "zcia", "zcxi", "bcci", "bcxi", "bcia",
        ],
        b"ppsspp" => &["iso", "cso", "chd", "zso"],
        b"armsx2" => &["iso", "chd", "cso", "zso"],
        _ => &[],
    }
}

/// More of them, at the top of the emulator's folder alone.
pub fn top_game_extensions(emulator: &[u8]) -> &'static [&'static str] {
    match emulator {
        b"armsx2" => &["bin", "cue", "img", "gz", "ciso", "mdf", "mds"],
        _ => &[],
    }
}

/// The folder holds only SeedlessDS's files, at its top or in a profile's folder.
pub fn seedless_saves_only(folder: &[u8]) -> bool {
    seedless_saves_in(folder, true)
}

fn seedless_saves_in(folder: &[u8], top: bool) -> bool {
    let Ok(mut entries) = std::fs::read_dir(crate::path(folder)) else {
        return false;
    };
    entries.by_ref().map_while(Result::ok).all(|entry| {
        let (path, name) = (entry.path(), entry.file_name());
        let Ok(metadata) = std::fs::symlink_metadata(&path) else {
            return false;
        };
        if metadata.is_dir() {
            return top
                && is_seedless_profile(name.as_bytes())
                && seedless_saves_in(path.as_os_str().as_bytes(), false);
        }
        let extension = name.as_bytes().rsplit(|c| *c == b'.').next();
        let is_theirs = |extension: &[u8]| {
            extension.len() < name.len()
                && [&b"dsv"[..], b"sav", b"dss", b"ra"]
                    .iter()
                    .any(|e| extension.eq_ignore_ascii_case(e))
        };
        metadata.is_file() && extension.is_some_and(is_theirs)
    })
}

/// A profile's folder: "p" and the hash of the profile's name.
fn is_seedless_profile(name: &[u8]) -> bool {
    let number = name.strip_prefix(b"p-").or_else(|| name.strip_prefix(b"p"));
    number.is_some_and(|n| !n.is_empty() && n.iter().all(u8::is_ascii_digit))
}

/// PPSSPP's folder as it writes it; empty for one picked through Android.
pub fn ppsspp_memstick(root: &[u8]) -> Vec<u8> {
    if let Some(text) = app_file::read(&[root, PPSSPP_MEMSTICK].concat(), root)
        && let Some(folder) = settings::ppsspp_memstick(&text)
    {
        return folder;
    }
    // Not set: PPSSPP's default, its app folder in newer versions, the storage root in older ones; of two, the one that it
    // used last (its settings file written most recently).
    let used = |storage: &str| {
        let look = |file: &str| {
            let path = [root, storage.as_bytes(), file.as_bytes()].concat();
            std::fs::metadata(crate::path(&path)).ok()
        };
        let settings = look("/PSP/SYSTEM/ppsspp.ini").map(|m| m.mtime());
        settings.or_else(|| look("/PSP").map(|_| 0)).unwrap_or(-1)
    };
    let app = used("/data/media/0/Android/data/org.ppsspp.ppsspp/files");
    if used("/data/media/0") > app {
        b"/storage/emulated/0".to_vec()
    } else {
        b"/storage/emulated/0/Android/data/org.ppsspp.ppsspp/files".to_vec()
    }
}

/// Flycast's folder, and its settings' text where that could be read.
pub fn flycast_home(root: &[u8]) -> (Vec<u8>, Option<Vec<u8>>) {
    let prefs = app_file::read_prefs(&[root, FLYCAST_PREFS].concat(), root);
    let home = settings::flycast_home(prefs.as_deref().unwrap_or_default());
    (home, prefs)
}

#[cfg(test)]
mod tests;
