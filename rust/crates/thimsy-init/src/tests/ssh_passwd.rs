// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What must not become root's password, and what must not be written. linux/tests/test_rcs.py runs the program itself,
//! with a real SHA-512 crypt.

use std::io::Write;
use std::os::fd::OwnedFd;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::PathBuf;
use std::process::Command;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};

use super::{World, make_script};
use crate::ssh_passwd::{Mode, change, parse};

const FOLDER: &str = "/storage/.config/thimsy/ssh";
const HASH: &str = "/storage/.config/thimsy/ssh/root.hash";
const D50: &str = "/etc/init.d/deferred/D50ssh";

/// Stands in for BusyBox's: a sum in the place of the hash, and a line cut where it cuts one.
const CRYPTPW: &str = r#"
salt=fresh
[ "${3:-}" = -S ] && salt=$4
sum=$(head -n 1 | tr '\r\000' '\n\n' | head -n 1 | cksum)
printf '$6$%s$%s\n' "$salt" "${sum%% *}""#;

/// The sum of "thimsy" and a line's end.
const PUBLIC: &str = "$6$ThimsyDefault$1723455516";

fn device() -> World {
    let world = World::new("passwd");
    world.tool("cryptpw", CRYPTPW);
    world.write(D50, "");
    let script = format!(
        "echo \"$1\" >> \"{}\"\nexit 0\nDEFAULT_HASH='{PUBLIC}'",
        world.path("/d50").display()
    );
    make_script(&world.path(D50), &script);
    world
}

fn give(world: &World, mode: Mode, input: &[u8]) -> Result<&'static str, String> {
    let (reader, mut writer) = std::io::pipe().unwrap();
    let input = input.to_vec();
    let thread = std::thread::spawn(move || drop(writer.write_all(&input)));
    let result = change(&world.root(), mode, OwnedFd::from(reader));
    thread.join().unwrap();
    result.map_err(|refusal| {
        // Nano tells the user to choose another password by this alone.
        let status = if refusal.why.contains("is public") {
            3
        } else {
            1
        };
        assert_eq!(refusal.status, status, "{}", refusal.why);
        refusal.why
    })
}

fn set(world: &World, password: &[u8]) -> Result<&'static str, String> {
    give(world, Mode::Stdin, password)
}

/// Every name in the folder, without the program's own numbers.
fn names(world: &World) -> Vec<String> {
    let Ok(entries) = std::fs::read_dir(world.path(FOLDER)) else {
        return Vec::new();
    };
    let mut names: Vec<_> = entries
        .map(|entry| entry.unwrap().file_name().into_string().unwrap())
        .collect();
    names.sort_unstable();
    names
}

fn mode_of(path: PathBuf) -> u32 {
    std::fs::metadata(path).unwrap().permissions().mode() & 0o7777
}

#[test]
fn a_password_becomes_a_hash_of_roots_own() {
    let world = device();
    assert_eq!(set(&world, b"first\nrest"), Ok("SSH password changed"));
    let first = world.read(HASH);
    assert!(first.starts_with("$6$fresh$") && first.ends_with('\n'));
    assert_eq!(mode_of(world.path(HASH)), 0o600);
    assert_eq!(mode_of(world.path(FOLDER)), 0o700);
    assert_eq!(names(&world), ["root.hash"]);
    assert_eq!(world.read("/d50"), "password\n");
    assert_eq!(set(&world, b"second"), Ok("SSH password changed")); // no line's end
    assert_ne!(world.read(HASH), first);
    assert_eq!(
        give(&world, Mode::Default, b""),
        Ok("SSH password removed: only a key logs in")
    );
    assert_eq!(names(&world), [""; 0]);
    assert_eq!(world.read("/d50").lines().count(), 3);
}

#[test]
fn the_folder_is_closed_again() {
    let world = device();
    world.folder(FOLDER);
    std::fs::set_permissions(world.path(FOLDER), PermissionsExt::from_mode(0o2777)).unwrap();
    set(&world, b"x\n").unwrap();
    assert_eq!(mode_of(world.path(FOLDER)), 0o700);
}

