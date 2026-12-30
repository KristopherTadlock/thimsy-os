// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Modules that tell what they were told, driven through ModuleHost: a verb (answered now and later), a uevent of the
//! subsystem it declared, key watches on a run key and on persist.* keys, timers, sleep steps in the sleep plan, a doze
//! reason, what it adds to an environment, and what a module's own call brings back to it.

use std::cell::RefCell;
use std::rc::Rc;

use thimsy_base::process::Status;
use thimsy_base::uevent::Uevent;

use crate::core::module::*;
use crate::core::requests::{Verb, VerbTable, done_value, parse_request};
use crate::core::sleep_plan::{SleepContext, Step, plan_sleep};
use crate::core::{Ms, NEVER};
use crate::testing::{FakeServices, Rig, text, uevent};

/// What the probe saw.
#[derive(Default)]
struct Seen {
    started: bool,
    stopped: bool,
    /// name|arg
    requests: Vec<String>,
    /// action subsystem
    uevents: Vec<String>,
    /// key=value
    keys: Vec<String>,
    /// The clock at each timer
    timers: Vec<Ms>,
    /// pre:<id> or post:<id>
    steps: Vec<String>,
    exits: Vec<(i32, Status)>,
    /// The request it answers later
    later: Option<Request>,
    /// device.json, read at the start
    fan_pwm: String,
    doze: Option<String>,
}

type Shared = Rc<RefCell<Seen>>;

struct Probe(Shared);

impl Module for Probe {
    fn name(&self) -> &'static str {
        "Probe"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb("probe:")
            .verb("probe-later")
            .uevents("power_supply")
            .watch("sys.test.mode")
            .watch("persist.test.")
            .sleep_step(SleepPhase::PreSuspend, rank::BACKLIGHT, "pre")
            .sleep_step(SleepPhase::PostWake, rank::WAKE_BACKLIGHT + 50, "post")
            .sleep_step(SleepPhase::PreSuspend, 5000, "last");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let mut seen = self.0.borrow_mut();
        seen.started = true;
        seen.fan_pwm = text(ctx.device()["fan"]["pwm"].as_bytes().unwrap_or_default());
        ctx.set_timer_in(1, 1000);
        true
    }

    fn stop(&mut self, _ctx: &Context) {
        self.0.borrow_mut().stopped = true;
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        let mut seen = self.0.borrow_mut();
        seen.requests
            .push(format!("{}|{}", request.name, text(&request.arg)));
        if request.name == "probe-later" {
            seen.later = Some(request.clone());
            return None;
        }
        match &*request.arg {
            b"fail" => return refuse("asked to fail"),
            b"sleep" => ctx.request("sleep"),
            b"again" => ctx.hear_next_write("sys.test.mode"),
            b"run" => {
                let spec = SpawnSpec::new([ctx.tool("probe-tool")]);
                ctx.spawn_then(spec, |probe: &mut Probe, _, pid, status| {
                    probe.0.borrow_mut().exits.push((pid, status));
                });
            }
            _ => {}
        }
        ok()
    }

    fn on_uevent(&mut self, ctx: &Context, event: &Uevent) {
        let mut seen = self.0.borrow_mut();
        let told = format!("{} {}", text(&event.action), text(event.get("SUBSYSTEM")));
        seen.uevents.push(told);
        // A request it took to answer later is answered once something happens, as a real one would be.
        if let Some(request) = seen.later.take() {
            ctx.answer(&request, "ok");
        }
    }

    fn on_key_changed(&mut self, _ctx: &Context, key: &str, value: &[u8]) {
        let told = format!("{key}={}", text(value));
        self.0.borrow_mut().keys.push(told);
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        let mut seen = self.0.borrow_mut();
        if id == 1 {
            seen.timers.push(ctx.now());
            if seen.timers.len() < 3 {
                ctx.set_timer_in(1, 1000);
            }
        }
    }

    fn nano_environment(&mut self, _ctx: &Context, env: &mut Env) {
        env.set("PROBE", "1");
        env.set("ALSA_CARD", "9");
    }

    fn game_environment(&mut self, _ctx: &Context, game: &GameInfo, env: &mut Env) {
        if game.hook != b"off" {
            let armhf = game.abi == b"armhf";
            env.append(
                "LD_PRELOAD",
                if armhf {
                    "/usr/lib32/probe.so"
                } else {
                    "/usr/lib/probe.so"
                },
            );
        }
    }

    fn on_sleep_step(&mut self, _ctx: &Context, phase: SleepPhase, id: &str) {
        let phase = if phase == SleepPhase::PreSuspend {
            "pre"
        } else {
            "post"
        };
        self.0.borrow_mut().steps.push(format!("{phase}:{id}"));
    }

    fn doze_reason(&mut self, _ctx: &Context) -> Option<String> {
        self.0.borrow().doze.clone()
    }
}

