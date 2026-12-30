// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Wlan over a temporary sysfs: sys.thimsy.net.wifi at the start, with a slow driver, with none, with a USB stick
//! plugged in and pulled, and after a driver crash; the stick's driver loaded, at the start and at the plug; and Wi-Fi
//! asked to follow the interfaces.

use crate::modules::radios::WIFI_SWITCH_KEY;
use crate::modules::wlan::*;
use crate::testing::{Rig, text, uevent};

fn rig() -> Rig {
    Rig::of(make(), "{}")
}

fn started() -> Rig {
    let rig = rig();
    rig.start();
    rig
}

fn wifi(rig: &Rig) -> String {
    rig.value(WIFI_KEY)
}

fn add_interface(rig: &Rig, name: &str) {
    let file = format!("/sys/class/net/{name}/address");
    rig.write(&file, "00:11:22:33:44:55\n");
}

fn event(rig: &Rig, action: &str, name: &str) {
    let interface = format!("INTERFACE={name}");
    rig.host.uevent(&uevent(action, "net", &[&interface]));
}

/// wlan0 appears (a stick plugged in, a driver that got there).
fn plug_in(rig: &Rig) {
    add_interface(rig, "wlan0");
    event(rig, "add", "wlan0");
}

fn pull(rig: &Rig) {
    let interface = rig.root().at("/sys/class/net/wlan0");
    std::fs::remove_dir_all(thimsy_base::path(&interface)).expect("wlan0");
    event(rig, "remove", "wlan0");
}

#[test]
fn an_interface_at_the_start_is_wifi() {
    let rig = rig();
    add_interface(&rig, "lo");
    add_interface(&rig, "wlan0");
    rig.start();
    assert_eq!(wifi(&rig), "1");
}

#[test]
fn none_says_so_only_after_the_wait() {
    let rig = rig();
    add_interface(&rig, "lo");
    add_interface(&rig, "eth0"); // a dock's adapter is no Wi-Fi
    rig.start();
    assert_eq!(wifi(&rig), ""); // unset: Nano shows its rows
    rig.advance(SETTLE - 1);
    assert_eq!(wifi(&rig), "");
    rig.advance(1);
    assert_eq!(wifi(&rig), "0");
}

#[test]
fn a_driver_that_loads_slowly_is_never_none() {
    let rig = started();
    rig.advance(SETTLE / 2);
    plug_in(&rig);
    assert_eq!(wifi(&rig), "1");
    rig.advance(SETTLE * 2);
    assert_eq!(wifi(&rig), "1");
}

const LATE: &str = "/run/thimsy/boot/late-modules";
const LATE_DONE: &str = "/run/thimsy/boot/late-modules-done";
const SDIO_CHIP: &str = "/sys/bus/sdio/devices/mmc2:0001:1/class";

/// BOOT-1S 1.3: the slot of the built-in chip gets its power after the menu, and a first start's menu may come long
/// after the session.
#[test]
fn nothing_is_said_while_the_late_drivers_are_still_to_come() {
    let rig = rig();
    rig.write(LATE, "2.1\n");
    rig.start();
    rig.advance(SETTLE * 6);
    assert_eq!(wifi(&rig), "");
    rig.write(SDIO_CHIP, "0x07\n"); // its power is on
    plug_in(&rig);
    assert_eq!(wifi(&rig), "1");
    rig.write(LATE_DONE, "70.0\n");
    // Built in, so a driver that crashes later hides nothing.
    pull(&rig);
    rig.advance(SETTLE * 3);
    assert_eq!(wifi(&rig), "1");
}

#[test]
fn with_the_late_drivers_in_and_no_wifi_it_says_none() {
    let rig = rig();
    rig.write(LATE, "2.1\n");
    rig.start();
    rig.advance(SETTLE + 1);
    rig.write(LATE_DONE, "14.0\n");
    assert_eq!(wifi(&rig), "");
    rig.advance(SETTLE);
    assert_eq!(wifi(&rig), "0");
}

