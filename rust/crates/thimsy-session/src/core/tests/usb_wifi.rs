// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The driver of a USB Wi-Fi stick: found by modules.alias, and never a module that is no USB Wi-Fi driver, whatever a
//! plugged-in device says it is.

use crate::core::usb_wifi::*;

/// As depmod writes it, with drivers no stick may load.
const ALIASES: &[u8] = b"# Aliases extracted from modules themselves.
alias usb:v0BDApC811d*dc*dsc*dp*icFFiscFFipFFin* rtw88_8821cu
alias usb:v0BDAp8179d*dc*dsc*dp*icFFiscFFipFFin* rtl8xxxu
alias usb:v148Fp7601d*dc*dsc*dp*ic*isc*ip*in* mt7601u
alias usb:v0BDAp8176d*dc*dsc*dp*icFFiscFFipFFin* rtl8192cu
alias usb:v0BDAp8176d*dc*dsc*dp*icFFiscFFipFFin* rtl8xxxu
alias usb:v0BDAp8176d*dc*dsc*dp*ic*isc*ip*in* rtl8xxxu
alias usb:v*p*d*dc*dsc*dp*icE0isc01ip01in* btusb
alias usb:v1234p5678d*dc*dsc*dp*ic*isc*ip*in* some_old_driver
alias sdio:c*v024CdC821* rtw88_8821cs
alias usb:v0BDApB832d*dc*dsc*dp*icFFiscFFipFFin* rtw89_8852bu
alias pci:v000010ECd0000B852sv*sd*bc*sc*i* rtw89_8852be
alias usb:broken
";

fn drivers(modalias: &str) -> Vec<&'static str> {
    drivers_for(&parse_aliases(ALIASES), modalias.as_bytes())
}

#[test]
fn a_stick_gets_its_driver() {
    for (modalias, driver) in [
        (
            "usb:v0BDApC811d0200dc00dsc00dp00icFFiscFFipFFin02",
            "rtw88_8821cu",
        ),
        (
            "usb:v148Fp7601d0000dc00dsc00dp00icFFiscFFipFFin00",
            "mt7601u",
        ),
        (
            "usb:v0BDApB832d0000dc00dsc00dp00icFFiscFFipFFin00",
            "rtw89_8852bu",
        ),
    ] {
        assert_eq!(drivers(modalias), [driver]);
    }
}

#[test]
fn each_driver_of_one_id_once() {
    let found = drivers("usb:v0BDAp8176d0200dc00dsc00dp00icFFiscFFipFFin00");
    assert_eq!(found, ["rtl8192cu", "rtl8xxxu"]);
}

/// The Bluetooth half of a combined stick, and a device that names an old driver's id.
#[test]
fn no_other_driver_is_loaded() {
    let none: [&str; 0] = [];
    assert_eq!(
        drivers("usb:v0BDApC811d0200dcEFdsc02dp01icE0isc01ip01in00"),
        none
    );
    assert_eq!(
        drivers("usb:v1234p5678d0100dc00dsc00dp00icFFiscFFipFFin00"),
        none
    );
    for alias in parse_aliases(ALIASES) {
        assert!(!["btusb", "some_old_driver", "rtw88_8821cs"].contains(&alias.module));
    }
}

#[test]
fn what_is_no_modalias_of_a_usb_interface_matches_nothing() {
    let zeros = format!("usb:v{}", "0".repeat(200));
    for bad in [
        "",
        "sdio:c07v024CdC821",
        "usb:v0BDApC811 -r",
        "usb:v0BDApC811d0200dc00dsc00dp00ic*",
        &zeros,
    ] {
        assert!(!is_usb_modalias(bad.as_bytes()), "{bad}");
    }
    let path = "usb:v148Fp7601d0000dc00dsc00dp00icFFiscFFipFFin00/../x";
    assert!(drivers(path).is_empty());
}
