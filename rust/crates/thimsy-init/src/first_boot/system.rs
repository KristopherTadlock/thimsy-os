// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The tools that the first boot runs, and what a test needs to stand in for them.

use std::ffi::{OsStr, OsString};
use std::fs::{OpenOptions, Permissions};
use std::io::{self, Write};
use std::os::fd::AsFd;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::process::{Child, Stdio};
use std::time::Duration;

use crate::Root;

/// What sfdisk, mkfs.exfat and the others say.
const LOG: &str = "/run/thimsy/log/firstboot.log";

/// One run of a tool.
#[derive(Clone, Debug)]
pub struct Call<'a> {
    pub tool: &'a str,
    pub args: Vec<OsString>,
    /// What it reads
    pub input: &'a [u8],
    /// Where it runs
    pub folder: Option<PathBuf>,
    output: Output,
}

/// Where what it writes goes.
#[derive(Clone, Copy, Debug, PartialEq)]
enum Output {
    Log,
    Nowhere,
    /// Its stdout to the tool that was started before; its messages nowhere
    Started,
}

impl<'a> Call<'a> {
    pub fn new<S: AsRef<OsStr>>(tool: &'a str, args: impl IntoIterator<Item = S>) -> Self {
        Self {
            tool,
            args: args.into_iter().map(|arg| arg.as_ref().into()).collect(),
            input: b"",
            folder: None,
            output: Output::Log,
        }
    }

    pub fn with_input(self, input: &'a [u8]) -> Self {
        Self { input, ..self }
    }

    pub fn in_folder(self, folder: PathBuf) -> Self {
        Self {
            folder: Some(folder),
            ..self
        }
    }

    /// For one whose messages say nothing.
    pub fn without_log(self) -> Self {
        Self {
            output: Output::Nowhere,
            ..self
        }
    }

    /// For one that writes what `System::start`'s tool reads. Its messages say nothing.
    pub fn into_started(self) -> Self {
        Self {
            output: Output::Started,
            ..self
        }
    }

    /// Whether its stdout is an answer. It goes into the log else.
    fn answers(&self) -> bool {
        self.args.first().is_some_and(|arg| arg == "--dump")
    }
}

/// Every way in which the first boot acts on the card and the system. A test stands in for the tools, and cuts the
/// power at any call.
pub trait System {
    /// Runs a tool to its end. None when it could not run or failed; else what it answered.
    fn run(&mut self, call: Call) -> Option<Vec<u8>>;
    /// Starts a tool, at the lowest priority, that reads what the calls `into_started` write from now on. False when it
    /// could not.
    fn start(&mut self, call: Call) -> bool;
    /// Ends the input of the tool that was started and waits for it. False when it failed, or none was started.
    fn finish(&mut self) -> bool;
    /// The program is about to make, write or remove this itself.
    fn change(&mut self, _path: &Path) {}
    /// Waits a second.
    fn wait(&mut self);
}

/// The image's own tools.
pub struct Tools<'a> {
    root: &'a Root,
    started: Option<Child>,
}

impl<'a> Tools<'a> {
    pub fn new(root: &'a Root) -> Self {
        Self {
            root,
            started: None,
        }
    }

    fn log(&self) -> Stdio {
        // A log that cannot be made (a full /run) stops no work.
        OpenOptions::new()
            .append(true)
            .create(true)
            .open(self.root.path(LOG))
            .map_or_else(|_| Stdio::null(), Stdio::from)
    }

    /// The input of the tool that was started.
    fn started_input(&self) -> Option<Stdio> {
        let input = self.started.as_ref()?.stdin.as_ref()?;
        Some(input.as_fd().try_clone_to_owned().ok()?.into())
    }
}

impl System for Tools<'_> {
    fn run(&mut self, call: Call) -> Option<Vec<u8>> {
        let log = || match call.output {
            Output::Log => self.log(),
            _ => Stdio::null(),
        };
        let mut command = self.root.command(call.tool);
        command.args(&call.args).stderr(log());
        command.stdin(if call.input.is_empty() {
            Stdio::null()
        } else {
            Stdio::piped()
        });
        command.stdout(if call.answers() {
            Stdio::piped()
        } else if call.output == Output::Started {
            self.started_input()?
        } else {
            log()
        });
        if let Some(folder) = &call.folder {
            command.current_dir(folder);
        }
        let mut child = command.spawn().ok()?;
        if let Some(mut pipe) = child.stdin.take() {
            // Its exit status says what became of it.
            let _ = pipe.write_all(call.input);
        }
        let out = child.wait_with_output().ok()?;
        out.status.success().then_some(out.stdout)
    }

    fn start(&mut self, call: Call) -> bool {
        // An image without thimsy-readahead does it at its own priority.
        let mut slow = self.root.command("thimsy-readahead");
        slow.args(["--run", "-"]).arg(self.root.tool(call.tool));
        self.started = [slow, self.root.command(call.tool)]
            .iter_mut()
            .find_map(|command| {
                command.args(&call.args).stdin(Stdio::piped());
                command.stdout(self.log()).stderr(self.log()).spawn().ok()
            });
        self.started.is_some()
    }

    fn finish(&mut self) -> bool {
        let ended = self.started.take().map(|mut child| child.wait()); // which closes its input
        ended.is_some_and(|status| status.is_ok_and(|status| status.success()))
    }

    fn wait(&mut self) {
        std::thread::sleep(Duration::from_secs(1));
    }
}

/// Adds a line to a file that everybody may read.
pub fn append(path: &Path, line: &[u8]) {
    let write = || -> io::Result<()> {
        let mut file = OpenOptions::new().append(true).create(true).open(path)?;
        file.set_permissions(Permissions::from_mode(0o644))?;
        file.write_all(line)
    };
    // Whether that worked is no concern of its caller's.
    let _ = write();
}
