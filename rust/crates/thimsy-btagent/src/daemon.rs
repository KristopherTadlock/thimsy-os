// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The agent on the bus: the org.bluez.Agent1 object and its registration as the default agent, the
//! org.mpris.MediaPlayer2.Player object BlueZ's AVRCP target talks to (CU-BT-MEDIA-1), and a turn of the main loop.
//!
//! BlueZ may start after the agent, or restart: org.bluez's owner is watched (NameOwnerChanged) and the agent registers
//! again whenever it appears. The player is registered with the org.bluez.Media1 of every controller that has one, after
//! the agent, again whenever bluetoothd comes back, and when a controller's media interface appears while it stays
//! (ObjectManager's InterfacesAdded): a controller attached after the agent started, or one that went, with which BlueZ
//! dropped the player. While BlueZ says no controller is there nothing is asked on a timer; a registration that failed (or
//! a BlueZ that did not answer) is tried again after next_retry.
//!
//! The registrations do not wait for their answers: a bluetoothd that is there and does not answer stops nothing else (a
//! SIGTERM, the media buttons, the agent's deadlines). Nothing is unregistered at the end: BlueZ drops an agent and its
//! players when their connection closes (src/agent.c, profiles/audio/media.c, 5.79), so a SIGTERM waits for nobody.

use std::rc::Rc;

use thimsy_base::sys::PollFd;

use crate::bluez::{
    self, AGENT, AGENT_PATH, Answer, BLUEZ, Bluez, News, OBJECT_MANAGER, PLAYER, PLAYER_PATH,
    PROPERTIES, Request,
};
use crate::core::agent::{Agent, next_retry};
use crate::core::media::{Media, Reader};
use crate::core::protocol::mac_of_path;
use crate::core::{Ms, World};
use crate::dbus::{
    Connection, MESSAGE_TYPE_ERROR, MESSAGE_TYPE_METHOD_CALL, MESSAGE_TYPE_METHOD_RETURN, Message,
    Value,
};

pub const CAPABILITY: &str = "KeyboardDisplay";

const NAME_OWNER_RULE: &std::ffi::CStr =
    c"type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',\
      interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.bluez'";
/// A controller that comes while bluetoothd stays: a dongle plugged in, the driver loaded again, a UART controller attached
/// after the agent started, one that starts again after a suspend.
const OBJECTS_RULE: &std::ffi::CStr =
    c"type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',member='InterfacesAdded'";

const INTROSPECTABLE: &str = "org.freedesktop.DBus.Introspectable";
const ALREADY_EXISTS: &str = "org.bluez.Error.AlreadyExists";
/// The error of a call that could not be sent (no memory, or the connection is gone).
const NOT_SENT: &str = "org.freedesktop.DBus.Error.Disconnected";
const NO_REPLY: &str = "org.freedesktop.DBus.Error.NoReply";

/// Messages handled in one go, so that a flood of signals holds up neither SIGTERM nor the agent's deadlines: the rest
/// comes in the next turn, which does not wait.
const MOST_MESSAGES: usize = 64;

/// A registration that failed, to be tried again.
#[derive(Default)]
struct Retry {
    at: Option<Ms>,
    /// the wait before it
    wait: Ms,
}

impl Retry {
    fn again(&mut self, now: Ms) {
        self.wait = next_retry(self.wait);
        self.at = Some(now + self.wait);
    }

    /// Whether it is time, once.
    fn due(&mut self, now: Ms) -> bool {
        self.at.take_if(|at| now >= *at).is_some()
    }
}

pub struct Daemon {
    world: Rc<dyn World>,
    bus: Rc<Bluez>,
    pub agent: Agent,
    media: Media,
    /// ObjectManager's signals are watched
    watching: bool,
    agent_retry: Retry,
    player_retry: Retry,
}

impl Daemon {
    pub fn new(connection: Connection, world: Rc<dyn World>, read: Reader) -> Self {
        let bus = Rc::new(Bluez::new(connection, world.clone()));
        Self {
            agent: Agent::new(bus.clone(), world.clone()),
            media: Media::new(world.clone(), bus.clone(), read),
            bus,
            world,
            watching: false,
            agent_retry: Retry::default(),
            player_retry: Retry::default(),
        }
    }

