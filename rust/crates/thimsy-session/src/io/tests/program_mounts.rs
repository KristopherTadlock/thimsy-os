// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The programs' mounts, with every call that can fail.

use std::rc::Rc;

use thimsy_base::sys::{EBUSY, EINVAL, EIO, ENOENT, ENOMEM, EPERM};

use crate::core::programs::{Program, needed, parse_list};
use crate::io::program_mounts::*;
use crate::io::sys::ENXIO;
use crate::testing::TempDir;
use crate::testing::programs::{
    CORE_FILE, FakeProgramSys, Kernel, SHADERS_FILE, fill_drive, list_text,
};

const EMFILE: i32 = 24;

struct Mounting {
    drive: TempDir,
    list: Vec<Program>,
    k: Rc<Kernel>,
    names: DeviceNames,
    logs: Vec<String>,
}

const GAME: [&str; 3] = [
    "/usr/bin/retroarch",
    "-L",
    "/usr/lib/libretro/fceumm_libretro.so",
];
const PPSSPP: [&str; 1] = ["/usr/bin/PPSSPPSDL"];

impl Mounting {
    fn new() -> Self {
        let drive = TempDir::new();
        fill_drive(drive.path());
        Self {
            drive,
            list: parse_list(list_text().as_bytes()).expect("the list"),
            k: Rc::default(),
            names: DeviceNames::new(DEVICE_PREFIX),
            logs: Vec::new(),
        }
    }

    fn mount(&mut self, argv: &[&str]) -> Result<MountedPrograms, ProgramFailure> {
        let argv: Vec<_> = argv.iter().map(|word| word.as_bytes().to_vec()).collect();
        let needs = needed(&self.list, &argv, |_| true);
        let logs = std::cell::RefCell::new(&mut self.logs);
        let log = |line: &str| logs.borrow_mut().push(line.to_owned());
        let sys = FakeProgramSys::of(&self.k);
        mount_programs(&sys, self.drive.path(), &needs, &mut self.names, log)
    }

    /// Why it does not mount
    fn failure(&mut self, argv: &[&str]) -> ProgramFailure {
        self.mount(argv).err().expect("a failure")
    }
}

#[test]
fn program_mounts_all_of_them() {
    let mut m = Mounting::new();
    let MountedPrograms { devices, trees } = m.mount(&GAME).expect("the programs");
    assert_eq!(devices.all.len(), 3);
    assert_eq!(devices.all[0].name, "thimsy-prog-1");
    assert!(devices.has("core-fceumm"));
    assert!(!devices.has("ppsspp"));
    let table = "table thimsy-prog-1 verity 1 /dev/loop0 /dev/loop0 4096 4096 2 2 sha256 aaaa";
    assert_eq!(m.k.count(table), 1);
    // Each device is told to go with its last user while it is still held, so nothing stays when the session dies; the
    // files and loop devices' descriptors are not needed any more.
    assert!(m.k.no_device());
    assert_eq!(m.k.open(), ["device", "mount"].repeat(3));
    drop(trees);
    assert_eq!(m.k.open(), ["device"; 3]);
    drop(devices);
    assert!(m.k.nothing_left());
}

#[test]
fn program_mounts_a_call_that_fails_leaves_nothing() {
    use FailureKind::{Damaged, Failed, Missing};
    for (call, errno, why) in [
        ("file ", ENOENT, Missing),
        ("file ", EIO, Damaged),
        ("file ", EINVAL, Damaged),
        ("file ", EMFILE, Failed),
        ("loop", EBUSY, Failed),
        ("create", ENOMEM, Failed),
        ("table", EINVAL, Failed),
        ("table", ENOMEM, Failed),
        ("resume", EIO, Failed),
        ("open", ENOENT, Failed),
        ("mount", EIO, Failed),
        ("remove", EIO, Failed),
    ] {
        // At the first program, and at the second with the first one mounted.
        let second = match call {
            "file " => Some(format!("{call}{CORE_FILE}")),
            "loop" => None,
            "mount" => Some(format!("{call} /dev/dm-2")),
            _ => Some(format!("{call} thimsy-prog-2")),
        };
        let first = (call.to_owned(), "retroarch");
        for (call, id) in std::iter::once(first).chain(second.map(|call| (call, "core-fceumm"))) {
            let mut m = Mounting::new();
            m.k.fail(&call[..], errno);
            let failure = m.failure(&GAME);
            assert_eq!(failure.why, why, "{call} {errno}");
            assert_eq!(failure.id, id, "{call}");
            assert!(!failure.detail.is_empty());
            assert!(m.k.nothing_left(), "{call} {errno}");
        }
    }
}

