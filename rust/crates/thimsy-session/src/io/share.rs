// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Network shares' system calls (SHARES; core/share_mounts.rs has the decisions): the tmpfs under the shares, a mount
//! attempt in a child, a lazy unmount, the mount table and the network's state.
//!
//! A mount attempt can take tens of seconds (a server that does not answer, NFS's timeouts), and the session's thread
//! must not wait (core/module.rs). So each attempt runs in a child the session starts and reaps: the child resolves the
//! server's name (getaddrinfo: the kernel's clients take an address only), calls mount(2) with mount_calls' in turn,
//! and exits with the result (exit_code). The child never execs (SpawnSpec::of_work). It logs what it tried, without
//! the password, to /run/thimsy/log/shares.log.
//!
//! WebDAV and FTP (WEBDAV; DECISIONS.md CU-WEBDAV) go to thimsy-sharefs, a FUSE client that keeps running while the
//! share is mounted, so the attempt is the client itself, a child of the session:
//!
//!   1. the session opens /dev/fuse, two pipes (the client's status, the session's "go") and a third with the password
//!      in it, and makes the slot's spool folder (owned by nano, mode 0700);
//!   2. it starts FUSE_CLIENT_PATH with them as descriptors 3 to 6 (core/share_mounts.rs's FUSE_FD ...), as nano (uid
//!      and gid 1000, no other groups, no new privileges): the client never runs as root;
//!   3. the client reaches the server and signs in; it writes "probed" on its status pipe, or exits with the error's
//!      code (20 + the error's number) when it cannot;
//!   4. on "probed" the session mounts "fuse.thimsy-sharefs" at /mnt/shares/<name> with the opened /dev/fuse (mount(2)
//!      does not wait on the client: the kernel queues its first request), writes "go", and the attempt is done
//!      (mounted);
//!   5. the client serves the mount until it is taken down (the kernel ends its session once the lazy unmount lets go
//!      of the mount) or it is stopped. A client that ends while its mount is the slot's is reported as lost, so the
//!      dead mount comes down and the slot is tried again.
//!
//! So no network data is ever parsed as root, and a mount appears only after the server answered.
//!
//! On fake hardware (--fake-hw) the same child runs the tool directory's mount program instead of mount(2) (with the
//! password redacted; its exit status stands for the errno), umount -l replaces umount2, and /mnt/shares is made as a
//! folder under the root, not mounted. Every path is under the session's root, so the E2E runs it as is. thimsy-sharefs
//! is the tool directory's (a script standing in for it), given /dev/null for /dev/fuse, started as the session's own
//! user, and its mount is the tool directory's mount with -t fuse.thimsy-sharefs and the options for fd 3.

use std::collections::BTreeMap;
use std::fs::{self, DirBuilder, File, OpenOptions, Permissions};
use std::io::{self, PipeReader, PipeWriter, Read, Write};
use std::net::{IpAddr, SocketAddr, TcpStream};
use std::os::fd::{AsFd, AsRawFd, OwnedFd, RawFd};
use std::os::unix::fs::{DirBuilderExt, OpenOptionsExt, PermissionsExt, fchown};
use std::rc::Rc;
use std::time::Duration;

use thimsy_base::atomic_file::{self, make_dirs};
use thimsy_base::process::{SIGKILL, SIGTERM, Status, send_signal};
use thimsy_base::sys::{
    AT_FDCWD, EAGAIN, EEXIST, EINTR, EINVAL, EIO, ELOOP, ENOENT, ENOTDIR, O_DIRECTORY, O_NOFOLLOW,
    O_RDONLY, c_string, code, open_at, set_nonblocking, strerror,
};
use thimsy_base::users::{GID_NANO, UID_NANO};
use thimsy_base::{path as as_path, show, until_nul};

use super::privileges::drop_privileges;
use super::proc::{
    SpawnSpec, Start, Waited, exit_code as exit_code_of, run_wait, spawn, wait_child,
};
use super::sys::{self, MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_RDONLY, MS_SHARED};
use crate::core::module::Context;
use crate::core::share_mounts::*;

const MOUNT_INFO: &str = "/proc/self/mountinfo";
const LOG_FILE: &str = "/run/thimsy/log/shares.log";
/// The fake hardware's mount and umount programs are short scripts.
const FAKE_TOOL_MS: i64 = 10000;
const DEV_FUSE: &str = "/dev/fuse";
/// Context::watch_fd ids of the clients' status pipes: this and the slot
const STATUS_FD_ID: i32 = 100;
/// A server's name can have several addresses: how many are tried, and how long each has to answer.
const MAX_ADDRESSES: usize = 4;
const ADDRESS_WAIT: Duration = Duration::from_millis(3000);
// detach_aside: how often it looks, how long the kernel has to take a mount off its folder, and how long a server that
// answers has for its goodbye (before a sleep, Wi-Fi goes off right after).
const DETACH_STEP_MS: i64 = 5;
const DETACH_MS: i64 = 2000;
const GOODBYE_MS: i64 = 300;
/// More mounts than ever stand on one folder: an end for the loops that take them off.
const MAX_STACKED: usize = 16;

