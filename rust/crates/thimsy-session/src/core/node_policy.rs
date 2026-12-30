// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The device-node policy (OA-27; nonroot_nano_plan.md 4.2, phase L1). The image runs no udev and no mdev daemon:
//! devtmpfs makes every node root:root 0600, which only root can open. A Nano that runs as user nano (uid 1000, in
//! groups video, render, input and audio) needs the DRM, render, input, sound and V4L2 nodes in those groups, and a
//! port's game (OA-45) /dev/uinput in group uinput. So the session reads busybox mdev.conf lines from
//! /etc/mdev.d/*.conf:
//!
//!   <regex> <user>:<group> <octal mode>
//!
//! and sets each matching node's owner and mode once before Nano starts and again on each add uevent of a subsystem in
//! [`NODE_SUBSYSTEMS`]. As in mdev, a regex with a '/' is matched against the node's path under /dev ("dri/card0"), one
//! without against its last component ("card0"); the whole name must match, and the first matching line, in file-name
//! order, wins. Only the three fields are read: a line with mdev's other forms (@maj,min, $ENV=, a leading '-', or a
//! command or '>'/'=' after the mode) is skipped with a note, as is an unknown user or group.
//!
//! Only character devices are ever touched. Block devices stay root-only (the eMMC's guard by permission, beside the
//! mount namespace of core/nano_jail.rs), and links are not followed. The walk covers /dev and one level of its
//! subdirectories (dri/, input/, snd/), never a mount below it (pts/, shm/).
//!
//! Nano runs as nano since L3 (W40-D14c), so these groups are how it opens the GPU, input and sound nodes.

use std::fs::{self, Metadata, Permissions};
use std::io;
use std::os::unix::fs::{FileTypeExt, MetadataExt, PermissionsExt};

use thimsy_base::{atomic_file, path, show, sys};

use super::accounts::Accounts;
use crate::io::sys::Regex;
use crate::io::sysfs::Sysfs;

pub const NODE_RULES_DIR: &str = "/etc/mdev.d";

/// The subsystems whose add uevents the policy looks at (the session's uevent filter adds them). drm: card*, renderD*;
/// input: event*; sound: snd/*; video4linux and media: the V4L2 decoders (video.conf); misc: uinput, when its module is
/// loaded after the session starts.
pub const NODE_SUBSYSTEMS: [&str; 6] = ["drm", "input", "media", "misc", "sound", "video4linux"];

pub struct NodeRule {
    /// As written
    pub pattern: Vec<u8>,
    regex: Regex,
    pub user: Vec<u8>,
    pub group: Vec<u8>,
    pub mode: u32,
    /// "<file>:<line>", for the log
    pub at: String,
}

impl NodeRule {
    /// The pattern has a '/': it is of a path under /dev.
    pub fn is_whole_path(&self) -> bool {
        self.pattern.contains(&b'/')
    }
}

fn parse_mode(s: &[u8]) -> Option<u32> {
    let octal = (1..=4).contains(&s.len()) && s.iter().all(|c| matches!(c, b'0'..=b'7'));
    octal.then(|| s.iter().fold(0, |mode, c| mode * 8 + u32::from(c - b'0')))
}

