// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Who Nano and its helpers become (OA-27's switch, W40-D14c): the shared credentials (core/accounts.rs) and, when the
//! test runs as root, the drop itself in a forked child.

use std::os::fd::AsRawFd;
use std::os::unix::fs::{MetadataExt, symlink};
use std::rc::Rc;

use thimsy_base::path;
use thimsy_base::process::{Status, exit_now};
use thimsy_base::sys::{EPERM, copy_to, effective_ids, strerror};

use crate::core::accounts::*;
use crate::io::privileges::*;
use crate::io::proc::{SpawnSpec, Waited, spawn, wait_child};
use crate::io::sys;
use crate::testing::{TempDir, text};

fn accounts() -> Accounts {
    Accounts {
        users: parse_ids(
            b"root:x:0:0:root:/root:/bin/sh\nnano:x:1000:1000::/:/bin/false\n\
              game:x:1001:1001::/:/bin/false\napp:x:1002:1002::/:/bin/false\n",
        ),
        groups: parse_ids(
            b"root:x:0:\nvideo:x:44:nano\nrender:x:105:nano\ninput:x:104:nano\n\
              audio:x:29:nano\nuinput:x:990:\nnano:x:1000:\n\
              game:x:1001:\napp:x:1002:\nlibrary:x:1003:\n",
        ),
    }
}

fn is_root() -> bool {
    effective_ids().0 == 0
}

/// Runs a check in a forked child, whose error is the child's. The child never execs.
#[track_caller]
fn in_child(check: impl Fn() -> Result<(), String> + 'static) -> Result<(), String> {
    let t = TempDir::new();
    let spec = SpawnSpec {
        log_file: t.at("/log"),
        pre_exec: Some(Rc::new(move || {
            check()?;
            exit_now(0)
        })),
        ..SpawnSpec::new(["the check"])
    };
    let pid = spawn(&spec).expect("a child");
    match wait_child(pid, 20_000) {
        Waited::Ended(Status::Exited(0)) => Ok(()),
        end => Err(format!("{end:?}: {}", text(t.read("/log")))),
    }
}

/// An error with this text when the condition does not hold.
fn need(holds: bool, what: &str) -> Result<(), String> {
    if holds { Ok(()) } else { Err(what.to_owned()) }
}

/// A line of /proc/self/status, its words after the name.
fn status(name: &str) -> Vec<String> {
    let status = std::fs::read_to_string("/proc/self/status").unwrap_or_default();
    let line = status.lines().find_map(|line| line.strip_prefix(name));
    let words = line.unwrap_or_default().split_whitespace().skip(1);
    words.map(str::to_owned).collect()
}

/// The groups, sorted.
fn groups() -> Vec<u32> {
    let mut groups: Vec<u32> = status("Groups")
        .iter()
        .filter_map(|g| g.parse().ok())
        .collect();
    groups.sort_unstable();
    groups
}

/// A soft and a hard limit, as /proc/self/limits names it.
fn limit(name: &str) -> (String, String) {
    let limits = std::fs::read_to_string("/proc/self/limits").unwrap_or_default();
    let line = limits.lines().find_map(|line| line.strip_prefix(name));
    let mut words = line
        .unwrap_or_default()
        .split_whitespace()
        .map(str::to_owned);
    let mut next = || words.next().unwrap_or_default();
    (next(), next())
}

const NICE: &str = "Max nice priority";
const REALTIME: &str = "Max realtime priority";
const MEMLOCK: &str = "Max locked memory";
const CORE: &str = "Max core file size";

fn need_limit(name: &str, both: &str) -> Result<(), String> {
    let is = limit(name);
    need(is == (both.into(), both.into()), &format!("{name}: {is:?}"))
}

fn nice_value() -> Option<i32> {
    let stat = std::fs::read_to_string("/proc/self/stat").ok()?;
    let after_name = stat.rsplit(')').next()?;
    after_name.split_whitespace().nth(16)?.parse().ok()
}

