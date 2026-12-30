// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The first process of linux/tests/qemu/programs_guest.py's test machine (user-mode Linux): programs mounted from
//! their files on an exFAT drive by the session's own code (io/program_mounts.rs, io/drive_covers.rs) and a real
//! kernel's loop device, dm-verity, EROFS and overlay. One line for each check, PASS or FAIL.
//!
//! The same file is also the program inside the packed images: started as /usr/bin/prog it says what it sees.

#![forbid(unsafe_code)]

use std::cell::Cell;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::fd::{AsFd, OwnedFd};
use std::os::unix::fs::{FileExt, OpenOptionsExt};
use std::process::ExitCode;
use std::rc::Rc;
use std::time::{Duration, Instant};

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::process::{SIGKILL, Wait, exit_now, send_signal, wait_child};
use thimsy_base::sys::{EBUSY, EROFS, code, inherited};
use thimsy_session::core::programs::{
    FileState, LIST_FILE, Need, PROGRAMS_FOLDER, Program, by_id, needed, parse_list,
};
use thimsy_session::io::drive_covers::{cover_drive, cover_drive_of};
use thimsy_session::io::launch_views::{RealViewSys, ViewSys};
use thimsy_session::io::proc::{SpawnSpec, in_child, run_wait, spawn};
use thimsy_session::io::program_files::{Marks, look_at};
use thimsy_session::io::program_mounts::{
    DEVICE_PREFIX, DeviceNames, FailureKind, MountedPrograms, ProgramFailure, ProgramSys,
    ProgramTrees, RealProgramSys, mount_programs, remove_left_devices,
};
use thimsy_session::io::sys;
use thimsy_session::modules::ports_image::VOLUMES_FILE;
use thimsy_swap::device_mapper::DeviceMapper;

const DRIVE: &str = "/storage/1234-ABCD";
const DISK: &str = "/dev/ubda";
const IMAGE: &str = "Thimsy/PortMaster.img";
const SHADERS: &str = "/usr/share/retroarch/shaders";
const TOOL: &str = "/usr/libexec/thimsy/program";
/// What a program that "hold"s gets: it runs until the first ends, and writes a byte to the second once it runs.
const HOLD: i32 = 3;
const READY: i32 = 4;
const DATA: usize = 3_000_000;
const A_MOMENT: Duration = Duration::from_millis(300);
const TOOL_WAIT_MS: i64 = 60_000;

fn on_drive(name: &str) -> String {
    format!("{DRIVE}/{name}")
}

fn text(path: &str) -> Vec<u8> {
    fs::read(path).unwrap_or_default()
}

fn is_there(path: &str) -> bool {
    fs::symlink_metadata(path).is_ok()
}

/// The error of opening it to write; 0 when that works
fn cannot_write(path: &str) -> i32 {
    let mut options = OpenOptions::new();
    options.write(true).create(true).truncate(false);
    options.open(path).map_or_else(|e| code(&e), |_| 0)
}

// ---- As the program ----

fn hold(file: Option<&String>) -> u8 {
    let _open = match file.map(File::open).transpose() {
        Ok(open) => open,
        Err(_) => return 9,
    };
    if let Ok(ready) = inherited(READY)
        && File::from(ready).write_all(b"r").is_err()
    {
        return 8;
    }
    if let Ok(until) = inherited(HOLD) {
        let _ = File::from(until).read_to_end(&mut Vec::new());
    }
    // Still whole, also when the session that mounted it has died.
    if text("/usr/share/prog/data").len() == DATA {
        0
    } else {
        7
    }
}

/// Its exit status has a bit for each thing that is not as it has to be.
fn program(args: &[String]) -> u8 {
    let whole = || text("/usr/share/prog/data").len() == DATA;
    match args.first().map(String::as_str) {
        Some("hold") => return hold(args.get(1)),
        Some("read") => return if whole() { 0 } else { 5 },
        _ => {}
    }
    let image = on_drive(IMAGE);
    let is_empty = fs::metadata(&image).is_ok_and(|about| about.len() == 0);
    let seen = [
        whole(),
        text("/usr/share/system/there") == b"system\n", // the system's own stay
        text("/usr/share/more/data").len() == 5000,     // a second program's
        cannot_write("/usr/share/prog/data") == EROFS && cannot_write("/opt/x") == EROFS,
        !is_there(&on_drive("Linux/opt")) && cannot_write(&on_drive("Linux/x")) == EROFS,
        is_empty && cannot_write(&image) != 0,
        text(&on_drive("ROMs/game")) == b"game\n" && cannot_write(&on_drive("ROMs/save")) == 0,
    ];
    let bits = seen.iter().enumerate();
    bits.map(|(bit, right)| u8::from(!right) << bit).sum()
}

