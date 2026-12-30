// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Perf: Performance Mode's perf:<mode> verbs and the fixed mode through the family hook, the hook's actions line,
//! Battery Saver (on, off, refused and turned off by a charger, as on Android), the boot waiting for the menu (30 s at
//! most), a respawn applying at once, the re-apply after a wake, and one hook run at a time with only the newest
//! profile waiting.

use std::ops::Deref;

use crate::core::module::{Services, SleepPhase, rank};
use crate::modules::perf::*;
use crate::testing::{FakeServices, Rig, text, uevent};

const HOOK: &str = "/usr/share/thimsy/family/rk3566/hook";
const HOOK_TEXT: &str = "#!/bin/sh\n# The RK3566 family's hook.\n\
    # thimsy-hook-actions: boot deferred sleep-pre sleep-post fixedperf-on fixedperf-off perf-stock perf-max perf-powersave\n\
    rk3566_hook() { :; }\n";
const USB_ONLINE: &str = "/sys/class/power_supply/usb/online";

struct PerfRig(Rig);

impl Deref for PerfRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.0
    }
}

impl PerfRig {
    fn of(family: &str) -> Self {
        let s = FakeServices::new("{}", family);
        s.write(HOOK, HOOK_TEXT);
        s.supply("battery", "Battery", &[("online", "1")]); // ignored: a battery
        s.supply("usb", "USB", &[("online", "0")]);
        Self(Rig::new(vec![make()], s))
    }

    fn new() -> Self {
        Self::of("rk3566")
    }

    fn started() -> Self {
        let rig = Self::new();
        rig.start();
        rig
    }

    /// A session started again after the menu showed, its first hook run over.
    fn after_the_menu() -> Self {
        let rig = Self::new();
        rig.set(MENU_SHOWN_KEY, "1");
        rig.start();
        rig.finish_all();
        rig
    }

    /// The hook actions each spawn ran (argv: sh, the hook, the action).
    fn actions(&self) -> Vec<String> {
        let spawned = self.spawned();
        assert!(spawned.iter().all(|spec| spec.argv.len() == 3));
        spawned.iter().map(|spec| text(&spec.argv[2])).collect()
    }

    /// Ends every hook run in turn (each end may start the next).
    fn finish_all(&self) {
        let mut n = 0;
        while n < self.spawned().len() {
            self.finish(n, 0);
            n += 1;
        }
    }

    fn supply_event(&self) {
        self.host.uevent(&uevent("change", "power_supply", &[]));
    }

    fn action(&self) -> String {
        self.value(ACTION_KEY)
    }

    fn charger(&self, online: &str) {
        self.write(USB_ONLINE, format!("{online}\n"));
    }
}

#[test]
fn rules_modes_and_actions() {
    for mode in ["stock", "max", "powersave"] {
        let read = Mode::of(mode.as_bytes()).expect("a mode");
        assert_eq!(read.name(), mode);
    }
    assert_eq!(Mode::of(b"turbo"), None);
    assert_eq!(Mode::of(b""), None);
    let mut s = State::default();
    assert_eq!(s.action(), "perf-stock");
    s.mode = Mode::Max;
    assert_eq!(s.action(), "perf-max");
    s.saver = true;
    assert_eq!(s.action(), "perf-powersave"); // the saver wins over the mode
    s.fixed = true;
    assert_eq!(s.action(), "fixedperf-on"); // the fixed mode wins over both
    s = State {
        mode: Mode::of(b"bogus").unwrap_or_default(),
        ..State::default()
    };
    assert_eq!(s.action(), "perf-stock");
}