#[test]
fn a_built_in_chip_without_its_driver_is_wifi() {
    let rig = rig();
    rig.write(SDIO_CHIP, "0x07\n");
    rig.start();
    assert_eq!(wifi(&rig), "1");
    rig.advance(SETTLE * 2);
    assert_eq!(wifi(&rig), "1");
}

#[test]
fn a_stick_plugged_in_and_pulled() {
    let rig = started();
    rig.advance(SETTLE);
    assert_eq!(wifi(&rig), "0");
    plug_in(&rig);
    assert_eq!(wifi(&rig), "1"); // at once
    pull(&rig);
    assert_eq!(wifi(&rig), "1");
    rig.advance(SETTLE);
    assert_eq!(wifi(&rig), "0");
    plug_in(&rig);
    assert_eq!(wifi(&rig), "1");
}

#[test]
fn a_stick_off_the_bus_for_a_moment_stays() {
    let rig = started();
    rig.advance(SETTLE);
    plug_in(&rig);
    pull(&rig); // a wake
    rig.advance(SETTLE / 2);
    plug_in(&rig);
    rig.advance(SETTLE * 2);
    assert_eq!(wifi(&rig), "1");
}

#[test]
fn a_wired_adapter_is_no_wifi() {
    let rig = started();
    rig.advance(SETTLE);
    add_interface(&rig, "eth0");
    event(&rig, "add", "eth0");
    assert_eq!(wifi(&rig), "0");
}

/// Wi-Fi was there at the start: the interface that goes is a crashed driver's, and the rows stay.
#[test]
fn a_crashed_driver_keeps_wifi() {
    let rig = rig();
    add_interface(&rig, "wlan0");
    rig.start();
    pull(&rig);
    rig.advance(SETTLE * 3);
    assert_eq!(wifi(&rig), "1");
}

// ---- The stick's driver ---------------------------------------------------------------------------------------------

const STICK: &str = "usb:v0BDApC811d0200dc00dsc00dp00icFFiscFFipFFin02";
const KEYBOARD: &str = "usb:v046DpC31Cd6400dc00dsc00dp00ic03isc01ip01in00";

fn with_modules() -> Rig {
    let rig = rig();
    rig.write("/proc/sys/kernel/osrelease", "7.3.5\n");
    rig.write(
        "/lib/modules/7.3.5/modules.alias",
        "alias usb:v0BDApC811d*dc*dsc*dp*icFFiscFFipFFin* rtw88_8821cu\n\
         alias usb:v*p*d*dc*dsc*dp*ic03isc*ip*in* usbhid\n",
    );
    rig
}

fn plug_usb(rig: &Rig, modalias: &str, kind: &str) {
    let more = [format!("MODALIAS={modalias}"), format!("DEVTYPE={kind}")];
    let event = uevent("add", "usb", &[&more[0], &more[1]]);
    rig.host.uevent(&event);
}

#[test]
fn a_stick_plugged_in_gets_its_driver() {
    let rig = with_modules();
    rig.start();
    rig.advance(0);
    plug_usb(&rig, STICK, "usb_interface");
    assert_eq!(rig.spawned_args(0), ["/tools/modprobe rtw88_8821cu"]);
    assert!(rig.finish(0, 1));
    assert!(rig.logged("modprobe rtw88_8821cu failed (1)"));
}

