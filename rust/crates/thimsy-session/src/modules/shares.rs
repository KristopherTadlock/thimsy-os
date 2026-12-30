// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Shares module (SHARES, FEATURE-GAPS N-1; linux/docs/session.md "Network shares"; DECISIONS.md CU-SHARES): System
//! Settings > Network Shares on Linux. Nano's editor writes a slot's keys (persist.gammaos.share.<n>.*); this module
//! watches them and mounts each enabled SMB or NFS share at /mnt/shares/<name> with the kernel's clients, and each
//! WebDAV or FTP share with thimsy-sharefs (WEBDAV, DECISIONS.md CU-WEBDAV: a FUSE client on libcurl, run as nano), as
//! Android's gammaos-sharefs daemon mounts all four with FUSE. Nano's File Explorer, folder picker and players then
//! reach it as a folder.
//!
//!   - Watches persist.gammaos.share.* (a value change). A slot's keys rest [`SETTLE_MS`](core::SETTLE_MS) before a
//!     mount is tried, since Nano writes them one after another. An edit of a switched-on share is used at once: a
//!     mount made with the old keys is taken down (lazily: open files stay on the old server until they are closed), an
//!     attempt that still connects with them is ended, and the share is mounted with the new ones.
//!   - Each attempt runs in a child (io/share.rs); one that is still running after [`ATTEMPT_TIMEOUT_MS`] is killed and
//!     counts as unreachable. A failure is retried after core/share_mounts.rs's retry_delay (5 s up to 2 minutes).
//!   - Publishes each slot's error in sys.gammaos.share.<n>.error, which Nano's list and editor show ("Server not
//!     reachable", "Sign-in refused" ...); clears it once the share mounts and when it is switched off.
//!   - The network: read every [`NET_POLL_MS`] (a timer, only while a share is switched on; nothing while none is).
//!     When it goes, every share is taken down (lazily, so nothing waits on the server) and reports unreachable; when
//!     it comes back they are mounted again.
//!   - Sleep: a step before Wi-Fi stops ([`PRE_SLEEP_RANK`]) takes every share down; one after Wi-Fi starts again
//!     ([`POST_WAKE_RANK`]) mounts them again.
//!   - A WebDAV or FTP share's client that ends while its mount is up (a crash): the dead mount is taken down and the
//!     share tried again after retry_delay, with the client's reason as the error.
//!   - Start: what a session before left mounted is taken down, and each switched-on share is mounted again from its
//!     keys as they are now. Stop (the session ends): every share is taken down and every thimsy-sharefs client is
//!     stopped.
//!
//! Nothing per frame, and nothing at all while no share is switched on (OA-4 R3/R4: Nano hides the Network Shares row
//! unless the image has the marker network-shares, Cap::NetworkShares).

use std::collections::BTreeMap;
use std::os::fd::RawFd;

use thimsy_base::show;

use crate::core::module::{Context, Declarations, Module, SleepPhase, rank};
use crate::core::share_mounts::{
    self as core, Config, MAX_SHARES, Mounted, NetState, Planner, ShareError, ShareStep,
};
use crate::core::{Ms, NEVER};
use crate::io::share::{ShareEvent, ShareIo, SystemShareIo};

/// An attempt still running after this is killed (SMB connects time out within about 30 s, NFS's soft mounts with
/// timeo=100,retrans=2 within about a minute).
pub const ATTEMPT_TIMEOUT_MS: Ms = 90000;
/// How often the network is read while a share is switched on
pub const NET_POLL_MS: Ms = 5000;
/// Before Wi-Fi stops
pub const PRE_SLEEP_RANK: i32 = rank::WIFI - 50;
/// After Wi-Fi starts again
pub const POST_WAKE_RANK: i32 = rank::WAKE_WIFI + 50;

const SLEEP_STEP: &str = "unmount";
const WAKE_STEP: &str = "remount";

