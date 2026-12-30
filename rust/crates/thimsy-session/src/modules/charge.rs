// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Charge (CHARGE-SCREEN; FEATURE-GAPS Y-10; DECISIONS.md CU-CHARGE-SCREEN): charging while off. When a charger
//! switched the device on, U-Boot's boot.cmd adds thimsy.boot_reason=charger to the command line (patch 0900 in
//! gpl/board/rk3566/uboot/patches/) and S00base records it as sys.thimsy.boot.reason. Then, instead of Nano and the
//! deferred services, the session shows the charge screen, thimsy-charge (rust/crates/thimsy-charge), as Android's
//! off-mode charger shows its battery:
//!
//!   start     at the session's start, before Nano: the module holds Nano (Context::hold_nano_for_launch; the
//!             supervisor then spawns no Nano at all, CU-CHARGE-SCREEN-3) and starts thimsy-charge with the device's
//!             facts (device.json's panel.rotation and power.key.match.name).
//!   boot      thimsy-charge exits 0 after Power is held 2 s (Android's charger): the hold ends and the session starts
//!             Nano as on any boot, without a restart; Nano's first frame then runs the deferred services. The same
//!             when thimsy-charge fails or dies (it could not show the screen: the device boots as it did without the
//!             feature).
//!   poweroff  thimsy-charge exits 3 when the charger stayed out 10 s (Android's charger): the session's orderly
//!             power-off.
//!
//! sys.thimsy.charge.state says where it is ("charging", "boot", "poweroff"), so a session that starts again in the
//! same boot (a crash) does not show the charge screen a second time once it ended; while it was still charging, the
//! new session stops the old screen (its pid is in /run/thimsy/charge.pid) and starts its own. Nothing runs on any
//! other boot: the module reads one key at its start and does nothing more.

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::json::Value;
use thimsy_base::process::{SIGKILL, SIGTERM, Status, send_signal};
use thimsy_base::show;

use crate::core::module::{Context, Module, SpawnSpec};
use crate::io::proc::{exit_code, read_pid_file};

pub fn make() -> Box<dyn Module> {
    Box::new(Charge::default())
}

/// S00base's record
pub const BOOT_REASON_KEY: &str = "sys.thimsy.boot.reason";
pub const STATE_KEY: &str = "sys.thimsy.charge.state";
pub const PID_FILE: &str = "/run/thimsy/charge.pid";
pub const TOOL: &str = "/usr/bin/thimsy-charge";
const LOG: &str = "/run/thimsy/log/charge.log";
/// Its /proc/<pid>/comm
const PROGRAM: &[u8] = b"thimsy-charge";

/// thimsy-charge's exit codes (rust/crates/thimsy-charge/src/core/args.rs, EXIT_BOOT and EXIT_POWER_OFF; the same
/// numbers, written again here: two programs).
pub const EXIT_BOOT: i32 = 0;
pub const EXIT_POWER_OFF: i32 = 3;

/// Suspend between the screen's refreshes (thimsy-charge --suspend). Off until Phase 0 shows on an ARC that the RK817
/// keeps charging in suspend and that the RTC alarm and the power key wake it (TODO.md, "Catch-up CHARGE-SCREEN");
/// until then the program sleeps in poll() with the panel off.
const SUSPEND: bool = false;

/// How the charge screen ended.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum End {
    Boot,
    PowerOff,
}

impl End {
    pub fn of(status: Status) -> Self {
        if exit_code(status) == EXIT_POWER_OFF {
            Self::PowerOff
        } else {
            Self::Boot
        }
    }
}

/// thimsy-charge's command line for this device: --rotation from panel.rotation (0, 90, 180 or 270 only), --power-key
/// from power.key.match.name, --suspend when asked.
pub fn command_line(tool: Vec<u8>, device: &Value, suspend: bool) -> Vec<Vec<u8>> {
    let mut argv = vec![tool];
    if let Some(turn @ (0 | 90 | 180 | 270)) = device["panel"]["rotation"].as_int() {
        argv.extend([b"--rotation".to_vec(), turn.to_string().into_bytes()]);
    }
    let key = device["power"]["key"]["match"]["name"].as_bytes();
    if let Some(key) = key.filter(|key| !key.is_empty()) {
        argv.extend([b"--power-key".to_vec(), key.to_vec()]);
    }
    if suspend {
        argv.push(b"--suspend".to_vec());
    }
    argv
}

/// thimsy-charge did not start: boot on from the loop.
const TIMER_BOOT_ON: i32 = 1;

#[derive(Default)]
struct Charge {
    /// The charge screen's pid
    screen: Option<i32>,
}

