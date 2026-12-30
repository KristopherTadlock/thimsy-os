// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The system keys: the power key, the volume and brightness keys and the lid (core/key_machine.rs), and the long Power
//! hold (core/power_watch.rs).

use std::cell::{Cell, RefCell};

use thimsy_base::sys::monotonic_ms;

use super::Session;
use super::nano::KEY_MEDIA_STATE;
use crate::core::Ms;
use crate::core::input_codes::{EV_KEY, EV_SW, KEY_POWER, KEY_VOLUMEDOWN, KEY_VOLUMEUP, SW_LID};
use crate::core::key_machine::{KeyAction, KeyContext, KeyEvent, KeyMachine, RESUME_IGNORE};
use crate::core::power_watch::{KeyState, PowerWatch};
use crate::io::power_off::power_key_state;

const KEY_POWER_LONG: &str = "sys.thimsy.key.power_long";
/// thimsy-padd's function button state (PADD-CHORDS, C-9b): "1" while held.
const KEY_PADD_FN: &str = "sys.thimsy.padd.fn";
/// The Quick Menu raised over a game (padd mirrors it, overlay.md 4.2): Nano's menu is in front.
const KEY_SHOW_OVERLAY: &str = "sys.gammaos.nano.show_overlay";
const KEY_OVERLAY_PATH: &str = "sys.thimsy.overlay.path";

#[derive(Default)]
pub(super) struct Keys {
    pub machine: RefCell<KeyMachine>,
    pub power_watch: RefCell<PowerWatch>,
    power_long_count: Cell<u64>,
    /// Read, and still to be handled by the loop ([`Session::power_pressed_while_dark`])
    pub held: RefCell<Vec<KeyEvent>>,
}

impl Session {
    /// With no key of the function button's: that is read for a volume key only.
    fn key_context(&self) -> KeyContext {
        KeyContext {
            nano_running: self.supervisor.borrow().nano_running(),
            game_running: self.game_group().is_some(),
            ..KeyContext::default()
        }
    }

    pub(super) fn on_key_events(&self, events: Vec<KeyEvent>) {
        if self.sleep.again.get() {
            // A wake kept dark has just ended and the tick sleeps again. Handled now, a press would be dropped as that
            // wake's own (KeyMachine::note_resumed); kept, it is what power_pressed looks for.
            self.keys.held.borrow_mut().extend(events);
            return;
        }
        let is_lid = |event: &KeyEvent| (event.kind, event.code) == (EV_SW, SW_LID);
        // Of the lid only where it ended counts: closed and opened behind a dark screen and read after the wake, the
        // closing would put the device to sleep with the lid open.
        let last_lid = events.iter().rposition(is_lid);
        for (i, event) in events.iter().enumerate() {
            if is_lid(event) && Some(i) != last_lid {
                continue;
            }
            let mut ctx = self.key_context();
            match (event.kind, event.code) {
                // The long hold's watch sees every press and release (not the repeats).
                (EV_KEY, KEY_POWER) if matches!(event.value, 0 | 1) => {
                    let mut watch = self.keys.power_watch.borrow_mut();
                    watch.on_key(event.value == 1, event.time);
                }
                // Function + Volume (C-9b)
                (EV_KEY, KEY_VOLUMEUP | KEY_VOLUMEDOWN) => {
                    ctx.fn_held = self.is(KEY_PADD_FN, "1");
                    ctx.nano_handles_fn =
                        ctx.nano_running && (!ctx.game_running || self.is(KEY_SHOW_OVERLAY, "1"));
                }
                _ => {}
            }
            let action = self.keys.machine.borrow_mut().on_event(event, &ctx);
            self.on_key_action(action);
        }
    }

    /// A press that has become a long one meanwhile.
    pub(super) fn tick_keys(&self, now: Ms) {
        let ctx = self.key_context();
        let action = self.keys.machine.borrow_mut().on_tick(now, &ctx);
        self.on_key_action(action);
    }