#[test]
fn hostile_passwords_change_nothing() {
    let world = device();
    set(&world, b"first\n").unwrap();
    let old = world.read(HASH);
    let long = [b'x'; 101];
    let two_bytes = "\u{e9}".repeat(51);
    let line = [&[b'x'; 100_000][..], b"\r\n"].concat();
    let too_long = "longer than the 100 bytes SSH takes";
    let cases: [(&[u8], &str); 12] = [
        (b"", "no password on stdin"),
        (b"\n", "the password is empty"),
        (b"\nsecond\n", "the password is empty"),
        // cryptpw would take what is before it: here nothing, and root would have an empty password.
        (b"\rsecond\n", "a carriage return or a NUL"),
        (b"\0second\n", "a carriage return or a NUL"),
        (b"second\r\n", "a carriage return or a NUL"),
        (b"sec\0ond", "a carriage return or a NUL"),
        (&long, too_long),
        (two_bytes.as_bytes(), too_long),
        (&line, too_long),
        (b"thimsy\n", "that password is public"),
        (b"thimsy", "that password is public"),
    ];
    for (password, why) in cases {
        let answer = set(&world, password).unwrap_err();
        assert!(answer.contains(why), "{password:?}: {answer}");
        assert_eq!(world.read(HASH), old);
        assert_eq!(names(&world), ["root.hash"]);
    }
    assert_eq!(world.read("/d50"), "password\n"); // the first one's
    // At the limit, and any other byte.
    assert!(set(&world, &long[1..]).is_ok());
    assert!(set(&world, b"\xff\xfe $(reboot) `x` ':\"\\ \x07\x1b\t%s\n").is_ok());
    assert!(set(&world, b" ").is_ok());
}

#[test]
fn a_dev_image_forgets_for_the_public_password() {
    let world = device();
    world.write(
        "/usr/share/thimsy/build.props",
        "ro.thimsy.build.type=dev\n",
    );
    set(&world, b"first\n").unwrap();
    assert_eq!(
        set(&world, b"thimsy\n"),
        Ok("SSH password: back to the default")
    );
    assert_eq!(names(&world), [""; 0]);
}

#[test]
fn a_public_password_that_cannot_be_told_stops_it() {
    let world = device();
    let good = std::fs::read_to_string(world.path(D50)).unwrap();
    for line in [
        "",
        "DEFAULT_HASH=''",
        "DEFAULT_HASH='$6$'",
        "DEFAULT_HASH='$6$$x'",
        "DEFAULT_HASH='$6$salt$'",
        "DEFAULT_HASH='$5$salt$x'",
        "DEFAULT_HASH='$6$salt$x:y'",
        "DEFAULT_HASH=$6$salt$x",
        " DEFAULT_HASH='$6$salt$x'",
        "DEFAULT_HASH='$6$salt$x'; x",
    ] {
        let line = good.replace(&format!("DEFAULT_HASH='{PUBLIC}'"), line);
        world.write(D50, line);
        let answer = set(&world, b"second\n").unwrap_err();
        assert!(answer.contains("names no public password"), "{answer}");
    }
    world.write(D50, good.trim_end()); // cut in its last line
    assert!(set(&world, b"second\n").is_err());
    std::fs::remove_file(world.path(D50)).unwrap();
    assert!(set(&world, b"second\n").is_err());
    assert_eq!(names(&world), [""; 0]);
}

#[test]
fn what_cryptpw_says_must_be_a_hash() {
    let world = device();
    set(&world, b"first\n").unwrap();
    let old = world.read(HASH);
    // For the comparison (-S) it works, so that the answer is about the hash to be kept.
    let says = |what: &str| {
        let script = format!("if [ \"${{3:-}}\" = -S ]; then {CRYPTPW}\nelse\n{what}\nfi");
        world.tool("cryptpw", &script);
        let answer = set(&world, b"second\n").unwrap_err();
        assert_eq!(world.read(HASH), old, "{what}");
        answer
    };
    for what in ["exit 1", "kill -9 $$", "printf '$6$salt$digest\\n'; exit 3"] {
        assert_eq!(says(what), "cryptpw failed; nothing changed", "{what}");
    }
    for what in [
        ":",
        "echo",
        "printf '$1$salt$digest\\n'",
        "printf 'x$6$salt$digest\\n'",
    ] {
        assert!(says(what).contains("no SHA-512 hash"), "{what}");
    }
    for what in [
        "printf '$6$'",
        "printf '$6$$digest'",
        "printf '$6$salt$'",
        "printf '$6$salt$dig:est'",
        "printf '$6$salt$dig\\nroot::0:0:::::'",
        "printf '$6$salt$dig\\000est'",
        "printf '$6$salt$dig est'",
        "printf '$6$salt$dig\\377est'",
    ] {
        assert!(says(what).contains("an unexpected hash"), "{what}");
    }
    // One that ignores -S: the public password could not be told any more.
    world.tool("cryptpw", "cat > /dev/null; printf '$6$fresh$digest\\n'");
    let answer = set(&world, b"thimsy\n").unwrap_err();
    assert!(answer.contains("did not take the salt"), "{answer}");
    // One that reads nothing, given more than a pipe holds at once would be a SIGPIPE's end in a shell.
    world.tool("cryptpw", "exec <&-; exit 1");
    let answer = set(&world, &[b'x'; 100]).unwrap_err();
    assert_eq!(answer, "cryptpw failed; nothing changed");
    std::fs::remove_file(world.tools().join("cryptpw")).unwrap();
    if Command::new("cryptpw").arg("--help").output().is_err() {
        assert_eq!(set(&world, b"x\n").unwrap_err(), answer);
    }
    assert_eq!(world.read(HASH), old);
}