/// Whether this process may take its nice value down to `to`.
fn may_raise_itself(to: i32) -> bool {
    let Some(now) = nice_value() else {
        return false;
    };
    sys::add_nice(to - now);
    nice_value() == Some(to)
}

fn need_ids(uid: u32, gid: u32) -> Result<(), String> {
    let ids = sys::all_ids().map_err(|e| e.to_string())?;
    need(ids == ([uid; 3], [gid; 3]), &format!("{ids:?}"))
}

/// No way back to root, and no set-uid program that could raise it again.
fn need_no_way_back() -> Result<(), String> {
    need(status("NoNewPrivs") == ["1"], "no_new_privs is not set")?;
    need(sys::set_user(0).is_err(), "it became root")?;
    need(sys::set_group(0).is_err(), "it took root's group")?;
    need(sys::set_groups(&[]).is_err(), "it set its groups")
}

/// Whether this root may raise a hard limit (CAP_SYS_RESOURCE; a container's root may lack it).
fn can_raise_limits() -> bool {
    let raise = || sys::set_limit(sys::RLIMIT_RTPRIO, 80).map_err(|e| e.to_string());
    let can = in_child(raise).is_ok();
    if !can {
        eprintln!("note: this root cannot raise a hard limit; the limits are not checked");
    }
    can
}

#[test]
fn groups_and_limits() {
    assert_eq!(
        NANO_GROUPS,
        ["video", "render", "input", "audio", "library"]
    );
    assert_eq!(NANO_LIMITS.rtprio, Some(80)); // SCHED_FIFO 80, the render thread's
    assert_eq!(NANO_LIMITS.nice, Some(40)); // nice -20
    // No limit, not Android's 512 MiB: without CAP_IPC_LOCK that figure would refuse Nano's mlockall
    // (core/accounts.rs).
    assert_eq!(NANO_LIMITS.memlock, Some(NO_LIMIT));
    let (c, missing) = nano_creds(&accounts(), &NANO_GROUPS, NANO_LIMITS);
    let want = UserCreds {
        uid: 1000,
        gid: 1000,
        groups: vec![44, 105, 104, 29, 1003, 1000],
        limits: NANO_LIMITS,
    };
    assert_eq!(c, want);
    assert!(missing.is_empty());
}

/// ROOT-ORDERS-1: a game is never Nano, whatever its kind.
#[test]
fn each_kind_has_its_user() {
    for (kind, uid, groups) in [
        ("retroarch", 1001, vec![29, 44, 104, 105, 1001, 1003]),
        ("standalone", 1001, vec![29, 44, 104, 105, 1001, 1003]),
        // A port alone makes input devices (OA-45).
        ("port", 1001, vec![29, 44, 104, 105, 990, 1001, 1003]),
        ("app", 1002, vec![29, 44, 104, 105, 1002, 1003]),
    ] {
        let (mut c, missing) = launch_creds(&accounts(), kind.as_bytes()).expect(kind);
        c.groups.sort_unstable();
        let want = UserCreds {
            uid,
            gid: uid,
            groups,
            limits: UserLimits::default(),
        };
        assert_eq!(c, want, "{kind}");
        assert!(missing.is_empty(), "{kind}");
    }
}

#[test]
fn an_unknown_kind_has_none() {
    for kind in ["", "nano", "stage", "Port", "game"] {
        assert_eq!(launch_creds(&accounts(), kind.as_bytes()), None, "{kind}");
        assert_eq!(launch_identity(kind.as_bytes()), None, "{kind}");
    }
}

/// /etc/group naming root's or Nano's gid under a group a launch takes gives it neither.
#[test]
fn nanos_and_roots_groups_are_left_out() {
    let mut a = accounts();
    a.groups.insert(b"library".into(), 1000);
    a.groups.insert(b"audio".into(), 0);
    let (c, _) = launch_creds(&a, b"retroarch").expect("a game's");
    assert!(!c.groups.contains(&0));
    assert!(!c.groups.contains(&1000));
}

