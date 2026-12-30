// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Programs module (linux/docs/programs.md 4) on a fake root, with the kernel's side as a fake: when it looks and
//! what it writes for Nano, what a launch is told and gets, damage found while a program runs, Safely Remove, the
//! shaders, the folder tree and the requests.

use std::cell::Cell;
use std::rc::Rc;

use thimsy_base::json::{self, Value};
use thimsy_base::sys::{EIO, ENOMEM, EPERM};

use crate::core::programs::{LIST_FILE, LOOK_FILE};
use crate::io::program_mounts::MountedPrograms;
use crate::modules::programs::*;
use crate::testing::programs::{
    FakeProgramSys, Kernel, PPSSPP_FILE, SHADERS_FILE, SIZE, change_time, fill_drive, list_text,
};
use crate::testing::{FakeServices, Rig};

const DRIVE: &str = "/storage/1234-ABCD";
const ID: &[u8] = b"1234-ABCD";
const MENU: &str = "sys.thimsy.nano.menu_shown";
const DEFERRED_DONE: &str = "sys.thimsy.boot.deferred_done";

struct Case {
    k: Rc<Kernel>,
    r: Rig,
    serial: Cell<u32>,
}

impl std::ops::Deref for Case {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.r
    }
}

fn words(words: &[&str]) -> Vec<Vec<u8>> {
    words.iter().map(|word| word.as_bytes().to_vec()).collect()
}

fn ppsspp() -> Vec<Vec<u8>> {
    words(&["/usr/bin/PPSSPPSDL", "a.iso"])
}

fn on_drive(file: &str) -> String {
    format!("{DRIVE}/{file}")
}

impl Case {
    /// Not started; a system whose programs are on the drive
    fn new() -> Self {
        let case = Self::without_list();
        case.write(LIST_FILE, list_text());
        case
    }

    fn without_list() -> Self {
        let k = Rc::<Kernel>::default();
        let module = make_with(Some(FakeProgramSys::of(&k)));
        let r = Rig::new(vec![module], FakeServices::new("{}", ""));
        r.write(README_FILE, "What this is\n");
        Self {
            k,
            r,
            serial: Cell::new(0),
        }
    }

    fn drive(&self) -> Vec<u8> {
        self.root().at(DRIVE)
    }

    fn fill(&self) {
        fill_drive(&self.drive());
    }

    fn make_drive(&self) {
        std::fs::create_dir_all(thimsy_base::path(&self.drive())).expect("a drive");
    }

    fn volumes(&self, state: &str) {
        let path = if state == "mounted" { DRIVE } else { "" };
        self.write(
            "/run/thimsy/volumes.json",
            format!(
                r#"{{"version":1,"volumes":[{{"id":"1234-ABCD","state":"{state}","path":"{path}","boot_disk":true,"read_only":false}}]}}"#
            ),
        );
    }

    /// Before the menu
    fn begin(&self) {
        self.start();
        assert!(self.running("Programs"));
    }

    /// The menu shows, with the drive as it is.
    fn menu(&self) {
        self.begin();
        self.set_key(MENU, "1");
    }

    fn ready() -> Self {
        let case = Self::new();
        case.fill();
        case.volumes("mounted");
        case.set(DEFERRED_DONE, "1");
        case.menu();
        case
    }

    fn drives_changed(&self) {
        self.serial.set(self.serial.get() + 1);
        self.set_key("sys.thimsy.volumes.serial", &self.serial.get().to_string());
    }

    /// The drive's state, and those who hear of it are told.
    fn drive_becomes(&self, state: &str) {
        self.volumes(state);
        self.drives_changed();
    }

    fn look(&self) -> Value {
        json::parse(self.read(LOOK_FILE).as_bytes(), Default::default()).unwrap_or(Value::Null)
    }

    fn state(&self) -> String {
        crate::testing::text(self.look()["state"].as_bytes().unwrap_or_default())
    }

