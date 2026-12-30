// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The way back from a deep sleep that does not wake: what the note says, what a start makes of it, and that no deep
//! sleep begins without one on the card.

use std::fs;
use std::ops::{Deref, DerefMut};
use std::os::unix::fs::{PermissionsExt, symlink};

use crate::io::deep_sleep_guard::*;
use crate::io::proc::wait_child;
use crate::io::sysfs::Sysfs;
use crate::testing::{TempDir, text};

const IMAGE: &str = "v0.3-12-gabc 1700000000";
const NEW_IMAGE: &str = "v0.4 1800000000";
const FOLDER: &str = "/storage/.config/thimsy/root";
const DAY: i64 = 24 * 3600;

// ---- The note -------------------------------------------------------------------------------------------------------

fn moment(percent: i32, rtc: i64, image: &str, boot: &str) -> Moment {
    Moment {
        image: image.into(),
        boot: boot.into(),
        percent: Some(percent),
        rtc: Some(rtc),
    }
}

fn asleep(percent: i32, rtc: i64) -> DeepNote {
    asleep_with(percent, rtc, false)
}

fn asleep_with(percent: i32, rtc: i64, doubted: bool) -> DeepNote {
    DeepNote::Asleep {
        at: moment(percent, rtc, IMAGE, "boot-1"),
        doubted,
    }
}

fn now(percent: i32, rtc: i64) -> Moment {
    moment(percent, rtc, IMAGE, "boot-2")
}

fn off() -> DeepNote {
    DeepNote::Off(IMAGE.into())
}

fn doubt() -> DeepNote {
    DeepNote::Doubt(IMAGE.into())
}

/// This image has woken the device before, but where a test says otherwise.
fn judged(found: DeepNote, now: Moment) -> DeepNote {
    judge(&found, &now, true)
}

#[test]
fn each_kind_reads_back_as_it_was_written() {
    let unknown = DeepNote::Asleep {
        at: Moment::default(), // no battery, no clock, no boot id, an image without a name
        doubted: false,
    };
    let full = asleep_with(73, 1766000000, true);
    for note in [full, unknown, doubt(), off(), DeepNote::None] {
        assert_eq!(DeepNote::parse(&note.text()), note);
    }
    assert_eq!(DeepNote::None.text(), b"");
    assert_eq!(DeepNote::parse(b""), DeepNote::None);
}

#[test]
fn a_damaged_note_means_no_deep() {
    for bad in [
        "asleep 73 17",
        "asleep 73 1766 0 b image",
        "asleep x 1766 0 b image\n",
        "asleep 101 1766 0 b image\n",
        "asleep 73 1766 2 b image\n",
        "asleep\n",
        "\n",
        "on image\n",
    ] {
        let note = DeepNote::parse(bad.as_bytes());
        assert_eq!(note, DeepNote::Damaged, "{bad}");
        assert_eq!(judged(note, now(80, 1766)), off(), "{bad}");
    }
}

#[test]
fn a_sleep_that_did_not_wake_turns_deep_off() {
    assert_eq!(judged(asleep(80, 1000), now(79, 1300)), off());
    // Found the next day
    assert_eq!(judged(asleep(80, 1000), now(79, 1000 + DAY)), off());
    // Nothing known: the safe side
    let unknown = |boot: &str| Moment {
        percent: None,
        rtc: None,
        ..moment(0, 0, IMAGE, boot)
    };
    let slept = DeepNote::Asleep {
        at: unknown("boot-1"),
        doubted: false,
    };
    assert_eq!(judged(slept, unknown("boot-2")), off());
    assert_eq!(judged(asleep(11, 1000), now(11, 1300)), off());
}

