// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Shares module with a fake system side and a temporary config store: the error keys it publishes, an attempt that
//! never answers, the sleep steps, a WebDAV share and its client's loss. core/tests/share_mounts.rs has its rules,
//! io/tests/share.rs the device's own system side.

use std::cell::{Cell, RefCell};
use std::os::fd::RawFd;
use std::rc::Rc;

use thimsy_base::process::Status;

use crate::core::NEVER;
use crate::core::module::{Context, SleepPhase, SpawnSpec, rank};
use crate::core::share_mounts::*;
use crate::io::proc::{Start, exit_code as exit_code_of};
use crate::io::share::{ShareEvent, ShareIo};
use crate::modules::shares::{ATTEMPT_TIMEOUT_MS, NET_POLL_MS, Shares};
use crate::testing::{Rig, hex, text};

struct State {
    root_ok: Cell<bool>,
    can_start: Cell<bool>,
    fuse: Cell<bool>,
    clients_stopped: Cell<u32>,
    ready: Cell<u32>,
    roots: Cell<u32>,
    net_reads: Cell<u32>,
    info: RefCell<Vec<u8>>,
    net: Cell<NetState>,
    /// Each attempt's share and number
    starts: RefCell<Vec<(Config, u32)>>,
    /// The attempt whose client serves its mount
    serving: Cell<Option<u32>>,
    cancelled: RefCell<Vec<i32>>,
    unmounts: RefCell<Vec<String>>,
}

impl Default for State {
    fn default() -> Self {
        Self {
            root_ok: Cell::new(true),
            can_start: Cell::new(true),
            fuse: Cell::default(),
            clients_stopped: Cell::default(),
            ready: Cell::default(),
            roots: Cell::default(),
            net_reads: Cell::default(),
            info: RefCell::default(),
            net: Cell::new(NetState::Up),
            starts: RefCell::default(),
            serving: Cell::default(),
            cancelled: RefCell::default(),
            unmounts: RefCell::default(),
        }
    }
}

/// Where a client says that it reached its server.
const STATUS_FD: RawFd = 1000;

struct FakeShareIo(Rc<State>);

impl ShareIo for FakeShareIo {
    fn prepare_root(&mut self, _: &Context) -> Result<(), String> {
        self.0.roots.set(self.0.roots.get() + 1);
        match self.0.root_ok.get() {
            true => Ok(()),
            false => Err("no /mnt/shares".into()),
        }
    }
    fn mount_info(&self, _: &Context) -> Vec<u8> {
        self.0.info.borrow().clone()
    }
    fn start_mount(&mut self, ctx: &Context, c: &Config, id: u32, start: Start) -> Option<i32> {
        if !self.0.can_start.get() {
            return None;
        }
        self.0.starts.borrow_mut().push((c.clone(), id));
        if c.kind.uses_fuse_client() {
            ctx.watch_fd(STATUS_FD, 1, false);
        }
        start(SpawnSpec::new(["thimsy-share-mount"]))
    }
    fn child_ended(
        &mut self,
        _: &Context,
        slot: usize,
        id: u32,
        status: Status,
    ) -> Option<ShareEvent> {
        let result = result_of_exit(exit_code_of(status));
        if self.0.serving.get() != Some(id) {
            return Some(ShareEvent::Done { slot, id, result });
        }
        let starts = self.0.starts.borrow();
        let (config, _) = starts.iter().find(|(_, started)| *started == id)?;
        Some(ShareEvent::Lost {
            slot,
            mount_point: config.mount_point(),
            error: result.err(),
        })
    }
    fn cancel(&mut self, pid: i32) {
        self.0.cancelled.borrow_mut().push(pid);
    }
    fn unmount(&mut self, _: &Context, mount_point: &[u8]) -> Result<(), String> {
        self.0.unmounts.borrow_mut().push(text(mount_point));
        Ok(())
    }
    fn fuse_client_available(&self, _: &Context) -> bool {
        self.0.fuse.get()
    }
    /// The client reached its server, and its share is mounted.
    fn fd_ready(&mut self, _: &Context, _: RawFd) -> Option<ShareEvent> {
        self.0.ready.set(self.0.ready.get() + 1);
        let starts = self.0.starts.borrow();
        let (config, id) = starts.last()?;
        self.0.serving.set(Some(*id));
        Some(ShareEvent::Done {
            slot: config.slot,
            id: *id,
            result: Ok(()),
        })
    }
    fn stop_clients(&mut self, _: &Context) {
        self.0.clients_stopped.set(self.0.clients_stopped.get() + 1);
    }
    fn network(&self, _: &Context) -> NetState {
        self.0.net_reads.set(self.0.net_reads.get() + 1);
        self.0.net.get()
    }
}

