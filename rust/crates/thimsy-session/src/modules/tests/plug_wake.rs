// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! PlugWake (OWNER_DECISIONS_43 fix-plugwake-1/2) with a fake clock: the rule (the 20 s window, the first plug-in since
//! boot, no wake on unplug at 95 % or more, the 10 s check of an unplug with the screen off, a blip, fix-review2-3's
//! full source back within 5 minutes), and the module over a sleep: the charger made a wakeup source and put back, a
//! plug change while asleep lighting the screen or keeping the wake dark, the unplug check holding a doze, a wake for
//! something else or with no wakeup_active_count to tell, Power pressed with a plug change, a blip that is over before
//! the wake, plug changes while dozing, and a screen lit during the check.

use std::ops::Deref;

use crate::core::Ms;
use crate::core::module::{Services, SleepPhase};
use crate::modules::plug_wake::Verdict::*;
use crate::modules::plug_wake::*;
use crate::testing::{Rig, uevent};

fn rule(online: bool) -> Rule {
    Rule::new(Config::default(), online, 0)
}

/// Rule::change with a known level.
fn change(r: &mut Rule, online: bool, now: Ms, screen_off: bool, level: i32) -> Verdict {
    r.change(online, now, screen_off, Some(level))
}

#[test]
fn rule_a_plug_in_wakes_after_twenty_seconds_out_or_the_first_time() {
    let r = &mut rule(false);
    assert_eq!(change(r, true, 5000, true, 50), Wake); // the first since boot
    assert_eq!(change(r, false, 40000, false, 50), Nothing); // screen on: nothing
    assert_eq!(change(r, true, 50000, true, 50), StayOff); // out 10 s
    assert_eq!(change(r, false, 80000, false, 50), Nothing);
    assert_eq!(change(r, true, 100000, true, 50), Wake); // out 20 s
    assert_eq!(change(r, true, 100500, true, 50), Nothing); // no change
    assert_eq!(CheckLater.to_string(), "check later");
}

#[test]
fn rule_booted_on_power_the_next_plug_in_is_not_the_first() {
    let r = &mut rule(true);
    assert_eq!(change(r, false, 1000, false, 50), Nothing);
    assert_eq!(change(r, true, 3000, true, 50), StayOff);
}

#[test]
fn rule_an_unplug_is_checked_ten_seconds_later() {
    let r = &mut rule(true);
    assert_eq!(change(r, false, 30000, true, 60), CheckLater);
    assert_eq!(r.check_at(), Some(40000));
    assert_eq!(r.check(false, 39999), Nothing);
    assert_eq!(r.check(false, 40000), Wake);
    assert_eq!(r.check_at(), None);
    assert_eq!(r.check(false, 50000), Nothing);
}

#[test]
fn rule_a_blip_never_wakes() {
    let r = &mut rule(true);
    assert_eq!(change(r, false, 30000, true, 60), CheckLater);
    assert_eq!(change(r, true, 34000, true, 60), StayOff); // back within 10 s
    assert_eq!(r.check_at(), None);
}

#[test]
fn rule_a_cancelled_check_never_wakes_and_the_next_unplug_is_checked_again() {
    let r = &mut rule(true);
    assert_eq!(change(r, false, 30000, true, 60), CheckLater);
    r.cancel_check();
    assert_eq!(r.check_at(), None);
    assert_eq!(r.check(false, 40000), Nothing);
    assert_eq!(change(r, true, 60000, true, 60), Wake); // out 30 s: the window still counts
    assert_eq!(change(r, false, 90000, true, 60), CheckLater);
    assert_eq!(r.check(false, 100000), Wake);
}

#[test]
fn rule_no_unplug_wake_at_ninety_five_or_inside_the_window() {
    let r = &mut rule(true);
    assert_eq!(change(r, false, 30000, true, 95), StayOff);
    assert_eq!(change(r, true, 60000, true, 95), Wake); // the plug-in after it still wakes
    assert_eq!(change(r, false, 70000, true, 40), StayOff); // in only 10 s
    assert_eq!(r.check_at(), None);
}

/// fix-review2-3: a power bank or dock that switches itself off at a full battery's small current for longer than the
/// window, then on again: one wake for the plug-in, none for its returns within 5 min.
#[test]
fn rule_a_full_source_back_within_five_minutes_does_not_wake_again() {
    assert_eq!(Config::default().full_replug, 300000);
    for off in [20000, 60000, 299999] {
        let r = &mut rule(false);
        let mut t = 10000;
        assert_eq!(change(r, true, t, true, 90), Wake); // plugged in at 90 %
        for i in 0..5 {
            t += 600000; // charged to full, then the source switches off
            assert_eq!(change(r, false, t, true, 100), StayOff);
            t += off;
            let back = change(r, true, t, true, 100);
            assert_eq!(back, StayOff, "off {off} ms, {i}");
        }
    }
}

