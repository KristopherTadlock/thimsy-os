// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! BtSleep: the bluetoothd pidfile and its /proc comm, a runner that records `bluetoothctl power off`, and the sleep
//! plan's module steps run in order.

use std::cell::{Cell, RefCell};
use std::rc::Rc;

use crate::core::module::SleepPhase;
use crate::core::sleep_plan::{SleepContext, SleepPlan, Step, plan_sleep};
use crate::modules::bt_sleep::*;
use crate::testing::{Rig, text};

const RESUME_KEY: &str = "sys.thimsy.bt.resume";
const ENABLED_KEY: &str = "persist.thimsy.bluetooth.enabled";

struct BtRig {
    rig: Rig,
    ran: Rc<RefCell<Vec<(String, i64)>>>,
    /// What each run ends with
    code: Rc<Cell<i32>>,
}

impl std::ops::Deref for BtRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

impl BtRig {
    fn new() -> Self {
        let (ran, code) = (Rc::<RefCell<Vec<_>>>::default(), Rc::<Cell<i32>>::default());
        let (record, end) = (Rc::clone(&ran), Rc::clone(&code));
        let run: Runner = Box::new(move |spec, timeout| {
            let words: Vec<_> = spec.argv.iter().map(text).collect();
            record.borrow_mut().push((words.join(" "), timeout));
            end.get()
        });
        let rig = Rig::of(with_runner(run), "{}");
        rig.start();
        rig.clock.set(50000);
        Self { rig, ran, code }
    }

    fn alive(&self, pid_file: &str, pid: i32, comm: &str) {
        self.write(pid_file, format!("{pid}\n"));
        self.write(&format!("/proc/{pid}/comm"), format!("{comm}\n"));
    }

    /// Bluetooth on as D35bluetooth leaves it: device.json has it, the switch is on, bluetoothd runs.
    fn with_bluetooth() -> Self {
        let r = Self::new();
        r.set("ro.thimsy.device.bluetooth", "true");
        r.set(ENABLED_KEY, "1");
        r.alive("/run/bluetoothd.pid", 4242, "bluetoothd");
        r
    }

    fn plan(&self) -> SleepPlan {
        plan_sleep(&SleepContext {
            has_backlight: true,
            wifi_running: true,
            state_offered: "mem".into(),
            module_steps: self.host.sleep_steps(),
            ..SleepContext::default()
        })
    }

    /// The module steps of one side of the plan, in its order
    fn run(&self, steps: &[Step]) {
        for step in steps {
            if let Step::Module(step) = step {
                self.host.run_sleep_step(step.hook);
            }
        }
    }

    fn sleep(&self) {
        self.run(&self.plan().sleep);
    }

    fn wake(&self) {
        self.run(&self.plan().wake);
    }

    fn sleep_and_wake(&self) {
        self.sleep();
        self.wake();
    }

    fn ran(&self) -> Vec<String> {
        self.ran.borrow().iter().map(|run| run.0.clone()).collect()
    }
}

const POWER_OFF: &str = "/tools/bluetoothctl power off";
const POWER_ON: &str = "/tools/bluetoothctl power on";

#[test]
fn steps_sit_after_wifi_on_both_sides() {
    let r = BtRig::new();
    assert_eq!(r.host.sleep_steps().len(), 2);
    let p = r.plan();
    let at = |steps: &[Step], is_it: fn(&Step) -> bool| {
        steps.iter().position(is_it).expect("the step is there")
    };
    let script = |step: &Step| matches!(step, Step::Script(..));
    let module = |step: &Step| matches!(step, Step::Module(_));
    let bt_off = at(&p.sleep, module);
    assert!(at(&p.sleep, script) < bt_off);
    assert!(bt_off < at(&p.sleep, |step| matches!(step, Step::Suspend(_))));
    assert_eq!(p.sleep[bt_off].to_string(), "module BtSleep bt-off");
    let bt_on = at(&p.wake, module);
    assert!(at(&p.wake, script) < bt_on);
    assert!(bt_on < p.wake.len() - 1); // before sys.thimsy.power.state=awake
}

#[test]
fn bluetooth_off_starts_nothing() {
    let r = BtRig::new();
    r.sleep_and_wake();
    assert!(r.ran().is_empty());
    assert!(r.spawned().is_empty());
    // The switch on, but no bluetoothd (D35bluetooth found no controller): nothing either.
    r.set("ro.thimsy.device.bluetooth", "true");
    r.set(ENABLED_KEY, "1");
    r.sleep_and_wake();
    assert!(r.ran().is_empty());
    // A pidfile whose process is something else (a reused pid).
    r.alive("/run/bluetoothd.pid", 4242, "sh");
    r.sleep_and_wake();
    assert!(r.ran().is_empty());
    assert!(r.spawned().is_empty());
}

#[test]
fn powers_off_for_the_sleep_and_on_after() {
    let r = BtRig::with_bluetooth();
    r.sleep();
    assert_eq!(*r.ran.borrow(), [(POWER_OFF.into(), POWER_OFF_TIMEOUT)]);
    const { assert!(POWER_OFF_TIMEOUT < 1000) }; // a sleep step stays under a second
    r.wake();
    // It had powered off. No agent: bluetoothctl power on, not waited for.
    assert_eq!(r.spawned_args(0), [POWER_ON]);
    r.sleep_steps(SleepPhase::PostWake); // and it no longer has
    assert_eq!(r.spawned().len(), 1);
    assert_eq!(r.value(RESUME_KEY), "");
}

#[test]
fn the_agent_powers_on_and_reconnects() {
    let r = BtRig::with_bluetooth();
    r.set("sys.thimsy.btagent.ready", "1");
    r.alive("/run/thimsy-btagent.pid", 4343, "thimsy-btagent");
    r.sleep_and_wake();
    assert_eq!(r.ran(), [POWER_OFF]);
    assert!(r.spawned().is_empty());
    assert_eq!(r.value(RESUME_KEY), "50000");
    // The next wake writes a new value, so the agent sees a change.
    r.clock.set(90000);
    r.sleep_and_wake();
    assert_eq!(r.value(RESUME_KEY), "90000");
}

/// The agent was killed or crashed: its ready key stays 1, but its pidfile names no live agent. The session powers the
/// controller on itself.
#[test]
fn a_ready_key_without_a_live_agent_powers_on_alone() {
    let r = BtRig::with_bluetooth();
    r.set("sys.thimsy.btagent.ready", "1");
    r.sleep_and_wake();
    assert_eq!(r.spawned_args(0), [POWER_ON]);
    assert_eq!(r.value(RESUME_KEY), "");
    // A pidfile whose pid is now another process.
    r.alive("/run/thimsy-btagent.pid", 4343, "sh");
    r.sleep_and_wake();
    assert_eq!(r.spawned().len(), 2);
    assert_eq!(r.value(RESUME_KEY), "");
}

#[test]
fn a_failed_power_off_still_powers_on_after() {
    let r = BtRig::with_bluetooth();
    r.code.set(1);
    r.sleep_and_wake();
    assert_eq!(r.ran().len(), 1);
    assert_eq!(r.spawned().len(), 1);
}

#[test]
fn turned_off_meanwhile_stays_off() {
    let r = BtRig::with_bluetooth();
    r.sleep();
    r.set(ENABLED_KEY, "0");
    r.wake();
    assert!(r.spawned().is_empty());
    // Not owed any more either
    r.set(ENABLED_KEY, "1");
    r.sleep_steps(SleepPhase::PostWake);
    assert!(r.spawned().is_empty());
}
