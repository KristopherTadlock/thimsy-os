// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Wired: a USB Ethernet adapter or a dock (and QEMU's eth0) gets an address by itself while its cable is in, as
//! Android's EthernetService does (DECISIONS.md CU-FIRST-BOOT-9 to 12; linux/docs/session.md "Wired network"). The
//! kernel tells of adapters and cables on a route netlink socket; the module then looks at /sys/class/net and runs, as
//! root and one at a time,
//!
//!   /usr/share/thimsy/net/wired-action ethN link   a new adapter: its link up, so the kernel sees the cable
//!   ... up                                         the cable is in: DHCP
//!   ... down                                       the cable or the adapter is out
//!
//! A wired adapter is eth0 to eth9, as Android's default eth\d, with no DEVTYPE in its uevent file. The kernel names
//! usbN what is a link to one computer or phone: this device's own gadget (USB Debugging's NCM), a tethering phone.
//!
//!   - It starts at Nano's first frame (sys.thimsy.nano.first_frame), beside rcD, whose later scripts are slow on a new
//!     card; or at rcD's end when no first frame came. Never before that, and never on a charge-screen boot.
//!   - A cable that went out and in again since the last look (carrier_changes), an adapter with a new ifindex, and a
//!     wake from sleep each ask for the address anew: it may be another network.
//!   - Airplane mode does not touch it: on Android it turns radios off, not Ethernet.
//!   - Nothing polls. A burst of messages gives one look, [`SETTLE`] after the first. A program still running after 30
//!     s is ended.
//!   - One that failed is tried again after 5 s, three times; then the next change is waited for. A link that could not
//!     be set up shows no cable, so for it that is an interface coming or going (a "net" uevent) or a wake; not a
//!     netlink message, which every Wi-Fi scan gives too.
//!   - Root alone steers it: the names come from the kernel and no request or key is read but those two, which only
//!     decide when it starts.

use std::collections::BTreeMap;
use std::os::fd::{AsRawFd, OwnedFd, RawFd};

use thimsy_base::boot_marks::DEFERRED_DONE_KEY;
use thimsy_base::process::{SIGKILL, send_signal};
use thimsy_base::socket::{self, Netlink};
use thimsy_base::sys::{self as base, EAGAIN, EINTR, ENOBUFS};
use thimsy_base::uevent::Uevent;

use super::radios::{FIRST_FRAME_KEY, TOOLS_LOG};
use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, SleepPhase, SpawnSpec, rank};
use crate::io::proc::exit_code;

pub const ACTION: &str = "/usr/share/thimsy/net/wired-action";
/// Where the program leaves resolv.<adapter> while an adapter has an address
const NET_RUN: &str = "/run/thimsy/net";
pub const SETTLE: Ms = 300;
pub const PROGRAM_TIME: Ms = 30_000;
pub const RETRY: Ms = 5000;
pub const RETRIES: u32 = 3;
/// The kernel's group for changes of interfaces (RTMGRP_LINK)
const LINK_GROUP: u32 = 1;

const LOOK: i32 = 1;
const PROGRAM: i32 = 2;
const TRY_AGAIN: i32 = 3;

pub fn make() -> Box<dyn Module> {
    Box::new(Wired::default())
}

/// "eth0" to "eth9".
pub fn is_wired_name(name: &[u8]) -> bool {
    matches!(name, [b'e', b't', b'h', b'0'..=b'9'])
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum What {
    Link,
    Up,
    Down,
}

/// What the programs have been told of an adapter.
#[derive(Default)]
struct Adapter {
    /// Empty until its link was set up
    ifindex: Vec<u8>,
    /// carrier_changes when DHCP was started
    changes: Vec<u8>,
    up: bool,
    /// Ask for the address anew (a wake).
    renew: bool,
    /// "link" was given up.
    no_link: bool,
    /// Of its programs, one after the other
    failures: u32,
    /// For the TRY_AGAIN timer
    waits: bool,
}

/// The program that runs.
struct Job {
    name: String,
    what: What,
    pid: i32,
    run: u32,
}

#[derive(Default)]
struct Wired {
    adapters: BTreeMap<String, Adapter>,
    begun: bool,
    running: Option<Job>,
    runs: u32,
    socket: Option<OwnedFd>,
}

impl What {
    fn word(self) -> &'static str {
        match self {
            Self::Link => "link",
            Self::Up => "up",
            Self::Down => "down",
        }
    }
}

