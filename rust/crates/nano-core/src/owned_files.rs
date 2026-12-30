// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What Nano wrote into emulators' settings on its own (nano/NanoOwnedFiles.h, which has the file's form): the one-time
//! changes it made, and the files that it wrote whole.
//!
//! A sidecar that is there and cannot be read is never replaced, so that one bad read cannot lose what it holds.

use std::collections::BTreeMap;
use std::fs::File;
use std::io::{self, ErrorKind, Write};

use nano_sys::dir::{self, O_CREAT, O_EXCL, O_NOFOLLOW, O_NONBLOCK, O_RDONLY, O_WRONLY};

use crate::files::read_whole;
use crate::json::{self, Value};
use crate::sha256;

/// The largest sidecar that is read, and so that is written.
const MAX_SIDECAR: usize = 1 << 20;
/// A sidecar with as many files' records takes no new ones.
const MAX_FILES: usize = 4096;
const HEX_DIGITS: usize = 64;

/// The sidecar, an empty object where there is none yet; None when it is there and cannot be used: a link, no file, too
/// large, or no JSON object.
fn load(path: &[u8]) -> Option<Value> {
    // Without waiting, a FIFO answers at once.
    let file = match dir::open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK, 0) {
        Ok(file) => File::from(file),
        Err(e) if e.kind() == ErrorKind::NotFound => return Some(Value::object()),
        Err(_) => return None,
    };
    let metadata = file.metadata().ok()?;
    if !metadata.is_file() || metadata.len() > MAX_SIDECAR as u64 {
        return None;
    }
    let text = read_whole(&file, metadata.len())?;
    json::parse(&text, usize::MAX).filter(Value::is_object)
}

fn save(path: &[u8], sidecar: &Value) -> bool {
    let mut text = json::serialize(sidecar, true);
    text.push(b'\n');
    text.len() <= MAX_SIDECAR && replace(path, &text).is_ok()
}

fn replace(path: &[u8], text: &[u8]) -> io::Result<()> {
    let temp = [path, b".nanotmp"].concat();
    let _ = std::fs::remove_file(crate::path(&temp));
    let flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
    let mut file = File::from(dir::open(&temp, flags, 0o600)?);
    let written = file.write_all(text).and_then(|()| file.sync_all());
    let done = written
        .and(dir::close_checked(file))
        .and_then(|()| std::fs::rename(crate::path(&temp), crate::path(path)));
    if done.is_err() {
        let _ = std::fs::remove_file(crate::path(&temp));
    }
    done
}

/// The recorded migrations; Err when they cannot be read, None when there are none.
fn migrations(sidecar: &Value) -> Result<Option<&Value>, ()> {
    match sidecar.find("migrations") {
        Some(found) if !found.is_object() => Err(()),
        found => Ok(found),
    }
}

/// Whether the migration `id` is recorded; None when that cannot be told.
pub fn migration_done(path: &[u8], id: &[u8]) -> Option<bool> {
    let sidecar = load(path)?;
    let migrations = migrations(&sidecar).ok()?;
    Some(migrations.is_some_and(|m| m.find(id).is_some()))
}

/// Records the migration `id` with the files it changed, and drops the records in `superseded`.
pub fn record_migration(path: &[u8], id: &[u8], files: &[&[u8]], superseded: &[&[u8]]) -> bool {
    let Some(mut sidecar) = load(path) else {
        return false;
    };
    if migrations(&sidecar).is_err() {
        return false;
    }
    *sidecar.set("version") = Value::Number(1.0);
    let migrations = sidecar.set("migrations");
    if let Value::Object(records) = migrations {
        records.retain(|(id, _)| !superseded.contains(&id.as_slice()));
    }
    let mut record = Value::object();
    *record.set("files") = strings(files);
    *migrations.set(id) = record;
    save(path, &sidecar)
}

fn strings(all: &[impl AsRef<[u8]>]) -> Value {
    Value::Array(all.iter().map(Value::string).collect())
}

/// A one-time change, and the files that it changed.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct MigrationRecord {
    pub id: Vec<u8>,
    pub files: Vec<Vec<u8>>,
}
crate::wire_struct!(MigrationRecord { id, files });