/// What became of an attempt, or of a mount.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ShareEvent {
    /// The attempt `id` ended.
    Done {
        slot: usize,
        id: u32,
        result: Mounted,
    },
    /// A WebDAV or FTP share's client ended while its mount was up, with this error of its own.
    Lost {
        slot: usize,
        mount_point: Vec<u8>,
        error: Option<ShareError>,
    },
}

pub trait ShareIo {
    /// /mnt/shares ready for mount points: a tmpfs (mode 0755, 64 KiB) over the root's empty folder, made shared so
    /// Nano's mount namespace (core/nano_jail.rs, a slave of the session's) sees what is mounted under it. Nothing when
    /// it is there already.
    fn prepare_root(&mut self, ctx: &Context) -> Result<(), String>;
    /// /proc/self/mountinfo's text (empty when unreadable).
    fn mount_info(&self, ctx: &Context) -> Vec<u8>;
    /// Starts the attempt `id` to mount `c` at its folder. The child's pid, or None when it could not start. For a
    /// WebDAV or FTP share the child is thimsy-sharefs, which stays.
    fn start_mount(&mut self, ctx: &Context, c: &Config, id: u32, start: Start) -> Option<i32>;
    /// What the end of the attempt's child means.
    fn child_ended(
        &mut self,
        ctx: &Context,
        slot: usize,
        id: u32,
        status: Status,
    ) -> Option<ShareEvent>;
    /// Ends an attempt that takes too long (SIGKILL to its process group). Its end is still told.
    fn cancel(&mut self, pid: i32);
    /// Takes everything mounted at `mount_point` down at once (MNT_DETACH: open files keep working until closed) and
    /// removes its folder, without waiting for the server ([`detach_aside`]). An error when the kernel refused. A
    /// thimsy-sharefs client serving it is left to end on its own once the mount is let go.
    fn unmount(&mut self, ctx: &Context, mount_point: &[u8]) -> Result<(), String>;
    /// Whether the image can mount WebDAV and FTP shares: thimsy-sharefs and /dev/fuse are there (fake hardware: the
    /// tool directory has a thimsy-sharefs).
    fn fuse_client_available(&self, ctx: &Context) -> bool;
    /// A descriptor that this watches through the module's Context is ready (Module::on_fd_ready).
    fn fd_ready(&mut self, ctx: &Context, fd: RawFd) -> Option<ShareEvent>;
    /// The session stops: SIGTERM to every thimsy-sharefs client still running.
    fn stop_clients(&mut self, ctx: &Context);
    /// Whether the device has a network (network_from on /proc/net/route, /proc/net/if_inet6 and each interface's
    /// operstate).
    fn network(&self, ctx: &Context) -> NetState;
}

fn why(e: &io::Error) -> String {
    strerror(code(e))
}

/// mkdir -p for a folder root makes and then gives to a user with mode 0700 (a client's spool), never following a link
/// on the way (CU-WEBDAV-12): the data partition can be edited on a PC, and a link anywhere in the path would have root
/// hand the link's target to that user. An error when a part of the path is a link or not a folder; what a link leads
/// to is left as it was.
pub fn make_private_dir(path: &[u8], uid: u32, gid: u32) -> Result<(), String> {
    let folder = File::from(open_dirs_no_follow(path)?);
    // On the descriptor, not the name: the folder that was opened, whatever the name leads to now.
    fchown(&folder, Some(uid), Some(gid))
        .and_then(|()| folder.set_permissions(Permissions::from_mode(0o700)))
        .map_err(|e| format!("cannot give {} to user {uid}: {}", show(path), why(&e)))
}

