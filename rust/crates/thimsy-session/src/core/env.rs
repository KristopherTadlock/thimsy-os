// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! NAME=VALUE entries for a program's environment.

/// A shell variable name: `[A-Za-z_][A-Za-z0-9_]*`.
pub fn is_env_name(name: &[u8]) -> bool {
    let word = |c: &u8| c.is_ascii_alphanumeric() || *c == b'_';
    name.first().is_some_and(|c| !c.is_ascii_digit()) && name.iter().all(word)
}

/// The entries, in the order their names were first set.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Env(Vec<(String, Vec<u8>)>);

impl Env {
    /// False (nothing changes) for a bad name, or a value with a NUL or a newline. A value that is there is replaced in
    /// place.
    pub fn set(&mut self, name: &str, value: impl AsRef<[u8]>) -> bool {
        let value = value.as_ref();
        if !is_env_name(name.as_bytes()) || value.iter().any(|c| matches!(c, 0 | b'\n')) {
            return false;
        }
        match self.0.iter_mut().find(|(n, _)| n == name) {
            Some((_, old)) => *old = value.to_vec(),
            None => self.0.push((name.to_owned(), value.to_vec())),
        }
        true
    }

    /// For list variables (LD_PRELOAD, PATH): the value after the present one, with a ':' between, or alone when the
    /// variable is unset or empty.
    pub fn append(&mut self, name: &str, value: impl AsRef<[u8]>) -> bool {
        let joined = match self.get(name) {
            b"" => value.as_ref().to_vec(),
            now => [now, b":", value.as_ref()].concat(),
        };
        self.set(name, joined)
    }

    /// The value before the present one, with a ':' between.
    pub fn prepend(&mut self, name: &str, value: impl AsRef<[u8]>) -> bool {
        let joined = match self.get(name) {
            b"" => value.as_ref().to_vec(),
            now => [value.as_ref(), b":", now].concat(),
        };
        self.set(name, joined)
    }

    pub fn unset(&mut self, name: &str) {
        self.0.retain(|(n, _)| n != name);
    }

    pub fn has(&self, name: &str) -> bool {
        self.0.iter().any(|(n, _)| n == name)
    }

    /// Empty when it is unset.
    pub fn get(&self, name: &str) -> &[u8] {
        let entry = self.0.iter().find(|(n, _)| n == name);
        entry.map_or(b"", |(_, value)| value)
    }

    /// A `NAME=VALUE` string (gpu.json's form, core/gpu_env.rs); false when it is none.
    pub fn set_entry(&mut self, entry: &[u8]) -> bool {
        let Some(equals) = entry.iter().position(|c| *c == b'=') else {
            return false;
        };
        std::str::from_utf8(&entry[..equals]).is_ok_and(|name| self.set(name, &entry[equals + 1..]))
    }

    pub fn iter(&self) -> impl Iterator<Item = (&str, &[u8])> {
        self.0.iter().map(|(name, value)| (&**name, &value[..]))
    }

    pub fn entries(&self) -> Vec<Vec<u8>> {
        let entry = |(name, value): &(String, Vec<u8>)| [name.as_bytes(), b"=", value].concat();
        self.0.iter().map(entry).collect()
    }

    pub fn len(&self) -> usize {
        self.0.len()
    }

    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }
}
