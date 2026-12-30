// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Programs started, waited for and given up on; pid files, /proc and what a child wrote to its log.

use std::os::unix::fs::{MetadataExt, symlink};
use std::rc::Rc;
use std::time::Duration;

use thimsy_base::process::{SIGKILL, Status, send_signal};
use thimsy_base::sys::real_user;

use crate::io::proc::*;
use crate::io::sys::{group_of, has_ended, no_longer_runs, session_of};
use crate::testing::{TempDir, text};

fn shell(script: &str) -> SpawnSpec {
    SpawnSpec::new(["sh", "-c", script])
}

fn run(spec: &SpawnSpec) -> i32 {
    run_wait(spec, 20_000).0
}

fn link(t: &TempDir, name: &str, target: &str) {
    symlink(
        thimsy_base::path(&t.at(target)),
        thimsy_base::path(&t.at(name)),
    )
    .expect(name);
}

fn exists(path: &[u8]) -> bool {
    std::fs::symlink_metadata(thimsy_base::path(path)).is_ok()
}

fn own_pid() -> i32 {
    std::process::id() as i32
}

#[test]
fn spawn_wait_and_pid_files() {
    let t = TempDir::new();
    let hello = SpawnSpec {
        env: vec!["THIMSY_X=hello".into()],
        log_file: t.at("/out.log"),
        ..shell("echo \"$THIMSY_X\"; exit 3")
    };
    assert_eq!(run(&hello), 3);
    assert_eq!(text(t.read("/out.log")), "hello\n");
    // The child gets the log and /dev/null on 0-2 only: no stray copies above 2 (cxx-correctness-3).
    let fds = SpawnSpec {
        log_file: t.at("/fds.log"),
        ..shell(
            "for f in /proc/$$/fd/*; do n=${f##*/}; [ \"$n\" -gt 2 ] && readlink \"$f\"; done; true",
        )
    };
    assert_eq!(run(&fds), 0);
    let left = text(t.read("/fds.log"));
    assert!(!left.contains("fds.log"), "{left}");
    assert!(!left.contains("/dev/null"), "{left}");
    assert_eq!(run(&SpawnSpec::new([t.at("/no-such-program")])), 127);
    let refused = SpawnSpec {
        pre_exec: Some(Rc::new(|| Err("no".into()))),
        ..SpawnSpec::new(["true"])
    };
    assert_eq!(run(&refused), 126);
    let slow = SpawnSpec::new(["sleep", "10"]);
    assert_eq!(run_wait(&slow, 100).0, 128 + 9);

    t.write("/p.pid", "1234\n");
    assert_eq!(read_pid_file(&t.at("/p.pid")), 1234);
    // Cut to 32 bits this would be somebody's number.
    t.write("/huge.pid", "4294967297\n");
    assert_eq!(read_pid_file(&t.at("/huge.pid")), 0);
    assert_eq!(read_pid_file(&t.at("/none.pid")), 0);
    assert!(alive(own_pid()));
    assert!(!alive(0));
    let program = std::env::args().next().expect("argv[0]");
    assert!(text(cmdline(own_pid(), b"")).starts_with(&program));
    assert_eq!(process_uid(own_pid(), b""), Some(real_user()));
    assert_eq!(process_uid(0, b""), None);
}

/// The kernel shares a core between sessions before it looks at nice (thimsy_base::session_weight).
#[test]
fn a_niced_childs_session_is_niced_too() {
    const FILE: &str = "/proc/self/autogroup";
    let t = TempDir::new();
    let after = |spec: &SpawnSpec| {
        t.write(FILE, "-");
        assert_eq!(run(spec), 0);
        text(t.read(FILE))
    };
    // It is there before the program runs.
    let mut s = SpawnSpec {
        env: vec![[b"W=", &t.at(FILE)[..]].concat()],
        proc_root: t.path().to_vec(),
        ..shell("test -s \"$W\"")
    };
    assert_eq!(after(&s), "-"); // not niced: the usual share, and no write
    s.nice = 10;
    assert_eq!(after(&s), "10");
    s.session_nice = 19;
    assert_eq!(after(&s), "19");
    s.new_session = false; // its parent's session, which is not its to change
    assert_eq!(after(&s), "-");
    // Before pre_exec, which drops the rights that spare it the kernel's limit of one write in 100 ms.
    s.new_session = true;
    let path = t.at(FILE);
    s.pre_exec = Some(Rc::new(move || {
        match thimsy_base::atomic_file::read(&path) {
            Ok(text) if text == b"19" => Ok(()),
            _ => Err("not yet".into()),
        }
    }));
    assert_eq!(after(&s), "19");
    s.pre_exec = None;
    s.proc_root = t.at("/none"); // a kernel without it: the program runs all the same
    assert_eq!(after(&s), "-");
}