const PUMP_TIMER: i32 = 1;
const NET_TIMER: i32 = 2;
/// And the slot
const ATTEMPT_TIMER: i32 = 10;

fn attempt_timer(slot: usize) -> i32 {
    ATTEMPT_TIMER + slot as i32 // 4 at most
}

struct Running {
    pid: i32,
    id: u32,
}

pub struct Shares {
    io: Box<dyn ShareIo>,
    pub(super) planner: Planner,
    /// Each slot's attempt
    running: BTreeMap<usize, Running>,
    attempts: u32,
    /// The error key last written for each slot
    published: [&'static str; MAX_SHARES],
    net: NetState,
}

pub fn make() -> Box<dyn Module> {
    Box::new(Shares::new(Box::new(SystemShareIo::default())))
}

fn read(ctx: &Context, slot: usize) -> Config {
    Config::read(|key| ctx.value(key), slot)
}

fn slot_name(c: &Config) -> String {
    format!("share {} ({})", c.slot, show(&c.name))
}

impl Shares {
    pub fn new(io: Box<dyn ShareIo>) -> Self {
        Self {
            io,
            planner: Planner::new(false),
            running: BTreeMap::new(),
            attempts: 0,
            published: [""; MAX_SHARES],
            net: NetState::Unknown,
        }
    }

    /// Does what the planner says is due, publishes the errors, sets the next timer.
    fn pump(&mut self, ctx: &Context) {
        let now = ctx.now();
        let mut root_ready = false;
        for step in self.planner.due(now) {
            let config = match step {
                ShareStep::Mount(config) => config,
                ShareStep::Unmount { mount_point, .. } => {
                    self.take_down(ctx, &mount_point);
                    continue;
                }
            };
            let started = match root_ready {
                true => Ok(()),
                false => self.io.prepare_root(ctx),
            };
            root_ready = started.is_ok();
            let started = started.and_then(|()| self.start(ctx, &config));
            if let Err(why) = started {
                ctx.log(format!("{}: {why}", slot_name(&config)));
                self.planner
                    .mount_done(config.slot, Err(ShareError::Failed), now);
            }
        }
        self.publish(ctx);
        match self.planner.next_deadline() {
            NEVER => ctx.cancel_timer(PUMP_TIMER),
            next => ctx.set_timer(PUMP_TIMER, next.max(now)),
        }
    }

    fn take_down(&mut self, ctx: &Context, mount_point: &[u8]) {
        let folder = show(mount_point);
        ctx.log(match self.io.unmount(ctx, mount_point) {
            Ok(()) => format!("took down {folder}"),
            Err(why) => format!("cannot take down {folder}: {why}"),
        });
    }

    fn start(&mut self, ctx: &Context, c: &Config) -> Result<(), String> {
        self.attempts += 1;
        let (slot, id) = (c.slot, self.attempts);
        let spawn = |spec| {
            ctx.spawn_then::<Self>(spec, move |me, ctx, _, status| {
                let event = me.io.child_ended(ctx, slot, id, status);
                me.on_event(ctx, event);
            })
        };
        let pid = self.io.start_mount(ctx, c, id, &spawn);
        let pid = pid.ok_or("cannot start the mount")?;
        self.running.insert(c.slot, Running { pid, id });
        ctx.set_timer_in(attempt_timer(c.slot), ATTEMPT_TIMEOUT_MS);
        ctx.log(format!(
            "{}: connecting to {} {} ({})",
            slot_name(c),
            c.kind.name(),
            show(&c.host),
            show(&c.mount_point())
        ));
        Ok(())
    }

    fn poll_network(&mut self, ctx: &Context) {
        let net = self.io.network(ctx);
        if net != self.net {
            ctx.log(match net {
                NetState::Down => "no network: shares down until it is back",
                NetState::Up => "network up",
                NetState::Unknown => "network state unknown: shares try anyway",
            });
            self.net = net;
        }
        // Unknown (no /proc/net/route: fake hardware without one) counts as up: the attempt says more.
        self.planner.set_network(net != NetState::Down, ctx.now());
        if self.planner.any_enabled() {
            ctx.set_timer_in(NET_TIMER, NET_POLL_MS);
        } else {
            ctx.cancel_timer(NET_TIMER);
        }
        self.pump(ctx);
    }

