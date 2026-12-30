// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The radio requests Nano sends now that root, not Nano, starts the network daemons (OA-27, OA-30;
//! nonroot_nano_plan.md "New session verbs"; DECISIONS.md CU-W40-D14-7, CU-NET-WIFI-10):
//!
//!   wifi:on | wifi:off           D30net start | stop (wpa_supplicant, wpa_cli and udhcpc)
//!   wifi:follow                  D30net follow: what runs in line with the wlan interfaces there now (the Wlan
//!                                module's own, when one came or went)
//!   wifi:apply:<iface>:<id>      wpa-action <iface> APPLY <id>: a saved network's settings now
//!   bt:on | bt:off               D35bluetooth start | stop (D-Bus, bluetoothd, the pairing agent)
//!
//! modules/radios.rs runs them.

use std::fmt;

use super::bytes::is_numbered;
use crate::io::sysfs::text;

pub const NET_SCRIPT: &str = "/etc/init.d/deferred/D30net";
pub const BT_SCRIPT: &str = "/etc/init.d/deferred/D35bluetooth";
pub const WPA_ACTION: &str = "/usr/share/thimsy/net/wpa-action";
/// D35bluetooth start's status when the device has no Bluetooth (device.json, the kernel, or no controller came up).
/// Nano turns its switch back off on the answer error:none.
pub const BT_NONE_STATUS: i32 = 3;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Job {
    WifiOn,
    WifiOff,
    WifiFollow,
    WifiApply {
        iface: String,
        /// The network's id_str, its SSID in lower-case hex
        id: String,
    },
    BtOn,
    BtOff,
}

/// A kernel interface name that wpa-action takes: 1 to 15 of [A-Za-z0-9_.-], not starting with '.' or '-', never "." or
/// "..".
pub fn valid_iface(name: &[u8]) -> bool {
    let allowed = |c: &u8| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'.' | b'-');
    (1..=15).contains(&name.len()) && !matches!(name[0], b'.' | b'-') && name.iter().all(allowed)
}

/// wpa-action's id: 1 to 64 lower-case hex digits (an SSID of up to 32 bytes).
pub fn valid_net_id(id: &[u8]) -> bool {
    let hex = |c: &u8| matches!(c, b'0'..=b'9' | b'a'..=b'f');
    (1..=64).contains(&id.len()) && id.iter().all(hex)
}

/// "wlan0", "wlan1" ...: an interface D30net starts Wi-Fi on.
pub fn is_wifi_name(name: &[u8]) -> bool {
    is_numbered(name, "wlan")
}

/// The job for a request: `prefix` is the claimed verb ("wifi:" or "bt:") and `arg` the text after it ("on", "off",
/// "apply:wlan0:6869"). The error is the answer's text after "error:".
pub fn parse(prefix: &str, arg: &[u8]) -> Result<Job, &'static str> {
    match (prefix, arg) {
        ("wifi:", b"on") => Ok(Job::WifiOn),
        ("wifi:", b"off") => Ok(Job::WifiOff),
        ("wifi:", b"follow") => Ok(Job::WifiFollow),
        ("wifi:", [b'a', b'p', b'p', b'l', b'y', b':', rest @ ..]) => {
            let colon = rest.iter().position(|c| *c == b':');
            let colon = colon.ok_or("wifi:apply takes <iface>:<id>")?;
            let (iface, id) = (&rest[..colon], &rest[colon + 1..]);
            if !valid_iface(iface) {
                return Err("bad interface name");
            }
            if !valid_net_id(id) {
                return Err("bad network id");
            }
            // Plain ASCII, both.
            let text = |bytes: &[u8]| String::from_utf8_lossy(bytes).into_owned();
            Ok(Job::WifiApply {
                iface: text(iface),
                id: text(id),
            })
        }
        ("wifi:", _) => Err("wifi takes on, off or apply"),
        ("bt:", b"on") => Ok(Job::BtOn),
        ("bt:", b"off") => Ok(Job::BtOff),
        ("bt:", _) => Err("bt takes on or off"),
        _ => Err("not a radio verb"),
    }
}

/// How a job's program ended.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum End {
    Exited(i32),
    /// Killed, or it could not start.
    NotRun,
    /// The session ended it.
    TimedOut,
}

impl Job {
    /// The program and its arguments, under `root` (the session's --root; empty on the device).
    pub fn argv(&self, root: &[u8]) -> Vec<Vec<u8>> {
        let at = |path: &str| text([root, path.as_bytes()]);
        let script = |path: &str, what: &str| vec!["/bin/sh".into(), at(path), what.into()];
        match self {
            Self::WifiOn => script(NET_SCRIPT, "start"),
            Self::WifiOff => script(NET_SCRIPT, "stop"),
            Self::WifiFollow => script(NET_SCRIPT, "follow"),
            Self::WifiApply { iface, id } => {
                let words = [iface, "APPLY", id].map(|word| word.as_bytes().to_vec());
                [vec![at(WPA_ACTION)], words.into()].concat()
            }
            Self::BtOn => script(BT_SCRIPT, "start"),
            Self::BtOff => script(BT_SCRIPT, "stop"),
        }
    }

    /// The request's answer: "ok" or "error:<why>".
    pub fn answer(&self, end: End) -> String {
        match end {
            End::Exited(0) => "ok".into(),
            End::Exited(BT_NONE_STATUS) if *self == Self::BtOn => "error:none".into(),
            End::Exited(code) => format!("error:exit {code}"),
            End::NotRun => "error:could not run".into(),
            End::TimedOut => "error:timed out".into(),
        }
    }
}

/// The job as the log names it: "wifi:on", "wifi:apply:wlan0:6869" ...
impl fmt::Display for Job {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::WifiOn => f.write_str("wifi:on"),
            Self::WifiOff => f.write_str("wifi:off"),
            Self::WifiFollow => f.write_str("wifi:follow"),
            Self::WifiApply { iface, id } => write!(f, "wifi:apply:{iface}:{id}"),
            Self::BtOn => f.write_str("bt:on"),
            Self::BtOff => f.write_str("bt:off"),
        }
    }
}
