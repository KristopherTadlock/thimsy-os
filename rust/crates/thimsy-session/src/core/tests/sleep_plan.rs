// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use super::key_machine::{ctx, key, lid};
use crate::core::input_codes::KEY_POWER;
use crate::core::key_machine::{KeyAction, KeyMachine};
use crate::core::sleep_plan::*;

fn lines(steps: &[Step]) -> Vec<String> {
    steps.iter().map(ToString::to_string).collect()
}

fn full() -> SleepContext {
    SleepContext {
        game_pgid: 1234,
        wifi_running: true,
        has_family_hook: true,
        has_backlight: true,
        mem_sleep_offered: "s2idle [deep]".into(),
        state_offered: "freeze mem disk".into(),
        ..SleepContext::default()
    }
}

/// [`full`] on a device whose device.json says this of power.mem_sleep.
fn prefers(mode: &str) -> SleepContext {
    SleepContext {
        preferred_mem_sleep: mode.into(),
        ..full()
    }
}

fn step(phase: SleepPhase, rank: i32, module: &str, id: &str) -> ModuleStep {
    ModuleStep {
        phase,
        rank,
        hook: 0,
        module: module.into(),
        id: id.into(),
    }
}

#[test]
fn everything_in_order() {
    let p = plan_sleep(&full());
    let want = [
        "set sys.thimsy.power.state=sleeping",
        "backlight off", // at once: Wi-Fi alone takes about 2 s to stop
        "signal group 1234 STOP",
        "script D30net stop",
        "sync",
        "hook sleep-pre",
        "write /sys/power/mem_sleep deep",
        "suspend /sys/power/state mem",
    ];
    assert_eq!(lines(&p.sleep), want);
    let wake = [
        "backlight restore", // before the hook, which may be slow
        "hook sleep-post",
        "signal group 1234 CONT",
        "script D30net follow",
        "set sys.thimsy.power.state=awake",
    ];
    assert_eq!(lines(&p.wake), wake);
}

#[test]
fn nothing_running_nothing_to_stop() {
    let p = plan_sleep(&SleepContext {
        mem_sleep_offered: "s2idle".into(),
        state_offered: "freeze".into(),
        ..SleepContext::default()
    });
    let want = [
        "set sys.thimsy.power.state=sleeping",
        "sync",
        "write /sys/power/mem_sleep s2idle",
        "suspend /sys/power/state freeze",
    ];
    assert_eq!(lines(&p.sleep), want);
    assert_eq!(lines(&p.wake), ["set sys.thimsy.power.state=awake"]);
}

/// A suspend the kernel refuses: five tries, the last of a deep sleep in s2idle, and none after a try that took very
/// long.
#[test]
fn a_refused_suspend_is_tried_again() {
    for refused in [1, 2, 3] {
        for deep in [true, false] {
            let after = after_refusal(refused, i64::from(refused) * 1100, deep);
            assert_eq!(after, AfterRefusal::TryAgain, "{refused}");
        }
    }
    assert_eq!(after_refusal(4, 4400, true), AfterRefusal::TryS2idle);
    assert_eq!(after_refusal(4, 4400, false), AfterRefusal::TryAgain);
    assert_eq!(after_refusal(5, 5500, true), AfterRefusal::GiveUp);
    assert_eq!(after_refusal(5, 5500, false), AfterRefusal::GiveUp);
    assert_eq!(after_refusal(1, 20000, true), AfterRefusal::GiveUp); // tasks that do not freeze
}

#[test]
fn chooses_the_modes() {
    assert_eq!(choose_mem_sleep("s2idle [deep]", ""), Some("deep"));
    assert_eq!(choose_mem_sleep("[s2idle] deep", "deep"), Some("deep"));
    assert_eq!(
        choose_mem_sleep("[s2idle] shallow deep", "shallow"),
        Some("shallow")
    );
    assert_eq!(choose_mem_sleep("[s2idle]", "deep"), Some("s2idle"));
    assert_eq!(choose_mem_sleep("", "deep"), None);
    assert_eq!(choose_state("freeze mem disk"), Some("mem"));
    assert_eq!(choose_state("freeze"), Some("freeze"));
    assert_eq!(choose_state(""), None);
}

/// A device.json that says s2idle (the ARC-S; the way back from deep). The family hook asks for deep, so the session's
/// own write comes after it and right before the suspend.
#[test]
fn s2idle_from_device_json_is_the_last_word_on_mem_sleep() {
    let l = lines(&plan_sleep(&prefers("s2idle")).sleep);
    let want = [
        "hook sleep-pre",
        "write /sys/power/mem_sleep s2idle",
        "suspend /sys/power/state mem",
    ];
    assert_eq!(l[l.len() - 3..], want);
}

