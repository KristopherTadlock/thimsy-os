// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The card for a launch: a kept game's own lease of a screen (this module is the lessor, the card's master), what
//! programs leave on the planes, and the file that keeps the launcher's last picture up.

use std::os::fd::{AsRawFd, OwnedFd};
use std::rc::Rc;

use thimsy_base::kms::{self, Card, Changed, Device};
use thimsy_base::sys::{code, strerror};
use thimsy_base::{path, show};

use super::*;
use crate::modules::dual_screen::CARD_PATH;

/// "1" while Nano's home draws on the card (nano/NanoMenuDrm.cpp, drmEarlySplash and drmStop).
pub const NANO_ON_CARD_KEY: &str = "sys.gammaos.nano.drm_active";
/// "1" once a launch is over: the picture on the screen (the launcher's last, CU-ARCD-19) is for the Nano that comes,
/// which goes on from it and clears the key (nano/platform/linux/display/Display.h kLeftPictureKey).
pub const LEFT_PICTURE_KEY: &str = "sys.thimsy.launch.picture";
/// How long the picture waits for that Nano.
pub const LEFT_PICTURE_MS: Ms = 10_000;

/// A display lease that this module gave a kept game
pub(super) struct Lease {
    pub fd: Rc<OwnedFd>,
    lessee: u32,
}

pub(super) enum NoLease {
    /// The screen it is asked for is not connected any more.
    Gone(String),
    Failed(String),
}

impl NoLease {
    pub(super) fn why(self) -> String {
        match self {
            Self::Gone(why) | Self::Failed(why) => why,
        }
    }
}

impl From<String> for NoLease {
    fn from(why: String) -> Self {
        Self::Failed(why)
    }
}

/// A connector that the device's own screen is on (DSI, eDP, LVDS, DPI), by the kernel's name for it.
pub fn built_in_connector(name: &str) -> bool {
    let kinds = ["DSI-", "eDP-", "LVDS-", "DPI-"];
    kinds.iter().any(|kind| name.starts_with(kind))
}

/// A launch's default output: the built-in screen, whatever else is plugged in; else a connected one, else the first.
fn default_output(card: &Card) -> Option<&str> {
    let rank = |c: &kms::Connector| match c.connected {
        true => 1 + i32::from(built_in_connector(&c.name)),
        false => 0,
    };
    // The first of the best: max_by_key gives the last.
    let best = card.connectors.iter().rev().max_by_key(|c| rank(c));
    best.map(|c| &*c.name)
}