#[test]
fn rules_hook_actions_line() {
    let has = |hook: &str, action: &str| hook_actions(hook.as_bytes()).contains(action.as_bytes());
    assert!(has(HOOK_TEXT, "perf-max"));
    assert!(has(HOOK_TEXT, "perf-powersave"));
    assert!(has(HOOK_TEXT, "fixedperf-on"));
    assert!(!has(HOOK_TEXT, "rk3566_hook()"));
    assert!(hook_actions(b"#!/bin/sh\n# no actions line\n").is_empty());
    // Tabs and a CR are separators; only the header (64 lines) counts.
    assert!(has("# thimsy-hook-actions:\tperf-max\r\n", "perf-max"));
    let line = "# thimsy-hook-actions: perf-max\n";
    assert!(has(&("#\n".repeat(63) + line), "perf-max"));
    let late = "#\n".repeat(64) + line;
    assert!(hook_actions(late.as_bytes()).is_empty());
}

#[test]
fn rules_charger_online_ignores_batteries() {
    let s = FakeServices::new("{}", "");
    assert!(!charger_online(s.sysfs())); // no supplies at all
    s.supply("battery", "Battery", &[("online", "1")]);
    assert!(!charger_online(s.sysfs()));
    s.supply("ac", "Mains", &[("online", "0")]);
    assert!(!charger_online(s.sysfs()));
    s.supply("ac", "Mains", &[("online", "1")]);
    assert!(charger_online(s.sysfs()));
}

/// The boot keeps the hook's full clocks until the menu's first frame, and applies the mode then.
#[test]
fn the_boot_holds_the_full_clock_until_the_menu_shows() {
    let rig = PerfRig::new();
    rig.set(USER_MODE_KEY, "max"); // Nano's key from the last boot
    rig.start();
    assert!(rig.running("Perf"));
    assert!(rig.spawned().is_empty());
    assert_eq!(rig.value(MODE_KEY), "max");
    assert_eq!(rig.action(), "perf-max");
    assert_eq!(rig.value(FIXED_KEY), "");
    rig.set_key(FIRST_FRAME_KEY, "0"); // the session started Nano
    rig.set_key(FIRST_FRAME_KEY, "1"); // Nano lit the screen
    rig.advance(5000);
    assert!(rig.spawned().is_empty());
    rig.set_key(MENU_SHOWN_KEY, "1");
    assert_eq!(rig.actions(), ["perf-max"]);
    rig.advance(60000); // no second run from the 30 s
    assert_eq!(rig.actions().len(), 1);
}

#[test]
fn a_menu_that_never_comes_ends_the_full_clock_after_thirty_seconds() {
    let rig = PerfRig::started();
    rig.set_key(FIRST_FRAME_KEY, "0");
    rig.advance(20000);
    rig.set_key(FIRST_FRAME_KEY, "1"); // Nano's own frame does not start the time again
    rig.advance(9999);
    assert!(rig.spawned().is_empty());
    rig.advance(1);
    assert_eq!(rig.actions(), ["perf-stock"]);
    assert!(rig.logged("no menu 30 s after Nano started"));
    rig.finish_all();
    rig.set_key(MENU_SHOWN_KEY, "1"); // late after all: nothing more to do
    assert_eq!(rig.actions().len(), 1);
}

