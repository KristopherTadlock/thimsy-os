// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The folders the session watches: which names they tell, and from which folder. A test writes a file under another
//! name and moves it into place.

use crate::io::watch::*;
use crate::testing::TempDir;

#[test]
fn names_and_their_folders() {
    let t = TempDir::new();
    t.write("/a/old", "1");
    t.write("/b/old", "1");
    let watch = Watch::new().expect("a watch");
    let a = watch.add(&t.at("/a"), IN_MOVED_TO);
    let b = watch.add(&t.at("/b"), IN_DELETE);
    let (a, b) = (a.expect("a"), b.expect("b"));
    assert!(watch.read().is_empty());
    t.write("/a/key", "1");
    t.write("/b/not told", "1");
    let old = t.at("/b/old");
    std::fs::remove_file(thimsy_base::path(&old)).expect("gone");
    std::fs::rename(
        thimsy_base::path(&t.at("/a/old")),
        thimsy_base::path(&t.at("/a/a longer name than one chunk")),
    )
    .expect("moved");
    let told: Vec<(i32, &[u8])> = vec![
        (a, b"key"),
        (b, b"old"),
        (a, b"a longer name than one chunk"),
    ];
    let seen = watch.read();
    let seen: Vec<(i32, &[u8])> = seen
        .iter()
        .map(|(folder, name)| (*folder, &**name))
        .collect();
    assert_eq!(seen, told);
    assert!(watch.read().is_empty());
    assert!(watch.add(&t.at("/none"), IN_DELETE).is_err());
}

/// More than one read holds.
#[test]
fn a_thousand_names() {
    let t = TempDir::new();
    t.write("/a/0", "");
    let watch = Watch::new().expect("a watch");
    watch.add(&t.at("/a"), IN_MOVED_TO).expect("a");
    for i in 0..1000 {
        t.write(&format!("/a/name-{i}"), "1");
    }
    let mut seen = watch.read();
    seen.dedup();
    assert_eq!(seen.len(), 1000);
    assert_eq!(seen[999].1, b"name-999");
}