impl Launch {
    /// The card while this module is its master
    fn device(&self) -> Option<Device<'_>> {
        self.card.as_ref().map(|card| Device {
            fd: card.as_raw_fd(),
            io: &*self.io.ioctl,
        })
    }

    /// Nano has the card. The session opens it too, and keeps it open. Nano leaves its last picture ("Starting...") on
    /// the screen when it goes for a launch, and the kernel takes that off and puts its console there as the card's
    /// last file closes (drm_lastclose); Joey64 is then seconds from its first frame. This file is not the master and
    /// must not become it, or no program could light the screen: with Nano there it is not, and it is dropped in case
    /// Nano has just gone. It keeps the launcher's last picture up on the way home as well ([`Self::nano_back`]).
    pub(super) fn hold_card(&mut self, ctx: &Context) {
        if self.held.is_some() {
            return;
        }
        let Ok(card) = (self.io.open)(&ctx.path(CARD_PATH)) else {
            return; // no card here
        };
        let _ = kms::drop_master(Device {
            fd: card.as_raw_fd(),
            io: &*self.io.ioctl,
        });
        self.held = Some(card);
    }

    /// The launch is over and Nano comes back (Context::launch_ended). The card stays open: its last close would take
    /// the picture off that Nano goes on from.
    pub(super) fn nano_back(&self, ctx: &Context) {
        // Without the file the kernel's console is on the screen by now.
        if self.held.is_some() {
            set(ctx, LEFT_PICTURE_KEY, "1");
            ctx.set_timer_in(TIMER_PICTURE, LEFT_PICTURE_MS);
        }
        ctx.launch_ended();
    }

    /// No Nano came for the picture, and a dark screen is better than a launcher that answers nothing. The kernel's
    /// console comes as the card's last file closes: this one, unless a parked game has its own.
    pub(super) fn drop_picture(&mut self, ctx: &Context) {
        if get(ctx, LEFT_PICTURE_KEY) != b"1" {
            return; // Nano has it
        }
        set(ctx, LEFT_PICTURE_KEY, "");
        if self.phase != Phase::Idle {
            return;
        }
        ctx.kmsg("Nano did not come for the launcher's last picture: it is taken off the screen");
        self.screens_off(ctx);
        self.held = None;
    }

    /// Leases a screen to the active launch: `output`, or the built-in screen when it is empty. With `connected`, one
    /// that is named and not connected gets no lease.
    pub(super) fn take_lease(
        &mut self,
        ctx: &Context,
        output: &[u8],
        connected: bool,
    ) -> Result<(), NoLease> {
        self.drop_card(ctx);
        let card = (self.io.open)(&ctx.path(CARD_PATH))
            .map_err(|e| format!("cannot open {CARD_PATH}: {}", strerror(code(&e))))?;
        self.card = Some(card);
        match self.lease(output, connected) {
            Ok((lease, connector)) => {
                ctx.log(format!(
                    "launch {}: {connector} leased to the game (lessee {})",
                    self.active.n, lease.lessee
                ));
                self.active.lease = Some(lease);
                Ok(())
            }
            Err(why) => {
                self.drop_card(ctx);
                Err(why)
            }
        }
    }

    /// Takes the open card's master and makes the lease; with the connector's name.
    fn lease(&self, output: &[u8], connected: bool) -> Result<(Lease, String), NoLease> {
        let device = self.device().ok_or_else(|| "no card".to_owned())?;
        kms::set_master(device).map_err(|e| e.text)?;
        let card = kms::read_card(device).map_err(|e| e.text)?;
        let output = show(output);
        let output = match &*output {
            "" => default_output(&card).ok_or_else(|| "the card has no connector".to_owned())?,
            name if connected && !card.connector(name).is_some_and(|c| c.connected) => {
                return Err(NoLease::Gone(format!("{name} is not connected any more")));
            }
            name => name,
        };
        let sets = kms::plan_leases(&card, &[output])?;
        let set = sets.first().ok_or_else(|| "no screen".to_owned())?;
        let (fd, lessee) = kms::create_lease(device, &set.objects()).map_err(|e| e.text)?;
        let fd = Rc::new(fd);
        Ok((Lease { fd, lessee }, set.connector.clone()))
    }

    /// Revokes the active launch's lease, puts upright what its program left turned (a parked one still has its picture
    /// on the plane), drops master and closes the card, so Nano can take it.
    pub(super) fn release_lease(&mut self, ctx: &Context) {
        if let Some(lease) = &self.active.lease
            && let Some(card) = self.device()
        {
            if let Err(e) = kms::revoke_lease(card, lease.lessee) {
                ctx.log(e.text);
            }
            self.upright_planes(ctx);
        }
        self.active.lease = None;
        self.drop_card(ctx);
    }

    /// Drops master and closes the card.
    fn drop_card(&mut self, ctx: &Context) {
        if let Some(card) = self.device()
            && let Err(e) = kms::drop_master(card)
        {
            ctx.log(e.text);
        }
        self.card = None;
    }

    /// Runs `work` with the card open and this module its master: the one it holds, else one opened for it. Not while
    /// Dual Screen's module holds the card: it does this as it gives its leases back.
    fn as_master(&mut self, ctx: &Context, work: impl FnOnce(Device)) {
        if self.active.spec.display != "kms" || self.active.given.is_some() {
            return;
        }
        let mine = self.card.is_none();
        if mine {
            self.card = (self.io.open)(&ctx.path(CARD_PATH)).ok(); // None: no card here
            if let Some(Err(e)) = self.device().map(kms::set_master) {
                let why = e.text;
                ctx.log(format!("the display's planes are not looked at: {why}"));
                self.card = None;
            }
        }
        if let Some(card) = self.device() {
            work(card);
        }
        if mine {
            self.drop_card(ctx);
        }
    }

    /// The planes that a program left turned put upright, for whoever draws next (thimsy_base::kms).
    pub(super) fn upright_planes(&mut self, ctx: &Context) {
        self.as_master(ctx, |card| {
            said(ctx, kms::upright_planes(card), |plane| {
                format!("plane {plane} was left turned: off and upright again")
            });
        });
    }

    /// The launcher's picture off, where another program comes and not Nano.
    pub(super) fn overlay_planes_off(&mut self, ctx: &Context) {
        self.as_master(ctx, |card| launcher_off(ctx, card));
    }

    /// Everything off that is on a screen, where no program is left to draw.
    fn screens_off(&mut self, ctx: &Context) {
        self.as_master(ctx, |card| {
            launcher_off(ctx, card); // first: a driver may refuse to turn a CRTC off under one
            let crtcs = match kms::read_card(card) {
                Ok(card) => card.crtcs,
                Err(e) => return ctx.log(e.text),
            };
            for crtc in crtcs {
                let off = kms::crtc_lit(card, crtc).and_then(|lit| match lit {
                    true => kms::crtc_off(card, crtc),
                    false => Ok(()),
                });
                if let Err(e) = off {
                    ctx.log(e.text);
                }
            }
        });
    }
}

/// Logs what was changed on the planes, after what failed.
fn said(ctx: &Context, (planes, result): Changed, line: impl Fn(u32) -> String) {
    if let Err(e) = result {
        ctx.log(e.text);
    }
    for plane in planes {
        ctx.log(line(plane));
    }
}

fn launcher_off(ctx: &Context, card: Device) {
    said(ctx, kms::overlay_planes_off(card), |plane| {
        format!("plane {plane} still showed the launcher: off")
    });
}

/// The card for this module's own use (read-write, closed at an exec)
pub(super) fn open_card(card: &[u8]) -> io::Result<OwnedFd> {
    let mut options = OpenOptions::new();
    options.read(true).write(true);
    options.open(path(card)).map(OwnedFd::from)
}