#[test]
fn rule_a_full_replug_still_wakes_out_five_minutes_below_full_or_with_no_plug_in_wake_yet() {
    // Out 5 minutes or more.
    let r = &mut rule(false);
    assert_eq!(change(r, true, 1000, true, 100), Wake);
    assert_eq!(change(r, false, 600000, true, 100), StayOff);
    assert_eq!(change(r, true, 900000, true, 100), Wake);
    // Unplugged below full.
    let r = &mut rule(false);
    assert_eq!(change(r, true, 1000, true, 90), Wake);
    assert_eq!(change(r, false, 600000, true, 94), CheckLater);
    assert_eq!(change(r, true, 660000, true, 95), Wake);
    // Below full at the plug-in.
    let r = &mut rule(false);
    assert_eq!(change(r, true, 1000, true, 100), Wake);
    assert_eq!(change(r, false, 600000, true, 100), StayOff);
    assert_eq!(change(r, true, 660000, true, 94), Wake);
    // Booted on power: no plug-in woke the screen yet, so the first full replug still does.
    let r = &mut rule(true);
    assert_eq!(change(r, false, 600000, true, 100), StayOff);
    assert_eq!(change(r, true, 660000, true, 100), Wake);
    // full_replug 0 turns the rule off.
    let off = Config {
        full_replug: 0,
        ..Config::default()
    };
    let r = &mut Rule::new(off, false, 0);
    assert_eq!(change(r, true, 1000, true, 100), Wake);
    assert_eq!(change(r, false, 600000, true, 100), StayOff);
    assert_eq!(change(r, true, 660000, true, 100), Wake);
}

#[test]
fn rule_a_plug_in_with_the_screen_on_counts_for_the_full_replug() {
    let r = &mut rule(false);
    assert_eq!(change(r, true, 1000, false, 100), Nothing); // the screen on: nothing to do
    assert_eq!(change(r, false, 600000, true, 100), StayOff);
    assert_eq!(change(r, true, 660000, true, 100), StayOff);
}

const POWER_STATE: &str = "sys.thimsy.power.state";
const WAKEUP: &str = "/sys/class/power_supply/ac/device/power/wakeup";
const NAMED: &str = "/sys/devices/platform/charger/power/wakeup";
const NAMED_DEVICE: &str =
    r#"{"power": {"charger_wakeup": ["/sys/devices/platform/charger/power/wakeup"]}}"#;
const CHECKED: &str = "PlugWake: an unplug is being checked";

struct PlugRig(Rig);

impl Deref for PlugRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.0
    }
}

impl PlugRig {
    /// Started on a device with this device.json, on this power and battery level.
    fn on(device: &str, online: bool, percent: i32) -> Self {
        let r = Self(Rig::of(make(), device));
        let percent = percent.to_string();
        r.supply("battery", "Battery", &[("capacity", &percent)]);
        r.power(online);
        r.write(WAKEUP, "disabled\n");
        r.write(&format!("{WAKEUP}_active_count"), "3\n");
        // The kernel's other count, which stands still for a suspend the session asks for.
        r.write(&format!("{WAKEUP}_count"), "0\n");
        r.write(NAMED, "disabled\n");
        r.start();
        r
    }

    fn new(online: bool, percent: i32) -> Self {
        Self::on("{}", online, percent)
    }

    fn power(&self, online: bool) {
        self.online(online);
        let status = if online { "Charging" } else { "Discharging" };
        self.supply("battery", "Battery", &[("status", status)]);
    }

    /// The charger's word alone
    fn online(&self, online: bool) {
        self.supply("ac", "Mains", &[("online", if online { "1" } else { "0" })]);
    }

    fn changes(&self) {
        self.host.uevent(&uevent("change", "power_supply", &[]));
    }

    fn later(&self, by: Ms) {
        self.clock.set(self.clock.get() + by);
    }

    fn sleep(&self) {
        self.sleep_steps(SleepPhase::PreSuspend);
    }

    fn wake(&self) {
        self.sleep_steps(SleepPhase::PostWake);
    }

    /// The charger's interrupt woke the device.
    fn charger_woke(&self) {
        self.write(&format!("{WAKEUP}_active_count"), "4\n");
    }

    /// A sysfs file's first line, as the module reads it.
    fn line(&self, path: &str) -> String {
        self.read(path).trim_end().to_owned()
    }