/// Each part is made, then opened relative to the one before with O_NOFOLLOW. The last part.
fn open_dirs_no_follow(path: &[u8]) -> Result<OwnedFd, String> {
    let Some(rest) = path.strip_prefix(b"/") else {
        return Err(format!("{} is not an absolute path", show(path)));
    };
    let root = open_at(AT_FDCWD, c"/", O_RDONLY | O_DIRECTORY);
    let mut folder = root.map_err(|e| format!("cannot open /: {}", why(&e)))?;
    let mut end = 0;
    for part in rest.split(|c| *c == b'/') {
        end += 1 + part.len();
        let so_far = show(&path[..end]);
        if matches!(part, b"" | b".") {
            continue;
        }
        if part == b".." {
            return Err(format!("{} has a .. in it", show(path)));
        }
        let name = c_string(part).map_err(|e| format!("cannot make {so_far}: {}", why(&e)))?;
        match sys::make_dir_in(folder.as_fd(), &name, 0o755) {
            Err(e) if code(&e) != EEXIST => {
                return Err(format!("cannot make {so_far}: {}", why(&e)));
            }
            _ => {}
        }
        let flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
        folder = open_at(folder.as_raw_fd(), &name, flags).map_err(|e| match code(&e) {
            ELOOP | ENOTDIR => format!("{so_far} is a link or not a folder"),
            _ => format!("cannot open {so_far}: {}", why(&e)),
        })?;
    }
    Ok(folder)
}

/// Takes every mount off a folder without the session waiting on the server behind it. The caller of a lazy umount2 is
/// the one that says goodbye to the server when nothing has a file open, and for a server that has gone (Wi-Fi lost, a
/// NAS switched off) that lasts minutes. So each call is made in a child, and this returns once the mount is off the
/// folder; it gives a server that answers a moment for its goodbye. A child still waiting is left to end by itself.
/// `mounts`: how many mounts the folder has now; `detach`: takes the top one off (in the child), 0 or an errno. An
/// error when one stays.
pub fn detach_aside(
    mounts: impl Fn() -> usize,
    detach: impl Fn() -> i32 + 'static,
) -> Result<(), String> {
    let detach = Rc::new(detach);
    for _ in 0..MAX_STACKED {
        let before = mounts();
        if before == 0 {
            return Ok(());
        }
        let detach = Rc::clone(&detach);
        let child = SpawnSpec::of_work(["thimsy-share-umount"], move || detach());
        let pid = spawn(&child).map_err(|e| super::proc::spawn_error(&e))?;
        let mut waited = 0;
        let (ended, off) = loop {
            let ended = wait_child(pid, 0);
            let off = mounts() < before;
            if ended != Waited::TimedOut || waited >= if off { GOODBYE_MS } else { DETACH_MS } {
                break (ended, off);
            }
            std::thread::sleep(Duration::from_millis(DETACH_STEP_MS as u64));
            waited += DETACH_STEP_MS;
        };
        // Not ended: it still waits on the server. The session reaps it whenever it ends.
        if off {
            continue;
        }
        return Err(match ended {
            Waited::Ended(Status::Exited(code)) if code > 0 => strerror(code),
            _ => "the kernel has not let go of it".into(),
        });
    }
    Err(format!("more than {MAX_STACKED} mounts on it"))
}

/// Of a server's addresses, in order, the first where something accepts a connection on `port` within `wait`; the first
/// of all when none does, or when there is only one (then nothing is asked).
pub fn first_answering(addresses: &[String], port: u16, wait: Duration) -> Option<&String> {
    let answers = |address: &&String| {
        let at = address
            .parse::<IpAddr>()
            .map(|ip| SocketAddr::new(ip, port));
        at.is_ok_and(|at| TcpStream::connect_timeout(&at, wait).is_ok())
    };
    let answering = match addresses {
        [_, _, ..] => addresses.iter().find(answers),
        _ => None,
    };
    answering.or(addresses.first())
}

/// The server's numeric addresses: a literal as it is; else the name lookup's answers, IPv4 first, at most
/// [`MAX_ADDRESSES`].
fn resolve_host(host: &[u8]) -> Result<Vec<String>, String> {
    if let Ok(host) = std::str::from_utf8(host)
        && host.parse::<IpAddr>().is_ok()
    {
        return Ok(vec![host.into()]);
    }
    let name = c_string(until_nul(host)).map_err(|e| why(&e))?;
    let found = sys::resolve(&name)?;
    let (v4, v6): (Vec<_>, Vec<_>) = found.into_iter().partition(IpAddr::is_ipv4);
    let addresses = v4.iter().chain(&v6).take(MAX_ADDRESSES);
    Ok(addresses.map(IpAddr::to_string).collect())
}

/// Removes a mount point's folder, which is empty once nothing is mounted there (rmdir takes nothing else).
fn remove_folder(target: &[u8]) {
    let _ = fs::remove_dir(as_path(target));
}

/// The folder a share is mounted at, made when it is missing.
fn make_target(target: &[u8]) -> io::Result<()> {
    match DirBuilder::new().mode(0o755).create(as_path(target)) {
        Err(e) if code(&e) != EEXIST => Err(e),
        _ => Ok(()),
    }
}

