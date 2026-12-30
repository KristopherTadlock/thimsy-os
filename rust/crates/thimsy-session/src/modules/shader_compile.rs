// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! ShaderCompile (SHADER-CUSTOM, W40-D6b; docs/linux/slang-global-shaders.md 4.10; linux/docs/session.md "Shader
//! compiles"; DECISIONS.md CU-W40-D6-2): runs thimsy-shaderc for Nano's Custom shader rows. The policy (when to
//! compile, the cache lookup, what the result means) is Nano's shared nano/shade/ShadeCompile.h, the same on every
//! build; this module is only the Linux spawn behind it, nanoplat's spawnShaderCompiler, and nano_rules::shade_compile
//! is what the two agree on.
//!
//!   - Nano writes /run/thimsy/shaderc/job (an id, the preset, the roots, the built-in bundles, the panel) and sends
//!     the request "shaderc". The job carries only what Nano chooses; the cache, the files it writes and every limit
//!     are fixed here (linux_job), so a job cannot point shaderc at another cache or lift a limit.
//!   - The answer is "ok" once the job is read and started (or queued, below), "error:<why>" for a job that cannot be
//!     read. Every job Nano can name by its id ends with sys.thimsy.shaderc.result = "<id> <how> <code>"
//!     (result_value), which Nano polls for its id; shaderc's stderr is in /run/thimsy/shaderc/stderr and its status
//!     file beside it, both for Nano to read (the session reads neither).
//!   - One compile at a time. A job while one runs replaces it: the running one is killed (its result is still
//!     published under its own id, which Nano no longer waits for) and the new one starts when it has gone. Nano's
//!     launcher sends one at a time anyway; this covers a Nano that restarted mid-compile.
//!   - A kill that does not take: a shaderc waiting in the kernel for a failing drive or a share that does not answer
//!     dies only when that wait ends. [`KILL_WAIT_MS`] after the kill its job gets its result all the same and the next
//!     one may start, in the second cgroup name while the first is held. With [`STUCK_MAX`] such processes left, a job
//!     is answered not_started at once.
//!   - Limits (4.10): its own cgroup /sys/fs/cgroup/thimsy/shaderc with memory.max 256 MiB (128 MiB on a device with
//!     1.5 GiB of RAM or less) and memory.swap.max 0; without the memory controller, its RSS is looked at every second
//!     instead and it is killed past the same limit (shaderc's own --max-mem, RLIMIT_DATA, is there in both cases).
//!     Killed after 60 s. nice 10, idle I/O, oom_score_adj 500, and whenever a game runs SCHED_IDLE and the least share
//!     for its session ([`session_nice`]; looked at on start and every second).
//!   - It runs as Nano's user (io/privileges.rs), and /run/thimsy/shaderc is given to nano.
//!   - How it ended: exited with its code; killed at 60 s: timed_out; a memory.events oom_kill, or the RSS watch:
//!     out_of_memory; another signal: signalled with the signal; 126 or 127 (the sandbox or the exec failed before
//!     shaderc ran) and a spawn that failed: not_started.
//!
//! Fake hardware (--fake-hw): the tool directory's thimsy-shaderc, as the session's user, no cgroup join and no
//! privilege drop; the cgroup is still made under the fake root so the tests see it.
//!
//! Nothing per frame: a 1 s timer runs only while a compile runs.

use std::fs::OpenOptions;
use std::os::unix::fs::OpenOptionsExt;
use std::rc::Rc;

use nano_rules::shade_compile::{
    BINARY, CompileJob, Ended, JOB_FILE, RESULT_KEY, RUN_DIR, STDERR_FILE, VERB, job_parse,
    linux_job, result_value, shaderc_args,
};
use thimsy_base::number::Pieces;
use thimsy_base::process::{SIGKILL, Status, send_signal, set_idle_policy};
use thimsy_base::session_weight::LEAST_SESSION_NICE;
use thimsy_base::sys::{O_NOFOLLOW, code, strerror};
use thimsy_base::users::{GID_NANO, UID_NANO};
use thimsy_base::{atomic_file, path as as_path, show};
use thimsy_swap::report::meminfo;

use crate::core::bytes::parent;
use crate::core::Ms;
use crate::core::launch_views::nano_home_environment;
use crate::core::module::{Context, Declarations, Module, Request, SpawnSpec};
use crate::core::node_policy::Owner;
use crate::io::cgroup::{CgroupTree, join_self};
use crate::io::privileges::drop_privileges;
use crate::io::proc::{set_session_nice, stderr_to};
use crate::io::run_paths::{own_dir, read_regular_in};