// ---- As a session ----

/// The checks' results
#[derive(Default)]
struct Checks {
    failed: Cell<u32>,
}

impl Checks {
    fn check(&self, right: bool, what: &str) {
        println!("{} {what}", if right { "PASS" } else { "FAIL" });
        self.failed.set(self.failed.get() + u32::from(!right));
    }

    fn done<T>(&self, result: io::Result<T>, what: &str) {
        match result {
            Ok(_) => self.check(true, what),
            Err(e) => self.check(false, &format!("{what} ({e})")),
        }
    }
}

fn say(what: &str) {
    println!("     {what}");
}

struct Child {
    pid: i32,
    /// It holds until this ends
    until: File,
}

impl Child {
    fn wait(self) -> i32 {
        drop(self.until);
        ended(self.pid)
    }
}

fn ended(pid: i32) -> i32 {
    match wait_child(pid, Wait::End) {
        Ok(Some((_, status))) => status.shell_code(),
        _ => -1,
    }
}

/// A launch's child: its namespace, the covers, the programs, then the program, not as root.
fn prog(trees: Option<ProgramTrees>, args: &[&str], files: Vec<(Rc<OwnedFd>, i32)>) -> SpawnSpec {
    let ready = move || -> io::Result<()> {
        RealViewSys.new_namespace()?;
        cover_drive(DRIVE.as_bytes())?;
        if let Some(trees) = &trees {
            trees.apply().map_err(io::Error::other)?;
        }
        sys::set_group(1000)?;
        sys::set_user(1000)
    };
    SpawnSpec {
        log_file: b"/dev/console".into(),
        pre_exec: Some(Rc::new(move || ready().map_err(|e| e.to_string()))),
        files,
        ..SpawnSpec::new([&["/usr/bin/prog"], args].concat())
    }
}

/// The session's own mounts are closed as this returns.
fn start(trees: Option<ProgramTrees>, args: &[&str]) -> io::Result<Child> {
    let (hold, until) = io::pipe()?;
    let (mut started, ready) = io::pipe()?;
    let files = vec![(Rc::new(hold.into()), HOLD), (Rc::new(ready.into()), READY)];
    let pid = spawn(&prog(trees, args, files))?;
    if args.first() == Some(&"hold") {
        let _ = started.read(&mut [0]); // or it has ended
    }
    Ok(Child {
        pid,
        until: File::from(OwnedFd::from(until)),
    })
}

fn devices() -> usize {
    let names = DeviceMapper::default().list();
    names.map_or(usize::MAX, |names| names.len())
}

fn loops() -> usize {
    let has_file = |i: &u32| is_there(&format!("/sys/block/loop{i}/loop/backing_file"));
    (0..16).filter(has_file).count()
}

fn is_nothing_left() -> bool {
    for _ in 0..100 {
        if devices() == 0 && loops() == 0 {
            return true;
        }
        std::thread::sleep(Duration::from_millis(20));
    }
    say(&format!("{} devices, {} loop devices", devices(), loops()));
    false
}

/// Whether nobody has the drive mounted any more, in any namespace: the kernel's own word.
fn is_drive_free() -> bool {
    let mut options = OpenOptions::new();
    options.read(true).write(true).custom_flags(sys::O_EXCL);
    options.open(DISK).is_ok()
}

fn mount_drive() -> io::Result<()> {
    let flags = sys::MS_NOSUID | sys::MS_NODEV;
    let options = "uid=1000,gid=1000";
    sys::mount_at(DISK.as_bytes(), DRIVE.as_bytes(), "exfat", flags, options)
}

fn unmount_drive() -> io::Result<()> {
    sys::unmount(DRIVE.as_bytes(), false)
}

fn make_dirs(path: &str) {
    let _ = atomic_file::make_dirs(path.as_bytes(), 0o755);
}

fn write(path: &str, data: &[u8]) -> bool {
    if let Some((folder, _)) = path.rsplit_once('/') {
        make_dirs(folder);
    }
    let quick = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    atomic_file::write(path.as_bytes(), data, &quick).is_ok()
}

fn flip(path: &str, at: u64) -> io::Result<()> {
    let file = OpenOptions::new().read(true).write(true).open(path)?;
    let mut byte = [0];
    file.read_exact_at(&mut byte, at)?;
    file.write_all_at(&[byte[0] ^ 0x55], at)?;
    file.sync_all()
}

