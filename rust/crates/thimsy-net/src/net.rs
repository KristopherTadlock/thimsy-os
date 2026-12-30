// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the two networks, Wi-Fi and wired, share (CU-FIRST-BOOT-9). Only eth0 to eth9 are a wired network, as on
//! Android (EthernetTracker's default eth\d): the kernel names a USB adapter ethN and a link to another device's
//! gadget, or this device's own gadget, usbN.
//!
//! As on Android the wired network is the one in use while it has a way out, with Wi-Fi left connected behind it: its
//! default route has the smaller metric, and so has the route to its own subnet, for when both are the same home
//! network. The name servers and the proxy are its own too. Each network's name servers are kept in /run/thimsy/net
//! (resolv.wifi, resolv.ethN), so Wi-Fi's come back when the cable goes. A wired network without a default route (no
//! router, or one the kernel refuses) keeps none: Wi-Fi stays the one in use, in its own subnet too, whose addresses
//! the cable's may be the same as.

use std::ffi::OsStr;
use std::fs::File;
use std::net::Ipv4Addr;
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::Duration;

use thimsy_base::process::{self, SIGINT, SIGKILL, SIGTERM};
use thimsy_base::{path, show};
use thimsy_init::Root;
use thimsy_init::root::is_own_folder;
use thimsy_init::values::{first_line, value_of, whole_lines};

/// Root's own folder in /run/thimsy, which Nano's user may write (OA-27). S00base makes it before Nano runs.
pub const RUN: &str = "/run/thimsy/net";
const RESOLV_CONF: &str = "/etc/resolv.conf";
const LEASE_SCRIPT: &str = "/usr/share/thimsy/net/udhcpc.script";
const PROXY_KEY: &str = "persist.thimsy.net.proxy";
const UDHCPC: &str = "udhcpc";
const SIGQUIT: i32 = 3;

/// One run of one of the programs.
pub struct Net {
    pub root: Root,
    /// Its name in the log
    pub tag: &'static str,
}

/// An interface's address as a lease or a network's settings have it.
#[derive(Clone, Copy)]
pub struct Address<'a> {
    pub ip: &'a [u8],
    pub prefix: &'a [u8],
    /// Empty for none
    pub router: &'a [u8],
}

/// What `Net::set_address` could set.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Set {
    pub address: bool,
    pub default_route: bool,
}

/// The metrics of an interface's routes.
struct Metrics {
    /// Of its default route, and of its subnet's beside it
    used: String,
    /// Its subnet's while it has no default route: a wired one is behind Wi-Fi then
    behind: String,
}

impl Metrics {
    fn of(interface: &[u8]) -> Self {
        let [used, behind] = match interface {
            [b'e', b't', b'h', n @ b'0'..=b'9'] => {
                [100, 700].map(|first| first + u32::from(n - b'0'))
            }
            _ => [600, 600],
        };
        Self {
            used: used.to_string(),
            behind: behind.to_string(),
        }
    }
}

/// The metric of a network in use.
pub fn metric(interface: &[u8]) -> String {
    Metrics::of(interface).used
}

pub fn is_wired(interface: &[u8]) -> bool {
    matches!(interface, [b'e', b't', b'h', b'0'..=b'9'])
}

/// Whether a text can be an interface's name, as part of a file's name and of a line.
pub fn is_plain_name(text: &[u8]) -> bool {
    !text.iter().any(|c| *c == b'/' || *c <= b' ' || *c == 0x7f)
}

/// Text from outside in a message: always one line.
pub fn plain(text: &[u8]) -> String {
    show(text).replace(|c: char| c.is_control(), "?")
}

/// "NETWORK/PREFIX" of an address. None for one with no subnet (/32), and for what is no plain A.B.C.D or no plain
/// number (a hand edit).
pub fn subnet(ip: &[u8], prefix: &[u8]) -> Option<String> {
    let ip: Ipv4Addr = std::str::from_utf8(ip).ok()?.parse().ok()?;
    let bits = (1..=31).find(|bits: &u32| bits.to_string().as_bytes() == prefix)?;
    let network = Ipv4Addr::from_bits(ip.to_bits() & (u32::MAX << (32 - bits)));
    Some(format!("{network}/{bits}"))
}

/// An `ip` command. A value is an argument of its own, whatever is in it.
struct Ip(Command);

impl Ip {
    fn word(mut self, word: impl AsRef<[u8]>) -> Self {
        self.0.arg(OsStr::from_bytes(word.as_ref()));
        self
    }

    fn with(self, name: &str, value: impl AsRef<[u8]>) -> Self {
        self.word(name).word(value)
    }

    /// Whether it did what it was told. Its complaints go nowhere: a refused route or address is often expected.
    fn run(mut self) -> bool {
        let status = self.0.stderr(Stdio::null()).status();
        status.is_ok_and(|status| status.success())
    }
}

