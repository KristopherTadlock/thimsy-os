// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Which of ES-DE's systems a Nano system is, and what ES-DE has for it: its name, its art and its emulators
//! (nano/NanoEsdeSystemName.h). A Nano system has a ROM folder and a short name; without a folder the short name
//! counts.

mod emulators;
mod names;

use std::collections::HashMap;
use std::sync::LazyLock;

use emulators::{COMMANDS, DEFINITIONS, RETROARCH};

/// One of ES-DE's commands: the system, the label ("" for a system with one command), the command and the keys of what
/// it starts, with a space between them (`core:<name>` for a RetroArch core, `pkg:<package>` for an app).
struct Command(&'static str, &'static str, &'static str, &'static str);
/// A system, and its <extension>, <platform> and <theme>.
struct Definition(&'static str, &'static str, &'static str, &'static str);

type Names = &'static [(&'static str, &'static str)];

/// Folder names that are laid out as MinUI has them (PS, NGP, FC, MD), as SD cards for handhelds often are. Themes have
/// no art under those names, so such a system showed a blank logo and no media.
const FOLDER_ALIASES: Names = &[
    ("ps", "psx"),
    ("ps1", "psx"),
    ("psone", "psx"),
    ("playstation", "psx"),
    ("fc", "nes"),
    ("sfc", "snes"),
    ("md", "megadrive"),
    ("gen", "genesis"),
    ("sms", "mastersystem"),
    ("ms", "mastersystem"),
    ("gg", "gamegear"),
    ("pce", "pcengine"),
    ("pcecd", "pcenginecd"),
    ("gw", "gameandwatch"),
    ("ws", "wonderswan"),
    ("wsc", "wonderswancolor"),
    ("vb", "virtualboy"),
    ("a2600", "atari2600"),
    ("a5200", "atari5200"),
    ("a7800", "atari7800"),
    ("a800", "atari800"),
    ("lynx", "atarilynx"),
    ("poke", "pokemini"),
    ("pm", "pokemini"),
    ("mdcd", "segacd"),
    ("scd", "segacd"),
    ("32x", "sega32x"),
    ("sat", "saturn"),
    ("dc", "dreamcast"),
    ("neocd", "neogeocd"),
    ("java", "j2me"),
    ("sg1000", "sg-1000"),
    ("ngpc", "ngpc"),
    ("ngp", "ngp"),
];

/// What Nano's emulator catalog calls a platform that has another name elsewhere.
const CATALOG_ALIASES: Names = &[
    ("mastersystem", "master"),
    ("sms", "master"),
    ("n3ds", "3ds"),
    ("pcengine", "tg16"),
    ("pce", "tg16"),
    ("pcenginecd", "tgcd"),
    ("megadrive", "genesis"),
    ("md", "genesis"),
    ("ps1", "psx"),
    ("ps", "psx"),
    ("psvita", "vita"),
    ("gamecube", "gc"),
    ("segacd", "segacd"),
    ("megacd", "segacd"),
    ("32x", "sega32x"),
    ("wonderswan", "ws"),
    ("wonderswancolor", "wsc"),
    ("atarilynx", "lynx"),
    ("colecovision", "coleco"),
    ("arcade", "mame"),
    ("trs_80", "trs-80"),
];

/// The catalog's platforms whose ES-DE system has another name.
const CATALOG_SYSTEMS: Names = &[
    ("coleco", "colecovision"),
    ("3ds", "n3ds"),
    ("tgcd", "tg-cd"),
    ("master", "mastersystem"),
    ("vita", "psvita"),
    ("cpc", "amstradcpc"),
    ("appleii", "apple2"),
    ("jaguar", "atarijaguar"),
    ("jaguarcd", "atarijaguarcd"),
    ("cdi", "cdimono1"),
    ("rpgmaker", "easyrpg"),
    ("astrocade", "astrocde"),
    // How Nano once stored the catalog's trs-80.
    ("trs_80", "trs-80"),
];

/// Platforms of games for another console, and boards and models that ES-DE has no system for: a theme draws them as
/// that console or their family.
const GAMES_FOR: Names = &[
    ("genesismsu", "genesis"),
    ("snesmsu1", "snes"),
    ("pspminis", "psp"),
    ("wiiware", "wii"),
    ("ndsi", "nds"),
    ("g7400", "videopac"),
    ("c128", "c64"),
    ("segacd32x", "sega32x"),
];

/// Platforms that ES-DE has no system for, whose art in a theme has their own name.
const OWN_ART: [&str; 21] = [
    "advision",
    "apf",
    "atom",
    "cannonball",
    "cavestory",
    "chip8",
    "ebook",
    "elektor",
    "flashback",
    "idtech",
    "microvision",
    "moonlight",
    "namcops2",
    "pet",
    "pico",
    "quake2",
    "studio2",
    "varcade",
    "vc4000",
    "videos",
    "xcloud",
];