#[test]
fn links_and_other_files_are_not_written_through() {
    let world = device();
    world.write("/victim", "keep");
    world.folder("/elsewhere");
    world.write("/elsewhere/root.hash", "keep");
    world.folder("/storage/.config/thimsy");
    let folder = world.path(FOLDER);
    let refused = |modes: &[Mode], why: &str| {
        for mode in modes {
            let answer = give(&world, *mode, b"second\n").unwrap_err();
            assert!(answer.contains(why), "{mode:?}: {answer}");
        }
        assert_eq!(world.read("/victim"), "keep");
        assert_eq!(world.read("/elsewhere/root.hash"), "keep");
        assert_eq!(
            std::fs::read_dir(world.path("/elsewhere")).unwrap().count(),
            1
        );
    };
    const BOTH: [Mode; 2] = [Mode::Stdin, Mode::Default];
    symlink(world.path("/elsewhere"), &folder).unwrap();
    refused(&[Mode::Stdin], "is a link; nothing changed");
    refused(&[Mode::Default], "is not root's own folder");
    std::fs::remove_file(&folder).unwrap();
    symlink(world.path("/nowhere"), &folder).unwrap();
    refused(&[Mode::Stdin], "is a link; nothing changed");
    refused(&[Mode::Default], "is not root's own folder");
    assert!(!world.path("/nowhere").exists());
    std::fs::remove_file(&folder).unwrap();
    std::fs::write(&folder, "").unwrap();
    refused(&BOTH, "is not root's own folder");
    std::fs::remove_file(&folder).unwrap();
    if thimsy_base::sys::effective_ids().0 == 0 {
        std::fs::create_dir(&folder).unwrap();
        std::os::unix::fs::chown(&folder, Some(1000), Some(1000)).unwrap();
        refused(&BOTH, "is not root's own folder");
        std::fs::remove_dir(&folder).unwrap();
    }

    std::fs::create_dir(&folder).unwrap();
    let file = world.path(HASH);
    symlink(world.path("/victim"), &file).unwrap();
    refused(&[Mode::Stdin], "root.hash is a link; nothing changed");
    assert!(give(&world, Mode::Default, b"").is_ok()); // the link itself goes
    assert_eq!(
        (names(&world).len(), &world.read("/victim")[..]),
        (0, "keep")
    );
    std::fs::create_dir(&file).unwrap();
    refused(&[Mode::Stdin], "nothing changed"); // mv would have moved the hash into it
    refused(&[Mode::Default], "could not remove");
    assert_eq!(names(&world), ["root.hash"]);
    std::fs::remove_dir(&file).unwrap();
    // A FIFO is replaced, not opened.
    let made = Command::new("mkfifo").arg(&file).status();
    assert!(made.unwrap().success());
    assert!(set(&world, b"second\n").is_ok());
    assert!(world.read(HASH).starts_with("$6$"));
}

#[test]
fn a_cut_before_the_rename_leaves_the_old_hash() {
    let world = device();
    set(&world, b"first\n").unwrap();
    let old = world.read(HASH);
    let here = world.path(FOLDER).into_os_string().into_encoded_bytes();
    // The hook is the whole process's: other tests write meanwhile.
    thimsy_base::atomic_file::set_test_hook(Some(Arc::new(move |temp: &[u8]| {
        if temp.starts_with(&here) {
            std::panic::resume_unwind(Box::new("the power goes"));
        }
    })));
    let cut = catch_unwind(AssertUnwindSafe(|| set(&world, b"second\n")));
    thimsy_base::atomic_file::set_test_hook(None);
    assert!(cut.is_err());
    assert_eq!(world.read(HASH), old);
    assert_eq!(names(&world).len(), 2, "the temporary file is still there");
    // One cut in the middle of its write, and the shell program's.
    world.write(&format!("{FOLDER}/.root.hash.tmp.1.0"), "$6$fre");
    world.write(&format!("{FOLDER}/root.hash.new"), "$6$fre");
    assert_eq!(set(&world, b"second\n"), Ok("SSH password changed"));
    assert_ne!(world.read(HASH), old);
    assert_eq!(names(&world), ["root.hash"]);
}

