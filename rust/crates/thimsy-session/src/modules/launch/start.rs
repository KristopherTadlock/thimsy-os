// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Starting a launch's programs: thimsy-stage and the game, their command lines and environments, and what each becomes
//! between its fork and its exec.

use std::io::Write;
use std::os::fd::{AsFd, AsRawFd, OwnedFd, RawFd};
use std::rc::Rc;

use thimsy_base::sys::{ESRCH, code, strerror};
use thimsy_base::{atomic_file, show, until_nul, users};

use super::spec::LAUNCH_JSON;
use super::*;
use crate::core::accounts::{
    Accounts, NANO_GROUPS, STAGE_LIMITS, STAGE_RTPRIO, UserCreds, launch_creds, nano_creds,
};
use crate::core::gpu_env::MESA_CACHE_LIMIT_KEY;
use crate::core::launch_views::{STORAGE_DIR, nano_home_environment, plan_launch_views};
use crate::core::module::{Env, Jail, LAUNCH_FD_ENV, LAUNCH_FD_NUMBER, SpawnSpec};
use crate::core::nano_jail::{RealJailOps, apply_jail};
use crate::core::volume_policy::parse_mount_info;
use crate::io::cgroup::{join_self, move_in};
use crate::io::idmap::PRIVATE_STAGE_DIR;
use crate::io::launch_views::{
    PreparedViews, RealViewSys, ViewContext, apply_launch_views, prepare_launch_views,
};
use crate::io::privileges::{drop_to_user, give_pipes};
use crate::io::proc::log_size;
use crate::io::program_mounts::ProgramTrees;
use crate::io::sys;
use crate::modules::shader_preload::{HOOK_LIB, HOOK_LIB_32, PRELOAD_VAR};

pub const STAGE_BIN: &str = "/usr/bin/thimsy-stage";
/// Its package installs it with the program (Cap::Stage's marker).
pub const STAGE_MARKER: &str = "/usr/share/thimsy/features/stage";
const OVERLAY_SOCK: &str = "/run/thimsy/overlay.sock";
/// thimsy-rescue's socket, which the plane hook connects to beside overlay.sock (overlay.md 8.1, D13c)
const RESCUE_SOCK: &str = "/run/thimsy/rescue.sock";
/// The stage's socket, which a kept game's plane hook asks for its new lease after a resume
const STAGE_SOCK: &str = "/run/thimsy/stage.sock";
const STAGE_SOCK_ENV: &str = "THIMSY_STAGE_SOCK";
/// Thimsy's SDL2, for LD_PRELOAD (overlay.md 3.3), and the expected multilib place of the 32-bit copy (TODO(SDL-PATCH):
/// the armhf packages fix their install paths). Each is added only when the file is there.
pub const SDL_LIB: &str = "/usr/lib/libSDL2-2.0.so.0";
pub const SDL_LIB_32: &str = "/usr/lib32/libSDL2-2.0.so.0";
pub const TURN_COPY_VAR: &str = "THIMSY_TURN_COPY";
const STAGE_LOG: &str = "/run/thimsy/log/stage.log";
pub(super) const GAME_LOG: &str = "/run/thimsy/log/nano/game.log";

/// The launch channel's number in the stage
const CHANNEL_NUMBER: RawFd = 3;
/// DUAL-1: the number that the stage gets the overlay's display lease as (--lease-fd)
pub const STAGE_LEASE_NUMBER: RawFd = 4;