pub fn make() -> Box<dyn Module> {
    with_system(Box::new(Device::default()))
}

pub fn with_system(system: Box<dyn System>) -> Box<dyn Module> {
    Box::new(ShaderCompile {
        system,
        running: None,
        next: None,
        stuck: 0,
    })
}

/// How a child's end reads. `killed_for`: why the module killed it, when that was for the time or the memory;
/// `oom_kill`: the cgroup's oom_kill count went up while it ran.
pub fn end_of(status: Status, killed_for: Option<Ended>, oom_kill: bool) -> Ended {
    match (killed_for, status) {
        (Some(why), _) => why,
        _ if oom_kill => Ended::OutOfMemory,
        (_, Status::Signaled(signal)) => Ended::Signalled(signal),
        // io/proc.rs: 126 is the child failing before exec, 127 the exec itself. shaderc's own codes are 0, 1, 2 and
        // 64.
        (_, Status::Exited(code @ (126 | 127))) => Ended::NotStarted(code),
        (_, Status::Exited(code)) => Ended::Exited(code),
        (_, Status::Stopped) => Ended::Exited(0),
    }
}

/// The nice value of shaderc's session (io/proc.rs): the least there is while a game runs, else the job's.
pub fn session_nice(idle: bool, job_nice: i32) -> i32 {
    if idle { LEAST_SESSION_NICE } else { job_nice }
}

/// VmRSS in KiB from /proc/<pid>/status.
pub fn rss_kb_of(status: &[u8]) -> Option<i64> {
    let lines = status.split(|c| *c == b'\n');
    let mut values = lines.filter_map(|line| line.strip_prefix(b"VmRSS:"));
    values.find_map(|value| Pieces(value).number())
}

// ---- The system side ------------------------------------------------------------------------------------------------

/// What the module does outside the session's own services; the tests put theirs here.
pub trait System {
    /// Kills a compile that an earlier session left (one that crashed), and makes the run folder, Nano's. An error when
    /// the folder cannot be made.
    fn prepare(&mut self, ctx: &Context) -> Result<(), String>;
    /// The job file's text, not through a link.
    fn read_job(&self, ctx: &Context) -> Option<Vec<u8>>;
    /// 0 when it is not known
    fn ram_bytes(&self) -> u64;
    fn binary(&self, ctx: &Context) -> Vec<u8>;
    /// The cgroup for one compile, and whether memory.max holds the limit there. An error when none could be made (the
    /// compile then runs without one, under the RSS watch).
    fn make_cgroup(&mut self, ctx: &Context, memory_max: u64) -> Result<bool, String>;
    /// shaderc's start for a job, in the cgroup when one was made, at the lowest priority from the start when `idle`.
    fn spec(&mut self, ctx: &Context, job: &CompileJob, idle: bool) -> SpawnSpec;
    /// SIGKILL to all of it: the cgroup's processes and its process group.
    fn kill(&self, ctx: &Context, pid: i32);
    /// memory.events' oom_kill of the cgroup; None without one.
    fn oom_kills(&self, ctx: &Context) -> Option<i64>;
    /// Its RSS in KiB; None when it has gone.
    fn rss_kb(&self, ctx: &Context, pid: i32) -> Option<i64>;
    /// The lowest priority, or the job's again.
    fn set_idle(&self, ctx: &Context, pid: i32, idle: bool);
    /// Removes the cgroup once its processes have gone.
    fn remove_cgroup(&mut self, ctx: &Context) -> Result<(), String>;
}

/// The helper cgroup's names under /sys/fs/cgroup/thimsy: the second is for a compile that starts while a killed one
/// still holds the first ([`STUCK_MAX`]).
const CGROUP_NAMES: [&str; 2] = ["shaderc", "shaderc-2"];

/// The device's, or the fake hardware's under --fake-hw
#[derive(Default)]
pub struct Device {
    /// The running job's cgroup
    dir: Option<Vec<u8>>,
    /// The running job's
    nice: i32,
}

fn tree(ctx: &Context) -> CgroupTree {
    CgroupTree::new(ctx.path("/sys/fs/cgroup"), ctx.fake_hw())
}