fn run(args: &[&str]) -> i32 {
    let spec = SpawnSpec {
        log_file: b"/dev/console".into(),
        ..SpawnSpec::new(args.iter().copied())
    };
    run_wait(&spec, TOOL_WAIT_MS).0
}

/// A program's mounts, asked for again and again
struct Mounter<'a> {
    sys: Rc<dyn ProgramSys>,
    needs: Vec<Need<'a>>,
    names: DeviceNames,
}

impl Mounter<'_> {
    fn mount(&mut self) -> Result<MountedPrograms, ProgramFailure> {
        let drive = DRIVE.as_bytes();
        let mounted = mount_programs(&self.sys, drive, &self.needs, &mut self.names, say);
        mounted.inspect_err(|f| say(&format!("{} {} {}", f.id, f.why.name(), f.detail)))
    }

    /// What it fails with
    fn fails_as(&mut self) -> Option<(String, FailureKind)> {
        self.mount().err().map(|f| (f.id, f.why))
    }
}

/// The session dies while the program runs: the program goes on, and the kernel tidies up after it.
fn session_that_dies(c: &Checks, mounter: &mut Mounter) -> io::Result<()> {
    let (gate, said) = ("/run/hold", "/run/game");
    sys::make_fifo(gate.as_bytes(), 0o600)?;
    let until = OpenOptions::new().read(true).write(true).open(gate)?;
    let session = in_child(|| {
        let Ok(mine) = mounter.mount() else {
            return false;
        };
        let Ok(hold) = File::open(gate) else {
            return false;
        };
        let files = vec![(Rc::new(hold.into()), HOLD)];
        let Ok(game) = spawn(&prog(Some(mine.trees), &["hold"], files)) else {
            return false;
        };
        std::thread::sleep(A_MOMENT);
        write(said, game.to_string().as_bytes());
        loop {
            std::thread::park();
        }
    })?;
    let started = Instant::now();
    while !is_there(said) && started.elapsed() < Duration::from_secs(20) {
        std::thread::sleep(Duration::from_millis(20));
    }
    let game = String::from_utf8_lossy(&text(said)).parse().unwrap_or(0);
    c.check(game > 0, "a session with a program running");
    let _ = send_signal(session, SIGKILL);
    ended(session);
    if game <= 0 {
        return Ok(());
    }
    let runs = send_signal(game, 0).is_ok() && !sys::has_ended(game);
    c.check(runs && devices() > 0, "its program outlives it");
    remove_left_devices(DEVICE_PREFIX); // as the next session does at its start
    drop(until);
    c.check(ended(game) == 0, "and still reads its files at the end");
    c.check(is_nothing_left(), "and nothing is left then");
    Ok(())
}

/// Safely Remove beside a launch that only has the covers on the drive.
fn safely_remove(c: &Checks, mounter: &mut Mounter) -> io::Result<()> {
    // /usr/bin/prog is not there without its program: only the start is tried.
    let without = start(None, &["hold"])?.wait();
    c.check(without == 127, "no program without its mounts");
    let mounted = mounter.mount();
    c.check(mounted.is_ok(), "mounted again");
    let busy = unmount_drive().is_err_and(|e| code(&e) == EBUSY);
    c.check(busy, "the drive stays while a program of it is mounted");
    drop(mounted);
    c.check(is_nothing_left(), "nothing left");

    // A launch whose program is the system's own.
    let other = in_child(|| {
        if RealViewSys.new_namespace().is_err() || cover_drive(DRIVE.as_bytes()).is_err() {
            return false;
        }
        loop {
            std::thread::park();
        }
    })?;
    std::thread::sleep(A_MOMENT);
    let its = format!("/proc/{other}/root{DRIVE}/Linux/opt");
    let covers = |pids: &[i32], on| cover_drive_of(pids, DRIVE.as_bytes(), on);
    let namespace = is_there(&format!("/proc/{other}/ns/mnt"));
    c.check(namespace, "a launch with covers");
    c.check(!is_there(&its), "it has them");
    covers(&[std::process::id() as i32, other], false);
    c.check(is_there(&its), "they go before the drive does");
    let own = is_there(&on_drive("Linux/opt"));
    c.check(own, "the session's own drive is as it was");
    covers(&[other], true);
    c.check(!is_there(&its), "and come back when it stays");
    covers(&[other], false);
    c.done(unmount_drive(), "the drive is unmounted");
    let free = is_drive_free();
    c.check(free, "and free for real, with the launch still there");
    let _ = send_signal(other, SIGKILL);
    ended(other);
    c.done(mount_drive(), "the drive is mounted again");
    Ok(())
}