#[test]
fn only_a_development_image_takes_the_test_mode() {
    assert_eq!(preferred_mem_sleep("s2idle", "deep", true), "deep");
    assert_eq!(preferred_mem_sleep("s2idle", "deep", false), "s2idle");
    assert_eq!(preferred_mem_sleep("s2idle", "", true), "s2idle");
    assert_eq!(preferred_mem_sleep("s2idle", "disk", true), "s2idle"); // no mode of ours
    assert_eq!(preferred_mem_sleep("none", "s2idle", true), "s2idle"); // a real suspend, to test it
    assert_eq!(preferred_mem_sleep("none", "s2idle", false), "none");
    assert_eq!(preferred_mem_sleep("s2idle", "none", true), "none");
    assert_eq!(preferred_mem_sleep("", "", true), ""); // deep, by choose_mem_sleep
}

/// After a deep sleep that did not wake (io/deep_sleep_guard.rs): s2idle wherever it would have been deep, the family
/// hook's deep included, and no other mode changes.
#[test]
fn without_deep_the_sleep_is_s2idle() {
    assert_eq!(without_deep("[s2idle] deep", "deep"), "s2idle");
    assert_eq!(without_deep("[s2idle] deep", ""), "s2idle"); // no mode in device.json is deep
    assert_eq!(without_deep("[s2idle] deep", "s2idle"), "s2idle");
    assert_eq!(without_deep("[s2idle] shallow deep", "shallow"), "shallow");
    assert_eq!(without_deep("[s2idle] deep", NO_SUSPEND), NO_SUSPEND);
    assert_eq!(without_deep("[s2idle]", "deep"), "deep"); // not offered: s2idle by choose_mem_sleep
    let c = prefers(without_deep(&full().mem_sleep_offered, "deep"));
    let l = lines(&plan_sleep(&c).sleep);
    assert_eq!(l[l.len() - 2], "write /sys/power/mem_sleep s2idle");
}

/// power.mem_sleep "none" (the ARCs): the whole sleep, but the kernel is asked for nothing.
#[test]
fn none_turns_everything_off_without_a_suspend() {
    let mut c = prefers("none");
    c.hook_saves_power = true;
    assert!(sleeps_without_suspend(&c));
    assert!(!sleeps_without_suspend(&full()));
    let p = plan_screen_off(&c);
    let want = [
        "set sys.thimsy.power.state=sleeping",
        "backlight off",
        "signal group 1234 STOP",
        "script D30net stop",
        "sync",
        "hook perf-powersave",
    ];
    assert_eq!(lines(&p.sleep), want);
    assert_eq!(p.wake, plan_sleep(&c).wake); // the whole wake

    c.hook_saves_power = false; // a family without the profile
    assert_eq!(lines(&plan_screen_off(&c).sleep), want[..5]);
}

#[test]
fn none_runs_the_modules_steps_as_a_suspend_does() {
    let mut c = prefers("none");
    c.module_steps = vec![
        step(SleepPhase::PreSuspend, 210, "Launch", "freeze"),
        step(SleepPhase::PostWake, 310, "Launch", "thaw"),
    ];
    let p = plan_screen_off(&c);
    let count = |steps: &[Step], line: &str| lines(steps).iter().filter(|l| *l == line).count();
    assert_eq!(count(&p.sleep, "module Launch freeze"), 1);
    assert_eq!(count(&p.wake, "module Launch thaw"), 1);
}

/// A scrape, or a dock's power, that held a doze ends: the rest of that sleep, still no suspend.
#[test]
fn none_after_a_doze() {
    let mut c = prefers("none");
    c.hook_saves_power = true;
    let want = ["script D30net stop", "sync", "hook perf-powersave"];
    assert_eq!(lines(&plan_screen_off_after_doze(&c).sleep), want);
}

/// PlugWake's check decides whether a wake stays dark, so it alone is before the backlight.
#[test]
fn a_dark_wake_is_decided_before_the_backlight() {
    let mut c = full();
    c.module_steps = vec![step(SleepPhase::PostWake, 150, "PlugWake", "plug-check")];
    let want = [
        "module PlugWake plug-check",
        "backlight restore",
        "hook sleep-post",
    ];
    assert_eq!(lines(&plan_sleep(&c).wake)[..3], want);
}

#[test]
fn a_kernel_without_sleep_states_gets_no_suspend_step() {
    let mut c = full();
    c.state_offered.clear();
    c.mem_sleep_offered.clear();
    for s in plan_sleep(&c).sleep {
        assert!(!matches!(s, Step::Suspend(_) | Step::WriteSysfs(..)), "{s}");
    }
}

/// The doze (W37-screen): a sleep while the scraper runs turns the screen off and stops the game, but keeps Wi-Fi up
/// and does not suspend; Power undoes exactly that.
#[test]
fn doze_keeps_wifi_and_does_not_suspend() {
    let d = plan_doze(&full());
    let doze = [
        "set sys.thimsy.power.state=sleeping",
        "backlight off",
        "signal group 1234 STOP",
    ];
    assert_eq!(lines(&d.doze), doze);
    let wake = [
        "backlight restore",
        "signal group 1234 CONT",
        "set sys.thimsy.power.state=awake",
    ];
    assert_eq!(lines(&d.wake), wake);
}

#[test]
fn doze_with_nothing_running() {
    let d = plan_doze(&SleepContext::default());
    assert_eq!(lines(&d.doze), ["set sys.thimsy.power.state=sleeping"]);
    assert_eq!(lines(&d.wake), ["set sys.thimsy.power.state=awake"]);
}

