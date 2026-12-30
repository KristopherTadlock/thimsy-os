// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! ShaderCompile (SHADER-CUSTOM, W40-D6b): a job read and run with the session's own paths and limits, the result under
//! the job's id, a newer job replacing a running one, the 60 s timeout, the RSS watch without a memory cgroup, a cgroup
//! oom_kill, SCHED_IDLE and the least share while a game runs, a killed compile that does not go and one a crashed
//! session left. The helper cgroup itself: io/tests/cgroup.rs.

use std::cell::{Cell, RefCell};
use std::ops::Deref;
use std::rc::Rc;

use nano_rules::shade_compile::{
    CACHE_DIR, CompileJob, Ended, JOB_FILE, JOB_ID_MAX, RESULT_KEY, STATUS_FILE, STDERR_FILE,
    Wanted, linux_job,
};
use thimsy_base::process::{SIGKILL, Status, send_signal};

use crate::core::module::{Context, Declarations, Module, Request, SpawnSpec};
use crate::io::proc::{Waited, spawn, wait_child};
use crate::io::sys::session_of;
use crate::modules::shader_compile::*;
use crate::testing::{Rig, text};

const KILLED: Status = Status::Signaled(SIGKILL);
const JOB: &str = "id 7\npreset /data/media/0/RetroArch/shaders/crt.slangp\nroot /data/media/0/RetroArch/shaders\n";
const PROCS: &str = "/sys/fs/cgroup/thimsy/shaderc";

/// What the module's own system side does and saw
struct Seen {
    job: RefCell<Option<String>>,
    ram: Cell<u64>,
    cgroup_ok: Cell<bool>,
    limited: Cell<bool>,
    memory_max: Cell<u64>,
    ooms: Cell<i64>,
    rss: Cell<i64>,
    /// The jobs that were started, and whether at the lowest priority
    started: RefCell<Vec<(CompileJob, bool)>>,
    killed: RefCell<Vec<i32>>,
    idles: RefCell<Vec<bool>>,
    cgroups_made: Cell<u32>,
    cgroups_removed: Cell<u32>,
}

struct Fake(Rc<Seen>);

impl System for Fake {
    fn prepare(&mut self, _ctx: &Context) -> Result<(), String> {
        Ok(())
    }

    fn read_job(&self, _ctx: &Context) -> Option<Vec<u8>> {
        self.0.job.borrow().clone().map(String::into_bytes)
    }

    fn ram_bytes(&self) -> u64 {
        self.0.ram.get()
    }

    fn binary(&self, _ctx: &Context) -> Vec<u8> {
        b"/usr/bin/thimsy-shaderc".into()
    }

    fn make_cgroup(&mut self, _ctx: &Context, memory_max: u64) -> Result<bool, String> {
        self.0.memory_max.set(memory_max);
        if !self.0.cgroup_ok.get() {
            return Err("no cgroup".into());
        }
        self.0.cgroups_made.set(self.0.cgroups_made.get() + 1);
        Ok(self.0.limited.get())
    }

    fn spec(&mut self, _ctx: &Context, job: &CompileJob, idle: bool) -> SpawnSpec {
        self.0.started.borrow_mut().push((job.clone(), idle));
        SpawnSpec::new(["shaderc"])
    }

    fn kill(&self, _ctx: &Context, pid: i32) {
        self.0.killed.borrow_mut().push(pid);
    }

    fn oom_kills(&self, _ctx: &Context) -> Option<i64> {
        self.0.cgroup_ok.get().then(|| self.0.ooms.get())
    }

    fn rss_kb(&self, _ctx: &Context, _pid: i32) -> Option<i64> {
        Some(self.0.rss.get())
    }

    fn set_idle(&self, _ctx: &Context, _pid: i32, idle: bool) {
        self.0.idles.borrow_mut().push(idle);
    }

    fn remove_cgroup(&mut self, _ctx: &Context) -> Result<(), String> {
        self.0.cgroups_removed.set(self.0.cgroups_removed.get() + 1);
        Ok(())
    }
}

struct ShadercRig {
    rig: Rig,
    seen: Rc<Seen>,
}

impl Deref for ShadercRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

