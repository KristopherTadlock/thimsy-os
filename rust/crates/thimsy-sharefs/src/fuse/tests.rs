// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Every call through the kernel and libfuse, on a mount of the fake server: whether what fuse.rs declares by hand is
//! what libfuse has. The mount is in namespaces of the test's own, so it needs no rights, but /dev/fuse and a system that
//! lets a user make namespaces: without them it is skipped, and with THIMSY_NEED_FUSE=1, as on GitHub, it fails.

use std::collections::BTreeMap;
use std::env;
use std::fs::{self, File, Permissions};
use std::io::Write;
use std::os::fd::IntoRawFd;
use std::os::unix::fs::{FileExt, MetadataExt, PermissionsExt, chown};
use std::path::{Path, PathBuf};
use std::process::Command;
use std::thread;

use thimsy_base::sys::{self, ENOENT, ENOTEMPTY};

use super::serve;
use crate::core::backend::Space;
use crate::core::tests::fs::Rig;

/// Set where the test runs again, in the namespaces.
const INSIDE: &str = "THIMSY_FUSE_TEST_INSIDE";

fn in_namespaces() -> Command {
    let mut c = Command::new("unshare");
    c.args(["--user", "--map-root-user", "--mount"]);
    c
}

#[test]
fn a_mount_answers_every_call() {
    if env::var_os(INSIDE).is_some() {
        return inside();
    }
    let namespaces = in_namespaces().arg("true").output();
    let device = File::options().read(true).write(true).open("/dev/fuse");
    if device.is_err() || !namespaces.is_ok_and(|o| o.status.success()) {
        let need = env::var_os("THIMSY_NEED_FUSE").is_some_and(|need| need == "1");
        assert!(
            !need,
            "THIMSY_NEED_FUSE=1, but no /dev/fuse or no user namespaces"
        );
        eprintln!("skipped: no /dev/fuse or no user namespaces");
        return;
    }
    let again = in_namespaces()
        .arg(env::current_exe().unwrap())
        .args([
            "--exact",
            "--nocapture",
            "fuse::tests::a_mount_answers_every_call",
        ])
        .env(INSIDE, "1")
        .output()
        .unwrap();
    let said = String::from_utf8_lossy(&again.stdout).into_owned()
        + &String::from_utf8_lossy(&again.stderr);
    assert!(again.status.success(), "{said}");
    assert!(said.contains("1 passed"), "{said}");
}

fn inside() {
    let mut rig = Rig::owned_by(false, 0, 0);
    rig.server().space = Some(Space {
        total: 5 << 30,
        available: 3 << 30,
    });
    let at = env::temp_dir().join(format!("thimsy-sharefs-mount-{}", std::process::id()));
    fs::create_dir(&at).unwrap();
    let fuse = File::options()
        .read(true)
        .write(true)
        .open("/dev/fuse")
        .unwrap();
    // As the session mounts it, but for the owner.
    let mounted = Command::new("mount")
        .args(["-i", "-t", "fuse", "share"])
        .arg(&at)
        .args([
            "-o",
            "fd=0,rootmode=40000,user_id=0,group_id=0,allow_other,default_permissions",
        ])
        .stdin(fuse.try_clone().unwrap())
        .status()
        .unwrap();
    assert!(mounted.success());
    let user = thread::spawn({
        let at = at.clone();
        move || {
            let _taken_down = TakenDown(at.clone());
            use_it(&at);
        }
    });
    // libfuse closes it.
    assert_eq!(serve(&mut rig.fs, fuse.into_raw_fd()), Ok(()));
    let used = user.join();
    fs::remove_dir(&at).unwrap();
    assert!(used.is_ok());

    let server = rig.server();
    assert_eq!(server.data("/new.sav"), "saved more");
    assert_eq!(server.data("/es_settings.xml"), "newer");
    assert_eq!(server.data("/kept/b.bin"), "aa");
    assert!(!server.has("/games") && !server.has("/new.tmp") && !server.has("/empty"));
}

/// The mount goes even when a check fails: serve would never return.
struct TakenDown(PathBuf);

impl Drop for TakenDown {
    fn drop(&mut self) {
        let _ = Command::new("umount").arg("-l").arg(&self.0).status();
    }
}

fn error<T>(r: std::io::Result<T>) -> Option<i32> {
    r.err().and_then(|e| e.raw_os_error())
}

fn use_it(at: &Path) {
    let root = fs::metadata(at).unwrap();
    assert_eq!(
        (root.mode(), root.uid(), root.gid(), root.nlink()),
        (0o040_775, 0, 0, 2)
    );
    let listed = |dir: &Path| -> BTreeMap<String, bool> {
        let entries = fs::read_dir(dir).unwrap().map(Result::unwrap);
        entries
            .map(|e| {
                (
                    e.file_name().into_string().unwrap(),
                    e.file_type().unwrap().is_dir(),
                )
            })
            .collect()
    };
    let both = [
        ("es_settings.xml".to_owned(), false),
        ("games".to_owned(), true),
    ];
    assert_eq!(listed(at), BTreeMap::from(both));

    let game = at.join("games/a.bin");
    let about = fs::metadata(&game).unwrap();
    assert_eq!(
        (about.mode(), about.len(), about.blocks()),
        (0o100_664, 600 * 1024, 1200)
    );
    assert_eq!(fs::read(&game).unwrap(), [b'a'; 600 * 1024]);
    let mut tail = [0; 8];
    let n = File::open(&game)
        .unwrap()
        .read_at(&mut tail, 600 * 1024 - 3)
        .unwrap();
    assert_eq!(&tail[..n], b"aaa");
    assert_eq!(error(fs::metadata(at.join("games/none"))), Some(ENOENT));

    // A save, as most programs do it: beside, then renamed; then more at its end.
    let mut new = File::create_new(at.join("new.tmp")).unwrap();
    new.write_all(b"saved").unwrap();
    new.sync_all().unwrap();
    drop(new);
    fs::rename(at.join("new.tmp"), at.join("new.sav")).unwrap();
    let mut more = File::options()
        .append(true)
        .open(at.join("new.sav"))
        .unwrap();
    more.write_all(b" more").unwrap();
    assert_eq!(more.metadata().unwrap().len(), 10);
    drop(more);
    fs::write(at.join("es_settings.xml"), "newer").unwrap();
    File::options()
        .write(true)
        .open(&game)
        .unwrap()
        .set_len(2)
        .unwrap();
    assert_eq!(fs::metadata(&game).unwrap().len(), 2);

    // Folders, and what the server does not keep.
    fs::create_dir(at.join("empty")).unwrap();
    fs::remove_dir(at.join("empty")).unwrap();
    assert_eq!(error(fs::remove_dir(at.join("games"))), Some(ENOTEMPTY));
    fs::set_permissions(&game, Permissions::from_mode(0o600)).unwrap();
    chown(&game, Some(0), Some(0)).unwrap();
    let old = fs::FileTimes::new().set_modified(std::time::UNIX_EPOCH);
    File::options()
        .write(true)
        .open(&game)
        .unwrap()
        .set_times(old)
        .unwrap();
    fs::rename(at.join("games"), at.join("kept")).unwrap();
    fs::rename(at.join("kept/a.bin"), at.join("kept/b.bin")).unwrap();
    fs::write(at.join("gone"), "x").unwrap();
    fs::remove_file(at.join("gone")).unwrap();
    assert_eq!(error(File::open(at.join("gone"))), Some(ENOENT));

    let settings = File::open(at.join("es_settings.xml")).unwrap();
    assert_eq!(sys::partition_room(&settings).unwrap().free, 3 << 30);
}