/// overlay.md 4.2's variables for a game: SDL_VIDEODRIVER=kmsdrm, SDL_JOYSTICK_HIDAPI=0 and SDL_JOYSTICK_DISABLE_UDEV=1
/// for a kms game; the overlay's and the rescue's sockets while a stage runs it; the plane hook in LD_PRELOAD for hook
/// mode preload, and Thimsy's SDL2 ahead of it for sdl preload (the armhf copies for abi armhf), each only when it
/// `exists`; and, on a turned output with the hook in the game, THIMSY_TURN_COPY: 1 when the launch's rotation_mode is
/// "hook" (the plane hook turns the game's frames, CU-W40-D4-4), auto for a port whose rotation_mode is "sdl" (the hook
/// turns what does not turn itself, CU-TURN-6). A wayland game (O7) gets none of them.
pub fn overlay_environment(
    game: &GameInfo,
    with_stage: bool,
    exists: impl Fn(&str) -> bool,
    env: &mut Env,
) {
    if game.display == b"wayland" {
        return; // O7's Stage sets its own
    }
    env.set("SDL_VIDEODRIVER", "kmsdrm");
    env.set("SDL_JOYSTICK_HIDAPI", "0");
    // SDL's udev monitor hears nothing from libudev-zero: with this it watches /dev/input itself, so a pad that joins
    // or leaves during a game is noticed (CU-SEEDLESS-PIN-5).
    env.set("SDL_JOYSTICK_DISABLE_UDEV", "1");
    if with_stage {
        env.set("THIMSY_OVERLAY_SOCK", OVERLAY_SOCK);
        env.set("THIMSY_RESCUE_SOCK", RESCUE_SOCK); // the stage runs thimsy-rescue beside the overlay
    }
    let field = |name: &str| game.extra.get(name.as_bytes()).map_or(&b""[..], |v| v);
    let (hook, sdl) = match &game.abi[..] {
        b"armhf" => (HOOK_LIB_32, SDL_LIB_32),
        _ => (HOOK_LIB, SDL_LIB),
    };
    // The SDL2 ahead of the hook and of a bundled one
    for (wanted, lib) in [("hook", hook), ("sdl", sdl)] {
        if field(wanted) == b"preload" && exists(lib) {
            env.prepend(PRELOAD_VAR, lib);
        }
    }
    // CU-W40-D4-4, CU-TURN-6: on a turned output the plane hook turns a game whose definition says so (rotation mode
    // "hook"), and a port: its script may start a program with an SDL of its own, which turns nothing. "auto" leaves
    // out a program that turns itself, as one on Thimsy's SDL does.
    if field("hook") == b"none" || matches!(field("rotation"), b"" | b"0") {
        return;
    }
    match field("rotation_mode") {
        b"hook" => env.set(TURN_COPY_VAR, "1"),
        b"sdl" if game.kind == b"port" => env.set(TURN_COPY_VAR, "auto"),
        _ => false,
    };
}

/// What this module adds to a game's environment.
pub(super) fn add_environment(
    ctx: &Context,
    game: &GameInfo,
    with_stage: bool,
    kept: bool,
    env: &mut Env,
) {
    overlay_environment(game, with_stage, |lib| ctx.sysfs().exists(lib), env);
    // A kept game's plane hook asks its stage for the new lease after a resume (libthimsy-plane's shell/retarget.c).
    if with_stage && kept {
        env.set(STAGE_SOCK_ENV, STAGE_SOCK);
    }
}

/// A game's environment: launch.json's env, then the session's (Context::game_environment), whose values win, except
/// LD_PRELOAD, where the session's libraries go ahead of launch.json's.
pub fn merge_game_environment(spec: &Spec, session: &Env) -> Env {
    let mut env = Env::default();
    // Init's HOME is "/", which is read-only: the game's caches and its "~" are under /storage, in the folders its view
    // opens to it (core/launch_views.rs). A definition's own HOME wins.
    env.set("HOME", STORAGE_DIR);
    for (name, value) in &spec.env {
        env.set(name, value);
    }
    for (name, value) in session.iter() {
        match name {
            PRELOAD_VAR => env.prepend(name, value),
            // A default (core/gpu_env.rs): the definition's own wins.
            MESA_CACHE_LIMIT_KEY if env.has(name) => false,
            _ => env.set(name, value),
        };
    }
    env
}

/// thimsy-stage --display <d> --def <id> [--output <connector>] --rotation <deg> (overlay.md 4.4), then the paths that
/// the stage would otherwise guess: --cgroup <the game's cgroup>, --launch <launch.json>, --sysfs <sysfs>, each left
/// out when empty.
pub fn stage_argv(
    program: &[u8],
    spec: &Spec,
    game_cgroup: &[u8],
    launch_json: &[u8],
    sysfs: &[u8],
) -> Vec<Vec<u8>> {
    let rotation = spec.rotation.to_string();
    let named: [(&str, &[u8]); 7] = [
        ("--display", spec.display.as_bytes()),
        ("--def", spec.definition.as_bytes()),
        ("--output", &spec.output),
        ("--rotation", rotation.as_bytes()),
        ("--cgroup", game_cgroup),
        ("--launch", launch_json),
        ("--sysfs", sysfs),
    ];
    let given = named.into_iter().filter(|(_, value)| !value.is_empty());
    // A NUL ends an argument, wherever launch.json had it.
    let words = given.flat_map(|(name, value)| [name.as_bytes(), until_nul(value)]);
    std::iter::once(program)
        .chain(words)
        .map(<[u8]>::to_vec)
        .collect()
}

// ---- Between the fork and the exec ----------------------------------------------------------------------------------