impl System for Device {
    fn prepare(&mut self, ctx: &Context) -> Result<(), String> {
        // A compile that a crashed session left has nobody to end it at its time limit.
        let tree = tree(ctx);
        for name in CGROUP_NAMES {
            let _ = tree.kill(&tree.helper_dir(name)); // no such cgroup, nearly always
        }
        let dir = ctx.path(RUN_DIR);
        let make = |dir: &[u8]| {
            let made = atomic_file::make_dirs(dir, 0o755);
            made.map_err(|e| format!("make {}: {}", show(dir), strerror(code(&e))))
        };
        if ctx.fake_hw() {
            return make(&dir);
        }
        // Nano's folder, in /run/thimsy where nano can replace a folder it owns: given through its own descriptor at
        // every start, so a link left in its place is refused (io/run_paths.rs).
        make(parent(&dir))?;
        let nano = Owner {
            uid: UID_NANO,
            gid: GID_NANO,
            mode: 0o755,
        };
        own_dir(&dir, nano)
    }

    fn read_job(&self, ctx: &Context) -> Option<Vec<u8>> {
        // Nano's folder and Nano's file: neither is followed when it is a link, and a FIFO or a device in the job's
        // place is refused without waiting on it, so nothing nano leaves there holds the session's loop or makes root
        // read another file. No job is 64 KiB long.
        let name = JOB_FILE.strip_prefix(RUN_DIR)?.strip_prefix('/')?;
        read_regular_in(&ctx.path(RUN_DIR), name.as_bytes(), 64 * 1024).ok()
    }

    fn ram_bytes(&self) -> u64 {
        let text = atomic_file::read(b"/proc/meminfo").unwrap_or_default();
        let total = meminfo(&text, "MemTotal").and_then(|bytes| bytes.try_into().ok());
        total.unwrap_or(0) // the smaller limit
    }

    fn binary(&self, ctx: &Context) -> Vec<u8> {
        match ctx.fake_hw() {
            true => ctx.tool("thimsy-shaderc"),
            false => BINARY.into(),
        }
    }

    fn make_cgroup(&mut self, ctx: &Context, memory_max: u64) -> Result<bool, String> {
        self.dir = None;
        let tree = tree(ctx);
        tree.ensure_mounted(&ctx.path("/proc/self/mounts"))?;
        let mut result = Err(String::new());
        for name in CGROUP_NAMES {
            result = tree.make_helper(name, memory_max);
            if result.is_ok() {
                self.dir = Some(tree.helper_dir(name));
                break;
            } // else a killed one is still in it
        }
        result
    }

    fn spec(&mut self, ctx: &Context, job: &CompileJob, idle: bool) -> SpawnSpec {
        self.nice = job.nice;
        let fake = ctx.fake_hw();
        let stderr = ctx.path(STDERR_FILE);
        let cgroup = self.dir.as_ref().filter(|_| !fake);
        let procs = cgroup.map(|dir| [&dir[..], b"/cgroup.procs"].concat());
        let in_child = move || {
            let why = |step: &str, e| format!("{step}: {}", strerror(code(&e)));
            if let Some(procs) = &procs {
                join_self(procs).map_err(|e| why("join the shaderc cgroup", e))?;
            }
            if idle {
                set_idle_policy(0, true);
            }
            if !fake {
                drop_privileges(Some((UID_NANO, GID_NANO)))?;
            }
            // As Nano's user, so a link Nano left there is followed with Nano's rights only.
            let file = OpenOptions::new()
                .write(true)
                .create(true)
                .truncate(true)
                .mode(0o644)
                .custom_flags(O_NOFOLLOW)
                .open(as_path(&stderr))
                .map_err(|e| why(&format!("open {}", show(&stderr)), e))?;
            stderr_to(&file).map_err(|e| why("dup2", e))
        };
        let argv = [job.binary.clone()].into_iter().chain(shaderc_args(job));
        SpawnSpec {
            env: nano_home_environment(&ctx.path("")).to_vec(), // it runs as Nano's user
            new_session: true, // its own process group, so a kill reaches all of it
            nice: job.nice,
            session_nice: session_nice(idle, job.nice),
            oom_score_adj: 500,
            ioprio_idle: true,
            pre_exec: Some(Rc::new(in_child)),
            ..SpawnSpec::new(argv)
        }
    }

    fn kill(&self, ctx: &Context, pid: i32) {
        let real = !ctx.fake_hw();
        if let Some(dir) = &self.dir {
            let tree = tree(ctx);
            let _ = tree.kill(dir);
            if real {
                for pid in tree.procs(dir) {
                    let _ = send_signal(pid, SIGKILL); // before 5.14's cgroup.kill
                }
            }
        }
        if pid > 1 && real {
            let _ = send_signal(-pid, SIGKILL);
        }
    }

    fn oom_kills(&self, ctx: &Context) -> Option<i64> {
        tree(ctx).oom_kills(self.dir.as_ref()?)
    }

