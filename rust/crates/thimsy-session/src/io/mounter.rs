// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Mounting drives: mount(2) and umount2(2) on a device; on fake hardware, the mount and umount programs from the tool
//! directory (which log what they were asked), with the same options. ext2/3/4 drives are mounted for Nano through the
//! steps of io/idmap.rs (OA-29). On a device every drive mount carries nosuid and nodev ([`DRIVE_FLAGS`]), whatever its
//! options say (W8-IDMAP-13).

use std::cell::OnceCell;
use std::fs::OpenOptions;
use std::io;
use std::os::unix::fs::OpenOptionsExt;
use std::rc::Rc;

use thimsy_base::path;
use thimsy_base::sys::{O_DIRECTORY, code, strerror};
use thimsy_base::users::{GID_NANO, UID_NANO};

use super::idmap::{
    DRIVE_FLAGS, MountSys, NanoAccess, NanoMount, mount_ext_for_nano, prepare_stage,
    take_ext_ownership,
};
use super::proc::{SpawnSpec, run_wait};
use super::sys::*;
use crate::core::volume_policy::{FsType, NotTaken};

pub trait Mounter {
    /// `options`: mount(8) style ("ro,dirsync,noatime,utf8,...").
    fn mount(&self, dev: &[u8], dir: &[u8], fs: FsType, options: &str) -> Result<(), String>;
    /// `lazy`: MNT_DETACH (the device is gone).
    fn unmount(&self, dir: &[u8], lazy: bool) -> Result<(), String>;
    /// io/idmap.rs's step 0, once, before Nano starts: the private staging point. [`Self::mount_for_nano`] and
    /// [`Self::take_ownership`] refuse until it succeeded; it is never tried again later, when its bind would reach
    /// Nano's namespace (W8-IDMAP-14).
    fn prepare_for_nano(&self) -> Result<(), String>;
    /// An ext2/3/4 drive for Nano (OA-29): at `dir`, owned by 1000, mapped to 1000 or read-only. An error when nothing
    /// could be mounted there.
    fn mount_for_nano(
        &self,
        dev: &[u8],
        dir: &[u8],
        fs: FsType,
        options: &str,
    ) -> Result<NanoMount, String>;
    /// After [`NanoAccess::ReadOnly`], with the user's agreement: the drive's top folder is chowned to 1000 and the
    /// drive mounted writable at `dir`.
    fn take_ownership(
        &self,
        dev: &[u8],
        dir: &[u8],
        fs: FsType,
        options: &str,
    ) -> Result<(), NotTaken>;
}

/// mount(2) options from mount(8) ones: the flags, and what is left for the filesystem.
pub fn split_mount_options(options: &str) -> (u64, String) {
    let mut flags = 0;
    let mut data = Vec::new();
    for option in options.split(',') {
        flags |= match option {
            "" | "rw" => 0,
            "ro" => MS_RDONLY,
            "nosuid" => MS_NOSUID,
            "nodev" => MS_NODEV,
            "noexec" => MS_NOEXEC,
            "sync" => MS_SYNCHRONOUS,
            "dirsync" => MS_DIRSYNC,
            "noatime" => MS_NOATIME,
            "nodiratime" => MS_NODIRATIME,
            "nosymfollow" => MS_NOSYMFOLLOW,
            other => {
                data.push(other);
                0
            }
        };
    }
    (flags, data.join(","))
}

/// Sets the ext4 immutable flag on a mount-point directory (plan 7.3: nothing can be created in an empty mount point
/// while its drive is out; it can still be mounted over). An error when the filesystem or the caller can't (tmpfs, no
/// CAP_LINUX_IMMUTABLE).
pub fn set_immutable(dir: &[u8]) -> Result<(), String> {
    OpenOptions::new()
        .read(true)
        .custom_flags(O_DIRECTORY)
        .open(path(dir))
        .and_then(|dir| make_immutable(&dir))
        .map_err(why)
}

fn why(e: io::Error) -> String {
    strerror(code(&e))
}

pub struct SyscallMounter {
    /// The private staging directory, detached when the mounter goes
    stage_root: Vec<u8>,
    sys: Rc<dyn MountSys>,
    /// What making it private came to, once it was tried
    stage: OnceCell<Result<(), String>>,
}

impl SyscallMounter {
    pub fn new(stage_root: impl Into<Vec<u8>>, sys: Rc<dyn MountSys>) -> Self {
        Self {
            stage_root: stage_root.into(),
            sys,
            stage: OnceCell::new(),
        }
    }

