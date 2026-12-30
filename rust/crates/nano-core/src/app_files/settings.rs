// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Each emulator's folders in the text of its settings, read and changed. What is not changed stays byte for byte.

use crate::bytes::{end_line, find, find_from, lines, split_once, trim, trim_end, trim_slashes};
use crate::files::is_under;
use crate::shared_prefs;

/// How a folder that was picked through Android begins.
pub const STORAGE_TREE: &[u8] = b"content://com.android.externalstorage.documents/tree/";

const FLYCAST_HOME: &[u8] = b"/storage/emulated/0/Android/data/com.flycast.emulator/files";
const MUPEN_FOLDER: &[u8] = b"/storage/emulated/0/M64Plus";
const ARMSX2_FOLDER: &[u8] = b"/storage/emulated/0/Android/data/com.armsx2/files";
const SCUMMVM_SAVES: &[u8] = b"/data/data/org.scummvm.scummvm/files/saves";
const SEEDLESS_FOLDER: &[u8] = b"/data/data/com.seedlessds.app/files/SeedlessDS/user";

/// `text` with every byte but letters, digits and `plain` as %XX. A NUL stays: C's strchr finds it in every set.
fn escape_uri(start: &[u8], text: &[u8], plain: &[u8]) -> Vec<u8> {
    let mut out = start.to_vec();
    for c in text {
        if c.is_ascii_alphanumeric() || *c == 0 || plain.contains(c) {
            out.push(*c);
        } else {
            out.extend_from_slice(format!("%{c:02X}").as_bytes());
        }
    }
    out
}

/// As Uri.fromFile writes it.
pub fn file_uri(path: &[u8]) -> Vec<u8> {
    escape_uri(b"file://", path, b"/-_.~")
}

/// The address of a folder on a volume, as Android writes it.
pub fn tree_uri(volume: &[u8], folder: &[u8]) -> Vec<u8> {
    let id = [volume, b":", folder].concat();
    escape_uri(STORAGE_TREE, &id, b"_-!.~'()*")
}

pub fn uri_decode(text: &[u8]) -> Vec<u8> {
    let digit = |c: u8| char::from(c).to_digit(16);
    let mut out = Vec::with_capacity(text.len());
    let mut rest = text;
    while let [first, after @ ..] = rest {
        rest = after;
        if let (b'%', [high, low, after @ ..]) = (first, after)
            && let (Some(high), Some(low)) = (digit(*high), digit(*low))
        {
            out.push((high << 4 | low) as u8);
            rest = after;
        } else {
            out.push(*first);
        }
    }
    out
}

/// A folder as a settings file has it, without quotes, spaces and slashes at its end; /sdcard as /storage/emulated/0.
pub fn trim_dir(text: &[u8]) -> Vec<u8> {
    let mut text = trim_end(text, b" \r\t");
    while let [b' ' | b'\t', rest @ ..] = text {
        text = rest;
    }
    if let [first @ (b'"' | b'\''), inner @ .., last] = text
        && first == last
    {
        text = inner;
    }
    let text = trim_slashes(text);
    if is_under(text, b"/sdcard") {
        [b"/storage/emulated/0", &text[b"/sdcard".len()..]].concat()
    } else if let Some(rest) = text.strip_prefix(b"/data/user/0/") {
        [b"/data/data/", rest].concat()
    } else {
        text.to_vec()
    }
}

/// The value of an ini line that sets `key`, in any case.
pub fn ini_key(line: &[u8], key: &[u8]) -> Option<Vec<u8>> {
    let (name, value) = split_once(line, b'=')?;
    trim(name, b" \t")
        .eq_ignore_ascii_case(key)
        .then(|| trim_dir(value))
}

/// The name in a line that begins a section.
pub fn section(line: &[u8]) -> Option<&[u8]> {
    let name = line.strip_prefix(b"[")?;
    name.split(|c| matches!(c, b']' | b'\n')).next()
}

fn without_end(line: &[u8]) -> &[u8] {
    line.strip_suffix(b"\n").unwrap_or(line)
}

/// home_directory, else its default; empty when it is no plain folder.
pub fn flycast_home(prefs: &[u8]) -> Vec<u8> {
    if find(prefs, b"<string name=\"home_directory\">").is_none() {
        return FLYCAST_HOME.to_vec();
    }
    // "Games & Saves" is written "Games &amp; Saves".
    let home = shared_prefs::string(prefs, b"home_directory");
    only_plain(trim_slashes(&home))
}