/// Sorts before Probe; its claims on "sleep" and "probe:" are refused (the second is Probe's loss); it panics on a
/// uevent.
struct Alpha;

impl Module for Alpha {
    fn name(&self) -> &'static str {
        "Alpha"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb("sleep")
            .verb("probe:")
            .verb("eject:x")
            .verb("alpha");
        wants.uevents("power_supply").uevents("drm");
    }

    fn on_uevent(&mut self, _ctx: &Context, _event: &Uevent) {
        panic!("boom");
    }

    fn nano_environment(&mut self, _ctx: &Context, env: &mut Env) {
        env.set("PROBE", "0");
    }

    fn on_request(&mut self, _ctx: &Context, _request: &Request) -> Answer {
        ok()
    }
}

/// Its start fails: it is left out.
struct Broken;

impl Module for Broken {
    fn name(&self) -> &'static str {
        "Broken"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb("broken")
            .uevents("extcon")
            .watch("persist.broken.key");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        ctx.set_timer_in(7, 10);
        false
    }

    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        ctx.log("a module that did not start got a uevent");
    }
}

type Told = Rc<RefCell<Vec<String>>>;

/// Tells of its start, its stop and its timers in a list it shares with others of its kind. The test sets its timers
/// through `ctx`.
struct Teller {
    name: &'static str,
    told: Told,
    starts: bool,
    ctx: Rc<RefCell<Option<Context>>>,
}

impl Teller {
    fn new(name: &'static str, told: &Told, starts: bool) -> Self {
        Self {
            name,
            told: Rc::clone(told),
            starts,
            ctx: Rc::default(),
        }
    }

    fn tell(&self, what: String) {
        self.told.borrow_mut().push(what);
    }
}

impl Module for Teller {
    fn name(&self) -> &'static str {
        self.name
    }

    fn start(&mut self, ctx: &Context) -> bool {
        *self.ctx.borrow_mut() = Some(ctx.clone());
        self.tell(format!("start {}", self.name));
        self.starts
    }

    fn stop(&mut self, _ctx: &Context) {
        self.tell(format!("stop {}", self.name));
    }

    fn on_timer(&mut self, _ctx: &Context, id: i32) {
        self.tell(format!("{} {id}", self.name));
    }
}

fn rig() -> (Rig, Shared) {
    let seen = Shared::default();
    let modules: Vec<Box<dyn Module>> = vec![
        Box::new(Probe(Rc::clone(&seen))),
        Box::new(Broken),
        Box::new(Alpha),
    ];
    let device = r#"{"fan": {"pwm": "/sys/class/hwmon/hwmon0/pwm1"}}"#;
    let rig = Rig::new(modules, FakeServices::new(device, "h700"));
    rig.set("sys.test.mode", "a");
    rig.set("persist.test.one", "1");
    rig.start();
    (rig, seen)
}

/// "probe:" with an argument, to Probe by its index (Alpha holds the verb).
fn to_probe(rig: &Rig, arg: &str) -> Option<String> {
    let request = Request {
        verb: Verb::Module,
        module: rig.parse("probe-later").expect("Probe's verb").module,
        name: "probe:".into(),
        arg: arg.into(),
        ..Request::default()
    };
    rig.host.request(&request)
}

fn said(answer: &str) -> Option<String> {
    Some(answer.to_owned())
}

// ---- The pieces ----

