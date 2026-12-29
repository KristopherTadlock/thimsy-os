// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use thimsy_base::config::{MAX_VALUE_LENGTH, is_valid_key};

use crate::core::ladder::LadderConfig;
use crate::core::launch_info::LaunchInfo;
use crate::core::miss_record::{fnv1a32, miss_key, miss_value};

/// The keys' root, as miss_record.rs has it, without the '.' that follows it.
const MISS_KEY_ROOT: &str = "persist.thimsy.overlay.miss";

fn parse(text: &str) -> Result<LaunchInfo, String> {
    LaunchInfo::parse(text.as_bytes())
}

#[test]
fn reads_the_fields_it_uses() {
    let l = parse(
        r#"{"definition":"retroarch","kind":"retroarch",
        "argv":["/usr/bin/retroarch","-L","/usr/lib/libretro/snes9x_libretro.so","/storage/roms/snes/a.sfc"],
        "rom":"/storage/roms/snes/a.sfc","display":"kms","first_frame_timeout_s":15,"output":"DSI-1",
        "close":"retroarch","close_grace_ms":5000,"close_clean":true,
        "something_new":[1,2]}"#,
    )
    .unwrap();
    assert_eq!(l.definition, b"retroarch");
    assert_eq!(l.kind, b"retroarch");
    assert_eq!(l.argv.len(), 4);
    assert_eq!(l.rom, b"/storage/roms/snes/a.sfc");
    assert_eq!(l.close_grace, 5000);
    assert!(l.close_clean);
    assert_eq!(l.output, b"DSI-1");
    assert!(l.retroarch());
}

/// The session starts a ROM whose name is no UTF-8 (Latin-1 on an ext4 drive or a share): so does the stage.
#[test]
fn reads_a_file_name_that_is_no_utf8() {
    let text =
        b"{\"definition\":\"retroarch\",\"argv\":[\"/usr/bin/retroarch\",\"/r/Pok\xe9mon.gb\"],\
                 \"rom\":\"/r/Pok\xe9mon.gb\"}";
    let l = LaunchInfo::parse(text).unwrap();
    assert_eq!(l.argv.len(), 2);
    assert_eq!(l.argv[1], b"/r/Pok\xe9mon.gb");
    assert_eq!(l.rom, b"/r/Pok\xe9mon.gb");
}

#[test]
fn defaults() {
    let l = parse(r#"{"definition":"ppsspp"}"#).unwrap();
    assert_eq!(l.display, b"kms");
    assert_eq!(l.close_grace, LadderConfig::default().grace);
    assert!(!l.close_clean);
    assert!(!l.retroarch());
}

#[test]
fn retroarch_by_kind_by_argv_or_by_the_close_field() {
    let l = parse(r#"{"definition":"x","argv":["/opt/ra/retroarch","--verbose"]}"#).unwrap();
    assert!(l.retroarch());
    let l = parse(r#"{"definition":"x","kind":"retroarch","close":"sigterm"}"#).unwrap();
    assert!(!l.retroarch());
    let l = parse(r#"{"definition":"x","kind":"standalone","close":"retroarch"}"#).unwrap();
    assert!(l.retroarch());
}

#[test]
fn refusals() {
    assert!(parse("[]").is_err());
    let err = parse(r#"{"kind":"port"}"#).unwrap_err();
    assert!(err.contains("definition"), "{err}");
    assert!(parse(r#"{"definition":"x","argv":"retroarch"}"#).is_err());
    assert!(parse(r#"{"definition":"x","close":"kill"}"#).is_err());
    assert!(parse(r#"{"definition":"x","close_grace_ms":-1}"#).is_err());
    assert!(parse(r#"{"definition":"x","close_grace_ms":60001}"#).is_err());
    assert!(parse(r#"{"definition":"x","close_grace_ms":"15000"}"#).is_err());
    assert!(parse(r#"{"definition":"x","close_clean":"true"}"#).is_err());
    assert!(parse("{").is_err());
}

// ---- The record of a miss (miss_record.rs) ----

#[test]
fn a_port_is_keyed_by_its_script() {
    let l = LaunchInfo {
        definition: b"portmaster".to_vec(),
        kind: b"port".to_vec(),
        rom: b"/storage/roms/ports/Cave Story.sh".to_vec(),
        ..LaunchInfo::default()
    };
    let key = miss_key(&l).unwrap();
    assert!(key.starts_with(&format!("{MISS_KEY_ROOT}.")), "{key}");
    assert!(key.contains(".port.Cave_Story_sh."), "{key}");
    assert!(is_valid_key(key.as_bytes()), "{key}");
    // Another folder, the same name: another key.
    let m = LaunchInfo {
        rom: b"/storage/sd/ports/Cave Story.sh".to_vec(),
        ..l
    };
    assert_ne!(miss_key(&m).unwrap(), key);
}

#[test]
fn a_port_with_no_rom_uses_its_last_argument() {
    let l = LaunchInfo {
        definition: b"portmaster".to_vec(),
        kind: b"port".to_vec(),
        argv: vec![b"/bin/sh".to_vec(), b"/storage/roms/ports/Doom.sh".to_vec()],
        ..LaunchInfo::default()
    };
    assert!(miss_key(&l).unwrap().contains(".port.Doom_sh."));
}

#[test]
fn other_games_are_keyed_by_definition_and_rom() {
    let mut l = LaunchInfo {
        definition: b"seedlessds".to_vec(),
        rom: "/storage/roms/nds/Pokémon (Europe).nds".into(),
        ..LaunchInfo::default()
    };
    let key = miss_key(&l).unwrap();
    assert!(
        key.starts_with(&format!("{MISS_KEY_ROOT}.seedlessds.")),
        "{key}"
    );
    assert!(is_valid_key(key.as_bytes()), "{key}");
    l.rom.clear();
    assert_eq!(miss_key(&l), Some(format!("{MISS_KEY_ROOT}.seedlessds")));
    l.definition.clear();
    assert_eq!(miss_key(&l), None);
}

#[test]
fn long_names_stay_a_valid_key() {
    let l = LaunchInfo {
        definition: vec![b'd'; 200],
        rom: format!("/x/{}.bin", "r".repeat(300)).into(),
        ..LaunchInfo::default()
    };
    let key = miss_key(&l).unwrap();
    assert!(is_valid_key(key.as_bytes()), "{key}");
    assert!(key.len() <= 255);
}

#[test]
fn the_value_is_the_date_and_the_reason_within_the_stores_limit() {
    assert_eq!(
        miss_value("2026-12-08", "static binary"),
        "2026-12-08 static binary"
    );
    assert_eq!(miss_value("2026-12-08", ""), "2026-12-08");
    let v = miss_value("2026-12-08", &"x".repeat(200));
    assert_eq!(v.len(), MAX_VALUE_LENGTH);
    assert_eq!(miss_value("2026-12-08", "a\nb"), "2026-12-08 a?b");
}

#[test]
fn fnv1a() {
    assert_eq!(fnv1a32(b""), 2166136261);
    assert_eq!(fnv1a32(b"a"), 0xe40c292c);
}
