// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Sleep and wake: the steps of core/sleep_plan.rs run, the suspend and its refusals, the doze, the sleep without a
//! suspend, and a wake that a module keeps dark.

use std::cell::{Cell, RefCell};
use std::time::Duration;

use thimsy_base::process::{SIGCONT, send_signal};
use thimsy_base::show;
use thimsy_base::sys::{code, monotonic_ms, strerror};

use super::requests::KEY_REQUEST;
use super::{KEY_POWER_STATE, LOG_DIR, Session, TOOLS_LOG};
use crate::core::Ms;
use crate::core::input_codes::{EV_KEY, EV_SW, KEY_POWER, SW_LID};
use crate::core::key_machine::{
    BRIGHTNESS_MAX, BRIGHTNESS_MIN, KeyEvent, RESUME_IGNORE, brightness_percent,
};
use crate::core::module::SpawnSpec;
use crate::core::requests::wake_waits;
use crate::core::sleep_plan::{
    AfterRefusal, KEY_TEST_MEM_SLEEP, MEM_SLEEP_FILE, STATE_FILE, SUSPEND_RETRY, SleepContext,
    SleepPlan, Step, after_refusal, plan_doze, plan_screen_off, plan_screen_off_after_doze,
    plan_sleep, plan_sleep_after_doze, preferred_mem_sleep, sleeps_without_suspend, without_deep,
};
use crate::io::deep_sleep_guard::DeepSleepGuard;
use crate::io::proc::{alive, read_pid_file, run_wait};
use crate::io::sleep_log::{SleepLog, suspend_failure, wake_reason};
use crate::io::sys;
use crate::io::sysfs::{Sysfs, text};
use crate::modules::battery::read_supplies;
use crate::modules::perf::hook_actions;

/// "1" while the device sleeps without a suspend ([`Session::hold_screen_off`]), "0" once it wakes: Nano runs on
/// meanwhile, and stops taking input and drawing on it (nano's Power::heldDark).
const KEY_POWER_HELD: &str = "sys.thimsy.power.held";
/// "1" once a lit wake has let the game run ([`Session::run_step`]); padd's kGameWokenKey.
const KEY_GAME_WOKEN: &str = "sys.thimsy.game.woken";
const WPA_PID_FILE: &str = "/run/wpa_supplicant.pid";

pub(super) struct Sleep {
    /// The marks of each sleep on the card, on a development image (io/sleep_log.rs)
    log: RefCell<SleepLog>,
    /// The note that sends a device whose deep sleep did not wake back to s2idle (every image)
    pub deep_guard: RefCell<DeepSleepGuard>,

    sleeping: Cell<bool>,
    /// When the sleep that turned the screen off began
    began: Cell<Ms>,
    /// Each backlight that was lit, and the level the wake gives back
    levels: RefCell<Vec<(Vec<u8>, Vec<u8>)>>,
    /// [`Session::power_since_sleep`] found a press since the last sleep began.
    power_seen: Cell<bool>,
    /// This sleep's mem_sleep is deep,
    deep: Cell<bool>,
    /// and the kernel did not refuse it.
    slept_deep: Cell<bool>,
    /// It refused every try, and nobody wants the device up.
    gave_up: Cell<bool>,
    /// Outside power as this sleep began
    outside_power: Cell<bool>,

    // A wake kept dark (PlugWake, Services::keep_screen_off).
    /// While the wake runs
    keep_dark: Cell<bool>,
    /// While the backlight stays off with `levels` kept
    dark: Cell<bool>,
    /// Until the device sleeps again
    pub again: Cell<bool>,

    // A sleep asked for while the scraper runs or a module holds it (W37-screen, core/sleep_plan.rs's doze): the screen
    // is off and the game stopped, and the device suspends once nothing holds it, or the power key wakes it.
    pub dozing: Cell<bool>,
    pub doze_at: Cell<Ms>,
    /// The doze's wake, for the power key
    doze_wake: RefCell<Vec<Step>>,
    /// What held the doze has changed: the tick looks who still holds it.
    pub look_at_doze: Cell<bool>,
    /// The doze is the whole sleep of a device that must not suspend (power.mem_sleep "none"): nothing ends it but a
    /// wake.
    pub holding: Cell<bool>,
}