#[test]
fn verb_table_claims_and_matches() {
    let mut t = VerbTable::default();
    t.add("perf:", 0).expect("perf:");
    t.add("launch", 1).expect("launch");
    t.add("reboot:safe", 2).expect("reboot:safe");
    t.add("perf:fixed-", 3).expect("perf:fixed-");
    assert!(t.add("perf:", 4).is_err_and(|why| why.contains("claimed")));
    assert!(t.add("sleep", 4).is_err()); // a built-in's bare name
    assert!(t.add("eject:x", 4).is_err()); // a built-in that takes an argument
    assert!(t.add("brightness:", 4).is_err());
    assert!(t.add("17:x", 4).is_err()); // reads as a sequence number
    assert!(t.add("a b", 4).is_err());
    assert!(t.add(":x", 4).is_err());
    assert!(t.add("", 4).is_err());

    let find = |body: &'static str| {
        let found = t.find(body.as_bytes());
        found.map(|(owner, name, arg)| (owner, name.to_owned(), text(arg)))
    };
    let found = |owner, name: &str, arg: &str| Some((owner, name.to_owned(), arg.to_owned()));
    assert_eq!(find("perf:max"), found(0, "perf:", "max"));
    assert_eq!(find("perf:fixed-on"), found(3, "perf:fixed-", "on")); // the longest prefix
    assert_eq!(find("launch"), found(1, "launch", ""));
    assert_eq!(find("launch:now"), found(1, "launch", "now"));
    assert_eq!(find("launcher"), None);
    assert_eq!(find("reboot:safe"), found(2, "reboot:safe", ""));
    assert_eq!(find("reboot:safely"), None);
    assert_eq!(find("perf"), None);
}

#[test]
fn built_ins_win_and_module_requests_parse() {
    let mut t = VerbTable::default();
    t.add("reboot:safe", 0).expect("reboot:safe");
    t.add("perf:", 1).expect("perf:");
    let read = |value: &[u8]| parse_request(value, Some(&t));
    assert_eq!(read(b"reboot").expect("reboot").verb, Verb::Reboot);
    let r = read(b"12:reboot:safe").expect("reboot:safe");
    assert_eq!((r.verb, r.module, &*r.seq), (Verb::Module, Some(0), "12"));
    assert_eq!((&*r.name, &*r.arg), ("reboot:safe", &b""[..]));
    let r = read(b"perf:max").expect("perf:max");
    assert_eq!(r.module, Some(1));
    assert_eq!(text(done_value(&r, "ok")), "perf:ok"); // unnumbered: the prefix without its ':'
    // Without the table the built-in errors stay as they were.
    let why = parse_request(b"reboot:safe", None).expect_err("a built-in's argument");
    assert!(why.contains("takes no argument"));
    assert!(read(b"dance").is_err_and(|why| why.contains("unknown")));
    assert!(read(b"perf:m\x01x").is_err()); // control bytes
    assert_eq!(Verb::Module.name(), "module");
}

#[test]
fn env_set_append_and_entries() {
    let mut e = Env::default();
    assert!(e.set_entry(b"GALLIUM_DRIVER=softpipe"));
    assert!(e.set("ALSA_CARD", "1"));
    assert!(e.set("ALSA_CARD", "0")); // replaced in place
    assert!(e.append("LD_PRELOAD", "/a.so"));
    assert!(e.append("LD_PRELOAD", "/b.so"));
    assert!(e.prepend("LD_PRELOAD", "/first.so"));
    assert!(!e.set("1BAD", "x"));
    assert!(!e.set("A-B", "x"));
    assert!(!e.set("NL", "a\nb"));
    assert!(!e.set_entry(b"NOEQUALS"));
    let entries: Vec<String> = e.entries().iter().map(text).collect();
    let want = [
        "GALLIUM_DRIVER=softpipe",
        "ALSA_CARD=0",
        "LD_PRELOAD=/first.so:/a.so:/b.so",
    ];
    assert_eq!(entries, want);
    e.unset("ALSA_CARD");
    assert!(!e.has("ALSA_CARD"));
    assert_eq!(e.get("ALSA_CARD"), b"");
    assert!(e.set("_X1", ""));
    assert!(!e.set("", "x"));
    assert!(e.set_entry(b"OPTS=a=1,b=2")); // the name ends at the first '='
    assert_eq!(e.get("OPTS"), b"a=1,b=2");
}