impl Net {
    /// `name` in the run folder.
    pub fn run_file(&self, name: &str) -> PathBuf {
        self.root.path(RUN).join(name)
    }

    /// The file of the run folder that `kind` and an interface's name make: "mtu.wlan0".
    pub fn interface_file(&self, kind: &str, interface: &[u8]) -> PathBuf {
        debug_assert!(is_plain_name(interface));
        self.root
            .path(RUN)
            .join(path(&[kind.as_bytes(), b".", interface].concat()))
    }

    /// Where the network's name servers are kept.
    pub fn servers_file(&self, interface: &[u8]) -> PathBuf {
        let network = if is_wired(interface) {
            interface
        } else {
            b"wifi"
        };
        self.interface_file("resolv", network)
    }

    pub fn log(&self, message: &str) {
        self.root.log(self.tag, message);
    }

    pub fn warn(&self, message: &str) {
        self.root.warn(self.tag, message);
    }

    /// Whether the run folder is one that root owns and no link: what is in it steers root.
    pub fn has_run_folder(&self) -> bool {
        let folder = self.root.path(RUN);
        let _ = std::fs::create_dir_all(&folder);
        is_own_folder(&folder)
    }

    /// Holds the lock file `name` of the run folder until the result is dropped. None when it cannot be made.
    pub fn lock(&self, name: &str) -> Option<File> {
        let file = File::create(self.run_file(name)).ok()?;
        // Without it two runs may cross, which is better than none.
        let _ = file.lock();
        Some(file)
    }

    fn ip(&self, words: &str) -> Ip {
        let mut command = self.root.command("ip");
        command.args(words.split(' '));
        Ip(command)
    }

    pub fn flush_addresses(&self, interface: &[u8]) {
        self.ip("-4 addr flush").with("dev", interface).run();
    }

    pub fn set_link(&self, interface: &[u8], state: &str) -> bool {
        self.ip("link set").with("dev", interface).word(state).run()
    }

    pub fn set_mtu(&self, interface: &[u8], mtu: u32) -> bool {
        self.ip("link set")
            .with("dev", interface)
            .with("mtu", mtu.to_string())
            .run()
    }

    /// The route to a network that is on the link itself, sent to from the address `ip`.
    fn set_route(&self, network: &[u8], interface: &[u8], ip: &[u8], metric: &str) -> bool {
        let route = self
            .ip("route replace")
            .word(network)
            .with("dev", interface)
            .with("scope", "link");
        let route = if ip.is_empty() {
            route
        } else {
            route.with("src", ip)
        };
        route.with("metric", metric).run()
    }

    fn delete_route(&self, network: &[u8], interface: &[u8], metric: &str) {
        self.ip("route del")
            .word(network)
            .with("dev", interface)
            .with("scope", "link")
            .with("metric", metric)
            .run();
    }

    /// The default route. The kernel takes only a router it has a route to: one outside the subnet (a /32 lease's
    /// always is) gets a route of its own first, as on Android. 0.0.0.0 and the address itself, which it takes too, are
    /// no router.
    fn set_default_route(&self, interface: &[u8], address: &Address, metric: &str) -> bool {
        let Address { ip, prefix, router } = *address;
        if router.is_empty() || router == b"0.0.0.0" || router == ip {
            return false;
        }
        let near = subnet(router, prefix).is_some_and(|there| Some(there) == subnet(ip, prefix));
        let own = [router, b"/32"].concat();
        if !near {
            self.set_route(&own, interface, ip, metric);
        }
        let set = self
            .ip("route replace default")
            .with("via", router)
            .with("dev", interface)
            .with("metric", metric)
            .run();
        if !set {
            self.log(&format!("no default route through {}", plain(router)));
            if !near {
                self.delete_route(&own, interface, metric);
            }
        }
        set
    }

    /// The address, the route to its subnet and the default route, with the interface's metric. The kernel's own subnet
    /// route has no metric, and the first one made would win: Wi-Fi's, usually, with the cable in the same network. A
    /// wired subnet's route starts behind Wi-Fi's and goes before it once there is a default route.
    pub fn set_address(&self, interface: &[u8], address: &Address) -> Set {
        let Metrics { used, behind } = Metrics::of(interface);
        let Address { ip, prefix, .. } = *address;
        let subnet = subnet(ip, prefix).map(String::into_bytes);
        let mut set = self
            .ip("addr replace")
            .word([ip, b"/", prefix].concat())
            .with("broadcast", "+")
            .with("dev", interface);
        if subnet.is_some() {
            set = set.word("noprefixroute");
        }
        let subnet_route = |metric| {
            let set = |subnet: &Vec<u8>| self.set_route(subnet, interface, ip, metric);
            subnet.as_ref().is_none_or(set)
        };
        let no_subnet_route = |metric| {
            if let Some(subnet) = &subnet {
                self.delete_route(subnet, interface, metric);
            }
        };
        if !set.run() || !subnet_route(&behind) {
            return Set::default();
        }
        let default_route = self.set_default_route(interface, address, &used);
        // What a lease before this one set with the other metric goes.
        if behind != used {
            if !default_route {
                no_subnet_route(&used);
                self.ip("route del default")
                    .with("dev", interface)
                    .with("metric", &used)
                    .run();
            } else if subnet_route(&used) {
                no_subnet_route(&behind);
            }
        }
        Set {
            address: true,
            default_route,
        }
    }