#[test]
fn a_battery_that_may_have_run_out_is_a_doubt_once() {
    assert_eq!(judged(asleep(10, 1000), now(60, 1300)), doubt()); // low before
    assert_eq!(judged(asleep(80, 1000), now(3, 1300)), doubt()); // low now
    assert_eq!(judged(asleep(80, 1000), now(60, 1001 + DAY)), doubt()); // weeks in a drawer
    assert_eq!(judged(asleep(80, 1000), now(60, 5)), doubt()); // the clock lost its power
    // The second in a row
    assert_eq!(judged(asleep_with(10, 1000, true), now(3, 1300)), off());
}

/// Never seen to wake: a hang runs the battery down too, and the second try would go dark as well.
#[test]
fn no_doubt_for_a_device_that_has_never_woken_from_deep() {
    let judged = |found: DeepNote, now: Moment| judge(&found, &now, false);
    assert_eq!(judged(asleep(10, 1000), now(60, 1300)), off());
    assert_eq!(judged(asleep(80, 1000), now(3, 1300)), off());
    assert_eq!(judged(asleep(80, 1000), now(60, 5)), off());
    let same_boot = moment(79, 1300, IMAGE, "boot-1");
    assert_eq!(judged(asleep(80, 1000), same_boot), DeepNote::None); // it did wake
}

#[test]
fn another_image_and_the_same_boot() {
    let new = moment(79, 1300, NEW_IMAGE, "boot-2");
    assert_eq!(judged(asleep(80, 1000), new.clone()), DeepNote::None);
    assert_eq!(judged(off(), now(80, 1)), off());
    assert_eq!(judged(off(), new), DeepNote::None);
    // The session ended in the wake's last steps and started again: the device did wake.
    let same_boot = moment(79, 1300, IMAGE, "boot-1");
    assert_eq!(judged(asleep(80, 1000), same_boot.clone()), DeepNote::None);
    let doubted = asleep_with(80, 1000, true);
    assert_eq!(judged(doubted, same_boot), doubt());
}

// ---- The guard ------------------------------------------------------------------------------------------------------

/// A device with its card, and the session's guard on it.
struct Device {
    root: TempDir,
    guard: DeepSleepGuard,
    log: String,
}

impl Deref for Device {
    type Target = DeepSleepGuard;

    fn deref(&self) -> &DeepSleepGuard {
        &self.guard
    }
}

impl DerefMut for Device {
    fn deref_mut(&mut self) -> &mut DeepSleepGuard {
        &mut self.guard
    }
}

impl Device {
    /// Before its first start
    fn new() -> Self {
        let device = Self {
            root: TempDir::new(),
            guard: DeepSleepGuard::default(),
            log: String::new(),
        };
        device.root.write(&format!("{FOLDER}/x"), "");
        device.remove(&format!("{FOLDER}/x"));
        device.mode(0o700);
        device.battery(80);
        device.clock(1000000);
        device
    }

    fn started() -> Self {
        let mut device = Self::new();
        device.restart("boot-1");
        device
    }

    /// One that has woken from deep with this image before
    fn woken_before() -> Self {
        let mut device = Self::new();
        device.woke_before();
        device
    }

    fn woke_before(&mut self) {
        self.root.write(DEEP_SLEEP_PROOF, format!("{IMAGE}\n"));
        self.restart("boot-1");
    }

    fn mode(&self, mode: u32) {
        let folder = self.root.at(FOLDER);
        let mode = PermissionsExt::from_mode(mode);
        fs::set_permissions(thimsy_base::path(&folder), mode).expect("the folder");
    }

    fn remove(&self, name: &str) {
        let _ = fs::remove_file(thimsy_base::path(&self.root.at(name)));
    }

    fn battery(&self, percent: i32) {
        let dir = "/sys/class/power_supply/battery";
        self.root.write(&format!("{dir}/type"), "Battery\n");
        self.root
            .write(&format!("{dir}/capacity"), format!("{percent}\n"));
    }

    fn clock(&self, seconds: i64) {
        let file = "/sys/class/rtc/rtc0/since_epoch";
        self.root.write(file, format!("{seconds}\n"));
    }