#[test]
fn key_patterns_keys_and_prefixes() {
    assert!(key_pattern_matches(
        "sys.thimsy.dock.idle",
        "sys.thimsy.dock.idle"
    ));
    assert!(!key_pattern_matches(
        "sys.thimsy.dock.idle",
        "sys.thimsy.dock.idle2"
    ));
    assert!(key_pattern_matches("persist.test.", "persist.test.one"));
    assert!(!key_pattern_matches("persist.test.", "persist.test."));
    assert!(!key_pattern_matches("persist.test.", "persist.testx"));
    assert!(key_pattern_matches(
        "persist.sys.gammaeq*",
        "persist.sys.gammaeq_band1"
    ));
    assert!(!key_pattern_matches("", "x"));
}

// ---- The host ----

#[test]
fn starts_in_name_order_and_leaves_out_a_failed_start() {
    let (rig, seen) = rig();
    assert!(seen.borrow().started);
    assert_eq!(seen.borrow().fan_pwm, "/sys/class/hwmon/hwmon0/pwm1");
    assert_eq!(rig.host.names(), ["Alpha", "Probe"]);
    assert!(rig.logged("Broken: not started"));
    assert!(rig.logged("Alpha: verb refused: verb 'sleep' is a built-in"));
    assert!(rig.logged("Probe: verb refused: verb 'probe:' is claimed already"));
    assert!(rig.logged("Alpha: verb refused: verb 'eject:x' belongs to the built-in eject"));
    // Alpha sorts first, so it holds "probe:"; Probe keeps "probe-later".
    let subsystems: Vec<String> = rig.host.subsystems().into_iter().collect();
    assert_eq!(subsystems, ["drm", "power_supply"]); // not Broken's extcon
    assert!(rig.host.watches_persist_keys());
    // Broken's timer went with it.
    rig.advance(20);
    assert_eq!(rig.host.next_deadline(), 11000);
    rig.host.stop();
    assert!(seen.borrow().stopped);
    assert_eq!(rig.host.next_deadline(), NEVER);
}

#[test]
fn verbs_now_and_later() {
    let (rig, seen) = rig();
    assert_eq!(rig.ask("4:alpha:x"), "ok");
    assert_eq!(rig.ask("5:probe-later:abc"), ""); // answered later
    assert_eq!(seen.borrow().requests, ["probe-later|abc"]);
    assert_eq!(rig.answers.borrow().len(), 0);
    // The module answers through its context when its work is done (here: the next uevent); the fake records what the
    // session would write into sys.thimsy.session.done.
    rig.host.uevent(&uevent("change", "power_supply", &[]));
    assert_eq!(*rig.answers.borrow(), ["5:ok"]);
}

#[test]
fn a_request_for_a_module_that_did_not_start_is_an_error() {
    let (rig, _) = rig();
    assert_eq!(rig.ask("6:broken"), "error:Broken is not running");
}

#[test]
fn uevents_go_to_the_modules_that_declared_them() {
    let (rig, seen) = rig();
    rig.host.uevent(&uevent("change", "power_supply", &[]));
    rig.host.uevent(&uevent("change", "block", &[]));
    rig.host.uevent(&uevent("add", "extcon", &[])); // only Broken asked, and it did not start
    assert_eq!(seen.borrow().uevents, ["change power_supply"]);
    assert!(!rig.logged("a module that did not start got a uevent"));
    // Alpha panicked on the same event: logged, and both keep running.
    assert!(rig.logged("Alpha: uevent panicked: boom"));
    assert_eq!(rig.host.names().len(), 2);
}

#[test]
fn key_watches_see_changes_only() {
    let (rig, seen) = rig();
    rig.host.key_changed("sys.test.mode"); // still "a", the value at the start
    assert_eq!(seen.borrow().keys.len(), 0);
    rig.set_key("sys.test.mode", "b");
    rig.host.key_changed("sys.test.mode"); // the same value again
    rig.set_key("sys.other", "1"); // nobody watches it
    rig.set_key("sys.test.mode", ""); // removed
    assert_eq!(seen.borrow().keys, ["sys.test.mode=b", "sys.test.mode="]);
}

#[test]
fn a_module_can_ask_to_hear_a_keys_next_write_whatever_its_value() {
    let (rig, seen) = rig();
    rig.set_key("sys.test.mode", "b");
    assert_eq!(to_probe(&rig, "again"), said("ok"));
    rig.host.key_changed("sys.test.mode"); // written again with the same value: told once
    rig.host.key_changed("sys.test.mode"); // and after that a same-value write is no news again
    assert_eq!(seen.borrow().keys, ["sys.test.mode=b", "sys.test.mode=b"]);
}

