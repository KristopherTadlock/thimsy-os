// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The DualScreen module (DUAL-1, DECISIONS.md CU-DUAL; core/dual_screen.rs has the rule): display leases for Dual
//! Screen with a monitor.
//!
//!   - It probes whether leases work on the card (sys.thimsy.display.leases): at its start when Nano is not running,
//!     else at the first launch, once Nano has let go of the card. The probe takes the card's master, leases one output
//!     and revokes it, then drops master. A card that another holds or that cannot be opened yet is no answer: the key
//!     stays unset and the launch tries.
//!   - It publishes Cap::DualScreen (sys.thimsy.display.dual) and, while the screens are arranged as Dual Screen,
//!     sys.gammaos.display.main_now.
//!   - At a launch arranged so (Module::launch_fds), for a KMS game that takes the plane hook (whose open() turns
//!     /dev/dri/card* into the lease: libthimsy-plane's lease.c), it takes the card's master and makes two leases with
//!     kms::plan_leases: the main screen's for the game, the second screen's for the overlay (thimsy-stage passes it
//!     on). It stays master, the lessor, until the launch ends (on_launch_ended): then it revokes both and drops
//!     master, before Nano is started again and takes the card back. A game without the hook, or a Wayland one, runs as
//!     it would on one screen (the card as it is, no leases); so does a launch whose hook will not run, by
//!     ShaderPreload's own rule (safe mode, or no hook copy installed for the game's ABI).
//!
//! How it opens and drives the card is given to it ([`DualScreenIo`]), so the tests run it on a fake card.

use std::fs::OpenOptions;
use std::io;
use std::os::fd::{AsRawFd, OwnedFd};
use std::rc::Rc;

use thimsy_base::kms::{self, Device, Ioctl, Kernel};
use thimsy_base::show;
use thimsy_base::sys::{self, EBUSY};
use thimsy_base::uevent::Uevent;

use super::display_route::{connected_connectors, is_hotplug, listed_outputs, settle_time};
use super::shader_preload;
use crate::core::Ms;
use crate::core::display_route::{DISPLAY_PANEL, KEY_DISPLAY_CONNECTED, KEY_DISPLAY_MODE};
use crate::core::dual_screen::*;
use crate::core::module::{
    Answer, Context, Declarations, Env, GameInfo, LaunchFd, LaunchFdFor, Module, Request,
};

const TIMER_SETTLE: i32 = 1;
const TIMER_MAIN_TRIAL: i32 = 2;

const GAME_PID_KEY: &str = "sys.thimsy.game.pid";

/// The card it opens, under the session's root (Context::path): the one the plane hook answers with the game's lease.
pub const CARD_PATH: &str = "/dev/dri/card0";

const ENV_OUTPUT: &str = "THIMSY_OUTPUT";

pub type Open = Box<dyn Fn(&[u8]) -> io::Result<OwnedFd>>;

pub struct DualScreenIo {
    /// Opens the card (read-write, close-on-exec).
    pub open: Open,
    pub ioctl: Rc<dyn Ioctl>,
    /// Nano draws its home on two screens (DUAL-1b2). Until it does, Cap::DualScreen stays off and the screens are
    /// never arranged as Dual Screen.
    pub nano_two_screens: bool,
}

pub fn make() -> Box<dyn Module> {
    let open = |path: &[u8]| {
        let mut options = OpenOptions::new();
        options.read(true).write(true);
        options.open(thimsy_base::path(path)).map(OwnedFd::from)
    };
    make_with(DualScreenIo {
        open: Box::new(open),
        ioctl: Rc::new(Kernel),
        // Nano draws on two screens: at the home (DUAL-1b2, CU-DUAL-9) and in the overlay over a game, on the second
        // screen's lease (DUAL-1b3, CU-DUAL-12). With it on, Cap::DualScreen follows the card and device.json
        // (CU-DUAL-6, CU-DUAL-13).
        nano_two_screens: true,
    })
}