/// The fake hardware's tools.
struct Tools {
    mount: Vec<u8>,
    umount: Vec<u8>,
    /// The session's root, their THIMSY_ROOT
    root: Vec<u8>,
}

impl Tools {
    /// None on a device.
    fn of(ctx: &Context) -> Option<Self> {
        ctx.fake_hw().then(|| Self {
            mount: ctx.tool("mount"),
            umount: ctx.tool("umount"),
            root: ctx.sysfs().root().to_vec(),
        })
    }

    fn spec(&self, argv: Vec<Vec<u8>>) -> SpawnSpec {
        let root = [b"THIMSY_ROOT=", &self.root[..]].concat();
        let root = (!self.root.is_empty()).then_some(root);
        SpawnSpec {
            env: root.into_iter().collect(),
            ..SpawnSpec::new(argv)
        }
    }

    /// The tool's exit status stands for the errno.
    fn mount(
        &self,
        fs_type: &str,
        source: &[u8],
        target: &[u8],
        flags: u64,
        options: &[u8],
    ) -> Result<(), i32> {
        let read_only: &[u8] = if flags & MS_RDONLY != 0 { b",ro" } else { b"" };
        let options = [options, read_only].concat();
        let (mount, fs_type) = (self.mount.clone(), fs_type.into());
        let argv = vec![
            mount,
            b"-t".into(),
            fs_type,
            b"-o".into(),
            options,
            source.into(),
            target.into(),
        ];
        let spec = SpawnSpec {
            new_session: false,
            ..self.spec(argv)
        };
        match run_wait(&spec, FAKE_TOOL_MS).0 {
            0 => Ok(()),
            status @ 1..126 => Err(status),
            _ => Err(EIO),
        }
    }

    /// Takes down everything mounted at `target`, lazily, and removes the folder.
    fn take_down(&self, target: &[u8]) -> Result<(), String> {
        let spec = self.spec(vec![self.umount.clone(), b"-l".into(), target.into()]);
        let (status, why) = run_wait(&spec, FAKE_TOOL_MS);
        remove_folder(target);
        match status {
            0 => Ok(()),
            _ => Err(why.unwrap_or_else(|| format!("umount exited {status}"))),
        }
    }
}

/// What one attempt needs, in its child.
struct Attempt {
    config: Config,
    /// /mnt/shares/<name>, as the mount table names it
    mount_point: Vec<u8>,
    /// Where to mount: the root and mount_point
    target: Vec<u8>,
    /// The root and /proc/self/mountinfo
    mount_info: Vec<u8>,
    tools: Option<Tools>,
}

/// One line to the attempt's log, its stderr.
fn say(line: impl std::fmt::Display) {
    let _ = io::stderr().write_all(format!("share-mount: {line}\n").as_bytes());
}

impl Attempt {
    /// Takes down everything mounted at the target, lazily (files that are open keep working until they are closed),
    /// and removes the folder. All of it: of two mounts on one folder the first would show again under the second. On a
    /// device umount2 can wait for minutes on a server that has gone ([`detach_aside`]), so this is only for an
    /// attempt's child.
    fn take_down(&self) -> Result<(), String> {
        if let Some(tools) = &self.tools {
            return tools.take_down(&self.target);
        }
        for _ in 0..MAX_STACKED {
            match sys::unmount(&self.target, true) {
                Ok(()) => {}
                // Nothing is mounted there (any more).
                Err(e) if matches!(code(&e), EINVAL | ENOENT) => {
                    remove_folder(&self.target);
                    return Ok(());
                }
                Err(e) => return Err(why(&e)),
            }
        }
        Err(format!("more than {MAX_STACKED} mounts on it"))
    }

    fn mount(&self, call: &MountCall) -> Result<(), i32> {
        let (source, target) = (&call.source, &self.target);
        match &self.tools {
            Some(tools) => {
                let options = redact_data(&call.data);
                tools.mount(call.fs_type, source, target, call.flags, &options)
            }
            None => {
                // The user's bytes end at a NUL, as every string of C's.
                let (source, data) = (until_nul(source), until_nul(&call.data));
                sys::mount_at(source, target, call.fs_type, call.flags, data).map_err(|e| code(&e))
            }
        }
    }

    fn run(&self) -> Mounted {
        let folder = show(&self.mount_point);
        // A mount the session lost track of (an attempt it gave up on that went through after all, one that could not
        // be taken down): it may be another server's, since the share can have been edited since. Taken down, never
        // kept as this share and never mounted over.
        let info = atomic_file::read(&self.mount_info).unwrap_or_default();
        if mount_count(&info, &self.mount_point) > 0 {
            if let Err(why) = self.take_down() {
                say(format!(
                    "cannot take down what is mounted at {folder}: {why}"
                ));
                return Err(ShareError::Failed);
            }
            say(format!("took down what was mounted at {folder}"));
        }
        if let Err(e) = make_target(&self.target) {
            say(format!("cannot make {folder}: {}", why(&e)));
            return Err(ShareError::Failed);
        }
        let result = self.connect();
        if result.is_err() {
            remove_folder(&self.target);
        }
        result
    }

