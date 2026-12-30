// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Nano: its start and environment, its namespace, its logs, the game it left running, and what is put right when it
//! has gone.

use std::cell::{Cell, RefCell};
use std::os::fd::OwnedFd;
use std::os::unix::fs::MetadataExt;
use std::rc::Rc;

use nano_rules::proxy_key;
use thimsy_base::process::{SIGKILL, send_signal};
use thimsy_base::sys::{boot_ms, effective_ids, monotonic_ms};
use thimsy_base::{number, padd, users};

use super::children::Child;
use super::{LOG_DIR, Log, Options, STATE_DIR, Session, remove_file};
use crate::core::accounts::{
    Accounts, NANO_CORE_DIR, NANO_GROUPS, NANO_LIMITS, UserCreds, nano_core_bytes, nano_core_name,
    nano_creds,
};
use crate::core::audio_route::{choose_audio_route, read_audio_facts};
use crate::core::launch_again::{
    LAUNCH_AGAIN_VAR, PENDING_LAUNCH_JSON, PendingLaunch, pending_launch_of, writing_core,
};
use crate::core::launch_views::{STORAGE_DIR, nano_home_environment};
use crate::core::module::{Env, GameInfo, SpawnSpec};
use crate::core::nano_jail::{JAIL_DIRS, RealJailOps, apply_jail, jail_dirs_for, plan_jail};
use crate::core::node_policy::Owner;
use crate::core::requests::game_pid_allowed;
use crate::core::{Ms, NEVER};
use crate::io::privileges::{drop_other_cores, drop_to_user};
use crate::io::proc::{alive, process_uid};
use crate::io::run_paths::{give_file_in, own_dir};
use crate::io::sys;
use crate::io::sysfs::{parse_int, text};
use crate::modules::update::NANO_CRASHES_KEY;

pub(super) const NANO_PID_FILE: &str = "/run/thimsy/nano.pid";
pub(super) const PADD_PID_FILE: &str = "/run/thimsy/padd.pid";

pub(super) const KEY_FIRST_FRAME: &str = "sys.thimsy.nano.first_frame";
/// Android init's state of the scrape service, which Nano reads (nanoscraper::kServiceProp) to tell a running scrape
/// from one that died and to wait for the last scraper to exit before it starts the next. The session is the scraper's
/// init on Linux, so it keeps the key: "running" from the spawn, "stopped" from the exit (and at start, so a respawned
/// session leaves no stale "running").
pub(super) const KEY_SCRAPE_SERVICE: &str = "init.svc.gammaos-nano-scrape";
pub(super) const KEY_GAME_PID: &str = "sys.thimsy.game.pid";
/// Nano's "an app is in front" state: Android's framework sets and clears these; on Linux Nano's launcher sets
/// app_launched when it takes a launch, and the session clears both ([`Session::clear_app_state`]).
const KEY_APP_LAUNCHED: &str = "sys.gammaos.nano.app_launched";
const KEY_APP_DRAWN: &str = "sys.gammaos.nano.app_drawn";
/// Nano's now-playing state (nano/NanoMenuMedia.cpp nanoPublishMediaState), which thimsy-btagent's media bridge shows a
/// Bluetooth remote. Nano writes them; the session resets them when Nano is gone ([`Session::clear_nano_state`]).
pub(super) const KEY_MEDIA_STATE: &str = "sys.gammaos.nano.media.state";
const KEY_MEDIA_KIND: &str = "sys.gammaos.nano.media.kind";

#[derive(Default)]
pub(super) struct Nano {
    /// What the Nano that crashed last had queued, until the next one starts
    pub launch_again: Cell<Option<PendingLaunch>>,
    /// restart-nano: the next Nano is the home, whatever this one has queued.
    pub home_asked: Cell<bool>,
    /// The eMMC nodes masked in the running Nano's namespace
    jail: RefCell<Vec<Vec<u8>>>,
    /// "/" was made shared: Nano's namespace sees later mounts.
    pub root_shared: Cell<bool>,
    /// [`Session::check_nano_jail`] asked for a restart that has not spawned yet.
    jail_restart: Cell<bool>,
    /// The game Nano left running (Action::WatchGame), until it ends
    pub game: RefCell<Option<LeftGame>>,
    /// thimsy-padd's, for the check of the game's pid
    pub padd_pid: Cell<Option<i32>>,
    /// Of the padd that S01padd started: no child of the session's
    pub padd_end: RefCell<Option<OwnedFd>>,
}