/// The shaders, over a folder of the system's.
fn shaders(c: &Checks, mounter: &mut Mounter, list: &[Program]) -> io::Result<()> {
    let needs = by_id(list, "shaders").map(|program| Need {
        program,
        required: true,
    });
    let needs: Vec<Need> = needs.into_iter().collect();
    let names = &mut mounter.names;
    let mounted = mount_programs(&mounter.sys, DRIVE.as_bytes(), &needs, names, |_| {});
    c.check(mounted.is_ok(), "the shaders are mounted");
    let Ok(MountedPrograms { trees, devices }) = mounted else {
        return Ok(());
    };
    make_dirs("/run/stage");
    let stage = sys::mount_at(b"tmpfs", b"/run/stage", "tmpfs", 0, "")
        .and_then(|()| sys::mount_at(b"", b"/run/stage", "", sys::MS_PRIVATE, ""));
    c.done(stage, "the private stage");
    if let Some((_, tree)) = trees.all.first() {
        let at = SHADERS.as_bytes();
        let sys = &mounter.sys;
        let bound = sys.bind_folder(tree.as_fd(), b"/run/stage/shaders", SHADERS, at);
        c.done(bound, "the shaders' folder");
    }
    drop(trees);
    let shader = format!("{SHADERS}/a.glslp");
    let read = text(&shader) == b"shader\n";
    c.check(read, "a shader is read where it always was");
    let kept = cannot_write(&format!("{SHADERS}/b")) == EROFS;
    c.check(kept, "and cannot be changed");
    mounter.sys.unbind(SHADERS.as_bytes());
    drop(devices);
    let gone = !is_there(&shader) && is_nothing_left();
    c.check(gone, "and they go");
    Ok(())
}

fn tool(c: &Checks) {
    let volumes = format!(
        r#"{{"volumes":[{{"id":"1234-ABCD","state":"mounted","path":"{DRIVE}","boot_disk":true}}]}}"#
    );
    write(VOLUMES_FILE, volumes.as_bytes());
    let runs = |id: &str, command: &[&str]| run(&[&[TOOL, "run", id, "--"], command].concat());
    let read = runs("prog", &["/usr/bin/prog", "read"]);
    c.check(read == 0, "the tool runs a command");
    let status = runs("prog", &["/usr/bin/none"]);
    c.check(status == 127, "with its exit status");
    let unknown = runs("nothing", &["/usr/bin/prog"]);
    c.check(unknown == 125, "125 for no such program");
    c.check(is_nothing_left(), "and leaves nothing");
}

/// A block that is not the list's: in what is read later, and in what the mount reads. Then a file cut short, and one
/// deleted.
fn spoiled_files(c: &Checks, mounter: &mut Mounter, list: &[Program]) -> io::Result<()> {
    let damaged = Some(("prog".to_owned(), FailureKind::Damaged));
    let missing = Some(("prog".to_owned(), FailureKind::Missing));
    let Some(prog) = by_id(list, "prog") else {
        return Ok(());
    };
    let file = on_drive(&prog.path());
    // programs_guest.py found it.
    let middle = String::from_utf8_lossy(&text("/usr/share/system/spoil"))
        .trim()
        .parse();
    c.check(middle.is_ok(), "where to spoil it");
    let middle = middle.unwrap_or(0);
    let superblock = 1024 + 40;

    flip(&file, middle)?;
    let mounted = mounter.mount();
    c.check(
        mounted.is_ok(),
        "a file with a wrong block in it is mounted",
    );
    if let Ok(MountedPrograms { trees, devices }) = mounted {
        let status = start(Some(trees), &["read"])?.wait();
        c.check(
            status != 0,
            &format!("its program cannot read it ({status})"),
        );
        let bad = devices.all.first().map(|d| mounter.sys.bad_block(&d.name));
        c.check(bad == Some(true), "and the session is told");
    }
    flip(&file, middle)?;
    flip(&file, superblock)?;
    let refused = mounter.fails_as() == damaged;
    c.check(refused, "a file that cannot be mounted is damaged");
    flip(&file, superblock)?;
    c.check(mounter.mount().is_ok(), "whole again, it is mounted");
    c.check(is_nothing_left(), "nothing is left");

    let open = OpenOptions::new().write(true).open(&file)?;
    c.done(open.set_len(prog.size - 4096), "a file is cut short");
    drop(open);
    let seen = look_at(DRIVE.as_bytes(), list, &mut Marks::new());
    let short = seen.get("prog") == Some(&FileState::Damaged);
    c.check(short, "a short file is seen at a look");
    c.check(mounter.fails_as() == damaged, "and not mounted");
    fs::remove_file(&file)?;
    let is_missing = mounter.fails_as() == missing;
    c.check(is_missing, "one that is not there is missing");
    let status = run(&[TOOL, "run", "prog", "--", "/usr/bin/prog"]);
    c.check(status == 125, "125 from the tool then");
    Ok(())
}