fn only_plain(path: &[u8]) -> Vec<u8> {
    if path.starts_with(b"/") {
        path.to_vec()
    } else {
        Vec::new()
    }
}

/// M64Plus FZ keeps game data in its app folder and, set to external storage, copies each game's data from and back to
/// <folder>/GameData around play. The folder, a file:// address; None: internal storage. Empty: one picked through
/// Android.
pub fn mupen_data_dir(prefs: &[u8]) -> Option<Vec<u8>> {
    if shared_prefs::string(prefs, b"gameDataStorageType") == b"internal" {
        return None;
    }
    let path = shared_prefs::string(prefs, b"gameDataStoragePath");
    if path.is_empty() {
        // Its default, made at its next start.
        return Some(MUPEN_FOLDER.to_vec());
    }
    let folder = path.strip_prefix(b"file://").map(uri_decode);
    Some(only_plain(trim_slashes(&folder.unwrap_or_default())))
}

/// systemDir, else its default, and whether it is set.
pub fn armsx2_system_dir(prefs: &[u8]) -> (Vec<u8>, bool) {
    let folder = trim_dir(&shared_prefs::string(prefs, b"systemDir"));
    if folder.is_empty() {
        (ARMSX2_FOLDER.to_vec(), false)
    } else {
        (folder, true)
    }
}

/// memstick_dir.txt's folder; None when none is set, empty for one picked through Android.
pub fn ppsspp_memstick(text: &[u8]) -> Option<Vec<u8>> {
    let folder = trim_slashes(trim_end(text, b"\n\r "));
    (!folder.is_empty()).then(|| only_plain(folder))
}

const VITA_KEY: &[u8] = b"pref-path:";

/// Empty when it is not set.
pub fn vita3k_pref_path(config: &[u8]) -> Vec<u8> {
    let mut values = lines(config).filter_map(|line| line.strip_prefix(VITA_KEY));
    values
        .next()
        .map_or_else(Vec::new, |v| trim_dir(without_end(v)))
}

pub fn vita3k_set_pref_path(config: &[u8], folder: &[u8]) -> Vec<u8> {
    let new = [VITA_KEY, b" ", folder, b"/"].concat();
    let mut out = Vec::with_capacity(config.len() + new.len() + 2);
    let mut done = false;
    for line in lines(config) {
        let text = without_end(line);
        if text.starts_with(VITA_KEY) {
            out.extend_from_slice(&new);
            out.extend_from_slice(&line[text.len()..]);
            done = true;
            continue;
        }
        // Before the end of the document.
        if !done && matches!(text, b"..." | b"...\r") {
            out.extend_from_slice(&new);
            out.push(b'\n');
            done = true;
        }
        out.extend_from_slice(line);
    }
    if !done {
        end_line(&mut out);
        out.extend_from_slice(&new);
        out.push(b'\n');
    }
    out
}

/// savepath in [scummvm], else the saves in its app folder; empty for a folder picked through Android (/saf/...).
pub fn scummvm_save_path(ini: &[u8]) -> Vec<u8> {
    let mut in_main = false;
    for line in lines(ini) {
        if let Some(name) = section(line) {
            in_main = name.eq_ignore_ascii_case(b"scummvm");
        } else if in_main
            && let Some(path) = ini_key(without_end(line), b"savepath")
            && !path.is_empty()
        {
            return if path.starts_with(b"/saf/") {
                Vec::new()
            } else {
                only_plain(&path)
            };
        }
    }
    SCUMMVM_SAVES.to_vec()
}

/// savepath in [scummvm] set to `folder`, and a game's own savepath in the old folder `from` moved with it.
pub fn scummvm_set_save_path(ini: &[u8], from: &[u8], folder: &[u8]) -> Vec<u8> {
    let new = [b"savepath=", folder].concat();
    let new_line = [new.as_slice(), b"\n"].concat();
    let mut out = Vec::with_capacity(ini.len() + new.len() + 12);
    let (mut in_main, mut done, mut has_main) = (false, false, false);
    for line in lines(ini) {
        let text = without_end(line);
        if let Some(name) = section(line) {
            if in_main && !done {
                out.extend_from_slice(&new_line);
                done = true;
            }
            in_main = name.eq_ignore_ascii_case(b"scummvm");
            has_main |= in_main;
        } else if let Some(path) = ini_key(text, b"savepath") {
            let own = is_under(&path, from).then(|| &path[from.len()..]);
            if let Some(rest) = if in_main { Some(&b""[..]) } else { own } {
                done |= in_main;
                out.extend_from_slice(&new);
                out.extend_from_slice(rest);
                out.extend_from_slice(&line[text.len()..]);
                continue;
            }
        }
        out.extend_from_slice(line);
    }
    if in_main && !done {
        end_line(&mut out);
        out.extend_from_slice(&new_line);
    }
    if has_main {
        out
    } else {
        [b"[scummvm]\n", new_line.as_slice(), &out].concat()
    }
}

