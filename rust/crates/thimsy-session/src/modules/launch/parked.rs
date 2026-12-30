// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Keep Running in Background (parity item 19, docs/linux/design/parity-19-keep-running.md): which launch is kept, its
//! park behind the home and its way back, the list of the parked ones, their ends, and memory pressure.

use nano_rules::keep_rule::{self, BACKGROUND_PKGS_KEY, Parked};
use nano_rules::low_mem::{low_memory, mem_available_kb, mem_total_kb};
use thimsy_base::config::MAX_VALUE_LENGTH;
use thimsy_base::json::{self, Value};
use thimsy_base::sys::{O_NONBLOCK, errno, strerror};
use thimsy_base::{atomic_file, show};

use super::channel::*;
use super::screen::NoLease;
use super::*;
use crate::core::dual_screen::KEY_DISPLAY_LEASES;
use crate::modules::dual_screen::CARD_PATH;

/// The parked launches, "<n>:<package>" separated by commas, oldest first, and the same with their definitions and
/// content in parked.json, the closing ones too (Nano reads it)
pub const PARKED_KEY: &str = "sys.thimsy.launch.parked";
/// "1" while this image keeps apps behind the home (the marker, and MemTotal above the cutoff), for padd's Back hold;
/// the session publishes it at its start.
pub const KEEP_RUNNING_KEY: &str = "sys.thimsy.keep_running";
/// BR2_PACKAGE_THIMSY_SESSION_KEEPRUN's marker, Cap::KeepRunning's too
pub const KEEP_RUNNING_MARKER: &str = "/usr/share/thimsy/features/keep-running";
pub const MEMINFO: &str = "/proc/meminfo";
pub const PRESSURE_MEMORY: &str = "/proc/pressure/memory";
/// Android's lowest cached-app adj
const PARKED_OOM_ADJ: &str = "900";
/// One eviction in so long at most
pub const EVICT_GAP_MS: Ms = 1000;
/// MemAvailable's poll without CONFIG_PSI
pub const MEM_POLL_MS: Ms = 1000;
/// MemAvailable under which the oldest parked launch is ended, without PSI. A guess (device check 6).
const EVICT_AVAILABLE_KB: i64 = 102_400;
/// AOSP lmkd's partial-stall default: 200 ms of some-stall in a 1 s window. A guess (device check 6).
pub const PSI_TRIGGER: &str = "some 200000 1000000";

/// Whether this image keeps apps behind the home: the marker, and /proc/meminfo's MemTotal above Android's cutoff
/// (nano_rules::low_mem: an unreadable MemTotal counts as low memory).
pub fn keep_running_here(marker: bool, meminfo: &[u8]) -> bool {
    marker && !low_memory(mem_total_kb(meminfo))
}

#[derive(Clone, Debug, Default)]
pub struct ParkedEntry {
    pub n: i32,
    pub definition: String,
    pub package: Vec<u8>,
    pub rom: Vec<u8>,
    pub parked_at: Ms,
    /// Its ladder runs: in parked.json until it has ended ("closing"), not in the key
    pub closing: bool,
}

/// [`PARKED_KEY`]'s value: those that stay (one that closes is never resumed or replaced), and of these the newest that
/// fit the store's 91 bytes, which is about three. A longer value would be refused, and the key keep its old one.
pub fn parked_key(entries: &[ParkedEntry]) -> Vec<u8> {
    let mut key = Vec::new();
    for entry in entries.iter().rev().filter(|entry| !entry.closing) {
        let mut longer = [format!("{}:", entry.n).as_bytes(), &entry.package].concat();
        if !key.is_empty() {
            longer.push(b',');
            longer.extend(&key);
        }
        if longer.len() > MAX_VALUE_LENGTH {
            break;
        }
        key = longer;
    }
    key
}