struct SharesRig {
    rig: Rig,
    io: Rc<State>,
}

impl std::ops::Deref for SharesRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

const NAS: &str = "/mnt/shares/NAS";

impl SharesRig {
    /// Not started yet.
    fn new() -> Self {
        let io = Rc::<State>::default();
        let module = Shares::new(Box::new(FakeShareIo(Rc::clone(&io))));
        Self {
            rig: Rig::of(Box::new(module), "{}"),
            io,
        }
    }

    fn started() -> Self {
        let r = Self::new();
        r.start();
        r
    }

    /// Started, and the share NAS switched on: its first attempt runs.
    fn connecting() -> Self {
        let r = Self::started();
        r.enable_nas();
        r.host.persist_changed();
        r.advance(SETTLE_MS);
        assert_eq!(r.starts(), 1);
        r
    }

    /// The same, and mounted.
    fn mounted() -> Self {
        let r = Self::connecting();
        r.done(0, Ok(()));
        r
    }

    fn set_slot(&self, slot: usize, fields: &[(&str, &str)]) {
        for (field, value) in fields {
            self.set(&slot_key(slot, field), value);
        }
    }

    fn enable_nas(&self) {
        self.set_slot(
            1,
            &[
                ("name", "NAS"),
                ("type", "smb"),
                ("host", "192.168.1.10"),
                ("path", "media"),
                ("user", "kris"),
                ("pass", &hex("pw")),
                ("enabled", "1"),
            ],
        );
    }

    fn enable_dav(&self) {
        self.set_slot(
            3,
            &[
                ("name", "Dav"),
                ("type", "webdav"),
                ("host", "nas"),
                ("port", "5006"),
                ("path", "dav"),
                ("user", "kris"),
                ("pass", &hex("pw")),
                ("tls", "1"),
                ("enabled", "1"),
            ],
        );
    }

    fn error_of(&self, slot: usize) -> String {
        self.value(&error_store_key(slot))
    }

    /// How often an attempt was started.
    fn starts(&self) -> usize {
        self.io.starts.borrow().len()
    }

    /// The share of the n-th attempt, 0 first.
    fn config(&self, n: usize) -> Config {
        self.io.starts.borrow()[n].0.clone()
    }

    /// The n-th attempt's child ends.
    fn done(&self, n: usize, result: Mounted) {
        assert!(self.finish(n, exit_code(result)));
    }

    fn is_mounted(&self, slot: usize) -> bool {
        self.host.look(|m: &Shares| m.planner.mounted(slot))
    }

    fn unmounts(&self) -> Vec<String> {
        self.io.unmounts.borrow().clone()
    }
}

#[test]
fn declares_its_keys_and_sleep_steps() {
    let r = SharesRig::started();
    assert_eq!(r.host.names(), ["Shares"]);
    assert!(r.host.watches_persist_keys());
    let steps = r.host.sleep_steps();
    let ranks = |phase| -> Vec<i32> {
        let of_phase = steps.iter().filter(|s| s.phase == phase);
        of_phase.map(|s| s.rank).collect()
    };
    let (pre, post) = (ranks(SleepPhase::PreSuspend), ranks(SleepPhase::PostWake));
    assert!(matches!(pre[..], [r] if r < rank::WIFI), "{pre:?}");
    assert!(matches!(post[..], [r] if r > rank::WAKE_WIFI), "{post:?}");
    // No share switched on: no timer, no network reads.
    assert_eq!(r.host.next_deadline(), NEVER);
    assert_eq!(r.io.net_reads.get(), 0);
}