pub fn make_with(io: DualScreenIo) -> Box<dyn Module> {
    Box::new(DualScreen {
        io,
        listed: Vec::new(),
        settle: 0,
        two_panels: false,
        published: DualArrangement::default(),
        panels_published: PanelArrangement::default(),
        card: None,
        leases: Vec::new(),
        told: Vec::new(),
        main_panel: None,
        trial_open: false,
        launched: false,
        at_launch: None,
        waiting: false,
    })
}

struct Lease {
    fd: OwnedFd,
    lessee: u32,
}

/// Why the card is not this module's.
enum NoCard {
    /// It cannot be opened
    Unopened(String),
    /// Its master was refused
    Refused(kms::Error),
}

impl NoCard {
    fn why(self) -> String {
        match self {
            Self::Unopened(why) => why,
            Self::Refused(e) => e.text,
        }
    }
}

struct DualScreen {
    io: DualScreenIo,
    listed: Vec<String>,
    settle: Ms,
    /// device.json's panels.count is 2
    two_panels: bool,
    published: DualArrangement,
    panels_published: PanelArrangement,
    /// While the module is its master
    card: Option<OwnedFd>,
    leases: Vec<Lease>,
    /// What the game's environment says of its leases
    told: Vec<(&'static str, String)>,
    /// The panel's connector while a launch has it as Dual Screen's main screen
    main_panel: Option<String>,
    /// Main Screen's trial: the built-in screen is main until kept or its end
    trial_open: bool,
    /// Between launch_fds and on_launch_ended (the game has no pid at first)
    launched: bool,
    /// What a game started with, while it has the screen
    at_launch: Option<DualArrangement>,
    /// The rule says something else since; for the log, once
    waiting: bool,
}

fn flag(on: bool) -> &'static str {
    if on { "1" } else { "0" }
}

/// Whether the plane hook will run in this game: ShaderPreload's rule.
fn hook_plan(ctx: &Context, game: &GameInfo) -> shader_preload::Plan {
    let safe_mode = ctx.is_on(shader_preload::KEY_SAFE_MODE);
    shader_preload::plan(game, safe_mode, |path| ctx.sysfs().exists(path))
}

/// The probe's verdict is known.
fn probed(ctx: &Context) -> bool {
    matches!(&*ctx.value(KEY_DISPLAY_LEASES), b"0" | b"1")
}