/// ES-DE calls the Bally Astrocade by the first, and themes name its art after the second.
const ASTROCADE: (&str, &str) = ("astrocde", "astrocade");

fn full_names() -> &'static HashMap<&'static [u8], &'static str> {
    static ALL: LazyLock<HashMap<&[u8], &str>> = LazyLock::new(|| {
        let all = names::FULL_NAMES.iter();
        all.map(|(name, full)| (name.as_bytes(), *full)).collect()
    });
    &ALL
}

fn look_up(table: Names, name: &[u8]) -> Option<&'static str> {
    let name = name.to_ascii_lowercase();
    let found = table.iter().find(|(from, _)| from.as_bytes() == name);
    found.map(|(_, to)| *to)
}

/// What the table has for a name that is no system, where that is one.
fn system_in(table: Names, name: &[u8]) -> Vec<u8> {
    match look_up(table, name) {
        Some(system) if is_known(system.as_bytes()) => system.into(),
        _ => name.to_vec(),
    }
}

/// Whether ES-DE has a system of this name.
pub fn is_known(name: &[u8]) -> bool {
    full_names().contains_key(name)
}

/// The name that ES-DE shows for a system, "" when it has none of this name.
pub fn full_name(name: &[u8]) -> &'static str {
    let name = if name == ASTROCADE.1.as_bytes() {
        ASTROCADE.0.as_bytes()
    } else {
        name
    };
    full_names().get(name).copied().unwrap_or_default()
}

/// The first system's name in the one that a second system of a platform gets, "psx" of "psx_2" up to "psx_9". None for
/// any other name. The number alone says little: ask only when the whole name is no system. "ps_2" is a PlayStation 2
/// folder, and Nano calls none that itself.
pub fn second_of(name: &[u8]) -> Option<&[u8]> {
    let (first, number) = name.split_at_checked(name.len().checked_sub(2)?)?;
    let is_second = matches!(number, [b'_', b'2'..=b'9']) && !first.is_empty();
    (is_second && first != b"ps" && first != b"PS").then_some(first)
}

/// The name when ES-DE knows it, else its lowercase, else what a folder of that name means, else the name as it is. It
/// names the folders in gamelists/ and downloaded_media/.
pub fn canonical(folder: &[u8], short: &[u8]) -> Vec<u8> {
    let name = if folder.is_empty() { short } else { folder };
    let lower = name.to_ascii_lowercase();
    if is_known(name) {
        name.to_vec()
    } else if is_known(&lower) {
        lower
    } else {
        system_in(FOLDER_ALIASES, name)
    }
}

/// The ES-DE system that a Nano system is, also of one that has the name of a catalog platform.
pub fn platform(folder: &[u8], short: &[u8]) -> Vec<u8> {
    let name = canonical(folder, short);
    if is_known(&name) {
        return name;
    }
    system_in(CATALOG_SYSTEMS, &name)
}

/// The ES-DE system whose games and commands a Nano system has: for a second one of a platform, the first's.
pub fn played(folder: &[u8], short: &[u8]) -> Vec<u8> {
    let own = platform(folder, short);
    if is_known(&own) {
        return own;
    }
    let first = second_of(folder).map(|first| platform(first, b""));
    first.filter(|first| is_known(first)).unwrap_or(own)
}

/// A Nano system's own name in the theme engine: [`platform`], or the console that its games are for.
pub fn in_theme(folder: &[u8], short: &[u8]) -> Vec<u8> {
    let system = platform(folder, short);
    if system == ASTROCADE.0.as_bytes() {
        ASTROCADE.1.into()
    } else if is_known(&system) {
        system
    } else {
        system_in(GAMES_FOR, &system)
    }
}

/// The system that a theme draws a Nano system as: for a second one of a platform the first's, so that it has its logo.
pub fn art(folder: &[u8], short: &[u8]) -> Vec<u8> {
    let own = is_known(folder) || is_known(&folder.to_ascii_lowercase());
    let first = second_of(folder).filter(|_| !own);
    let art = first.map(|first| in_theme(first, b""));
    let has_art = |name: &Vec<u8>| {
        is_known(name)
            || name == ASTROCADE.1.as_bytes()
            || OWN_ART.iter().any(|one| one.as_bytes() == name)
    };
    // "new_system_2" is no platform's name.
    art.filter(has_art)
        .unwrap_or_else(|| in_theme(folder, short))
}

/// The catalog's name for a platform that it calls otherwise, "" when it has no other name there.
pub fn catalog_alias(name: &[u8]) -> &'static str {
    look_up(CATALOG_ALIASES, name).unwrap_or_default()
}