    /// Starts udhcpc on the interface, in the foreground of its own process, which outlives this one. It asks for the
    /// lease's MTU, and after three tries without an answer waits `pause` seconds.
    pub fn start_dhcp(&self, interface: &[u8], pidfile: &Path, pause: &str) {
        // As a shell's background job: a Ctrl-C at a terminal this was run from is not for it.
        for signal in [SIGINT, SIGQUIT] {
            process::ignore(signal);
        }
        let _ = self
            .root
            .command(UDHCPC)
            .arg("-i")
            .arg(OsStr::from_bytes(interface))
            .args(["-f", "-S", "-T", "1", "-A", pause, "-O", "mtu", "-p"])
            .arg(pidfile)
            .arg("-s")
            .arg(self.root.path(LEASE_SCRIPT))
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn();
        for signal in [SIGINT, SIGQUIT] {
            process::default_action(signal);
        }
    }

    /// Whether the process runs and is udhcpc: pids are reused.
    fn is_udhcpc(&self, pid: i32) -> bool {
        process::send_signal(pid, 0).is_ok()
            && first_line(&self.root.path(&format!("/proc/{pid}/comm"))).as_deref()
                == Some(UDHCPC.as_bytes())
    }

    /// Ends the running udhcpc, with 2 s to do it by itself, and only then removes its pidfile. udhcpc removes its -p
    /// file as it exits, so one still running would remove the next one's; and it takes the signal only once its script
    /// has returned, so one still in "bound" would set its lease over a static address applied after it.
    pub fn stop_dhcp(&self, pidfile: &Path) {
        let Some(line) = first_line(pidfile) else {
            return;
        };
        let pid = std::str::from_utf8(&line)
            .ok()
            .and_then(|text| text.parse().ok());
        if let Some(pid) = pid.filter(|pid| *pid > 0 && self.is_udhcpc(*pid)) {
            let _ = process::send_signal(pid, SIGTERM);
            for _ in 0..20 {
                if !self.is_udhcpc(pid) {
                    break;
                }
                std::thread::sleep(Duration::from_millis(100));
            }
            if self.is_udhcpc(pid) {
                self.log(&format!("udhcpc {pid} did not end; killed"));
                let _ = process::send_signal(pid, SIGKILL);
            }
        }
        let _ = std::fs::remove_file(pidfile);
    }

    /// /etc/resolv.conf and the proxy from the network in use. False when the file or the proxy could not be written:
    /// wpa-action then does not count its network as applied.
    pub fn publish(&self) -> bool {
        // Only for this, never held while udhcpc is waited for, whose script takes it too.
        let Some(_lock) = self.lock("publish.lock") else {
            return false;
        };
        let wired: Vec<_> = (0..=9)
            .map(|n| self.run_file(&format!("resolv.eth{n}")))
            .filter(|file| file.exists())
            .collect();
        let servers = wired
            .iter()
            .chain([&self.run_file("resolv.wifi")])
            .find_map(|file| std::fs::read(file).ok());
        // Written in place: it is the one file that every program's own view links to.
        let written = servers.is_none_or(|text| {
            let whole = text
                .iter()
                .rposition(|c| *c == b'\n')
                .map_or(0, |at| at + 1);
            std::fs::write(self.root.path(RESOLV_CONF), &text[..whole]).is_ok()
        });
        if !written {
            self.log("could not write the name servers");
        }
        // A network's proxy is only Wi-Fi's (wpa-action's settings).
        let proxy = if wired.is_empty() {
            let Ok(active) = std::fs::read(self.run_file("active")) else {
                return written;
            };
            value_of(whole_lines(&active), "proxy")
                .unwrap_or_default()
                .to_vec()
        } else {
            Vec::new()
        };
        written & self.set_proxy(&proxy)
    }

    /// The key that Nano reads at each fetch, written only when it changes.
    fn set_proxy(&self, proxy: &[u8]) -> bool {
        if self.root.persist(PROXY_KEY).unwrap_or_default() == proxy {
            return true;
        }
        let set = self
            .root
            .command("thimsy-prop")
            .args(["set", PROXY_KEY])
            .arg(OsStr::from_bytes(proxy))
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .status()
            .is_ok_and(|status| status.success());
        if !set {
            self.log("could not set the proxy");
        }
        set
    }
}