#[test]
fn mounts_an_enabled_share_and_reports_its_errors() {
    let r = SharesRig::started();
    r.enable_nas();
    r.host.persist_changed();
    assert_eq!(r.io.net_reads.get(), 1); // the first share switched on: the network is watched
    assert_eq!(r.starts(), 0);
    r.advance(SETTLE_MS);
    assert_eq!(r.starts(), 1);
    assert_eq!(r.io.roots.get(), 1);
    let c = r.config(0);
    assert_eq!(text(c.mount_point()), NAS);
    assert_eq!(c.password.as_deref(), Some(&b"pw"[..]));
    assert_eq!(c.user, b"kris");
    // Refused: Nano's list shows "Sign-in refused".
    r.done(0, Err(ShareError::SignIn));
    assert_eq!(r.error_of(1), "signin");
    let error = r.host.look(|m: &Shares| m.planner.error(1));
    assert_eq!(error, Some(ShareError::SignIn));
    r.advance(4000);
    assert_eq!(r.starts(), 1);
    r.advance(1000); // 5 s after the failure
    assert_eq!(r.starts(), 2);
    r.done(1, Ok(()));
    assert_eq!(r.error_of(1), "");
    assert!(r.is_mounted(1));
    // Switched off: taken down.
    r.set(&slot_key(1, "enabled"), "0");
    r.host.persist_changed();
    assert_eq!(r.unmounts(), [NAS]);
    assert_eq!(r.error_of(1), "");
}

#[test]
fn a_read_only_restart_read_as_one_change_mounts_again() {
    let r = SharesRig::connecting();
    assert!(!r.config(0).read_only);
    r.done(0, Ok(()));
    // Nano's Read Only toggle on a mounted share: ro, then enabled 0 and 1, all before the session reads the persist
    // file once.
    r.set_slot(1, &[("ro", "1"), ("enabled", "0"), ("enabled", "1")]);
    r.host.persist_changed();
    assert_eq!(r.unmounts(), [NAS]);
    assert_eq!(r.starts(), 1);
    r.advance(SETTLE_MS);
    assert_eq!(r.starts(), 2);
    assert!(r.config(1).read_only);
    assert_eq!(text(r.config(1).mount_point()), NAS);
}

/// Nano's edit of a connected share: enabled 0, the keys, enabled 1.
#[test]
fn an_edit_of_a_connected_share_connects_to_the_new_server() {
    let r = SharesRig::mounted();
    // Read in the middle of the edit: the share is off, and nothing connects with half of it.
    r.set_slot(1, &[("enabled", "0"), ("host", "192.168.1.11")]);
    r.host.persist_changed();
    assert_eq!(r.unmounts(), [NAS]);
    r.advance(5000);
    assert_eq!(r.starts(), 1);
    r.set_slot(1, &[("pass", &hex("newpw")), ("enabled", "1")]);
    r.host.persist_changed();
    r.advance(SETTLE_MS);
    assert_eq!(r.starts(), 2);
    assert_eq!(r.config(1).host, b"192.168.1.11");
    assert_eq!(r.config(1).password.as_deref(), Some(&b"newpw"[..]));
    // The new server refuses it: the usual error, and no password in the log.
    r.done(1, Err(ShareError::SignIn));
    assert_eq!(r.error_of(1), "signin");
    assert!(!r.logged("newpw"));
    assert!(!r.logged(&hex("newpw")));
    assert_eq!(r.unmounts().len(), 1);
}

/// The address is corrected while the wrong one is still being tried, which can take over a minute.
#[test]
fn an_edit_ends_the_attempt_with_the_old_keys() {
    let r = SharesRig::connecting();
    r.set_slot(1, &[("host", "192.168.1.11"), ("user", "guest")]);
    r.host.persist_changed();
    assert_eq!(*r.io.cancelled.borrow(), r.pids()); // once, for both keys
    r.advance(5000);
    assert_eq!(r.starts(), 1); // not before the old attempt is gone
    r.done(0, Err(ShareError::Failed));
    assert_eq!(r.error_of(1), "");
    r.advance(SETTLE_MS);
    assert_eq!(r.starts(), 2);
    assert_eq!(r.config(1).host, b"192.168.1.11");
    assert_eq!(r.config(1).user, b"guest");
    r.done(1, Ok(()));
    assert!(r.is_mounted(1));
}