impl DualScreen {
    /// The card while the module is its master.
    fn device(&self) -> Option<Device<'_>> {
        self.card.as_ref().map(|card| Device {
            fd: card.as_raw_fd(),
            io: &*self.io.ioctl,
        })
    }

    /// Opens the card and takes its master.
    fn take_card(&mut self, ctx: &Context) -> Result<(), NoCard> {
        let card = (self.io.open)(&ctx.path(CARD_PATH)).map_err(|e| {
            let why = sys::strerror(sys::code(&e));
            NoCard::Unopened(format!("cannot open {CARD_PATH}: {why}"))
        })?;
        kms::set_master(Device {
            fd: card.as_raw_fd(),
            io: &*self.io.ioctl,
        })
        .map_err(NoCard::Refused)?;
        self.card = Some(card);
        Ok(())
    }

    /// Revokes what is out, drops master and closes the card.
    fn release(&mut self, ctx: &Context) {
        let failed = |result: kms::Result<()>| {
            if let Err(e) = result {
                ctx.log(format!("dual: {}", e.text));
            }
        };
        let leases = std::mem::take(&mut self.leases);
        let had = !leases.is_empty();
        self.told.clear();
        if let Some(card) = self.device() {
            for Lease { fd, lessee } in leases {
                failed(kms::revoke_lease(card, lessee));
                drop(fd);
            }
            if had {
                // What a program left turned, before Nano or the next launch lights the panel (thimsy_base::kms).
                let (planes, result) = kms::upright_planes(card);
                failed(result);
                for plane in planes {
                    ctx.log(format!(
                        "dual: plane {plane} was left turned: upright again"
                    ));
                }
            }
            failed(kms::drop_master(card));
        }
        self.card = None;
        if had {
            ctx.set(KEY_DISPLAY_LEASED, "");
            ctx.log("dual: the leases are revoked and the card given back");
        }
    }

    /// Whether leases work here: one output leased and revoked. A card another holds (Nano, a boot splash) is not an
    /// answer, and neither is a card that cannot be opened (its node not made yet when the session starts early in the
    /// boot): tried again at the first launch. A "0" would otherwise stand for the whole boot, since only an unset key
    /// is probed again.
    fn probe(&mut self, ctx: &Context) {
        let tried = match self.take_card(ctx) {
            Err(NoCard::Unopened(why)) => {
                ctx.log(format!(
                    "display leases not tried: {why}; tried again at the first launch"
                ));
                return;
            }
            Err(NoCard::Refused(e)) if e.errno == EBUSY => {
                ctx.log("display leases not tried: another holds the card");
                return;
            }
            Err(NoCard::Refused(e)) => Err(e.text),
            Ok(()) => {
                let tried = self.device().map(try_lease);
                self.release(ctx);
                tried.unwrap_or_else(|| Err("no card".into()))
            }
        };
        ctx.set(KEY_DISPLAY_LEASES, flag(tried.is_ok()));
        ctx.log(match tried {
            Ok(output) => format!("display leases work here ({output} leased and revoked)"),
            Err(why) => format!("display leases do not work here ({why})"),
        });
    }

    /// Makes one lease of the objects.
    fn lease(&mut self, objects: &[u32]) -> Result<(), String> {
        let card = self.device().ok_or("no card")?;
        let (fd, lessee) = kms::create_lease(card, objects).map_err(|e| e.text)?;
        self.leases.push(Lease { fd, lessee });
        Ok(())
    }

    /// Nothing can answer Keep This Main Screen? any more: the trial is not kept.
    fn end_trial_for_launch(&mut self, ctx: &Context) {
        if std::mem::take(&mut self.trial_open) {
            ctx.cancel_timer(TIMER_MAIN_TRIAL);
            ctx.log("dual: Main Screen's trial was not kept before the launch: the monitor is the main screen again");
        }
    }

    /// The rule's answer, or what the running game leaves of it ([`held_dual_arrangement`]). `facts.main` is read again
    /// when a trial ends here.
    fn arrangement_now(
        &mut self,
        ctx: &Context,
        facts: &mut DualFacts,
        force: bool,
    ) -> DualArrangement {
        let mut now = choose_dual_arrangement(facts);
        if force || !(self.launched || ctx.game_pgid() > 0) {
            self.at_launch = None;
            self.waiting = false;
            return now;
        }
        let at_launch = match self.at_launch.take() {
            Some(at_launch) => at_launch,
            // A kept app is back on the screen; launch_fds has done this for a launch.
            None if self.trial_open => {
                self.end_trial_for_launch(ctx);
                facts.main = ctx.value(KEY_DISPLAY_MAIN);
                now = choose_dual_arrangement(facts);
                now.clone()
            }
            None => self.published.clone(),
        };
        let held = held_dual_arrangement(&now, &at_launch, &facts.connected);
        self.at_launch = Some(at_launch);
        let waits = held != now;
        if waits && !self.waiting {
            ctx.log(format!("held while the game runs: {}", now.why));
        }
        self.waiting = waits;
        held
    }

    fn evaluate(&mut self, ctx: &Context, force: bool) -> DualArrangement {
        let mut facts = DualFacts {
            mode: ctx.value(KEY_DISPLAY_MODE),
            main: if self.trial_open {
                MAIN_PANEL.into()
            } else {
                ctx.value(KEY_DISPLAY_MAIN)
            },
            leases_work: ctx.is_on(KEY_DISPLAY_LEASES),
            nano_two_screens: self.io.nano_two_screens,
            listed: self.listed.clone(),
            connected: connected_connectors(ctx.sysfs()),
            two_panels: self.two_panels,
            main_panel: ctx.value(KEY_DISPLAY_PANEL_MAIN),
        };
        let now = self.arrangement_now(ctx, &mut facts, force);
        self.publish_panels(
            ctx,
            choose_panel_arrangement(&facts, now.screens.is_some()),
            force,
        );
        self.publish(ctx, &now, force);
        if now.screens.is_none() && std::mem::take(&mut self.trial_open) {
            // Unplugged or out of Dual Screen: nothing left to keep.
            ctx.cancel_timer(TIMER_MAIN_TRIAL);
            ctx.log("dual: Main Screen's trial ended: the screens are no longer arranged");
        }
        now
    }

    fn publish_panels(&mut self, ctx: &Context, panels: PanelArrangement, force: bool) {
        let last = &self.panels_published.screens;
        if !force && panels.screens == *last {
            return;
        }
        if self.two_panels && (force || panels.screens.is_some() != last.is_some()) {
            ctx.log(&panels.why);
        }
        let second = panels.screens.as_ref().map_or("", |s| &s.second);
        ctx.set(KEY_DISPLAY_PANEL_SECOND, second);
        ctx.set(
            KEY_DISPLAY_PANELS_SPLIT,
            flag(panels.screens.is_some()),
        );
        self.panels_published = panels;
    }

    fn publish(&mut self, ctx: &Context, now: &DualArrangement, force: bool) {
        if !force && *now == self.published {
            return;
        }
        let main = |a: &DualArrangement| a.screens.as_ref().map(|s| s.main.clone());
        if force || main(now) != main(&self.published) {
            ctx.log(&now.why);
        }
        let second = now.screens.as_ref().map(|s| &*s.second);
        ctx.set(KEY_DISPLAY_DUAL, flag(now.cap));
        ctx.set(KEY_DISPLAY_MAIN_NOW, now.main_now());
        ctx.set(KEY_DISPLAY_SECOND, second.unwrap_or_default());
        let id = if second.is_some() { "1" } else { "-1" };
        ctx.set(KEY_DISPLAY_SECOND_ID, id);
        self.published = now.clone();
    }

    /// Leases the screens for a launch that takes the hook, and gives what its children get.
    fn lease_screens(
        &mut self,
        ctx: &Context,
        game: &GameInfo,
        screens: &Screens,
        stacked: bool,
    ) -> Result<Vec<LaunchFd>, String> {
        let no_leases = |why| format!("no leases for this launch: {why}");
        self.take_card(ctx).map_err(|why| no_leases(why.why()))?;
        let card = self.device().ok_or("no card")?;
        let sets = kms::read_card(card)
            .map_err(|e| e.text)
            .and_then(|card| kms::plan_leases(&card, &[&screens.main, &screens.second]))
            .map_err(no_leases)?;
        let (main, second) = (&screens.main, &screens.second);
        if stacked {
            // One lease of both panels: the first one's objects, then the second one's.
            let objects: Vec<u32> = sets.iter().flat_map(|set| set.objects()).collect();
            self.lease(&objects)
                .map_err(|why| format!("no lease for this Dual-Stack game: {why}"))?;
            ctx.set(KEY_DISPLAY_LEASED, format!("{main}+{second}"));
            ctx.log(format!(
                "dual: leased {main} and {second} to {} (Dual-Stack Display: {main} on top)",
                show(&game.definition)
            ));
            self.told = vec![
                (ENV_OUTPUT, main.clone()),
                (ENV_OUTPUT_BELOW, second.clone()),
            ];
        } else {
            for set in &sets {
                self.lease(&set.objects())
                    .map_err(|why| no_leases(format!("{}: {why}", set.connector)))?;
            }
            ctx.set(KEY_DISPLAY_LEASED, format!("{main} {second}"));
            ctx.log(format!(
                "dual: leased {main} to the game, {second} to the overlay"
            ));
            // "panel" for Dual Screen's; a two-panel device's by its connector, since "panel" names two.
            let output = match self.main_panel {
                Some(_) => DISPLAY_PANEL,
                None => main,
            };
            self.told = vec![(ENV_OUTPUT, output.into())];
        }
        let children = [LaunchFdFor::Game, LaunchFdFor::Overlay];
        let given = self.leases.iter().zip(children).map(|(lease, to)| LaunchFd {
            fd: lease.fd.as_raw_fd(),
            to,
        });
        Ok(given.collect())
    }
}