impl Sleep {
    pub fn new(sysfs: &Sysfs, dev_image: bool, deep_guard: DeepSleepGuard) -> Self {
        Self {
            log: RefCell::new(SleepLog::new(sysfs.clone(), dev_image)),
            deep_guard: RefCell::new(deep_guard),
            sleeping: Cell::new(false),
            began: Cell::new(0),
            levels: RefCell::default(),
            power_seen: Cell::new(false),
            deep: Cell::new(false),
            slept_deep: Cell::new(false),
            gave_up: Cell::new(false),
            outside_power: Cell::new(false),
            keep_dark: Cell::new(false),
            dark: Cell::new(false),
            again: Cell::new(false),
            dozing: Cell::new(false),
            doze_at: Cell::new(0),
            doze_wake: RefCell::default(),
            look_at_doze: Cell::new(false),
            holding: Cell::new(false),
        }
    }

    pub fn is_dark(&self) -> bool {
        self.dark.get() || self.keep_dark.get()
    }
}

impl Session {
    // ---- The steps ----

    /// A program that a step waits for: its error, for the log.
    fn run_for_step(&self, argv: Vec<Vec<u8>>, log: &str, most: Ms) -> Option<String> {
        let spec = SpawnSpec {
            env: self.options.child_env(),
            log_file: self.path(log),
            ..SpawnSpec::new(argv)
        };
        run_wait(&spec, most).1
    }

    fn run_steps(&self, what: &str, steps: &[Step]) {
        for step in steps {
            self.log(format!("{what}: {step}"));
            self.run_step(step);
        }
    }

    fn run_step(&self, step: &Step) {
        let sleep = &self.sleep;
        match step {
            Step::SetProp(key, value) => {
                // First: padd drops presses over the game from "sleeping" until a wake says woken.
                if (*key, *value) == (KEY_POWER_STATE, "sleeping") {
                    self.set(KEY_GAME_WOKEN, "0");
                }
                self.set(key, value);
            }
            Step::SignalGroup { pgid, signal } => {
                // The game is seen again and runs: presses count from here, not only from "awake", which waits for
                // Wi-Fi. In a wake kept dark nobody sees it, and the device sleeps again.
                if *signal == SIGCONT && !sleep.keep_dark.get() {
                    self.set(KEY_GAME_WOKEN, "1");
                }
                let _ = send_signal(-pgid, *signal);
            }
            Step::Script(name, what) => {
                let script = self.path(format!("/etc/init.d/deferred/{name}"));
                let log = format!("{LOG_DIR}/deferred.log");
                if let Some(why) =
                    self.run_for_step(vec![script, what.as_bytes().into()], &log, 10_000)
                {
                    self.log(format!("  {name} {what}: {why}"));
                }
            }
            Step::Hook(action) => {
                let hook = self.path(self.family_hook());
                let argv = vec![b"sh".into(), hook, action.as_bytes().into()];
                if let Some(why) = self.run_for_step(argv, TOOLS_LOG, 5000) {
                    self.log(format!("  hook {action}: {why}"));
                }
            }
            Step::BacklightOff => self.backlight_off(),
            Step::BacklightRestore => self.backlight_restore(),
            Step::Sync => sys::sync_all(),
            Step::Module(step) => self.modules.run_sleep_step(step.hook),
            Step::WriteSysfs(file, value) => self.write_for_sleep(file, value),
            Step::Suspend(state) => self.suspend(state),
        }
    }

    fn family_hook(&self) -> String {
        format!("/usr/share/thimsy/family/{}/hook", self.facts.family)
    }

    fn backlight_off(&self) {
        // The last wake was kept dark: the backlight is off already and the saved levels are still those that the next
        // real wake gives back.
        if self.sleep.dark.get() {
            return;
        }
        let mut saved = Vec::new();
        // Both panels of a two-panel device
        for backlight in self.sysfs.backlights() {
            let file = text([&backlight, b"/brightness"]);
            let Some(level) = self.sysfs.read_line(&file) else {
                continue;
            };
            let _ = self.sysfs.write(&file, "0");
            // Already off (Nano blanked the panel before it asked for the sleep): nothing to give back, and writing 0
            // at the wake could undo Nano's own relight.
            if level != b"0" {
                saved.push((file, level));
            }
        }
        self.sleep.levels.replace(saved);
    }

