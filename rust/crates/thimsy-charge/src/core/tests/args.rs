// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The command line (core/args.rs), as thimsy-session's Charge module writes it.

use crate::core::args::{self, Args, EXIT_BOOT, EXIT_POWER_OFF};

fn parse(given: &[&str]) -> Result<Args, String> {
    args::parse(given.iter().map(|text| text.as_bytes().to_vec()))
}

#[test]
fn defaults() {
    let a = parse(&[]).unwrap();
    assert_eq!(a.rotation, 0);
    assert_eq!(a.power_key, b"");
    assert_eq!(a.card, b"");
    assert_eq!(a.config.hold, 2000);
    assert_eq!(a.config.unplug, 10000);
    assert_eq!(a.config.poll, 30000);
    assert!(!a.config.suspend);
    assert_eq!(EXIT_BOOT, 0);
    assert_eq!(EXIT_POWER_OFF, 3);
}

#[test]
fn the_sessions_line() {
    let given = [
        "--rotation",
        "90",
        "--power-key",
        "rk805 pwrkey",
        "--suspend",
    ];
    let a = parse(&given).unwrap();
    assert_eq!(a.rotation, 90);
    assert_eq!(a.power_key, b"rk805 pwrkey");
    assert!(a.config.suspend);
    let a = parse(&[
        "--card",
        "/dev/dri/card1",
        "--screen-ms",
        "5000",
        "--hold-ms",
        "3000",
        "--unplug-ms",
        "100",
        "--poll-ms",
        "60000",
    ])
    .unwrap();
    assert_eq!(a.card, b"/dev/dri/card1");
    assert_eq!(a.config.screen_on, 5000);
    assert_eq!(a.config.hold, 3000);
    assert_eq!(a.config.unplug, 100);
    assert_eq!(a.config.poll, 60000);
}

#[test]
fn refusals() {
    let refused = |given: &[&str]| parse(given).unwrap_err();
    assert!(refused(&["--rotation", "45"]).contains("--rotation"));
    refused(&["--rotation", "360"]);
    refused(&["--rotation", "-90"]);
    assert_eq!(refused(&["--rotation"]), "--rotation needs a value");
    refused(&["--hold-ms", "50"]);
    refused(&["--hold-ms", "2s"]);
    assert_eq!(refused(&["--bogus"]), "unknown option '--bogus'");
    refused(&["extra"]);
}