/// parked.json: a list of all of them, oldest first, the closing ones marked.
pub fn parked_json(entries: &[ParkedEntry]) -> Vec<u8> {
    let entry = |entry: &ParkedEntry| {
        let mut o = Value::Object(Vec::new());
        o.set("n", entry.n);
        o.set("definition", &*entry.definition);
        o.set("package", &*entry.package);
        o.set("rom", &*entry.rom);
        o.set("parked_at", entry.parked_at);
        if entry.closing {
            o.set("closing", true);
        }
        o
    };
    let list = Value::Array(entries.iter().map(entry).collect());
    let options = json::WriteOptions {
        indent: 2,
        ..Default::default()
    };
    [&json::write(&list, options)[..], b"\n"].concat()
}

/// "close:<n>": the parked launch that Nano asks to have closed before a launch
pub fn parked_close_arg(arg: &[u8]) -> Option<i32> {
    let number = arg.strip_prefix(b"close:")?;
    let digits = (1..=9).contains(&number.len()) && number.iter().all(u8::is_ascii_digit);
    let number = std::str::from_utf8(number).ok().filter(|_| digits)?;
    number.parse().ok().filter(|n| *n > 0)
}

/// Whether the devices that programs make are kept from Nano and the session: while a port lives, and from then on for
/// as long as any launched program does (a kept app, one that did not end). A port can hand its open /dev/uinput to a
/// program that runs beside it, so the port's end alone does not end it; once no launched program is left, nobody holds
/// one.
pub fn guards_port_devices(guarded: bool, port_lives: bool, any_lives: bool) -> bool {
    port_lives || (guarded && any_lives)
}

/// Whether a launch's package is on the user's list
fn is_listed(ctx: &Context, package: &[u8]) -> bool {
    let value = |key: &str| ctx.store().get(key.as_bytes());
    keep_rule::list_has(value, BACKGROUND_PKGS_KEY, package)
}

pub(super) fn read_meminfo(ctx: &Context) -> Vec<u8> {
    atomic_file::read(&ctx.path(MEMINFO)).unwrap_or_default()
}

/// A /proc value: written in place, never through a temporary file.
fn write_proc(path: &[u8], value: &[u8]) -> bool {
    let mut options = OpenOptions::new();
    let file = options.write(true).truncate(true).open(as_path(path));
    file.and_then(|mut file| file.write(value))
        .is_ok_and(|n| n == value.len())
}

fn oom_path(ctx: &Context, pid: i32) -> Vec<u8> {
    ctx.path(format!("/proc/{pid}/oom_score_adj"))
}

impl Active {
    /// Whether a launch that was parked still has its game, its stage and their channel
    pub(super) fn can_come_back(&self) -> bool {
        self.game.is_some() && self.stage.is_some() && self.channel.is_some()
    }
}

impl Launch {
    // ---- The list ----

    pub(super) fn parked_index(&self, n: i32) -> Option<usize> {
        self.parked.iter().position(|p| p.n == n)
    }

    /// What a launch means for the parked ones, one rule for a launch from the home and for one that follows another.
    pub(super) fn choice_for(&self, spec: &Spec) -> ParkedUse {
        spec.choice(self.parked.iter().map(|p| Parked {
            n: p.n,
            package: p.spec.package(),
            rom: &p.spec.rom,
            closing: p.closing,
        }))
    }

    /// The newest parked launch of this package that is closing: its program may still write its files.
    pub(super) fn closing_of(&self, package: &[u8]) -> Option<usize> {
        let mut parked = self.parked.iter();
        parked.rposition(|p| p.closing && p.spec.package() == package)
    }

    pub(super) fn publish_parked(&self, ctx: &Context) {
        let entry = |p: &Active| ParkedEntry {
            n: p.n,
            definition: p.spec.definition.clone(),
            package: p.spec.package().into(),
            rom: p.spec.rom.clone(),
            parked_at: p.parked_at,
            closing: p.closing,
        };
        let entries: Vec<_> = self.parked.iter().map(entry).collect();
        let options = WriteOptions {
            durable: false, // the run directory is a tmpfs
            ..WriteOptions::default()
        };
        if let Err(why) = atomic_file::write(&ctx.path(PARKED_FILE), &parked_json(&entries), &options) {
            ctx.log(format!("parked.json not written: {why}"));
        }
        // The key last: who watches it reads the file then.
        change(ctx, PARKED_KEY, parked_key(&entries));
    }

    // ---- Which launch is kept, and the park ----

