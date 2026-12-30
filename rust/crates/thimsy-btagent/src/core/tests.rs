// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The agent's decisions, the media player's and the key formats, over a fake bus and a store of the tests' own.

mod agent;
mod media;
mod protocol;

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;

use super::{Ms, World};

/// The store is a map, the clock a number.
#[derive(Default)]
pub struct FakeWorld {
    pub values: RefCell<BTreeMap<String, Vec<u8>>>,
    /// "key=value", in order
    pub writes: RefCell<Vec<String>>,
    pub logs: RefCell<Vec<String>>,
    pub now: Cell<Ms>,
}

impl FakeWorld {
    /// Nano or the session writes a key.
    pub fn put(&self, key: &str, value: &str) {
        self.values.borrow_mut().insert(key.into(), value.into());
    }

    pub fn text(&self, key: &str) -> String {
        String::from_utf8(self.get(key)).unwrap()
    }

    pub fn pass(&self, time: Ms) {
        self.now.set(self.now.get() + time);
    }
}

impl World for FakeWorld {
    fn get(&self, key: &str) -> Vec<u8> {
        self.values.borrow().get(key).cloned().unwrap_or_default()
    }

    fn set(&self, key: &str, value: &[u8]) {
        let value = str::from_utf8(value).unwrap();
        self.put(key, value);
        self.writes.borrow_mut().push(format!("{key}={value}"));
    }

    fn now(&self) -> Ms {
        self.now.get()
    }

    fn log(&self, line: &str) {
        self.logs.borrow_mut().push(line.into());
    }
}
