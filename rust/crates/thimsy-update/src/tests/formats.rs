// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What is written and read: the checksums, the update record, the manifest and the list of programs.

use super::*;
use crate::hash::{Sha256, crc32, is_sha256_hex};
use crate::programs::ProgramList;
use crate::record::{self, FLAG_BACKUP, FLAG_WHOLE, Step, Sum};
use crate::update_file::Manifest;
use crate::updater::booted_trial;

#[test]
fn hashes_of_known_vectors() {
    let empty = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    assert_eq!(sha256_hex(b""), empty);
    assert_eq!(
        sha256_hex(b"abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
    );
    let two = b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    let want = "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
    assert_eq!(sha256_hex(two), want);
    // Fed in pieces, as apply does.
    let mut sha = Sha256::new();
    for c in two {
        sha.update(&[*c]);
    }
    assert_eq!(sha.hex(), want);
    assert_eq!(crc32(b"123456789"), 0xcbf4_3926);
    assert!(is_sha256_hex(sha256_hex(b"x").as_bytes()));
    assert!(!is_sha256_hex(empty.to_uppercase().as_bytes()));
}

fn unhex(text: &str) -> Vec<u8> {
    let digits = text.as_bytes().chunks(2);
    let byte = |pair| u8::from_str_radix(std::str::from_utf8(pair).unwrap(), 16).unwrap();
    digits.map(byte).collect()
}

/// linux/tests/test_update_trial.py runs the real boot.cmd on the same lines.
#[test]
fn the_record_is_what_the_loaders_script_is_tested_on() {
    let fixture = fs::read_to_string(source_dir().join("tests/fixtures/trial.txt")).unwrap();
    let mut steps = Step::ALL.into_iter();
    let mut other = 0;
    for line in fixture.lines() {
        let words: Vec<&str> = line.split_whitespace().collect();
        let number = |text: &str| text.parse::<u32>().unwrap();
        match words[..] {
            ["copies", a, b] => {
                assert_eq!(OFFSET_A, u64::from(number(a)) * SECTOR);
                assert_eq!(OFFSET_B, u64::from(number(b)) * SECTOR);
                other += 1;
            }
            ["entry", n, name] => {
                assert_eq!(n, BOOT_NEXT_ENTRY.to_string());
                assert_eq!(name, crate::card::BOOT_NEXT_NAME);
                other += 1;
            }
            ["arg", "trial", word] => {
                assert!(booted_trial(format!("quiet {word} panic=5").as_bytes()));
                other += 1;
            }
            ["arg", "start", word] => {
                assert_eq!(word, "thimsy.start=1234abcd");
                other += 1;
            }
            ["record", name, go, tries, otherwise, body, crc] => {
                let sum = |blocks: u64, digit: &str| Sum {
                    size: BLOCK * blocks,
                    sha: digit.repeat(64),
                };
                let mut record = Record {
                    nonce: 0x1234_abcd,
                    flags: FLAG_BACKUP | FLAG_WHOLE,
                    old_half: 49152,
                    new_half: 131_072,
                    backup: sum(70, "1"),
                    new_file: sum(20, "2"),
                    root: sum(72, "3"),
                    boot: sum(9, "4"),
                    from_version: "0.1.0".into(),
                    version: "0.2.0".into(),
                    language: "de-DE".into(),
                    boot_id: "11111111-2222-3333-4444-555555555555".into(),
                    ..Default::default()
                };
                record.enter(steps.next().unwrap());
                assert_eq!(record.step.name(), name);
                assert_eq!(
                    (record.go, record.tries, record.otherwise),
                    (number(go), number(tries), number(otherwise))
                );
                let mut want = unhex(body);
                want.resize(504, 0);
                want.extend(unhex(crc));
                assert!(record.encode()[..] == want, "{name}");
                assert_eq!(Record::decode(&want), Some(record));
            }
            _ => assert!(line.is_empty() || line.starts_with('#'), "{line}"),
        }
    }
    assert!(steps.next().is_none());
    assert_eq!(other, 4);
}

/// U-Boot's crc32 stores its result in the one or the other byte order, in both words.
#[test]
fn the_loaders_own_check_words() {
    let mut record = Record {
        version: "0.2.0".into(),
        ..Default::default()
    };
    record.enter(Step::Trial);
    let sector = record.encode();
    for word in [504, 508] {
        let mut its = sector;
        its.copy_within(word..word + 4, 504);
        its.copy_within(504..508, 508);
        assert_eq!(Record::decode(&its).unwrap().version, b"0.2.0");
    }
    for at in [0, 7, 9, 13, 25, 230, 503] {
        let mut bad = sector;
        bad[at] ^= 1;
        assert!(Record::decode(&bad).is_none(), "{at}");
    }
    assert!(Record::decode(&sector[..record::BYTES - 1]).is_none());
}

#[test]
fn manifests_that_are_refused() {
    let sha = &"a".repeat(64)[..];
    let good = [
        ("format", "2"),
        ("kind", "step"),
        ("layout", "l"),
        ("device", "d"),
        ("family", "f"),
        ("version", "2"),
        ("root.size", "8192"),
        ("root.sha256", sha),
        ("boot.size", "512"),
        ("boot.sha256", sha),
        ("root.map.sha256", sha),
        ("root.blocks.sha256", sha),
        ("from.version", "1"),
        ("from.root.size", "4096"),
        ("from.root.sha256", sha),
    ];
    // With one key's value changed, or left out, or added.
    let parse = |key: &str, value: Option<&str>| {
        let mut text = "# c\n\n".to_owned();
        let others = good.iter().filter(|e| e.0 != key);
        let own = value.map(|value| (key, value));
        for (key, value) in others.copied().chain(own) {
            text += &format!("{key} = {value}\r\n");
        }
        match Manifest::parse(text.as_bytes()) {
            Ok(_) => "ok".to_owned(),
            Err(failed) => String::from_utf8(failed.reason).unwrap(),
        }
    };
    for (key, value, want) in [
        ("format", "2", "ok"),
        ("format", "1", "layout"),
        ("format", "3", "format"),
        ("needs", "wings", "needs"),
        ("needs", "programs wings", "needs"),
        ("needs", "programs", "format"), // and no list
        ("kind", "both", "format"),
        ("loader", "x", "format"),
        ("loader", "2", "ok"),
        ("root.size", "0", "format"),
        ("root.size", "5000", "format"),
        ("root.size", "-4096", "format"),
        ("root.size", "0x1000", "format"),
        ("root.size", "99999999999999999999", "format"),
        ("root.size", "4398046511104", "format"),
    ] {
        assert_eq!(parse(key, Some(value)), want, "{key}={value}");
    }
    for (key, _) in good.iter().filter(|e| !["format", "kind"].contains(&e.0)) {
        assert_eq!(parse(key, None), "format", "{key}");
    }
    assert!(Manifest::parse(b"format=2\nformat=2\n").is_err());
    assert!(Manifest::parse(b"format\n").is_err());
}

#[test]
fn lists_of_programs_that_are_refused() {
    let ppsspp = Prog::new("ppsspp", 3100, 401);
    let core = Prog::new("core-mgba", 3200, 402).core();
    let good = list_of(&[ppsspp.clone(), core]);
    let list = ProgramList::parse(good.as_bytes()).unwrap();
    assert_eq!(list.programs.len(), 2);
    assert_eq!(list.programs[0].path(), ppsspp.path());
    assert_eq!(list.programs[1].group, "retroarch");
    let with = |from: &str, to: &str| {
        assert!(good.contains(from), "{from}");
        ProgramList::parse(good.replacen(from, to, 1).as_bytes()).is_ok()
    };
    assert!(with("\"format\": 1,", "\"format\": 1, \"later\": {},"));
    for (from, to) in [
        ("\"format\": 1", "\"format\": 2"),
        ("retroarch/cores", "../../roms"),
        ("retroarch/cores", "/etc"),
        ("retroarch/cores", "a/b/c"),
        ("\"folder\": \"ppsspp\"", "\"folder\": \"\""),
        ("\"file\": \"ppsspp-", "\"file\": \"../x-"),
        ("\"id\": \"ppsspp\"", "\"id\": \"core-mgba\""),
        ("\"size\": 3100", "\"size\": -1"),
        ("\"sha256\": \"", "\"sha256\": \"Z"),
    ] {
        assert!(!with(from, to), "{to}");
    }
    assert!(ProgramList::parse(b"[]").is_err());
    assert!(ProgramList::parse(b"").is_err());
}