    /// `<stage_root>/<the device's kernel name>`, when the root is private.
    fn stage_for(&self, dev: &[u8]) -> Result<Vec<u8>, String> {
        let name = dev.rsplit(|c| *c == b'/').next().unwrap_or_default();
        let why = match self.stage.get() {
            Some(Ok(())) => return Ok([&self.stage_root, &b"/"[..], name].concat()),
            Some(Err(why)) => why,
            None => "not prepared before Nano started",
        };
        Err(format!("no private staging point: {why}"))
    }
}

impl Drop for SyscallMounter {
    fn drop(&mut self) {
        if self.stage.get().is_some_and(Result::is_ok) {
            let _ = self.sys.unmount(&self.stage_root, true); // the detach reaches Nano's copy too
        }
    }
}

impl Mounter for SyscallMounter {
    fn mount(&self, dev: &[u8], dir: &[u8], fs: FsType, options: &str) -> Result<(), String> {
        let (flags, data) = split_mount_options(options);
        let flags = flags | DRIVE_FLAGS;
        self.sys
            .mount(dev, dir, fs.name(), flags, &data)
            .map_err(why)
    }

    fn unmount(&self, dir: &[u8], lazy: bool) -> Result<(), String> {
        self.sys.unmount(dir, lazy).map_err(why)
    }

    fn prepare_for_nano(&self) -> Result<(), String> {
        self.stage
            .get_or_init(|| prepare_stage(&*self.sys, &self.stage_root))
            .clone()
    }

    fn mount_for_nano(
        &self,
        dev: &[u8],
        dir: &[u8],
        fs: FsType,
        options: &str,
    ) -> Result<NanoMount, String> {
        let stage = self.stage_for(dev)?;
        mount_ext_for_nano(&*self.sys, &stage, dev, dir, fs, options)
    }

    fn take_ownership(
        &self,
        dev: &[u8],
        dir: &[u8],
        fs: FsType,
        options: &str,
    ) -> Result<(), NotTaken> {
        let stage = self.stage_for(dev).map_err(still_mounted)?;
        take_ext_ownership(&*self.sys, &stage, dev, dir, fs, options)
    }
}

fn still_mounted(why: String) -> NotTaken {
    NotTaken {
        why,
        still_mounted: true,
        fs_error: false,
    }
}

/// Fake hardware's.
pub struct CommandMounter {
    /// The programs to run, from the tool directory
    pub mount: Vec<u8>,
    pub umount: Vec<u8>,
    pub log_file: Vec<u8>,
    /// Extra NAME=VALUE
    pub env: Vec<Vec<u8>>,
}

impl CommandMounter {
    fn run(&self, what: &str, argv: &[&[u8]]) -> Result<(), String> {
        let spec = SpawnSpec {
            env: self.env.clone(),
            log_file: self.log_file.clone(),
            new_session: false,
            ..SpawnSpec::new(argv.iter().copied())
        };
        match run_wait(&spec, 10_000) {
            (0, _) => Ok(()),
            (code, why) => Err(why.unwrap_or_else(|| format!("{what} exited {code}"))),
        }
    }
}

impl Mounter for CommandMounter {
    fn mount(&self, dev: &[u8], dir: &[u8], fs: FsType, options: &str) -> Result<(), String> {
        let (fs, options) = (fs.name().as_bytes(), options.as_bytes());
        self.run("mount", &[&self.mount, b"-t", fs, b"-o", options, dev, dir])
    }

    fn unmount(&self, dir: &[u8], lazy: bool) -> Result<(), String> {
        let mut argv = vec![&self.umount[..]];
        argv.extend(lazy.then_some(&b"-l"[..]));
        argv.push(dir);
        self.run("umount", &argv)
    }

    /// No staging on fake hardware.
    fn prepare_for_nano(&self) -> Result<(), String> {
        Ok(())
    }

    /// Fake hardware has no owners to map: the drive is mounted as it is.
    fn mount_for_nano(
        &self,
        dev: &[u8],
        dir: &[u8],
        fs: FsType,
        options: &str,
    ) -> Result<NanoMount, String> {
        self.mount(dev, dir, fs, options)?;
        Ok(NanoMount {
            access: NanoAccess::Owned,
            owner_uid: UID_NANO,
            owner_gid: GID_NANO,
        })
    }

    fn take_ownership(&self, _: &[u8], _: &[u8], _: FsType, _: &str) -> Result<(), NotTaken> {
        Err(still_mounted("not with fake hardware".into()))
    }
}
