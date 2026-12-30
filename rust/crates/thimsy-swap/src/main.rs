// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-swap: compressed memory and the swap file on the games drive (DECISIONS.md CU-MEMORY). One command, one line
//! of result, and it ends. D15swap starts the area, thimsy-session's Swap module asks for the rest and rcK ends it.
//! stack.rs has how it works.
//!
//! ```text
//!   start               compressed memory, with a card behind it that has no file yet
//!   place DRIVE         the drive that may hold the file: its folder, covered
//!   write BUDGET URGENT AGE,AGE,...   old pages to the card (bytes; the kernel's ages in seconds)
//!   trim [short]        the file cut to what is in use; "short": because the drive is nearly full
//!   fold                everything back into memory, the file gone, a new key
//!   release             the same, and the drive let go
//!   off                 everything gone, for the shutdown
//!   status              how things stand
//! ```
//!
//! Exit 0 with "ok ...", 1 with "error ... why=...", 2 for a wrong command line.

#![forbid(unsafe_code)]

use std::fs::{self, DirBuilder, File, OpenOptions, TryLockError};
use std::io::Write;
use std::os::unix::ffi::OsStringExt;
use std::os::unix::fs::{DirBuilderExt, OpenOptionsExt};
use std::process::ExitCode;

use nano_rules::swap_plan;
use thimsy_base::number;
use thimsy_base::sys::{self, EAGAIN, EEXIST, EPERM, O_NOFOLLOW};
use thimsy_swap::kernel::{self, Kernel};
use thimsy_swap::stack::{SwapStack, WriteOrder};
use thimsy_swap::sys::{Outcome, SwapSys};
use thimsy_swap::{RESULT, RUN_DIR};

const LOCK_WAIT_MS: i64 = 15_000;

const USAGE: &str = "usage: thimsy-swap start | place DRIVE | write BUDGET URGENT AGES | trim [short] | fold | \
                     release | off | status\n";

enum Command {
    Start,
    Place(Vec<u8>),
    Write(WriteOrder),
    Trim { drive_short: bool },
    Fold,
    Release,
    Off,
    Status,
}

/// None is a usage error.
fn parse(args: &[Vec<u8>]) -> Option<Command> {
    let args: Vec<&[u8]> = args.iter().map(Vec::as_slice).collect();
    let number = |text| number::exact(text).filter(|n| *n >= 0);
    Some(match args[..] {
        [b"start"] => Command::Start,
        [b"place", drive] if drive.starts_with(b"/") => Command::Place(drive.to_vec()),
        [b"write", budget, urgent, ages] => {
            // One comma may end the list.
            let ages = ages.strip_suffix(b",").unwrap_or(ages);
            let ages: Vec<i64> = ages
                .split(|c| *c == b',')
                .map(number)
                .collect::<Option<_>>()?;
            Command::Write(WriteOrder {
                budget: number(budget)?,
                urgent: number(urgent)?,
                ages: Some(ages).filter(|ages| ages.len() == swap_plan::AGES.len())?,
                max_ms: WriteOrder::MAX_MS,
            })
        }
        [b"trim"] => Command::Trim { drive_short: false },
        [b"trim", b"short"] => Command::Trim { drive_short: true },
        [b"fold"] => Command::Fold,
        [b"release"] => Command::Release,
        [b"off"] => Command::Off,
        [b"status"] => Command::Status,
        _ => return None,
    })
}

fn print(line: &[u8]) {
    let _ = std::io::stdout().write_all(line);
}

fn failed(what: &str, error: i32) -> ExitCode {
    print(format!("error state=unknown why={what}: {}\n", sys::strerror(error)).as_bytes());
    ExitCode::FAILURE
}

/// One run at a time, and never two for long.
fn lock(kernel: &mut Kernel) -> Outcome<File> {
    let lock = OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(O_NOFOLLOW)
        .open(format!("{RUN_DIR}/lock"))
        .map_err(|e| sys::code(&e))?;
    let until = kernel.now_ms() + LOCK_WAIT_MS;
    loop {
        match lock.try_lock() {
            Ok(()) => return Ok(lock),
            Err(TryLockError::Error(e)) => return Err(sys::code(&e)),
            Err(TryLockError::WouldBlock) if kernel.stopped() || kernel.now_ms() >= until => {
                return Err(EAGAIN);
            }
            Err(TryLockError::WouldBlock) => kernel.sleep_ms(50),
        }
    }
}

fn main() -> ExitCode {
    sys::default_sigpipe();
    let args: Vec<_> = std::env::args_os()
        .skip(1)
        .map(OsStringExt::into_vec)
        .collect();
    let Some(command) = parse(&args) else {
        let _ = std::io::stderr().write_all(USAGE.as_bytes());
        return ExitCode::from(2);
    };
    if sys::effective_ids().0 != 0 {
        return failed("thimsy-swap", EPERM);
    }

    kernel::private_files();
    match DirBuilder::new().mode(0o700).create(RUN_DIR) {
        Err(e) if e.raw_os_error() != Some(EEXIST) => return failed(RUN_DIR, sys::code(&e)),
        _ => {}
    }
    let mut kernel = Kernel::new();
    let _lock = match lock(&mut kernel) {
        Ok(lock) => lock,
        Err(e) => return failed("the lock", e),
    };
    let _ = fs::remove_file(RESULT); // never an earlier run's for this one's
    // It makes memory for others, so it must not wait for any itself.
    kernel::lock_memory();
    let _ = kernel.write("/proc/self/oom_score_adj", "-1000");

    let mut stack = SwapStack::new(&mut kernel);
    let outcome = match command {
        Command::Start => stack.start(),
        Command::Place(drive) => stack.place(&drive),
        Command::Write(order) => stack.write_old(&order),
        Command::Trim { drive_short } => stack.trim(drive_short),
        Command::Fold => stack.fold(),
        Command::Release => stack.release(),
        Command::Off => stack.off(),
        Command::Status => stack.status(),
    };
    let line = stack.report(&outcome).line();
    // For thimsy-session, which reads it when the program has ended.
    let _ = kernel::replace_file(RESULT, &line);
    print(&line);
    if outcome.is_ok() {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parsed(line: &str) -> Option<Command> {
        parse(
            &line
                .split(' ')
                .map(|word| word.as_bytes().to_vec())
                .collect::<Vec<_>>(),
        )
    }

    #[test]
    fn a_wrong_command_line_is_no_command() {
        for line in [
            "",
            "begin",
            "start now",
            "place",
            "place drive",
            "place /drive more",
            "trim long",
            "status -v",
            "write 1 2",
            "write 1 2 3",
            "write 1 2 1,2,3,4,5",
            "write 1 2 1,2,3,4,5,6,7",
            "write 1 2 1,2,3,4,5,-6",
            "write 1 2 1,2,3,4,,6",
            "write 1 2 1,2,3,4,5,6,,",
            "write 1 2x 1,2,3,4,5,6",
            "write -1 2 1,2,3,4,5,6",
            "write 1 99999999999999999999 1,2,3,4,5,6",
        ] {
            assert!(parsed(line).is_none(), "{line:?}");
        }
    }

    #[test]
    fn an_order_to_write() {
        for ages in ["0,5600,3800,2600,2120,10", "0,5600,3800,2600,2120,10,"] {
            let Some(Command::Write(order)) = parsed(&format!("write 10 20 {ages}")) else {
                panic!("{ages:?}");
            };
            assert_eq!((order.budget, order.urgent), (10, 20));
            assert_eq!(order.ages, [0, 5600, 3800, 2600, 2120, 10]);
            assert_eq!(order.max_ms, 60_000);
        }
    }
}