    fn connect(&self) -> Mounted {
        let c = &self.config;
        let say = |line: String| say(format!("share {}: {line}", c.slot));
        let addresses = resolve_host(&c.host).map_err(|why| {
            say(format!("cannot find {}: {why}", show(&c.host)));
            ShareError::Unreachable
        })?;
        let address = first_answering(&addresses, c.service_port(), ADDRESS_WAIT);
        let address = address.map_or("", |a| a);
        let calls = mount_calls(c, address);
        if calls.is_empty() {
            say(c.problem(false).unwrap_or_default());
            return Err(ShareError::Failed);
        }
        let mut worst: Option<ShareError> = None;
        for call in &calls {
            let (what, source) = (call.what, show(&call.source));
            let Err(errno) = self.mount(call) else {
                let folder = show(&self.mount_point);
                say(format!("{what} {source} mounted at {folder}"));
                return Ok(());
            };
            let error = classify_mount_errno(c.kind, errno);
            let (why, key) = (strerror(errno), error.key());
            say(format!("{what} {source} ({address}): {why} ({key})"));
            worst = Some(worst.map_or(error, |worst| worst.more_telling(error)));
            if !try_next_call(c.kind, error) {
                break;
            }
        }
        Err(worst.unwrap_or(ShareError::Failed))
    }
}

/// One line to the attempts' log from the session itself (a thimsy-sharefs mount is made here, not in a child).
fn append_log(ctx: &Context, line: &str) {
    let file = OpenOptions::new()
        .append(true)
        .create(true)
        .mode(0o644)
        .open(as_path(&ctx.path(LOG_FILE)));
    if let Ok(mut file) = file {
        let _ = file.write_all(format!("share-mount: {line}\n").as_bytes());
    }
}