pub(super) struct LeftGame {
    pub pid: i32,
    /// Readable at its end; None on a kernel without pidfds, where it is looked for
    pub end: Option<OwnedFd>,
    pub look_at: Ms,
}

/// Who Nano's log folder (log/nano) and its files belong to: nano on a device, where Nano runs as nano (OA-27's switch,
/// nonroot_nano_plan.md L3, W40-D14c); in a test root, whose user is not root and runs Nano as itself, that user.
fn log_owner(options: &Options, mode: u32) -> Owner {
    let (uid, gid) = if options.root.is_empty() {
        (users::UID_NANO, users::GID_NANO)
    } else {
        effective_ids()
    };
    Owner { uid, gid, mode }
}

fn log_dir(options: &Options) -> Vec<u8> {
    text([&options.root, LOG_DIR.as_bytes(), b"/nano"])
}

/// The log files Nano's programs open themselves, as nano since OA-27's switch (W40-D14c): thimsy-stage appends the
/// game's output to game.log and starts the overlay and thimsy-rescue with overlay.log and rescue.log, and Nano's log
/// ring renames nano.log at 128 KiB to keep its older half. /run/thimsy/log stays root's, 0755: the session opens its
/// own logs there by path with O_CREAT, so nano must not be able to put a link in it, and so nano cannot make a file in
/// it either. The session makes these four in Nano's own folder, log/nano (0700, nano's), and gives them to nano
/// (io/run_paths.rs give_file_in: no link, no second name). Nano can rename there, so its ring keeps the older half
/// (nano.log.1) instead of cutting the file to nothing. Root opens these logs only without following a link and without
/// waiting on a FIFO (io/proc.rs), so a name a game plants in nano's folder is never followed and never hangs a start.
/// In a test root the folder and the files are the test's user's ([`log_owner`]), so the E2E runs the same steps.
pub(super) fn own_logs(options: &Options, log: &Log) {
    if let Err(why) = own_dir(&log_dir(options), log_owner(options, 0o700)) {
        return log.line(&why);
    }
    for name in ["nano.log", "overlay.log", "rescue.log", "game.log"] {
        give_log(options, log, name);
    }
}

/// One of Nano's logs made again as the folder owner's, just before root opens it for a child it starts (Nano's
/// nano.log here, the direct path's game.log in the Launch module). Nano's user can remove any name in its own folder
/// at any time, and [`own_logs`] runs only at the session's start: root's open with O_CREAT would then make the file
/// root:root 0644, which Nano's log ring could no longer open (every line retrying the open, the ring never rotating
/// while the child's output grows the file in RAM), and which the next session's give_file_in would drop as another
/// owner's. The caller sets SpawnSpec::log_must_exist, so a name removed between this and the child's open gives
/// /dev/null, never a file of root's.
pub(super) fn give_log(options: &Options, log: &Log, name: &str) {
    let owner = log_owner(options, 0o644);
    if let Err(why) = give_file_in(&log_dir(options), name.as_bytes(), owner) {
        log.line(&why);
    }
}

impl Session {
    // ---- Its start ----

