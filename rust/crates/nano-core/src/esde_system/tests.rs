// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;

#[test]
fn every_name_the_tables_lead_to_is_there() {
    assert_eq!(full_names().len(), names::FULL_NAMES.len(), "a name twice");
    for (_, to) in [FOLDER_ALIASES, CATALOG_SYSTEMS, GAMES_FOR].concat() {
        assert!(is_known(to.as_bytes()), "{to}");
    }
    for one in COMMANDS {
        assert!(is_known(one.0.as_bytes()), "{}", one.0);
        assert!(
            one.keys()
                .all(|key| key.starts_with("core:") || key.starts_with("pkg:"))
        );
    }
    for (name, _) in names::FULL_NAMES {
        assert!(
            definition(name.as_bytes()).is_some() && commands_of(name.as_bytes()).next().is_some()
        );
    }
    assert!(RETROARCH.contains("/{core}_libretro_android.so"));
}

#[test]
fn a_folder_or_a_short_name_is_its_system() {
    for (folder, short, system) in [
        ("SNES", "", "snes"),
        ("", "PS", "psx"),
        ("My Games", "x", "My Games"),
        ("3ds", "", "n3ds"),
        ("", "", ""),
    ] {
        assert_eq!(
            platform(folder.as_bytes(), short.as_bytes()),
            system.as_bytes()
        );
    }
    assert_eq!(in_theme(b"wiiware", b""), b"wii");
    assert_eq!(in_theme(b"astrocade", b""), b"astrocade");
    assert_eq!(full_name(b"astrocade"), "Bally Astrocade");
}

#[test]
fn a_second_system_has_the_first_one_s_art_and_games() {
    assert_eq!(second_of(b"psx_2"), Some(b"psx".as_slice()));
    for name in ["_2", "psx_1", "psx-2", "ps_2", "PS_3", "2", "", "psx_22"] {
        assert_eq!(second_of(name.as_bytes()), None, "{name}");
    }
    assert_eq!(art(b"psx_2", b""), b"psx");
    assert_eq!(played(b"3ds_3", b""), b"n3ds");
    assert_eq!(art(b"chip8_2", b""), b"chip8");
    assert_eq!(art(b"new_system_2", b""), b"new_system_2");
    assert_eq!(in_theme(b"psx_2", b""), b"psx_2");
}

#[test]
fn an_emulator_is_found_by_its_key() {
    assert_eq!(
        emulator_key(true, b"/a/snes9x_libretro_android.so", b"x"),
        b"core:snes9x"
    );
    assert_eq!(emulator_key(true, b"_libretro_android.so", b"x"), b"");
    assert_eq!(
        emulator_key(false, b"a_libretro_android.so", b"org.x"),
        b"pkg:org.x"
    );
    assert_eq!(label_for_key(b"snes", b"core:snes9x"), "Snes9x - Current");
    assert_eq!(
        label_for_key(b"adam", b"pkg:com.seleuco.mame4d2024"),
        "",
        "several alike"
    );
    assert_eq!(label_for_key(b"snes", b""), "");
    assert!(keys_for_label(b"ags", b"").is_empty());
}

#[test]
fn gamelists_come_once_and_the_platform_s_first() {
    let list = |all: &[&str]| {
        all.iter()
            .map(|one| one.as_bytes().to_vec())
            .collect::<Vec<_>>()
    };
    assert_eq!(
        gamelists_in_order(list(&["b", "", "a", "b"]), b"a".into()),
        list(&["a", "b"])
    );
    assert_eq!(path_in_gamelist(b"/r/gamelist.xml", b"/r/a/b"), b"a/b");
    assert_eq!(path_in_gamelist(b"gamelist.xml", b"a"), b"");
}