impl ShadercRig {
    fn new() -> Self {
        let seen = Rc::new(Seen {
            job: RefCell::new(Some(JOB.into())),
            ram: Cell::new(2 << 30),
            cgroup_ok: Cell::new(true),
            limited: Cell::new(true),
            memory_max: Cell::new(0),
            ooms: Cell::new(0),
            rss: Cell::new(1000),
            started: RefCell::default(),
            killed: RefCell::default(),
            idles: RefCell::default(),
            cgroups_made: Cell::new(0),
            cgroups_removed: Cell::new(0),
        });
        let module = with_system(Box::new(Fake(Rc::clone(&seen))));
        let rig = Rig::of(module, "{}");
        rig.next_pid.set(900);
        Self { rig, seen }
    }

    fn started() -> Self {
        let r = Self::new();
        r.start();
        assert!(r.running("ShaderCompile"));
        r
    }

    /// Nano's next job
    fn job(&self, text: &str) {
        *self.seen.job.borrow_mut() = Some(text.into());
    }

    fn result(&self) -> String {
        self.value(RESULT_KEY)
    }

    /// The presets that were started so far
    fn presets(&self) -> Vec<String> {
        let started = self.seen.started.borrow();
        started
            .iter()
            .map(|(j, _)| text(&j.wanted.preset))
            .collect()
    }

    fn kills(&self) -> usize {
        self.seen.killed.borrow().len()
    }
}

#[test]
fn end_of_reads_the_wait_status() {
    let end = |status| end_of(status, None, false);
    assert_eq!(end(Status::Exited(0)), Ended::Exited(0));
    assert_eq!(end(Status::Exited(2)), Ended::Exited(2));
    assert_eq!(end(Status::Signaled(11)), Ended::Signalled(11));
    let killed_for = |why| end_of(KILLED, Some(why), false);
    assert_eq!(killed_for(Ended::TimedOut), Ended::TimedOut);
    assert_eq!(end_of(KILLED, None, true), Ended::OutOfMemory);
    assert_eq!(killed_for(Ended::OutOfMemory), Ended::OutOfMemory);
    assert_eq!(end(Status::Exited(126)), Ended::NotStarted(126));
    assert_eq!(end(Status::Exited(127)), Ended::NotStarted(127));
}

#[test]
fn rss_of_status() {
    let status = b"Name:\tthimsy-shaderc\nVmPeak:\t 9000 kB\nVmRSS:\t   12345 kB\n";
    assert_eq!(rss_kb_of(status), Some(12345));
    assert_eq!(rss_kb_of(b"Name:\tzombie\n"), None);
}

#[test]
fn runs_the_job_with_the_sessions_paths_and_limits() {
    let r = ShadercRig::started();
    assert_eq!(r.result(), "");
    // A job that tries to choose the cache or a limit is refused: those are the session's.
    r.job(&format!("{JOB}cache /tmp/elsewhere\n"));
    assert_eq!(r.ask("3:shaderc"), "error:unknown line: cache");
    assert!(r.presets().is_empty());

    r.job(&format!("{JOB}panel 640x480\n"));
    assert_eq!(r.ask("4:shaderc"), "ok");
    let started = r.seen.started.borrow().clone();
    assert_eq!(started.len(), 1);
    let (job, idle) = &started[0];
    assert_eq!(job.binary, b"/usr/bin/thimsy-shaderc");
    assert_eq!(
        text(&job.wanted.preset),
        "/data/media/0/RetroArch/shaders/crt.slangp"
    );
    // Under the test's root, as with --fake-hw
    assert_eq!(job.cache_dir, r.root().at(CACHE_DIR));
    assert_eq!(job.status_path, r.root().at(STATUS_FILE));
    assert_eq!(job.memory_mb, 256); // 2 GiB of RAM
    assert_eq!(job.wanted.panel, Some((640, 480)));
    assert_eq!(r.seen.memory_max.get(), 256 << 20);
    assert!(!idle);
    assert!(r.logged("job 7: shaderc 900 for /data/media/0/RetroArch/shaders/crt.slangp"));

    r.finish(0, 0);
    assert_eq!(r.result(), "7 exited 0");
    assert_eq!(r.seen.cgroups_made.get(), 1);
    assert_eq!(r.seen.cgroups_removed.get(), 1);
    r.advance(120_000); // no tick left to time out a compile that has gone
    assert_eq!(r.kills(), 0);
}