    pub(super) fn start_nano(&self, now: Ms) {
        // The Nano before this one crashed with a launch queued: this one hands it over and exits
        // (core/launch_again.rs). Once, and any other note is stale.
        let again = self.nano.launch_again.take();
        let again = again.filter(|note| note.stands(boot_ms()));
        self.nano.home_asked.set(false);
        if again.is_none() {
            remove_file(&self.path(PENDING_LAUNCH_JSON));
            // Nano starts only with no game of its own running (the supervisor holds it until the game ends), so an
            // app_launched left at 1 (a crash, an earlier session) is stale. With a launch to hand over it is not: the
            // keys stay as after a clean exit.
            if self.game_pid().is_none() {
                self.clear_app_state("before Nano starts");
            }
        }
        self.clear_nano_state("before Nano starts"); // left by a Nano an earlier session had
        // Each Nano sets it to 1 at its own first frame (once per process): from 0, the change is seen, and the
        // supervisor knows when this Nano was first on screen.
        if again.is_none() {
            self.set(KEY_FIRST_FRAME, "0");
        }
        let mut spec = SpawnSpec {
            env: self.nano_environment(),
            log_file: self.path(format!("{LOG_DIR}/nano/nano.log")),
            log_must_exist: true, // root never makes it in nano's folder
            ..SpawnSpec::new([self.options.tool(&self.options.nano)])
        };
        if let Some(note) = again {
            spec.env
                .push(format!("{LAUNCH_AGAIN_VAR}={}", note.pid).into_bytes());
        }
        give_log(&self.options, &self.log, "nano.log");
        let mask = self.jail_plan();
        let dirs = if self.options.fake_hw {
            &JAIL_DIRS[..]
        } else {
            self.jail_dirs(&mask)
        };
        if self.options.fake_hw {
            let lines = |list: &[&[u8]]| -> Vec<u8> {
                list.iter()
                    .flat_map(|line| [line, &b"\n"[..]].concat())
                    .collect()
            };
            let dirs: Vec<_> = dirs.iter().map(|dir| dir.as_bytes()).collect();
            let mask: Vec<_> = mask.iter().map(Vec::as_slice).collect();
            // jail.dirs first: the E2E waits for jail.plan, then reads both.
            let _ = self.write_run_file(&format!("{STATE_DIR}/jail.dirs"), lines(&dirs));
            let _ = self.write_run_file(&format!("{STATE_DIR}/jail.plan"), lines(&mask));
        } else {
            // The jail as root, then Nano's user (io/privileges.rs); either failing stops the start (the child exits
            // 126, and the supervisor's back-off applies).
            let mut creds = self.nano_creds("Nano");
            if let Some(pattern) = self.sysfs.read_all("/proc/sys/kernel/core_pattern") {
                let core = nano_core_name(&spec.argv[0]);
                creds.limits.core = nano_core_bytes(&pattern, self.room_for_core(&core));
            }
            let mask = mask.clone();
            spec.pre_exec = Some(Rc::new(move || {
                apply_jail(&RealJailOps, &mask, dirs)?;
                drop_to_user(&creds)
            }));
        }
        let pid = self.spawn_child(spec, Child::Nano);
        self.nano.jail_restart.set(false);
        if let Some(pid) = pid {
            let _ = self.write_run_file(NANO_PID_FILE, format!("{pid}\n"));
            // The child skips a directory that does not exist (ENOENT), so count those that do.
            let there = |dir: &&&str| thimsy_base::path(&self.path(**dir)).is_dir();
            self.kmsg(format!(
                "nano started ({pid}, {} eMMC nodes masked, {} directories hidden)",
                mask.len(),
                dirs.iter().filter(there).count()
            ));
        }
        self.nano.jail.replace(mask);
        self.supervisor.borrow_mut().nano_started(now, pid);
    }

    /// Drops the cores that helpers of Nano's left, and says how many bytes /storage can give Nano's own, whose name
    /// this is: the free ones and those of the core that is there, which a new one replaces.
    fn room_for_core(&self, name: &[u8]) -> u64 {
        const BLOCK: u64 = 512; // of st_blocks
        let dir = self.path(NANO_CORE_DIR);
        drop_other_cores(&dir, name);
        let free = sys::space(&self.path(STORAGE_DIR)).map_or(0, |(_, free)| free);
        let old = std::fs::metadata(thimsy_base::path(&[&dir, &b"/"[..], name].concat()));
        free.saturating_add(old.map_or(0, |old| old.blocks() * BLOCK))
    }

