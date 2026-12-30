// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Programs that are files on the games drive (linux/docs/programs.md; DECISIONS.md CU-PROGRAMS): the system's list of
//! them, which of them a command needs, and what the last look at the drive found. Pure: io/program_files.rs looks at
//! the drive, io/program_mounts.rs mounts, modules/programs.rs decides when.
//!
//! A system without the list has every program in it, and nothing here applies.

use std::collections::{BTreeMap, BTreeSet};

use thimsy_base::{json, show};
use thimsy_swap::device_mapper::DmTarget;

pub const LIST_FILE: &str = "/usr/share/thimsy/programs.json";
pub const LOOK_FILE: &str = "/run/thimsy/programs.json";
/// On the games drive
pub const PROGRAMS_FOLDER: &str = "Linux/opt";

const RETROARCH: &str = "retroarch";
const HASH_IN_NAME: usize = 12;
const SUFFIX: &[u8] = b".img";
const PART_SUFFIX: &[u8] = b".part";
const BLOCK: u64 = 4096;
const SECTOR: u64 = 512;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Program,
    Core,
    Data,
}

/// What the list says of one, as far as the session needs it
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Program {
    pub id: String,
    pub kind: Kind,
    pub group: String,
    /// Under [`PROGRAMS_FOLDER`]
    pub folder: String,
    /// "<id>-<12 hex>.img"
    pub file: String,
    pub size: u64,
    pub data_blocks: u64,
    /// The hash tree's digest
    pub root: String,
    pub provides: Vec<Vec<u8>>,
    pub with: Vec<Vec<u8>>,
}

fn is_hex(text: &[u8], length: usize) -> bool {
    text.len() == length && text.iter().all(|c| matches!(c, b'0'..=b'9' | b'a'..=b'f'))
}

/// A name of lower-case letters, digits, "_" and "-", which neither of the two begins.
fn is_word(text: &[u8], most: usize) -> bool {
    let plain = |c: &u8| matches!(c, b'a'..=b'z' | b'0'..=b'9');
    text.first().is_some_and(plain)
        && text.len() <= most
        && text.iter().all(|c| plain(c) || matches!(c, b'_' | b'-'))
}

/// One such name, or two with a slash between them
fn is_folder(text: &[u8]) -> bool {
    text.splitn(2, |c| *c == b'/').all(|part| is_word(part, 64))
}

/// Whether a file name is one of the program's, of any version.
pub fn is_file_of(id: &str, name: &[u8]) -> bool {
    let hash = name
        .strip_prefix(id.as_bytes())
        .and_then(|rest| rest.strip_prefix(b"-"))
        .and_then(|rest| rest.strip_suffix(SUFFIX));
    hash.is_some_and(|hash| is_hex(hash, HASH_IN_NAME))
}

/// The same, or one half written.
pub fn is_file_or_part_of(id: &str, name: &[u8]) -> bool {
    is_file_of(id, name.strip_suffix(PART_SUFFIX).unwrap_or(name))
}

impl Program {
    /// An error says which entry it is and what of it is not as it has to be.
    fn read(entry: &json::Value) -> Result<Self, String> {
        let bytes = |key: &str| entry[key].as_bytes().unwrap_or_default();
        // A name that passed one of the checks is plain ASCII.
        let checked = |text: &[u8]| show(text).into_owned();
        let texts = |key: &str| {
            let texts = entry[key].elements().iter();
            texts.filter_map(|t| Some(t.as_bytes()?.to_vec())).collect()
        };
        let number = |key: &str| {
            let number = entry[key].as_int().and_then(|n| u64::try_from(n).ok());
            number.filter(|n| *n > 0)
        };
        let id = checked(bytes("id"));
        if !is_word(bytes("id"), 48) {
            return Err(format!("a bad or second id: {id}"));
        }
        let wrong = |what: &str| format!("{id}: its {what}");
        // The folder and the file name are opened as they stand here, and the rest goes to the kernel.
        let kind = match bytes("kind") {
            b"program" => Kind::Program,
            b"core" => Kind::Core,
            b"data" => Kind::Data,
            _ => return Err(wrong("kind")),
        };
        if !is_word(bytes("group"), 48) {
            return Err(wrong("group"));
        }
        if !is_folder(bytes("folder")) || !is_file_of(&id, bytes("file")) {
            return Err(wrong("file"));
        }
        // The hash tree comes after the data.
        let sizes = number("size").zip(number("data_blocks"));
        let (size, data_blocks) = sizes
            .filter(|(size, blocks)| size / BLOCK > *blocks)
            .ok_or_else(|| wrong("size"))?;
        if !is_hex(bytes("root"), 64) {
            return Err(wrong("root"));
        }
        Ok(Self {
            kind,
            group: checked(bytes("group")),
            folder: checked(bytes("folder")),
            file: checked(bytes("file")),
            size,
            data_blocks,
            root: checked(bytes("root")),
            provides: texts("provides"),
            with: texts("with"),
            id,
        })
    }