    /// Section 4: a launch is kept, and gets this module's own lease of the panel, when its package is on Keep
    /// Running's list, the image keeps apps (the marker, MemTotal above the cutoff), the stage runs it on KMS with the
    /// plane hook (whose open() hands the game the lease), no other module leased it a screen (Dual Screen's kept
    /// launch is a later follow-up) and leases work on the card. Otherwise it runs as any launch, and going home ends
    /// it (the stage's `parked` is answered with `close`).
    pub(super) fn decide_keep(&mut self, ctx: &Context) {
        let spec = &self.active.spec;
        if !is_listed(ctx, spec.named_package()) {
            return; // not asked for
        }
        let n = self.active.n;
        let package = show(spec.named_package()).into_owned();
        self.active.keep_why = match self.lease_to_keep(ctx) {
            Ok(()) => {
                self.active.keep = true;
                return ctx.log(format!(
                    "launch {n} ({package}) is kept running: the game gets its own lease"
                ));
            }
            Err(why) => why,
        };
        let why = &self.active.keep_why;
        ctx.log(format!(
            "launch {n} ({package}) is not kept running: {why}; going home ends it"
        ));
    }

    fn lease_to_keep(&mut self, ctx: &Context) -> Result<(), String> {
        let a = &self.active;
        let marker = ctx.sysfs().exists(KEEP_RUNNING_MARKER);
        let why = if keep_rule::never_kept(a.spec.named_package()) {
            "RetroArch is never kept"
        } else if !keep_running_here(marker, &read_meminfo(ctx)) {
            "Keep Running is not in this image or this is a low-memory device"
        } else if !a.with_stage || a.spec.display != "kms" || a.spec.hook == "none" {
            "only a KMS game the stage runs with the plane hook can be kept"
        } else if a.given.is_some() {
            "it has Dual Screen's lease (a kept launch under Dual Screen is not built yet)"
        } else if get(ctx, KEY_DISPLAY_LEASES) != b"1" {
            "display leases do not work here"
        } else {
            let output = a.spec.output.clone();
            let leased = self.take_lease(ctx, &output, false);
            return leased.map_err(|why| format!("no display lease: {}", why.why()));
        };
        Err(why.into())
    }

    /// The stage froze the active launch for the home (its overlay's park). Kept: it stays, parked; its lease is
    /// revoked and master dropped before Nano comes back, as at a launch's end. Not kept (or not running yet): its
    /// stage closes it (the close thaws it), and the launch ends as any does.
    pub(super) fn park(&mut self, ctx: &Context) {
        let a = &mut self.active;
        // Read by stage_exited's drain: the stage reported the park and died. Nothing could thaw the game any more, so
        // it is not kept; stage_exited ends the launch (or starts the next one) itself.
        if a.stage.is_none() {
            return ctx.log(format!(
                "launch {} cannot stay behind the home: its stage has ended",
                a.n
            ));
        }
        // A game switch may have put another app in the launch since it was started: the list is asked again.
        let package = a.spec.named_package();
        if a.keep {
            let why = if keep_rule::never_kept(package) || !is_listed(ctx, package) {
                "the game it was switched to is not on Keep Running's list"
            } else if a.spec.display != "kms" || a.spec.hook == "none" {
                // decide_keep's rule: without the plane hook it never gets the new lease.
                "the game it was switched to runs without the plane hook"
            } else {
                ""
            };
            a.keep = why.is_empty();
            a.keep_why = why.into();
        }
        if self.phase != Phase::Running || !a.keep {
            let why = match &*a.keep_why {
                _ if self.phase != Phase::Running => "it is not running yet",
                "" => "Keep Running is off for it",
                why => why,
            };
            ctx.log(format!(
                "launch {} cannot stay behind the home ({why}): its stage closes it",
                a.n
            ));
            return self.close_active(ctx, "a park that cannot be kept");
        }
        self.save_oom(ctx);
        self.release_lease(ctx);
        self.clear_keys(ctx);
        ctx.cancel_timer(TIMER_SPAWN_WAIT);
        ctx.cancel_timer(TIMER_STAGE);
        let mut parked = self.take_active();
        parked.parked_at = ctx.now();
        parked.request = None;
        let (n, definition) = (parked.n, parked.spec.definition.clone());
        self.parked.push(parked);
        self.publish_parked(ctx);
        self.watch_pressure(ctx);
        ctx.kmsg(format!(
            "launch {n} ({definition}) parked behind the home: {} parked",
            self.parked.len()
        ));
        // A switch: the next app takes the screen instead of Nano.
        match self.then.take() {
            Some(then) => self.start_then(ctx, then),
            None => self.nano_back(ctx),
        }
    }