impl Wired {
    /// The adapters whose "link" was given up are new again.
    fn link_again(&mut self) {
        for adapter in self.adapters.values_mut() {
            if std::mem::take(&mut adapter.no_link) {
                adapter.ifindex.clear();
            }
        }
    }

    fn begin(&mut self, ctx: &Context) {
        self.begun = true;
        if !ctx.fake_hw()
            && let Err(e) = self.open_socket(ctx)
        {
            let why = base::strerror(base::code(&e));
            ctx.log(format!(
                "no netlink socket ({why}): a cable plugged in later is not seen"
            ));
        }
        self.look(ctx);
    }

    fn open_socket(&mut self, ctx: &Context) -> std::io::Result<()> {
        let fd = socket::netlink(Netlink::Route)?;
        socket::join_groups(&fd, LINK_GROUP)?;
        if !ctx.watch_fd(fd.as_raw_fd(), 0, false) {
            return Err(std::io::Error::last_os_error());
        }
        self.socket = Some(fd);
        Ok(())
    }

    fn close_socket(&mut self, ctx: &Context) {
        if let Some(fd) = self.socket.take() {
            ctx.unwatch_fd(fd.as_raw_fd());
        }
    }

    fn look_soon(&self, ctx: &Context) {
        if self.begun && !ctx.timer_set(LOOK) {
            ctx.set_timer_in(LOOK, SETTLE);
        }
    }

    /// Runs the first program an adapter needs; the next look, when it has ended, finds the next.
    fn look(&mut self, ctx: &Context) {
        if self.running.is_some() {
            return;
        }
        for name in ctx.sysfs().list("/sys/class/net") {
            if is_wired_name(&name) {
                let name = String::from_utf8_lossy(&name).into_owned();
                let about = ctx
                    .sysfs()
                    .read_uevent(format!("/sys/class/net/{name}/uevent"));
                if !about.contains_key(&b"DEVTYPE"[..]) {
                    self.adapters.entry(name).or_default();
                }
            }
        }
        while self.running.is_none()
            && let Some((name, what)) = self.next_job(ctx)
        {
            self.run(ctx, name, what);
        }
    }

    fn next_job(&mut self, ctx: &Context) -> Option<(String, What)> {
        let mut job = None;
        self.adapters.retain(|name, a| {
            if job.is_some() || a.waits {
                return true;
            }
            // carrier cannot be read while the link is not up (EINVAL): empty then, as no cable.
            let line = |file: &str| {
                let line = ctx.sysfs().read_line(format!("/sys/class/net/{name}/{file}"));
                line.unwrap_or_default()
            };
            let ifindex = line("ifindex");
            let cable = line("carrier") == b"1";
            // Before the program: a change during it is a change after it.
            let changes = line("carrier_changes");
            let what = if a.up && (!cable || ifindex != a.ifindex) {
                a.up = false;
                What::Down
            } else if ifindex.is_empty() {
                return false;
            } else if ifindex != a.ifindex {
                a.ifindex = ifindex;
                a.no_link = false;
                What::Link
            } else if cable && (!a.up || a.renew || changes != a.changes) {
                a.up = true;
                a.renew = false;
                a.changes = changes;
                What::Up
            } else {
                a.renew = false;
                return true;
            };
            job = Some((name.clone(), what));
            true
        });
        job
    }

    fn run(&mut self, ctx: &Context, name: String, what: What) {
        self.runs = self.runs.wrapping_add(1);
        let run = self.runs;
        let argv = [ctx.path(ACTION), name.clone().into(), what.word().into()];
        let spec = SpawnSpec {
            log_file: ctx.path(TOOLS_LOG),
            ..SpawnSpec::new(argv)
        };
        let started = ctx.spawn_then::<Self>(spec, move |me, ctx, _, status| {
            // Else it was ended for its time.
            if let Some(job) = me.running.take_if(|job| job.run == run) {
                ctx.cancel_timer(PROGRAM);
                me.ended(ctx, &job, exit_code(status));
            }
        });
        let Some(pid) = started else {
            ctx.log(format!("{name} {}: could not start the script", what.word()));
            return self.failed(ctx, &name, what);
        };
        ctx.set_timer_in(PROGRAM, PROGRAM_TIME);
        self.running = Some(Job {
            name,
            what,
            pid,
            run,
        });
    }