/// stdout is a pipe, stderr a file: only the pipe changes hands.
#[test]
fn only_the_stdio_pipes_are_given_to_the_game() {
    if !is_root() {
        eprintln!("skipped: needs root");
        return;
    }
    let check = || {
        let (_read, write) = std::io::pipe().map_err(|e| e.to_string())?;
        // SAFETY: a forked child, which ends in exit_now; its stderr stays the log.
        #[allow(unsafe_code)]
        let copied = unsafe { copy_to(write.as_raw_fd(), 1) };
        copied.map_err(|e| e.to_string())?;
        give_pipes(1001)?;
        let owner = |fd: i32| {
            let about = std::fs::metadata(format!("/proc/self/fd/{fd}"));
            about.map(|about| about.uid()).ok()
        };
        need(owner(1) == Some(1001), "the pipe is not the game's")?;
        need(owner(2) == Some(0), "the log changed hands")
    };
    assert_eq!(in_child(check), Ok(()));
}

#[test]
fn a_missing_group_is_left_out_and_named() {
    let mut a = accounts();
    a.groups.remove(&b"render"[..]);
    let (c, missing) = nano_creds(&a, &NANO_GROUPS, UserLimits::default());
    assert_eq!(c.groups, [44, 104, 29, 1003, 1000]);
    assert_eq!(missing, ["render"]);
    assert_eq!(c.limits.rtprio, None); // left as inherited
    // Named twice, or naming its own group: listed once.
    let (c, _) = nano_creds(&a, &["video", "video", "nano"], UserLimits::default());
    assert_eq!(c.groups, [44, 1000]);
}

#[test]
fn a_crash_is_kept_only_where_the_image_has_a_place_for_it() {
    // A development image's S00devlog.
    let kept = nano_core_bytes(b"/storage/.nano-core/core.%E\n", 2 << 30);
    assert_eq!(kept, Some(NANO_CORE_BYTES));
    for pattern in [
        "core\n",                     // the kernel's own: a release image
        "/storage/.nano-core/core\n", // one name for all: a helper's would replace Nano's
        "|/sbin/usermode-helper",
        "",
    ] {
        assert_eq!(
            nano_core_bytes(pattern.as_bytes(), 1 << 30),
            None,
            "{pattern}"
        );
    }
    assert_eq!(NANO_LIMITS.core, None);
    assert_eq!(STAGE_LIMITS.core, None); // never a launch's: a game's memory is the game's
}

/// A new card's /storage has about 91 MiB free of 128: a core must not take what settings and logs need.
#[test]
fn a_crash_leaves_room_for_the_settings() {
    let bytes = |mib: u64| nano_core_bytes(NANO_CORE_PATTERN.as_bytes(), mib << 20);
    // Each program has a file of its own: Nano's and a helper's together leave the 32 MiB.
    assert_eq!(bytes(92), Some(30 << 20));
    assert_eq!(bytes(64), Some(16 << 20));
    assert_eq!(bytes(63), None);
    assert_eq!(bytes(0), None);
    // The one there is gives its room to the next.
    let name = nano_core_name(b"/usr/bin/thimsy-nano");
    let file = format!("{NANO_CORE_DIR}/{}", text(name));
    assert_eq!(file, "/storage/.nano-core/core.!usr!bin!thimsy-nano");
}