    fn rss_kb(&self, ctx: &Context, pid: i32) -> Option<i64> {
        let status = ctx.path(format!("/proc/{pid}/status"));
        rss_kb_of(&atomic_file::read(&status).ok()?)
    }

    fn set_idle(&self, ctx: &Context, pid: i32, idle: bool) {
        if pid <= 1 {
            return;
        }
        set_session_nice(pid, session_nice(idle, self.nice), &ctx.path(""));
        if ctx.fake_hw() {
            return;
        }
        // Every thread: a policy is per thread.
        let Ok(threads) = std::fs::read_dir(format!("/proc/{pid}/task")) else {
            return;
        };
        for thread in threads.flatten() {
            if let Some(thread) = thread.file_name().to_str().and_then(|n| n.parse().ok()) {
                set_idle_policy(thread, idle);
            }
        }
    }

    fn remove_cgroup(&mut self, ctx: &Context) -> Result<(), String> {
        match self.dir.take() {
            Some(dir) => tree(ctx).remove_dir(&dir),
            None => Ok(()),
        }
    }
}

// ---- The module -----------------------------------------------------------------------------------------------------

const TICK: i32 = 1;
const TICK_MS: Ms = 1000;
/// For a killed shaderc to go, before its job ends without it
pub const KILL_WAIT_MS: Ms = 5000;
/// Killed ones still there: no compile starts beside them.
pub const STUCK_MAX: u32 = 2;

struct Running {
    pid: i32,
    id: u32,
    started_at: Ms,
    timeout: Ms,
    memory_kb: i64,
    /// memory.max holds the limit (else the RSS watch)
    limited: bool,
    /// oom_kill at the start
    oom_base: Option<i64>,
    idle: bool,
    killed_for: Option<Ended>,
    killed_at: Option<Ms>,
}

struct ShaderCompile {
    system: Box<dyn System>,
    running: Option<Running>,
    /// The job that replaces the running one, started when it has gone
    next: Option<(u32, CompileJob)>,
    /// Killed, given up on ([`KILL_WAIT_MS`]), and not gone yet
    stuck: u32,
}

fn publish(ctx: &Context, id: u32, end: Ended) {
    let value = result_value(id, end);
    ctx.log(format!("result {value}"));
    ctx.set(RESULT_KEY, value);
}

impl ShaderCompile {
    fn begin(&mut self, ctx: &Context, id: u32, job: &CompileJob) {
        if self.stuck >= STUCK_MAX {
            let stuck = self.stuck;
            ctx.log(format!(
                "job {id} not started: {stuck} killed shaderc processes have not gone"
            ));
            return publish(ctx, id, Ended::NotStarted(0));
        }
        let memory_max = u64::from(job.memory_mb) << 20;
        let limited = self.system.make_cgroup(ctx, memory_max);
        let limited = limited.unwrap_or_else(|why| {
            ctx.log(format!(
                "no cgroup for shaderc ({why}): watching its RSS instead"
            ));
            false
        });
        let oom_base = self.system.oom_kills(ctx);
        let idle = ctx.game_pgid() > 0;
        let spec = self.system.spec(ctx, job, idle);
        let Some(pid) = ctx.spawn_then(spec, Self::ended) else {
            self.remove_cgroup(ctx);
            ctx.log(format!("could not start shaderc for job {id}"));
            return publish(ctx, id, Ended::NotStarted(0));
        };
        self.running = Some(Running {
            pid,
            id,
            started_at: ctx.now(),
            timeout: job.timeout_ms,
            memory_kb: i64::from(job.memory_mb) * 1024,
            limited,
            oom_base,
            idle,
            killed_for: None,
            killed_at: None,
        });
        let watch = if limited { "" } else { " (RSS watch)" };
        let game = if idle { " (idle: a game runs)" } else { "" };
        let preset = show(&job.wanted.preset);
        ctx.log(format!("job {id}: shaderc {pid} for {preset}{watch}{game}"));
        ctx.set_timer_in(TICK, TICK_MS);
    }

    fn remove_cgroup(&mut self, ctx: &Context) {
        if let Err(why) = self.system.remove_cgroup(ctx) {
            ctx.log(format!("shaderc cgroup: {why}"));
        }
    }