    /// Each of the game's processes at oom_score_adj 900 while it is parked, the value before put back at the resume.
    fn save_oom(&mut self, ctx: &Context) {
        let a = &mut self.active;
        a.oom_saved.clear();
        if !a.cgroup {
            return;
        }
        for pid in self.tree.procs(&self.tree.game_dir(a.n)) {
            let path = oom_path(ctx, pid);
            let Ok(mut old) = atomic_file::read(&path) else {
                continue;
            };
            let end = old.iter().rposition(|c| !b"\n ".contains(c));
            old.truncate(end.map_or(0, |last| last + 1));
            if write_proc(&path, PARKED_OOM_ADJ.as_bytes()) {
                a.oom_saved.push((pid, old));
            }
        }
    }

    fn restore_oom(&mut self, ctx: &Context) {
        for (pid, old) in std::mem::take(&mut self.active.oom_saved) {
            if !write_proc(&oom_path(ctx, pid), &old) {
                ctx.log(format!("oom_score_adj of {pid} not restored"));
            }
        }
    }

    // ---- The way back ----

    /// The parked launch comes back once Nano has gone ([`Self::resume`]), on the screen that launch.json names now.
    pub(super) fn resume_parked(
        &mut self,
        ctx: &Context,
        request: &Request,
        i: usize,
        asked: &Spec,
    ) -> Answer {
        self.bring_forward(ctx, i, asked);
        self.active.resume = true;
        self.active.request = Some(request.clone());
        ctx.log(format!(
            "resume of parked launch {} ({}) asked for; waiting for Nano to exit",
            self.active.n, self.active.spec.definition
        ));
        self.phase = Phase::WaitingForNano;
        if let Err(why) = ctx.hold_nano_for_launch() {
            let mut back = self.take_active(); // where it was, still parked
            back.resume = false;
            back.request = None;
            self.parked.insert(i, back);
            self.publish_parked(ctx);
            self.watch_pressure(ctx);
            ctx.log(format!("resume refused: {why}"));
            return refuse(why);
        }
        ctx.set_timer_in(TIMER_NANO_EXIT, NANO_EXIT_WAIT_MS);
        None
    }

    /// Makes a parked launch the active one, for the screen of `asked`.
    pub(super) fn bring_forward(&mut self, ctx: &Context, i: usize, asked: &Spec) {
        self.active = self.parked.remove(i);
        self.active.to = (asked.output.clone(), asked.rotation);
        self.publish_parked(ctx);
        if self.parked.is_empty() {
            self.unwatch_pressure(ctx);
        }
    }

    /// A launch taken out of the list for a resume that does not happen, listed again; one that has lost its game or
    /// its stage since is ended there.
    pub(super) fn back_to_parked(&mut self, ctx: &Context, mut p: Active) {
        p.resume = false;
        p.request = None;
        let whole = p.can_come_back();
        let lost = match p.game {
            Some(_) => "its stage ended",
            None => "its game ended",
        };
        self.parked.push(p);
        if whole {
            self.publish_parked(ctx);
            self.watch_pressure(ctx);
            return;
        }
        self.kill_parked(ctx, self.parked.len() - 1, lost);
        self.check_parked(ctx);
    }

