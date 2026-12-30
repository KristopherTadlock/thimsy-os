// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The device's own side of the network shares: the spool folder made without following links, the network read from
//! its files, an unmount whose server has gone, a server's address picked, and, in a mount namespace of the test's own,
//! the tmpfs for the shares and the lazy unmount. The rest of it runs in tests/e2e (the attempts, the client) and
//! io/tests/privileges.rs (nano's rights).

use std::cell::Cell;
use std::fs::{self, File, Permissions};
use std::io::Read;
use std::net::TcpListener;
use std::os::fd::AsRawFd;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::time::Duration;

use thimsy_base::path;
use thimsy_base::process::{Status, Wait, wait_child};
use thimsy_base::sys::{EBUSY, EPERM, effective_ids, strerror};

use crate::core::share_mounts::*;
use crate::io::proc::{SpawnSpec, Waited, spawn, wait_child as wait_for};
use crate::io::share::*;
use crate::io::sys::{self, MS_PRIVATE, MS_REC};
use crate::testing::{FakeServices, TempDir, closed_soon, context, text};

fn mode_of(at: &[u8]) -> u32 {
    let about = fs::symlink_metadata(path(at)).expect("something there");
    about.permissions().mode() & 0o7777
}

fn set_mode(at: &[u8], mode: u32) {
    fs::set_permissions(path(at), Permissions::from_mode(mode)).expect("a mode");
}

/// Root makes a client's spool and gives it to nano (CU-WEBDAV-12). Here the user is the test's own.
#[test]
fn the_spool_folder_is_private_and_no_link_is_followed() {
    let t = TempDir::new();
    let (uid, gid) = effective_ids();
    // The temporary folder may be behind a link.
    let top = fs::canonicalize(path(t.path())).expect("its real path");
    let at = |name: &str| [top.as_os_str().as_encoded_bytes(), name.as_bytes()].concat();
    let make = |name: &str| make_private_dir(&at(name), uid, gid);
    let spool = at("/.cache/thimsy-sharefs/3");
    assert_eq!(make("/.cache/thimsy-sharefs/3"), Ok(()));
    assert_eq!(mode_of(&spool), 0o700);
    set_mode(&spool, 0o777);
    assert_eq!(make("/.cache/thimsy-sharefs/3"), Ok(())); // one left open is closed again
    assert_eq!(mode_of(&spool), 0o700);

    // A link planted as the folder, or on the way to it.
    let victim = at("/victim");
    fs::create_dir(path(&victim)).unwrap();
    set_mode(&victim, 0o755);
    for (link, spool) in [
        ("/.cache/thimsy-sharefs/4", "/.cache/thimsy-sharefs/4"),
        ("/linked", "/linked/3"),
    ] {
        symlink(path(&victim), path(&at(link))).unwrap();
        let why = make(spool).unwrap_err();
        assert!(why.contains("is a link"), "{why}");
    }
    assert!(!path(&at("/victim/3")).exists());
    assert_eq!(mode_of(&victim), 0o755);
    // A file in the way, a way out, a path that is not absolute.
    fs::write(path(&at("/file")), "x").unwrap();
    assert!(make("/file").is_err());
    assert!(make("/.cache/../out").is_err());
    assert!(!path(&at("/out")).exists());
    assert!(make_private_dir(b"spool", uid, gid).is_err());
}

#[test]
fn the_network_from_its_files() {
    let (rig, ctx) = context(FakeServices::new("{}", ""));
    let network = || SystemShareIo::default().network(&ctx);
    assert_eq!(network(), NetState::Unknown);
    rig.write(
        "/proc/net/route",
        "Iface\tDestination\tGateway \tFlags\nwlan0\t00000000\t0101A8C0\t0003\n",
    );
    rig.write("/sys/class/net/wlan0/operstate", "up\n");
    assert_eq!(network(), NetState::Up);
    rig.write("/sys/class/net/wlan0/operstate", "down\n");
    assert_eq!(network(), NetState::Down);
    // IPv6 alone, through another interface.
    rig.write(
        "/proc/net/if_inet6",
        "20010db8000000000000000000000001 03 40 00 00    eth0\n",
    );
    assert_eq!(network(), NetState::Up);
}