/// A folder picked through Android, as its path: a tree of the external storage provider, primary:<path> on internal
/// storage, <volume>:<path> on a card. Empty for any other address.
pub fn storage_tree_dir(uri: &[u8]) -> Vec<u8> {
    tree_dir(uri).unwrap_or_default()
}

fn tree_dir(uri: &[u8]) -> Option<Vec<u8>> {
    // .../tree/<id>/document/<id>
    let id = uri
        .strip_prefix(STORAGE_TREE)?
        .split(|c| *c == b'/')
        .next()?;
    let id = uri_decode(id);
    let (volume, folder) = split_once(&id, b':')?;
    // The address is the app's: no control character, no slash in the volume, and no part of the folder, as it is used,
    // that climbs out of the volume.
    if volume.is_empty() || volume.contains(&b'/') || id.iter().any(u8::is_ascii_control) {
        return None;
    }
    let mut path = match volume {
        b"primary" => b"/storage/emulated/0".to_vec(),
        _ => [b"/storage/", volume].concat(),
    };
    if !folder.is_empty() {
        path = [&path, &b"/"[..], folder].concat();
    }
    let path = trim_dir(&path);
    let climbs = path
        .split(|c| *c == b'/')
        .any(|part| !part.is_empty() && trim(part, b". \t").is_empty());
    (!climbs).then_some(path)
}

/// CITRA_DIRECTORY, a folder picked through Android: its path and its address.
pub fn azahar_dir(prefs: &[u8]) -> (Vec<u8>, Vec<u8>) {
    let uri = shared_prefs::string(prefs, b"CITRA_DIRECTORY");
    (storage_tree_dir(&uri), uri)
}

/// Where SeedlessDS keeps its saves: the folder, _SaveLocation's number (kSeedlessSave... in the header) and the address
/// of a folder picked through Android.
pub fn seedless_save_dir(prefs: &[u8]) -> (Vec<u8>, i32, Vec<u8>) {
    const BESIDE_GAMES: i32 = 0;
    let location = shared_prefs::int(prefs, b"_SaveLocation", BESIDE_GAMES);
    match location {
        1 => (SEEDLESS_FOLDER.to_vec(), location, Vec::new()),
        2 => {
            let uri = shared_prefs::string(prefs, b"_SaveFolder");
            (storage_tree_dir(&uri), location, uri)
        }
        _ => (Vec::new(), location, Vec::new()),
    }
}

/// A line's `key = value`, and where the value starts; None for a section, a comment or another line.
fn ini_parts(line: &[u8]) -> Option<(&[u8], usize, &[u8])> {
    if let Some(b'[' | b'#' | b';') = line.first() {
        return None;
    }
    let (key, value) = split_once(line, b'=')?;
    let start = value.iter().position(|c| !matches!(c, b' ' | b'\t'));
    let value = &value[start.unwrap_or(value.len())..];
    let at = line.len() - value.len();
    Some((trim(key, b" \t"), at, trim_end(value, b"\r \t")))
}

/// The text with each line's value as `change` gives it from the key and the value; None keeps the line.
fn change_values(
    text: &[u8],
    mut change: impl FnMut(&[u8], &[u8]) -> Option<Vec<u8>>,
    mut wanted: impl FnMut(&[u8]) -> bool,
) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    for line in lines(text) {
        let new = wanted(line)
            .then(|| ini_parts(without_end(line)))
            .flatten()
            .and_then(|(key, at, value)| Some((at, value.len(), change(key, value)?)));
        if let Some((at, size, value)) = new {
            out.extend_from_slice(&line[..at]);
            out.extend_from_slice(&value);
            out.extend_from_slice(&line[at + size..]);
        } else {
            out.extend_from_slice(line);
        }
    }
    out
}

