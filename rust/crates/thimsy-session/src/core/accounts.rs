// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Users and groups: /etc/passwd and /etc/group, read without the C library's NSS (the root's files are Buildroot's
//! makeusers output, linux/board/common/users.table), and who a process that the session starts becomes. The launcher
//! uses the groups for a game's supplementary groups (modules/launch.rs), the node policy for its owners
//! (core/node_policy.rs). The ids are in thimsy_base::users.

use std::collections::BTreeMap;

use thimsy_base::{atomic_file, users};

use super::bytes::whole_number;

/// The user Nano runs as (OA-27, users.table), and its group.
pub const NANO: &str = "nano";
/// The group that Nano, the games and the apps share.
pub const LIBRARY: &str = "library";

const PASSWD_FILE: &[u8] = b"/etc/passwd";
const GROUP_FILE: &[u8] = b"/etc/group";

/// Names and their ids.
pub type Ids = BTreeMap<Vec<u8>, u32>;

fn parse_id(s: &[u8]) -> Option<u32> {
    u32::try_from(whole_number(s, 9)?).ok()
}

/// `name:x:<id>:...` as name -> id, which is the third field of both files. Comments, short lines and ids that are no
/// number are skipped; of two lines for a name the first counts.
pub fn parse_ids(text: &[u8]) -> Ids {
    let mut ids = Ids::new();
    for line in text.split(|c| *c == b'\n') {
        let mut fields = line.splitn(4, |c| *c == b':');
        let (Some(name), Some(_), Some(id), Some(_)) =
            (fields.next(), fields.next(), fields.next(), fields.next())
        else {
            continue;
        };
        if name.is_empty() || name[0] == b'#' {
            continue;
        }
        if let Some(id) = parse_id(id) {
            ids.entry(name.to_vec()).or_insert(id);
        }
    }
    ids
}

/// Both files of a root, read once.
#[derive(Clone, Debug, Default)]
pub struct Accounts {
    pub users: Ids,
    pub groups: Ids,
}

impl Accounts {
    /// Reads `<root>/etc/passwd` and `<root>/etc/group`. A missing file leaves its map empty: numbers still resolve.
    pub fn read(root: &[u8]) -> Self {
        let ids = |file| parse_ids(&atomic_file::read(&[root, file].concat()).unwrap_or_default());
        Self {
            users: ids(PASSWD_FILE),
            groups: ids(GROUP_FILE),
        }
    }

    /// A user by name or by number ("0", "1000").
    pub fn uid(&self, name_or_id: &[u8]) -> Option<u32> {
        parse_id(name_or_id).or_else(|| self.users.get(name_or_id).copied())
    }

    /// A group, the same way.
    pub fn gid(&self, name_or_id: &[u8]) -> Option<u32> {
        parse_id(name_or_id).or_else(|| self.groups.get(name_or_id).copied())
    }
}

// ---- Who a process the session starts becomes (OA-27, nonroot_nano_plan.md 4.2; W40-D14c) ------

/// Rlimits in place of capabilities. None: left as inherited.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct UserLimits {
    /// RLIMIT_RTPRIO: SCHED_FIFO up to this priority
    pub rtprio: Option<u64>,
    /// RLIMIT_NICE: nice down to 20 - nice
    pub nice: Option<u64>,
    /// RLIMIT_MEMLOCK: how many bytes mlockall may lock
    pub memlock: Option<u64>,
    /// RLIMIT_CORE: how many bytes of it a crash may leave in a file
    pub core: Option<u64>,
}

/// RLIM_INFINITY
pub const NO_LIMIT: u64 = u64::MAX;

/// Nano's (and its scraper's): SCHED_FIFO 80 for the render thread, nice -20, and no limit on locked memory.
/// gammaos-nano.rc gives Nano "rlimit memlock" 512 MiB on nano-144, but beside CAP_IPC_LOCK, which makes the kernel
/// skip the limit; uid 1000 here has no capability, so the figure itself would bind. Nano's mlockall(MCL_CURRENT |
/// MCL_FUTURE) (NanoMenu.cpp; the overlay and the rescue screen call it too) is refused with ENOMEM when the process's
/// whole address space, not what it has touched, is over the limit (threads' stacks, the GPU driver's and the fonts'
/// mappings count in full), and Nano then only logs it and runs unpinned; had it passed, every later mapping over the
/// limit would fail instead. No limit is what the capability gave Nano on Android.
pub const NANO_LIMITS: UserLimits = UserLimits {
    rtprio: Some(80),
    nice: Some(40),
    memlock: Some(NO_LIMIT),
    core: None,
};

/// What the launcher's stage may do as nano besides its SCHED_FIFO ([`STAGE_RTPRIO`], set by the launch itself): nice
/// and mlockall as Nano has them, for the overlay (setpriority, mlockall) and the rescue screen (mlockall) it starts.
/// The game gets neither.
pub const STAGE_LIMITS: UserLimits = UserLimits {
    rtprio: None,
    ..NANO_LIMITS
};
/// The overlay's SCHED_FIFO 2 (overlay.md 4.1, decision 12).
pub const STAGE_RTPRIO: u64 = 2;