#[test]
fn a_helpers_core_goes_at_nanos_next_start() {
    let root = TempDir::new();
    let there = |name: &str| std::fs::symlink_metadata(path(&root.at(name))).is_ok();
    let link = |target: &str, name: &str| {
        symlink(path(&root.at(target)), path(&root.at(name))).expect("a link");
    };
    const KEEP: &str = "core.!usr!bin!thimsy-nano";
    for file in [
        "/cores/core.!usr!bin!thimsy-nano",
        "/cores/core.!usr!libexec!thimsy-pdf",
        "/cores/notes",
        "/other/core.!usr!libexec!thimsy-pdf",
    ] {
        root.write(file, "");
    }
    link("/other/core.!usr!libexec!thimsy-pdf", "/cores/core.link");
    link("/other", "/link");
    drop_other_cores(&root.at("/cores"), KEEP.as_bytes());
    drop_other_cores(&root.at("/link"), KEEP.as_bytes()); // nano put a link in the folder's place
    drop_other_cores(&root.at("/none"), KEEP.as_bytes());
    assert!(there("/cores/core.!usr!bin!thimsy-nano"));
    assert!(!there("/cores/core.!usr!libexec!thimsy-pdf"));
    assert!(there("/cores/notes"));
    assert!(!there("/cores/core.link"));
    assert!(there("/other/core.!usr!libexec!thimsy-pdf"));
}

#[test]
fn the_core_limit_is_applied() {
    let check = || {
        let limits = UserLimits {
            core: Some(4096),
            ..UserLimits::default()
        };
        match apply_limits(&limits) {
            Ok(()) => need(limit(CORE).0 == "4096", "the limit is not set"),
            // Where core files are not allowed at all (a hard limit of 0) it is tried, and named.
            Err(why) => need(why == format!("RLIMIT_CORE: {}", strerror(EPERM)), &why),
        }
    };
    assert_eq!(in_child(check), Ok(()));
}

#[test]
fn the_stages_limits_are_nanos_nice_and_memlock_only() {
    assert_eq!(STAGE_LIMITS.rtprio, None); // the launch sets STAGE_RTPRIO itself
    assert_eq!(STAGE_LIMITS.nice, NANO_LIMITS.nice);
    assert_eq!(STAGE_LIMITS.memlock, NANO_LIMITS.memlock);
    assert_eq!(STAGE_LIMITS.memlock, Some(NO_LIMIT)); // the overlay's and the rescue's mlockall
}

/// The kernel shows it as "unlimited"; any other number is itself. (Lowering needs no right.)
#[test]
fn no_limit_is_rlim_infinity() {
    assert_eq!(NO_LIMIT, u64::MAX);
    assert_eq!(NANO_LIMITS.memlock, Some(u64::MAX));
    for (value, shown) in [(512 << 20, "536870912"), (0, "0")] {
        let check = move || {
            let limits = UserLimits {
                memlock: Some(value),
                ..UserLimits::default()
            };
            apply_limits(&limits)?;
            need_limit(MEMLOCK, shown)
        };
        if limit(MEMLOCK).1 == "unlimited" || is_root() && can_raise_limits() {
            assert_eq!(in_child(check), Ok(()));
        }
    }
}

/// [`NO_LIMIT`] is RLIM_INFINITY, soft and hard; a number is itself; none changes nothing. Lowering needs no right, so
/// this runs wherever the hard limit is unlimited already (or root may raise it).
#[test]
fn no_limit_is_applied() {
    if limit(MEMLOCK).1 != "unlimited" && !(is_root() && can_raise_limits()) {
        eprintln!("skipped: the hard limit is not unlimited and cannot be raised here");
        return;
    }
    let check = || {
        let memlock = |value| UserLimits {
            memlock: Some(value),
            ..UserLimits::default()
        };
        apply_limits(&memlock(NO_LIMIT))?;
        need_limit(MEMLOCK, "unlimited")?;
        apply_limits(&memlock(1 << 20))?;
        need_limit(MEMLOCK, "1048576")?;
        apply_limits(&UserLimits::default())?;
        need_limit(MEMLOCK, "1048576")
    };
    assert_eq!(in_child(check), Ok(()));
}