/// Flycast's emu.cfg with every folder of its Dreamcast.*Path settings that is under an old folder of `moves` in the new
/// one. A folder keeps the slash at its end.
pub fn flycast_rewrite(config: &[u8], moves: &[(&[u8], &[u8])]) -> Vec<u8> {
    let moved = |folder: &[u8]| {
        let slash: &[u8] = if folder.len() > 1 && folder.ends_with(b"/") {
            b"/"
        } else {
            b""
        };
        let folder = trim_dir(folder);
        let (from, to) = moves
            .iter()
            .find(|(from, _)| !from.is_empty() && is_under(&folder, from))?;
        let new = [*to, &folder[from.len()..], slash].concat();
        (!new.is_empty()).then_some(new)
    };
    let change = |key: &[u8], value: &[u8]| {
        let is_folder = key.len() >= 14 && key.starts_with(b"Dreamcast.") && key.ends_with(b"Path");
        // A quoted list (a folder with ';' in it) is left as it is.
        if !is_folder || value.is_empty() || value.starts_with(b"\"") {
            return None;
        }
        let folders = value.split(|c| *c == b';');
        let new: Vec<Vec<u8>> = folders
            .map(|folder| moved(folder).unwrap_or_else(|| folder.to_vec()))
            .collect();
        Some(new.join(&b';'))
    };
    change_values(config, change, |_| true)
}

/// ARMSX2's armsx2-settings.json after its folder moved: each string that is `from`, or a path in it, follows.
pub fn armsx2_rewrite_json(json: &[u8], from: &[u8], to: &[u8]) -> Vec<u8> {
    if from.is_empty() || to.is_empty() || from == to {
        return json.to_vec();
    }
    // Android's JSON writer may write a slash with a backslash in front: both spellings are looked for.
    let escaped = |path: &[u8]| crate::bytes::replace(path, b"/", b"\\/");
    let written = escaped(from);
    let slash: &[u8] = if written == from { b"/" } else { b"\\/" };
    let plain = follow(json, from, to, b"/");
    follow(&plain, &written, &escaped(to), slash)
}

/// `from` becomes `to` where a string starts with it and it ends the string or a part of a path.
fn follow(json: &[u8], from: &[u8], to: &[u8], slash: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(json.len());
    let mut done = 0;
    while let Some(at) = find_from(json, from, done) {
        let end = at + from.len();
        let starts = json[..at].ends_with(b"\"");
        let ends = json[end..].starts_with(b"\"") || json[end..].starts_with(slash);
        out.extend_from_slice(&json[done..at]);
        out.extend_from_slice(if starts && ends { to } else { from });
        done = end;
    }
    out.extend_from_slice(&json[done..]);
    out
}

/// ARMSX2's PCSX2-Android.ini after its folder moved from `from` to `to`: the [Folders] in it follow, but for those that
/// the move leaves. `resources_too`: that folder moved as well. Bios, which stays, becomes `bios` where it is relative or
/// was in `from`.
pub fn armsx2_rewrite_ini(
    ini: &[u8],
    from: &[u8],
    to: &[u8],
    bios: &[u8],
    resources_too: bool,
) -> Vec<u8> {
    let stays = |folder: &[u8]| {
        let is = |name: &str| folder.eq_ignore_ascii_case(name.as_bytes());
        is("bios") || is("cache") || is("logs") || (is("resources") && !resources_too)
    };
    let change = |key: &[u8], value: &[u8]| {
        let folder = trim_dir(value);
        let rest = is_under(&folder, from) && !folder.is_empty();
        let rest = rest.then(|| &folder[from.len()..]);
        let new = if key.eq_ignore_ascii_case(b"Bios") {
            (rest.is_some() || !folder.starts_with(b"/")).then(|| bios.to_vec())
        } else {
            let top = rest?.get(1..).unwrap_or_default();
            let top = top.split(|c| *c == b'/').next().unwrap_or_default();
            (!stays(top)).then(|| [to, rest.unwrap_or_default()].concat())
        }?;
        (!new.is_empty() && new != value).then_some(new)
    };
    let mut in_folders = false;
    let wanted = |line: &[u8]| {
        if line.starts_with(b"[") {
            in_folders = line
                .get(..9)
                .is_some_and(|name| name.eq_ignore_ascii_case(b"[Folders]"));
        }
        in_folders
    };
    change_values(ini, change, wanted)
}