/// A crash of Nano kept whole (CU-NANO-HEAP): a damaged heap shows only in the memory itself, not in the registers the
/// kernel logs. Development images only: their S00devlog sets core_pattern to this, in a folder of nano's on the data
/// partition. %E is the program's path: what Nano starts itself (the PDF helper, a hook) inherits the limit, and a
/// crash of it must not replace Nano's file.
pub const NANO_CORE_PATTERN: &str = "/storage/.nano-core/core.%E";
pub const NANO_CORE_DIR: &str = "/storage/.nano-core";
/// The heaps come first in it, the libraries last.
pub const NANO_CORE_BYTES: u64 = 512 << 20;
/// For settings and logs: the partition has 128 MiB.
const NANO_CORE_KEEPS: u64 = 32 << 20;
/// A smaller one is of no use.
const NANO_CORE_LEAST: u64 = 16 << 20;

/// What the kernel's core_pattern allows Nano's RLIMIT_CORE to be: where it is [`NANO_CORE_PATTERN`],
/// [`NANO_CORE_BYTES`], or half of `room` (what /storage can give, the core that will be replaced included) without
/// what the settings and logs need; else, and with too little room for a useful one, None (as inherited, which is
/// none). Half, as the limit is each program's: a helper's core and Nano's fit together. A helper's goes at Nano's next
/// start (io/privileges.rs drop_other_cores).
pub fn nano_core_bytes(core_pattern: &[u8], room: u64) -> Option<u64> {
    let end = core_pattern
        .iter()
        .rposition(|c| *c != b'\n')
        .map_or(0, |last| last + 1);
    let each = room.saturating_sub(NANO_CORE_KEEPS) / 2;
    let kept = &core_pattern[..end] == NANO_CORE_PATTERN.as_bytes() && each >= NANO_CORE_LEAST;
    kept.then_some(each.min(NANO_CORE_BYTES))
}

/// The name in [`NANO_CORE_DIR`] that the kernel gives the core of a program at this path.
pub fn nano_core_name(program: &[u8]) -> Vec<u8> {
    let mut name = [b"core.", program].concat();
    for c in name.iter_mut().filter(|c| **c == b'/') {
        *c = b'!';
    }
    name
}

/// The supplementary groups of Nano's user: the GPU (video, render), input, sound and the library group. Never uinput
/// (padd owns /dev/uinput's pads).
pub const NANO_GROUPS: [&str; 5] = ["video", "render", "input", "audio", LIBRARY];

/// The same for a game or an app of this kind ([`launch_identity`]): Nano's, with uinput for a port only (OA-45), and
/// never group nano.
pub fn launch_groups(kind: &[u8]) -> Vec<&'static str> {
    let mut groups = NANO_GROUPS.to_vec();
    if kind == b"port" {
        groups.push("uinput");
    }
    groups
}

/// A user, its groups and its limits.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct UserCreds {
    pub uid: u32,
    pub gid: u32,
    pub groups: Vec<u32>,
    pub limits: UserLimits,
}

/// Those of a user, and the groups that /etc/group lacks: the caller logs them, and the process starts without them.
pub type CredsAndMissing = (UserCreds, Vec<String>);

fn creds_of(
    accounts: &Accounts,
    (uid, gid): (u32, u32),
    names: &[&str],
    limits: UserLimits,
) -> CredsAndMissing {
    let (mut groups, mut missing) = (Vec::new(), Vec::new());
    for name in names {
        match accounts.groups.get(name.as_bytes()) {
            None => missing.push((*name).to_owned()),
            Some(id) if *id == gid || groups.contains(id) => {}
            Some(id) => groups.push(*id),
        }
    }
    groups.push(gid); // its own group too, as login(1) would give it
    let creds = UserCreds {
        uid,
        gid,
        groups,
        limits,
    };
    (creds, missing)
}

/// Nano's user with the named groups.
pub fn nano_creds(accounts: &Accounts, groups: &[&str], limits: UserLimits) -> CredsAndMissing {
    creds_of(accounts, (users::UID_NANO, users::GID_NANO), groups, limits)
}

/// Which user and group a launch of this kind runs as (ROOT-ORDERS-1): "retroarch", "standalone" and "port" are games,
/// "app" is an app. None for any other kind: such a launch is refused, never started as Nano.
pub fn launch_identity(kind: &[u8]) -> Option<(u32, u32)> {
    match kind {
        b"retroarch" | b"standalone" | b"port" => Some((users::UID_GAME, users::GID_GAME)),
        b"app" => Some((users::UID_APP, users::GID_APP)),
        _ => None,
    }
}

/// That user with its groups and no limits of its own (the launch sets them). None for an unknown kind.
pub fn launch_creds(accounts: &Accounts, kind: &[u8]) -> Option<CredsAndMissing> {
    let who = launch_identity(kind)?;
    let groups = launch_groups(kind);
    let (mut creds, missing) = creds_of(accounts, who, &groups, UserLimits::default());
    // Never the group that may write the store, or root's, whatever /etc/group says a name is.
    creds.groups.retain(|id| *id != users::GID_NANO && *id != 0);
    Some((creds, missing))
}
