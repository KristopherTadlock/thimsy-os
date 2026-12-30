// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-readahead: a start's files are read from the card before they are asked for (BOOT-1500, step 4).
//!
//!   thimsy-readahead [--root DIR] [--until FILE] [--limit SECONDS] [--report DIR] LIST
//!   thimsy-readahead --run [--root DIR] WANTED PROGRAM [ARGUMENT ...]
//!
//! The first form reads what LIST names into the kernel's page cache, in LIST's order, so that Nano and its libraries
//! find their pages in memory. It gives way to the rest of the start: its own work runs at the lowest CPU priority
//! (SCHED_IDLE), its requests ask for the idle I/O class, and it has one request of at most 1 MiB on its way at any
//! moment. Unpacking what it reads is not at that priority: EROFS does that in the kernel, mostly in a worker of high
//! priority, while this waits. S00base starts it as the start's first action, before any mount, and nothing ever waits
//! for it: a missing list, a file that has gone or changed, or no program at all only means that the start is as slow as
//! without it.
//!
//! SCHED_IDLE is not enough by itself: the kernel shares a core between sessions first (CONFIG_SCHED_AUTOGROUP), and
//! Nano has one of its own, so a lone idle program in another one would get that session's full share. So this makes
//! itself a session too and gives it the least weight there is (thimsy_base::session_weight), as soon as /proc is
//! mounted.
//!
//! It ends when the list does, when FILE of --until starts with "1" (the menu is on the screen), at the first read error
//! (a failing card: its retries would hold up Nano's own reads), or after --limit seconds (30 unless given; a read the
//! card is still busy with is not cut short). LIST is made with the image
//! (linux/board/common/post-image.d/lib/readahead_list.py). Its lines:
//!   OFFSET LENGTH PATH   that part of the file; LENGTH 0 is up to its end
//!   dir MAX PATH         every regular file in the folder and two folders below it, MAX bytes in all
//!   wait PATH            go on when PATH exists (/storage is mounted later than this starts)
//!   # ...                nothing
//! Only regular files are read, and a name that is a link is not followed: the folders under /storage are Nano's user's,
//! and this runs as root. Nothing that is read goes anywhere but the page cache. --root puts DIR before every path (the
//! tests). --report writes readahead-start and readahead-done (seconds since the kernel's start, as lib.sh's thimsy_mark
//! does) and readahead.txt into DIR when done, if DIR exists.
//!
//! The second form runs PROGRAM at the same low priorities, for work the start does beside Nano's (D12drivers' modules),
//! until the file WANTED is there: from then on something waits for PROGRAM, and it has the usual priorities, so that a
//! busy game cannot starve it. It exits as PROGRAM does (128 and the signal's number when one ended it), 127 when PROGRAM
//! cannot be started. WANTED "-": nothing waits for PROGRAM, and it keeps the low priorities to its end (D61ports' copy).
//!
//! It loads C's library alone (build.rs), and it is C's `main`, not Rust's: this has to be on its way before it reads
//! what others need, and Rust's start would look into /proc and at the descriptors first.

#![no_main]

use std::ffi::{CStr, CString, c_char, c_int};
use std::fs::{File, OpenOptions};
use std::io::{BufRead, BufReader, Read, Write};
use std::os::fd::{AsRawFd, RawFd};
use std::os::unix::ffi::OsStringExt;
use std::os::unix::fs::OpenOptionsExt;
use std::time::Duration;

use thimsy_base::process::{self, Program, SignalSet, Status, Wait};
use thimsy_base::session_weight::{LEAST_SESSION_NICE, set_session_nice};
use thimsy_base::sys::{self, O_DIRECTORY, O_NOFOLLOW, O_NONBLOCK, O_PATH, O_RDONLY};
use thimsy_base::{number, path as as_path, show, until_nul};

const BUFFER: usize = 64 * 1024;
const REQUEST: usize = sys::MOST_PARTS * BUFFER; // 1 MiB
const WAIT_STEP: Duration = Duration::from_millis(20);
const WANTED_STEP: Duration = Duration::from_millis(50);
const FOLDER_DEPTH: u32 = 2;
/// The longest path, with its NUL.
const PATH_MAX: usize = 4096;
const READ_ERROR: &str = "a read error";