    fn log(&self, line: &str) {
        self.world.log(line);
    }

    /// Exports the objects, watches org.bluez's owner and registers if BlueZ is there. An error is what the bus refused
    /// that the agent can not do without.
    pub fn start(&mut self) -> Result<(), String> {
        self.agent.start();
        self.media.keys_changed(); // Nano's player as it stands, before BlueZ asks for it
        let connection = &self.bus.connection;
        if !connection.export(AGENT_PATH) {
            return Err("could not export the agent object".into());
        }
        if !connection.export(PLAYER_PATH) {
            return Err("could not export the media player object".into());
        }
        connection
            .watch(NAME_OWNER_RULE)
            .map_err(|why| format!("could not watch org.bluez: {why}"))?;
        // Without this watch everything else still works, so a refusal is logged and no more: the player's registration is
        // then tried on a timer while no controller is there.
        if let Err(why) = connection.watch(OBJECTS_RULE) {
            self.log(&format!("could not watch the controllers: {why}"));
        } else {
            self.watching = true;
        }
        // A failed check says nothing, and if BlueZ is there no NameOwnerChanged comes: the registration is tried, again
        // and again until it is through.
        if self.bus.connection.has_owner(c"org.bluez").unwrap_or(true) {
            self.bus.register_agent();
        } else {
            self.log("waiting for bluetoothd");
        }
        Ok(())
    }

    // ---- the main loop's side ----

    pub fn keys_changed(&mut self) {
        self.agent.keys_changed();
        self.media.keys_changed();
    }

    /// The bus's descriptor, to be waited on for [`Daemon::wait`] at most and given to [`Daemon::turn`].
    pub fn poll_fd(&self) -> PollFd {
        self.bus.connection.poll_fd()
    }

    /// How many milliseconds poll may wait; below 0 for no limit.
    pub fn wait(&self) -> i32 {
        if self.bus.has_more() {
            return 0;
        }
        let deadlines = [
            self.bus.next_deadline(),
            self.agent_retry.at,
            self.player_retry.at,
            self.agent.next_deadline(),
            self.media.next_deadline(),
        ];
        let now = self.world.now();
        deadlines.into_iter().flatten().min().map_or(-1, |next| {
            i32::try_from((next - now).max(0)).unwrap_or(i32::MAX)
        })
    }

    /// What there is to do after a poll.
    pub fn turn(&mut self, polled: &PollFd) {
        if polled.revents != 0 {
            self.bus.connection.read_write();
        }
        self.dispatch();
        for (epoch, request) in self.bus.expired(false) {
            self.answered(epoch, request, Answer::none(NO_REPLY));
        }
        // Each of the news may start another call: at most a few rounds.
        for _ in 0..8 {
            let news = self.bus.news.take();
            if news.is_empty() {
                break;
            }
            for news in news {
                self.heard(news);
            }
        }
        // After the dispatch, which may have brought the news that bluetoothd went or came back.
        let now = self.world.now();
        if self.agent_retry.due(now) {
            self.bus.register_agent();
        }
        if self.player_retry.due(now) {
            self.bus.find_controllers();
        }
        // What came during the calls that waited for BlueZ; for anything left after this, wait returns 0.
        self.dispatch();
        self.agent.tick();
        self.media.tick();
    }

    /// False once the bus connection is lost.
    pub fn is_connected(&self) -> bool {
        self.bus.connection.is_connected()
    }

    /// The program ends: a pairing under way fails, and sys.thimsy.btagent.ready goes, so Nano asks nothing more.
    pub fn stop(&mut self) {
        self.agent.stop();
    }

    fn dispatch(&mut self) {
        for _ in 0..MOST_MESSAGES {
            let more = self.bus.connection.dispatch();
            while let Some(message) = self.bus.connection.take() {
                self.handle(message);
            }
            if !more {
                return;
            }
        }
    }