/// Leases one output, a connected one where there is one, and revokes it: its name.
fn try_lease(device: Device) -> Result<String, String> {
    let card = kms::read_card(device).map_err(|e| e.text)?;
    let connected = card.connectors.iter().find(|c| c.connected);
    let output = connected.or(card.connectors.first());
    let output = output.ok_or("the card has no connector")?;
    let sets = kms::plan_leases(&card, &[&output.name])?;
    let objects = sets.first().map(|set| set.objects()).unwrap_or_default();
    let (lease, lessee) = kms::create_lease(device, &objects).map_err(|e| e.text)?;
    let revoked = kms::revoke_lease(device, lessee);
    drop(lease);
    revoked.map_err(|e| e.text)?;
    Ok(output.name.clone())
}

impl Module for DualScreen {
    fn name(&self) -> &'static str {
        "DualScreen"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb("dual-main:")
            .uevents("drm")
            .watch(KEY_DISPLAY_MODE)
            .watch(KEY_DISPLAY_MAIN)
            .watch(KEY_DISPLAY_PANEL_MAIN)
            // A plug DisplayRoute found by polling: no uevent came for it.
            .watch(KEY_DISPLAY_CONNECTED)
            // A kept app that comes back asks for no descriptors (launch_fds).
            .watch(GAME_PID_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        // DisplayRoute logs the ones left out.
        self.listed = listed_outputs(ctx, false);
        self.settle = settle_time(ctx);
        self.two_panels = ctx.device()["panels"]["count"].as_int() == Some(2);
        // A respawned session's leases went with the session that made them (its descriptor closed, so the kernel took
        // them back); its probe still holds for this card.
        ctx.set(KEY_DISPLAY_LEASED, "");
        if !ctx.nano_running() {
            self.probe(ctx);
        } else if !probed(ctx) {
            ctx.log("Nano holds the card: display leases are tried at the first launch");
        }
        self.evaluate(ctx, true);
        true
    }

