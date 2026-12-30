// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What the client knows of the server for a short while (10 s): each path's attributes and each folder's listing. A
//! folder's fresh listing also answers "no such file" for a name it lacks, so looking up a file costs at most one
//! listing of its folder, and a library scan that lists a folder and then reads every entry's attributes asks the server
//! once. A change made through the mount forgets what it touched. At most `most` attributes (32768 are about 12 MB):
//! when more would come the expired ones go, and if that is not enough, all the others. What comes in always stays, so a
//! folder with more entries than that is kept whole too: thrown away at once, it would be listed again for every file a
//! library scan looks at.
//!
//! The time is passed in, in milliseconds.

use std::collections::BTreeMap;
use std::ops::Bound;

use crate::core::types::Entry;
use crate::core::url::{base_name, child_path, parent_path, within};

struct Timed<T> {
    value: T,
    expires: i64,
}

impl<T> Timed<T> {
    fn at(&self, now: i64) -> Option<&T> {
        (self.expires > now).then_some(&self.value)
    }
}

type Paths<T> = BTreeMap<Vec<u8>, Timed<T>>;

pub struct AttrCache {
    ttl: i64,
    most: usize,
    attributes: Paths<Entry>,
    lists: Paths<Vec<Entry>>,
}

#[derive(PartialEq, Eq, Debug)]
pub enum Lookup {
    Found(Entry),
    /// The folder's fresh listing has no such name.
    Missing,
    /// Ask the server.
    Unknown,
}

pub const MOST: usize = 32768;

/// Takes `path` and everything below it out.
fn remove_within<T>(map: &mut Paths<T>, path: &[u8]) {
    // "/a" and "/a/..." but not "/ab": the map is sorted, so they follow "/a" until one does not match; "/a b" sorts
    // between "/a" and "/a/" and is passed over.
    let from = (Bound::Included(path), Bound::Unbounded);
    let gone: Vec<_> = map
        .range::<[u8], _>(from)
        .map(|(key, _)| key)
        .take_while(|key| key.starts_with(path))
        .filter(|key| *key == path || within(key, path))
        .cloned()
        .collect();
    for key in gone {
        map.remove(&key);
    }
}

impl AttrCache {
    pub fn new(ttl_ms: i64, most: usize) -> Self {
        Self {
            ttl: ttl_ms,
            most,
            attributes: BTreeMap::new(),
            lists: BTreeMap::new(),
        }
    }

    pub fn lookup(&self, path: &[u8], now: i64) -> Lookup {
        if let Some(e) = self.attributes.get(path).and_then(|a| a.at(now)) {
            return Lookup::Found(e.clone());
        }
        if path == b"/" {
            return Lookup::Unknown;
        }
        let Some(list) = self.listing(&parent_path(path), now) else {
            return Lookup::Unknown;
        };
        let name = base_name(path);
        match list.iter().find(|e| e.name == name) {
            Some(e) => Lookup::Found(e.clone()),
            None => Lookup::Missing,
        }
    }

    /// A folder's listing; also each entry's attributes.
    pub fn put_listing(&mut self, dir: &[u8], entries: &[Entry], now: i64) {
        self.make_room(entries.len(), now);
        let expires = now + self.ttl;
        for e in entries {
            let value = e.clone();
            self.attributes
                .insert(child_path(dir, &e.name), Timed { value, expires });
        }
        let value = entries.to_vec();
        self.lists.insert(dir.to_vec(), Timed { value, expires });
    }

    pub fn listing(&self, dir: &[u8], now: i64) -> Option<&[Entry]> {
        self.lists.get(dir)?.at(now).map(Vec::as_slice)
    }

    pub fn put(&mut self, path: &[u8], value: Entry, now: i64) {
        self.make_room(1, now);
        let expires = now + self.ttl;
        self.attributes
            .insert(path.to_vec(), Timed { value, expires });
    }

    /// Forgets `path`, everything under it, and its folder's listing (a change there).
    pub fn forget(&mut self, path: &[u8]) {
        if path == b"/" {
            self.clear();
            return;
        }
        remove_within(&mut self.attributes, path);
        remove_within(&mut self.lists, path);
        self.lists.remove(&parent_path(path));
    }

    fn clear(&mut self) {
        self.attributes.clear();
        self.lists.clear();
    }

    /// Before `adding` entries come in.
    fn make_room(&mut self, adding: usize, now: i64) {
        if self.attributes.len() + adding <= self.most {
            return;
        }
        self.attributes.retain(|_, a| a.expires > now);
        self.lists.retain(|_, l| l.expires > now);
        if self.attributes.len() + adding > self.most {
            self.clear();
        }
    }

    #[cfg(test)]
    pub fn len(&self) -> usize {
        self.attributes.len()
    }
}
