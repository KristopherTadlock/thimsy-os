// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The shell's io on the host: the cgroup files on a fake tree of plain files, thimsy-base's packets on a real
//! socketpair and a real listening socket and its child on a real shell, the connector status files on a fake sysfs.

use std::ffi::OsStr;
use std::fs::OpenOptions;
use std::io::{Read, Write};
use std::os::fd::{AsRawFd, OwnedFd, RawFd};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::PermissionsExt;
use std::os::unix::net::UnixStream;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU32, Ordering};

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::process::{Child, Program, Wait, wait_child};
use thimsy_base::socket::{accept, listen_for_packets, peer, receive_packet, send_packet};
use thimsy_base::sys::{EAGAIN, POLLIN, PollFd, code, poll_fds, real_user};

use super::cgroup::{Cgroup, Events, game_cgroup_from_self, parse_cpu_stat, parse_events};
use super::proc::{
    self, connector_connected, connector_status_path, parse_stat_ticks, process_cpu_usec, today,
};

/// A folder of a test's own, removed with all that is in it at the test's end.
struct TempDir(PathBuf);

impl TempDir {
    fn new(name: &str) -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let number = NEXT.fetch_add(1, Ordering::Relaxed);
        let name = format!("thimsy-stage-{name}-{}-{number}", std::process::id());
        let dir = std::env::temp_dir().join(name);
        std::fs::create_dir(&dir).unwrap();
        Self(dir)
    }

    fn file(&self, name: &str) -> PathBuf {
        self.0.join(name)
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn bytes(path: &Path) -> &[u8] {
    path.as_os_str().as_bytes()
}

fn put(path: &Path, text: &str) {
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    atomic_file::write(bytes(path), text.as_bytes(), &options).unwrap();
}

fn get(path: &Path) -> String {
    let text = atomic_file::read(bytes(path)).unwrap_or_default();
    String::from_utf8(text).unwrap()
}

/// A fake game cgroup: the four files the session chowns to nano.
fn fake_cgroup() -> (TempDir, Cgroup) {
    let dir = TempDir::new("cg");
    put(&dir.file("cgroup.events"), "populated 1\nfrozen 0\n");
    put(&dir.file("cgroup.freeze"), "0\n");
    put(&dir.file("cgroup.kill"), "");
    put(&dir.file("cgroup.procs"), "");
    let cgroup = Cgroup::new(Some(bytes(&dir.0).to_vec()));
    (dir, cgroup)
}

/// How many of one descriptor become readable, or are hung up, within the time.
fn readable(fd: RawFd, timeout_ms: i32) -> usize {
    let mut fds = [PollFd {
        fd,
        events: POLLIN,
        revents: 0,
    }];
    poll_fds(&mut fds, timeout_ms).unwrap()
}

/// Runs a Python script, for the calls on SOCK_SEQPACKET sockets that neither std nor thimsy-base has.
fn python(script: &str) -> Command {
    let mut command = Command::new("python3");
    command.args(["-I", "-c", script]);
    command
}

/// socketpair(AF_UNIX, SOCK_SEQPACKET): Python makes it and passes both ends here, and none is left there.
fn packet_pair() -> (OwnedFd, OwnedFd) {
    let (ours, theirs) = UnixStream::pair().unwrap();
    let script = "import socket\n\
                  a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)\n\
                  socket.send_fds(socket.socket(fileno=0), [b'pair'], [a.fileno(), b.fileno()])\n";
    let status = python(script)
        .stdin(OwnedFd::from(theirs))
        .status()
        .unwrap();
    assert!(status.success());
    let packet = receive_packet(ours.as_raw_fd()).unwrap().unwrap();
    let [a, b] = packet.fds.try_into().unwrap();
    (a, b)
}

#[test]
fn the_games_cgroup_is_the_stages_sibling() {
    let game = |text: &str| game_cgroup_from_self(text.as_bytes());
    assert_eq!(
        game("0::/thimsy/launch-3/stage\n").as_deref(),
        Some(&b"/sys/fs/cgroup/thimsy/launch-3/game"[..])
    );
    assert_eq!(
        game("12:cpu:/x\n0::/thimsy/launch-12/stage\n").as_deref(),
        Some(&b"/sys/fs/cgroup/thimsy/launch-12/game"[..])
    );
    assert_eq!(game("0::/user.slice\n"), None);
    assert_eq!(game("0::/stage\n"), None); // not under a launch: no sibling to own
    assert_eq!(game(""), None);
}

#[test]
fn events_parse() {
    let events = parse_events(b"populated 0\nfrozen 1\n").unwrap();
    assert!(!events.populated);
    assert!(events.frozen);
    assert_eq!(parse_events(b"populated 1\n"), None);
}

#[test]
fn freeze_and_kill_write_their_files() {
    let (dir, cg) = fake_cgroup();
    assert!(cg.present());
    cg.freeze(true).unwrap();
    assert_eq!(get(&dir.file("cgroup.freeze")), "1");
    cg.freeze(false).unwrap();
    assert_eq!(get(&dir.file("cgroup.freeze")), "0");
    cg.kill().unwrap();
    assert_eq!(get(&dir.file("cgroup.kill")), "1");
    let expected = Events {
        populated: true,
        frozen: false,
    };
    assert_eq!(cg.events(), Some(expected));
}

#[test]
fn the_launchs_processor_time_is_read_from_cpu_stat() {
    assert_eq!(
        parse_cpu_stat(b"usage_usec 1234567\nuser_usec 1000000\nsystem_usec 234567\n"),
        Some(1234567)
    );
    assert_eq!(parse_cpu_stat(b"user_usec 5\nusage_usec 9\n"), Some(9));
    assert_eq!(parse_cpu_stat(b"user_usec 5\n"), None);
    assert_eq!(parse_cpu_stat(b""), None);
    let (dir, cg) = fake_cgroup();
    assert_eq!(cg.cpu_usec(), None); // no cpu.stat: the main process's own time is read instead
    put(
        &dir.file("cpu.stat"),
        "usage_usec 42\nuser_usec 40\nsystem_usec 2\n",
    );
    assert_eq!(cg.cpu_usec(), Some(42));
}

#[test]
fn a_processs_processor_time_is_read_from_its_stat() {
    // utime 7 and stime 3 are fields 14 and 15; the name may hold spaces and brackets.
    let stat = b"12 (a (b) c) S 1 12 12 0 -1 4194304 100 0 0 0 7 3 0 0 20 0 1 0 5\n";
    assert_eq!(parse_stat_ticks(stat), Some(10));
    assert_eq!(parse_stat_ticks(b"12 (flycast) S 1 12"), None);
    assert_eq!(parse_stat_ticks(b""), None);
    assert!(process_cpu_usec(std::process::id() as i32).unwrap() >= 0);
    assert_eq!(process_cpu_usec(0), None);
}

#[test]
fn a_missing_cgroup_is_not_present_and_its_writes_fail() {
    let nowhere = std::env::temp_dir().join("no-such-cgroup");
    let cg = Cgroup::new(Some(bytes(&nowhere).to_vec()));
    assert!(!cg.present());
    let err = cg.kill().unwrap_err();
    assert!(!err.is_empty());
    let none = Cgroup::new(None);
    assert!(!none.present());
}

#[test]
fn the_watch_sees_a_change_of_cgroup_events() {
    let (dir, mut cg) = fake_cgroup();
    let fd = cg.watch().unwrap();
    // Write in place (cgroupfs changes the file; a rename would replace the watched inode).
    let mut events = OpenOptions::new()
        .write(true)
        .truncate(true)
        .open(dir.file("cgroup.events"))
        .unwrap();
    events.write_all(b"populated 0\nfrozen 0\n").unwrap();
    drop(events);
    assert_eq!(readable(fd, 1000), 1);
    cg.drain_watch();
    assert_eq!(readable(fd, 0), 0);
    assert!(!cg.events().unwrap().populated);
}

#[test]
fn packets_carry_fds() {
    let (a, b) = packet_pair();
    let (mut reader, writer) = std::io::pipe().unwrap();
    send_packet(
        a.as_raw_fd(),
        b"spawn stdin stderr",
        &[reader.as_raw_fd(), writer.as_raw_fd()],
    )
    .unwrap();
    let packet = receive_packet(b.as_raw_fd()).unwrap().unwrap();
    assert_eq!(packet.text, b"spawn stdin stderr");
    let [first, second] = packet.fds.try_into().unwrap();
    // The received write end reaches the original read end.
    let mut second = std::fs::File::from(second);
    assert_eq!(second.write(b"x").unwrap(), 1);
    let mut c = [0];
    assert_eq!(reader.read(&mut c).unwrap(), 1);
    assert_eq!(&c, b"x");
    assert!(closed_at_exec(first.as_raw_fd()));
    drop((first, second, reader, writer));
    // Nothing waiting: EAGAIN; the peer gone: end of stream.
    let nothing = receive_packet(b.as_raw_fd()).unwrap_err();
    assert_eq!(code(&nothing), EAGAIN);
    drop(a);
    // A child that another test forks has a copy of `a` until its exec.
    assert_eq!(readable(b.as_raw_fd(), 1000), 1);
    assert!(receive_packet(b.as_raw_fd()).unwrap().is_none());
}

/// FD_CLOEXEC, as /proc tells it.
fn closed_at_exec(fd: RawFd) -> bool {
    let info = std::fs::read_to_string(format!("/proc/self/fdinfo/{fd}")).unwrap();
    let flags = info.lines().find_map(|line| line.strip_prefix("flags:"));
    let flags = i32::from_str_radix(flags.unwrap().trim(), 8).unwrap();
    flags & thimsy_base::sys::O_CLOEXEC != 0
}

#[test]
fn the_peer_is_this_user() {
    // A stream pair, which this process makes itself, where packet_pair's maker is Python: the kernel names the peer of
    // either kind the same way.
    let (a, _b) = UnixStream::pair().unwrap();
    let peer = peer(a.as_raw_fd()).unwrap();
    assert_eq!(peer.uid, real_user());
    assert_eq!(peer.pid, std::process::id() as i32);
}

#[test]
fn listen_accept_and_a_stale_socket_file() {
    let dir = TempDir::new("sock");
    let path = dir.file("stage.sock");
    let first = listen_for_packets(bytes(&path)).unwrap();
    drop(first); // leaves the socket file behind, as a crashed stage would
    let listening = listen_for_packets(bytes(&path)).unwrap();
    let mode = std::fs::metadata(&path).unwrap().permissions().mode();
    assert_eq!(mode & 0o777, 0o666);

    // The client sends and closes at once, as nanoplat::GamePause does: the packet is still read.
    let script = "import socket, sys\n\
                  c = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)\n\
                  c.connect(sys.argv[1])\n\
                  c.send(b'close now')\n\
                  c.close()\n";
    assert!(python(script).arg(&path).status().unwrap().success());
    assert_eq!(readable(listening.as_raw_fd(), 1000), 1);
    let a = accept(listening.as_raw_fd()).unwrap();
    let packet = receive_packet(a.as_raw_fd()).unwrap().unwrap();
    assert_eq!(packet.text, b"close now");
    assert!(receive_packet(a.as_raw_fd()).unwrap().is_none());
    // An answer to a client that has gone fails quietly (no SIGPIPE).
    assert!(send_packet(a.as_raw_fd(), b"ok", &[]).is_err());
}

#[test]
fn connector_status_on_a_fake_sysfs() {
    let root = TempDir::new("sysfs");
    let drm = root.file("class/drm");
    for name in ["card0-HDMI-A-1", "card0-HDMI-A-11", "card0-DSI-1"] {
        atomic_file::make_dirs(bytes(&drm.join(name)), 0o755).unwrap();
    }
    put(&drm.join("card0-HDMI-A-1/status"), "connected\n");
    put(&drm.join("card0-HDMI-A-11/status"), "disconnected\n");
    let path = connector_status_path(bytes(&root.0), b"HDMI-A-1").unwrap();
    let expected = drm.join("card0-HDMI-A-1/status");
    assert_eq!(path, bytes(&expected));
    assert!(connector_connected(Some(&path)));
    put(&expected, "disconnected\n");
    assert!(!connector_connected(Some(&path)));
    assert_eq!(connector_status_path(bytes(&root.0), b"DP-1"), None);
    assert!(!connector_connected(None));
}

/// Set to the file the child writes, in the run of the test below whose fd 1 is the lease.
const LOW_OUT: &str = "THIMSY_STAGE_TEST_LOW_OUT";

/// Starts a shell with `fd` as its fd 9, which writes to `out` what that is, and waits for it.
fn tell_fd_9(fd: RawFd, out: &OsStr) {
    let script = [b"readlink /proc/self/fd/9 > '", out.as_bytes(), &b"'"[..]].concat();
    let program = Program::new(&[b"/bin/sh", &b"-c"[..], &script], &[]).unwrap();
    let child = Child {
        program: &program,
        name: b"/bin/sh",
        parent: "thimsy-stage",
        log: None,
        keep: Some((fd, 9)),
    };
    let pid = child.start().unwrap();
    assert!(pid > 0);
    let (ended, _) = wait_child(pid, Wait::End).unwrap().unwrap();
    assert_eq!(ended, pid);
}

/// DUAL-1: the overlay inherits the stage's lease as fd 9, closed at an exec in the stage; the copies onto the standard
/// descriptors do not close it even when the stage's copy is a low number.
#[test]
fn the_child_keeps_one_descriptor_as_the_number_asked() {
    if let Some(out) = std::env::var_os(LOW_OUT) {
        tell_fd_9(1, &out);
        return;
    }
    let dir = TempDir::new("keep");
    let lease = dir.file("lease");
    put(&lease, "");
    let real = format!("{}\n", lease.canonicalize().unwrap().display());
    for low in [false, true] {
        let out = dir.file(if low { "out-low" } else { "out" });
        let file = std::fs::File::open(&lease).unwrap();
        if low {
            // The stage's copy on fd 1, which the child's stdout replaces: this test again, alone in a process of its
            // own, because fd 1 is every test's here.
            let name = std::thread::current().name().unwrap().to_owned();
            let status = Command::new(std::env::current_exe().unwrap())
                .args(["--exact", &name, "--nocapture"])
                .env(LOW_OUT, &out)
                .stdout(file)
                .status()
                .unwrap();
            assert!(status.success());
        } else {
            tell_fd_9(file.as_raw_fd(), out.as_os_str());
        }
        let from = if low { "from fd 1" } else { "from a high fd" };
        assert_eq!(get(&out), real, "{from}");
    }
}

#[test]
fn split_words() {
    let w = proc::split_words(b"/usr/bin/thimsy-nano  --overlay ");
    assert_eq!(w.len(), 2);
    assert_eq!(w[0], b"/usr/bin/thimsy-nano");
    assert_eq!(w[1], b"--overlay");
}

#[test]
fn today_is_a_date() {
    let d = today();
    assert_eq!(d.len(), 10);
    assert_eq!(d.as_bytes()[4], b'-');
    assert_eq!(d.as_bytes()[7], b'-');
}