/// Whether a system of this name plays the games of the catalog platform `id`.
pub fn is_catalog_platform(name: &[u8], id: &[u8]) -> bool {
    !name.is_empty()
        && !id.is_empty()
        && (name.eq_ignore_ascii_case(id)
            || *catalog_alias(name).as_bytes() == id.to_ascii_lowercase())
}

/// A command as es_systems.xml has it.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct SystemCommand {
    pub label: Vec<u8>,
    pub command: Vec<u8>,
    pub keys: Vec<Vec<u8>>,
}
crate::wire_struct!(SystemCommand {
    label,
    command,
    keys
});

impl Command {
    fn keys(&self) -> impl Iterator<Item = &'static str> {
        self.3.split_ascii_whitespace()
    }
}

fn commands_of(system: &[u8]) -> impl Iterator<Item = &'static Command> {
    COMMANDS
        .iter()
        .filter(move |one| one.0.as_bytes() == system)
}

/// A system's commands, ES-DE's default first.
pub fn commands(system: &[u8]) -> Vec<SystemCommand> {
    let command = |one: &Command| SystemCommand {
        label: one.1.into(),
        command: match one.2.strip_prefix("@ra:") {
            Some(core) => RETROARCH.replace("{core}", core).into(),
            None => one.2.into(),
        },
        keys: one.keys().map(Into::into).collect(),
    };
    commands_of(system).map(command).collect()
}

/// A system's <extension>, <platform> and <theme>.
pub fn definition(system: &[u8]) -> Option<(&'static str, &'static str, &'static str)> {
    let found = DEFINITIONS.iter().find(|one| one.0.as_bytes() == system);
    found.map(|one| (one.1, one.2, one.3))
}

/// What an emulator is found by: `core:<name>` for a RetroArch core, a path to `<name>_libretro_android.so`, else
/// `pkg:<package>`. Nothing when it has neither.
pub fn emulator_key(is_core: bool, core: &[u8], package: &[u8]) -> Vec<u8> {
    let (kind, name) = if is_core {
        let file = core.rsplit(|&c| c == b'/').next().unwrap_or_default();
        let name = file.strip_suffix(b"_libretro_android.so");
        ("core:", name.unwrap_or_default())
    } else {
        ("pkg:", package)
    };
    if name.is_empty() {
        return Vec::new();
    }
    [kind.as_bytes(), name].concat()
}

/// The label of the system's command that runs `key`. An app that several can start goes to the one that names it
/// first, which was made for it. "" when none does, or when several name it alike (MAME4droid's for tapes and for
/// disks).
pub fn label_for_key(system: &[u8], key: &[u8]) -> &'static str {
    let mut best: Option<(usize, &str)> = None;
    let mut alike = false;
    for one in commands_of(system).filter(|one| !one.1.is_empty()) {
        let Some(place) = one.keys().position(|k| k.as_bytes() == key) else {
            continue;
        };
        match best {
            Some((before, _)) if place > before => {}
            Some((before, _)) if place == before => alike = true,
            _ => (best, alike) = (Some((place, one.1)), false),
        }
    }
    best.filter(|_| !alike).map_or("", |(_, label)| label)
}

/// The label of ES-DE's default command.
pub fn default_label(system: &[u8]) -> &'static str {
    commands_of(system).next().map_or("", |one| one.1)
}

/// The keys of the system's command with this label.
pub fn keys_for_label(system: &[u8], label: &[u8]) -> Vec<&'static str> {
    let found = commands_of(system).find(|one| !label.is_empty() && one.1.as_bytes() == label);
    found.map_or_else(Vec::new, |one| one.keys().collect())
}

/// The gamelists of one system in the order they are read: the platform's own first (Linux's ports; "" for none), so
/// that ES-DE's win for a game that both have, then ES-DE's, each once.
pub fn gamelists_in_order(esde: Vec<Vec<u8>>, platform: Vec<u8>) -> Vec<Vec<u8>> {
    let mut out: Vec<Vec<u8>> = Vec::with_capacity(esde.len() + 1);
    for path in std::iter::once(platform).chain(esde) {
        if !path.is_empty() && !out.contains(&path) {
            out.push(path);
        }
    }
    out
}

/// A game's path in a gamelist whose paths start from its own folder; "" when the game is not below it.
pub fn path_in_gamelist<'a>(gamelist: &[u8], rom: &'a [u8]) -> &'a [u8] {
    let slash = gamelist.iter().rposition(|&c| c == b'/');
    slash
        .and_then(|slash| rom.strip_prefix(&gamelist[..=slash]))
        .unwrap_or_default()
}

#[cfg(test)]
mod tests;
