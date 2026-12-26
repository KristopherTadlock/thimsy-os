//! Keeps the computer awake while a step writes to a device or a card. One
//! that falls asleep in the middle of a flash cuts the USB connection and
//! leaves the device half written.
//!
//! Only the writing itself holds it: the run of the flashing tool (which
//! also waits for the device, for a limited time, and reads the backups
//! first), the unlock, the card write with its check, and preparing
//! storage. A build or a download doesn't: sleep only delays those.
//!
//! The request ends with the step, however that ends. [`Awake`] is dropped
//! on success, on an error and on a panic; for an engine that is stopped or
//! killed, see each `system` below. The screen may still go dark, and
//! closing a laptop's lid or choosing Sleep can still put it to sleep.
//!
//! It never stops a step: a computer that can't be asked is one log line.

use crate::events::Reporter;
use std::marker::PhantomData;

/// The computer stays awake until this is dropped.
#[must_use = "dropping it lets the computer sleep again"]
pub(crate) struct Awake {
    _held: Option<keeper::Held>,
    /// Windows ties the request to the thread that made it, so it has to be
    /// given back there: this can't be sent to another one.
    _this_thread: PhantomData<*const ()>,
}

impl Awake {
    /// Asks for it. `what` is the English title of the step, one that is
    /// translated already: Linux desktops show it as the reason.
    pub(crate) fn hold(what: &str, rep: &Reporter) -> Awake {
        let held = keeper::hold(&crate::i18n::tr(what));
        if let Err(e) = &held {
            rep.info(format!(
                "couldn't ask this computer to stay awake ({e}); going on without"
            ));
        }
        Awake {
            _held: held.ok(),
            _this_thread: PhantomData,
        }
    }
}

/// Windows drops the request with the thread that made it, so also when the
/// engine crashes or is ended from outside.
#[cfg(windows)]
pub(crate) mod system {
    use std::io;

    pub const ES_CONTINUOUS: u32 = 0x8000_0000;
    pub const ES_SYSTEM_REQUIRED: u32 = 0x0000_0001;

    // Declared here: windows-sys has it behind a feature of its own.
    #[link(name = "kernel32")]
    extern "system" {
        fn SetThreadExecutionState(flags: u32) -> u32;
    }

    /// Sets this thread's state. Returns the one before, 0 when refused.
    pub fn set(flags: u32) -> u32 {
        // SAFETY: takes and returns plain numbers.
        unsafe { SetThreadExecutionState(flags) }
    }

    pub struct Held;

    pub fn hold(_why: &str) -> io::Result<Held> {
        if set(ES_CONTINUOUS | ES_SYSTEM_REQUIRED) == 0 {
            return Err(io::Error::other("Windows said no"));
        }
        Ok(Held)
    }

    impl Drop for Held {
        fn drop(&mut self) {
            set(ES_CONTINUOUS);
        }
    }
}

/// macOS and Linux have programs that keep the computer awake for as long as
/// they run. They end with the engine too when it can't end them itself
/// (killed, or stopped by a signal).
#[cfg(unix)]
pub(crate) mod system {
    use std::io;
    use std::process::{Child, Command, Stdio};

    pub struct Held(pub Vec<Child>);

    pub fn hold(why: &str) -> io::Result<Held> {
        hold_with(commands(why))
    }

    /// caffeinate comes with macOS. `-w` ends it with the engine.
    #[cfg(target_os = "macos")]
    pub fn commands(_why: &str) -> Vec<Command> {
        let mut caffeinate = Command::new("/usr/bin/caffeinate");
        caffeinate.args(["-i", "-w", &std::process::id().to_string()]);
        vec![caffeinate]
    }

    /// Both hold the computer awake while the command they are given runs.
    /// That is a `cat` reading from the engine: it ends when the engine is
    /// gone. systemd's covers most desktops; GNOME only asks its own session
    /// before it suspends an idle computer. Either may not be installed.
    #[cfg(target_os = "linux")]
    pub fn commands(why: &str) -> Vec<Command> {
        let mut logind = Command::new("systemd-inhibit");
        logind.args(["--what=sleep:idle", "--mode=block"]);
        logind.args(["--who=Thimsy Installer", &format!("--why={why}"), "cat"]);
        let mut gnome = Command::new("gnome-session-inhibit");
        gnome.args(["--app-id", "Thimsy Installer", "--reason", why]);
        gnome.args(["--inhibit", "suspend", "cat"]);
        vec![logind, gnome]
    }