    fn on_key_action(&self, action: Option<KeyAction>) {
        let Some(action) = action else { return };
        self.log(format!("key: {}", action.name()));
        let sleep = &self.sleep;
        let lid_closed = self.keys.machine.borrow().lid_closed();
        match action {
            KeyAction::Sleep => {
                // While dozing, Power wakes. Not the press that began the doze (Nano's own sleep request for it can
                // come first), and not with the lid closed. The sleep without a suspend dropped that press itself
                // (KeyMachine::note_screen_off): each one wakes it.
                let old_enough = || monotonic_ms() - sleep.doze_at.get() >= RESUME_IGNORE;
                if sleep.dozing.get() && !lid_closed && (sleep.holding.get() || old_enough()) {
                    self.wake_from_doze();
                } else {
                    self.do_sleep();
                }
            }
            // KEY_SLEEP (a button action's Sleep, CU-W40-D5-7): a sleep, never a wake.
            KeyAction::SleepKey => {
                if !sleep.dozing.get() {
                    self.do_sleep();
                }
            }
            // A device that seems not to wake gets a long press sooner or later: behind a dark screen it wakes, and
            // never asks Nano for a menu. The release then does nothing (KeyMachine).
            KeyAction::PowerLongPress if sleep.dozing.get() => {
                if !lid_closed {
                    self.wake_from_doze();
                }
            }
            KeyAction::PowerLongPress => {
                let count = self.keys.power_long_count.get() + 1;
                self.keys.power_long_count.set(count);
                self.set(KEY_POWER_LONG, count.to_string());
                // Who should act on the count (parity plan item 5): the home Nano opens Quick Menu > Power, the overlay
                // over a game toggles the Quick Menu, and a game whose overlay path is none has no Nano menu to show.
                let overlay_path = self.get(KEY_OVERLAY_PATH);
                let who = if self.supervisor.borrow().nano_running() {
                    "home"
                } else if overlay_path.starts_with(b"none") {
                    "nobody: overlay path none"
                } else {
                    "overlay"
                };
                self.log(format!("key: power long press for {who}"));
            }
            // A suspended device hears no volume key, and neither does one that sleeps or dozes with the kernel up: in
            // a bag they get pressed, and the brightness chord would light the screen.
            KeyAction::VolumeUp | KeyAction::VolumeDown => {
                if self.volume_keys_count() {
                    let up = action == KeyAction::VolumeUp;
                    self.step_volume(if up { 1 } else { -1 });
                }
            }
            KeyAction::BrightnessUp | KeyAction::BrightnessDown => {
                if !sleep.dozing.get() {
                    let up = action == KeyAction::BrightnessUp;
                    self.step_brightness(if up { 1 } else { -1 });
                }
            }
            // Opening the lid wakes the screen, as on Android. After a suspend the kernel has already woken the device;
            // a doze keeps it up, so the session wakes it here, or the screen would stay dark and the game stopped
            // until the scrape ends.
            KeyAction::LidOpen => {
                if sleep.dozing.get() {
                    self.wake_from_doze();
                }
            }
        }
    }

    /// With the screen off the volume keys count only for music that is heard: in a doze at the home Nano's player goes
    /// on (as on Android, where they work with the screen off while music plays).
    fn volume_keys_count(&self) -> bool {
        !self.sleep.dozing.get() || !self.sleep.holding.get() && self.is(KEY_MEDIA_STATE, "playing")
    }

    /// The long Power hold: only when its deadline is due, so nothing is read while the key is up.
    pub(super) fn tick_power_watch(&self, now: Ms) {
        if now < self.keys.power_watch.borrow().next_deadline() {
            return;
        }
        let physical = if self.options.fake_hw {
            KeyState::Unknown
        } else {
            power_key_state(&self.inputs.evdev.borrow().fds())
        };
        let underway = self.shutdown_is_underway();
        let steps = {
            let mut watch = self.keys.power_watch.borrow_mut();
            watch.on_tick(now, physical, underway)
        };
        for step in steps {
            self.log(format!("power hold: {}", step.name()));
            self.on_power_step(step);
        }
    }
}