#[test]
fn small_devices_get_the_smaller_limit() {
    let r = ShadercRig::started();
    r.seen.ram.set(1 << 30);
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.seen.started.borrow()[0].0.memory_mb, 128);
    assert_eq!(r.seen.memory_max.get(), 128 << 20);
}

#[test]
fn an_unreadable_job_or_argument_is_refused() {
    let r = ShadercRig::started();
    assert_eq!(r.ask("shaderc:x"), "error:shaderc takes no argument");
    *r.seen.job.borrow_mut() = None;
    assert_eq!(r.ask("shaderc"), "error:no job");
    assert!(r.presets().is_empty());
}

/// Nano's ids come from its clock and stay within nine digits (ShadeCompile.h jobId, kJobIdMax): the largest one runs
/// and its result carries it; one digit more is not a job.
#[test]
fn the_largest_job_id_runs_and_a_longer_one_is_refused() {
    let r = ShadercRig::started();
    let preset = "/data/media/0/RetroArch/shaders/crt.slangp";
    r.job(&format!("id {JOB_ID_MAX}\npreset {preset}\n"));
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.presets().len(), 1);
    r.finish(0, 0);
    assert_eq!(r.result(), "999999999 exited 0");
    r.job(&format!("id 1036800000\npreset {preset}\n")); // a clock's 12 days
    assert_eq!(r.ask("shaderc"), "error:bad id");
    assert_eq!(r.presets().len(), 1);
}

#[test]
fn a_failed_start_is_not_started() {
    let r = ShadercRig::started();
    r.fail_spawn.set(true);
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.result(), "7 not_started 0");
    assert_eq!(r.seen.cgroups_removed.get(), 1);
    // None runs: the next one starts at once.
    r.fail_spawn.set(false);
    r.ask("shaderc");
    assert_eq!(r.pids(), [900]);
}

#[test]
fn times_out_after_sixty_seconds() {
    let r = ShadercRig::started();
    r.ask("shaderc");
    r.advance(59000);
    assert_eq!(r.kills(), 0);
    r.advance(1000);
    assert_eq!(*r.seen.killed.borrow(), [900]);
    r.advance(1000);
    assert_eq!(r.kills(), 1); // once
    r.end(0, KILLED);
    assert_eq!(r.result(), "7 timed_out 0");
}

#[test]
fn without_a_memory_cgroup_it_watches_the_rss() {
    let r = ShadercRig::started();
    r.seen.limited.set(false);
    r.ask("shaderc");
    assert!(r.logged("(RSS watch)"));
    r.seen.rss.set(256 * 1024); // at the limit: kept
    r.advance(1000);
    assert_eq!(r.kills(), 0);
    r.seen.rss.set(256 * 1024 + 1);
    r.advance(1000);
    assert_eq!(r.kills(), 1);
    r.end(0, KILLED);
    assert_eq!(r.result(), "7 out_of_memory 0");
}

#[test]
fn no_cgroup_at_all_still_runs_under_the_rss_watch() {
    let r = ShadercRig::started();
    r.seen.cgroup_ok.set(false);
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.presets().len(), 1);
    assert!(r.logged("watching its RSS"));
    r.seen.rss.set(1 << 30);
    r.advance(1000);
    assert_eq!(r.kills(), 1);
}

#[test]
fn the_cgroups_oom_kill_is_out_of_memory() {
    let r = ShadercRig::started();
    r.seen.ooms.set(2); // from earlier runs
    r.ask("shaderc");
    r.seen.rss.set(1 << 30); // memory.max holds it: no RSS kill
    r.advance(1000);
    assert_eq!(r.kills(), 0);
    r.seen.ooms.set(3);
    r.end(0, KILLED);
    assert_eq!(r.result(), "7 out_of_memory 0");
}

#[test]
fn idle_while_a_game_runs() {
    let r = ShadercRig::started();
    r.game_pgid.set(4321);
    r.ask("shaderc");
    assert!(r.seen.started.borrow()[0].1);
    assert!(r.logged("(idle: a game runs)"));
    r.game_pgid.set(0);
    r.advance(1000);
    assert_eq!(*r.seen.idles.borrow(), [false]);
    r.game_pgid.set(4400);
    r.advance(1000);
    assert_eq!(*r.seen.idles.borrow(), [false, true]);
}

