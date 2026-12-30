// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::{file, folder};
use crate::core::attr_cache::{AttrCache, Lookup};

#[test]
fn listings_answer_lookups() {
    let mut c = AttrCache::new(10000, 100);
    assert_eq!(c.lookup(b"/a/x", 0), Lookup::Unknown);
    c.put_listing(b"/a", &[file("x", 1), folder("d")], 0);
    assert_eq!(c.lookup(b"/a/x", 5000), Lookup::Found(file("x", 1)));
    assert_eq!(c.lookup(b"/a/nope", 5000), Lookup::Missing);
    assert_eq!(c.listing(b"/a", 9999).unwrap().len(), 2);
    assert_eq!(c.listing(b"/a", 10000), None); // expired
    assert_eq!(c.lookup(b"/a/nope", 10000), Lookup::Unknown);
    assert_eq!(c.lookup(b"/", 0), Lookup::Unknown);
}

#[test]
fn forget_takes_the_path_its_inside_and_its_folder() {
    let mut c = AttrCache::new(10000, 100);
    c.put_listing(b"/", &[folder("a"), folder("a b")], 0);
    c.put_listing(b"/a", &[file("x", 1)], 0);
    c.put_listing(b"/a b", &[file("y", 2)], 0);
    c.forget(b"/a");
    assert_eq!(c.lookup(b"/a/x", 1), Lookup::Unknown);
    assert_eq!(c.listing(b"/a", 1), None);
    assert_eq!(c.listing(b"/", 1), None); // its folder changed
    assert_eq!(c.lookup(b"/a b/y", 1), Lookup::Found(file("y", 2))); // a neighbour is kept
    assert!(c.listing(b"/a b", 1).is_some());
}

#[test]
fn too_many_entries() {
    let found =
        |c: &AttrCache, path: &str| matches!(c.lookup(path.as_bytes(), 2001), Lookup::Found(_));
    let mut c = AttrCache::new(1000, 4);
    c.put_listing(b"/old", &[file("1", 1), file("2", 1)], 0);
    c.put_listing(b"/new", &[file("3", 1), file("4", 1)], 2000);
    c.put(b"/new/5", file("5", 1), 2000); // 5 > 4: the expired ones go
    assert_eq!(c.len(), 3);
    assert!(found(&c, "/new/3"));
    c.put_listing(b"/more", &[file("6", 1), file("7", 1)], 2001); // still too many: the others go
    assert_eq!(c.len(), 2);
    assert!(found(&c, "/more/6"));
    // A folder with more files than fit is kept whole, or every look at a file in it would list it.
    let big: Vec<_> = (0..6).map(|i| file(&format!("rom{i}"), 1)).collect();
    c.put_listing(b"/big", &big, 2001);
    assert_eq!(c.len(), 6);
    assert!(found(&c, "/big/rom0"));
    assert!(found(&c, "/big/rom5"));
    assert_eq!(c.lookup(b"/big/rom6", 2001), Lookup::Missing);
}