    fn wakes(&self) -> usize {
        self.wakes.borrow().len()
    }

    fn kept_off(&self) -> usize {
        self.kept_off.borrow().len()
    }

    fn held(&self) -> Option<String> {
        self.host.doze_reason()
    }
}

#[test]
fn the_charger_is_a_wakeup_source_only_while_asleep() {
    let r = PlugRig::new(false, 50);
    r.sleep();
    assert_eq!(r.line(WAKEUP), "enabled");
    r.wake();
    assert_eq!(r.line(WAKEUP), "disabled");
    assert_eq!(r.kept_off(), 0);
}

#[test]
fn a_plug_in_while_asleep_lights_the_screen() {
    let r = PlugRig::new(false, 50);
    r.later(60000);
    r.sleep();
    r.power(true);
    r.charger_woke();
    r.wake();
    assert_eq!(r.kept_off(), 0); // the wake lights it as usual
    assert!(r.logged("plug-in: the screen comes on"));
    r.changes(); // the change's own uevent, after the wake: already handled
    assert_eq!(r.wakes(), 0);
}

#[test]
fn an_unplug_inside_the_window_keeps_the_wake_dark() {
    let r = PlugRig::new(false, 50);
    r.power(true);
    r.changes(); // plugged in while awake
    r.later(5000);
    r.sleep();
    r.power(false); // pulled 5 s after: inside the window
    r.charger_woke();
    r.wake();
    assert_eq!(r.kept_off(), 1);
    assert_eq!(r.held(), None);
}

#[test]
fn a_full_battery_unplug_keeps_the_wake_dark() {
    let r = PlugRig::new(true, 98);
    r.later(600000);
    r.sleep();
    r.power(false);
    r.charger_woke();
    r.wake();
    assert_eq!(r.kept_off(), 1);
    assert_eq!(r.wakes(), 0);
}

#[test]
fn an_unplug_is_checked_in_a_doze_and_wakes_if_the_power_stays_out() {
    let r = PlugRig::new(true, 60);
    r.later(600000);
    r.sleep();
    r.power(false);
    r.charger_woke();
    r.wake();
    assert_eq!(r.kept_off(), 1);
    assert_eq!(r.held().as_deref(), Some(CHECKED));
    r.set_key(POWER_STATE, "sleeping"); // the session dozes
    r.pass(9999);
    assert_eq!(r.wakes(), 0);
    r.pass(1);
    assert_eq!(r.wakes(), 1);
    assert_eq!(r.held(), None);
}

/// The cable pulled in a doze, Power tapped to look at the screen, and tapped again to sleep, all within the 10 s: the
/// unplug was seen, so nothing lights the screen against the second tap.
#[test]
fn a_screen_lit_during_the_check_ends_it() {
    let r = PlugRig::new(true, 60);
    r.set_key(POWER_STATE, "sleeping");
    r.later(600000);
    r.power(false);
    r.changes();
    assert_eq!(r.held().as_deref(), Some(CHECKED));
    r.pass(3000);
    let changes = r.doze_changes.get();
    r.set_key(POWER_STATE, "awake");
    assert_eq!(r.held(), None); // the second tap suspends at once
    assert!(r.doze_changes.get() > changes);
    r.pass(2000);
    r.set_key(POWER_STATE, "sleeping");
    r.pass(20000);
    assert_eq!(r.wakes(), 0);
}

/// The dark wake that began the check says "awake" as well before the device dozes: nobody saw that.
#[test]
fn a_wake_kept_dark_does_not_end_the_check() {
    let r = PlugRig::new(true, 60);
    r.later(600000);
    r.set_key(POWER_STATE, "sleeping");
    r.sleep();
    r.power(false);
    r.charger_woke();
    r.wake();
    assert!(r.screen_kept_off());
    r.set_key(POWER_STATE, "awake");
    assert_eq!(r.held().as_deref(), Some(CHECKED));
    r.set_key(POWER_STATE, "sleeping");
    r.pass(10000);
    assert_eq!(r.wakes(), 1);
    assert_eq!(r.held(), None);
}

#[test]
fn an_unplug_blip_ends_the_doze_without_waking() {
    let r = PlugRig::new(true, 60);
    r.later(600000);
    r.sleep();
    r.power(false);
    r.charger_woke();
    r.wake();
    r.set_key(POWER_STATE, "sleeping");
    let changes = r.doze_changes.get();
    r.pass(3000);
    r.power(true); // back within 10 s
    r.changes();
    assert_eq!(r.held(), None);
    assert!(r.doze_changes.get() > changes); // the session hears the doze is free
    r.pass(20000);
    assert_eq!(r.wakes(), 0);
}