    fn backlight_restore(&self) {
        let sleep = &self.sleep;
        if sleep.keep_dark.get() {
            sleep.dark.set(true); // this wake stays dark; the levels stay saved
            sleep.log.borrow_mut().screen(Some("kept dark"));
            return;
        }
        for (file, level) in &*sleep.levels.borrow() {
            let _ = self.sysfs.write(file, level);
        }
        sleep.dark.set(false);
        sleep.log.borrow_mut().screen(None);
    }

    fn write_for_sleep(&self, file: &str, value: &str) {
        let mut value = value;
        if file == MEM_SLEEP_FILE {
            if value == "deep"
                && let Err(why) = self.sleep.deep_guard.borrow_mut().arm()
            {
                self.log(format!(
                    "  no note for the next start ({why}): s2idle, not deep"
                ));
                value = "s2idle";
            }
            self.sleep.deep.set(value == "deep");
        }
        if let Err(why) = self.sysfs.write(file, value) {
            self.log(format!("  {file}: {why}"));
        }
    }

    /// The write that suspends, again when the kernel refuses it (after_refusal). The deep sleep's note stays through
    /// all of it: DeepSleepGuard::woke takes it away.
    fn suspend(&self, state: &str) {
        let sleep = &self.sleep;
        // A card that does not come back must not keep the screen dark: the wake's code, which may never have run in
        // this start, is read from it now, and given back once the screen is lit.
        if !self.options.fake_hw
            && let Err(e) = sys::lock_all_memory()
        {
            self.log(format!("  mlockall: {}", strerror(code(&e))));
        }
        let first_at = monotonic_ms();
        for refused in 1.. {
            sleep.log.borrow_mut().before_suspend(state);
            let slept = self.sysfs.write(STATE_FILE, state);
            let told = slept.as_ref().copied().map_err(String::as_str);
            sleep.log.borrow_mut().resumed(told);
            let Err(why) = slept else {
                if let Some(why) = wake_reason(&self.sysfs) {
                    self.log(format!("  woken by {}", show(&why)));
                }
                sleep.slept_deep.set(sleep.deep.get());
                return;
            };
            let place = suspend_failure(&self.sysfs);
            let place = place.map_or(String::new(), |place| format!(", {}", show(&place)));
            self.log(format!("  {STATE_FILE}: {why}{place}"));
            let since = monotonic_ms() - first_at;
            let next = after_refusal(refused, since, sleep.deep.get());
            let up = self.wait_before_another_try(next);
            if up.is_some() || next == AfterRefusal::GiveUp {
                self.log(format!(
                    "sleep: refused {refused} time(s), {}; the device stays up",
                    up.unwrap_or("given up")
                ));
                sleep.gave_up.set(up.is_none());
                return;
            }
            let how = if next == AfterRefusal::TryS2idle {
                sleep.deep.set(false);
                if let Err(why) = self.sysfs.write(MEM_SLEEP_FILE, "s2idle") {
                    self.log(format!("  {MEM_SLEEP_FILE}: {why}"));
                }
                " in s2idle"
            } else {
                ""
            };
            self.log(format!("sleep: refused; trying again{how}"));
        }
    }