    /// The game or the stage of the copy that was to come back died while Nano was going (the kernel's OOM killer takes
    /// a parked app first). The user asked for the app, so it starts anew from launch.json, which Nano wrote for this
    /// request, once nothing of the old copy is left: as after an eviction a moment earlier.
    pub(super) fn start_instead_of_resume(&mut self, ctx: &Context) {
        let mut gone = std::mem::take(&mut self.active);
        ctx.log(format!(
            "parked launch {} ended before it could come back: {} starts anew",
            gone.n, gone.spec.definition
        ));
        let request = gone.request.take();
        if let Err(why) = self.prepare_launch(ctx, request.clone()) {
            self.active.request = request;
            self.active.spec = gone.spec.clone(); // what the notice names
            self.back_to_parked(ctx, gone);
            return self.fail_start(ctx, &why, true);
        }
        self.active.replaces = Some(gone.n);
        self.phase = Phase::WaitingForReplace;
        ctx.set_timer_in(TIMER_REPLACE, close_limit(gone.spec.close_grace));
        self.back_to_parked(ctx, gone); // finish_parked starts the new one, at once when nothing is left
    }

    /// A parked launch comes back (section 4): Nano has gone, so the module takes master again, makes the game a new
    /// lease and passes it with `unpark`; the stage thaws the game, restarts the overlay and the rescue, and keeps the
    /// lease for the game's plane hook, which moves the game onto it. Without a lease the game could not draw: its
    /// stage closes it instead (its ladder thaws it), and Nano comes back.
    ///
    /// It comes back on the screen Nano is on now, not on the one it was started on: a TV may have gone or come while
    /// it was parked. `unpark` then names that screen, for the stage's unplug watch and for the hook, which draws the
    /// game for it. A TV that has gone since Nano asked leaves the game parked.
    pub(super) fn resume(&mut self, ctx: &Context) {
        self.active.resume = false;
        let (output, rotation) = std::mem::take(&mut self.active.to);
        let leased = match self.active.channel {
            Some(_) => self.take_lease(ctx, &output, true),
            None => Err(NoLease::Failed(String::new())),
        };
        if let Err(NoLease::Gone(why)) = &leased {
            ctx.kmsg(format!(
                "launch {} stays behind the home: {why}",
                self.active.n
            ));
            self.answer(ctx, &format!("error:{why}"));
            clear(ctx, LAUNCH_NEXT_KIND_KEY);
            let stays = self.take_active();
            self.back_to_parked(ctx, stays);
            return self.nano_back(ctx); // on the screen that is left
        }
        self.phase = Phase::Running;
        ctx.launch_screen(&output);
        self.set_game_keys(ctx);
        self.restore_oom(ctx);
        if let Err(why) = self.unpark(ctx, leased, &output, rotation) {
            ctx.kmsg(format!(
                "resume of launch {} failed ({why}): it is closed",
                self.active.n
            ));
            self.answer(ctx, &format!("error:{why}"));
            self.active.switch_failed = true;
            self.release_lease(ctx);
            return self.close_active(ctx, &why);
        }
        self.answer(ctx, "ok");
        let a = &self.active;
        ctx.kmsg(format!(
            "launch {} ({}) resumed on {CARD_PATH}'s new lease",
            a.n, a.spec.definition
        ));
    }

    /// Tells its stage that it is back, with the new lease.
    fn unpark(
        &mut self,
        ctx: &Context,
        leased: Result<(), NoLease>,
        output: &[u8],
        rotation: i32,
    ) -> Result<(), String> {
        if self.active.channel.is_none() {
            return Err("its stage is gone".into());
        }
        leased.map_err(|why| format!("no display lease: {}", why.why()))?;
        let mut message = b"unpark".to_vec();
        if output != self.active.spec.output {
            self.active.spec.move_to(output);
            let screen = if output.is_empty() { b"-" } else { output };
            message = [&message, &b" "[..], screen, format!(" {rotation}").as_bytes()].concat();
        }
        // Before the unpark: the overlay it starts reads launch.json.
        self.write_spec_back(ctx);
        let lease = self.active.lease.as_ref().map(|lease| lease.fd.as_raw_fd());
        let told = self.active.tell(message, lease.as_slice());
        told.map_err(|e| {
            let why = strerror(code(&e));
            format!("the launch channel took no unpark: {why}")
        })
    }

    // ---- Their ends ----