    fn ended(&mut self, ctx: &Context, job: &Job, code: i32) {
        let said = format!("{} {}", job.name, job.what.word());
        if code == 0 {
            ctx.log(said);
            self.adapters.entry(job.name.clone()).or_default().failures = 0;
        } else {
            ctx.log(format!("{said}: exit {code}"));
            self.failed(ctx, &job.name, job.what);
        }
        self.look(ctx);
    }

    /// The program did not do its work: the adapter is as it was before, and tried again later.
    fn failed(&mut self, ctx: &Context, name: &str, what: What) {
        let a = self.adapters.entry(name.to_owned()).or_default();
        a.failures += 1;
        if a.failures > RETRIES {
            a.failures = 0;
            a.no_link = what == What::Link;
            ctx.log(format!(
                "{name} {}: given up until something changes",
                what.word()
            ));
            return;
        }
        match what {
            What::Link => a.ifindex.clear(),
            What::Up => a.up = false,
            What::Down => a.up = true,
        }
        a.waits = true;
        if !ctx.timer_set(TRY_AGAIN) {
            ctx.set_timer_in(TRY_AGAIN, RETRY);
        }
    }
}

impl Module for Wired {
    fn name(&self) -> &'static str {
        "Wired"
    }

    fn declare(&self, wants: &mut Declarations) {
        // The netlink socket tells of adapters too; the uevents are for a socket that could not be opened, and for fake
        // hardware, which has none.
        wants
            .uevents("net")
            .watch(FIRST_FRAME_KEY)
            .watch(DEFERRED_DONE_KEY)
            .sleep_step(SleepPhase::PostWake, rank::WAKE_WIFI, "wired network");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        // What an earlier session left is taken down first: its adapter may be gone.
        for file in ctx.sysfs().list(NET_RUN) {
            let name = file.strip_prefix(b"resolv.").unwrap_or_default();
            if is_wired_name(name) {
                let left = Adapter {
                    up: true,
                    ..Adapter::default()
                };
                let name = String::from_utf8_lossy(name).into_owned();
                self.adapters.insert(name, left);
            }
        }
        if ctx.is_on(FIRST_FRAME_KEY) || ctx.is_on(DEFERRED_DONE_KEY) {
            self.begin(ctx);
        }
        true
    }

    fn stop(&mut self, ctx: &Context) {
        self.close_socket(ctx);
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, value: &[u8]) {
        if value == b"1" && !self.begun {
            self.begin(ctx);
        }
    }

    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        self.link_again();
        self.look_soon(ctx);
    }

    fn on_fd_ready(&mut self, ctx: &Context, fd: RawFd, _id: i32) {
        let mut buffer = [0; 8192];
        loop {
            match socket::receive(fd, &mut buffer).map_err(|e| base::code(&e)) {
                // ENOBUFS: messages were lost, and the look reads the state itself.
                Ok(1..) | Err(EINTR | ENOBUFS) => {}
                Err(EAGAIN) => break,
                Ok(0) | Err(_) => {
                    ctx.log(
                        "the netlink socket ended; adapters are still seen by their uevents",
                    );
                    self.close_socket(ctx);
                    break;
                }
            }
        }
        self.look_soon(ctx);
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        match id {
            LOOK => {}
            PROGRAM => {
                let Some(job) = self.running.take() else {
                    return;
                };
                ctx.log(format!(
                    "{} {}: still running after {} s; ended",
                    job.name,
                    job.what.word(),
                    PROGRAM_TIME / 1000
                ));
                // A fake pid under --fake-hw names no real process group of ours.
                if !ctx.fake_hw() && job.pid > 1 {
                    let _ = send_signal(-job.pid, SIGKILL);
                }
                self.failed(ctx, &job.name, job.what);
            }
            TRY_AGAIN => self.adapters.values_mut().for_each(|a| a.waits = false),
            _ => return,
        }
        self.look(ctx);
    }

    fn on_sleep_step(&mut self, ctx: &Context, _phase: SleepPhase, _id: &str) {
        self.adapters.values_mut().for_each(|a| a.renew = true);
        self.link_again();
        self.look_soon(ctx);
    }
}