    /// The GPU pack's environment, the home's, the modules' contributions, then the session's ALSA_CARD (Sound card,
    /// session.md) unless a module set one, which wins. The card is chosen after the modules have run: the DisplayRoute
    /// module publishes the docked keys there for this Nano (CU-DISP-OUT-6), and the card reads
    /// sys.thimsy.display.docked.
    fn nano_environment(&self) -> Vec<Vec<u8>> {
        const CARD: &str = "ALSA_CARD";
        let mut env = Env::default();
        for entry in &self.facts.gpu_env {
            env.set_entry(entry);
        }
        for entry in nano_home_environment(&self.options.root) {
            env.set_entry(&entry);
        }
        env.unset(CARD); // the session's choice, not the GPU pack's
        self.modules.nano_environment(&mut env);
        let card = self.choose_audio_card();
        if !env.has(CARD) {
            env.set(CARD, &card);
        }
        let given = env.get(CARD);
        if given != card.as_bytes() {
            let given = thimsy_base::show(given);
            self.log(format!("a module set Nano's ALSA_CARD to '{given}'"));
        }
        env.entries()
    }

    /// External Display > Audio Output (core/audio_route.rs): the card for the Nano about to start. The AudioCard
    /// module (modules/audio_card.rs) chooses again on each change and publishes sys.thimsy.audio.card; this choice is
    /// Nano's ALSA_CARD at its start. A plug-in or unplug at the home starts Nano again (the DisplayRoute module,
    /// CU-DISP-OUT-3), so the card follows. The HDMI card only while Nano shows on the monitor, Docked
    /// (KEY_DISPLAY_DOCKED, which the DisplayRoute module sets) or as Dual Screen's main screen: a TV with no picture
    /// gets no sound.
    fn choose_audio_card(&self) -> String {
        let cards = &self.facts.audio_cards;
        let facts = read_audio_facts(&self.store, &self.sysfs, cards);
        let route = choose_audio_route(cards, &facts);
        self.log(format!(
            "sound for Nano: card {} ({})",
            route.card, route.why
        ));
        route.card
    }

    /// The GPU pack's environment, then the modules' contributions, then the Wi-Fi network's proxy. The Launch module
    /// adds overlay.md 4.2's variables; ALSA_CARD comes only from a module (AUDIO-ROUTE's AudioCard).
    pub(super) fn environment_of_game(&self, game: &GameInfo) -> Env {
        let mut env = Env::default();
        for entry in &self.facts.gpu_env {
            env.set_entry(entry);
        }
        self.modules.game_environment(game, &mut env);
        self.add_proxy_environment(&mut env);
        env
    }

    /// persist.thimsy.net.proxy, read now, as the proxy variables (CU-W40-D15-1). A program started by the session
    /// reads them once, so one started before a network change keeps the old proxy until it is started again; Nano's
    /// own fetches read the key at each fetch instead.
    pub(super) fn add_proxy_environment(&self, env: &mut Env) {
        for (name, value) in proxy_key::environment_for(&self.get(proxy_key::PROXY_KEY)) {
            env.set(name, value);
        }
    }

    /// Nano's user, groups and limits from the root's /etc/group, a missing group logged for `who`.
    pub(super) fn nano_creds(&self, who: &str) -> UserCreds {
        let accounts = Accounts::read(&self.options.root);
        let (creds, missing) = nano_creds(&accounts, &NANO_GROUPS, NANO_LIMITS);
        for group in missing {
            self.log(format!(
                "no group {group} in /etc/group: {who} runs without it"
            ));
        }
        creds
    }

    // ---- Its namespace ----

    pub(super) fn jail_plan(&self) -> Vec<Vec<u8>> {
        plan_jail(b"/dev", &self.sysfs.list("/dev"), &self.sysfs.emmc_disks())
    }