    /// `launch:close:<n>`: the same package with another game or a page, asked before Nano writes the new launch's
    /// settings, which the parked program still has in memory (CU-SEEDLESS-LINUX-9). Its ladder runs now, in any phase;
    /// Nano sees its end in parked.json, then writes, then asks for the launch, which decides anew on the list as it is
    /// then. A number that is gone or closing already is no loss: Nano reads the file again.
    pub(super) fn close_for_launch(&mut self, ctx: &Context, n: i32) -> Answer {
        match self.parked_index(n) {
            Some(i) if !self.parked[i].closing => {
                self.close_parked(ctx, i, false, "Nano starts another game in it");
                ok()
            }
            _ => refuse(format!("no parked launch {n}")),
        }
    }

    /// Closes a parked launch by its ladder (or at once: `now`), or kills it when its stage is gone.
    pub(super) fn close_parked(&mut self, ctx: &Context, i: usize, now: bool, why: &str) {
        let p = &mut self.parked[i];
        p.closing = true;
        let verb = if now { CLOSE_NOW } else { CLOSE };
        if p.say(verb) {
            ctx.log(format!("parked launch {} closes ({verb}): {why}", p.n));
            self.publish_parked(ctx);
            return;
        }
        self.kill_parked(ctx, i, &format!("{why} (its stage cannot be asked)"));
    }

    /// Kills a parked launch at once: cgroup.kill, which a frozen cgroup obeys. Nano is not started again (it runs);
    /// the launch is reaped as its processes go.
    pub(super) fn kill_parked(&mut self, ctx: &Context, i: usize, why: &str) {
        let p = &mut self.parked[i];
        p.closing = true;
        ctx.kmsg(format!(
            "parked launch {} ({}) is ended: {why}",
            p.n, p.spec.definition
        ));
        self.kill(ctx, &self.parked[i]);
        self.publish_parked(ctx);
        ctx.set_timer_in(TIMER_PARKED_REAP, REAP_POLL_MS);
    }

    /// Reaps the parked launches that have ended (no stage, no game, an empty cgroup).
    pub(super) fn check_parked(&mut self, ctx: &Context) {
        let mut waiting = false;
        for i in (0..self.parked.len()).rev() {
            let p = &self.parked[i];
            if p.stage.is_some() || p.game.is_some() {
                continue;
            }
            if p.cgroup && self.populated(&self.tree.launch_dir(p.n)) {
                waiting = true; // helpers left in the cgroup: killed again, polled
                self.kill(ctx, p);
                continue;
            }
            self.finish_parked(ctx, i);
        }
        if waiting {
            ctx.set_timer_in(TIMER_PARKED_REAP, REAP_POLL_MS);
        }
    }

    fn finish_parked(&mut self, ctx: &Context, i: usize) {
        let mut p = self.parked.remove(i);
        hang_up(ctx, &mut p);
        self.drop_cgroup(ctx, p.n, p.cgroup);
        p.drop_programs(ctx);
        self.update_ports(ctx);
        ctx.kmsg(format!("parked launch {} ended", p.n));
        self.publish_parked(ctx);
        if self.parked.is_empty() {
            self.unwatch_pressure(ctx);
        }
        // A replace waited for it: the new launch starts now (Nano has gone), or once Nano has.
        if self.active.replaces == Some(p.n) {
            self.active.replaces = None;
            ctx.cancel_timer(TIMER_REPLACE);
            if self.phase == Phase::WaitingForReplace {
                self.start_launch(ctx);
            }
        }
    }

    /// A parked launch's ladder took too long: what is left of it is killed, and the new launch goes on (the killed one
    /// is reaped as its processes go).
    pub(super) fn replace_now(&mut self, ctx: &Context) {
        let replaced = self.active.replaces.take();
        if let Some(i) = replaced.and_then(|n| self.parked_index(n)) {
            let limit = close_limit(self.parked[i].spec.close_grace) / 1000;
            let why = format!("its ladder did not end within {limit} s for a replace");
            self.kill_parked(ctx, i, &why);
        }
        if self.phase == Phase::WaitingForReplace {
            self.start_launch(ctx);
        }
    }