    fn handle(&mut self, message: Message) {
        match message.kind() {
            MESSAGE_TYPE_METHOD_CALL if message.path().as_bytes() == AGENT_PATH.to_bytes() => {
                self.agent_call(message);
            }
            MESSAGE_TYPE_METHOD_CALL => self.player_call(&message),
            MESSAGE_TYPE_METHOD_RETURN | MESSAGE_TYPE_ERROR => {
                if let Some((epoch, request)) = self.bus.answered(&message) {
                    let error = message.kind() == MESSAGE_TYPE_ERROR;
                    let error = error.then(|| message.error_name());
                    let message = Some(message);
                    self.answered(epoch, request, Answer { message, error });
                }
            }
            _ => self.signal(&message),
        }
    }

    // ---- BlueZ's answers ----

    fn answered(&mut self, epoch: u32, request: Request, answer: Answer) {
        let Answer { message, error } = answer;
        // An answer to a registration that comes after bluetoothd has gone or been replaced counts for nothing.
        let late = epoch != self.bus.epoch.get();
        match request {
            Request::RegisterAgent if !late => self.agent_registered(message, error),
            Request::BecomeDefault if !late => self.is_default(error),
            Request::Controllers if !late => self.found(message, error),
            Request::RegisterPlayer(controller) if !late => {
                self.player_registered(&controller, error);
            }
            Request::Pair(path) => self.tell(News::Paired(path, error.map_or(Ok(()), Err))),
            Request::Connect(path) => self.tell(News::Connected(path, error.is_none())),
            Request::Trust(path) => {
                if let Some(error) = error {
                    let mac = mac_of_path(&path);
                    self.log(&format!("could not mark {mac} as trusted: {error}"));
                }
            }
            Request::PowerOn(path, powering) => {
                match error {
                    None => powering.on.set(true),
                    Some(error) => self.log(&format!("{path} did not power on: {error}")),
                }
                powering.left.update(|left| left - 1);
                if powering.left.get() == 0 {
                    self.tell(News::Powered(powering.on.get()));
                }
            }
            _ => {}
        }
    }

    fn tell(&self, news: News) {
        self.bus.news.borrow_mut().push(news);
    }

    fn heard(&mut self, news: News) {
        match news {
            News::Unsent(epoch, request) => {
                self.answered(epoch, request, Answer::none(NOT_SENT));
            }
            News::Paired(path, answer) => {
                let answer = answer.as_ref().copied().map_err(|e| &**e);
                self.agent.pair_done(&path, answer);
            }
            News::Connected(path, ok) => self.agent.connect_done(&path, ok),
            News::Powered(ok) => self.agent.powered_done(ok),
        }
    }

    fn agent_registered(&mut self, message: Option<Message>, error: Option<String>) {
        if let Some(error) = error.filter(|e| e != ALREADY_EXISTS) {
            self.log(&format!("RegisterAgent failed: {error}; trying again"));
            return self.agent_retry.again(self.world.now());
        }
        // bluetoothd's own name on the bus: from here on only it is listened to.
        let sender = message.map(|m| m.sender()).unwrap_or_default();
        self.bus.owner.replace(sender);
        self.bus.become_default();
    }

    fn is_default(&mut self, error: Option<String>) {
        if let Some(error) = error {
            self.log(&format!(
                "RequestDefaultAgent failed: {error}; trying again"
            ));
            return self.agent_retry.again(self.world.now());
        }
        self.agent_retry.wait = 0;
        self.log(&format!("registered as the default agent ({CAPABILITY})"));
        self.agent.set_registered(true);
        self.player_retry.at = None;
        self.bus.find_controllers();
    }

    fn found(&mut self, message: Option<Message>, error: Option<String>) {
        let now = self.world.now();
        let Some(objects) = message.as_ref().and_then(bluez::objects) else {
            let why = error.map(|e| format!(": {e}")).unwrap_or_default();
            self.log(&format!("no list of the controllers{why}; trying again"));
            return self.player_retry.again(now);
        };
        let mut any = false;
        for (path, interfaces) in objects {
            if bluez::offers_player(interfaces.keys().map(|name| &**name)) {
                any = true;
                self.bus.register_player(path, &self.media.state_now());
            }
        }
        if any {
            return;
        }
        // Its media interface appearing brings the registration (InterfacesAdded). Nothing is asked on a timer, which never
        // stopped on a device whose controller is gone for good. The timer is for a bus that refused the watch.
        self.log("no controller with a media interface yet");
        if !self.watching {
            self.player_retry.again(now);
        }
    }

