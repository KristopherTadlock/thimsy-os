// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The agent on a real bus: a dbus-daemon of each test's own, with a small bluetoothd played by a second connection on its
//! own thread, as the agent waits for some answers. The core's decisions are tested without a bus (core/tests); this is the
//! wiring: what is sent, what comes back, and that a bluetoothd which hangs or dies leaves the agent working. Not the real
//! BlueZ, and not the image's bus policy.
//!
//! Needs dbus-daemon: without it these tests are skipped, and with THIMSY_NEED_ALL=1, as on GitHub, they fail.

use std::path::PathBuf;
use std::process::{Child, Command};
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::{Arc, Mutex, mpsc};
use std::thread::{self, JoinHandle};
use std::time::Duration;
use std::{env, fs};

use thimsy_base::sys::{self, monotonic_ms};

use crate::bluez::{AGENT, AGENT_PATH, ASK_MOST, BLUEZ, offers_player};
use crate::core::protocol::keys;
use crate::core::tests::FakeWorld;
use crate::core::{Ms, World};
use crate::daemon::Daemon;
use crate::dbus::{
    Connection, MESSAGE_TYPE_METHOD_CALL, MESSAGE_TYPE_METHOD_RETURN, Message, Value,
};

const HCI0: &str = "/org/bluez/hci0";
const HCI1: &str = "/org/bluez/hci1";
const PAD: &str = "/org/bluez/hci1/dev_11_22_33_44_55_66";
const PAD_MAC: &str = "11:22:33:44:55:66";

struct PrivateBus {
    dir: PathBuf,
    address: String,
    daemon: Child,
}