    fn program(&self, id: &str) -> String {
        crate::testing::text(self.look()["programs"][id].as_bytes().unwrap_or_default())
    }

    fn trouble(&self) -> String {
        self.host.program_trouble(&ppsspp()).unwrap_or_default()
    }

    /// A launch's programs, and the session's part of them alone once it has been forked
    fn launch(&self) -> Result<Option<MountedPrograms>, String> {
        self.host.mount_programs(&ppsspp())
    }

    fn launched(&self) -> MountedPrograms {
        self.launch().expect("no trouble").expect("mounts")
    }

    fn refused(&self) -> String {
        self.launch().err().unwrap_or_default()
    }

    fn there(&self, name: &str) -> bool {
        self.exists(&on_drive(name))
    }
}

#[test]
fn without_the_list_nothing_happens() {
    let c = Case::without_list();
    c.volumes("mounted");
    c.fill();
    c.menu();
    assert!(!c.exists(LOOK_FILE));
    assert_eq!(c.trouble(), "");
    assert!(c.launch().is_ok_and(|mounted| mounted.is_none()));
    assert!(c.k.calls.borrow().is_empty());
    assert!(!c.there("Linux/README.txt"));
    assert_eq!(c.ask("1:programs:look"), "ok");
    assert_eq!(
        c.ask("2:programs:get:*"),
        "error:the programs are part of this system"
    );
}

#[test]
fn nothing_before_the_menu_shows() {
    let c = Case::new();
    c.volumes("mounted");
    c.fill();
    c.begin();
    c.drives_changed();
    assert!(!c.exists(LOOK_FILE));
    assert_eq!(c.k.count("file"), 0);
    c.set_key(MENU, "1");
    assert_eq!(c.state(), "ready");
    assert_eq!(c.look()["drive"].as_bytes(), Some(DRIVE.as_bytes()));
    assert_eq!(c.program("ppsspp"), "ok");
    assert_eq!(c.value(REV_KEY), "1");
}

#[test]
fn a_session_that_starts_again_looks_at_once() {
    let c = Case::new();
    c.fill();
    c.volumes("mounted");
    c.set(MENU, "1");
    c.begin();
    assert_eq!(c.state(), "ready");
}

#[test]
fn a_launch_before_the_first_look() {
    // Quick Resume starts a game before the menu.
    let c = Case::new();
    c.fill();
    c.volumes("mounted");
    c.begin();
    c.launched();
}

#[test]
fn each_state_of_the_drive() {
    let c = Case::new();
    c.menu();
    assert_eq!(c.state(), "preparing"); // the drives are not known yet
    assert_eq!(c.trouble(), "program:preparing:ppsspp");
    c.set_key(DEFERRED_DONE, "1");
    assert_eq!(c.state(), "nodrive");
    assert_eq!(c.trouble(), "program:nodrive:ppsspp");
    c.drive_becomes("checking");
    assert_eq!(c.state(), "preparing");
    c.make_drive();
    c.drive_becomes("mounted");
    assert_eq!(c.state(), "none"); // an old library
    assert_eq!(c.trouble(), "program:missing:ppsspp");
    let rev = c.value(REV_KEY);
    c.drives_changed();
    assert_eq!(c.value(REV_KEY), rev); // nothing new: Nano is not told
    c.fill();
    c.ask("1:programs:look");
    assert_eq!(c.state(), "ready");
    assert_ne!(c.value(REV_KEY), rev);
    // A command of the system's never needs the drive.
    c.drive_becomes("ejected");
    assert_eq!(c.host.program_trouble(&words(&["/usr/bin/foot"])), None);
}