    /// A namespace of its own even with no eMMC, so /sys/class/typec is hidden (core/nano_jail.rs), unless "/" could
    /// not be made shared.
    pub(super) fn jail_dirs(&self, mask: &[Vec<u8>]) -> &'static [&'static str] {
        jail_dirs_for(self.nano.root_shared.get(), !mask.is_empty())
    }

    /// Nano's mask is planned when it starts. An eMMC whose host controller probes late (after rcS, on a deferred
    /// regulator or clock) gets its nodes later, and they would be open to Nano and its games (security-3). So after
    /// every block uevent, and once the uevents are open at start, compare the plan with the running Nano's: new eMMC
    /// nodes start Nano again, with a plan that masks them.
    pub(super) fn check_nano_jail(&self) {
        if !self.supervisor.borrow().nano_running() || self.nano.jail_restart.get() {
            return;
        }
        let mut added = self.jail_plan();
        added.retain(|node| !self.nano.jail.borrow().contains(node));
        if added.is_empty() {
            return;
        }
        self.log(format!(
            "eMMC nodes appeared after Nano started ({}): starting Nano again so its namespace masks them",
            thimsy_base::show(&added.join(&b' '))
        ));
        self.kmsg("restarting nano: eMMC nodes appeared after it started");
        self.nano.jail_restart.set(true);
        // Not home_asked: a launch this Nano has queued goes on.
        self.supervise(|s| s.restart_nano(monotonic_ms()));
    }

    // ---- Held for a launch ----

    /// The Launch module's (core/supervisor.rs, "launch"): Nano is held while the session's own launch runs, and
    /// started again when it ends.
    pub(super) fn hold_nano(&self) -> Result<(), String> {
        let refused = {
            let s = self.supervisor.borrow();
            if s.shutting_down() {
                Some("shutting down")
            } else if s.launch_pending() || s.launch_active() {
                Some("a launch is already starting or running")
            } else if s.waiting_for_game() {
                Some("a game Nano started is still running")
            } else {
                None
            }
        };
        if let Some(why) = refused {
            return Err(why.into());
        }
        self.supervise(|s| s.launch_requested());
        Ok(())
    }

    pub(super) fn kill_held_nano(&self) -> bool {
        let pid = self.supervisor.borrow().nano_pid();
        let Some(pid) = pid.filter(|pid| *pid > 1) else {
            return true;
        };
        let status = thimsy_base::atomic_file::read(format!("/proc/{pid}/status").as_bytes());
        if status.is_ok_and(|status| writing_core(&status)) {
            return false;
        }
        let _ = send_signal(-pid, SIGKILL);
        true
    }

    // ---- What it left ----

    pub(super) fn nano_has_ended(&self, pid: i32, how: super::children::End) {
        remove_file(&self.path(NANO_PID_FILE));
        let game = self.game_pid().filter(|game| *game != pid);
        let core = if how.wrote_core {
            format!(", its memory is in {NANO_CORE_DIR}")
        } else {
            String::new()
        };
        self.kmsg(format!("nano exited ({how}){core}"));
        self.clear_nano_state("Nano exited");
        if how.is_fault() && game.is_none() {
            let crashes = number::int(&self.get(NANO_CRASHES_KEY)).saturating_add(1);
            self.set(NANO_CRASHES_KEY, crashes.to_string());
        }
        self.note_pending_launch(pid, how.crashed() && game.is_none(), how.wrote_core);
        // Exit 0: its menu ended for a launch (thimsy-nano's kExitLaunchOver), not a crash.
        let now = monotonic_ms();
        self.supervise(|s| s.nano_exited(now, game, how.is_success()));
    }

    /// Nano has ended, and what it asked for has been read (reap), which takes the note away (carry_out). A note that
    /// is still there after a crash: the next Nano asks (core/launch_again.rs). After any other end it goes.
    fn note_pending_launch(&self, nano: i32, crashed: bool, wrote_core: bool) {
        let file = self.path(PENDING_LAUNCH_JSON);
        let note = (crashed && !self.nano.home_asked.get())
            .then(|| thimsy_base::atomic_file::read(&file).ok())
            .flatten()
            .and_then(|text| pending_launch_of(&text, nano, wrote_core));
        self.nano.launch_again.set(note);
        if note.is_some() {
            self.kmsg("nano had a launch queued: the next one hands it over");
        } else {
            remove_file(&file);
        }
    }

    /// What Android's framework does when an app returns to the home: app_launched (and app_drawn) back to 0. A stale 1
    /// makes the next Nano take a game to be in front of it: no idle sleep, no ES-DE card sweep or played-time tick,
    /// BIOS installs refused, the DSi ambiance muted.
    pub(super) fn clear_app_state(&self, why: &str) {
        for key in [KEY_APP_LAUNCHED, KEY_APP_DRAWN] {
            if !matches!(&self.get(key)[..], b"" | b"0") {
                self.set(key, "0");
                self.log(format!("{key} cleared ({why})"));
            }
        }
    }

    /// Nano's players run in its own process, and its way out (a launch, a crash) publishes nothing: the keys kept
    /// saying "playing" with a kind for the whole game, and a Bluetooth remote showed that. With no Nano process
    /// nothing it described is playing, so the state is what an idle Nano writes: stopped, kind none. The next Nano
    /// publishes its own at its first frame (its change gate starts empty in each process), so nothing it would write
    /// is held back by this. Nor is there a sleep loop of its own: sys.gammaos.nano.screenoff, which Nano sets for its
    /// own sleep at the home and clears at that sleep's end, would stay "1" when it died inside it, and padd then
    /// leaves every later docked sleep's wake to a loop that is not there (thimsy-padd's core/DockWake.h).
    fn clear_nano_state(&self, why: &str) {
        for (key, idle) in [
            (KEY_MEDIA_STATE, "stopped"),
            (KEY_MEDIA_KIND, "none"),
            (padd::NANO_SCREEN_OFF_KEY, "0"),
        ] {
            let value = self.get(key);
            if !value.is_empty() && value != idle.as_bytes() {
                self.set(key, idle);
                self.log(format!("{key} reset ({why})"));
            }
        }
    }

    // ---- The game in front ----

    pub(super) fn game_pid(&self) -> Option<i32> {
        let pid = parse_int(&self.get(KEY_GAME_PID))?;
        let pid = i32::try_from(pid)
            .ok()
            .filter(|pid| *pid > 1 && alive(*pid))?;
        // The owner check (OA-27, ROOT-ORDERS-1): the games' or the apps' user, and never the session, padd or Nano.
        // Under a test root the fake processes are the test's own user's.
        let own = [effective_ids().0];
        let users: &[u32] = if self.options.root.is_empty() {
            &[users::UID_GAME, users::UID_APP]
        } else {
            &own
        };
        let this = std::process::id().cast_signed();
        let padd = self.nano.padd_pid.get().unwrap_or(0);
        let nano = self.supervisor.borrow().nano_pid().unwrap_or(0);
        let uid = process_uid(pid, b"")?;
        game_pid_allowed(pid, uid, users, this, padd, nano).then_some(pid)
    }

    /// The running game's process group; never Nano's or the session's own.
    pub(super) fn game_group(&self) -> Option<i32> {
        let pid = self.game_pid()?;
        let group = Some(sys::group_of(pid)).filter(|g| *g > 0).unwrap_or(pid);
        let nano = self.supervisor.borrow().nano_pid();
        (group > 1 && group != sys::group_of(0) && Some(group) != nano).then_some(group)
    }

    /// The game Nano left running has ended: its pid is no longer the game's (another process may get it next), so the
    /// key Nano wrote is cleared unless a later launch has changed it; then Nano comes back.
    pub(super) fn left_game_ended(&self, now: Ms) {
        if let Some(game) = self.nano.game.take()
            && self.is(KEY_GAME_PID, &game.pid.to_string())
        {
            self.set(KEY_GAME_PID, "");
        }
        self.clear_app_state("the game ended");
        self.supervise(|s| s.game_exited(now));
    }

    /// When to look for the game that has no pidfd.
    pub(super) fn look_at_game(&self) -> Ms {
        let game = self.nano.game.borrow();
        game.as_ref().map_or(NEVER, |game| game.look_at)
    }
}