impl PrivateBus {
    /// None: no dbus-daemon here.
    fn new() -> Option<Self> {
        static BUSES: AtomicU32 = AtomicU32::new(0);
        let number = BUSES.fetch_add(1, Ordering::Relaxed);
        let dir = PathBuf::from(format!("/tmp/btagent-bus-{}-{number}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        let address = format!("unix:path={}/socket", dir.display());
        let config = dir.join("bus.conf");
        let text = format!(
            r#"<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
 <listen>{address}</listen>
 <auth>EXTERNAL</auth>
 <policy context="default">
  <allow send_destination="*" eavesdrop="true"/>
  <allow eavesdrop="true"/>
  <allow own="*"/>
 </policy>
</busconfig>
"#
        );
        fs::write(&config, text).unwrap();
        // It ends with the test, also when that crashes: it holds tests/run.sh's lock and output.
        let daemon = Command::new("setpriv")
            .args(["--pdeathsig", "KILL", "dbus-daemon", "--nofork"])
            .arg(format!("--config-file={}", config.display()))
            .spawn();
        let mut bus = Self {
            dir,
            address,
            daemon: daemon.expect("util-linux's setpriv"),
        };
        for _ in 0..1000 {
            if Connection::open_at(&bus.address).is_ok() {
                return Some(bus);
            }
            if bus.daemon.try_wait().unwrap().is_some() {
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        let need = env::var_os("THIMSY_NEED_ALL").is_some_and(|need| need == "1");
        assert!(!need, "THIMSY_NEED_ALL=1, but dbus-daemon did not start");
        println!("skipped: dbus-daemon did not start");
        None
    }

    fn connect(&self) -> Connection {
        Connection::open_at(&self.address).unwrap()
    }
}

impl Drop for PrivateBus {
    fn drop(&mut self) {
        let _ = self.daemon.kill();
        let _ = self.daemon.wait();
        let _ = fs::remove_dir_all(&self.dir);
    }
}

/// An object of BlueZ's: its path and its interfaces.
type Object = (&'static str, &'static [&'static str]);

const TWO_CONTROLLERS: [Object; 3] = [
    (HCI0, &["org.bluez.Adapter1", "org.bluez.Media1"]),
    (HCI1, &["org.bluez.Adapter1", "org.bluez.Media1"]),
    (PAD, &["org.bluez.Device1"]),
];

/// An a{sa{sv}}: a Device1 with its Address and the others with no property.
fn interfaces(names: &[&str]) -> Value {
    let one = |name: &&str| {
        let mut properties = Vec::new();
        if *name == "org.bluez.Device1" {
            properties.push(Value::property("Address", Value::text(PAD_MAC)));
        }
        let properties = Value::array(properties, "{sv}");
        Value::Entry(Box::new((Value::text(name), properties)))
    };
    Value::array(names.iter().map(one).collect(), "{sa{sv}}")
}

#[derive(Clone, Copy, PartialEq)]
enum Mood {
    Well,
    /// takes every call and answers none
    Silent,
    NeverPairs,
}

#[derive(Default)]
struct Seen {
    /// "<member> <path>" of each call that came
    calls: Vec<String>,
    /// the agent's own name on the bus
    agent: String,
    /// objects that appear
    appear: Vec<Object>,
}

struct FakeBluez {
    seen: Arc<Mutex<Seen>>,
    stop: Arc<AtomicBool>,
    worker: Option<JoinHandle<()>>,
}

impl FakeBluez {
    fn new(bus: &PrivateBus, mood: Mood, objects: &'static [Object]) -> Self {
        let seen: Arc<Mutex<Seen>> = Arc::default();
        let stop: Arc<AtomicBool> = Arc::default();
        let (up, is_up) = mpsc::channel();
        let worker = Worker {
            address: bus.address.clone(),
            mood,
            objects,
            seen: seen.clone(),
            stop: stop.clone(),
        };
        let worker = Some(thread::spawn(move || worker.run(&up)));
        is_up.recv().expect("org.bluez is taken");
        Self { seen, stop, worker }
    }

    fn saw(&self, call: &str, path: &str) -> bool {
        let call = format!("{call} {path}");
        self.seen.lock().unwrap().calls.contains(&call)
    }

    fn agent(&self) -> String {
        self.seen.lock().unwrap().agent.clone()
    }

    fn appears(&self, object: Object) {
        self.seen.lock().unwrap().appear.push(object);
    }
}

impl Drop for FakeBluez {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}

struct Worker {
    address: String,
    mood: Mood,
    objects: &'static [Object],
    seen: Arc<Mutex<Seen>>,
    stop: Arc<AtomicBool>,
}

impl Worker {
    fn run(self, up: &mpsc::Sender<()>) {
        let connection = Connection::open_at(&self.address).unwrap();
        connection.export_all();
        let bus = "org.freedesktop.DBus";
        // 4: not when another has it, as the test's last bluetoothd may for a moment.
        let args = [Value::text(BLUEZ), Value::U32(4)];
        let owner = [Value::U32(1)];
        loop {
            let name = Message::call(bus, "/org/freedesktop/DBus", bus, "RequestName", &args);
            if connection.ask(&name.unwrap(), 5000).unwrap().values() == owner {
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        up.send(()).unwrap();
        // The Pair call whose question the agent has, and the question's number.
        let mut pairing = None;
        while !self.stop.load(Ordering::Relaxed) {
            for (path, names) in std::mem::take(&mut self.seen.lock().unwrap().appear) {
                let args = [Value::Path(path.into()), interfaces(names)];
                let manager = "org.freedesktop.DBus.ObjectManager";
                let signal = Message::signal(c"/", manager, "InterfacesAdded", &args);
                connection.send(&signal.unwrap());
            }
            sys::poll_fds(&mut [connection.poll_fd()], 20).unwrap();
            connection.read_write();
            while connection.dispatch() {}
            while let Some(m) = connection.take() {
                if m.kind() == MESSAGE_TYPE_METHOD_CALL {
                    self.call(&connection, m, &mut pairing);
                } else if let Some((call, _)) =
                    pairing.take_if(|(_, question)| m.answers() == Some(*question))
                {
                    // As BlueZ: the agent's answer ends the Pair call.
                    let answer = match m.kind() {
                        MESSAGE_TYPE_METHOD_RETURN => call.answer(&[]),
                        _ => call.error("org.bluez.Error.AuthenticationRejected", "refused"),
                    };
                    connection.send(&answer.unwrap());
                }
            }
        }
    }

    fn call(&self, connection: &Connection, m: Message, pairing: &mut Option<(Message, u32)>) {
        let (member, path) = (m.member(), m.path());
        {
            let mut seen = self.seen.lock().unwrap();
            seen.calls.push(format!("{member} {path}"));
            if member == "RegisterAgent" {
                seen.agent = m.sender();
            }
        }
        let answer = match &*member {
            _ if self.mood == Mood::Silent => return,
            "Pair" if self.mood == Mood::NeverPairs => return,
            "Pair" => {
                let to = self.seen.lock().unwrap().agent.clone();
                let args = [Value::Path(path), Value::U32(123_456)];
                let question = agent_call(&to, "RequestConfirmation", &args);
                *pairing = connection.send(&question).map(|question| (m, question));
                return;
            }
            "GetManagedObjects" => {
                let object = |(path, names): &Object| {
                    Value::Entry(Box::new((Value::Path((*path).into()), interfaces(names))))
                };
                let objects = self.objects.iter().map(object).collect();
                m.answer(&[Value::array(objects, "{oa{sa{sv}}}")])
            }
            _ => m.answer(&[]),
        };
        connection.send(&answer.unwrap());
    }
}

fn agent_call(to: &str, method: &str, args: &[Value]) -> Message {
    Message::call(to, AGENT_PATH.to_str().unwrap(), AGENT, method, args).unwrap()
}

/// thimsy-btagent without its store and signals: main.rs's loop, a turn at a time.
struct Handheld {
    world: Rc<Clocked>,
    daemon: Daemon,
}

/// The tests' store, with the real clock.
#[derive(Default)]
struct Clocked(FakeWorld);

impl World for Clocked {
    fn get(&self, key: &str) -> Vec<u8> {
        self.0.get(key)
    }
    fn set(&self, key: &str, value: &[u8]) {
        self.0.set(key, value);
    }
    fn now(&self) -> Ms {
        monotonic_ms()
    }
    fn log(&self, line: &str) {
        self.0.log(line);
    }
}

impl Handheld {
    fn new(bus: &PrivateBus) -> Self {
        let world = Rc::new(Clocked::default());
        let mut daemon = Daemon::new(bus.connect(), world.clone(), Box::new(|_| None));
        daemon.start().unwrap();
        Self { world, daemon }
    }

    /// How long the turn's work took, without its wait.
    fn turn(&mut self) -> Ms {
        let mut fds = [self.daemon.poll_fd()];
        let wait = match self.daemon.wait() {
            wait @ 0..20 => wait,
            _ => 20,
        };
        sys::poll_fds(&mut fds, wait).unwrap();
        let before = monotonic_ms();
        self.daemon.turn(&fds[0]);
        monotonic_ms() - before
    }

    /// Turns until something is so, at most 15 seconds.
    fn until(&mut self, done: impl Fn(&Self) -> bool) {
        let end = monotonic_ms() + 15_000;
        while !done(self) {
            assert!(monotonic_ms() < end, "{:#?}", self.world.0.logs);
            self.turn();
        }
    }

    fn key(&self, key: &str) -> String {
        self.world.0.text(key)
    }

    fn ready(&self) -> bool {
        self.key(keys::READY) == "1"
    }

    fn logged(&self, text: &str) -> bool {
        let logs = self.world.0.logs.borrow();
        logs.iter().any(|line| line.contains(text))
    }

    fn nano(&mut self, key: &str, value: &str) {
        self.world.0.put(key, value);
        self.daemon.keys_changed();
    }

    fn registers_the_pad(&mut self) {
        self.nano(keys::PAIR_CMD, &format!("1\t{PAD_MAC}\task"));
    }
}

/// The pad is known to the second controller only, as when bluetoothctl scans with a USB stick.
#[test]
fn registers_and_pairs_on_the_controller_that_found_the_pad() {
    let Some(bus) = PrivateBus::new() else { return };
    let bluez = FakeBluez::new(&bus, Mood::Well, &TWO_CONTROLLERS);
    let mut h = Handheld::new(&bus);
    h.until(|h| {
        h.ready() && bluez.saw("RegisterPlayer", HCI0) && bluez.saw("RegisterPlayer", HCI1)
    });
    h.registers_the_pad();
    assert_eq!(h.key(keys::PAIR_RESULT), "1 pairing");
    h.until(|h| !h.key(keys::PAIR_REQUEST).is_empty());
    assert_eq!(h.key(keys::PAIR_REQUEST), "1\t2\t123456");
    h.nano(keys::PAIR_REPLY, "1 confirm");
    h.until(|h| !h.daemon.agent.is_pairing());
    assert_eq!(h.key(keys::PAIR_RESULT), "1 ok");
    assert!(bluez.saw("Pair", PAD));
}

#[test]
fn a_controller_that_comes_later_gets_the_player() {
    let Some(bus) = PrivateBus::new() else { return };
    let bluez = FakeBluez::new(&bus, Mood::Well, &[]);
    let mut h = Handheld::new(&bus);
    h.until(|h| h.logged("no controller with a media interface yet"));
    bluez.appears(TWO_CONTROLLERS[1]);
    h.until(|_| bluez.saw("RegisterPlayer", HCI1));
}

#[test]
fn a_bluetoothd_that_hangs_holds_nothing_up() {
    let Some(bus) = PrivateBus::new() else { return };
    let hung = FakeBluez::new(&bus, Mood::Silent, &TWO_CONTROLLERS);
    let mut h = Handheld::new(&bus);
    h.until(|_| hung.saw("RegisterAgent", "/org/bluez"));
    let end = monotonic_ms() + 1500;
    while monotonic_ms() < end {
        assert!(h.turn() < ASK_MOST);
    }
    assert!(!h.ready());
    drop(hung);
    let _next = FakeBluez::new(&bus, Mood::Well, &TWO_CONTROLLERS);
    h.until(Handheld::ready);
}

#[test]
fn a_bluetoothd_that_dies_ends_the_pairing() {
    let Some(bus) = PrivateBus::new() else { return };
    let dying = FakeBluez::new(&bus, Mood::NeverPairs, &TWO_CONTROLLERS);
    let mut h = Handheld::new(&bus);
    h.until(Handheld::ready);
    h.registers_the_pad();
    h.until(|_| dying.saw("Pair", PAD));
    assert!(h.daemon.agent.is_pairing());
    drop(dying);
    h.until(|h| !h.daemon.agent.is_pairing() && !h.ready());
    let result = h.key(keys::PAIR_RESULT);
    assert!(result.starts_with("1 error:"), "{result}");
}

/// Any program may send the agent a signal, and a looser bus policy would let one call it.
#[test]
fn only_bluetoothd_is_heard() {
    let Some(bus) = PrivateBus::new() else { return };
    let bluez = FakeBluez::new(&bus, Mood::Well, &TWO_CONTROLLERS);
    let mut h = Handheld::new(&bus);
    h.until(Handheld::ready);
    h.nano(keys::INBOUND_OPEN, "1");
    let other = bus.connect();
    let args = [BLUEZ, ":1.0", ""].map(Value::text);
    let gone = Message::signal(
        c"/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        "NameOwnerChanged",
        &args,
    );
    other.send(&gone.unwrap());
    // After the signal, so that the signal has been handled when this one is.
    let args = [Value::Path(PAD.into())];
    other.send(&agent_call(&bluez.agent(), "RequestAuthorization", &args));

    h.until(|h| h.logged("ignored RequestAuthorization"));
    assert!(!h.daemon.agent.is_asking());
    assert!(!h.logged("bluetoothd went away"));
    assert!(h.ready());
}

/// The player is registered where BlueZ has a media interface, when it is found and when one appears (InterfacesAdded),
/// not by asking BlueZ for its objects every two seconds for as long as no controller is there (review round 2, B3).
#[test]
fn a_controllers_media_interface_brings_the_player() {
    let offers = |names: &[&str]| offers_player(names.iter().copied());
    // A controller appearing: BlueZ names every interface of the new object.
    let introspectable = "org.freedesktop.DBus.Introspectable";
    assert!(offers(&[
        introspectable,
        "org.bluez.Adapter1",
        "org.bluez.Media1"
    ]));
    assert!(offers(&["org.bluez.Media1"])); // the interface alone, later
    assert!(!offers(&["org.bluez.Adapter1"])); // no media interface (yet)
    assert!(!offers(&["org.bluez.Device1"])); // a headphone
    assert!(!offers(&[]));
}