/// What a launch's child does before its exec, as root. Everything that can fail for want of something is made before
/// the fork.
struct ChildSetup {
    /// The cgroup.procs to join
    cgroup: Option<Vec<u8>>,
    /// RLIMIT_RTPRIO: the game's is lowered, which is always allowed, so it must be; the stage's is raised.
    rtprio: u64,
    rtprio_required: bool,
    /// For 0, 1 and 2; stdout falls back to stderr's
    stdio: [Option<OwnedFd>; 3],
    cwd: Vec<u8>,
    /// core/nano_jail.rs: applied first, as root
    jail: Jail,
    /// The game's files (io/launch_views.rs)
    views: Option<PreparedViews>,
    /// Its programs from the games drive (io/program_mounts.rs)
    programs: Option<ProgramTrees>,
    /// The user it becomes: nano for the stage, game or app for what it runs (core/accounts.rs). Its limits,
    /// RLIMIT_NICE and RLIMIT_MEMLOCK, are set while it still is root: the stage's, whose overlay and rescue screen
    /// lock their memory and raise their priority as they did as root. The game's stay as inherited.
    user: Option<(&'static str, UserCreds)>,
}

fn failed(what: &str) -> impl Fn(io::Error) -> String {
    move |e| format!("{what}: {}", strerror(code(&e)))
}

impl ChildSetup {
    fn enter(&self) -> Result<(), String> {
        let (mask, dirs) = &self.jail;
        let dirs: Vec<_> = dirs.iter().map(|dir| show(dir)).collect();
        let dirs: Vec<_> = dirs.iter().map(|dir| &**dir).collect();
        // Nano's eMMC jail (decision I40), as when Nano forked the game: fail closed, as for Nano.
        apply_jail(&RealJailOps, mask, &dirs)?;
        if let Some(views) = &self.views {
            let in_namespace = !mask.is_empty() || !dirs.is_empty();
            apply_launch_views(&RealViewSys, views, in_namespace)
                .map_err(|why| format!("the game's folders could not be prepared: {why}"))?;
        }
        if let Some(programs) = &self.programs {
            let applied = programs.apply();
            applied.map_err(|why| format!("the program could not be mounted: {why}"))?;
        }
        if let Some(cgroup) = &self.cgroup {
            join_self(cgroup)
                .map_err(failed(&format!("cannot join the cgroup {}", show(cgroup))))?;
        }
        if let Err(e) = sys::set_limit(sys::RLIMIT_RTPRIO, self.rtprio) {
            if self.rtprio_required {
                return Err(failed("RLIMIT_RTPRIO")(e));
            }
            let _ = io::stderr().write_all(b"thimsy-session: RLIMIT_RTPRIO not set\n");
        }
        let [input, output, error] = &self.stdio;
        for (number, file) in (0..).zip([input, if output.is_some() { output } else { error }, error]) {
            if let Some(file) = file {
                sys::as_standard(file.as_fd(), number).map_err(failed("stdio"))?;
            }
        }
        if !self.cwd.is_empty() {
            std::env::set_current_dir(as_path(&self.cwd))
                .map_err(failed(&format!("cd {}", show(&self.cwd))))?;
        }
        // io/privileges.rs: the limits (one that cannot be set is said in the child's log and skipped), the user, then
        // no_new_privs, so no set-uid program in the image gives a game or the stage root back.
        if let Some((name, creds)) = &self.user {
            // The pipes are the stage's (nano's): a game that opens /dev/stdout again needs them its own.
            give_pipes(creds.uid)?;
            drop_to_user(creds).map_err(|why| format!("dropping to {name}: {why}"))?;
        }
        Ok(())
    }
}

/// The views' parts that are kept from one launch to the next, made at the first
#[derive(Default)]
pub(super) struct Views {
    mounts: Option<Rc<RealMountSys>>,
    namespaces: ViewNamespaces,
}

impl Launch {
    pub(super) fn stage_installed(ctx: &Context) -> bool {
        ctx.sysfs().exists(STAGE_MARKER) && sys::may(&ctx.tool(STAGE_BIN), sys::X_OK)
    }