/// Signals a child's process group, or the child alone while it has not made its group yet (it does so itself after the
/// fork, so a signal right after a start would otherwise reach nobody).
fn signal_child(pid: i32, signal: i32) {
    // 0 would be this process's own group.
    if pid <= 0 {
        return;
    }
    if send_signal(-pid, signal).is_err() {
        let _ = send_signal(pid, signal);
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Phase {
    /// Until the session mounted for it
    Probing,
    /// Killed while it was Probing: never mounted for
    Cancelled,
    /// Its mount is the slot's.
    Mounted,
    /// That mount was taken down, or the attempt was reported.
    Done,
}

/// A thimsy-sharefs client, until it is reaped.
struct Client {
    slot: usize,
    pid: i32,
    mount_point: Vec<u8>,
    plan: FuseClient,
    phase: Phase,
    /// The session's copy of the opened /dev/fuse, until the mount
    fuse: Option<File>,
    /// The client's status pipe (read end, non-blocking, watched)
    status: Option<PipeReader>,
    said: Vec<u8>,
    /// The session's "go" pipe (write end)
    go: Option<PipeWriter>,
}

impl Client {
    fn close_status(&mut self, ctx: &Context) {
        if let Some(status) = self.status.take() {
            ctx.unwatch_fd(status.as_raw_fd());
        }
    }

    /// What it wrote on its status pipe.
    fn read_status(&mut self, ctx: &Context) {
        let Some(status) = &mut self.status else {
            return;
        };
        let mut buffer = [0; 256];
        loop {
            match status.read(&mut buffer) {
                Ok(n @ 1..) => {
                    self.said.extend(&buffer[..n]);
                    // Only its first line matters; a client that keeps talking is not stored.
                    let more = self.said.len().saturating_sub(4096);
                    self.said.drain(..more);
                }
                Err(e) if code(&e) == EINTR => {}
                Err(e) if code(&e) == EAGAIN => return,
                // It closed it (or ended): its exit status says the rest.
                Ok(0) | Err(_) => return self.close_status(ctx),
            }
        }
    }

    /// The client reached the server: the session mounts its file system, then lets it serve.
    fn mount(&mut self, ctx: &Context) -> Mounted {
        let target = ctx.path(&self.mount_point);
        let fuse = self.fuse.take(); // the mount holds the connection then; the client has its own copy
        let go = self.go.take();
        let mounted = make_target(&target)
            .map_err(|e| code(&e))
            .and_then(|()| self.make_mount(ctx, &target, fuse));
        let what = format!("share {}: {}", self.slot, self.plan.what);
        let (source, folder) = (show(&self.plan.source), show(&self.mount_point));
        if let Err(errno) = mounted {
            let why = strerror(errno);
            append_log(
                ctx,
                &format!("{what} {source}: the FUSE mount at {folder} failed: {why}"),
            );
            drop(go); // no "go": the client ends on its own
            self.phase = Phase::Done;
            remove_folder(&target);
            return Err(ShareError::Failed);
        }
        if let Some(mut go) = go {
            let _ = go.write(b"go\n");
        }
        self.phase = Phase::Mounted;
        append_log(ctx, &format!("{what} {source} mounted at {folder}"));
        Ok(())
    }

    fn make_mount(&self, ctx: &Context, target: &[u8], fuse: Option<File>) -> Result<(), i32> {
        let (source, flags) = (&self.plan.source, self.plan.flags);
        if let Some(tools) = Tools::of(ctx) {
            let options = fuse_mount_data(FUSE_FD);
            return tools.mount(FUSE_FS_TYPE, source, target, flags, options.as_bytes());
        }
        // Does not wait on the client: the kernel queues its first request (FUSE_INIT) on the descriptor, which the
        // client reads once it has the "go".
        let data = fuse_mount_data(fuse.as_ref().map_or(-1, |fuse| fuse.as_raw_fd()));
        sys::mount_at(until_nul(source), target, FUSE_FS_TYPE, flags, data).map_err(|e| code(&e))
    }
}

/// What a client is started with: its descriptors, and the session's ends of the pipes.
struct Pipes {
    /// The client's: /dev/fuse, the password, the status, the "go"
    theirs: [OwnedFd; 4],
    fuse: File,
    status: PipeReader,
    go: PipeWriter,
}

impl Pipes {
    fn new(fuse: &[u8], password: &[u8]) -> io::Result<Self> {
        let fuse = OpenOptions::new()
            .read(true)
            .write(true)
            .open(as_path(fuse))?;
        let (password_reader, mut password_writer) = io::pipe()?;
        let (status, status_writer) = io::pipe()?;
        let (go_reader, go) = io::pipe()?;
        // The password (at most 45 bytes, Nano's limit) fits the pipe's buffer: written whole now, and the end closed,
        // so the client reads it to its end and it never shows in an argument.
        let _ = password_writer.write_all(password);
        drop(password_writer);
        let _ = set_nonblocking(status.as_raw_fd(), true);
        Ok(Self {
            theirs: [
                fuse.try_clone()?.into(),
                password_reader.into(),
                status_writer.into(),
                go_reader.into(),
            ],
            fuse,
            status,
            go,
        })
    }
}

/// The device's (mount(2), umount2) or, with Context::fake_hw, the fake hardware's (the tool directory's mount and
/// umount).
#[derive(Default)]
pub struct SystemShareIo {
    /// By the attempt, until reaped
    clients: BTreeMap<u32, Client>,
}

impl SystemShareIo {
    fn start_client(&mut self, ctx: &Context, c: &Config, id: u32, start: Start) -> Option<i32> {
        let log = |line: String| ctx.log(format!("share {}: {line}", c.slot));
        let Some(plan) = fuse_client(c) else {
            log(c.problem(true).unwrap_or_default());
            return None;
        };
        let mount_point = c.mount_point();
        // A mount left at the folder (a client before this one that died, a session before): down first, lazily, so a
        // dead FUSE mount cannot hide the new one. The folder itself is made only once the client reached the server
        // (Client::mount), so a share that cannot connect never shows as an empty folder (CU-WEBDAV-13); an empty one
        // left by a session before goes now.
        if mount_count(&self.mount_info(ctx), &mount_point) > 0 {
            // Never mounted over
            if let Err(why) = self.unmount(ctx, &mount_point) {
                let folder = show(&mount_point);
                log(format!(
                    "cannot take down what is mounted at {folder}: {why}"
                ));
                return None;
            }
        } else {
            remove_folder(&ctx.path(&mount_point));
        }
        // Fake hardware has no FUSE: the stand-in gets /dev/null in its place.
        let fake = ctx.fake_hw();
        let fuse = if fake {
            b"/dev/null".to_vec()
        } else {
            ctx.path(DEV_FUSE)
        };
        let password = c.password.as_deref().unwrap_or_default();
        let pipes = Pipes::new(&fuse, password)
            .inspect_err(|e| log(format!("cannot start thimsy-sharefs: {}", why(e))))
            .ok()?;
        let spec = client_spec(ctx, &plan, pipes.theirs);
        let Some(pid) = start(spec) else {
            log("cannot start thimsy-sharefs".into());
            return None;
        };
        let mut client = Client {
            slot: c.slot,
            pid,
            mount_point,
            plan,
            phase: Phase::Probing,
            fuse: Some(pipes.fuse),
            status: Some(pipes.status),
            said: Vec::new(),
            go: Some(pipes.go),
        };
        let status = client.status.as_ref().map_or(-1, |s| s.as_raw_fd());
        let watched = ctx.watch_fd(status, STATUS_FD_ID + c.slot as i32, false); // a slot is 4 at most
        if watched {
            let (what, source) = (&client.plan.what, show(&client.plan.source));
            append_log(
                ctx,
                &format!(
                    "share {}: thimsy-sharefs (pid {pid}) reaching {what} {source}",
                    c.slot
                ),
            );
        } else {
            // Its "probed" would never be seen: no client rather than one that waits for nothing.
            log("cannot watch thimsy-sharefs's status".into());
            signal_child(pid, SIGKILL);
            client.phase = Phase::Done;
            (client.fuse, client.status, client.go) = (None, None, None);
        }
        self.clients.insert(id, client); // until its exit is reaped
        watched.then_some(pid)
    }
}

fn client_spec(ctx: &Context, plan: &FuseClient, theirs: [OwnedFd; 4]) -> SpawnSpec {
    let fake = ctx.fake_hw();
    let spool = ctx.path(&plan.spool_dir);
    let mut argv = vec![ctx.tool(FUSE_CLIENT_PATH)];
    argv.extend(plan.args.iter().cloned());
    for value in 1..plan.args.len() {
        if plan.args[value - 1] == b"--spool-dir" {
            argv[value + 1] = spool.clone();
        }
    }
    let numbers = [FUSE_FD, PASSWORD_FD, STATUS_FD, GO_FD];
    SpawnSpec {
        log_file: ctx.path(LOG_FILE),
        // Its own group: cancel and stop_clients signal it whole.
        new_session: true,
        pre_exec: Some(Rc::new(move || {
            // The spool folder: where the client keeps a file being written until it is sent. Leftovers of a client
            // before are its own to clear. On a device this runs as root: no link is followed, and the owner and mode
            // are set on the folder's descriptor.
            if fake {
                make_dirs(&spool, 0o755)
                    .map_err(|e| format!("cannot make {}: {}", show(&spool), why(&e)))?;
            } else {
                make_private_dir(&spool, UID_NANO, GID_NANO)?;
            }
            // Nano, with no other groups and no way back to more: the session is root, the client never is.
            match fake {
                true => Ok(()),
                false => drop_privileges(Some((UID_NANO, GID_NANO))),
            }
        })),
        files: theirs.map(Rc::new).into_iter().zip(numbers).collect(),
        ..SpawnSpec::new(argv)
    }
}

impl ShareIo for SystemShareIo {
    fn prepare_root(&mut self, ctx: &Context) -> Result<(), String> {
        let root = ctx.path(SHARES_ROOT);
        if ctx.fake_hw() {
            return make_dirs(&root, 0o755)
                .map_err(|e| format!("cannot make {}: {}", show(&root), why(&e)));
        }
        if mount_count(&self.mount_info(ctx), SHARES_ROOT.as_bytes()) > 0 {
            return Ok(());
        }
        let flags = MS_NOSUID | MS_NODEV | MS_NOEXEC;
        let options = "mode=0755,size=64k";
        sys::mount_at(b"thimsy-shares", &root, "tmpfs", flags, options).map_err(|e| {
            let hint = match code(&e) {
                ENOENT => " (the image has no /mnt/shares)",
                _ => "",
            };
            format!("tmpfs on {SHARES_ROOT}: {}{hint}", why(&e))
        })?;
        if let Err(e) = sys::mount_at(b"", &root, "", MS_SHARED, "") {
            let why = why(&e);
            ctx.log(format!(
                "cannot make {SHARES_ROOT} shared: {why} (Nano sees shares only if / is shared)"
            ));
        }
        Ok(())
    }

    fn mount_info(&self, ctx: &Context) -> Vec<u8> {
        ctx.sysfs().read_all(MOUNT_INFO).unwrap_or_default()
    }

    fn start_mount(&mut self, ctx: &Context, c: &Config, id: u32, start: Start) -> Option<i32> {
        if c.kind.uses_fuse_client() {
            return self.start_client(ctx, c, id, start);
        }
        let mount_point = c.mount_point();
        let attempt = Attempt {
            config: c.clone(),
            target: ctx.path(&mount_point),
            mount_point,
            mount_info: ctx.path(MOUNT_INFO),
            tools: Tools::of(ctx),
        };
        // Without the session's descriptors: a client's /dev/fuse kept open by another share's child would keep a dead
        // client's mount hanging instead of failing.
        let work = move || exit_code(attempt.run());
        start(SpawnSpec {
            log_file: ctx.path(LOG_FILE),
            ..SpawnSpec::of_work(["thimsy-share-mount"], work)
        })
    }

    fn child_ended(
        &mut self,
        ctx: &Context,
        slot: usize,
        id: u32,
        status: Status,
    ) -> Option<ShareEvent> {
        let result = result_of_exit(exit_code_of(status));
        let Some(mut client) = self.clients.remove(&id) else {
            return Some(ShareEvent::Done { slot, id, result });
        };
        client.close_status(ctx);
        let folder = show(&client.mount_point);
        match client.phase {
            Phase::Probing | Phase::Cancelled => {
                // It ended before the server answered: its exit code says why (it logged the rest). There is no folder
                // to remove: it is made only at the mount (Client::mount).
                let error = result.err().unwrap_or(ShareError::Failed);
                let key = error.key();
                append_log(
                    ctx,
                    &format!(
                        "share {slot}: thimsy-sharefs ended before {folder} was mounted ({key})"
                    ),
                );
                let result = Err(error);
                Some(ShareEvent::Done { slot, id, result })
            }
            Phase::Mounted => {
                // Its mount is still the slot's, and dead now (every access fails at once).
                let error = result.err();
                let how = error.map_or("exit 0", ShareError::key);
                append_log(
                    ctx,
                    &format!("share {slot}: thimsy-sharefs serving {folder} ended ({how})"),
                );
                Some(ShareEvent::Lost {
                    slot,
                    mount_point: client.mount_point,
                    error,
                })
            }
            Phase::Done => None,
        }
    }

    fn cancel(&mut self, pid: i32) {
        // A client given up on is never mounted for, even when its "probed" is read before its exit is reaped
        // (CU-WEBDAV-14). Its end is still told at the exit.
        for client in self.clients.values_mut() {
            if client.pid == pid && client.phase == Phase::Probing {
                client.phase = Phase::Cancelled;
            }
        }
        signal_child(pid, SIGKILL);
    }

    fn unmount(&mut self, ctx: &Context, mount_point: &[u8]) -> Result<(), String> {
        // The client serving it is no longer the slot's: its end is not a loss. It ends on its own once the kernel lets
        // go of the mount (its last open file closed).
        for client in self.clients.values_mut() {
            if client.mount_point == mount_point && client.phase == Phase::Mounted {
                client.phase = Phase::Done;
            }
        }
        let target = ctx.path(mount_point);
        if let Some(tools) = Tools::of(ctx) {
            return tools.take_down(&target);
        }
        let there = target.clone();
        detach_aside(
            || mount_count(&self.mount_info(ctx), mount_point),
            move || sys::unmount(&there, true).map_or_else(|e| code(&e), |()| 0),
        )?;
        remove_folder(&target);
        Ok(())
    }

    fn fuse_client_available(&self, ctx: &Context) -> bool {
        let client = ctx.tool(FUSE_CLIENT_PATH);
        sys::may(&client, sys::X_OK)
            && (ctx.fake_hw() || sys::may(&ctx.path(DEV_FUSE), sys::R_OK | sys::W_OK))
    }

    fn fd_ready(&mut self, ctx: &Context, fd: RawFd) -> Option<ShareEvent> {
        let mine = |client: &Client| client.status.as_ref().is_some_and(|s| s.as_raw_fd() == fd);
        let (id, client) = self.clients.iter_mut().find(|(_, client)| mine(client))?;
        client.read_status(ctx);
        if client.phase != Phase::Probing || !client_probed(&client.said) {
            return None;
        }
        let result = client.mount(ctx);
        Some(ShareEvent::Done {
            slot: client.slot,
            id: *id,
            result,
        })
    }

    fn stop_clients(&mut self, ctx: &Context) {
        for client in self.clients.values_mut() {
            signal_child(client.pid, SIGTERM);
            client.phase = Phase::Done; // the module has stopped: nothing more is reported
            client.close_status(ctx);
            (client.fuse, client.go) = (None, None);
        }
    }

    fn network(&self, ctx: &Context) -> NetState {
        let sysfs = ctx.sysfs();
        let state = |interface: &[u8]| {
            let file = [b"/sys/class/net/", interface, b"/operstate"].concat();
            sysfs.read_line(file).unwrap_or_default()
        };
        network_from(
            sysfs.read_all("/proc/net/route").as_deref(),
            sysfs.read_all("/proc/net/if_inet6").as_deref(),
            state,
        )
    }
}