#[test]
fn the_charge_screen_keeps_the_full_clock() {
    let rig = PerfRig::started(); // Nano has not started: no time runs
    rig.advance(600000);
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_session_started_again_before_the_menu_counts_from_its_start() {
    let rig = PerfRig::new();
    rig.set(FIRST_FRAME_KEY, "1");
    rig.start();
    assert!(rig.spawned().is_empty());
    rig.advance(30000);
    assert_eq!(rig.actions(), ["perf-stock"]);
}

#[test]
fn a_mode_asked_for_before_the_menu_applies_at_once_and_once() {
    let rig = PerfRig::started();
    rig.set_key(FIRST_FRAME_KEY, "0");
    assert_eq!(rig.ask("1:perf:powersave"), "ok");
    rig.finish_all();
    rig.set_key(MENU_SHOWN_KEY, "1");
    rig.advance(60000);
    assert_eq!(rig.actions(), ["perf-powersave"]);
}

#[test]
fn respawn_applies_at_once_from_its_own_keys() {
    let rig = PerfRig::new();
    rig.set(MENU_SHOWN_KEY, "1");
    rig.set(MODE_KEY, "powersave"); // published by the session before it died
    rig.set(USER_MODE_KEY, "max");
    rig.start();
    assert_eq!(rig.actions(), ["perf-powersave"]);
    let spec = &rig.spawned()[0];
    assert_eq!(spec.argv[0], b"sh");
    assert_eq!(spec.argv[1], rig.root().at(HOOK));
    let log = rig.root().at("/run/thimsy/log/session-tools.log");
    assert_eq!(spec.log_file, log);
}

#[test]
fn mode_requests_run_the_hook_one_at_a_time() {
    let rig = PerfRig::started();
    assert_eq!(rig.ask("4:perf:powersave"), "ok");
    assert_eq!(rig.value(MODE_KEY), "powersave");
    assert_eq!(rig.action(), "perf-powersave");
    // Two more while the first runs: only the newest profile waits.
    assert_eq!(rig.ask("5:perf:max"), "ok");
    assert_eq!(rig.ask("6:perf:stock"), "ok");
    assert_eq!(rig.actions(), ["perf-powersave"]);
    assert!(rig.finish(0, 0));
    assert_eq!(rig.actions(), ["perf-powersave", "perf-stock"]);
    assert!(rig.finish(1, 3)); // a failing hook is logged, and the next request still runs
    assert!(rig.logged("hook perf-stock exited 3"));
    assert_eq!(rig.ask("perf:max"), "ok");
    assert_eq!(rig.actions()[2..], ["perf-max"]);
    assert_eq!(rig.value(MODE_KEY), "max");
}

#[test]
fn bad_modes_are_refused() {
    let rig = PerfRig::started();
    assert_eq!(
        rig.ask("1:perf:turbo"),
        "error:unknown performance mode 'turbo'"
    );
    assert_eq!(rig.ask("2:perf:"), "error:unknown performance mode ''");
    assert_eq!(rig.ask("perf"), "parse:unknown request 'perf'");
    assert!(rig.spawned().is_empty());
    assert_eq!(rig.value(MODE_KEY), "stock");
}

#[test]
fn fixed_mode_runs_fixedperf_then_the_mode_again() {
    let rig = PerfRig::new();
    rig.set(MENU_SHOWN_KEY, "1");
    rig.set(USER_MODE_KEY, "powersave");
    rig.start();
    rig.finish_all();
    assert_eq!(rig.ask("perf:fixed-on"), "ok");
    assert_eq!(rig.value(FIXED_KEY), "1");
    assert_eq!(rig.action(), "fixedperf-on");
    rig.finish_all();
    // A mode chosen while the fixed mode is on is kept, and the fixed clocks stay.
    assert_eq!(rig.ask("perf:max"), "ok");
    assert_eq!(rig.action(), "fixedperf-on");
    rig.finish_all();
    assert_eq!(rig.ask("perf:fixed-off"), "ok");
    rig.finish_all();
    let want = [
        "perf-powersave",
        "fixedperf-on",
        "fixedperf-on",
        "fixedperf-off",
        "perf-max",
    ];
    assert_eq!(rig.actions(), want);
    assert_eq!(rig.value(FIXED_KEY), "");
    assert_eq!(rig.action(), "perf-max");
}

/// Close Game in Nano's menu ends the menu with the game, so nobody lets the fixed mode go (CU-ARCD-SLEEP-9).
#[test]
fn the_fixed_mode_ends_with_the_program() {
    let rig = PerfRig::after_the_menu();
    rig.set_key(GAME_PID_KEY, "4711");
    rig.set_key(GAME_DRAWN_KEY, "retroarch");
    rig.finish_all();
    assert_eq!(rig.ask("perf:fixed-on"), "ok");
    rig.finish_all();
    rig.set_key(GAME_PID_KEY, "");
    rig.finish_all();
    assert_eq!(rig.value(FIXED_KEY), "");
    assert_eq!(rig.action(), "perf-stock");
    assert!(
        rig.actions()
            .ends_with(&["fixedperf-off".into(), "perf-stock".into()])
    );
}

#[test]
fn battery_saver_overrides_the_mode_and_gives_it_back() {
    let rig = PerfRig::after_the_menu();
    rig.set_key(SAVER_KEY, "1");
    assert_eq!(rig.action(), "perf-powersave");
    rig.finish_all();
    assert_eq!(rig.ask("perf:max"), "ok"); // kept, not applied while the saver is on
    assert_eq!(rig.value(MODE_KEY), "max");
    assert_eq!(rig.action(), "perf-powersave");
    rig.finish_all();
    rig.set_key(SAVER_KEY, "0");
    rig.finish_all();
    let want = ["perf-stock", "perf-powersave", "perf-powersave", "perf-max"];
    assert_eq!(rig.actions(), want);
    assert_eq!(rig.action(), "perf-max");
}

#[test]
fn a_charger_turns_battery_saver_off() {
    let rig = PerfRig::after_the_menu();
    rig.set_key(SAVER_KEY, "1");
    rig.finish_all();
    // A battery's own event changes nothing.
    rig.supply_event();
    assert_eq!(rig.value(SAVER_KEY), "1");
    // The charger comes online: off, as Android does when the device is powered.
    rig.charger("1");
    rig.supply_event();
    assert_eq!(rig.value(SAVER_KEY), "0");
    assert_eq!(rig.action(), "perf-stock");
    assert!(rig.logged("Battery Saver off: a charger came online"));
    rig.host.persist_changed(); // the session's watch sees the module's own write: nothing more
    rig.finish_all();
    assert_eq!(
        rig.actions(),
        ["perf-stock", "perf-powersave", "perf-stock"]
    );
    // Turned on while powered: refused, as Android's PowerManagerService refuses it.
    rig.set_key(SAVER_KEY, "1");
    assert_eq!(rig.value(SAVER_KEY), "0");
    assert_eq!(rig.action(), "perf-stock");
    assert_eq!(rig.actions().len(), 3);
    rig.host.persist_changed(); // the watch sees the refusal's write
    // Unplugged: the saver may be turned on again.
    rig.charger("0");
    rig.supply_event();
    rig.set_key(SAVER_KEY, "1");
    assert_eq!(rig.action(), "perf-powersave");
}

#[test]
fn saver_left_on_with_a_charger_at_boot_is_turned_off() {
    let rig = PerfRig::new();
    rig.set(SAVER_KEY, "1");
    rig.charger("1");
    rig.start();
    assert_eq!(rig.value(SAVER_KEY), "0");
    assert_eq!(rig.action(), "perf-stock");
}

#[test]
fn a_wake_applies_the_mode_again() {
    let rig = PerfRig::started();
    assert_eq!(rig.ask("perf:max"), "ok");
    rig.finish_all();
    rig.sleep_steps(SleepPhase::PostWake);
    assert_eq!(rig.actions(), ["perf-max", "perf-max"]);
    // The step sits right after the hook's sleep-post.
    let steps = rig.host.sleep_steps();
    let step = steps
        .iter()
        .find(|s| s.module == "Perf" && s.id == "reapply");
    let step = step.expect("its step");
    assert_eq!(step.phase, SleepPhase::PostWake);
    assert_eq!(step.rank, rank::WAKE_FAMILY_HOOK + 10);
}

#[test]
fn a_hook_without_profiles_runs_only_the_fixed_mode() {
    let rig = PerfRig::new();
    rig.write(HOOK, "#!/bin/sh\n# an older hook\n");
    rig.start();
    assert_eq!(rig.action(), ""); // the hook's deferred action keeps its own default
    assert_eq!(rig.ask("perf:max"), "error:the family hook has no perf-max");
    assert_eq!(rig.value(MODE_KEY), "max"); // kept all the same
    assert_eq!(rig.ask("perf:fixed-on"), "ok");
    assert_eq!(rig.actions(), ["fixedperf-on"]);
    assert!(rig.logged("Performance Mode stays hidden"));
}

#[test]
fn no_family_hook_at_all() {
    let rig = PerfRig::of("");
    rig.start();
    assert!(rig.running("Perf"));
    assert_eq!(rig.ask("perf:max"), "error:no family hook");
    assert_eq!(rig.value(MODE_KEY), "max"); // kept all the same
    assert_eq!(rig.ask("perf:fixed-on"), "error:no family hook");
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_starting_program_gets_the_full_clocks_until_its_first_frame() {
    let rig = PerfRig::started();
    rig.set_key(GAME_PID_KEY, "4711");
    assert_eq!(rig.action(), "perf-max");
    assert_eq!(rig.value(MODE_KEY), "stock"); // the user's mode is not touched
    rig.finish_all();
    rig.set_key(GAME_DRAWN_KEY, "joey64");
    assert_eq!(rig.action(), "perf-stock");
    rig.finish_all();
    assert_eq!(rig.actions(), ["perf-max", "perf-stock"]);
    rig.advance(START_BOOST); // the timer went with it
    // The next program of a switch: the stage clears the frame, the session names the new process.
    rig.set_key(GAME_DRAWN_KEY, "");
    rig.set_key(GAME_PID_KEY, "");
    assert_eq!(rig.action(), "perf-stock");
    rig.set_key(GAME_PID_KEY, "4712");
    assert_eq!(rig.action(), "perf-max");
}

/// Quick Resume: the game starts before the menu ever shows, while the boot's clocks still hold.
#[test]
fn a_program_before_the_menu_ends_the_boots_hold() {
    let rig = PerfRig::started();
    rig.set_key(FIRST_FRAME_KEY, "0");
    rig.set_key(GAME_PID_KEY, "4711");
    assert_eq!(rig.action(), "perf-max");
    rig.finish_all();
    rig.set_key(MENU_SHOWN_KEY, "1"); // Nano hands over
    rig.set_key(GAME_DRAWN_KEY, "retroarch");
    rig.finish_all();
    rig.advance(START_OVER + START_BOOST); // neither timer is left
    assert_eq!(rig.actions(), ["perf-max", "perf-stock"]);
}

#[test]
fn a_start_without_a_frame_gives_the_clocks_back() {
    let rig = PerfRig::started();
    rig.set_key(GAME_PID_KEY, "4711");
    rig.set_key(GAME_PID_KEY, ""); // it ended
    assert_eq!(rig.action(), "perf-stock");
    rig.set_key(GAME_PID_KEY, "4712");
    rig.advance(START_BOOST - 1);
    assert_eq!(rig.action(), "perf-max");
    rig.advance(1); // or nobody reports its frame
    assert_eq!(rig.action(), "perf-stock");
}

#[test]
fn a_start_leaves_every_other_mode_alone() {
    let rig = PerfRig::started();
    assert_eq!(rig.ask("perf:powersave"), "ok");
    rig.set_key(GAME_PID_KEY, "4711");
    assert_eq!(rig.action(), "perf-powersave");
    assert_eq!(rig.ask("perf:stock"), "ok"); // Nano's own request may come after the process
    assert_eq!(rig.action(), "perf-max");
    rig.set_key(SAVER_KEY, "1");
    assert_eq!(rig.action(), "perf-powersave");
    rig.set_key(SAVER_KEY, "0");
    assert_eq!(rig.ask("perf:fixed-on"), "ok");
    assert_eq!(rig.action(), "fixedperf-on");
}

#[test]
fn a_family_without_perf_max_starts_programs_as_before() {
    let rig = PerfRig::new();
    rig.write(HOOK, "#!/bin/sh\n# thimsy-hook-actions: perf-stock\n");
    rig.start();
    rig.set_key(GAME_PID_KEY, "4711");
    assert_eq!(rig.action(), "perf-stock");
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_hook_that_cannot_start_does_not_stall() {
    let rig = PerfRig::started();
    rig.fail_spawn.set(true);
    assert_eq!(rig.ask("perf:max"), "ok");
    assert!(rig.logged("could not run the hook's perf-max"));
    rig.fail_spawn.set(false);
    assert_eq!(rig.ask("perf:powersave"), "ok");
    assert_eq!(rig.actions(), ["perf-powersave"]);
}