    fn player_registered(&mut self, controller: &str, error: Option<String>) {
        let now = self.world.now();
        match error.as_deref() {
            None | Some(ALREADY_EXISTS) => {
                self.player_retry.wait = 0;
                self.log(&format!("registered the media player for {controller}"));
            }
            Some(
                "org.freedesktop.DBus.Error.UnknownObject"
                | "org.freedesktop.DBus.Error.UnknownMethod"
                | "org.freedesktop.DBus.Error.UnknownInterface",
            ) => {
                // It went between being found and this call. The player is registered when it comes back.
                self.log(&format!(
                    "the controller {controller} went before the media player was registered"
                ));
                if !self.watching {
                    self.player_retry.again(now);
                }
            }
            Some(error) => {
                self.log(&format!(
                    "RegisterPlayer failed for {controller}: {error}; trying again"
                ));
                self.player_retry.again(now);
            }
        }
    }

    // ---- signals ----

    fn signal(&mut self, m: &Message) {
        match (&*m.interface(), &*m.member()) {
            ("org.freedesktop.DBus", "NameOwnerChanged")
                if m.sender() == "org.freedesktop.DBus" =>
            {
                if let [Value::Text(name), Value::Text(_), Value::Text(owner), ..] = &m.values()[..]
                    && name == BLUEZ
                {
                    self.changed_hands(!owner.is_empty());
                }
            }
            (OBJECT_MANAGER, "InterfacesAdded") if self.bus.sent(m) => {
                // A controller with the media interface is there: a new one, or one that went and came back, with which
                // BlueZ dropped the player.
                if let Some((path, interfaces)) = bluez::added(m)
                    && bluez::offers_player(interfaces.iter().map(|name| &**name))
                {
                    self.bus.register_player(path, &self.media.state_now());
                }
            }
            ("org.freedesktop.DBus.Local", "Disconnected") => {
                self.log("the system bus closed the connection");
            }
            _ => {}
        }
    }

    /// org.bluez has another owner, or none.
    fn changed_hands(&mut self, there: bool) {
        self.bus.epoch.update(|epoch| epoch.wrapping_add(1));
        self.bus.owner.borrow_mut().clear();
        self.agent_retry = Retry::default();
        self.player_retry = Retry::default();
        self.bus.drop_held(); // requests of the bluetoothd that went away need no answer
        self.agent.released();
        if there {
            self.log("bluetoothd is there");
            self.bus.register_agent();
        } else {
            self.log("bluetoothd went away");
        }
    }

    // ---- calls to the agent object ----

