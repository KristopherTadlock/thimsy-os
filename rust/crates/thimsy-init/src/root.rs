// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Where the scripts' files and tools are, and their log.

use std::ffi::OsString;
use std::fs::Metadata;
use std::io::Write;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{MetadataExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::process::Command;

use thimsy_base::{process, sys};

use crate::values;

/// The config folder: root's, group nano's and sticky, so Nano's user can make names in it, but not replace root's.
pub const CONFIG: &str = "/storage/.config/thimsy";
const LOG_DIR: &str = "/run/thimsy/log";
const MARKS_DIR: &str = "/run/thimsy/boot";
const KERNEL_LOG: &str = "/dev/kmsg";

/// The root folder that the scripts work in, and the tools they run: a device's own, or a test's.
#[derive(Clone, Debug, Default)]
pub struct Root {
    /// Before every path: "" on a device
    prefix: OsString,
    tools: Option<PathBuf>,
}

impl Root {
    /// By THIMSY_ROOT and THIMSY_TOOLDIR.
    pub fn from_env() -> Self {
        let set = |name| std::env::var_os(name).filter(|value| !value.is_empty());
        Self {
            prefix: set("THIMSY_ROOT").unwrap_or_default(),
            tools: set("THIMSY_TOOLDIR").map(PathBuf::from),
        }
    }

    pub fn at(prefix: &Path, tools: Option<&Path>) -> Self {
        Self {
            prefix: prefix.into(),
            tools: tools.map(Path::to_owned),
        }
    }

    /// `path`, which begins with a slash, in this root.
    pub fn path(&self, path: &str) -> PathBuf {
        debug_assert!(path.starts_with('/'));
        let mut whole = self.prefix.clone();
        whole.push(path);
        whole.into()
    }

    /// `path` in the config folder: "/ssh/root.hash".
    pub fn config(&self, path: &str) -> PathBuf {
        self.path(&[CONFIG, path].concat())
    }

    /// The tool to run for `name`: the test's, or the name itself, which PATH finds.
    pub fn tool(&self, name: &str) -> PathBuf {
        self.tools
            .as_ref()
            .map(|folder| folder.join(name))
            .filter(|tool| is_executable(tool))
            .unwrap_or_else(|| name.into())
    }

    /// The tool `name`, to be given its arguments. It starts with SIGPIPE as at the system's start (std sees to that)
    /// and with what this program ignores ignored, as a shell's commands do.
    pub fn command(&self, name: &str) -> Command {
        Command::new(self.tool(name))
    }

    /// Seconds since the start, as the kernel writes them ("12.34"); "0" when /proc is not there yet.
    fn uptime(&self) -> Vec<u8> {
        std::fs::read(self.path("/proc/uptime"))
            .ok()
            .and_then(|text| {
                let line = values::whole_lines(&text).next()?;
                Some(values::words(line).next().unwrap_or_default().to_vec())
            })
            .unwrap_or_else(|| b"0".to_vec())
    }

    /// One line in /run/thimsy/log/boot.log, when its folder is there.
    pub fn log(&self, tag: &str, message: &str) {
        let folder = self.path(LOG_DIR);
        if folder.is_dir() {
            let rest = format!(" {tag}: {message}\n");
            append(
                &folder.join("boot.log"),
                &[&self.uptime(), rest.as_bytes()].concat(),
            );
        }
    }

    /// One line in the kernel's log, and so on the serial console.
    pub fn kernel_log(&self, message: &str) {
        append(
            &self.path(KERNEL_LOG),
            format!("thimsy: {message}\n").as_bytes(),
        );
    }

    /// Both.
    pub fn warn(&self, tag: &str, message: &str) {
        self.log(tag, message);
        self.kernel_log(&format!("{tag}: {message}"));
    }

    /// The boot clock's breadcrumb: the time now in /run/thimsy/boot/`name`.
    pub fn mark(&self, name: &str) {
        let folder = self.path(MARKS_DIR);
        if folder.is_dir() {
            let _ = std::fs::write(folder.join(name), [&self.uptime()[..], b"\n"].concat());
        }
    }
}

/// One write, so that lines of programs that run at once do not mix. A log that cannot be written is no error.
fn append(path: &Path, line: &[u8]) {
    if let Some(mut file) = process::open_log(path.as_os_str().as_bytes()) {
        let _ = file.write_all(line);
    }
}

pub fn is_executable(path: &Path) -> bool {
    std::fs::metadata(path)
        .is_ok_and(|about| about.is_file() && about.permissions().mode() & 0o111 != 0)
}

fn is_own(path: &Path, kind: fn(&Metadata) -> bool) -> bool {
    std::fs::symlink_metadata(path)
        .is_ok_and(|about| kind(&about) && about.uid() == sys::effective_ids().0)
}

/// Whether the name is a regular file of this user's (root's, on a device) and no link. Root's names in a folder that
/// Nano's user may write (the config folder, /run/thimsy: CU-REVIEW-2 and -48) are trusted only while this holds: a
/// name that nano made first is a link, another kind of file, or nano's own. Both folders are sticky, so nano cannot
/// put another in the place of one that passed.
pub fn is_own_file(path: &Path) -> bool {
    is_own(path, Metadata::is_file)
}

/// The same for a folder.
pub fn is_own_folder(path: &Path) -> bool {
    is_own(path, Metadata::is_dir)
}