    /// The answer to a request: the job is read, and started or queued.
    fn take_job(&mut self, ctx: &Context) -> Result<(), Vec<u8>> {
        let text = self.system.read_job(ctx).ok_or("no job")?;
        let (id, wanted) = job_parse(&text).inspect_err(|why| {
            ctx.log(format!("refused a job: {}", show(why)));
        })?;
        let mut job = linux_job(wanted, &self.system.binary(ctx), self.system.ram_bytes());
        for path in [&mut job.cache_dir, &mut job.meta_path, &mut job.status_path] {
            *path = ctx.path(&path);
        }
        let Some(running) = &mut self.running else {
            self.begin(ctx, id, &job);
            return Ok(());
        };
        // The newer job wins; this one starts when the running one has gone.
        if let Some((dropped, _)) = self.next.replace((id, job)) {
            publish(ctx, dropped, Ended::NotStarted(0));
        }
        if running.killed_at.is_none() {
            ctx.log(format!("job {id} replaces job {}", running.id));
            running.killed_at = Some(ctx.now());
            self.system.kill(ctx, running.pid);
        }
        Ok(())
    }

    fn ended(&mut self, ctx: &Context, pid: i32, status: Status) {
        let Some(running) = self.running.take_if(|running| running.pid == pid) else {
            // One given up on: its job has its result already.
            self.stuck = self.stuck.saturating_sub(1);
            ctx.log(format!("killed shaderc {pid} has gone"));
            return;
        };
        let ooms = self.system.oom_kills(ctx);
        let base = running.oom_base.filter(|base| *base >= 0);
        let oom = base.is_some_and(|base| ooms > Some(base));
        // A replaced job reads as signalled: Nano no longer waits for its id.
        self.finish(ctx, running.id, end_of(status, running.killed_for, oom));
    }

    /// The running job has ended: its result, and the job that waited for it.
    fn finish(&mut self, ctx: &Context, id: u32, end: Ended) {
        ctx.cancel_timer(TICK);
        self.remove_cgroup(ctx);
        publish(ctx, id, end);
        if let Some((id, job)) = self.next.take() {
            self.begin(ctx, id, &job);
        }
    }

    /// Why the running job is to be killed now, if it is.
    fn over_a_limit(&self, ctx: &Context, running: &Running) -> Option<Ended> {
        let id = running.id;
        if ctx.now() - running.started_at >= running.timeout {
            let seconds = running.timeout / 1000;
            ctx.log(format!("job {id}: shaderc passed {seconds} s"));
            return Some(Ended::TimedOut);
        }
        if running.limited {
            return None;
        }
        let kb = self.system.rss_kb(ctx, running.pid)?;
        let most = running.memory_kb;
        (kb > most).then(|| {
            ctx.log(format!(
                "job {id}: shaderc's RSS {kb} KiB passed {most} KiB"
            ));
            Ended::OutOfMemory
        })
    }
}

impl Module for ShaderCompile {
    fn name(&self) -> &'static str {
        "ShaderCompile"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb(VERB);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        if let Err(why) = self.system.prepare(ctx) {
            ctx.log(why); // a request then fails on the job
        }
        // A result from a session before names a job no Nano waits for now.
        ctx.set(RESULT_KEY, "");
        true
    }

    fn stop(&mut self, ctx: &Context) {
        ctx.cancel_timer(TICK);
        self.next = None;
        if let Some(running) = &self.running {
            self.system.kill(ctx, running.pid);
        }
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Option<String> {
        if !request.arg.is_empty() {
            return Some("error:shaderc takes no argument".into());
        }
        Some(match self.take_job(ctx) {
            Ok(()) => "ok".into(),
            Err(why) => format!("error:{}", show(&why)),
        })
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        let Some(mut running) = self.running.take() else {
            return;
        };
        let (id, pid) = (running.id, running.pid);
        match running.killed_at {
            None => {
                running.killed_for = self.over_a_limit(ctx, &running);
                if running.killed_for.is_some() {
                    running.killed_at = Some(ctx.now());
                    self.system.kill(ctx, pid);
                }
            }
            Some(at) if ctx.now() - at >= KILL_WAIT_MS => {
                // It waits in the kernel, for a failing drive or a share that does not answer. Nothing of shaderc runs
                // again, so its job ends here and the next one need not wait for the drive.
                ctx.log(format!("job {id}: killed shaderc {pid} has not gone"));
                self.stuck += 1;
                let end = end_of(Status::Signaled(SIGKILL), running.killed_for, false);
                return self.finish(ctx, id, end);
            }
            Some(_) => {}
        }
        let idle = ctx.game_pgid() > 0;
        if idle != running.idle {
            running.idle = idle;
            self.system.set_idle(ctx, pid, idle);
        }
        self.running = Some(running);
        ctx.set_timer_in(TICK, TICK_MS);
    }
}