/// One line's rule; None for a comment or an empty line, an error for one that is skipped.
fn parse_rule(line: &[u8], at: &str) -> Result<Option<NodeRule>, String> {
    // Fields are parted by white space of any kind.
    let fields: Vec<&[u8]> = line
        .split(|c| matches!(c, b' ' | b'\t'..=b'\r'))
        .filter(|f| !f.is_empty())
        .collect();
    let Some(lead) = fields.first().map(|f| f[0]).filter(|c| *c != b'#') else {
        return Ok(None);
    };
    if matches!(lead, b'@' | b'$' | b'-') {
        let lead = char::from(lead);
        return Err(format!("mdev's {lead} form is not read: skipped"));
    }
    let [pattern, owner, mode] = fields[..] else {
        return Err(
            "not \"<regex> <user>:<group> <mode>\" (commands and >/= paths are not read): skipped"
                .into(),
        );
    };
    let names: Vec<&[u8]> = owner.split(|c| *c == b':').collect();
    let [user @ [_, ..], group @ [_, ..]] = names[..] else {
        let owner = show(owner);
        return Err(format!("owner \"{owner}\" is not <user>:<group>: skipped"));
    };
    let mode =
        parse_mode(mode).ok_or_else(|| format!("mode \"{}\" is not octal: skipped", show(mode)))?;
    if mode & 0o6000 != 0 {
        return Err("a setuid or setgid mode on a node: skipped".into());
    }
    let regex = Regex::new(pattern).ok_or_else(|| {
        let pattern = show(pattern);
        format!("\"{pattern}\" is not a regular expression: skipped")
    })?;
    Ok(Some(NodeRule {
        pattern: pattern.to_vec(),
        regex,
        user: user.to_vec(),
        group: group.to_vec(),
        mode,
        at: at.to_owned(),
    }))
}

/// One file's lines. `source` names the file in the notes, which say what was skipped.
pub fn parse_node_rules(text: &[u8], source: &str, notes: &mut Vec<String>) -> Vec<NodeRule> {
    let mut rules = Vec::new();
    for (line, n) in text.split(|c| *c == b'\n').zip(1..) {
        let at = format!("{source}:{n}");
        match parse_rule(line, &at) {
            Ok(rule) => rules.extend(rule),
            Err(why) => notes.push(format!("{at}: {why}")),
        }
    }
    rules
}

/// The names in a folder, sorted; none when it cannot be read.
fn sorted_names(dir: &[u8]) -> Vec<Vec<u8>> {
    Sysfs::new(dir).list("")
}

/// Every `<dir>/*.conf`, in name order. A missing folder gives no rules.
pub fn load_node_rules(dir: &[u8], notes: &mut Vec<String>) -> Vec<NodeRule> {
    let mut rules = Vec::new();
    for name in sorted_names(dir) {
        if name.len() <= 5 || !name.ends_with(b".conf") {
            continue;
        }
        let file = [dir, b"/", &name].concat();
        match atomic_file::read(&file) {
            Ok(text) => rules.extend(parse_node_rules(&text, &show(&name), notes)),
            Err(_) => notes.push(format!("{}: not readable", show(&file))),
        }
    }
    rules
}

/// Who a node, a file or a folder belongs to, and its mode.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Owner {
    pub uid: u32,
    pub gid: u32,
    pub mode: u32,
}

/// What the first rule that matches `name` (a path under /dev, "dri/card0") says of it, resolved against the accounts.
/// None when no rule matches, an error when the matching rule's user or group is unknown.
pub fn plan_node(
    rules: &[NodeRule],
    name: &[u8],
    accounts: &Accounts,
) -> Result<Option<Owner>, String> {
    let last = name.rsplit(|c| *c == b'/').next().unwrap_or_default();
    let matching = |r: &&NodeRule| {
        r.regex
            .is_match(if r.is_whole_path() { name } else { last })
    };
    let Some(rule) = rules.iter().find(matching) else {
        return Ok(None);
    };
    let unknown =
        |what: &str, who: &[u8]| format!("{}: no {what} {} for {}", rule.at, show(who), show(name));
    Ok(Some(Owner {
        uid: accounts
            .uid(&rule.user)
            .ok_or_else(|| unknown("user", &rule.user))?,
        gid: accounts
            .gid(&rule.group)
            .ok_or_else(|| unknown("group", &rule.group))?,
        mode: rule.mode,
    }))
}

/// What a path is allowed to be for [`set_owner`]; anything else there is left alone, a link too.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    /// A node under /dev
    CharDevice,
    /// A regular file: sysfs attributes (the backlight's brightness, group nano 0664)
    File,
    /// /run/thimsy (root:nano 1775), the store's run dir (root:nano 2770)
    Folder,
    Other,
}