    /// A parked launch's stage speaks only when it is closed or thawed: read everything, so a readable or hung-up
    /// channel never keeps the loop awake.
    pub(super) fn read_parked(&mut self, ctx: &Context, i: usize) {
        for _ in 0..PACKETS_AT_ONCE {
            let p = &mut self.parked[i];
            let Some(end) = p.end() else { return };
            let packet = match receive(end) {
                Err(e) if is_dry(&e) => return,
                Ok(Some(packet)) => packet,
                _ => {
                    ctx.log(format!("parked launch {}'s stage closed its channel", p.n));
                    return hang_up(ctx, p); // its exit (stage_exited) reaps it
                }
            };
            match parse_message(&packet.text) {
                Ok(FromStage::Spawn(_)) => {
                    p.say(ONE_GAME);
                }
                // Its ladder, when it is closed
                Ok(FromStage::Signal(signal)) => signal_game(ctx, p, signal),
                Ok(FromStage::Hello(_)) => {}
                _ => ctx.log(format!(
                    "parked launch {}'s stage: {}",
                    p.n,
                    show(&packet.text)
                )),
            }
        }
    }

    // ---- Memory pressure ----

    /// Section 6: memory pressure ends the oldest parked launch, as Android's lmkd ends cached apps. A PSI trigger on
    /// /proc/pressure/memory, else MemAvailable read once a second; only while a launch is parked, so an image with
    /// none parked wakes for nothing.
    pub(super) fn watch_pressure(&mut self, ctx: &Context) {
        if self.parked.is_empty() || self.psi.is_some() || ctx.timer_set(TIMER_MEM_POLL) {
            return;
        }
        match pressure_trigger(ctx) {
            Ok(psi) => {
                self.psi = Some(psi);
                ctx.log(format!("memory pressure is watched (PSI: {PSI_TRIGGER})"));
            }
            Err(why) => {
                ctx.log(format!(
                    "no PSI trigger ({why}): MemAvailable is read once a second"
                ));
                ctx.set_timer_in(TIMER_MEM_POLL, MEM_POLL_MS);
            }
        }
    }

    pub(super) fn unwatch_pressure(&mut self, ctx: &Context) {
        if let Some(psi) = self.psi.take() {
            ctx.unwatch_fd(psi.as_raw_fd());
        }
        ctx.cancel_timer(TIMER_MEM_POLL);
    }

    pub(super) fn poll_memory(&mut self, ctx: &Context) {
        if self.parked.is_empty() {
            return;
        }
        let available = mem_available_kb(&read_meminfo(ctx));
        if let Some(kb) = available.filter(|kb| *kb < EVICT_AVAILABLE_KB) {
            self.on_pressure(ctx, &format!("MemAvailable {kb} kB"));
        }
        ctx.set_timer_in(TIMER_MEM_POLL, MEM_POLL_MS);
    }

    pub(super) fn on_pressure(&mut self, ctx: &Context, why: &str) {
        let recent = |at| ctx.now() - at < EVICT_GAP_MS;
        if self.last_eviction.is_some_and(recent) {
            return;
        }
        if let Some(oldest) = self.parked.iter().position(|p| !p.closing) {
            self.last_eviction = Some(ctx.now());
            let why = format!("{why}: the oldest parked launch is evicted");
            self.kill_parked(ctx, oldest, &why);
        }
    }
}

/// The trigger, watched. Priority events only: the kernel's poll of a trigger always says readable (psi_trigger_poll),
/// which would end each parked app as soon as it is parked.
fn pressure_trigger(ctx: &Context) -> Result<File, String> {
    let mut options = OpenOptions::new();
    options.read(true).write(true).custom_flags(O_NONBLOCK);
    let failed = |e: io::Error| strerror(code(&e));
    let file = options.open(as_path(&ctx.path(PRESSURE_MEMORY)));
    let mut file = file.map_err(failed)?;
    let trigger = [PSI_TRIGGER.as_bytes(), b"\0"].concat(); // written with its NUL
    let written = file.write(&trigger).map_err(failed)?;
    if written == trigger.len() && ctx.watch_fd(file.as_raw_fd(), FD_PRESSURE, true) {
        Ok(file)
    } else {
        Err(strerror(errno()))
    }
}