#[test]
fn persist_keys_through_the_persist_file() {
    let (rig, seen) = rig();
    rig.host.persist_changed(); // nothing changed since the start
    assert_eq!(seen.borrow().keys.len(), 0);
    rig.set("persist.test.two", "2");
    rig.set("persist.test.one", "11");
    rig.set("persist.other", "x");
    rig.host.persist_changed();
    assert_eq!(
        seen.borrow().keys,
        ["persist.test.one=11", "persist.test.two=2"]
    );
    seen.borrow_mut().keys.clear();
    rig.set("persist.test.one", "");
    rig.host.persist_changed();
    assert_eq!(seen.borrow().keys, ["persist.test.one="]);
}

#[test]
fn timers_run_on_the_fake_clock() {
    let (rig, seen) = rig();
    assert_eq!(rig.host.next_deadline(), 11000);
    rig.advance(999);
    assert_eq!(seen.borrow().timers.len(), 0);
    rig.advance(1);
    rig.advance(1500); // late: it runs once, then sets the next from now
    assert_eq!(rig.host.next_deadline(), 13500);
    rig.advance(1000);
    assert_eq!(seen.borrow().timers, [11000, 12500, 13500]);
    assert_eq!(rig.host.next_deadline(), NEVER); // it stops after three
}

#[test]
fn sleep_steps_and_the_doze_reason() {
    let (rig, seen) = rig();
    let c = SleepContext {
        has_backlight: true,
        state_offered: "mem".into(),
        module_steps: rig.host.sleep_steps(),
        ..SleepContext::default()
    };
    assert_eq!(c.module_steps.len(), 3);
    let p = plan_sleep(&c);
    for step in p.sleep.iter().chain(&p.wake) {
        if let Step::Module(step) = step {
            rig.host.run_sleep_step(step.hook);
        }
    }
    assert_eq!(seen.borrow().steps, ["pre:pre", "pre:last", "post:post"]);
    let order: Vec<String> = p.sleep.iter().map(ToString::to_string).collect();
    let want = [
        "set sys.thimsy.power.state=sleeping",
        "backlight off",
        "module Probe pre",
        "sync",
        "module Probe last",
        "suspend /sys/power/state mem",
    ];
    assert_eq!(order, want);

    assert_eq!(rig.host.doze_reason(), None);
    seen.borrow_mut().doze = said("an MTP copy runs");
    assert_eq!(rig.host.doze_reason(), said("Probe: an MTP copy runs"));
    seen.borrow_mut().doze = None;
    assert_eq!(rig.host.doze_reason(), None);
}

#[test]
fn environment_contributions_in_name_order() {
    let (rig, _) = rig();
    let mut nano = Env::default();
    nano.set("GALLIUM_DRIVER", "softpipe");
    nano.set("ALSA_CARD", "1"); // the session's own choice, which a module may replace
    rig.host.nano_environment(&mut nano);
    // Alpha (first) says PROBE=0, Probe (later) replaces it.
    let entries: Vec<String> = nano.entries().iter().map(text).collect();
    assert_eq!(
        entries,
        ["GALLIUM_DRIVER=softpipe", "ALSA_CARD=9", "PROBE=1"]
    );

    let game = |abi: &str, hook: &str| {
        rig.game_environment(&GameInfo {
            definition: "retroarch".into(),
            kind: "retroarch".into(),
            abi: abi.into(),
            hook: hook.into(),
            ..GameInfo::default()
        })
    };
    assert_eq!(
        text(game("aarch64", "on").get("LD_PRELOAD")),
        "/usr/lib/probe.so"
    );
    assert_eq!(
        text(game("armhf", "on").get("LD_PRELOAD")),
        "/usr/lib32/probe.so"
    );
    assert!(!game("armhf", "off").has("LD_PRELOAD"));
}

#[test]
fn children_and_requests_go_through_the_session() {
    let (rig, seen) = rig();
    assert_eq!(to_probe(&rig, "run"), said("ok"));
    assert_eq!(rig.spawned_args(0), ["/tools/probe-tool"]);
    assert!(rig.finish(0, 0));
    assert_eq!(seen.borrow().exits, [(700, Status::Exited(0))]);

    assert_eq!(to_probe(&rig, "sleep"), said("ok"));
    assert_eq!(*rig.requests.borrow(), ["sleep"]);
    assert_eq!(to_probe(&rig, "fail"), said("error:asked to fail"));
}