/// What the launch does for the stage: its own RLIMIT_RTPRIO, then [`drop_to_user`] with [`STAGE_LIMITS`]. And for the
/// game: no limit of its own beyond the launch's RLIMIT_RTPRIO 0, and no_new_privs.
#[test]
fn a_launched_child_cannot_gain_privileges_and_the_stage_keeps_its_limits() {
    if !is_root() {
        eprintln!("skipped: needs root");
        return;
    }
    let limits = can_raise_limits();
    let stage = move || {
        let set = sys::set_limit(sys::RLIMIT_RTPRIO, STAGE_RTPRIO);
        need(set.is_ok() || !limits, "RLIMIT_RTPRIO")?;
        drop_to_user(&nano_creds(&accounts(), &NANO_GROUPS, STAGE_LIMITS).0)?;
        need_ids(1000, 1000)?;
        need_no_way_back()?;
        if limits {
            need_limit(REALTIME, "2")?; // kept
            need_limit(NICE, "40")?;
            need_limit(MEMLOCK, "unlimited")?;
            need(may_raise_itself(-4), "nice -4")?; // the overlay's own priority
        }
        Ok(())
    };
    assert_eq!(in_child(stage), Ok(()));
    let game = || {
        let before = limit(NICE);
        let (creds, _) = launch_creds(&accounts(), b"port").ok_or("no user")?;
        drop_to_user(&creds)?;
        need_ids(1001, 1001)?;
        let groups = groups();
        let theirs = groups.contains(&0) || groups.contains(&1000);
        need(!theirs, "root's group or Nano's")?;
        need_no_way_back()?;
        need(limit(NICE) == before, "its nice limit changed")?;
        // A game may not raise itself.
        let bound = before.0.parse().is_ok_and(|limit: u32| limit < 21);
        need(!bound || !may_raise_itself(-1), "nice -1")
    };
    assert_eq!(in_child(game), Ok(()));
}

#[test]
fn drop_to_nano_in_a_child() {
    if !is_root() {
        eprintln!("skipped: needs root");
        return;
    }
    let limits = can_raise_limits();
    let nano = move || {
        // Without CAP_SYS_RESOURCE the limits are skipped (written to stderr) and the drop goes on.
        drop_to_user(&nano_creds(&accounts(), &NANO_GROUPS, NANO_LIMITS).0)?;
        need_ids(1000, 1000)?;
        let has = groups();
        let all = has == [29, 44, 104, 105, 1000, 1003];
        need(all, &format!("{has:?}"))?;
        need_no_way_back()?;
        if limits {
            need_limit(REALTIME, "80")?;
            need_limit(NICE, "40")?;
            need_limit(MEMLOCK, "unlimited")?;
            need(may_raise_itself(-20), "nice -20")?; // RLIMIT_NICE allows it
        }
        Ok(())
    };
    assert_eq!(in_child(nano), Ok(()));
    let no_groups = || {
        become_user(1000, 1000, &[])?;
        need(groups().is_empty(), "it has groups")
    };
    assert_eq!(in_child(no_groups), Ok(()));
}

/// What a helper run with Nano's rights has left (Syncthing, thimsy-sharefs): nothing of root's.
#[test]
fn a_helper_is_nano_with_no_groups() {
    if !is_root() {
        eprintln!("skipped: needs root");
        return;
    }
    let check = || {
        drop_privileges(Some((1000, 1000)))?;
        need_ids(1000, 1000)?;
        need(groups().is_empty(), "it has groups")?;
        need_no_way_back()
    };
    assert_eq!(in_child(check), Ok(()));
}

/// The other form: still uid 0, with no capability of any kind.
#[test]
fn a_helper_as_root_has_no_capability() {
    if !is_root() {
        eprintln!("skipped: needs root");
        return;
    }
    let check = || {
        drop_privileges(None)?;
        need_ids(0, 0)?;
        for set in ["CapInh", "CapPrm", "CapEff", "CapBnd", "CapAmb"] {
            need(status(set) == ["0000000000000000"], set)?;
        }
        need(status("NoNewPrivs") == ["1"], "no_new_privs is not set")
    };
    assert_eq!(in_child(check), Ok(()));
}