/// Gives this process's session the least weight. True when there is nothing more to do: it is set, or this kernel has
/// no such groups. False while /proc is not mounted.
fn weigh_session(root: &[u8]) -> bool {
    // /proc there, but refused or without the file: the priorities are what is left.
    set_session_nice(root, "self", LEAST_SESSION_NICE)
        || CString::new([root, b"/proc/self"].concat()).map_or(true, |path| sys::exists(&path))
}

struct ReadAhead {
    root: Vec<u8>,
    until: Option<Vec<u8>>,
    deadline: f64,
    /// The session's weight is set, or there is none to set
    grouped: bool,
    files: u64,
    missing: u64,
    bytes: u64,
    /// Why it stopped before the list's end
    ended: Option<&'static str>,
    buffer: Vec<u8>,
}

impl ReadAhead {
    fn over(&mut self) -> bool {
        if !self.grouped {
            self.grouped = weigh_session(&self.root);
        }
        if self.ended.is_some() {
            return true;
        }
        if sys::seconds_up() >= self.deadline {
            self.ended = Some("the time was up");
        } else if let Some(until) = &self.until {
            let mut first = [0];
            let shown = OpenOptions::new()
                .read(true)
                .custom_flags(O_NOFOLLOW | O_NONBLOCK)
                .open(as_path(until))
                .and_then(|mut file| file.read(&mut first));
            if matches!(shown, Ok(1)) && first == *b"1" {
                self.ended = Some("the menu is on the screen");
            }
        }
        self.ended.is_some()
    }

    /// The root and a path from the list; None when it is longer than a path can be.
    fn place(&self, path: &[u8]) -> Option<CString> {
        let whole = [&self.root, path].concat();
        if whole.is_empty() || whole.len() >= PATH_MAX {
            return None;
        }
        CString::new(whole).ok()
    }

    /// `length` 0: up to the end. Returns the bytes read.
    fn read_part(&mut self, at: RawFd, path: &CStr, offset: u64, length: u64) -> u64 {
        let file = sys::open_at(at, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK).map(File::from);
        if let Err(e) = &file
            && matches!(sys::code(e), sys::EIO | sys::EUCLEAN)
        {
            self.ended = Some(READ_ERROR);
        }
        let regular = |file: &File| file.metadata().is_ok_and(|m| m.is_file());
        let Some(file) = file.ok().filter(regular) else {
            self.missing += 1;
            return 0;
        };
        self.files += 1;
        // The kernel then reads what is asked for in one piece and nothing beyond it.
        sys::advise_random(file.as_raw_fd());
        let mut done = 0;
        while length == 0 || done < length {
            if done != 0 && self.over() {
                break;
            }
            // One request, and every part of it into the same buffer: nobody looks at what was read, and a small buffer
            // stays in the CPU's cache.
            let left = usize::try_from(length - done.min(length)).unwrap_or(REQUEST);
            let ask = if length == 0 {
                REQUEST
            } else {
                left.min(REQUEST)
            };
            let at = offset.saturating_add(done);
            match sys::read_and_drop(file.as_raw_fd(), &mut self.buffer, at, ask) {
                Ok(0) => break,
                Ok(n) => done += n as u64,
                Err(e) if sys::code(&e) == sys::EINTR => {}
                Err(_) => {
                    self.ended = Some(READ_ERROR);
                    break;
                }
            }
        }
        self.bytes += done;
        done
    }