    #[cfg(not(any(target_os = "macos", target_os = "linux")))]
    pub fn commands(_why: &str) -> Vec<Command> {
        Vec::new()
    }

    /// Starts those of `commands` that are there; an error when none is.
    pub fn hold_with(commands: Vec<Command>) -> io::Result<Held> {
        let mut helpers = Vec::new();
        let mut error = io::Error::from(io::ErrorKind::Unsupported);
        for mut command in commands {
            // Not the engine's output: the app reads that to its end, and
            // a helper would keep it open.
            command
                .stdin(Stdio::piped())
                .stdout(Stdio::null())
                .stderr(Stdio::null());
            match command.spawn() {
                Ok(child) => helpers.push(child),
                Err(e) => error = e,
            }
        }
        if helpers.is_empty() {
            return Err(error);
        }
        Ok(Held(helpers))
    }

    impl Drop for Held {
        fn drop(&mut self) {
            for helper in &mut self.0 {
                // Killed, so the wait is short. It also closes the pipe,
                // which ends the helper's own `cat`.
                let _ = helper.kill();
                let _ = helper.wait();
            }
        }
    }
}

#[cfg(not(test))]
use self::system as keeper;
#[cfg(test)]
use self::test as keeper;

/// Stands in for the system in tests, per thread, and notes what was held
/// when. The system's own part is tested in `tests/awake.rs`.
#[cfg(test)]
pub(crate) mod test {
    use crate::events::{Event, Reporter, Sink};
    use std::cell::Cell;
    use std::io;
    use std::sync::{Arc, Mutex};

    thread_local! {
        static HELD: Cell<bool> = const { Cell::new(false) };
        static ASKED: Cell<u32> = const { Cell::new(0) };
        /// The system says no.
        pub static REFUSES: Cell<bool> = const { Cell::new(false) };
    }

    pub struct Held;

    pub fn hold(_why: &str) -> io::Result<Held> {
        ASKED.with(|a| a.set(a.get() + 1));
        if REFUSES.with(|r| r.get()) {
            return Err(io::Error::other("refused by the test"));
        }
        // Windows has one state per thread: the inner of two would end both.
        assert!(!HELD.with(|h| h.replace(true)), "held twice");
        Ok(Held)
    }

    impl Drop for Held {
        fn drop(&mut self) {
            HELD.with(|h| h.set(false));
        }
    }

    /// Whether this thread holds the computer awake right now.
    pub fn held() -> bool {
        HELD.with(|h| h.get())
    }

    /// How often this thread asked for it so far.
    pub fn asked() -> u32 {
        ASKED.with(|a| a.get())
    }

    /// Notes for every event whether the computer was held awake at it.
    #[derive(Default)]
    pub struct Span(Mutex<Vec<(String, bool)>>);

    impl Sink for Span {
        fn emit(&self, event: &Event) {
            let name = match event {
                Event::Stage { stage, .. } => stage,
                Event::Progress { label, .. } => label,
                Event::Prompt { id, .. } => id,
                Event::Log { message, .. } => message,
                _ => return,
            };
            self.0.lock().unwrap().push((name.clone(), held()));
        }
    }

    impl Span {
        pub fn reporter() -> (Reporter, Arc<Span>) {
            let span = Arc::new(Span::default());
            (Reporter::new(span.clone()), span)
        }

        /// Whether the computer was held awake at the events of that name:
        /// a stage, a prompt's id, a progress label or a log line. `None`
        /// when there was none, or when they differ.
        pub fn at(&self, name: &str) -> Option<bool> {
            let events = self.0.lock().unwrap();
            let mut held = events.iter().filter(|(n, _)| n == name).map(|(_, h)| *h);
            let first = held.next()?;
            held.all(|h| h == first).then_some(first)
        }
    }
}
