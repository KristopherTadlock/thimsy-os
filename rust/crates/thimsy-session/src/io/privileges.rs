// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Dropping root in a child the session starts (its pre_exec), for the helpers that run with Nano's rights and no more:
//! Syncthing (modules/syncthing.rs) and the shader compiler (modules/shader_compile.rs). Two forms, as Nano runs today
//! (OA-27's switch):
//!
//!   - a user: setgroups(0), then setresgid and setresuid to it: an ordinary user;
//!   - none: uid 0 with every capability gone, the bounding set included, and SECBIT_NOROOT locked, so an exec gains
//!     none back. It still owns root's files, which is why each caller hides or leaves read-only what it must not
//!     reach.
//!
//! Both end with no_new_privs, so a set-uid program cannot raise it again.
//!
//! Nano itself and its scraper (W40-D14c, nonroot_nano_plan.md 4.2) take [`drop_to_user`]: their rlimits first (while
//! still root, which may raise a hard limit), then the groups, gid and uid, checked, then no_new_privs. The launcher's
//! stage and game take it too (modules/launch.rs), after their own RLIMIT_RTPRIO: the stage with Nano's nice and
//! memlock limits, the game with none.
//!
//! All of it is for the child, before its exec. An error is "<step>: <why>"; the child then ends without the exec.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Write};
use std::os::fd::{AsFd, AsRawFd, BorrowedFd};
use std::os::unix::fs::{FileTypeExt, MetadataExt, OpenOptionsExt, fchown};

use thimsy_base::path;
use thimsy_base::sys::{EINVAL, EPERM, O_DIRECTORY, O_NOFOLLOW, c_string, code, strerror};

use super::sys;
use crate::core::accounts::{UserCreds, UserLimits};

fn failed(step: &str) -> impl Fn(io::Error) -> String {
    move |e| format!("{step}: {}", strerror(code(&e)))
}

/// `user`: the uid and gid of the user to become; None stays root without a capability.
pub fn drop_privileges(user: Option<(u32, u32)>) -> Result<(), String> {
    if let Some((uid, gid)) = user {
        become_user(uid, gid, &[])?;
    } else {
        // Root that execs gains no capability, and cannot get one back.
        sys::no_capabilities_for_root().map_err(failed("securebits"))?;
        for capability in 0..64 {
            match sys::drop_capability(capability) {
                Err(e) if code(&e) == EINVAL => break, // past the kernel's last capability
                result => result.map_err(failed(&format!("drop capability {capability}")))?,
            }
        }
        sys::clear_capabilities().map_err(failed("capset"))?;
    }
    sys::no_new_privileges().map_err(failed("no_new_privs"))
}

/// setrlimit for each limit that is set, soft and hard alike. Each is tried; the error names every one that failed.
pub fn apply_limits(limits: &UserLimits) -> Result<(), String> {
    let failed: Vec<String> = [
        (sys::RLIMIT_RTPRIO, limits.rtprio, "RLIMIT_RTPRIO"),
        (sys::RLIMIT_NICE, limits.nice, "RLIMIT_NICE"),
        (sys::RLIMIT_MEMLOCK, limits.memlock, "RLIMIT_MEMLOCK"),
        (sys::RLIMIT_CORE, limits.core, "RLIMIT_CORE"),
    ]
    .into_iter()
    .filter_map(|(resource, limit, name)| {
        let set = sys::set_limit(resource, limit?);
        set.map_err(failed(name)).err()
    })
    .collect();
    if failed.is_empty() {
        Ok(())
    } else {
        Err(failed.join(", "))
    }
}

/// setgroups, setresgid, setresuid, then checks that no id was left as root. Every capability goes with uid 0 (no
/// ambient set is raised).
pub fn become_user(uid: u32, gid: u32, groups: &[u32]) -> Result<(), String> {
    sys::set_groups(groups).map_err(failed("setgroups"))?;
    sys::set_group(gid).map_err(failed("setresgid"))?;
    sys::set_user(uid).map_err(failed("setresuid"))?;
    match sys::all_ids() {
        Ok(ids) if ids == ([uid; 3], [gid; 3]) => Ok(()),
        _ => Err(format!("the ids did not change: {}", strerror(EPERM))),
    }
}

/// [`apply_limits`] (a limit that cannot be set is written to stderr, the child's log, and skipped), [`become_user`]
/// and no_new_privs.
pub fn drop_to_user(creds: &UserCreds) -> Result<(), String> {
    // A limit that cannot be raised costs speed, not safety: said in the child's log, and the start goes on. The user
    // change is not optional.
    if let Err(why) = apply_limits(&creds.limits) {
        let said = format!("thimsy-session: {why}: started without it\n");
        let _ = io::stderr().write_all(said.as_bytes());
    }
    become_user(creds.uid, creds.gid, &creds.groups)?;
    sys::no_new_privileges().map_err(failed("no_new_privs"))
}

/// Deletes the files "core.*" in `folder` (core/accounts.rs NANO_CORE_DIR) but the one named `keep`: the memory of a
/// helper of Nano's that crashed, whose room Nano's own may need. The folder is nano's, so no link is followed.
pub fn drop_other_cores(folder: &[u8], keep: &[u8]) {
    let opened = OpenOptions::new()
        .read(true)
        .custom_flags(O_DIRECTORY | O_NOFOLLOW)
        .open(path(folder));
    let Ok(folder) = opened else { return };
    let Ok(names) = fs::read_dir(format!("/proc/self/fd/{}", folder.as_raw_fd())) else {
        return;
    };
    let names: Vec<_> = names
        .map_while(Result::ok)
        .map(|entry| entry.file_name().into_encoded_bytes())
        .filter(|name| name.starts_with(b"core.") && name != keep)
        .collect();
    for name in names {
        if let Ok(name) = c_string(&name) {
            let _ = sys::remove_in(&folder, &name, false);
        }
    }
}

/// Gives a user the pipes among this process's descriptors 0, 1 and 2, so that it may open them again by name
/// (/dev/stdout, /proc/self/fd/1). Anything else there (a log file, /dev/null, a terminal) keeps its owner. As root,
/// before [`drop_to_user`].
pub fn give_pipes(uid: u32) -> Result<(), String> {
    fn give(fd: BorrowedFd<'_>, uid: u32) -> io::Result<()> {
        let Ok(file) = fd.try_clone_to_owned().map(File::from) else {
            return Ok(()); // nothing is open there
        };
        match file.metadata() {
            Ok(about) if about.file_type().is_fifo() && about.uid() != uid => {
                fchown(&file, Some(uid), None)
            }
            _ => Ok(()),
        }
    }
    let (input, output, error) = (io::stdin(), io::stdout(), io::stderr());
    for (n, fd) in (0..).zip([input.as_fd(), output.as_fd(), error.as_fd()]) {
        give(fd, uid).map_err(failed(&format!("stdio pipe {n}")))?;
    }
    Ok(())
}