fn tests(c: &Checks) -> io::Result<()> {
    make_dirs(DRIVE);
    c.done(mount_drive(), "the drive is mounted");
    let list = parse_list(&text(LIST_FILE)).unwrap_or_else(|why| {
        say(&why);
        Vec::new()
    });
    c.check(!list.is_empty(), "the list is read");
    for p in &list {
        let from = text(&format!("/files/{}", p.file));
        let copied = write(&on_drive(&p.path()), &from);
        c.check(copied, &format!("a file of {}", p.id));
    }
    write(&on_drive("ROMs/game"), b"game\n");
    write(&on_drive(IMAGE), &[b'I'; 4096]);

    let argv = [
        b"/usr/bin/prog".to_vec(),
        b"/usr/lib/libretro/more.so".into(),
    ];
    let mut mounter = Mounter {
        sys: Rc::new(RealProgramSys::new(|_: &str| false)),
        needs: needed(&list, &argv, |_: &str| true),
        names: DeviceNames::new(DEVICE_PREFIX),
    };
    let begun = Instant::now();
    let mounted = mounter.mount();
    let took = begun.elapsed().as_secs_f64() * 1000.0;
    let count = mounter.needs.len();
    say(&format!("mounted {count} programs in {took:.1} ms"));
    c.check(mounted.is_ok(), "the programs are mounted");
    let Ok(MountedPrograms { trees, devices }) = mounted else {
        return Ok(());
    };
    let status = start(Some(trees), &["all"])?.wait();
    let what = format!("the program sees what it has to, and nothing else ({status})");
    c.check(status == 0, &what);
    let as_before = !is_there("/usr/bin/prog") && is_there(&on_drive(PROGRAMS_FOLDER));
    c.check(as_before, "the session's own folders are as they were");
    let bad = devices.all.iter().any(|d| mounter.sys.bad_block(&d.name));
    c.check(!bad, "no block is wrong");
    drop(devices);
    let left = is_nothing_left();
    c.check(left, "no device is left once the launch has ended");

    session_that_dies(c, &mut mounter)?;
    safely_remove(c, &mut mounter)?;
    shaders(c, &mut mounter, &list)?;
    tool(c);
    spoiled_files(c, &mut mounter, &list)?;
    let gone = unmount_drive().is_ok() && is_drive_free() && is_nothing_left();
    c.check(gone, "the drive goes at the end");
    Ok(())
}

/// What the init scripts do on a device.
fn begin() -> io::Result<()> {
    for (kind, at) in [
        ("proc", "/proc"),
        ("sysfs", "/sys"),
        ("devtmpfs", "/dev"),
        ("tmpfs", "/run"),
        ("tmpfs", "/storage"),
        ("tmpfs", "/tmp"),
    ] {
        let _ = sys::mount_at(kind.as_bytes(), at.as_bytes(), kind, 0, "");
    }
    sys::mount_at(b"", b"/", "", sys::MS_REC | sys::MS_SHARED, "")?; // S00base
    make_dirs("/run/thimsy");
    let mut options = OpenOptions::new();
    let console = options.read(true).write(true).open("/dev/console")?;
    (0..3).try_for_each(|number| sys::as_standard(console.as_fd(), number))
}

fn main() -> ExitCode {
    if std::process::id() != 1 {
        let args: Vec<String> = std::env::args().skip(1).collect();
        return program(&args).into();
    }
    let c = Checks::default();
    if let Err(e) = begin() {
        say(&format!("the machine's start: {e}"));
    }
    // An error is a step between the checks that did not work.
    c.done(tests(&c), "every check was reached");
    println!("GUEST-DONE {} failed", c.failed.get());
    let _ = io::stdout().flush();
    sys::sync_all();
    sys::power_off_now(false);
    exit_now(0)
}