/// Its late end changes nothing, nor when it comes while the next attempt runs (a child the kernel was slow to end).
#[test]
fn an_attempt_that_never_ends_is_given_up() {
    for ends_during_the_next in [false, true] {
        let r = SharesRig::connecting();
        r.advance(ATTEMPT_TIMEOUT_MS);
        assert_eq!(*r.io.cancelled.borrow(), r.pids());
        assert_eq!(r.error_of(1), "unreachable");
        if !ends_during_the_next {
            r.done(0, Ok(()));
            assert!(!r.is_mounted(1));
        }
        r.advance(5000);
        assert_eq!(r.starts(), 2);
        if ends_during_the_next {
            r.done(0, Ok(()));
            assert!(!r.is_mounted(1));
        }
        assert!(r.host.look(|m: &Shares| m.planner.busy(1)));
        r.done(1, Ok(()));
        assert!(r.is_mounted(1));
    }
}

#[test]
fn a_mount_that_cannot_start_is_tried_again() {
    let r = SharesRig::started();
    r.io.can_start.set(false);
    r.enable_nas();
    r.host.persist_changed();
    r.advance(SETTLE_MS);
    assert_eq!(r.error_of(1), "failed");
    assert!(r.logged("cannot start the mount"));
    r.io.can_start.set(true);
    r.advance(5000);
    assert_eq!(r.starts(), 1);
    r.done(0, Ok(()));
    assert_eq!(r.error_of(1), "");
}

#[test]
fn two_shares_of_one_name() {
    let r = SharesRig::started();
    r.enable_nas();
    r.set_slot(
        2,
        &[
            ("name", "NAS"),
            ("type", "nfs"),
            ("host", "nas"),
            ("path", "/e"),
            ("enabled", "1"),
        ],
    );
    r.host.persist_changed();
    r.advance(SETTLE_MS);
    assert_eq!(r.starts(), 1);
    assert_eq!(r.config(0).slot, 1);
    r.done(0, Ok(()));
    assert_eq!(r.error_of(1), "");
    assert_eq!(r.error_of(2), "failed");
    assert!(r.logged("share 2 not mounted: another share has its name"));
    // The second is switched off: the first's mount is not touched.
    r.set(&slot_key(2, "enabled"), "0");
    r.host.persist_changed();
    assert!(r.unmounts().is_empty());
    assert!(r.is_mounted(1));
    assert_eq!(r.error_of(2), "");
}

#[test]
fn no_root_no_mount() {
    let r = SharesRig::started();
    r.io.root_ok.set(false);
    r.enable_nas();
    r.host.persist_changed();
    r.advance(SETTLE_MS);
    assert_eq!(r.starts(), 0);
    assert_eq!(r.error_of(1), "failed");
    assert!(r.logged("no /mnt/shares"));
}

#[test]
fn the_network_and_sleep() {
    let r = SharesRig::mounted();
    // Wi-Fi lost: down at the next read, unreachable.
    r.io.net.set(NetState::Down);
    r.advance(NET_POLL_MS);
    assert_eq!(r.unmounts(), [NAS]);
    assert_eq!(r.error_of(1), "unreachable");
    r.advance(60000);
    assert_eq!(r.starts(), 1);
    // Back: mounted again.
    r.io.net.set(NetState::Up);
    r.advance(NET_POLL_MS);
    assert_eq!(r.starts(), 2);
    assert_eq!(r.error_of(1), "");
    r.done(1, Ok(()));
    // Sleep: down before Wi-Fi stops; up after the wake.
    r.sleep_steps(SleepPhase::PreSuspend);
    assert_eq!(r.unmounts().len(), 2);
    assert!(!r.is_mounted(1));
    r.sleep_steps(SleepPhase::PostWake);
    assert_eq!(r.starts(), 3);
}