    pub(super) fn start_stage(&mut self, ctx: &Context) -> Result<(), String> {
        let (ours, theirs) = (self.io.channel)().map_err(failed("socketpair"))?;
        let a = &self.active;
        let root = ctx.path("");
        let game_cgroup = a.cgroup.then(|| self.tree.game_dir(a.n));
        let sysfs = ctx.fake_hw().then(|| ctx.path("/sys"));
        let mut spec = SpawnSpec::new(stage_argv(
            &ctx.tool(STAGE_BIN),
            &a.spec,
            &game_cgroup.unwrap_or_default(),
            &ctx.path(LAUNCH_JSON),
            &sysfs.unwrap_or_default(),
        ));
        let cgroup = match a.cgroup {
            true => format!("{CGROUP_MOUNT}/thimsy/launch-{}", a.n),
            false => String::new(),
        };
        spec.env = vec![
            format!("THIMSY_LAUNCH_ID={}", a.n).into(),
            [b"THIMSY_LAUNCH_KIND=", &a.spec.kind[..]].concat(),
            format!("THIMSY_LAUNCH_FD={CHANNEL_NUMBER}").into(),
            format!("THIMSY_LAUNCH_CGROUP={cgroup}").into(),
        ];
        // The overlay and the rescue screen are Nano's too.
        spec.env.extend(nano_home_environment(&root));
        // The overlay's Nano draws with the pack's driver too and has only what the stage passes on.
        spec.env.extend(ctx.gpu_environment());
        spec.log_file = ctx.path(STAGE_LOG);
        spec.new_session = true;
        spec.files = vec![(Rc::new(theirs), CHANNEL_NUMBER)];
        if let Some(lease) = a.overlay {
            // The overlay's lease: the stage keeps it and gives it to each overlay it starts.
            let number = STAGE_LEASE_NUMBER.to_string();
            spec.argv.extend(["--lease-fd".into(), number.into()]);
            spec.files.push((copied(lease)?, STAGE_LEASE_NUMBER));
        }
        let setup = ChildSetup {
            cgroup: a.cgroup.then(|| procs_of(&self.tree.stage_dir(a.n))),
            rtprio: STAGE_RTPRIO,
            rtprio_required: false,
            stdio: [None, None, None],
            cwd: Vec::new(),
            jail: ctx.launch_jail(), // the overlay's Nano and every helper inherit it
            views: None,
            programs: None,
            user: (!ctx.fake_hw()).then(|| {
                let accounts = Accounts::read(&root);
                let (creds, missing) = nano_creds(&accounts, &NANO_GROUPS, STAGE_LIMITS);
                log_missing_groups(ctx, &missing);
                ("nano", creds)
            }),
        };
        spec.pre_exec = Some(Rc::new(move || setup.enter()));
        let started = ctx.spawn_then::<Self>(spec, |me, ctx, pid, how| {
            me.stage_exited(ctx, pid, how);
        });
        let pid = started.ok_or("cannot start thimsy-stage")?;
        if !ctx.watch_fd(ours.as_raw_fd(), FD_CHANNEL, false) {
            ctx.log("the launch channel is not watched: the stage's spawn will not be seen");
        }
        let a = &mut self.active;
        a.stage = Some(pid);
        a.channel = Some(ours);
        set(ctx, STAGE_PID_KEY, pid.to_string());
        ctx.kmsg(format!(
            "launch {}: stage {pid} for {}",
            a.n, a.spec.definition
        ));
        Ok(())
    }

