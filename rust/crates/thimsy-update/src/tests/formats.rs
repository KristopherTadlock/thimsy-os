// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use crate::hash::{Sha256, crc32, is_sha256_hex};
use crate::record::{self, FLAG_BOOT, FLAG_ROOT, Record, State};
use crate::update_file::Manifest;

use super::sha256_hex;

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

#[test]
fn the_record_goes_round_with_the_boot_scripts_check_word() {
    let record = Record {
        state: State::Trial,
        tries: 3,
        flags: FLAG_BOOT | FLAG_ROOT,
        version: "0.2.0".into(),
        boot_id: "abc".into(),
    };
    let mut s = record.encode();
    // boot.cmd's words: magic, state at +8, tries at +12, check at +24 = state ^ tries ^ a5a5a5a5.
    assert_eq!(s[..8], *b"THIMUPDT");
    assert_eq!((s[8], s[12]), (1, 3));
    assert_eq!(s[24..28], 0xa5a5_a5a7_u32.to_le_bytes());
    let back = Record::decode(&s).unwrap();
    assert_eq!((back.state, back.tries), (State::Trial, 3));
    assert_eq!(back.version, b"0.2.0");
    assert_eq!(back.boot_id, b"abc");
    // U-Boot changes tries without the check word: not a record.
    s[12] = 2;
    assert!(Record::decode(&s).is_none());
    assert!(Record::decode(&[0; record::BYTES]).is_none());
}

#[test]
fn manifests_that_are_refused() {
    let sha = "a".repeat(64);
    let good = format!(
        "format=1\ndevice=d\nfamily=f\nversion=1\nimage.boot.file=boot.img\nimage.boot.size=5\n\
         image.boot.sha256={sha}\nimage.root.file=root.erofs\nimage.root.size=9\nimage.root.sha256={sha}\n"
    );
    let parse = |text: &str| Manifest::parse(text.as_bytes());
    let manifest = parse(&good).unwrap();
    assert_eq!(manifest.images.len(), 2);
    assert_eq!(manifest.signature, b"none");
    assert!(
        parse(&format!("{good}future.key=1\n")).is_ok(),
        "unknown keys are ignored"
    );
    assert!(parse(&good.replacen("format=1", "format=2", 1)).is_err());
    assert!(
        parse(good.split("image.root").next().unwrap()).is_err(),
        "no root"
    );
    assert!(parse(&good.replacen(&sha, &"g".repeat(64), 1)).is_err());
    assert!(parse(&format!("{good}device=e\n")).is_err(), "a key twice");
}