/// Gives a test a module's context, for the system side alone.
struct Uses<F>(F);

impl<F: FnMut(&Context) + 'static> Module for Uses<F> {
    fn name(&self) -> &'static str {
        "Uses"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb("use");
    }

    fn on_request(&mut self, ctx: &Context, _request: &Request) -> Option<String> {
        self.0(ctx);
        Some("used".into())
    }
}

/// The system side: the least share for its session while a game runs, the job's own afterwards.
#[test]
fn its_session_gives_way_to_a_game() {
    assert_eq!(session_nice(true, 10), 19);
    assert_eq!(session_nice(false, 10), 10);
    // A process that leads a session of its own.
    let pid = spawn(&SpawnSpec::new(["sleep", "60"])).expect("sleep");
    for _ in 0..500 {
        if session_of(pid) == pid {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(10));
    }
    let specs: Rc<RefCell<Vec<SpawnSpec>>> = Rc::default();
    let shares: Rc<RefCell<Vec<String>>> = Rc::default();
    let (made, read) = (Rc::clone(&specs), Rc::clone(&shares));
    let file = format!("/proc/{pid}/autogroup");
    let share = file.clone();
    let uses = move |ctx: &Context| {
        let job = CompileJob {
            nice: 10,
            ..linux_job(Wanted::default(), b"/tools/thimsy-shaderc", 0)
        };
        let mut device = Device::default();
        for idle in [true, false] {
            made.borrow_mut().push(device.spec(ctx, &job, idle));
            ctx.sysfs().write(&share, "").expect("the file");
            device.set_idle(ctx, pid, idle);
            let text = ctx.sysfs().read_line(&share).unwrap_or_default();
            read.borrow_mut().push(crate::testing::text(text));
        }
    };
    let r = Rig::of(Box::new(Uses(uses)), "{}");
    r.start();
    r.write(&file, "");
    assert_eq!(r.ask("use"), "used");
    let nices: Vec<_> = specs
        .borrow()
        .iter()
        .map(|s| (s.nice, s.session_nice))
        .collect();
    assert_eq!(nices, [(10, 19), (10, 10)]);
    assert_eq!(*shares.borrow(), ["19", "10"]);
    send_signal(pid, SIGKILL).expect("its end");
    assert!(matches!(wait_child(pid, 5000), Waited::Ended(_)));
}

#[test]
fn a_newer_job_replaces_the_running_one() {
    let r = ShadercRig::started();
    r.ask("shaderc");
    r.job("id 8\npreset /a.slangp\n");
    assert_eq!(r.ask("shaderc"), "ok");
    assert!(r.logged("job 8 replaces job 7"));
    assert_eq!(r.kills(), 1);
    // A third before the first has gone: the second is dropped, under its own id.
    r.job("id 9\npreset /b.slangp\n");
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.result(), "8 not_started 0");
    assert_eq!(r.kills(), 1);
    assert_eq!(r.presets().len(), 1);

    r.end(0, KILLED);
    assert_eq!(r.presets().len(), 2);
    assert_eq!(r.presets()[1], "/b.slangp");
    r.finish(1, 1);
    assert_eq!(r.result(), "9 exited 1");
    assert_eq!(r.presets().len(), 2); // none waited any more
}

/// A preset on a drive or share that stops answering: shaderc waits in the kernel, where SIGKILL does not reach it. Its
/// job still ends as timed out, and the next preset compiles.
#[test]
fn a_killed_compile_that_does_not_go_still_ends_its_job() {
    let r = ShadercRig::started();
    r.ask("shaderc");
    r.advance(60000);
    assert_eq!(r.kills(), 1);
    r.advance(KILL_WAIT_MS - 1);
    assert_eq!(r.result(), "");
    r.advance(1000);
    assert_eq!(r.result(), "7 timed_out 0");

    r.job("id 8\npreset /a.slangp\n");
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.pids(), [900, 901]);
    // The first one goes at last: that says nothing about the job that runs now.
    r.end(0, KILLED);
    assert_eq!(r.result(), "7 timed_out 0");
    assert!(r.logged("killed shaderc 900 has gone"));
    r.finish(1, 0);
    assert_eq!(r.result(), "8 exited 0");
}