#[test]
fn nothing_else_plugged_in_loads_a_module() {
    let rig = with_modules();
    rig.start();
    rig.advance(0);
    plug_usb(&rig, KEYBOARD, "usb_interface"); // a driver of the kernel's, but no Wi-Fi
    plug_usb(&rig, STICK, "usb_device");
    plug_usb(&rig, "", "usb_interface");
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_driver_that_is_loaded_is_not_loaded_again() {
    let rig = with_modules();
    rig.write("/sys/module/rtw88_8821cu/refcnt", "0\n");
    rig.start();
    plug_usb(&rig, STICK, "usb_interface");
    assert!(rig.spawned().is_empty());
}

fn usb_interface(rig: &Rig, name: &str, modalias: &str) {
    let file = format!("/sys/bus/usb/devices/{name}/modalias");
    rig.write(&file, format!("{modalias}\n"));
}

#[test]
fn a_stick_that_is_in_at_the_boot_gets_its_driver() {
    let rig = with_modules();
    rig.write("/sys/bus/usb/devices/1-1/idVendor", "0bda\n");
    usb_interface(&rig, "1-1:1.2", STICK);
    usb_interface(&rig, "1-2:1.0", KEYBOARD);
    rig.start();
    rig.advance(0); // the session's first turn, its uevents open
    assert_eq!(rig.spawned_args(1), ["rtw88_8821cu"]);
}

#[test]
fn an_interface_that_has_a_driver_is_left_alone() {
    let rig = with_modules();
    usb_interface(&rig, "1-1:1.2", STICK);
    rig.write("/sys/bus/usb/devices/1-1:1.2/driver/module", "");
    rig.start();
    rig.advance(0);
    assert!(rig.spawned().is_empty());
}

// ---- Wi-Fi follows the interfaces -----------------------------------------------------------------------------------

const BOOTED: &str = "sys.thimsy.boot.deferred_done";

fn after_the_boot(wifi_switch: &str) -> Rig {
    let rig = rig();
    rig.set(WIFI_SWITCH_KEY, wifi_switch);
    rig.set(BOOTED, "0");
    rig.start();
    rig.advance(0);
    rig.set_key(BOOTED, "1");
    rig
}

fn requests(rig: &Rig) -> Vec<String> {
    rig.requests.borrow().iter().map(text).collect()
}

#[test]
fn wifi_follows_a_stick_that_comes_and_goes() {
    let rig = after_the_boot("1");
    assert!(requests(&rig).is_empty()); // rcD's D30net did it
    plug_in(&rig);
    rig.advance(FOLLOW - 1);
    assert!(requests(&rig).is_empty());
    rig.advance(1);
    assert_eq!(requests(&rig), ["wifi:follow"]);
    pull(&rig);
    rig.advance(FOLLOW);
    assert_eq!(requests(&rig), ["wifi:follow", "wifi:follow"]);
}

/// A wake: the stick drops off the bus and is back at once.
#[test]
fn a_stick_back_at_once_is_followed_once() {
    let rig = after_the_boot("1");
    add_interface(&rig, "wlan0");
    pull(&rig);
    rig.advance(FOLLOW / 2);
    plug_in(&rig);
    rig.advance(FOLLOW);
    assert_eq!(requests(&rig), ["wifi:follow"]);
}

#[test]
fn nothing_is_started_while_wifi_is_off() {
    let rig = after_the_boot("0");
    plug_in(&rig);
    rig.advance(FOLLOW);
    assert!(requests(&rig).is_empty());
}

#[test]
fn a_wired_adapter_changes_nothing_about_wifi() {
    let rig = after_the_boot("1");
    add_interface(&rig, "eth0");
    event(&rig, "add", "eth0");
    rig.advance(FOLLOW);
    assert!(requests(&rig).is_empty());
}

/// An interface that came while rcD ran may have come too late for its D30net, which waits 5 s.
#[test]
fn one_that_came_during_the_boot_is_followed_after_it() {
    let rig = rig();
    rig.set(WIFI_SWITCH_KEY, "1");
    rig.set(BOOTED, "0");
    rig.start();
    plug_in(&rig);
    rig.advance(FOLLOW);
    assert!(requests(&rig).is_empty());
    rig.set_key(BOOTED, "1");
    assert_eq!(requests(&rig), ["wifi:follow"]);
}

#[test]
fn a_session_started_again_looks_once() {
    let rig = rig();
    rig.set(WIFI_SWITCH_KEY, "1");
    rig.set(BOOTED, "1");
    add_interface(&rig, "wlan0");
    rig.start();
    rig.advance(0);
    assert_eq!(requests(&rig), ["wifi:follow"]);
}