    /// The device starts: a new kernel, a new session.
    fn restart(&mut self, boot: &str) {
        self.restart_with(boot, IMAGE);
    }

    fn restart_with(&mut self, boot: &str, image: &str) {
        self.settle();
        self.root
            .write("/proc/sys/kernel/random/boot_id", format!("{boot}\n"));
        let sysfs = Sysfs::new(self.root.path());
        let (guard, log) = DeepSleepGuard::start(sysfs, image.as_bytes(), 60_000);
        self.guard = guard;
        self.log = log.unwrap_or_default();
    }

    /// Until the child that writes has ended
    fn settle(&mut self) {
        if let Some(pid) = self.guard.child {
            wait_child(pid, -1);
            self.guard.reaped(pid);
        }
    }

    fn sleep(&mut self) {
        assert_eq!(self.guard.arm(), Ok(()));
    }

    fn wake(&mut self) {
        self.guard.woke(true);
        self.settle();
    }

    fn refused(&mut self) {
        self.guard.woke(false);
        self.settle();
    }

    fn note(&self) -> String {
        text(self.root.read(DEEP_SLEEP_NOTE))
    }

    fn proof(&self) -> String {
        text(self.root.read(DEEP_SLEEP_PROOF))
    }

    fn has_note(&self) -> bool {
        thimsy_base::path(&self.root.at(DEEP_SLEEP_NOTE)).exists()
    }
}

impl Drop for Device {
    fn drop(&mut self) {
        self.settle();
    }
}

/// The case it is for: the device hangs in deep, a person holds Power, and the next start is in s2idle.
#[test]
fn a_failed_wake_returns_the_device_to_s2idle_at_the_next_start() {
    let mut d = Device::started();
    assert_eq!(d.log, "");
    assert!(d.allowed());
    d.sleep();
    // Before the suspend
    assert_eq!(d.note(), format!("asleep 80 1000000 0 boot-1 {IMAGE}\n"));
    d.clock(1000300);
    d.restart("boot-2"); // no wake
    assert!(!d.allowed());
    assert!(d.log.contains("did not end in a wake: s2idle"), "{}", d.log);
    assert_eq!(d.note(), format!("off {IMAGE}\n"));
    assert!(d.turned_off()); // the player is told
    d.restart("boot-3"); // and it stays so
    assert!(!d.allowed());
    assert!(!d.turned_off()); // once
    d.restart_with("boot-4", NEW_IMAGE); // until another image is installed
    assert!(d.allowed());
    assert_eq!(d.note(), "");
}

#[test]
fn a_wake_takes_the_note_away() {
    let mut d = Device::started();
    for _ in 0..3 {
        d.sleep();
        d.wake();
        assert!(!d.has_note());
    }
    d.restart("boot-2");
    assert!(d.allowed());
    d.woke(true); // the wake of an s2idle: there is no note, and none is made
    assert!(!d.has_note());
}

/// Asleep again before the last removal is through: the removal goes first, never after the new note.
#[test]
fn the_note_of_a_second_sleep_outlasts_the_first_ones_removal() {
    let mut d = Device::started();
    for _ in 0..20 {
        d.sleep();
        d.woke(true);
        d.sleep();
        assert_ne!(d.note(), "");
        d.woke(true);
    }
}

#[test]
fn an_empty_battery_is_forgiven_once_and_a_good_wake_clears_it() {
    let mut d = Device::woken_before();
    d.sleep();
    d.battery(2);
    d.restart("boot-2");
    assert!(d.allowed());
    assert!(d.log.contains("tried once more"), "{}", d.log);
    assert!(!d.turned_off());
    d.sleep();
    d.restart("boot-3"); // again, and the battery is low still
    assert!(!d.allowed());

    d.remove(DEEP_SLEEP_NOTE);
    d.restart("boot-4");
    d.sleep();
    d.restart("boot-5");
    d.sleep();
    d.wake();
    d.sleep();
    d.restart("boot-6");
    assert!(d.allowed()); // the first doubt again
}