    /// Its file, from the drive on
    pub fn path(&self) -> String {
        format!("{PROGRAMS_FOLDER}/{}/{}", self.folder, self.file)
    }

    /// The checked device's table over the loop device `dev`.
    pub fn verity_target(&self, dev: &str) -> DmTarget {
        let (blocks, root) = (self.data_blocks, &self.root);
        DmTarget {
            start: 0,
            length: blocks * (BLOCK / SECTOR),
            kind: "verity".into(),
            params: format!("1 {dev} {dev} {BLOCK} {BLOCK} {blocks} {blocks} sha256 {root} -"),
        }
    }
}

/// The list, as a whole or not at all: an error for another format or an entry that is not as it has to be.
pub fn parse_list(text: &[u8]) -> Result<Vec<Program>, String> {
    let doc = json::parse(text, Default::default())?;
    if doc["format"].as_int() != Some(1) {
        return Err("its format is not 1".into());
    }
    let mut list: Vec<Program> = Vec::new();
    let mut ids = BTreeSet::new();
    for entry in doc["programs"].elements() {
        let id = entry["id"].as_bytes().unwrap_or_default();
        if !ids.insert(id) {
            return Err(format!("a bad or second id: {}", show(id)));
        }
        list.push(Program::read(entry)?);
    }
    if list.is_empty() {
        return Err("it names no program".into());
    }
    Ok(list)
}

pub fn by_id<'a>(list: &'a [Program], id: &str) -> Option<&'a Program> {
    list.iter().find(|p| p.id == id)
}

// ---- What a command needs -------------------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug)]
pub struct Need<'a> {
    pub program: &'a Program,
    /// The command names it; what comes along with it may be missing.
    pub required: bool,
}

fn add<'a>(needs: &mut Vec<Need<'a>>, program: &'a Program, required: bool) {
    if !needs.iter().any(|n| std::ptr::eq(n.program, program)) {
        needs.push(Need { program, required });
    }
}

/// The program, and what is named to come with it and is there
pub fn with_its_own<'a>(
    list: &'a [Program],
    program: &'a Program,
    there: impl Fn(&str) -> bool,
) -> Vec<Need<'a>> {
    let mut needs = vec![Need {
        program,
        required: true,
    }];
    add_its_own(&mut needs, list, program, there);
    needs
}

fn add_its_own<'a>(
    needs: &mut Vec<Need<'a>>,
    list: &'a [Program],
    program: &Program,
    there: impl Fn(&str) -> bool,
) {
    let named = |id: &Vec<u8>| list.iter().find(|p| p.id.as_bytes() == id);
    for more in program.with.iter().filter_map(named) {
        if there(&more.id) {
            add(needs, more, false);
        }
    }
}

/// The programs whose `provides` has a word of the command, what comes with them, all cores that are there when
/// RetroArch starts without one, and the shared data that is there: a launch does not see what the session has mounted
/// below /usr. Empty: the command is in the system.
pub fn needed<'a>(
    list: &'a [Program],
    argv: &[Vec<u8>],
    there: impl Fn(&str) -> bool,
) -> Vec<Need<'a>> {
    let mut needs = Vec::new();
    for word in argv {
        for program in list.iter().filter(|p| p.provides.contains(word)) {
            add(&mut needs, program, true);
        }
    }
    if needs.is_empty() {
        return needs;
    }
    let named: Vec<_> = needs.iter().map(|n| n.program).collect();
    for program in &named {
        add_its_own(&mut needs, list, program, &there);
    }
    let retroarch_alone =
        named.iter().any(|p| p.id == RETROARCH) && !named.iter().any(|p| p.kind == Kind::Core);
    for program in list {
        let wanted = match program.kind {
            Kind::Data => true,
            Kind::Core => retroarch_alone,
            Kind::Program => false,
        };
        if wanted && there(&program.id) {
            add(&mut needs, program, false);
        }
    }
    needs
}