    fn stop(&mut self, ctx: &Context) {
        self.release(ctx);
    }

    fn on_uevent(&mut self, ctx: &Context, event: &Uevent) {
        if is_hotplug(event) {
            ctx.set_timer_in(TIMER_SETTLE, self.settle);
        }
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, _value: &[u8]) {
        self.evaluate(ctx, false);
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        if id == TIMER_MAIN_TRIAL {
            if !std::mem::take(&mut self.trial_open) {
                return;
            }
            ctx.log("dual: Main Screen's trial was not kept: the monitor is the main screen again");
        }
        self.evaluate(ctx, false);
    }

    /// Main Screen (DUAL-2, CU-DUAL-14): nano-144's gammaos-main, answered as system_server does.
    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        let mut answer = answer_main_command(
            &parse_main_command(&request.arg),
            self.published.screens.is_some(),
            self.trial_open,
            ctx.game_pgid() > 0,
            &ctx.value(KEY_DISPLAY_MAIN),
        );
        if let Some(main) = answer.persist
            && ctx
                .store()
                .set(KEY_DISPLAY_MAIN.as_bytes(), main.as_bytes())
                .is_err()
        {
            // The storage is full: the stored choice stands, so the player is not told it changed.
            ctx.log(format!("dual: the main screen could not be saved as {main}"));
            answer.persist = None;
            answer.answer = "error:save";
        }
        if answer.trial_ends {
            self.trial_open = false;
            ctx.cancel_timer(TIMER_MAIN_TRIAL);
        }
        if answer.trial_starts {
            self.trial_open = true;
            ctx.set_timer_in(TIMER_MAIN_TRIAL, MAIN_TRIAL_MS);
        }
        let more = match answer.persist {
            _ if answer.trial_starts => " (the built-in screen on trial)".into(),
            Some(main) => format!(" (kept as {main})"),
            None => String::new(),
        };
        let asked = show(&request.arg);
        ctx.log(format!("dual: Main Screen {asked}: {}{more}", answer.answer));
        self.evaluate(ctx, false);
        Some(answer.answer.into())
    }

    fn launch_fds(&mut self, ctx: &Context, game: &GameInfo) -> Vec<LaunchFd> {
        // Nothing should be out; a launch that ended unseen leaves nothing behind.
        self.release(ctx);
        if !probed(ctx) {
            // Nano has let go of the card now.
            self.probe(ctx);
        }
        // A Main Screen trial still open is not kept (CU-DUAL-14): Nano, which asks Keep This Main Screen?, has gone
        // for the launch, so nothing can answer it; and the game holds the main screen's lease until the launch ends,
        // so the trial's timer must not change the main screen under it. The monitor is the main screen again before
        // the leases are planned.
        self.end_trial_for_launch(ctx);
        // A launch that ended unseen holds nothing.
        self.launched = false;
        self.at_launch = None;
        let now = self.evaluate(ctx, false);
        // The game's until on_launch_ended, whatever is plugged in.
        self.launched = true;
        let main = now.screens.as_ref().map(|screens| screens.main.clone());
        self.main_panel = main.filter(|_| now.panel_main);
        // Dual Screen's two screens, else a two-panel device's (CU-DUAL-PANEL-5).
        let panels = now.screens.is_none();
        let screens = now.screens.clone();
        let screens = screens.or_else(|| self.panels_published.screens.clone());
        self.at_launch = Some(now);
        let Some(screens) = screens else {
            return Vec::new();
        };
        let name = show(&game.definition);
        if game.display != b"kms" {
            let display = show(&game.display);
            ctx.log(format!(
                "dual: {name} is a {display} game: no leases, one screen"
            ));
            return Vec::new();
        }
        if game.hook != b"on" {
            // Its own open() of the card would find the session master: it runs as on one screen.
            ctx.log(format!(
                "dual: {name} takes no plane hook: no leases, one screen"
            ));
            return Vec::new();
        }
        // The same for a launch whose hook will not run: safe mode (no preload, THIMSY_HOOK=none for a linked copy), or
        // no hook copy installed for the game's ABI. ShaderPreload decides that for the game's environment; its rule is
        // asked here, so the two cannot disagree.
        let hook = hook_plan(ctx, game);
        if !hook.runs {
            ctx.log(format!(
                "dual: {name} runs without the plane hook ({}): no leases, one screen",
                hook.why
            ));
            return Vec::new();
        }
        // Dual-Stack Display (DUAL-PANEL-c, CU-DUAL-PANEL-8): Nano's launch.json marks a game on its list; on two
        // panels it gets one lease of both, the overlay none (no Control Center, as nano-144's controlCenterActive
        // leaves a dual-stack app alone).
        let marked = game.extra.get(LAUNCH_DUAL_STACK.as_bytes());
        let stacked = panels && marked.is_some_and(|mark| mark == b"1");
        match self.lease_screens(ctx, game, &screens, stacked) {
            Ok(given) => given,
            Err(why) => {
                ctx.log(format!("dual: {why}"));
                self.release(ctx);
                Vec::new()
            }
        }
    }

    /// The game's output, for the plane hook's output filter and colour (interpose.c): the main screen it was leased;
    /// "panel" names the built-in panel. A Dual-Stack game's lease holds both panels: THIMSY_OUTPUT names the top one
    /// and THIMSY_OUTPUT_BELOW the one under it, which the hook stacks into one tall screen (CU-DUAL-PANEL-8).
    ///
    /// With no leases the game opens the whole card, where the monitor may come before the panel, and RetroArch and SDL
    /// take the first connected output. Nano's launcher names the monitor when that is the main screen; the panel is
    /// named here, by its connector, for a game without the hook. With the hook it is not: the hook looks its colour up
    /// under "panel".
    fn game_environment(&mut self, ctx: &Context, game: &GameInfo, env: &mut Env) {
        for (name, value) in &self.told {
            env.set(name, value);
        }
        if let Some(panel) = &self.main_panel
            && self.leases.is_empty()
            && game.display == b"kms"
            && !hook_plan(ctx, game).runs
        {
            env.set(ENV_OUTPUT, panel);
        }
    }

    /// Before Nano starts, which reads what is arranged now: a monitor that came during the game too.
    fn on_launch_ended(&mut self, ctx: &Context) {
        self.release(ctx);
        self.launched = false;
        self.main_panel = None;
        self.evaluate(ctx, false);
    }
}