    /// Who wants the device up meanwhile, when anyone does.
    fn wait_before_another_try(&self, next: AfterRefusal) -> Option<&'static str> {
        const LOOK: Ms = 100;
        let mut waited = 0;
        loop {
            // The charger itself may have ended the suspend: PlugWake's step in the wake decides about the screen.
            let up = self.wanted_up().or_else(|| {
                let power = read_supplies(&self.sysfs).external_power;
                let changed = power != self.sleep.outside_power.get();
                changed.then_some("the outside power changed")
            });
            if up.is_some() || next == AfterRefusal::GiveUp || waited >= SUSPEND_RETRY {
                return up;
            }
            std::thread::sleep(Duration::from_millis(LOOK as u64));
            waited += LOOK;
        }
    }

    // ---- Who wants the device up ----

    /// Why this sleep is to end before the device suspends. The screen went off first, so whoever wants the device back
    /// in the seconds until the suspend finds it dark, and presses Power: suspended all the same, it would need a
    /// second press. The press that asked for the sleep is from before it. Nano's home hears that press itself and asks
    /// for a wake.
    fn wanted_up(&self) -> Option<&'static str> {
        if wake_waits(&self.get(KEY_REQUEST), &self.asked.last.borrow()) {
            return Some("Nano woke meanwhile");
        }
        // Sleeping again after a wake kept dark: the press may be from that wake, and a device that cannot tell counts
        // as one.
        if self.sleep.dark.get() {
            return self
                .power_pressed_while_dark()
                .then_some("Power was pressed while the screen was kept dark");
        }
        if self.power_since_sleep() == Some(true) {
            return Some("Power was pressed");
        }
        let held = self.keys.held.borrow();
        let since = |event: &&KeyEvent| {
            (event.kind, event.code) == (EV_SW, SW_LID) && event.time >= self.sleep.began.get()
        };
        let lid = held.iter().rfind(since); // opened, and not closed again
        lid.is_some_and(|event| event.value == 0)
            .then_some("the lid was opened")
    }

    /// Whether Power was pressed since the sleep turned the screen off; None when no device could tell.
    fn power_since_sleep(&self) -> Option<bool> {
        let sleep = &self.sleep;
        if sleep.power_seen.get() {
            return Some(true);
        }
        let mut known = false;
        {
            let mut evdev = self.inputs.evdev.borrow_mut();
            // The lid's too (wanted_up)
            for fd in evdev.fds() {
                let read = evdev.read(fd, monotonic_ms());
                // One that went away: the loop closes it.
                known |= !read.gone && evdev.has_power(fd);
                self.keys.held.borrow_mut().extend(read.list);
            }
        }
        let pressed = self.keys.held.borrow().iter().any(|event| {
            (event.kind, event.code, event.value) == (EV_KEY, KEY_POWER, 1)
                && event.time >= sleep.began.get()
        });
        if pressed {
            // It wakes the screen: its release is no new sleep.
            self.keys.machine.borrow_mut().note_resumed(monotonic_ms());
            sleep.power_seen.set(true);
            return Some(true);
        }
        known.then_some(false)
    }

    /// The press itself, from the key's own device: the kernel hands it over before it counts a charger's interrupt
    /// that came with it (rk808's regmap-irq takes the RK817's PWRON_FALL before PLUG_IN and PLUG_OUT), and a press
    /// that comes later is found by the next look. What is read here is handled by the loop as usual. A press the loop
    /// took itself during a dark doze is still down in the key machine. True when no device can tell.
    pub(super) fn power_pressed_while_dark(&self) -> bool {
        let sleep = &self.sleep;
        if !sleep.sleeping.get() && !sleep.dark.get() {
            return true; // not in a suspend's wake
        }
        // The dark doze's tap whose release is still to come. While the screen is lit the flag may be older than the
        // sleep; every wake clears it.
        let mut keys = self.keys.machine.borrow_mut();
        if sleep.dark.get() && keys.power_held() {
            sleep.power_seen.set(true); // note_resumed forgets the press, and the wake's own look comes after
            keys.note_resumed(monotonic_ms()); // its release is no new sleep
        }
        drop(keys);
        self.power_since_sleep().unwrap_or(true)
    }

    // ---- The sleep ----

    fn sleep_context(&self) -> SleepContext {
        let line = |file: &str| {
            let line = self.sysfs.read_line(file).unwrap_or_default();
            show(&line).into_owned()
        };
        let wpa = read_pid_file(&self.path(WPA_PID_FILE));
        let hook = self.family_hook();
        let hook = (!self.facts.family.is_empty() && self.sysfs.exists(&hook))
            .then(|| self.sysfs.read_all(&hook).unwrap_or_default());
        let saves = |hook: &Vec<u8>| hook_actions(hook).contains(&b"perf-powersave"[..]);
        let mem_sleep_offered = line(MEM_SLEEP_FILE);
        let dev_image = self.facts.dev_image;
        let test = if dev_image {
            self.get(KEY_TEST_MEM_SLEEP)
        } else {
            Vec::new()
        };
        let test = show(&test);
        let mut preferred = preferred_mem_sleep(&self.facts.mem_sleep, &test, dev_image);
        if !self.sleep.deep_guard.borrow().allowed() {
            preferred = without_deep(&mem_sleep_offered, preferred);
        }
        SleepContext {
            game_pgid: self.game_group().unwrap_or(0),
            wifi_running: wpa > 1 && (self.options.fake_hw || alive(wpa)),
            has_family_hook: hook.is_some(),
            hook_saves_power: hook.as_ref().is_some_and(saves),
            has_backlight: self.sysfs.backlight().is_some(),
            state_offered: line(STATE_FILE),
            preferred_mem_sleep: preferred.to_owned(),
            module_steps: self.modules.sleep_steps(),
            mem_sleep_offered,
        }
    }

    /// What keeps the device up with the screen off: the scraper, or a module's doze reason (core/module.rs).
    fn doze_held_by(&self) -> Option<String> {
        if self.supervisor.borrow().scrape_running() {
            return Some("the scraper runs".into());
        }
        self.modules.doze_reason()
    }

    /// A sleep (the power key, the lid, Nano's "sleep" request). While the scraper runs, or a module holds a doze, it
    /// dozes instead (core/sleep_plan.rs): the screen goes off and the device stays up until nothing holds it
    /// ([`Self::finish_doze`]) or Power wakes it ([`Self::wake_from_doze`]). A sleep asked for while dozing changes
    /// nothing.
    pub(super) fn do_sleep(&self) {
        let sleep = &self.sleep;
        if sleep.sleeping.get() || sleep.dozing.get() {
            return;
        }
        if self.supervisor.borrow().shutting_down() {
            return; // the game's close is under way: suspended, it would wait for the wake
        }
        let ctx = self.sleep_context();
        if let Some(held) = self.doze_held_by() {
            let plan = plan_doze(&ctx);
            sleep.dozing.set(true);
            sleep.doze_at.set(monotonic_ms());
            sleep.doze_wake.replace(plan.wake);
            self.kmsg("doze");
            self.log(format!(
                "doze: {held}; the screen is off and the device sleeps when nothing holds it up"
            ));
            self.run_steps("doze", &plan.doze);
        } else if sleeps_without_suspend(&ctx) {
            self.hold_screen_off(plan_screen_off(&ctx));
        } else {
            self.run_sleep(plan_sleep(&ctx));
        }
    }

    fn run_sleep(&self, plan: SleepPlan) {
        let sleep = &self.sleep;
        sleep.sleeping.set(true);
        sleep.again.set(false); // this is that sleep, whoever asked for it
        for flag in [
            &sleep.power_seen,
            &sleep.deep,
            &sleep.slept_deep,
            &sleep.gave_up,
        ] {
            flag.set(false);
        }
        let outside_power = read_supplies(&self.sysfs).external_power;
        sleep.outside_power.set(outside_power);
        if !sleep.dark.get() {
            sleep.began.set(monotonic_ms()); // sleeping again after a dark wake is the same sleep
        }
        let mut suspends = false;
        self.kmsg("sleep");
        for step in &plan.sleep {
            let suspend = matches!(step, Step::Suspend(_));
            suspends |= suspend;
            if suspend && let Some(up) = self.wanted_up() {
                self.log(format!("sleep: {up}; no suspend"));
                break;
            }
            self.log(format!("sleep: {step}"));
            self.run_step(step);
        }
        if sleep.gave_up.get() {
            self.stay_dark(plan);
            return;
        }
        if !suspends {
            self.log("sleep: the kernel offers no sleep state; waking at once");
        }
        let now = monotonic_ms();
        self.keys.machine.borrow_mut().note_resumed(now);
        self.keys.power_watch.borrow_mut().note_resumed(now);
        self.run_steps("wake", &plan.wake);
        let slept_deep = sleep.slept_deep.get();
        sleep.deep_guard.borrow_mut().woke(slept_deep);
        // Nothing when the backlight's step wrote it
        let no_backlight = Some("the device has no backlight");
        sleep.log.borrow_mut().screen(no_backlight);
        if suspends {
            self.memory_as_at_start();
        }
        self.kmsg("awake");
        sleep.sleeping.set(false);
        // A module kept this wake dark: the device sleeps again from the loop.
        if sleep.keep_dark.take() {
            sleep.again.set(true);
        }
    }

    fn memory_as_at_start(&self) {
        if !self.options.fake_hw {
            sys::unlock_memory();
            sys::lock_memory_as_used();
        }
    }

    /// Every try was refused and nobody has asked for the device: lit, it would stay so over a game until the battery
    /// is empty, maybe in a bag. All but the suspend is done, so it goes on as a sleep without one
    /// ([`Self::hold_screen_off`]), which Power, the lid and a charger end.
    fn stay_dark(&self, plan: SleepPlan) {
        let sleep = &self.sleep;
        sleep.deep_guard.borrow_mut().woke(false);
        self.memory_as_at_start();
        let now = monotonic_ms();
        sleep.doze_at.set(now);
        sleep.doze_wake.replace(plan.wake);
        let mut keys = self.keys.machine.borrow_mut();
        keys.note_screen_off(sleep.began.get()); // a press since then wakes it
        drop(keys);
        self.keys.power_watch.borrow_mut().note_resumed(now); // the tap's release is not read yet: no 7 s hold
        self.set(KEY_POWER_HELD, "1");
        self.log("sleep: the screen stays off, the kernel up");
        self.kmsg("sleep without a suspend");
        if self.sleep_context().hook_saves_power {
            self.run_step(&Step::Hook("perf-powersave"));
        }
        sleep.sleeping.set(false);
        sleep.dozing.set(true);
        sleep.holding.set(true);
    }

    /// The sleep of a device that must not suspend (core/sleep_plan.rs): everything off and frozen, and the session in
    /// its loop, where Power, the lid and the modules wake it as they do a doze.
    fn hold_screen_off(&self, plan: SleepPlan) {
        let sleep = &self.sleep;
        // As in run_sleep: while the steps run, a module's wake_screen must not put the wake between them.
        sleep.sleeping.set(true);
        let now = monotonic_ms();
        sleep.doze_at.set(now);
        sleep.doze_wake.replace(plan.wake);
        self.keys.machine.borrow_mut().note_screen_off(now);
        self.set(KEY_POWER_HELD, "1"); // first: Nano stops taking input and drawing
        self.kmsg("sleep without a suspend");
        self.log(
            "sleep: device.json power.mem_sleep is none: the screen is off and the kernel stays up",
        );
        self.run_steps("sleep", &plan.sleep);
        sleep.sleeping.set(false);
        sleep.dozing.set(true);
        sleep.holding.set(true);
    }

    /// A session that ended with the screen off (a doze, or a sleep without a suspend) took the levels to give back
    /// with it: this one would find a dark panel, and no press would light it again. The key is a runtime one, so a
    /// fresh start never has it.
    pub(super) fn wake_after_a_crash(&self) {
        if !self.is(KEY_POWER_STATE, "sleeping") {
            return;
        }
        let level = self.kept_brightness();
        let level = level.unwrap_or((BRIGHTNESS_MIN + BRIGHTNESS_MAX) / 2);
        self.set(KEY_POWER_HELD, "0");
        self.log("the session before this one ended with the screen off: waking");
        let _ = self.set_brightness(brightness_percent(level));
        if let Some(group) = self.game_group() {
            let _ = send_signal(-group, SIGCONT);
        }
        self.set(KEY_POWER_STATE, "awake");
    }

    // ---- The doze ----

    /// Only noted here: the rest of the sleep suspends, and the module that calls this is one of several that hear the
    /// same event. Suspended inside the call, the modules after it would hear of it only after the wake: an unplug that
    /// lets the docked doze go (Doze) must reach PlugWake first, which holds the doze for its 10 s look. The tick
    /// finishes the doze.
    pub(super) fn look_at_doze_later(&self) {
        if self.sleep.dozing.get() {
            self.sleep.look_at_doze.set(true);
        }
    }

    pub(super) fn wake_from_doze(&self) {
        let sleep = &self.sleep;
        if !sleep.dozing.take() {
            return;
        }
        if sleep.holding.take() {
            // Its wake steps take longer than a doze's: a second, impatient tap is not a sleep.
            self.keys.machine.borrow_mut().note_resumed(monotonic_ms());
            self.set(KEY_POWER_HELD, "0"); // Nano's home relights its own panel on it
        }
        let steps = sleep.doze_wake.take();
        self.run_steps("wake", &steps);
        self.kmsg("awake");
    }

    /// A module's plug change (PlugWake) or the request "wake" (Doze): a doze ends with the screen on. A Power press
    /// under way belongs to this wake, as the press that resumed a suspended device does (KeyMachine::note_resumed):
    /// Nano's home wakes its own sleep loop on Power's press and asks for "wake" (sys.gammaos.nano.dowake) before the
    /// release comes, and the release's sleep would otherwise doze the device again at once.
    pub(super) fn wake_from_doze_for(&self, why: &str) {
        if self.sleep.dozing.get() {
            self.log(format!("doze: {why} wakes the screen"));
            self.wake_from_doze();
            self.keys.machine.borrow_mut().note_resumed(monotonic_ms());
        }
    }

    /// The scraper exited, or a module's doze reason changed: finish the doze when nothing else holds it. From the loop
    /// only, once every module has heard what changed.
    fn finish_doze_if_free(&self) {
        let sleep = &self.sleep;
        let shutting_down = self.supervisor.borrow().shutting_down();
        if !sleep.dozing.get() || sleep.holding.get() || shutting_down {
            return;
        }
        match self.doze_held_by() {
            Some(held) => self.log(format!("doze: still held ({held})")),
            None => self.finish_doze(),
        }
    }

    /// Nothing holds the doze any more: the rest of the sleep.
    fn finish_doze(&self) {
        self.sleep.dozing.set(false);
        self.sleep.doze_wake.take();
        self.log("doze: nothing holds the device up any more; sleeping");
        let ctx = self.sleep_context();
        if sleeps_without_suspend(&ctx) {
            self.hold_screen_off(plan_screen_off_after_doze(&ctx));
        } else {
            self.run_sleep(plan_sleep_after_doze(&ctx));
        }
    }

    // ---- A wake kept dark ----

    /// From a wake step before the backlight comes back: this wake stays dark, and the device sleeps again once it is
    /// over ([`Self::tick_sleep`]).
    pub(super) fn keep_wake_dark(&self, why: &str) {
        if !self.sleep.sleeping.get() {
            self.log(format!(
                "keep the screen off asked outside a wake ({why}): nothing done"
            ));
            return;
        }
        if !self.sleep.keep_dark.replace(true) {
            self.log(format!("wake: the screen stays off ({why})"));
        }
    }

    /// What waits for the loop: a doze that nobody may hold any more, and the sleep after a dark wake.
    pub(super) fn tick_sleep(&self) {
        let sleep = &self.sleep;
        if sleep.look_at_doze.take() {
            self.finish_doze_if_free();
        }
        if sleep.sleeping.get() || !sleep.again.take() {
            return;
        }
        self.log("sleeping again after a wake kept dark");
        self.do_sleep();
        if !sleep.dozing.get() || !sleep.dark.get() {
            return;
        }
        // The dark wake said "awake" and this doze "sleeping". A press below, or read before the store's changes are,
        // says "awake" again, and the modules would hear no change: PlugWake would go on checking an unplug the player
        // has seen, and the LEDs would stay dark.
        self.modules.key_changed(KEY_POWER_STATE);
        // No press began this doze, so none is ignored: one from the dark wake lights the screen here, and any later
        // one through the loop.
        let looked = monotonic_ms();
        if self.power_pressed_while_dark() {
            self.wake_from_doze_for("Power, pressed while the screen was kept dark,");
        } else {
            sleep.doze_at.set(looked - RESUME_IGNORE);
            let mut keys = self.keys.machine.borrow_mut();
            keys.note_resumed(looked - RESUME_IGNORE - 1);
        }
    }
}