/// Each migration whose id begins with `prefix`. None when that cannot be told, for one of them too.
pub fn migration_records(path: &[u8], prefix: &[u8]) -> Option<Vec<MigrationRecord>> {
    let sidecar = load(path)?;
    let records = migrations(&sidecar).ok()?.map_or(&[][..], Value::members);
    let file = |file: &Value| match file {
        Value::String(path) => Some(path.clone()),
        _ => None,
    };
    let one = |(id, record): &(Vec<u8>, Value)| match record.find("files") {
        Some(Value::Array(files)) => Some(MigrationRecord {
            id: id.clone(),
            files: files.iter().map(file).collect::<Option<_>>()?,
        }),
        _ => None,
    };
    let ours = records.iter().filter(|(id, _)| id.starts_with(prefix));
    ours.map(one).collect()
}

/// A file that Nano wrote whole.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct FileRecord {
    /// Its path, as the emulator's settings have it.
    pub file: Vec<u8>,
    /// What wrote it.
    pub owner: Vec<u8>,
    /// The settings that it has, and the value of each as it was written.
    pub keys: Vec<Vec<u8>>,
    pub values: BTreeMap<Vec<u8>, Vec<u8>>,
    /// Of the whole text, in lower-case hex.
    pub sha256: Vec<u8>,
}
crate::wire_struct!(FileRecord {
    file,
    owner,
    keys,
    values,
    sha256
});

impl FileRecord {
    /// None: it is no record. What is no string in one is left out.
    fn read(file: &[u8], record: &Value) -> Option<Self> {
        let text = |value: &Value| match value {
            Value::String(text) => Some(text.clone()),
            _ => None,
        };
        let list = |key: &str| record.find(key).map_or(&[][..], Value::elements);
        let members = |key: &str| record.find(key).map_or(&[][..], Value::members);
        let sha256 = record.get_str("sha256", b"").to_vec();
        (sha256.len() == HEX_DIGITS).then(|| Self {
            file: file.to_vec(),
            owner: record.get_str("owner", b"").to_vec(),
            keys: list("keys").iter().filter_map(text).collect(),
            values: members("values")
                .iter()
                .filter_map(|(key, value)| Some((key.clone(), text(value)?)))
                .collect(),
            sha256,
        })
    }

    fn to_json(&self) -> Value {
        let mut record = Value::object();
        *record.set("owner") = Value::string(&self.owner);
        *record.set("keys") = strings(&self.keys);
        if !self.values.is_empty() {
            let values = self.values.iter();
            let values = values.map(|(key, value)| (key.clone(), Value::string(value)));
            *record.set("values") = Value::Object(values.collect());
        }
        *record.set("sha256") = Value::string(&self.sha256);
        record
    }
}

pub fn file_record(path: &[u8], file: &[u8]) -> Option<FileRecord> {
    let sidecar = load(path)?;
    FileRecord::read(file, sidecar.find("files")?.find(file)?)
}

/// Every record, or those of `owner` where it is not empty, sorted by file.
pub fn file_records(path: &[u8], owner: &[u8]) -> Vec<FileRecord> {
    let sidecar = load(path).unwrap_or_default();
    let files = sidecar.find("files").map_or(&[][..], Value::members);
    let mut records: Vec<FileRecord> = files
        .iter()
        .filter_map(|(file, record)| FileRecord::read(file, record))
        .filter(|record| owner.is_empty() || record.owner == owner)
        .collect();
    records.sort_by(|a, b| a.file.cmp(&b.file));
    records
}

/// Adds or replaces these records in one write: all of them, or none.
pub fn record_files(path: &[u8], records: &[FileRecord]) -> bool {
    let is_whole = |r: &FileRecord| !r.file.is_empty() && r.sha256.len() == HEX_DIGITS;
    if !records.iter().all(is_whole) {
        return false;
    }
    if records.is_empty() {
        return true;
    }
    let Some(mut sidecar) = load(path) else {
        return false;
    };
    *sidecar.set("version") = Value::Number(1.0);
    let files = sidecar.set("files");
    if !files.is_object() {
        *files = Value::object();
    }
    for record in records {
        if files.members().len() >= MAX_FILES && files.find(&record.file).is_none() {
            return false;
        }
        *files.set(&record.file) = record.to_json();
    }
    save(path, &sidecar)
}