/// Wi-Fi went away under a mounted SMB share: the unmount's goodbye to the server lasts minutes. The mount is off the
/// folder at once, and the session goes on while the child still waits.
#[test]
fn an_unmount_does_not_wait_for_a_server_that_has_gone() {
    let t = TempDir::new();
    t.write("/mounted", "x");
    let (mounted, answered, child) = (t.at("/mounted"), t.at("/answered"), t.at("/child"));
    let held = File::open("/dev/null").unwrap();
    let held_number = held.as_raw_fd();
    let detach = {
        let (mounted, answered, child) = (mounted.clone(), answered.clone(), child.clone());
        move || {
            // It lives on for minutes: it must not keep a client's descriptors open.
            if path(format!("/proc/self/fd/{held_number}").as_bytes()).exists() {
                return EBUSY;
            }
            let _ = fs::write(path(&child), std::process::id().to_string());
            let _ = fs::remove_file(path(&mounted));
            for _ in 0..1000 {
                if path(&answered).exists() {
                    break;
                }
                std::thread::sleep(Duration::from_millis(20));
            }
            0
        }
    };
    let there = || usize::from(path(&mounted).exists());
    assert_eq!(detach_aside(there, detach), Ok(()));
    let pid = text(t.read("/child")).parse().expect("the child's number");
    let ended = wait_child(pid, Wait::Now).unwrap();
    assert!(
        ended.is_none(),
        "the child has ended: the unmount waited for it"
    );
    t.write("/answered", "x");
    assert!(wait_child(pid, Wait::End).unwrap().is_some());
    drop(held);
}

#[test]
fn an_unmount_the_kernel_refuses_says_why() {
    assert_eq!(detach_aside(|| 1, || EPERM), Err(strerror(EPERM)));
    // Nothing mounted: nothing to do, and no child for it.
    let t = TempDir::new();
    let started = t.at("/started");
    let detach = move || {
        let _ = File::create(path(&started));
        EPERM
    };
    let looks = Cell::new(0);
    let mounts = || {
        looks.set(looks.get() + 1);
        0
    };
    assert_eq!(detach_aside(mounts, detach), Ok(()));
    assert_eq!(looks.get(), 1);
    assert!(t.read("/started").is_empty() && !path(&t.at("/started")).exists());
}

/// A name with two addresses, of which the first is another network's or an old one.
#[test]
fn the_servers_address_that_answers_is_taken() {
    let server = TcpListener::bind("127.0.0.1:0").unwrap();
    let port = server.local_addr().unwrap().port();
    let first = |addresses: &[&str]| {
        let addresses: Vec<String> = addresses.iter().map(|a| a.to_string()).collect();
        first_answering(&addresses, port, Duration::from_secs(2)).cloned()
    };
    // 127.0.0.2 is this computer too, but the server listens on 127.0.0.1 alone.
    let listening = Some("127.0.0.1".to_string());
    assert_eq!(first(&["127.0.0.2", "127.0.0.1"]), listening);
    assert_eq!(first(&["::1", "127.0.0.1"]), listening);
    assert_eq!(first(&["127.0.0.1", "127.0.0.2"]), listening);
    drop(server);
    // None answers: the first, whose mount then gives the error to show.
    let first_of_none = || first(&["127.0.0.2", "127.0.0.1"]).unwrap() == "127.0.0.2";
    assert!(closed_soon(first_of_none));
    assert_eq!(first(&["192.0.2.1"]).unwrap(), "192.0.2.1");
    assert_eq!(first(&[]), None);
}

/// Root of its own user and mount namespace, in which /mnt is an empty tmpfs with the image's empty /mnt/shares.
/// Nothing mounted here is seen outside it, and it ends with the child.
fn own_namespace() -> std::io::Result<()> {
    let (uid, gid) = effective_ids();
    sys::own_user_and_mount_namespace()?;
    fs::write("/proc/self/setgroups", "deny")?;
    fs::write("/proc/self/uid_map", format!("0 {uid} 1"))?;
    fs::write("/proc/self/gid_map", format!("0 {gid} 1"))?;
    sys::mount_at(b"", b"/", "", MS_REC | MS_PRIVATE, "")?;
    sys::mount_at(b"thimsy-test", b"/mnt", "tmpfs", 0, "mode=0755,size=1m")?;
    fs::create_dir(SHARES_ROOT)
}