#[test]
fn the_session_of_a_child_that_runs() {
    let t = TempDir::new();
    let ends = |pid| {
        let _ = send_signal(pid, SIGKILL);
        assert_eq!(wait_child(pid, 20_000), Waited::Ended(Status::Signaled(9)));
    };
    let mut s = SpawnSpec {
        nice: 10,
        proc_root: t.path().to_vec(),
        ..SpawnSpec::new(["sleep", "60"])
    };
    let pid = spawn(&s).expect("a child");
    for _ in 0..500 {
        if session_of(pid) == pid {
            break;
        }
        std::thread::sleep(Duration::from_millis(10));
    }
    let file = format!("/proc/{pid}/autogroup");
    assert!(!set_session_nice(pid, 19, t.path())); // no such file
    t.write(&file, "");
    assert!(set_session_nice(pid, 19, t.path()));
    assert_eq!(text(t.read(&file)), "19");
    ends(pid);
    assert!(!set_session_nice(pid, 0, t.path())); // it has gone
    assert!(!set_session_nice(0, 0, t.path()));
    // One that is still in this program's session: a write would change this program's own share.
    s.new_session = false;
    s.nice = 0;
    let in_ours = spawn(&s).expect("a child");
    t.write(&format!("/proc/{in_ours}/autogroup"), "");
    assert!(!set_session_nice(in_ours, 19, t.path()));
    ends(in_ours);
}

/// A child that does not end (stuck in a driver after a bad resume) is given up on, not waited for: run_wait's own last
/// wait, after its SIGKILL, is this one.
#[test]
fn a_child_that_does_not_end_is_left_to_the_reaper() {
    let pid = spawn(&SpawnSpec::new(["sleep", "60"])).expect("a child");
    assert_eq!(wait_child(pid, 50), Waited::TimedOut);
    assert!(alive(pid));
    let _ = send_signal(pid, SIGKILL);
    // Still ours to collect
    let end = wait_child(pid, 20_000);
    assert!(matches!(end, Waited::Ended(Status::Signaled(_))));
    assert_eq!(wait_child(pid, 20_000), Waited::NoChild); // gone: no wait at all
}

#[test]
fn a_timeout_is_said() {
    let (code, why) = run_wait(&SpawnSpec::new(["sleep", "60"]), 50);
    assert_eq!(code, 128 + 9);
    assert_eq!(why.as_deref(), Some("timed out"));
}

#[test]
fn the_last_line_of_a_log() {
    let t = TempDir::new();
    let last = |written: &str| {
        t.write("/log", written);
        text(last_log_line(&t.at("/log")))
    };
    assert_eq!(last_log_line(&t.at("/none")), b"");
    assert_eq!(last("\n \n"), "");
    assert_eq!(last("only\n"), "only");
    let error = "[uMTPrd - Error] mq_open error 22 (Invalid argument)";
    assert_eq!(
        last(&format!("[uMTPrd - Info] Version\n{error}\n\n")),
        error
    );
    let long = "x".repeat(10000);
    assert_eq!(last(&format!("{long}\nlast\tone\n")), "last one"); // only the end is read
    assert_eq!(last(&long).len(), 300);
}

/// What one launch wrote to game.log, which many launches share.
#[test]
fn log_since_a_length() {
    let t = TempDir::new();
    let log = t.at("/log");
    let since = |from, most| text(log_since(&log, from, most));
    assert_eq!(log_size(&log), 0);
    assert_eq!(since(0, 100), "");
    t.write("/log", "before\n");
    let at = log_size(&log);
    assert_eq!(at, 7);
    assert_eq!(since(at, 100), "");
    t.write("/log", "before\nafter\n");
    assert_eq!(since(at, 100), "after\n");
    assert_eq!(since(at, 3), "er\n");
    t.write("/log", "new\n"); // started anew meanwhile
    assert_eq!(since(at, 100), "new\n");
    link(&t, "/linked", "/log");
    assert_eq!(log_size(&t.at("/linked")), 0);
    assert_eq!(log_since(&t.at("/linked"), 0, 100), b"");
}