    fn on_event(&mut self, ctx: &Context, event: Option<ShareEvent>) {
        match event {
            None => {}
            Some(ShareEvent::Done { slot, id, result }) => self.attempt_ended(ctx, slot, id, result),
            Some(ShareEvent::Lost {
                slot,
                mount_point,
                error,
            }) => {
                ctx.log(format!(
                    "share {slot}: thimsy-sharefs serving {} ended ({}), mounting it again",
                    show(&mount_point),
                    error.map_or("no reason given", ShareError::key)
                ));
                self.planner.lost(slot, &mount_point, error, ctx.now());
                self.pump(ctx);
            }
        }
    }

    fn attempt_ended(&mut self, ctx: &Context, slot: usize, id: u32, result: Mounted) {
        if self.running.get(&slot).is_none_or(|r| r.id != id) {
            return; // given up on already
        }
        self.running.remove(&slot);
        ctx.cancel_timer(attempt_timer(slot));
        self.planner.mount_done(slot, result, ctx.now());
        ctx.log(match result {
            Ok(()) => format!("share {slot} mounted"),
            Err(error) => format!(
                "share {slot} not mounted: {} (/run/thimsy/log/shares.log has the kernel's answers)",
                error.key()
            ),
        });
        self.pump(ctx);
    }

    /// After the planner's sleep(): the attempts ended here are not counted as failures.
    fn cancel_attempts(&mut self, ctx: &Context) {
        for (slot, running) in std::mem::take(&mut self.running) {
            self.io.cancel(running.pid);
            ctx.cancel_timer(attempt_timer(slot));
            self.planner
                .mount_done(slot, Err(ShareError::Failed), ctx.now());
        }
    }

    fn publish(&mut self, ctx: &Context) {
        for slot in 1..=MAX_SHARES {
            let error = self.planner.error(slot);
            let key = error.map_or("", ShareError::key);
            if self.published[slot - 1] == key {
                continue;
            }
            if error == Some(ShareError::Failed) && self.planner.name_taken(slot) {
                ctx.log(format!(
                    "share {slot} not mounted: another share has its name, and so its folder"
                ));
            }
            self.write_error(ctx, slot, key);
        }
    }

    /// "" removes the key (the store's rule), which Nano reads as no error.
    fn write_error(&mut self, ctx: &Context, slot: usize, key: &'static str) {
        ctx.set(&core::error_store_key(slot), key);
        self.published[slot - 1] = key;
    }
}

impl Module for Shares {
    fn name(&self) -> &'static str {
        "Shares"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .watch("persist.gammaos.share.")
            .sleep_step(SleepPhase::PreSuspend, PRE_SLEEP_RANK, SLEEP_STEP)
            .sleep_step(SleepPhase::PostWake, POST_WAKE_RANK, WAKE_STEP);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let fuse_client = self.io.fuse_client_available(ctx);
        self.planner = Planner::new(fuse_client);
        ctx.log(if fuse_client {
            "WebDAV and FTP shares: thimsy-sharefs"
        } else {
            "WebDAV and FTP shares: not on this image (no thimsy-sharefs or /dev/fuse)"
        });
        for slot in 1..=MAX_SHARES {
            let c = read(ctx, slot);
            if let Some(why) = c.problem(fuse_client).filter(|_| c.on()) {
                let name = slot_name(&c);
                ctx.log(format!(
                    "{name} is switched on but cannot be mounted: {why}"
                ));
            }
            self.planner.update(c, ctx.now());
        }
        // A session started again finds what the one before mounted. None of it is kept: the mount table does not say
        // which sign-in a mount was made with, nor for certain which server, and the keys may have changed since. A
        // WebDAV or FTP share's client is also not this session's to watch (it ends once the kernel lets go of its
        // mount). Each switched-on share is mounted again from its keys, as Android's daemon reads them when init
        // starts it again; Nano and the game were ended with the session before, so nobody is reading from the shares.
        for mount_point in core::shares_in_mount_info(&self.io.mount_info(ctx)) {
            let folder = show(&mount_point);
            ctx.log(format!("taking down {folder}, mounted by a session before"));
            self.planner.stray(mount_point);
        }
        // This boot's errors start empty (a session before may have left some).
        for slot in 1..=MAX_SHARES {
            self.write_error(ctx, slot, "");
        }
        if self.planner.any_enabled() {
            self.poll_network(ctx); // pumps
        } else {
            self.pump(ctx);
        }
        true
    }