    /// Forks the game with the stdio given (None: the default), and gives its pid.
    pub(super) fn spawn_game(
        &mut self,
        ctx: &Context,
        stdio: [Option<OwnedFd>; 3],
    ) -> Result<i32, String> {
        let game = self.active.spec.game_info();
        let (with_stage, kept) = (self.active.with_stage, self.active.keep);
        let mine = {
            let (ctx, game) = (ctx.clone(), game.clone());
            move |env: &mut Env| add_environment(&ctx, &game, with_stage, kept, env)
        };
        let mut env = merge_game_environment(
            &self.active.spec,
            &ctx.game_environment(&game, Box::new(mine)),
        );
        let a = &mut self.active;
        let mut spec = SpawnSpec::new(a.spec.argv.iter().cloned());
        spec.log_file = ctx.path(GAME_LOG);
        // game.log is in Nano's own folder, where the game (as nano) may have removed it: made again as the folder
        // owner's first, so root's open in the child never makes a file of its own there.
        spec.log_must_exist = ctx.give_nano_log("game.log");
        a.game_log_at = log_size(&spec.log_file);
        spec.new_session = true; // its own process group: the session's quit-game reaches it
        // The game's display lease (DUAL-1): the plane hook's open() gives it for /dev/dri/card*.
        let lease = match a.given {
            Some(given) => Some(copied(given)?),
            None => a.lease.as_ref().map(|lease| Rc::clone(&lease.fd)),
        };
        if let Some(lease) = lease {
            env.set(LAUNCH_FD_ENV, LAUNCH_FD_NUMBER.to_string());
            spec.files.push((lease, LAUNCH_FD_NUMBER));
        }
        spec.env = env.entries();
        let cwd = Some(&a.spec.cwd).filter(|cwd| !cwd.is_empty());
        let mut setup = ChildSetup {
            cgroup: a.cgroup.then(|| procs_of(&self.tree.game_dir(a.n))),
            rtprio: 0,
            rtprio_required: true,
            stdio,
            cwd: cwd.map(|cwd| ctx.path(cwd)).unwrap_or_default(),
            jail: ctx.launch_jail(),
            views: None,
            programs: None,
            user: None,
        };
        let is_port = a.spec.kind == b"port";
        let mut becomes = String::new();
        if !ctx.fake_hw() {
            let accounts = Accounts::read(&ctx.path(""));
            let (creds, missing) = launch_creds(&accounts, &a.spec.kind).ok_or_else(|| {
                format!("no user for a launch of kind \"{}\"", show(&a.spec.kind))
            })?;
            log_missing_groups(ctx, &missing);
            let name = match creds.uid {
                users::UID_APP => "app",
                _ => "game",
            };
            let uinput = if is_port { " with uinput" } else { "" };
            becomes = format!(" as {name}{uinput}");
            setup.user = Some((name, creds));
        }
        self.active.drop_programs(ctx); // the game before this one's, whose last process has gone
        let mounted = ctx.mount_programs(&self.active.spec.argv);
        self.active.trouble = mounted.as_ref().err().cloned();
        let programs = mounted?;
        self.active.programs = programs.as_ref().map(|p| Rc::clone(&p.devices));
        if setup.user.is_some() {
            // The session's own are gone once the child has been forked.
            setup.programs = programs.map(|p| p.trees);
            setup.views = Some(self.prepare_views(ctx)?);
        }
        spec.pre_exec = Some(Rc::new(move || setup.enter()));
        if is_port {
            self.active.ran_port = true; // for the whole launch, whatever its next game is
            self.update_ports(ctx);
        }
        let program = show(&self.active.spec.argv[0]).into_owned();
        let started = ctx.spawn_then::<Self>(spec, |me, ctx, pid, how| {
            me.game_exited(ctx, pid, how);
        });
        let pid = started.ok_or_else(|| format!("cannot start {program}"))?;
        let a = &mut self.active;
        // Before the stage hears of the game: it takes a game whose cgroup is empty for one that has ended, and the
        // child joins only after its mounts (ChildSetup). The child's own join stays, for a move that fails here.
        if a.cgroup
            && let Err(e) = move_in(&self.tree.game_dir(a.n), pid)
            && code(&e) != ESRCH
        {
            let why = strerror(code(&e));
            ctx.log(format!("the game {pid} is not in its cgroup yet: {why}"));
        }
        a.game = Some(pid);
        a.game_spawned = true;
        a.end = ProgramEnd::default();
        a.game_since = ctx.now();
        set(ctx, GAME_PID_KEY, pid.to_string());
        ctx.kmsg(format!("launch {}: game {pid} ({program}){becomes}", a.n));
        Ok(pid)
    }

    /// The files that the launch sees (ROOT-ORDERS-2); an error when it must not start.
    fn prepare_views(&mut self, ctx: &Context) -> Result<PreparedViews, String> {
        let spec = &self.active.spec;
        let plan = plan_launch_views(&spec.kind, spec.definition.as_bytes(), spec.user_definition);
        let mut plan = plan.ok_or_else(|| {
            format!("no files for a launch of kind \"{}\"", show(&spec.kind))
        })?;
        plan.emulator_home = spec.user_home.clone();
        plan.cover_system = ctx.sysfs().exists(programs::LIST_FILE);
        let text = atomic_file::read(b"/proc/self/mountinfo");
        let text = text.map_err(|_| "/proc/self/mountinfo cannot be read")?;
        let views = ViewContext {
            sys: &RealViewSys,
            mounts: &**self.views.mounts.get_or_insert_default(),
            namespaces: &self.views.namespaces,
            mount_info: &parse_mount_info(&text),
            stage_root: &ctx.path(PRIVATE_STAGE_DIR),
            log: &|line| ctx.log(line),
        };
        prepare_launch_views(&views, &plan)
    }
}

fn procs_of(cgroup: &[u8]) -> Vec<u8> {
    [cgroup, b"/cgroup.procs"].concat()
}

/// A copy of a descriptor that another module keeps (Module::launch_fds), for one child
fn copied(fd: RawFd) -> Result<Rc<OwnedFd>, String> {
    thimsy_base::sys::copy_above(fd, 3)
        .map(Rc::new)
        .map_err(failed("launch descriptor"))
}

fn log_missing_groups(ctx: &Context, missing: &[String]) {
    for group in missing {
        ctx.log(format!(
            "no group {group} in /etc/group: the launch runs without it"
        ));
    }
}