// ---- The last look at the drive -------------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum DriveState {
    Preparing,
    #[default]
    NoDrive,
    None,
    Ready,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FileState {
    Ok,
    Missing,
    /// Of another version
    Other,
    Damaged,
}

/// By the programs' ids
pub type FileStates = BTreeMap<String, FileState>;

impl DriveState {
    /// None or Ready, by its programs.
    pub fn of(programs: &FileStates) -> Self {
        let mut states = programs.values();
        match states.any(|s| matches!(s, FileState::Ok | FileState::Damaged)) {
            true => Self::Ready,
            false => Self::None,
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::Preparing => "preparing",
            Self::NoDrive => "nodrive",
            Self::None => "none",
            Self::Ready => "ready",
        }
    }
}

impl FileState {
    pub fn name(self) -> &'static str {
        match self {
            Self::Ok => "ok",
            Self::Missing => "missing",
            Self::Other => "other",
            Self::Damaged => "damaged",
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Look {
    pub state: DriveState,
    /// "/storage/<id>", empty without one
    pub drive: Vec<u8>,
    /// Every listed one, once the drive is there
    pub programs: FileStates,
}

impl Look {
    pub fn is_ok(&self, id: &str) -> bool {
        self.programs.get(id) == Some(&FileState::Ok)
    }

    /// [`LOOK_FILE`]'s text.
    pub fn json(&self) -> Vec<u8> {
        let mut doc = json::Value::Object(Vec::new());
        doc.set("format", 1);
        doc.set("state", self.state.name());
        doc.set("drive", &self.drive[..]);
        let mut programs = json::Value::Object(Vec::new());
        if self.state == DriveState::Ready {
            for (id, state) in &self.programs {
                programs.set(id, state.name());
            }
        }
        doc.set("programs", programs);
        let mut text = json::write(&doc, Default::default());
        text.push(b'\n');
        text
    }

    /// Why the first required one that is not there cannot run; None when all are there.
    pub fn trouble_of(&self, needs: &[Need]) -> Option<String> {
        needs.iter().filter(|n| n.required).find_map(|need| {
            let id = &need.program.id;
            if matches!(self.state, DriveState::Preparing | DriveState::NoDrive) {
                return Some(trouble(self.state.name(), id));
            }
            let state = self.programs.get(id).copied();
            let state = state.unwrap_or(FileState::Missing);
            (state != FileState::Ok).then(|| trouble(state.name(), id))
        })
    }
}

/// The boot card's games drive
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub enum GamesDrive {
    #[default]
    Away,
    /// It is there, and comes once its check is over.
    Checking,
    Mounted {
        id: Vec<u8>,
        path: Vec<u8>,
        writable: bool,
    },
}

impl GamesDrive {
    /// From volumes.json's text
    pub fn in_volumes(text: &[u8]) -> Self {
        let doc = json::parse(text, Default::default()).unwrap_or(json::Value::Null);
        let mut drive = Self::Away;
        for volume in doc["volumes"].elements() {
            if !volume["boot_disk"].as_bool(false) {
                continue;
            }
            let bytes = |key: &str| volume[key].as_bytes().unwrap_or_default();
            match bytes("state") {
                b"mounted" if bytes("path").starts_with(b"/") => {
                    return Self::Mounted {
                        id: bytes("id").to_vec(),
                        path: bytes("path").to_vec(),
                        writable: !volume["read_only"].as_bool(false),
                    };
                }
                b"checking" => drive = Self::Checking,
                _ => {}
            }
        }
        drive
    }
}

// ---- Why a program cannot run ---------------------------------------------------------------------------------------

const TROUBLE: &str = "program:";

/// "program:<why>:<id>", in a request's answer and in the notice launch_failed.
pub fn trouble(why: &str, id: &str) -> String {
    format!("{TROUBLE}{why}:{id}")
}

pub fn is_trouble(text: &[u8]) -> bool {
    text.starts_with(TROUBLE.as_bytes())
}