    fn stop(&mut self, ctx: &Context) {
        self.planner.sleep(); // every share down
        self.cancel_attempts(ctx);
        for step in self.planner.due(ctx.now()) {
            if let ShareStep::Unmount { mount_point, .. } = step
                && let Err(why) = self.io.unmount(ctx, &mount_point)
            {
                ctx.log(format!("cannot take down {}: {why}", show(&mount_point)));
            }
        }
        self.io.stop_clients(ctx);
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, _value: &[u8]) {
        let Some(slot) = core::slot_of_key(key) else {
            return;
        };
        let was_on = self.planner.any_enabled();
        self.planner.update(read(ctx, slot), ctx.now());
        if let Some(attempt) = self.running.get(&slot)
            && self.planner.take_outdated_attempt(slot)
        {
            // It connects with the old keys, which can take over a minute. Its end (attempt_ended, once the child is
            // reaped) starts the next one.
            ctx.log(format!(
                "share {slot}: edited while it connects, starting over"
            ));
            self.io.cancel(attempt.pid);
        }
        if self.planner.any_enabled() && !was_on {
            // The first share switched on: watch the network (pumps).
            self.poll_network(ctx);
            return;
        }
        if !self.planner.any_enabled() {
            ctx.cancel_timer(NET_TIMER);
        }
        self.pump(ctx);
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        match id {
            PUMP_TIMER => self.pump(ctx),
            NET_TIMER => self.poll_network(ctx),
            _ => {
                let slot = usize::try_from(id - ATTEMPT_TIMER).unwrap_or(0);
                let Some(attempt) = self.running.remove(&slot) else {
                    return;
                };
                let seconds = ATTEMPT_TIMEOUT_MS / 1000;
                ctx.log(format!(
                    "share {slot}: no answer after {seconds} s, giving up this attempt"
                ));
                self.io.cancel(attempt.pid);
                self.planner
                    .mount_done(slot, Err(ShareError::Unreachable), ctx.now());
                self.pump(ctx);
            }
        }
    }

    fn on_sleep_step(&mut self, ctx: &Context, phase: SleepPhase, id: &str) {
        match (phase, id) {
            (SleepPhase::PreSuspend, SLEEP_STEP) => {
                // Down before Wi-Fi stops: a share whose server went away while the device slept would otherwise hold
                // whatever touched it after the wake. A lazy unmount does not wait.
                self.planner.sleep();
                self.cancel_attempts(ctx); // tried again at the wake
                self.pump(ctx);
            }
            (SleepPhase::PostWake, WAKE_STEP) => {
                self.planner.wake(ctx.now());
                if self.planner.any_enabled() {
                    self.poll_network(ctx);
                } else {
                    self.pump(ctx);
                }
            }
            _ => {}
        }
    }

    /// A thimsy-sharefs client's status (io/share.rs)
    fn on_fd_ready(&mut self, ctx: &Context, fd: RawFd, _id: i32) {
        let event = self.io.fd_ready(ctx, fd);
        self.on_event(ctx, event);
    }
}