/// The mount at the share's own folder is the server the share had before it was edited.
#[test]
fn mounts_from_a_session_before_are_mounted_again() {
    let r = SharesRig::new();
    *r.io.info.borrow_mut() = b"22 1 179:3 / / ro - erofs /dev/root ro\n\
        60 22 0:50 / /mnt/shares rw - tmpfs thimsy-shares rw\n\
        61 60 0:51 / /mnt/shares/NAS rw - cifs //192.168.1.9/media rw\n\
        62 60 0:52 / /mnt/shares/Old rw - cifs //x/y rw\n"
        .to_vec();
    r.enable_nas();
    r.start();
    assert!(!r.is_mounted(1));
    assert_eq!(r.unmounts(), [NAS, "/mnt/shares/Old"]);
    r.advance(SETTLE_MS);
    assert_eq!(r.starts(), 1);
    assert_eq!(r.config(0).host, b"192.168.1.10");
    assert_eq!(text(r.config(0).mount_point()), NAS);
}

#[test]
fn stale_errors_are_cleared_at_start_and_a_webdav_share_fails() {
    let r = SharesRig::new();
    r.set(&error_store_key(3), "signin");
    let dav = [
        ("name", "Dav"),
        ("type", "webdav"),
        ("host", "nas"),
        ("enabled", "1"),
    ];
    r.set_slot(2, &dav);
    r.start();
    assert_eq!(r.error_of(3), "");
    assert_eq!(r.error_of(2), "failed"); // WebDAV needs thimsy-sharefs (WEBDAV)
    r.advance(60000);
    assert_eq!(r.starts(), 0);
    assert!(r.logged("thimsy-sharefs"));
}

#[test]
fn a_webdav_share_goes_to_the_client_and_a_loss_mounts_it_again() {
    let r = SharesRig::new();
    r.io.fuse.set(true);
    r.start();
    assert!(r.host.look(|m: &Shares| m.planner.has_fuse_client()));
    assert!(r.logged("WebDAV and FTP shares: thimsy-sharefs"));
    r.enable_dav();
    r.host.persist_changed();
    r.advance(SETTLE_MS);
    assert_eq!(r.starts(), 1);
    let c = r.config(0);
    assert_eq!(c.kind, Kind::Webdav);
    assert!(c.use_tls);
    assert_eq!(c.password.as_deref(), Some(&b"pw"[..]));
    assert_eq!(text(c.mount_point()), "/mnt/shares/Dav");
    // Its status pipe goes to the system side.
    r.host.fd_ready(-1); // a descriptor nobody watches: nothing
    assert_eq!(r.io.ready.get(), 0);
    r.host.fd_ready(STATUS_FD);
    assert!(r.is_mounted(3));
    assert_eq!(r.error_of(3), "");
    // The client crashed: the dead mount comes down and the share is mounted again after 5 s.
    r.done(0, Ok(()));
    assert_eq!(r.unmounts(), ["/mnt/shares/Dav"]);
    assert_eq!(r.error_of(3), "failed");
    assert!(r.logged("thimsy-sharefs serving /mnt/shares/Dav ended"));
    r.advance(4999);
    assert_eq!(r.starts(), 1);
    r.advance(1);
    assert_eq!(r.starts(), 2);
    r.host.fd_ready(STATUS_FD);
    assert_eq!(r.error_of(3), "");
    // The session stops: the clients are stopped too.
    r.host.stop();
    assert_eq!(r.io.clients_stopped.get(), 1);
}

#[test]
fn an_ftp_share_without_the_client_fails() {
    let r = SharesRig::new();
    let ftp = [
        ("name", "Ftp"),
        ("type", "ftp"),
        ("host", "nas"),
        ("enabled", "1"),
    ];
    r.set_slot(4, &ftp);
    r.start();
    assert!(r.logged("not on this image"));
    assert_eq!(r.error_of(4), "failed");
    r.advance(60000);
    assert_eq!(r.starts(), 0);
}