#[test]
fn a_wake_for_something_else_is_lit_as_usual() {
    let r = PlugRig::new(true, 60);
    r.later(5000);
    r.sleep();
    r.power(false); // unplugged while asleep, but the power key woke it: the count did not move
    r.wake();
    assert_eq!(r.kept_off(), 0);
    assert!(r.logged("woke for something else"));
}

/// The cable pulled and Power pressed before the device was up: both counts rose, and the player who pressed gets the
/// screen, at a full battery too.
#[test]
fn power_pressed_with_the_unplug_lights_the_screen() {
    let r = PlugRig::new(true, 98);
    r.later(600000);
    r.sleep();
    r.power(false);
    r.charger_woke();
    r.pressed.set(true);
    r.wake();
    assert_eq!(r.kept_off(), 0);
    assert!(r.logged("Power was pressed too"));
    assert_eq!(r.held(), None);
}

/// A power bank that switches off and on again, faster than the device wakes: the power reads as before, and only the
/// count tells what woke it.
#[test]
fn a_blip_over_before_the_wake_keeps_it_dark() {
    let r = PlugRig::new(true, 60);
    r.later(600000);
    r.sleep();
    r.charger_woke();
    r.wake();
    assert_eq!(r.kept_off(), 1);
    assert_eq!(r.held(), None); // it sleeps again at once
    r.pass(20000);
    assert_eq!(r.wakes(), 0);
}

#[test]
fn a_blip_with_power_pressed_lights_the_screen() {
    let r = PlugRig::new(true, 60);
    r.later(600000);
    r.sleep();
    r.charger_woke();
    r.pressed.set(true);
    r.wake();
    assert_eq!(r.kept_off(), 0);
}

/// On battery before and after: a cable put in and pulled out again. No rule keeps that dark.
#[test]
fn a_cable_put_in_and_pulled_before_the_wake_lights_the_screen() {
    let r = PlugRig::new(false, 60);
    r.later(600000);
    r.sleep();
    r.charger_woke();
    r.wake();
    assert_eq!(r.kept_off(), 0);
}

/// RK817's driver tells of the pulled cable before it reads the battery's new status: "Charging" stands beside online
/// 0, and no second event follows.
#[test]
fn an_unplug_while_dozing_is_seen_beside_a_stale_status() {
    let r = PlugRig::new(true, 60);
    r.set_key(POWER_STATE, "sleeping");
    r.later(600000);
    r.online(false);
    r.changes();
    assert_eq!(r.held().as_deref(), Some(CHECKED));
}

/// No wakeup_active_count to read (device.json names a node without one): the charger cannot be told from the power
/// key, so the wake lights as usual. A plug change while asleep never keeps it dark then.
#[test]
fn no_wakeup_count_lights_the_wake() {
    let r = PlugRig::on(NAMED_DEVICE, true, 98);
    r.later(600000);
    r.sleep();
    r.power(false); // unplugged while asleep at 98 %; later the power key wakes it
    r.wake();
    assert_eq!(r.kept_off(), 0);
    assert!(r.logged("no wakeup_active_count tells"));
    assert_eq!(r.held(), None);
}

#[test]
fn while_dozing_a_plug_in_wakes_the_screen() {
    let r = PlugRig::new(false, 50);
    r.set_key(POWER_STATE, "sleeping"); // a doze (the scraper runs)
    r.later(30000);
    r.power(true);
    r.changes();
    assert_eq!(r.wakes(), 1);
    // Awake: plug changes do nothing.
    r.set_key(POWER_STATE, "awake");
    r.later(30000);
    r.power(false);
    r.changes();
    r.pass(20000);
    assert_eq!(r.wakes(), 1);
    assert_eq!(r.held(), None);
}

#[test]
fn off_in_device_json_does_nothing() {
    let r = PlugRig::on(r#"{"power": {"plug_wake": false}}"#, false, 50);
    r.sleep();
    assert_eq!(r.line(WAKEUP), "disabled");
    r.power(true);
    r.wake();
    assert_eq!(r.kept_off(), 0);
}

#[test]
fn device_json_names_the_nodes() {
    let r = PlugRig::on(NAMED_DEVICE, false, 50);
    r.sleep();
    assert_eq!(r.line(NAMED), "enabled");
    assert_eq!(r.line(WAKEUP), "disabled"); // not named: left alone
    r.wake();
    assert_eq!(r.line(NAMED), "disabled");
}