/// Drops the record for `file`. True where there is none.
pub fn forget_file(path: &[u8], file: &[u8]) -> bool {
    let Some(mut sidecar) = load(path) else {
        return false;
    };
    let Value::Object(members) = &mut sidecar else {
        return true;
    };
    // The last member of that name, where a file has it twice.
    let files = members.iter_mut().rev().find(|(key, _)| key == b"files");
    let Some((_, Value::Object(records))) = files else {
        return true;
    };
    let before = records.len();
    records.retain(|(name, _)| name != file);
    records.len() == before || save(path, &sidecar)
}

/// Whether `text` is what Nano wrote to `file`.
pub fn owns_text(path: &[u8], file: &[u8], text: &[u8]) -> bool {
    file_record(path, file).is_some_and(|record| record.sha256 == sha256::hex(text))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testing::Folder;

    fn record(file: &str) -> FileRecord {
        FileRecord {
            file: file.into(),
            owner: b"us".to_vec(),
            keys: vec![b"k".to_vec()],
            values: BTreeMap::from([(b"k".to_vec(), b"v".to_vec())]),
            sha256: sha256::hex(b"text"),
        }
    }

    #[test]
    fn records_are_kept_beside_members_that_are_not_known() {
        let folder = Folder::new();
        let path = folder.at("owned.json");
        folder.write("owned.json", b"{\"new\": [1], \"files\": 3}");
        assert!(record_files(&path, &[record("/b"), record("/a")]));
        assert!(record_migration(&path, b"m1", &[b"/x"], &[]));
        assert!(record_migration(&path, b"m2", &[], &[b"m1", b"none"]));
        assert_eq!(file_records(&path, b""), [record("/a"), record("/b")]);
        assert!(file_records(&path, b"them").is_empty());
        assert!(owns_text(&path, b"/a", b"text") && !owns_text(&path, b"/a", b"other"));
        assert_eq!(migration_done(&path, b"m1"), Some(false));
        let m2 = MigrationRecord {
            id: b"m2".to_vec(),
            files: vec![],
        };
        assert_eq!(migration_records(&path, b"m").unwrap(), [m2]);
        assert!(forget_file(&path, b"/a") && forget_file(&path, b"/a"));
        assert_eq!(file_record(&path, b"/a"), None);
        assert!(folder.read("owned.json").starts_with(b"{\n  \"new\": ["));
        assert_eq!(folder.names(), ["owned.json"]);
    }

    #[test]
    fn a_sidecar_that_cannot_be_read_is_never_replaced() {
        let folder = Folder::new();
        let path = folder.at("owned.json");
        for bad in [&b"{\"files\": "[..], b"[]", b"", &[b' '; MAX_SIDECAR + 1]] {
            folder.write("owned.json", bad);
            assert!(!record_files(&path, &[record("/a")]));
            assert!(!record_migration(&path, b"m", &[], &[]));
            assert!(!forget_file(&path, b"/a"));
            assert_eq!(migration_done(&path, b"m"), None);
            assert_eq!(migration_records(&path, b""), None);
            assert_eq!(folder.read("owned.json"), bad);
        }
        folder.write("owned.json", b"{\"migrations\": {\"m\": {\"files\": [1]}}}");
        assert_eq!(migration_records(&path, b""), None);
        assert_eq!(migration_records(&path, b"x"), Some(vec![]));
        folder.write("owned.json", b"{\"migrations\": 1}");
        assert_eq!(migration_done(&path, b"m"), None);
        assert!(!record_migration(&path, b"m", &[], &[]));
    }

    #[test]
    fn it_does_not_grow_past_what_is_read() {
        let folder = Folder::new();
        let path = folder.at("owned.json");
        let mut large = record("/a");
        large.owner = vec![b'x'; MAX_SIDECAR];
        assert!(!record_files(&path, &[large]));
        let many: Vec<_> = (0..=MAX_FILES).map(|i| record(&format!("/{i}"))).collect();
        assert!(record_files(&path, &many[..MAX_FILES]));
        assert!(!record_files(&path, &many[MAX_FILES..]));
        assert!(record_files(&path, &many[..1]));
        assert_eq!(folder.names(), ["owned.json"]);
    }
}