impl From<&Metadata> for Kind {
    fn from(about: &Metadata) -> Self {
        let kind = about.file_type();
        if kind.is_char_device() {
            Self::CharDevice
        } else if kind.is_file() {
            Self::File
        } else if kind.is_dir() {
            Self::Folder
        } else {
            Self::Other
        }
    }
}

/// The system calls that [`set_owner`] makes, which a test can fake.
pub trait NodeOps {
    /// lstat
    fn about(&self, path: &[u8]) -> io::Result<(Kind, Owner)>;
    /// lchown
    fn chown(&self, path: &[u8], uid: u32, gid: u32) -> io::Result<()>;
    fn chmod(&self, path: &[u8], mode: u32) -> io::Result<()>;
}

pub struct RealNodeOps;

impl NodeOps for RealNodeOps {
    fn about(&self, name: &[u8]) -> io::Result<(Kind, Owner)> {
        let about = fs::symlink_metadata(path(name))?;
        let owner = Owner {
            uid: about.uid(),
            gid: about.gid(),
            mode: about.mode() & 0o7777,
        };
        Ok((Kind::from(&about), owner))
    }

    fn chown(&self, name: &[u8], uid: u32, gid: u32) -> io::Result<()> {
        std::os::unix::fs::lchown(path(name), Some(uid), Some(gid))
    }

    fn chmod(&self, name: &[u8], mode: u32) -> io::Result<()> {
        fs::set_permissions(path(name), Permissions::from_mode(mode))
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NodeResult {
    Set,
    Unchanged,
    NotThere,
    /// Not of the kind asked for
    WrongKind,
}

/// Sets the owner and the mode of what is at the path when it is of that kind and they differ.
pub fn set_owner(
    ops: &dyn NodeOps,
    path: &[u8],
    kind: Kind,
    want: Owner,
) -> Result<NodeResult, String> {
    let Ok((there, now)) = ops.about(path) else {
        return Ok(NodeResult::NotThere);
    };
    if there != kind {
        return Ok(NodeResult::WrongKind);
    }
    let failed = |step: &str, e: &io::Error| {
        format!("{step} {}: {}", show(path), sys::strerror(sys::code(e)))
    };
    if (now.uid, now.gid) != (want.uid, want.gid) {
        ops.chown(path, want.uid, want.gid)
            .map_err(|e| failed("chown", &e))?;
    }
    if now.mode != want.mode {
        ops.chmod(path, want.mode)
            .map_err(|e| failed("chmod", &e))?;
    }
    Ok(if now == want {
        NodeResult::Unchanged
    } else {
        NodeResult::Set
    })
}

/// The names under the folder that the walk looks at: its entries and those of its subdirectories, one level down, as
/// paths relative to it ("dri/card0"), sorted. Links and the mounts below /dev are left out (pts, shm, mqueue,
/// hugepages).
pub fn list_dev_nodes(dev_dir: &[u8]) -> Vec<Vec<u8>> {
    let about = |name: &[u8]| {
        let about = fs::symlink_metadata(path(name)).ok()?;
        (!about.is_symlink()).then_some(about)
    };
    let Ok(top) = fs::symlink_metadata(path(dev_dir)) else {
        return Vec::new();
    };
    let mut nodes = Vec::new();
    for name in sorted_names(dev_dir) {
        let at = [dev_dir, b"/", &name].concat();
        match about(&at) {
            None => {}
            Some(folder) if folder.is_dir() => {
                if folder.dev() != top.dev() {
                    continue; // a mount below /dev (pts, shm ...)
                }
                let inside = sorted_names(&at).into_iter().filter(|inner| {
                    about(&[&at, &b"/"[..], inner].concat()).is_some_and(|a| !a.is_dir())
                });
                nodes.extend(inside.map(|inner| [&name, &b"/"[..], &inner].concat()));
            }
            Some(_) => nodes.push(name),
        }
    }
    nodes.sort();
    nodes
}