#[test]
fn the_first_start_at_work_for_long() {
    // The session has stopped waiting for the services; the copy still runs.
    let c = Case::new();
    c.write(FIRST_BOOT_LOCK, "");
    c.set(DEFERRED_DONE, "1");
    c.menu();
    assert_eq!(c.state(), "preparing");
    assert!(c.host.doze_reason().is_some());
    c.remove(FIRST_BOOT_LOCK);
    c.advance(FIRST_BOOT_POLL + 1);
    assert_eq!(c.state(), "nodrive");
    assert_eq!(c.host.doze_reason(), None);
}

#[test]
fn a_list_that_cannot_be_used() {
    let c = Case::new();
    c.write(LIST_FILE, r#"{"format":9}"#);
    c.fill();
    c.volumes("mounted");
    c.menu();
    assert!(c.logged(
        "kmsg Programs: /usr/share/thimsy/programs.json cannot be used: its format is not 1"
    ));
    assert!(c.running("Programs")); // the session and the menu go on
    assert_eq!(c.state(), "none");
}

#[test]
fn a_launch_gets_its_programs() {
    let c = Case::ready();
    let m = c.launched();
    assert!(m.devices.has("ppsspp"));
    assert!(m.devices.has(SHADERS));
    assert!(!m.devices.has("retroarch"));
    // The system's own commands get none.
    let own = c.host.mount_programs(&words(&["/usr/bin/foot"]));
    assert!(own.is_ok_and(|mounted| mounted.is_none()));
    assert_eq!(c.host.programs_done(&m.devices), None);
}

#[test]
fn a_file_that_went_or_came_since_the_look() {
    let c = Case::ready();
    c.remove(&on_drive(PPSSPP_FILE));
    assert_eq!(c.refused(), "program:missing:ppsspp");
    assert_eq!(c.program("ppsspp"), "missing"); // Nano hears it too
    c.write(&on_drive(PPSSPP_FILE), [b'x'; SIZE]);
    assert_eq!(c.trouble(), "");
}

#[test]
fn damage_found_while_it_ran() {
    let c = Case::ready();
    let m = c.launched();
    let device = m.devices.all[0].name.clone();
    c.k.bad.borrow_mut().insert(device);
    let damaged = Some("program:damaged:ppsspp".to_owned());
    assert_eq!(c.host.programs_done(&m.devices), damaged);
    drop(m);
    assert_eq!(c.program("ppsspp"), "damaged");
    assert_eq!(c.refused(), "program:damaged:ppsspp");
    // Copied back, it runs again.
    c.write(&on_drive(PPSSPP_FILE), [b'y'; SIZE]);
    change_time(&c.root().at(on_drive(PPSSPP_FILE)));
    c.launched();
}

/// A block that is wrong already as it is mounted: the file is damaged from then on.
#[test]
fn damage_found_as_it_is_mounted() {
    let c = Case::ready();
    // The shaders have 1.
    c.k.fail_once("mount /dev/dm-2", EIO);
    c.k.bad.borrow_mut().insert("thimsy-prog-2".into());
    assert_eq!(c.refused(), "program:damaged:ppsspp");
    assert_eq!(c.program("ppsspp"), "damaged");
    let mounts = c.k.count("mount");
    assert_eq!(c.refused(), "program:damaged:ppsspp");
    assert_eq!(c.k.count("mount"), mounts); // not tried again
}

#[test]
fn a_kernel_failure() {
    let c = Case::ready();
    c.k.fail("create", ENOMEM);
    assert_eq!(c.refused(), "program:failed:ppsspp");
    assert_eq!(c.program("ppsspp"), "ok"); // the file is as it was
}

#[test]
fn safely_remove() {
    let c = Case::ready();
    let m = c.launched();
    assert_eq!(c.host.release_drive(b"AAAA-BBBB"), Ok(())); // another drive
    assert_eq!(c.host.release_drive(ID), Err(IN_USE.into()));
    assert_eq!(c.k.count("unbind"), 1); // the start's; the shaders stay
    drop(m);
    assert_eq!(c.host.release_drive(ID), Ok(()));
    assert_eq!(c.k.count("unbind"), 2);
    assert!(c.k.nothing_left());
    // It stays after all (something else had a file open): the shaders come back.
    let binds = c.k.count("bind");
    c.advance(LOOK_AGAIN + 1);
    assert_eq!(c.k.count("bind"), binds + 1);
}

/// The kernel frees a program's loop device a moment after its last user, and gives the number to the next one.
#[test]
fn safely_remove_waits_for_a_programs_own_loop_device() {
    for own in [true, false] {
        let c = Case::ready();
        let node = c.launched().devices.all[0].node.clone();
        let file = match own {
            true => on_drive(PPSSPP_FILE),
            false => "/storage/.config/thimsy/swapfile".into(),
        };
        c.k.loop_files.borrow_mut().insert(node.clone(), file);
        assert_eq!(c.host.release_drive(ID), Ok(()));
        assert_eq!(c.k.count(&format!("loop has {node}")) > 1, own);
        assert_eq!(c.logged("a loop device of a program is still in use"), own);
    }
}

#[test]
fn the_shaders_for_nano() {
    let c = Case::ready();
    assert_eq!(c.k.count("bind /usr/share/retroarch/shaders"), 1);
    c.drives_changed();
    assert_eq!(c.k.count("bind"), 1); // once
    c.drive_becomes("ejected");
    assert!(c.k.nothing_left());
    assert_eq!(c.k.count("unbind"), 2);
    c.drive_becomes("mounted");
    assert_eq!(c.k.count("bind"), 2);
    c.host.stop();
    assert!(c.k.nothing_left());
}

#[test]
fn shaders_that_do_not_mount() {
    let c = Case::new();
    c.k.fail("bind", EPERM);
    c.fill();
    c.volumes("mounted");
    c.set(DEFERRED_DONE, "1");
    c.menu();
    assert!(c.k.nothing_left());
    assert_eq!(c.state(), "ready");
}

/// Nano met a wrong block of theirs: they go, and the row says so.
#[test]
fn shaders_that_prove_damaged() {
    let c = Case::ready();
    c.k.bad.borrow_mut().insert("thimsy-prog-1".into());
    c.drives_changed();
    assert_eq!(c.program(SHADERS), "damaged");
    assert!(c.k.nothing_left());
    assert!(c.logged("the programs: ready on /storage/1234-ABCD, retroarch-shaders damaged"));
}

#[test]
fn the_folder_tree() {
    let c = Case::new();
    c.volumes("mounted");
    c.make_drive();
    c.menu();
    assert!(c.there("Linux/README.txt"));
    assert!(c.there("Linux/home/player"));
    // The user deleted it: not made again before the drive comes the next time.
    c.remove(&on_drive("Linux"));
    c.drives_changed();
    assert!(!c.there("Linux"));
    c.drive_becomes("ejected");
    c.drive_becomes("mounted");
    assert!(c.there("Linux/README.txt"));
}

#[test]
fn no_folders_on_a_drive_that_is_read_only() {
    let c = Case::new();
    c.make_drive();
    c.write(
        "/run/thimsy/volumes.json",
        format!(
            r#"{{"volumes":[{{"id":"1234-ABCD","state":"mounted","path":"{DRIVE}","boot_disk":true,"read_only":true}}]}}"#
        ),
    );
    c.menu();
    assert!(!c.there("Linux"));
    assert_eq!(c.state(), "none");
}

#[test]
fn removes_a_group() {
    let c = Case::ready();
    assert_eq!(
        c.ask("1:programs:remove:nothing"),
        "error:no program nothing"
    );
    let m = c.launched();
    assert_eq!(c.ask("2:programs:remove:ppsspp"), "error:busy");
    assert!(c.there(PPSSPP_FILE));
    drop(m);
    assert_eq!(c.ask("3:programs:remove:ppsspp"), "ok");
    assert_eq!(c.program("ppsspp"), "missing");
    // The shaders' group: they are Nano's while they are there.
    assert_eq!(c.ask("4:programs:remove:retroarch"), "ok");
    assert!(!c.there(SHADERS_FILE));
    assert!(c.k.nothing_left());
    assert_eq!(c.program("core-fceumm"), "ok");
}

#[test]
fn requests_that_are_none() {
    let c = Case::ready();
    let usage = "error:programs takes look, remove:<group> or get:<group>";
    for (request, answer) in [
        ("programs", usage),
        ("programs:look:", usage),
        ("programs:drop:ppsspp", usage),
        ("programs:remove", "error:no program "),
        ("programs:remove:../ppsspp", "error:no program ../ppsspp"),
        (
            "programs:remove:core-fceumm",
            "error:no program core-fceumm",
        ), // not its group's name
        ("programs:remove:*", "error:no program *"),
        ("programs:get:", "error:no program "),
    ] {
        assert_eq!(c.ask(&format!("1:{request}")), answer, "{request}");
    }
    c.drive_becomes("ejected");
    assert_eq!(c.ask("2:programs:remove:ppsspp"), "error:nodrive");
}

#[test]
fn nothing_is_removed_while_an_update_is_written() {
    let c = Case::ready();
    c.set("sys.thimsy.update.state", "writing");
    assert_eq!(c.ask("1:programs:remove:ppsspp"), "error:busy");
    assert_eq!(c.ask("2:programs:get:*"), "error:busy");
    assert_eq!(c.value(STATE_KEY), "failed:busy");
    assert!(c.spawned().is_empty());
}

#[test]
fn gets_one_back() {
    let c = Case::ready();
    c.remove(&on_drive(PPSSPP_FILE));
    let file = on_drive("thimsy-rk3566-1.update.tar");
    c.write(&file, "an update");
    c.write(SOURCE_FILE, format!("{file}\n"));
    assert_eq!(c.ask("1:programs:get:ppsspp"), "ok");
    let path = crate::testing::text(c.root().at(&file));
    assert_eq!(c.spawned_args(1), [format!("programs {path} ppsspp")]);
    assert_eq!(c.value(STATE_KEY), "copying:0");
    assert!(c.host.doze_reason().is_some());
    assert_eq!(c.ask("2:programs:get:*"), "error:busy");
    assert_eq!(c.ask("3:programs:remove:ppsspp"), "error:busy");
    c.fill();
    c.set(STATE_KEY, "done");
    assert!(c.finish(0, 0));
    assert_eq!(c.value(STATE_KEY), "done");
    assert_eq!(c.program("ppsspp"), "ok");
    assert_eq!(c.host.doze_reason(), None);
}

#[test]
fn getting_that_fails() {
    let c = Case::ready();
    let get = |n| c.ask(&format!("{n}:programs:get:ppsspp"));
    let no_file = "error:not an update file under /storage";
    assert_eq!(get(1), no_file); // no file is named
    assert_eq!(c.value(STATE_KEY), "failed:nofile");
    c.write(SOURCE_FILE, "/etc/passwd\n");
    assert_eq!(get(2), no_file);
    assert!(c.spawned().is_empty());
    let file = on_drive("a.update.tar");
    c.write(&file, "x");
    c.write(SOURCE_FILE, format!("{file}\n"));
    c.fail_spawn.set(true);
    assert_eq!(get(3), "error:could not start thimsy-update");
    assert_eq!(c.value(STATE_KEY), "failed:io");
    c.fail_spawn.set(false);
    // It died without a word, and it said why.
    assert_eq!(get(4), "ok");
    c.finish(0, 1);
    assert_eq!(c.value(STATE_KEY), "failed:io");
    assert_eq!(get(5), "ok");
    c.set(STATE_KEY, "failed:space");
    c.finish(1, 1);
    assert_eq!(c.value(STATE_KEY), "failed:space");
}