/// The same, with the next preset picked by a Nano that restarted while the first one hung.
#[test]
fn a_job_that_waits_for_a_killed_compile_starts_without_it() {
    let r = ShadercRig::started();
    r.ask("shaderc");
    r.job("id 8\npreset /a.slangp\n");
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.kills(), 1);
    r.advance(1000);
    assert_eq!(r.presets().len(), 1);
    r.advance(KILL_WAIT_MS);
    assert_eq!(r.presets().len(), 2);
    assert_eq!(r.presets()[1], "/a.slangp");
    assert_eq!(r.result(), "7 signalled 9");
    r.finish(1, 0);
    assert_eq!(r.result(), "8 exited 0");
    assert_eq!(r.presets().len(), 2);
}

/// Each one left keeps its memory: with two of them a job is refused at once, until one has gone.
#[test]
fn with_two_killed_compiles_left_a_job_is_not_started() {
    let r = ShadercRig::started();
    for _ in 0..2 {
        assert_eq!(r.ask("shaderc"), "ok");
        r.advance(60000);
        r.advance(KILL_WAIT_MS);
    }
    assert_eq!(r.presets().len(), 2);
    r.job("id 9\npreset /a.slangp\n");
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.result(), "9 not_started 0");
    assert_eq!(r.presets().len(), 2);
    r.end(0, KILLED);
    r.job("id 10\npreset /a.slangp\n");
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.presets().len(), 3);
    r.finish(2, 0);
    assert_eq!(r.result(), "10 exited 0");
}

/// The module's own system side, on the fake tree. A session that crashed left a compile running, with nobody to end it
/// after 60 s: the next session kills what is in its cgroup.
#[test]
fn a_compile_an_earlier_session_left_is_killed_at_start() {
    let r = Rig::of(make(), "{}");
    let kill = format!("{PROCS}/cgroup.kill");
    r.write(&kill, "");
    r.start();
    assert!(r.running("ShaderCompile"));
    assert_eq!(r.read(&kill), "1");
}

/// While a killed compile still holds the first cgroup (here: a file that rmdir cannot remove), the next one gets the
/// second, with its memory limit.
#[test]
fn the_next_compile_keeps_its_memory_limit_beside_a_killed_one() {
    let r = Rig::of(make(), "{}");
    r.write("/sys/fs/cgroup/cgroup.controllers", "cpu io memory pids\n");
    r.write(PROCS, "in use");
    r.start();
    r.write(JOB_FILE, "id 7\npreset /a.slangp\n");
    assert_eq!(r.ask("shaderc"), "ok");
    assert_eq!(r.spawned().len(), 1);
    let max = r.read(&format!("{PROCS}-2/memory.max"));
    let limits: [u64; 2] = [256 << 20, 128 << 20];
    assert!(
        limits.map(|bytes| bytes.to_string()).contains(&max),
        "{max}"
    );
    assert!(!r.logged("watching its RSS"));
}

#[test]
fn stop_kills_the_running_compile() {
    let r = ShadercRig::started();
    r.ask("shaderc");
    r.host.stop();
    assert_eq!(r.kills(), 1);
}

#[test]
fn a_stale_result_is_cleared_at_start() {
    let r = ShadercRig::new();
    r.set(RESULT_KEY, "3 exited 0");
    r.start();
    assert_eq!(r.result(), "");
}

/// A program that is really started that way: what it says goes to Nano's file, in place of an older run's.
#[test]
fn what_the_compiler_says_is_for_nano_to_read() {
    let ended: Rc<Cell<Option<Waited>>> = Rc::default();
    let end = Rc::clone(&ended);
    let uses = move |ctx: &Context| {
        let mut device = Device::default();
        device.prepare(ctx).expect("the folder");
        let job = linux_job(Wanted::default(), b"ls", 0); // which knows no --preset
        let spec = device.spec(ctx, &job, true);
        end.set(Some(wait_child(spawn(&spec).expect("ls"), 20000)));
    };
    let r = Rig::of(Box::new(Uses(uses)), "{}");
    r.start();
    r.write(STDERR_FILE, "from an older run");
    assert_eq!(r.ask("use"), "used");
    assert!(matches!(ended.get(), Some(Waited::Ended(Status::Exited(code))) if code != 126));
    let said = r.read(STDERR_FILE);
    assert!(said.contains("preset") && !said.contains("older"), "{said}");
}