/// The first deep sleep of all hangs until the battery is empty: dark once, not twice.
#[test]
fn a_first_deep_sleep_that_drains_the_battery_is_not_forgiven() {
    let mut d = Device::started();
    d.sleep();
    d.battery(2);
    d.restart("boot-2");
    assert!(!d.allowed());
    assert!(d.turned_off());
}

/// One wake is enough, and it is this image's own.
#[test]
fn only_a_wake_from_deep_proves_it() {
    let mut d = Device::started();
    d.sleep();
    d.refused();
    assert_eq!(d.proof(), "");
    d.sleep();
    d.wake();
    assert_eq!(d.proof(), format!("{IMAGE}\n"));
    assert!(!d.has_note());
    d.remove(DEEP_SLEEP_PROOF);
    d.sleep();
    d.wake();
    assert_eq!(d.proof(), ""); // written once, not at each sleep
    d.woke_before();
    d.restart_with("boot-2", NEW_IMAGE);
    d.sleep();
    d.battery(2);
    d.restart_with("boot-3", NEW_IMAGE);
    assert!(!d.allowed());
}

/// The kernel refused the suspend, or the last try was an s2idle: nothing was learnt about deep.
#[test]
fn a_sleep_that_was_refused_leaves_the_doubt() {
    let mut d = Device::woken_before();
    d.sleep();
    d.battery(2);
    d.restart("boot-2");
    let doubt = format!("doubt {IMAGE}\n");
    assert_eq!(d.note(), doubt);
    d.sleep();
    d.refused();
    assert_eq!(d.note(), doubt);
}

#[test]
fn no_note_no_deep() {
    let mut d = Device::started();
    let folder = d.root.at(FOLDER);
    fs::remove_dir(thimsy_base::path(&folder)).expect("the folder");
    assert_eq!(d.arm(), Err("the card does not take it"));
    d.wake();
    fs::create_dir(thimsy_base::path(&folder)).expect("the folder");
    d.mode(0o777); // a folder others can make names in is not trusted
    assert!(d.arm().is_err());
    d.mode(0o700);
    assert_eq!(d.arm(), Ok(()));
}

#[test]
fn a_failed_note_leaves_the_doubt_as_it_was() {
    let mut d = Device::woken_before();
    d.sleep();
    d.battery(2);
    d.restart("boot-2");
    let doubt = format!("doubt {IMAGE}\n");
    assert_eq!(d.note(), doubt);
    // Something is in the way of the new note: this sleep is an s2idle, which proves nothing.
    let in_the_way = d.root.at(format!("{DEEP_SLEEP_NOTE}.new"));
    fs::create_dir(thimsy_base::path(&in_the_way)).expect("a folder");
    assert!(d.arm().is_err());
    fs::remove_dir(thimsy_base::path(&in_the_way)).expect("a folder");
    d.wake();
    assert_eq!(d.note(), doubt);
}

#[test]
fn a_storage_that_is_not_kept_has_no_deep() {
    let mut d = Device::new();
    d.root
        .write("/proc/mounts", "tmpfs /storage tmpfs rw 0 0\n");
    d.restart("boot-1");
    assert!(!d.allowed());
    assert!(d.log.contains("s2idle"));
    let kept = "/dev/mmcblk1p4 /storage ext4 rw 0 0\n";
    d.root.write("/proc/mounts", kept);
    d.restart("boot-1");
    assert!(d.allowed());
}

#[test]
fn a_note_that_is_no_file_is_damage() {
    let mut d = Device::new();
    let note = d.root.at(DEEP_SLEEP_NOTE);
    symlink("/etc/hostname", thimsy_base::path(&note)).expect("a link");
    d.restart("boot-1");
    assert!(!d.allowed());
    // The link is replaced, not followed.
    assert_eq!(d.note(), format!("off {IMAGE}\n"));
}