#[test]
fn a_folder_that_cannot_be_made_is_said() {
    if thimsy_base::sys::effective_ids().0 == 0 {
        return; // root makes it all the same
    }
    let world = device();
    world.folder("/storage/.config/thimsy");
    let config = world.path("/storage/.config/thimsy");
    std::fs::set_permissions(&config, PermissionsExt::from_mode(0o500)).unwrap();
    let answer = set(&world, b"second\n").unwrap_err();
    std::fs::set_permissions(&config, PermissionsExt::from_mode(0o700)).unwrap();
    assert!(answer.contains("could not make"), "{answer}");
}

#[test]
fn two_at_once_leave_one_whole_hash() {
    let world = device();
    set(&world, b"first\n").unwrap();
    let done = AtomicBool::new(false);
    std::thread::scope(|scope| {
        let reader = scope.spawn(|| {
            while !done.load(Ordering::Relaxed) {
                let text = world.read(HASH);
                assert!(
                    text.starts_with("$6$fresh$") && text.ends_with('\n'),
                    "{text:?}"
                );
            }
        });
        let writers: Vec<_> = (0..4)
            .map(|n| {
                let world = &world;
                scope.spawn(move || {
                    for round in 0..5 {
                        let password = format!("password {n} {round}\n");
                        assert!(set(world, password.as_bytes()).is_ok());
                    }
                })
            })
            .collect();
        for writer in writers {
            writer.join().unwrap();
        }
        done.store(true, Ordering::Relaxed);
        reader.join().unwrap();
    });
    assert_eq!(names(&world), ["root.hash"]);
}

/// The name turns into a link and back while passwords are set: what the link names is never written.
#[test]
fn a_name_that_changes_meanwhile_is_not_followed() {
    let world = device();
    set(&world, b"first\n").unwrap();
    world.write("/victim", "keep");
    let done = AtomicBool::new(false);
    std::thread::scope(|scope| {
        scope.spawn(|| {
            let link = world.path("/planted");
            while !done.load(Ordering::Relaxed) {
                let _ = symlink(world.path("/victim"), &link);
                let _ = std::fs::rename(&link, world.path(HASH));
                std::thread::yield_now();
                let _ = std::fs::remove_file(world.path(HASH));
            }
        });
        let mut set_it = 0;
        for _ in 0..40 {
            set_it += usize::from(set(&world, b"second\n").is_ok());
            assert_eq!(world.read("/victim"), "keep");
        }
        done.store(true, Ordering::Relaxed);
        assert!(set_it <= 40);
    });
    assert_eq!(world.read("/victim"), "keep");
}

#[test]
fn ssh_that_does_not_take_it_is_said() {
    let world = device();
    let good = std::fs::read_to_string(world.path(D50)).unwrap();
    make_script(&world.path(D50), &good.replace("exit 0", "exit 1"));
    let answer = set(&world, b"x\n").unwrap_err();
    assert!(answer.starts_with("the password is stored, but SSH did not take it"));
    assert!(world.read(HASH).starts_with("$6$"));
    // One that is no program is not run.
    std::fs::set_permissions(world.path(D50), PermissionsExt::from_mode(0o644)).unwrap();
    assert!(set(&world, b"x\n").is_ok());
}

#[test]
fn a_question_needs_a_terminal() {
    let world = device();
    let answer = give(&world, Mode::Ask, b"typed\ntyped\n").unwrap_err();
    assert_eq!(answer, "stdin is not a terminal: use --stdin");
}

#[test]
fn arguments() {
    let of = |args: &[&str]| {
        parse(
            &args
                .iter()
                .map(|a| a.as_bytes().to_vec())
                .collect::<Vec<_>>(),
        )
    };
    assert_eq!(of(&[]), Some(Mode::Ask));
    assert_eq!(of(&[""]), Some(Mode::Ask));
    assert_eq!(of(&["--stdin"]), Some(Mode::Stdin));
    assert_eq!(of(&["--default"]), Some(Mode::Default));
    for wrong in [
        &["--bogus"][..],
        &["--stdin", ""],
        &["--default", "--stdin"],
        &["-h"],
    ] {
        assert_eq!(of(wrong), None);
    }
}