#[test]
fn nothing_runs_after_stop() {
    let (rig, seen) = rig();
    rig.host.stop();
    rig.host.uevent(&uevent("change", "power_supply", &[]));
    rig.set_key("sys.test.mode", "z");
    rig.advance(5000);
    let seen = seen.borrow();
    assert_eq!(
        (seen.uevents.len(), seen.keys.len(), seen.timers.len()),
        (0, 0, 0)
    );
    assert_eq!(rig.host.doze_reason(), None);
}

/// Launch counts on it: it ends the game before DualScreen takes back the game's screens. A start that fails is an
/// everyday case: Leds on each device without RGB LEDs.
#[test]
fn stops_in_reverse_order_past_a_failed_start() {
    let told = Told::default();
    let teller = |name, starts| Box::new(Teller::new(name, &told, starts)) as Box<dyn Module>;
    let modules = vec![teller("C", true), teller("B", false), teller("A", true)];
    let rig = Rig::new(modules, FakeServices::new("{}", ""));
    rig.start();
    assert_eq!(told.take(), ["start A", "start B", "start C"]);
    rig.host.stop();
    rig.host.stop(); // once only
    assert_eq!(told.take(), ["stop C", "stop A"]);
}

/// Launch, Shares and Syncthing have several timers at once; AudioCard and DualScreen set theirs again at each uevent,
/// to act once the events have settled.
#[test]
fn a_timer_set_again_moves_and_the_earliest_is_next() {
    let told = Told::default();
    let (a, b) = (Teller::new("A", &told, true), Teller::new("B", &told, true));
    let (of_a, of_b) = (Rc::clone(&a.ctx), Rc::clone(&b.ctx));
    let rig = Rig::new(vec![Box::new(a), Box::new(b)], FakeServices::new("{}", ""));
    rig.start(); // its clock starts at 10000
    told.take();
    let (a, b) = (of_a.take().expect("A's context"), of_b.take().expect("B's"));
    a.set_timer(1, 11000);
    a.set_timer(2, 10500);
    b.set_timer(1, 10800);
    assert_eq!(rig.host.next_deadline(), 10500);
    a.set_timer(2, 12000); // moved before it fired
    a.cancel_timer(1);
    assert_eq!(rig.host.next_deadline(), 10800);
    rig.advance(799);
    assert_eq!(told.borrow().len(), 0);
    rig.advance(1201); // both are due: by their time, not by their module's name
    assert_eq!(told.take(), ["B 1", "A 2"]);
    assert_eq!(rig.host.next_deadline(), NEVER);
}

/// Each module names itself after its file, and the list comes sorted.
#[test]
fn the_list_is_sorted_and_named() {
    let modules = crate::modules::all();
    let names: Vec<&str> = modules.iter().map(|m| m.name()).collect();
    assert!(names.iter().all(|name| !name.is_empty()));
    assert!(names.is_sorted_by(|a, b| a < b), "{names:?}");
}

// ---- Calls that would come back to the module that makes them ----

/// Holds Nano for a launch as soon as it starts, and tells what it hears, and when it still is in a call.
struct Holder(Told);

impl Holder {
    fn tell(&self, what: &str) {
        self.0.borrow_mut().push(what.to_owned());
    }
}

impl Module for Holder {
    fn name(&self) -> &'static str {
        "Holder"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb("hold").verb("end").verb("files").verb("again");
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        match &*request.name {
            "hold" => self.tell(&format!("held {:?}", ctx.hold_nano_for_launch())),
            "end" => ctx.launch_ended(),
            "again" => {
                ctx.cancel_launch();
                self.tell(&format!("held {:?}", ctx.hold_nano_for_launch()));
            }
            _ => ctx.prepare_launch_files(&GameInfo::default()),
        }
        ctx.request("sleep");
        self.tell(&format!("open {}", ctx.launch_open()));
        self.tell("back");
        ok()
    }

    fn on_launch_ready(&mut self, _ctx: &Context) {
        self.tell("ready");
    }

    fn on_launch_files(&mut self, _ctx: &Context, result: Result<(), String>) {
        self.tell(&format!("files {result:?}"));
    }

    fn on_launch_ended(&mut self, _ctx: &Context) {
        self.tell("ended");
    }

    fn launch_open(&mut self, _ctx: &Context) -> bool {
        true
    }
}