    /// Reads the folder's files, up to `left` bytes in all; returns what is left of them.
    fn read_folder(&mut self, at: RawFd, path: &CStr, depth: u32, mut left: u64) -> u64 {
        let folder = sys::open_at(at, path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW).and_then(|fd| {
            let number = fd.as_raw_fd(); // the names keep it open
            Ok((number, sys::Names::new(fd)?))
        });
        let Ok((folder, names)) = folder else {
            if depth == FOLDER_DEPTH {
                self.missing += 1;
            }
            return left;
        };
        for name in names {
            if left == 0 || self.over() {
                break;
            }
            if name.to_bytes().starts_with(b".") {
                continue;
            }
            let about = sys::open_at(folder, &name, O_PATH | O_NOFOLLOW)
                .and_then(|fd| File::from(fd).metadata());
            let Ok(about) = about else {
                continue;
            };
            if about.is_dir() {
                if depth > 0 {
                    left = self.read_folder(folder, &name, depth - 1, left);
                }
            } else if about.is_file() && about.len() > 0 {
                left -= self.read_part(folder, &name, 0, left);
            }
        }
        left
    }

    fn line(&mut self, text: &[u8]) {
        if let Some(path) = text.strip_prefix(b"wait ") {
            if let Some(path) = self.place(path) {
                while !sys::exists(&path) && !self.over() {
                    std::thread::sleep(WAIT_STEP);
                }
            }
        } else if let Some(rest) = text.strip_prefix(b"dir ") {
            if let Some((most, path)) = leading_number(rest)
                && let Some(path) = self.place(path)
            {
                self.read_folder(sys::AT_FDCWD, &path, FOLDER_DEPTH, most);
            }
        } else if let Some((offset, rest)) = leading_number(text)
            && let Some((length, path)) = leading_number(rest)
            && let Some(path) = self.place(path)
        {
            self.read_part(sys::AT_FDCWD, &path, offset, length);
        }
    }

    fn report(&self, folder: &[u8], start: f64) {
        let end = sys::seconds_up();
        let all = format!(
            "{start:.2} to {end:.2}: {} KiB read, {} parts, {} missing; {}\n",
            self.bytes / 1024,
            self.files,
            self.missing,
            self.ended.unwrap_or("the whole list")
        );
        for (name, text) in [
            ("readahead-start", format!("{start:.2}\n")),
            ("readahead-done", format!("{end:.2}\n")),
            ("readahead.txt", all),
        ] {
            let file = OpenOptions::new()
                .write(true)
                .create(true)
                .truncate(true)
                .mode(0o644)
                .custom_flags(O_NOFOLLOW)
                .open(as_path(&[folder, b"/", name.as_bytes()].concat()));
            let Ok(mut file) = file else {
                return;
            };
            let _ = file.write_all(text.as_bytes()); // a report that is not written is missed by nobody
        }
    }
}

/// A number with a space after it, and what is behind both.
fn leading_number(text: &[u8]) -> Option<(u64, &[u8])> {
    if !text.first()?.is_ascii_digit() {
        return None;
    }
    let (n, rest) = number::unsigned_long(text)?;
    Some((n, rest.strip_prefix(b" ")?))
}

fn usage() -> i32 {
    eprint!(
        "usage: thimsy-readahead [--root DIR] [--until FILE] [--limit SECONDS] [--report DIR] LIST\n\
         \x20      thimsy-readahead --run [--root DIR] WANTED PROGRAM [ARGUMENT ...]\n"
    );
    64
}

fn become_program(program: &Program, name: &[u8]) -> i32 {
    let error = program.exec();
    eprintln!("thimsy-readahead: {}: {}", show(name), sys::strerror(error));
    127
}