/// The mount table's lines for a mount point.
fn mount_lines(info: &[u8], at: &str) -> Vec<String> {
    let info = text(info);
    let lines = info.lines().filter(|l| l.contains(&format!(" {at} ")));
    lines.map(Into::into).collect()
}

/// The number of the check that failed, with why.
fn check_the_shares_root() -> Result<(), String> {
    const NAS: &str = "/mnt/shares/NAS";
    let (_rig, ctx) = context(FakeServices::of_this_computer());
    let mut io = SystemShareIo::default();
    let need = |holds: bool, what: &str| if holds { Ok(()) } else { Err(what.to_string()) };
    let mounted = |io: &SystemShareIo, at: &str| mount_count(&io.mount_info(&ctx), at.as_bytes());
    let mount = |source: &str, at: &str| {
        sys::mount_at(source.as_bytes(), at.as_bytes(), "tmpfs", 0, "").map_err(|e| e.to_string())
    };
    let make = |at: &str| fs::create_dir(at).map_err(|e| format!("{at}: {e}"));

    io.prepare_root(&ctx)?;
    let root = mount_lines(&io.mount_info(&ctx), SHARES_ROOT);
    need(root.len() == 1, "one tmpfs")?;
    need(root[0].contains("nosuid,nodev,noexec"), &root[0])?;
    need(root[0].contains(" shared:"), "Nano's namespace sees it")?;
    io.prepare_root(&ctx)?;
    // Never a second one over the shares mounted under the first.
    need(mounted(&io, SHARES_ROOT) == 1, "still one tmpfs")?;
    // A share with a file open, and a mount beside the shares that is not ours.
    make(NAS)?;
    mount("a", NAS)?;
    make("/mnt/card")?;
    mount("b", "/mnt/card")?;
    let save = format!("{NAS}/save");
    fs::write(&save, "data").map_err(|e| e.to_string())?;
    let mut open = File::open(&save).map_err(|e| e.to_string())?;
    io.unmount(&ctx, NAS.as_bytes())?;
    let gone = |io: &SystemShareIo| !path(NAS.as_bytes()).exists() && mounted(io, NAS) == 0;
    need(gone(&io), "the share is down")?;
    let mut said = String::new();
    let read = open.read_to_string(&mut said);
    need(read.is_ok() && said == "data", "an open file is kept")?;
    // Nothing there any more, and a folder that is no mount: both are what was asked for.
    io.unmount(&ctx, NAS.as_bytes())?;
    make(NAS)?;
    io.unmount(&ctx, NAS.as_bytes())?;
    need(gone(&io), "an empty folder goes")?;
    let others = mounted(&io, "/mnt/card") > 0 && mounted(&io, SHARES_ROOT) > 0;
    need(others, "the other mounts stay")?;
    // Two mounts on one folder: the first must not show again once the share is off.
    make(NAS)?;
    mount("old", NAS)?;
    mount("new", NAS)?;
    io.unmount(&ctx, NAS.as_bytes())?;
    need(gone(&io), "both mounts go")
}

/// The device's own mounts, made by the kernel in a namespace of the test's own.
#[test]
fn the_shares_root_and_the_lazy_unmount() {
    const NO_NAMESPACE: i32 = 77;
    let t = TempDir::new();
    let work = || {
        if own_namespace().is_err() {
            return NO_NAMESPACE;
        }
        match check_the_shares_root() {
            Ok(()) => 0,
            Err(why) => {
                eprintln!("{why}");
                1
            }
        }
    };
    let spec = SpawnSpec {
        log_file: t.at("/log"),
        ..SpawnSpec::of_work(["the check"], work)
    };
    let pid = spawn(&spec).expect("a child");
    match wait_for(pid, 20_000) {
        Waited::Ended(Status::Exited(0)) => {}
        Waited::Ended(Status::Exited(NO_NAMESPACE)) => {
            let needed = std::env::var_os("THIMSY_NEED_USERNS").is_some_and(|v| v == "1");
            assert!(
                !needed,
                "THIMSY_NEED_USERNS=1, but no user namespace to mount in"
            );
            eprintln!(
                "skipped: the kernel or AppArmor refuses user namespaces to mount in to this user"
            );
        }
        end => panic!("{end:?}: {}", text(t.read("/log"))),
    }
}