#[test]
fn program_mounts_a_wrong_size_and_a_wrong_block_are_damage() {
    let mut m = Mounting::new();
    m.drive.write(&format!("/{CORE_FILE}"), "short");
    let failure = m.failure(&GAME);
    assert_eq!(failure.why, FailureKind::Damaged);
    assert_eq!(
        failure.detail,
        format!("{CORE_FILE} has 5 bytes, not 12288")
    );
    assert!(m.k.nothing_left());
    let mut n = Mounting::new();
    n.k.fail("mount /dev/dm-1", EIO);
    n.k.bad.borrow_mut().insert("thimsy-prog-1".into());
    assert_eq!(n.failure(&GAME).why, FailureKind::Damaged);
}

#[test]
fn program_mounts_what_only_comes_along_is_left_out() {
    let mut m = Mounting::new();
    m.k.fail(format!("file {SHADERS_FILE}"), EIO);
    let mounted = m.mount(&GAME).expect("the programs");
    assert_eq!(mounted.devices.all.len(), 2);
    assert_eq!(mounted.trees.all.len(), 2);
    assert_eq!(m.logs.len(), 1);
    assert!(m.logs[0].contains("retroarch-shaders is left out"));
}

#[test]
fn program_mounts_a_name_that_is_taken_and_the_kernels_module() {
    let mut m = Mounting::new();
    m.k.no_verity.set(true);
    // A dead session's games
    m.k.fail("create thimsy-prog-1", EBUSY);
    m.k.fail("create thimsy-prog-2", EBUSY);
    let mounted = m.mount(&PPSSPP).expect("the programs");
    assert_eq!(mounted.devices.all[0].name, "thimsy-prog-3");
    assert_eq!(m.k.count("modprobe dm_verity"), 1);
    assert_eq!(m.names.next_number(), 5); // the shaders have 4
    assert!(m.mount(&PPSSPP).is_ok());
    assert_eq!(m.k.count("modprobe dm_verity"), 1);
}

#[test]
fn program_mounts_before_device_mapper_is_loaded() {
    let mut m = Mounting::new();
    m.k.no_verity.set(true);
    m.k.fail_once("create thimsy-prog-1", ENXIO);
    let mounted = m.mount(&PPSSPP).expect("the programs");
    assert_eq!(mounted.devices.all[0].name, "thimsy-prog-1");
    assert_eq!(m.k.count("modprobe dm_verity"), 1);
    // A kernel without it
    let mut none = Mounting::new();
    none.k.fail("create", ENXIO);
    none.k.fail("modprobe", ENOENT);
    assert_eq!(none.failure(&PPSSPP).why, FailureKind::Failed);
    assert_eq!(none.k.count("create"), 1);
    assert!(none.k.nothing_left());
}

/// Names that stay taken: it gives up, and the numbers it tried are not tried again.
#[test]
fn program_mounts_when_every_name_is_taken() {
    let mut m = Mounting::new();
    m.k.fail("create", EBUSY);
    let failure = m.failure(&PPSSPP);
    assert_eq!(failure.detail, "a mapped device: Device or resource busy");
    assert_eq!(m.k.count("create"), 256);
    assert_eq!(m.names.next_number(), 257);
    assert!(m.k.nothing_left());
}

#[test]
fn program_mounts_in_the_child() {
    let mut m = Mounting::new();
    let mounted = m.mount(&GAME).expect("the programs");
    m.k.calls.borrow_mut().clear();
    assert_eq!(mounted.trees.apply(), Ok(()));
    assert_eq!(
        *m.k.calls.borrow(),
        [
            "tmpfs /opt size=64k,mode=0755",
            "mkdir /opt/retroarch",
            "attach /opt/retroarch",
            "mkdir /opt/core-fceumm",
            "attach /opt/core-fceumm",
            "mkdir /opt/retroarch-shaders",
            "attach /opt/retroarch-shaders",
            "ro /opt",
            "overlay /opt/retroarch/usr:/opt/core-fceumm/usr:/opt/retroarch-shaders/usr:/usr /usr",
        ]
    );
    for call in ["tmpfs", "mkdir", "attach", "ro", "overlay"] {
        m.k.fail_no_more();
        m.k.fail(call, EPERM);
        let why = mounted.trees.apply().expect_err(call);
        assert!(why.ends_with(": Operation not permitted"), "{why}");
    }
    // Nothing to mount: nothing is done.
    m.k.calls.borrow_mut().clear();
    let nothing = ProgramTrees {
        sys: FakeProgramSys::of(&m.k),
        all: Vec::new(),
    };
    assert_eq!(nothing.apply(), Ok(()));
    assert!(m.k.calls.borrow().is_empty());
}

#[test]
fn program_mounts_all_cores_fit_the_kernels_page() {
    // An overlay's options are one page. 60 programs, twice what there is.
    let k = Rc::<Kernel>::default();
    let tree = |i| {
        (
            format!("core-a_long_name_of_a_core_{}", 100 + i),
            k.give("mount"),
        )
    };
    let trees = ProgramTrees {
        sys: FakeProgramSys::of(&k),
        all: (0..60).map(tree).collect(),
    };
    assert_eq!(trees.apply(), Ok(()));
    assert!(
        k.calls
            .borrow()
            .last()
            .is_some_and(|call| call.len() < 4096)
    );
}