/// The program is lowered before it starts and raised by this process, which keeps the usual priority: a starved program
/// could not raise itself. It stops itself once it has its own session, so that nothing it still does on its own can undo
/// a raise.
fn run(root: &[u8], wanted: &[u8], argv: &[Vec<u8>]) -> i32 {
    let Some(program) = Program::new(argv, &[]) else {
        return usage();
    };
    let own_least_session = || {
        if process::own_session() {
            weigh_session(root);
        }
    };
    if wanted == b"-" {
        // Nothing ever waits for it, so nobody has to raise it.
        own_least_session();
        process::set_idle_priorities(0, true);
        return become_program(&program, &argv[0]);
    }
    let is_wanted = || CString::new(wanted).is_ok_and(|path| sys::exists(&path));
    if is_wanted() {
        return become_program(&program, &argv[0]);
    }
    process::default_action(process::SIGCHLD); // ignored, there would be no exit status
    let child_ended = SignalSet::new(&[process::SIGCHLD]);
    let before = child_ended.block(); // for the wait below
    // SAFETY: this process has one thread, so the child may do what this one may.
    let pid = match unsafe { process::fork_process() } {
        Ok(pid) if pid > 0 => pid,
        forked => {
            if forked.is_ok() {
                own_least_session();
                process::raise_signal(process::SIGSTOP);
            }
            before.set();
            return become_program(&program, &argv[0]); // no second process: as without this program
        }
    };
    let mut ended = process::wait_child(pid, Wait::EndOrStop);
    if matches!(ended, Ok(Some((_, Status::Stopped)))) {
        process::set_idle_priorities(pid, true);
        let _ = process::send_signal(pid, process::SIGCONT);
        ended = loop {
            ended = process::wait_child(pid, Wait::Now);
            if !matches!(ended, Ok(None)) {
                break ended;
            }
            if is_wanted() {
                set_session_nice(root, &pid.to_string(), 0);
                process::set_idle_priorities(pid, false);
                break process::wait_child(pid, Wait::End);
            }
            child_ended.wait(WANTED_STEP);
        };
    }
    match ended {
        Ok(Some((_, status))) => status.shell_code(),
        _ => 127,
    }
}

fn read_ahead(args: &[Vec<u8>]) -> i32 {
    let mut root = Vec::new();
    let mut until = None;
    let mut report = None;
    let mut limit = 30;
    let mut rest = args;
    while let [option, value, after @ ..] = rest
        && option.starts_with(b"-")
    {
        match &option[..] {
            b"--root" => root = value.clone(),
            b"--until" => until = Some(value.clone()),
            b"--report" => report = Some(value),
            b"--limit" => {
                limit = match number::long(value) {
                    Some(n @ 0..=3600) if !value.is_empty() => n,
                    _ => return usage(),
                }
            }
            _ => return usage(),
        }
        rest = after;
    }
    let [list] = rest else {
        return usage();
    };
    if list.is_empty() || list.starts_with(b"-") {
        return usage();
    }
    let start = sys::seconds_up();
    process::set_idle_priorities(0, true);
    let mut all = ReadAhead {
        root,
        until,
        deadline: start + limit as f64,
        // In its parent's session, whose weight is not this program's to change, there is nothing to set.
        grouped: !process::own_session(),
        files: 0,
        missing: 0,
        bytes: 0,
        ended: None,
        buffer: vec![0; BUFFER],
    };
    let Ok(list) = File::open(as_path(list)) else {
        return 0; // no list: the start goes on as it did without one
    };
    let mut list = BufReader::new(list);
    let mut line = Vec::new();
    while !all.over() {
        line.clear();
        if !matches!(list.read_until(b'\n', &mut line), Ok(1..)) {
            break;
        }
        let text = line.strip_suffix(b"\n").unwrap_or(&line);
        let text = until_nul(text);
        if !text.is_empty() && !text.starts_with(b"#") {
            all.line(text);
        }
    }
    if let Some(folder) = report {
        all.report(folder, start);
    }
    0
}

// SAFETY: C's start calls the one function of this name, with the arguments that std::env has too.
#[unsafe(no_mangle)]
pub extern "C" fn main(_count: c_int, _arguments: *const *const c_char) -> c_int {
    let args: Vec<Vec<u8>> = std::env::args_os()
        .skip(1)
        .map(OsStringExt::into_vec)
        .collect();
    let Some((b"--run", rest)) = args.split_first().map(|(first, rest)| (&first[..], rest)) else {
        return read_ahead(&args);
    };
    let (root, rest) = match rest {
        [option, root, rest @ ..] if option == b"--root" => (&root[..], rest),
        rest => (&b""[..], rest),
    };
    match rest {
        [wanted, argv @ ..] if !argv.is_empty() => run(root, wanted, argv),
        _ => usage(),
    }
}