/// The scraper ended while dozing: the rest of the sleep, then the full wake.
#[test]
fn after_the_doze_the_rest_of_the_sleep() {
    let p = plan_sleep_after_doze(&full());
    let want = [
        "script D30net stop",
        "sync",
        "hook sleep-pre",
        "write /sys/power/mem_sleep deep",
        "suspend /sys/power/state mem",
    ];
    assert_eq!(lines(&p.sleep), want);
    assert_eq!(p.wake, plan_sleep(&full()).wake);
    // Together, the doze and the rest are the whole sleep, in its order.
    let whole = [plan_doze(&full()).doze, p.sleep].concat();
    assert_eq!(whole, plan_sleep(&full()).sleep);
}

/// A module's steps go in by their rank, and none after the suspend or the state that says awake.
#[test]
fn module_steps_go_in_by_rank() {
    let mut c = SleepContext {
        game_pgid: 1234,
        has_backlight: true,
        has_family_hook: true,
        state_offered: "freeze mem".into(),
        ..SleepContext::default()
    };
    let plain = plan_sleep(&c);
    let pre = |rank, hook, id: &str| ModuleStep {
        hook,
        ..step(SleepPhase::PreSuspend, rank, "Probe", id)
    };
    c.module_steps = vec![
        pre(5000, 1, "last"),           // clamped: just before the suspend
        pre(rank::BACKLIGHT, 0, "pre"), // after the backlight, before the game stops
        pre(-10, 2, "first"),           // before everything
        step(SleepPhase::PostWake, 2000, "Probe", "post"), // clamped: just before power.state=awake
    ];
    let p = plan_sleep(&c);
    assert_eq!(p.sleep.len(), plain.sleep.len() + 3);
    let want = [
        "module Probe first",
        "set sys.thimsy.power.state=sleeping",
        "backlight off",
        "module Probe pre",
        "signal group 1234 STOP",
        "sync",
    ];
    assert_eq!(lines(&p.sleep)[..6], want);
    let end = &p.sleep[p.sleep.len() - 2..];
    assert!(matches!(end, [Step::Module(m), Step::Suspend(_)] if m.hook == 1));
    assert_eq!(p.wake.len(), plain.wake.len() + 1);
    let want = ["module Probe post", "set sys.thimsy.power.state=awake"];
    assert_eq!(lines(&p.wake)[p.wake.len() - 2..], want);

    // The doze runs no module step; the sleep after it runs them all.
    let modules = |steps: &[Step]| {
        steps
            .iter()
            .filter(|s| matches!(s, Step::Module(_)))
            .count()
    };
    let d = plan_doze(&c);
    assert_eq!(modules(&d.doze) + modules(&d.wake), 0);
    assert_eq!(modules(&plan_sleep_after_doze(&c).sleep), 3);
}

/// The sleep without a suspend: Nano's home asks for it on the press, and the release comes while the steps run.
#[test]
fn the_press_that_began_it_never_wakes_and_the_next_one_does() {
    let mut keys = KeyMachine::default();
    let c = ctx(true, false);
    let power = |keys: &mut KeyMachine, value, at| keys.on_event(&key(KEY_POWER, value, at), &c);
    assert_eq!(power(&mut keys, 1, 5000), None);
    keys.note_screen_off(5050);
    assert_eq!(keys.on_tick(9000, &c), None); // no long press out of it either
    assert_eq!(power(&mut keys, 0, 5200), None);
    // A press read late, from before the screen went off.
    assert_eq!(power(&mut keys, 1, 5040), None);
    assert_eq!(power(&mut keys, 0, 5090), None);
    // A new tap, 0.3 s after the screen went off.
    assert_eq!(power(&mut keys, 1, 5350), None);
    // The session wakes on it.
    assert_eq!(power(&mut keys, 0, 5450), Some(KeyAction::Sleep));
}

/// The lid closes over a game: a sleep, whose plan stops the game before the suspend and lets it go on after the wake.
#[test]
fn lid_closing_during_a_game() {
    let mut keys = KeyMachine::default();
    let c = ctx(true, true);
    assert_eq!(keys.on_event(&lid(1, 5000), &c), Some(KeyAction::Sleep));

    let p = plan_sleep(&SleepContext {
        game_pgid: 4242,
        mem_sleep_offered: "s2idle [deep]".into(),
        state_offered: "mem".into(),
        ..SleepContext::default()
    });
    let signals = |steps: &[Step]| -> Vec<String> {
        let lines = lines(steps).into_iter();
        lines.filter(|line| line.starts_with("signal")).collect()
    };
    assert_eq!(signals(&p.sleep), ["signal group 4242 STOP"]);
    let at = |start: &str| lines(&p.sleep).iter().position(|l| l.starts_with(start));
    assert!(at("suspend") > at("signal"));
    assert_eq!(signals(&p.wake), ["signal group 4242 CONT"]);
    // Opening the lid again asks for no sleep step (the kernel wakes the device), only LidOpen, which wakes a doze.
    assert_eq!(keys.on_event(&lid(0, 5000), &c), Some(KeyAction::LidOpen));
}