fn set_state(ctx: &Context, state: &str) {
    ctx.set(STATE_KEY, state);
}

/// Whether the program that a pid names is thimsy-charge (a pid file of an earlier session may name another process by
/// now).
fn is_charge_screen(ctx: &Context, pid: i32) -> bool {
    let comm = || ctx.sysfs().read_line(format!("/proc/{pid}/comm"));
    pid > 1 && comm().is_some_and(|comm| comm.trim_ascii() == PROGRAM)
}

fn remove_pid_file(ctx: &Context) {
    let _ = std::fs::remove_file(thimsy_base::path(&ctx.path(PID_FILE)));
}

/// A session that starts again while an earlier one's charge screen runs: that screen holds the panel and the power
/// key, so it goes first. SIGKILL: it has nothing to save; the new one waits for the display to be free (thimsy-charge
/// retries the panel for 2 s).
fn stop_leftover(ctx: &Context) {
    let old = read_pid_file(&ctx.path(PID_FILE));
    if is_charge_screen(ctx, old) {
        ctx.log(format!(
            "stopping the charge screen an earlier session started ({old})"
        ));
        let _ = send_signal(old, SIGKILL);
    }
    remove_pid_file(ctx);
}

/// The normal boot goes on: Nano starts (the supervisor's launch ends), then at its first frame the deferred services.
fn boot(ctx: &Context, why: &str) {
    set_state(ctx, "boot");
    ctx.kmsg(format!("charge screen over ({why}): starting Nano"));
    ctx.launch_ended();
}

impl Charge {
    fn exited(&mut self, ctx: &Context, pid: i32, status: Status) {
        if self.screen != Some(pid) {
            return;
        }
        self.screen = None;
        remove_pid_file(ctx);
        if End::of(status) == End::PowerOff {
            set_state(ctx, "poweroff");
            ctx.kmsg("the charger was unplugged: powering off");
            // The orderly power-off; Nano stays held, so nothing starts meanwhile.
            ctx.request("poweroff");
            return;
        }
        match exit_code(status) {
            EXIT_BOOT => boot(ctx, "Power held"),
            ..0 => boot(ctx, "thimsy-charge died"),
            code => boot(ctx, &format!("thimsy-charge exited {code}")),
        }
    }
}

impl Module for Charge {
    fn name(&self) -> &'static str {
        "Charge"
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let value = |key| ctx.value(key);
        if value(BOOT_REASON_KEY) != b"charger" {
            return true; // every other boot
        }
        let state = value(STATE_KEY);
        if state == b"boot" || state == b"poweroff" {
            let state = show(&state);
            ctx.log(format!(
                "the charge screen of this boot ended ({state}): nothing to do"
            ));
            return true;
        }
        stop_leftover(ctx);
        ctx.kmsg("a charger switched the device on: the charge screen instead of Nano");
        // Nano has not started yet, so on_launch_ready comes right after this.
        if let Err(why) = ctx.hold_nano_for_launch() {
            ctx.log(format!(
                "cannot hold Nano for the charge screen ({why}): booting on"
            ));
            set_state(ctx, "boot");
        }
        true
    }

    fn stop(&mut self, ctx: &Context) {
        // The session is stopping (rcK): the screen goes with it.
        if let Some(pid) = self.screen.take()
            && is_charge_screen(ctx, pid)
        {
            let _ = send_signal(pid, SIGTERM);
        }
    }

    fn on_launch_ready(&mut self, ctx: &Context) {
        let spec = SpawnSpec {
            log_file: ctx.path(LOG),
            ..SpawnSpec::new(command_line(ctx.tool(TOOL), ctx.device(), SUSPEND))
        };
        let Some(pid) = ctx.spawn_then(spec, Self::exited) else {
            // Not from here: this runs in the modules' start, before the session has started its supervisor, so ending
            // the launch now would spawn Nano too early. The timer ends it from the session's loop, after the
            // supervisor's start.
            ctx.set_timer_in(TIMER_BOOT_ON, 0);
            return;
        };
        self.screen = Some(pid);
        let options = WriteOptions {
            durable: false,
            ..WriteOptions::default()
        };
        let pid_file = ctx.path(PID_FILE);
        if let Err(why) = atomic_file::write(&pid_file, format!("{pid}\n").as_bytes(), &options) {
            ctx.log(format!("cannot write {PID_FILE}: {why}"));
        }
        set_state(ctx, "charging");
        ctx.kmsg(format!("charge screen started ({pid})"));
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        boot(ctx, "thimsy-charge did not start");
    }
}