#[test]
fn what_a_modules_call_brings_back_to_it_comes_after_it() {
    let told = Told::default();
    let services = FakeServices::new("{}", "");
    services.nano_gone.set(true); // launch_ready then comes in the call that holds Nano
    let rig = Rig::new(vec![Box::new(Holder(Rc::clone(&told)))], services);
    rig.start();
    assert_eq!(rig.ask("hold"), "ok");
    assert_eq!(told.take(), ["held Ok(())", "open false", "back", "ready"]);
    assert_eq!(*rig.requests.borrow(), ["sleep"]);
    assert!(rig.host.launch_open());
    assert_eq!(rig.ask("files"), "ok");
    assert_eq!(told.take(), ["open false", "back", "files Ok(())"]);
    assert_eq!(rig.ask("end"), "ok");
    assert_eq!(told.take(), ["open false", "back", "ended"]);
    assert_eq!(rig.launches_ended.get(), 1);
}

/// A launch called off is off at once: the next may take its place in the same call.
#[test]
fn a_launch_called_off_makes_room_at_once() {
    let told = Told::default();
    let rig = Rig::new(
        vec![Box::new(Holder(Rc::clone(&told)))],
        FakeServices::new("{}", ""),
    );
    rig.start();
    assert_eq!(rig.ask("hold"), "ok");
    assert_eq!(rig.ask("again"), "ok");
    assert_eq!(told.take()[3], "held Ok(())");
    assert!(rig.nano_held.get());
    rig.host.launch_ready();
    assert_eq!(told.take(), ["ready"]);
}

/// What the session does for a module once its call has ended may panic too: that is logged as the module's, and what
/// else it asked for is done.
#[test]
fn a_panic_in_what_a_module_asked_for_is_its_own() {
    let told = Told::default();
    let services = FakeServices::new("{}", "");
    services.nano_gone.set(true);
    *services.at_launch_end.borrow_mut() = Some(Box::new(|_| panic!("no room")));
    let rig = Rig::new(vec![Box::new(Holder(Rc::clone(&told)))], services);
    rig.start();
    assert_eq!(rig.ask("hold"), "ok");
    assert_eq!(rig.ask("end"), "ok");
    assert!(
        rig.logs
            .borrow()
            .iter()
            .any(|line| line.starts_with("Holder: ") && line.ends_with(" panicked: no room"))
    );
    assert_eq!(*rig.requests.borrow(), ["sleep", "sleep"]);
    assert_eq!(rig.ask("hold"), "ok");
}

/// It adds its name to a game's environment, and asks for one.
struct Link(&'static str, Told);

impl Module for Link {
    fn name(&self) -> &'static str {
        self.0
    }

    fn declare(&self, wants: &mut Declarations) {
        if self.0 == "Mid" {
            wants.verb("environment");
        }
    }

    fn on_request(&mut self, ctx: &Context, _request: &Request) -> Answer {
        let own = Box::new(|env: &mut Env| {
            env.append("CHAIN", "own");
        });
        let env = ctx.game_environment(&GameInfo::default(), own);
        self.1.borrow_mut().push(text(env.get("CHAIN")));
        ok()
    }

    fn game_environment(&mut self, _ctx: &Context, _game: &GameInfo, env: &mut Env) {
        env.append("CHAIN", self.0);
    }
}

#[test]
fn a_module_that_asks_for_a_games_environment_has_its_own_part_at_its_place() {
    let told = Told::default();
    let link = |name| Box::new(Link(name, Rc::clone(&told))) as Box<dyn Module>;
    let modules = ["Zed", "Mid", "First"].map(link).into();
    let rig = Rig::new(modules, FakeServices::new("{}", ""));
    rig.start();
    assert_eq!(rig.ask("environment"), "ok");
    let order = rig.host.names();
    assert_eq!(order, ["First", "Mid", "Zed"]);
    assert_eq!(told.take(), ["First:own:Zed"]);
    // Asked by someone else, it adds its part itself.
    let env = rig.game_environment(&GameInfo::default());
    assert_eq!(env.get("CHAIN"), b"First:Mid:Zed");
}
