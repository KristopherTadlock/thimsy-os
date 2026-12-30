// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The launches' and the helpers' cgroups on the fake tree.

use thimsy_base::sys::{ENOENT, code};

use crate::io::cgroup::*;
use crate::testing::{TempDir, text};

const MOUNT: &str = "/sys/fs/cgroup";

fn tree(t: &TempDir) -> CgroupTree {
    let tree = CgroupTree::new(t.at(MOUNT), true);
    let mounted = tree.ensure_mounted(&t.at("/proc/self/mounts"));
    assert_eq!(mounted, Ok(()));
    tree
}

fn is_dir(path: &[u8]) -> bool {
    thimsy_base::path(path).is_dir()
}

fn read(dir: &[u8], file: &str) -> Option<String> {
    let path = [dir, b"/", file.as_bytes()].concat();
    thimsy_base::atomic_file::read(&path).ok().map(text)
}

#[test]
fn the_fake_tree() {
    let t = TempDir::new();
    let tree = tree(&t);
    let (stage, game) = (tree.stage_dir(3), tree.game_dir(3));
    assert_eq!(tree.make_launch(3, None), Ok(()));
    assert_eq!(read(&stage, "memory.swap.max"), None); // no memory controller
    assert!(is_dir(&stage) && is_dir(&game));
    let again = tree.make_launch(3, None).expect_err("it exists");
    assert!(again.ends_with("launch-3 exists already"), "{again}"); // left alone
    assert!(is_dir(&game));
    assert_eq!(tree.events(&game), Some(CgroupEvents::default()));
    assert_eq!(tree.freeze(&game, true), Ok(()));
    assert_eq!(read(&game, "cgroup.freeze").as_deref(), Some("1"));
    assert!(tree.events(&game).is_some_and(|e| e.frozen));
    let launch = tree.launch_dir(3);
    assert_eq!(tree.kill(&launch), Ok(()));
    assert_eq!(read(&launch, "cgroup.kill").as_deref(), Some("1"));
    t.write(
        "/sys/fs/cgroup/thimsy/launch-3/game/cgroup.procs",
        "12\n34\n",
    );
    assert_eq!(tree.procs(&game), [12, 34]);
    assert_eq!(tree.make_launch(10, None), Ok(()));
    assert_eq!(tree.launches(), [3, 10]);
    assert_eq!(tree.remove_launch(3), Ok(()));
    assert!(!is_dir(&launch));
    assert_eq!(tree.launches(), [10]);
    // The child's join writes "0" into the cgroup's cgroup.procs.
    let game = tree.game_dir(10);
    assert!(join_self(&[&game[..], b"/cgroup.procs"].concat()).is_ok());
    assert_eq!(read(&game, "cgroup.procs").as_deref(), Some("0"));
    // With the memory controller the stage and the Quick Menu stay in memory; the game's may go.
    t.write("/sys/fs/cgroup/cgroup.controllers", "cpu io memory pids\n");
    assert_eq!(tree.make_launch(11, None), Ok(()));
    let swap = |dir: Vec<u8>| read(&dir, "memory.swap.max");
    assert_eq!(swap(tree.stage_dir(11)).as_deref(), Some("0"));
    assert_eq!(swap(tree.game_dir(11)), None);
    assert_eq!(swap(tree.launch_dir(11)), None);
    assert_eq!(tree.remove_launch(11), Ok(()));
    // From outside, the pid; a cgroup that is not there says why.
    assert!(move_in(&game, 4321).is_ok());
    assert_eq!(read(&game, "cgroup.procs").as_deref(), Some("4321"));
    let gone = move_in(&tree.game_dir(11), 4321).expect_err("no such cgroup");
    assert_eq!(code(&gone), ENOENT);
}

#[test]
fn parsing() {
    let events = parse_events(b"populated 1\nfrozen 0\n");
    let populated = CgroupEvents {
        populated: true,
        frozen: false,
    };
    assert_eq!(events, Some(populated));
    assert_eq!(parse_events(b"nothing 1\n"), None);
    assert_eq!(launch_number(b"launch-12"), Some(12));
    for none in ["launch-", "launch-1x", "stage", "launch-0"] {
        assert_eq!(launch_number(none.as_bytes()), None, "{none}");
    }
}

#[test]
fn a_helper_is_made_with_memory_max_when_the_controller_is_there() {
    const LIMIT: u64 = 128 << 20;
    let t = TempDir::new();
    let tree = tree(&t);
    let helper = tree.helper_dir("shaderc");
    // No memory controller in cgroup.controllers
    assert_eq!(tree.make_helper("shaderc", LIMIT), Ok(false));
    assert_eq!(tree.oom_kills(&helper), Some(0));

    t.write("/sys/fs/cgroup/cgroup.controllers", "cpu io memory pids\n");
    // The old one is replaced.
    assert_eq!(tree.make_helper("shaderc", LIMIT), Ok(true));
    assert_eq!(read(&helper, "memory.max"), Some(LIMIT.to_string()));
    t.write(
        "/sys/fs/cgroup/thimsy/shaderc/memory.events",
        "low 0\nhigh 0\nmax 4\noom 1\noom_kill 1\n",
    );
    assert_eq!(tree.oom_kills(&helper), Some(1));
    // Not a launch.
    assert!(tree.launches().is_empty());

    assert_eq!(tree.remove_dir(&helper), Ok(()));
    assert!(!is_dir(&helper));
    assert_eq!(tree.oom_kills(&helper), None);
}

#[test]
fn a_helper_with_a_launchs_name_or_a_path_is_refused() {
    let t = TempDir::new();
    let tree = tree(&t);
    for name in ["launch-3", "a/b", ""] {
        assert!(tree.make_helper(name, 1).is_err(), "{name}");
    }
}

/// What is mounted there already: cgroup v2 is taken, anything else is refused and left alone.
#[test]
fn another_file_system_at_the_mount_point_is_refused() {
    let t = TempDir::new();
    let tree = CgroupTree::new("/sys/fs/cgroup", false);
    let with = |mounts: &str| {
        t.write("/mounts", mounts);
        tree.ensure_mounted(&t.at("/mounts"))
    };
    let v1 = "cgroup /sys/fs/cgroup tmpfs rw 0 0\n";
    let v2 = "cgroup2 /sys/fs/cgroup cgroup2 rw 0 0\nproc /proc proc rw 0 0\n";
    let why = "/sys/fs/cgroup holds a tmpfs mount, not cgroup2 (a cgroup v1 layout?)";
    assert_eq!(with(v1), Err(why.into()));
    assert_eq!(with(&format!("{v1}{v2}")), Ok(()));
    assert_eq!(with(&format!("{v2}{v1}")), Err(why.into()));
}