    fn agent_call(&mut self, m: Message) {
        let member = m.member();
        if introspects(&m) {
            return self.answer(&m, &[Value::text(crate::introspection::AGENT)]);
        }
        if m.interface() != AGENT {
            return self.no_such_method(&m);
        }
        if !self.bus.sent(&m) {
            let sender = m.sender();
            let sender = if sender.is_empty() { "nobody" } else { &sender };
            self.log(&format!(
                "ignored {member} from {sender}, which is not bluetoothd"
            ));
            return self.no_such_method(&m);
        }
        let values = m.values();
        match (&*member, &values[..]) {
            ("Release", _) => {
                self.agent.released();
                // BlueZ sends it as it ends, and its end stops this try (NameOwnerChanged).
                self.agent_retry.again(self.world.now());
                self.done(&m);
            }
            ("Cancel", _) => {
                self.agent.cancel();
                self.bus.drop_held(); // the request BlueZ withdrew needs no reply
                self.done(&m);
            }
            ("RequestPinCode", [Value::Path(path), ..]) => {
                self.agent.request_pin_code(self.bus.hold(m), path);
            }
            ("RequestPasskey", [Value::Path(path), ..]) => {
                self.agent.request_passkey(self.bus.hold(m), path);
            }
            ("RequestConfirmation", [Value::Path(path), Value::U32(passkey), ..]) => {
                let call = self.bus.hold(m);
                self.agent.request_confirmation(call, path, *passkey);
            }
            ("RequestAuthorization", [Value::Path(path), ..]) => {
                self.agent.request_authorization(self.bus.hold(m), path);
            }
            ("AuthorizeService", [Value::Path(path), Value::Text(uuid), ..]) => {
                self.agent.authorize_service(self.bus.hold(m), path, uuid);
            }
            ("DisplayPasskey", [Value::Path(path), Value::U32(passkey), Value::U16(_), ..]) => {
                self.agent.display_passkey(path, *passkey);
                self.done(&m);
            }
            ("DisplayPinCode", [Value::Path(path), Value::Text(pin), ..]) => {
                if self.agent.display_pin_code(path, pin) {
                    self.done(&m);
                } else {
                    let why = "not receiving registration requests";
                    self.bus.send(m.error("org.bluez.Error.Rejected", why));
                }
            }
            (
                "RequestPinCode"
                | "RequestPasskey"
                | "RequestConfirmation"
                | "RequestAuthorization"
                | "AuthorizeService"
                | "DisplayPasskey"
                | "DisplayPinCode",
                _,
            ) => {
                let error = m.error("org.bluez.Error.InvalidArguments", "bad arguments");
                self.bus.send(error);
            }
            _ => self.no_such_method(&m),
        }
    }

    fn answer(&self, call: &Message, values: &[Value]) {
        self.bus.send(call.answer(values));
    }

    /// Answers a call that asks for nothing.
    fn done(&self, call: &Message) {
        if call.wants_answer() {
            self.answer(call, &[]);
        }
    }

    /// As libdbus answers a call that no object takes.
    fn no_such_method(&self, call: &Message) {
        let interface = call.interface();
        let interface = if interface.is_empty() {
            "(null)"
        } else {
            &interface
        };
        let text = format!(
            "Method \"{}\" with signature \"{}\" on interface \"{interface}\" doesn't exist\n",
            call.member(),
            call.signature(),
        );
        let error = call.error("org.freedesktop.DBus.Error.UnknownMethod", &text);
        self.bus.send(error);
    }

    // ---- calls to the media player object ----

    fn player_call(&mut self, m: &Message) {
        let member = m.member();
        if introspects(m) {
            return self.answer(m, &[Value::text(crate::introspection::PLAYER)]);
        }
        match &*m.interface() {
            PROPERTIES => self.player_property(m, &member),
            // The buttons are bluetoothd's alone, as the agent's calls.
            PLAYER | "" if self.bus.sent(m) => {
                if self.media.method(&member) {
                    self.done(m);
                } else {
                    let name = "org.freedesktop.DBus.Error.NotSupported";
                    self.bus.send(m.error(name, "not supported"));
                }
            }
            _ => self.no_such_method(m),
        }
    }

    fn player_property(&self, m: &Message, member: &str) {
        let error = |name: &str, text| m.error(&format!("org.freedesktop.DBus.Error.{name}"), text);
        let answer = match (member, &m.values()[..]) {
            ("GetAll", [Value::Text(interface), ..]) => m.answer(&[match &**interface {
                PLAYER => bluez::all_properties(&self.media.state_now()),
                _ => Value::Empty("{sv}"),
            }]),
            ("Get", [Value::Text(interface), Value::Text(name), ..]) => {
                let value = bluez::property(&self.media.state_now(), name);
                match value.filter(|_| interface == PLAYER) {
                    Some(value) => m.answer(&[Value::variant(value)]),
                    None => error("UnknownProperty", "no such property"),
                }
            }
            ("Set", _) => error("PropertyReadOnly", "read-only"),
            _ => error("InvalidArgs", "bad arguments"),
        };
        self.bus.send(answer);
    }
}

fn introspects(call: &Message) -> bool {
    call.member() == "Introspect" && matches!(&*call.interface(), INTROSPECTABLE | "")
}
