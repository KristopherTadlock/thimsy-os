// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! SafeMode: reboot:safe stores the one-boot flag and asks for the reboot; the next start moves it to
//! sys.thimsy.safe_mode=1 (REG-SESSION's shared key) and clears it, so the boot after is normal; a respawned session
//! keeps the run key; the built-in reboot is untouched.

use crate::modules::safe_mode::*;
use crate::testing::Rig;

fn rig(keys: &[(&str, &str)]) -> Rig {
    let rig = Rig::of(make(), "{}");
    for (key, value) in keys {
        rig.set(key, value);
    }
    rig.start();
    rig
}

#[test]
fn reboot_safe_stores_the_flag_and_reboots() {
    let rig = rig(&[]);
    assert!(rig.running("SafeMode"));
    assert_eq!(rig.value(KEY), "");
    assert_eq!(rig.ask("12:reboot:safe"), "ok");
    assert_eq!(rig.value(NEXT_KEY), "1");
    assert_eq!(*rig.requests.borrow(), ["reboot"]);
    assert_eq!(rig.value(KEY), ""); // not this boot
    // The built-in reboot is not the module's, and other bodies under it are refused.
    assert_eq!(rig.ask("reboot"), "builtin:reboot");
    assert_eq!(rig.ask("reboot:safely"), "parse:reboot takes no argument");
    assert_eq!(
        rig.ask("reboot:safe:x"),
        "error:reboot:safe takes no argument"
    );
}

#[test]
fn the_next_boot_is_safe_and_the_one_after_is_not() {
    // The boot after reboot:safe
    let safe = rig(&[(NEXT_KEY, "1")]);
    assert_eq!(safe.value(KEY), "1");
    assert_eq!(safe.value(NEXT_KEY), "");
    assert!(safe.logged("kmsg SafeMode: safe mode"));
    // The boot after that: /run is empty, the flag is gone.
    assert_eq!(rig(&[]).value(KEY), "");
}

#[test]
fn a_respawned_session_keeps_it() {
    let rig = rig(&[(KEY, "1")]); // the run key the first session wrote
    assert_eq!(rig.value(KEY), "1");
    assert!(rig.logged("safe mode (this boot)"));
}
