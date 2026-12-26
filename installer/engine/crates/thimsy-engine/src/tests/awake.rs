//! Keeping the computer awake: what each step relies on, and the system's
//! own part. That a step holds it while it writes, and only then, is tested
//! with that step.
use crate::awake::test::{held, Span, REFUSES};
use crate::awake::{system, Awake};
use std::time::{Duration, Instant};

#[test]
fn held_until_it_is_dropped() {
    let (rep, _) = Span::reporter();
    let awake = Awake::hold("Installing Thimsy", &rep);
    assert!(held());
    drop(awake);
    assert!(!held());
}

#[test]
fn a_step_that_panics_lets_go() {
    let ended = std::panic::catch_unwind(|| {
        let (rep, _) = Span::reporter();
        let _awake = Awake::hold("Installing Thimsy", &rep);
        assert!(held());
        panic!("the step crashed");
    });
    assert!(ended.is_err());
    assert!(!held());
}

#[test]
fn a_computer_that_cant_be_asked_is_one_log_line() {
    REFUSES.with(|r| r.set(true));
    let (rep, span) = Span::reporter();
    let awake = Awake::hold("Installing Thimsy", &rep);
    let line = "couldn't ask this computer to stay awake (refused by the test); going on without";
    assert_eq!(span.at(line), Some(false));
    drop(awake);
    assert!(!held());
    REFUSES.with(|r| r.set(false));
}

/// The real request, on whatever computer runs this. One without systemd
/// has nothing to ask; that is an error, not a wait.
#[test]
fn the_systems_own_request_never_waits() {
    let started = Instant::now();
    drop(system::hold("Installing Thimsy"));
    assert!(started.elapsed() < Duration::from_secs(20));
}

#[cfg(windows)]
#[test]
fn windows_is_told_for_as_long_as_it_is_held() {
    // Setting the state is the only way to read it.
    let required = || {
        let now = system::set(system::ES_CONTINUOUS);
        system::set(now);
        now & system::ES_SYSTEM_REQUIRED != 0
    };
    assert!(!required());
    let held = system::hold("Installing Thimsy").unwrap();
    assert!(required());
    drop(held);
    assert!(!required());
}

#[cfg(target_os = "macos")]
#[test]
fn caffeinate_is_there_and_ends_with_the_engine() {
    let commands = system::commands("Installing Thimsy");
    let program = std::path::Path::new(commands[0].get_program());
    assert!(program.is_file(), "{program:?}");
    let args: Vec<_> = commands[0].get_args().collect();
    let engine = std::process::id().to_string();
    assert_eq!(args, ["-i", "-w", engine.as_str()]);
}

#[cfg(target_os = "linux")]
#[test]
fn linux_helpers_run_a_cat_and_give_the_reason() {
    let commands = system::commands("Writing the card");
    assert_eq!(commands.len(), 2);
    for command in &commands {
        let args: Vec<_> = command.get_args().map(|a| a.to_str().unwrap()).collect();
        assert_eq!(args.last(), Some(&"cat"), "{args:?}");
        assert!(
            args.iter().any(|a| a.ends_with("Writing the card")),
            "{args:?}"
        );
    }
}

#[cfg(unix)]
#[test]
fn a_helper_is_gone_when_the_step_is_over() {
    let held = system::hold_with(vec![std::process::Command::new("cat")]).unwrap();
    let helper = held.0[0].id() as libc::pid_t;
    // SAFETY: signal 0 only asks whether the process is there.
    let there = || unsafe { libc::kill(helper, 0) == 0 };
    assert!(there());
    drop(held);
    assert!(!there());
}

/// An engine that was killed can't end its helpers, but its end of their
/// pipe is closed then.
#[cfg(target_os = "linux")]
#[test]
fn a_helper_ends_by_itself_when_the_engine_is_gone() {
    let mut held = system::hold_with(vec![std::process::Command::new("cat")]).unwrap();
    let helper = &mut held.0[0];
    assert!(helper.try_wait().unwrap().is_none());
    drop(helper.stdin.take());
    let closed = Instant::now();
    while helper.try_wait().unwrap().is_none() {
        assert!(closed.elapsed() < Duration::from_secs(20), "still there");
        std::thread::sleep(Duration::from_millis(20));
    }
}

#[cfg(unix)]
#[test]
fn a_program_that_isnt_installed_is_left_out() {
    use std::process::Command;
    let missing = || Command::new("definitely-not-a-thimsy-helper");
    let held = system::hold_with(vec![missing(), Command::new("cat"), missing()]).unwrap();
    assert_eq!(held.0.len(), 1);
    // None of them: an error, which the step only logs.
    let error = system::hold_with(vec![missing(), missing()]).err().unwrap();
    assert_eq!(error.kind(), std::io::ErrorKind::NotFound);
}