/// SpawnSpec::log_must_exist (Nano's nano.log and the direct path's game.log, in nano's own folder): the child opens
/// the log without making it, so a name removed after the session gave it is never made again by root. The output goes
/// to /dev/null instead; a log that is there is appended to.
#[test]
fn a_log_that_must_exist_is_never_made() {
    let t = TempDir::new();
    let to = |log: &str, must_exist| {
        let spec = SpawnSpec {
            log_file: t.at(log),
            log_must_exist: must_exist,
            ..shell("echo out; echo err >&2")
        };
        assert_eq!(run(&spec), 0);
    };
    to("/gone.log", true);
    assert!(!exists(&t.at("/gone.log")));
    t.write("/kept.log", "before\n");
    to("/kept.log", true);
    assert_eq!(text(t.read("/kept.log")), "before\nout\nerr\n");
    // Still never through a link: the output goes to /dev/null, the link's target is untouched and a dangling link's
    // target is not made.
    t.write("/victim", "root's\n");
    link(&t, "/linked.log", "/victim");
    to("/linked.log", true);
    assert_eq!(text(t.read("/victim")), "root's\n");
    link(&t, "/dangling.log", "/made");
    to("/dangling.log", true);
    assert!(!exists(&t.at("/made")));
    // Without the flag the log is made (padd.log, scrape.log in root's own folder).
    to("/made.log", false);
    assert_eq!(text(t.read("/made.log")), "out\nerr\n");
}

/// Only the spaces that stand for the NULs at the end go, not what an argument ends with.
#[test]
fn a_command_line_keeps_its_last_argument() {
    let t = TempDir::new();
    t.write("/proc/7/cmdline", "sh\0-c\0echo\n\0\0");
    assert_eq!(cmdline(7, t.path()), b"sh -c echo\n");
    t.write("/proc/7/cmdline", "\0\0");
    assert_eq!(cmdline(7, t.path()), b"");
}

/// A child of the session's own code ends with what it did, and holds none of the session's files.
#[test]
fn work_in_a_child() {
    let t = TempDir::new();
    let file = std::fs::File::open("/dev/null").expect("a file");
    let fd = std::os::fd::AsRawFd::as_raw_fd(&file);
    assert!(fd > 2);
    for (done, code) in [(true, 0), (false, 1)] {
        let pid = in_child(|| {
            let open = exists(format!("/proc/self/fd/{fd}").as_bytes());
            t.write("/open", if open { "yes" } else { "no" });
            done
        });
        let end = wait_child(pid.expect("a child"), 20_000);
        assert_eq!(end, Waited::Ended(Status::Exited(code)));
        assert_eq!(text(t.read("/open")), "no");
    }
    assert!(file.metadata().is_ok_and(|m| m.rdev() != 0)); // still this program's
}

/// A child that has ended is seen, and is still there to be collected.
#[test]
fn a_child_that_has_ended_is_only_looked_at() {
    let mut end = std::process::Command::new("cat")
        .stdin(std::process::Stdio::piped())
        .spawn()
        .expect("cat");
    let pid = end.id() as i32;
    assert!(!no_longer_runs(pid));
    assert_eq!(group_of(pid), group_of(0));
    drop(end.stdin.take());
    while !no_longer_runs(pid) {
        std::thread::sleep(Duration::from_millis(1));
    }
    assert!(end.wait().is_ok_and(|status| status.success()));
    assert!(no_longer_runs(pid)); // none any more
    assert_eq!(group_of(pid), -1);
}

#[test]
fn a_child_that_has_ended_is_seen_and_not_reaped() {
    let pid = spawn(&SpawnSpec::new(["sleep", "60"])).expect("a child");
    assert!(!has_ended(pid));
    assert!(!has_ended(0));
    assert!(!has_ended(-pid));
    let _ = send_signal(pid, SIGKILL);
    let ended = (0..500).any(|_| {
        std::thread::sleep(Duration::from_millis(10));
        has_ended(pid)
    });
    assert!(ended);
    assert!(has_ended(pid));
    assert_eq!(wait_child(pid, 0), Waited::Ended(Status::Signaled(9)));
    assert!(!has_ended(pid));
}
