// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The radio requests: the verbs and their refusals, the programs each runs, the answers from their ends.

use crate::core::radio_verbs::*;
use crate::testing::text;

#[test]
fn names() {
    for good in ["wlan0", "wlp1s0.2", "abcdefghijklmno"] {
        assert!(valid_iface(good.as_bytes()), "{good}"); // the last has 15
    }
    for bad in [
        "abcdefghijklmnop",
        "",
        ".",
        "..",
        "-x",
        "wl/an",
        "wlan 0",
        "wlan0;",
    ] {
        assert!(!valid_iface(bad.as_bytes()), "{bad}");
    }
    assert!(valid_net_id(b"6869"));
    assert!(valid_net_id(&[b'f'; 64]));
    assert!(!valid_net_id(&[b'f'; 65]));
    assert!(!valid_net_id(b""));
    assert!(!valid_net_id(b"6869A")); // wpa-action takes lower case only
    assert!(!valid_net_id(b"68 69"));
}

fn apply() -> Job {
    Job::WifiApply {
        iface: "wlan0".into(),
        id: "6869".into(),
    }
}

#[test]
fn parse_requests() {
    let parse = |prefix, arg: &str| parse(prefix, arg.as_bytes());
    assert_eq!(parse("wifi:", "on"), Ok(Job::WifiOn));
    assert_eq!(parse("wifi:", "off"), Ok(Job::WifiOff));
    assert_eq!(parse("wifi:", "follow"), Ok(Job::WifiFollow));
    assert_eq!(parse("wifi:", "apply:wlan0:6869"), Ok(apply()));
    assert_eq!(parse("bt:", "on"), Ok(Job::BtOn));
    assert_eq!(parse("bt:", "off"), Ok(Job::BtOff));

    assert!(parse("wifi:", "").is_err());
    assert!(parse("wifi:", "ON").is_err());
    let refused = |arg| parse("wifi:", arg).expect_err(arg);
    assert_eq!(refused("apply:wlan0"), "wifi:apply takes <iface>:<id>");
    assert_eq!(refused("apply:../x:6869"), "bad interface name");
    assert_eq!(refused("apply:wlan0:68:69"), "bad network id");
    refused("apply:wlan0:");
    assert!(parse("bt:", "pair").is_err());
    assert!(parse("perf:", "on").is_err());
}

#[test]
fn argv_and_results() {
    let argv = |job: &Job, root: &str| -> Vec<String> {
        job.argv(root.as_bytes()).iter().map(text).collect()
    };
    let net = "/etc/init.d/deferred/D30net";
    let on = Job::WifiOn;
    let rooted = "/r/etc/init.d/deferred/D30net";
    assert_eq!(argv(&on, "/r"), ["/bin/sh", rooted, "start"]);
    assert_eq!(argv(&Job::WifiFollow, ""), ["/bin/sh", net, "follow"]);
    assert_eq!(Job::WifiFollow.to_string(), "wifi:follow");
    // A program of its own, which takes no shell.
    let wpa_action = "/usr/share/thimsy/net/wpa-action";
    let words = [wpa_action, "wlan0", "APPLY", "6869"];
    assert_eq!(argv(&apply(), ""), words);
    let bluetooth = "/etc/init.d/deferred/D35bluetooth";
    assert_eq!(argv(&Job::BtOff, ""), ["/bin/sh", bluetooth, "stop"]);

    assert_eq!(on.answer(End::Exited(0)), "ok");
    assert_eq!(on.answer(End::Exited(1)), "error:exit 1");
    assert_eq!(on.answer(End::Exited(3)), "error:exit 3"); // only bt:on's 3 means none
    assert_eq!(Job::BtOn.answer(End::Exited(3)), "error:none");
    assert_eq!(on.answer(End::NotRun), "error:could not run");
    assert_eq!(on.answer(End::TimedOut), "error:timed out");
    assert_eq!(apply().to_string(), "wifi:apply:wlan0:6869");
}

#[test]
fn wifi_names() {
    assert!(is_wifi_name(b"wlan0"));
    assert!(is_wifi_name(b"wlan10"));
    for other in [
        "wlan",
        "wlanx",
        "wlan0x",
        "eth0",
        "p2p-dev-wlan0",
        "phy0",
        "",
    ] {
        assert!(!is_wifi_name(other.as_bytes()), "{other}");
    }
}
