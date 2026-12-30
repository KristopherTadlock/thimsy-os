// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! BlueZ on the bus, as the agent calls it (core/agent.rs's Bus) and as the media player tells it (core/media.rs's
//! MediaBus): what is sent, and what it says of its devices. daemon.rs has what comes back.
//!
//! No controller is kept: a device is looked for on all of them (ObjectManager.GetManagedObjects), as bluetoothctl, which
//! Nano scans with, does not always take the first one when a USB stick is beside the built-in one.
//!
//! What the agent asks once for a user's step or a wake (a device's properties, the list of devices) waits for BlueZ, at
//! most [`ASK_MOST`]. Everything else is a [`Request`], whose answer comes later: always, also when it could not be sent,
//! and never from inside the call that made it.

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;
use std::ffi::CStr;
use std::rc::Rc;

use crate::core::agent::{Bus, Call, Device};
use crate::core::media::{Change, MediaBus, Player};
use crate::core::{Ms, World};
use crate::dbus::{Connection, Message, Value};

pub const BLUEZ: &str = "org.bluez";
pub const AGENT_PATH: &CStr = c"/org/thimsy/btagent";
pub const AGENT: &str = "org.bluez.Agent1";
pub const PLAYER_PATH: &CStr = c"/org/thimsy/btagent/player";
pub const PLAYER: &str = "org.mpris.MediaPlayer2.Player";
pub const PROPERTIES: &str = "org.freedesktop.DBus.Properties";
pub const OBJECT_MANAGER: &str = "org.freedesktop.DBus.ObjectManager";
const ADAPTER: &str = "org.bluez.Adapter1";
const DEVICE: &str = "org.bluez.Device1";
const MEDIA: &str = "org.bluez.Media1";

pub const ASK_MOST: Ms = 1000;
/// A registration's answer, which nothing waits for.
pub const REGISTER_MOST: Ms = 5000;

// ---- values ------------------------------------------------------------------------------------

/// An a{sv}, by name.
pub type Properties = BTreeMap<String, Value>;
/// GetManagedObjects' a{oa{sa{sv}}}: by path and interface.
pub type Objects = BTreeMap<String, BTreeMap<String, Properties>>;

/// The entries of a dictionary whose keys are texts or paths; what has another shape is left out.
fn entries(value: Value) -> impl Iterator<Item = (String, Value)> {
    let values = match value {
        Value::Array(values) => values,
        _ => vec![],
    };
    values.into_iter().filter_map(|value| match value {
        Value::Entry(entry) => match *entry {
            (Value::Text(key) | Value::Path(key), value) => Some((key, value)),
            _ => None,
        },
        _ => None,
    })
}

fn properties(value: Value) -> Properties {
    let inside = |(name, value)| match value {
        Value::Variant(value) => Some((name, *value)),
        _ => None,
    };
    entries(value).filter_map(inside).collect()
}

/// None: an error, or an answer of another shape.
pub fn objects(answer: &Message) -> Option<Objects> {
    if answer.signature() != "a{oa{sa{sv}}}" {
        return None;
    }
    let of = |interfaces| {
        let named = entries(interfaces).map(|(name, value)| (name, properties(value)));
        named.collect()
    };
    let objects = entries(answer.values().pop()?);
    Some(objects.map(|(path, value)| (path, of(value))).collect())
}

/// The path of the object that InterfacesAdded is about, and the interfaces that came to it.
pub fn added(signal: &Message) -> Option<(String, Vec<String>)> {
    if signal.signature() != "oa{sa{sv}}" {
        return None;
    }
    let mut values = signal.values().into_iter();
    let (Some(Value::Path(path)), Some(interfaces)) = (values.next(), values.next()) else {
        return None;
    };
    Some((path, entries(interfaces).map(|(name, _)| name).collect()))
}

/// Whether the player is to be registered with an object that has these interfaces, or to which they came: it has the media
/// interface, which only a controller has. Every controller that has it gets the player, as BlueZ keeps players for each
/// apart: headphones on a USB stick see only the stick's. The signal, not a timer, is what brings the registration when a
/// controller appears after the agent started or comes back after it went (BlueZ dropped the player with it).
pub fn offers_player<'a>(mut interfaces: impl Iterator<Item = &'a str>) -> bool {
    interfaces.any(|name| name == MEDIA)
}

fn device(path: &str, properties: &Properties) -> Device {
    let text = |name| match properties.get(name) {
        Some(Value::Text(text) | Value::Path(text)) => text.clone(),
        _ => String::new(),
    };
    let flag = |name| properties.get(name) == Some(&Value::Bool(true));
    // BlueZ makes the Icon from the Class, or from a Bluetooth LE device's Appearance.
    let class = match properties.get("Class") {
        Some(Value::U32(class)) => *class,
        Some(Value::U16(class)) => u32::from(*class),
        Some(Value::Byte(class)) => u32::from(*class),
        _ => 0,
    };
    let major = class >> 8 & 0x1f; // the major device class
    let icon = text("Icon");
    let mut name = text("Alias");
    if name.is_empty() {
        name = text("Name");
    }
    Device {
        path: path.into(),
        mac: text("Address"), // Device1 always has it
        name,
        paired: flag("Paired"),
        trusted: flag("Trusted"),
        connected: flag("Connected"),
        input: major == 0x05 || icon.starts_with("input-"),
        audio: major == 0x04 || icon.starts_with("audio-"),
    }
}

// ---- the media player's values -----------------------------------------------------------------

/// The player's properties, in the order GetAll and RegisterPlayer give them.
const PLAYER_PROPERTIES: [&str; 12] = [
    "PlaybackStatus",
    "LoopStatus",
    "Shuffle",
    "Rate",
    "Metadata",
    "Position",
    "CanGoNext",
    "CanGoPrevious",
    "CanPlay",
    "CanPause",
    "CanSeek",
    "CanControl",
];

/// MPRIS's Metadata: an empty value is left out.
fn metadata(player: &Player) -> Value {
    let tags = &player.tags;
    let mut all = Vec::new();
    if !tags.title.is_empty() {
        all.push(Value::property("xesam:title", Value::text(&tags.title)));
    }
    if !tags.artist.is_empty() {
        let list = Value::Array(vec![Value::text(&tags.artist)]);
        all.push(Value::property("xesam:artist", list));
    }
    if !tags.album.is_empty() {
        all.push(Value::property("xesam:album", Value::text(&tags.album)));
    }
    if player.length > 0 {
        all.push(Value::property("mpris:length", Value::I64(player.length)));
    }
    Value::array(all, "{sv}")
}

/// One property's value; None for a name the player does not have.
pub fn property(player: &Player, name: &str) -> Option<Value> {
    Some(match name {
        "PlaybackStatus" => Value::text(player.status),
        "LoopStatus" => Value::text("None"),
        "Rate" => Value::Double(1.0),
        "Metadata" => metadata(player),
        "Position" => Value::I64(player.position),
        // Nano's player takes play, pause, stop, next and previous; Seek has no command.
        "Shuffle" | "CanSeek" => Value::Bool(false),
        "CanGoNext" | "CanGoPrevious" | "CanPlay" | "CanPause" | "CanControl" => Value::Bool(true),
        _ => return None,
    })
}

/// The properties that `wanted` names, as an a{sv}.
fn some_properties(player: &Player, wanted: impl Fn(&str) -> bool) -> Value {
    let names = PLAYER_PROPERTIES.iter().filter(|name| wanted(name));
    let named = names.filter_map(|name| Some(Value::property(name, property(player, name)?)));
    Value::array(named.collect(), "{sv}")
}

pub fn all_properties(player: &Player) -> Value {
    some_properties(player, |_| true)
}

// ---- calls to BlueZ ----------------------------------------------------------------------------

/// What an answer that comes later is to.
#[derive(Clone)]
pub enum Request {
    RegisterAgent,
    BecomeDefault,
    /// the controllers, for the player
    Controllers,
    /// with this controller
    RegisterPlayer(String),
    Pair(String),
    Connect(String),
    Trust(String),
    PowerOn(String, Rc<Powering>),
}

/// A power_on under way, whose answers become one: a yes if one controller took it.
pub struct Powering {
    pub left: Cell<usize>,
    pub on: Cell<bool>,
}

/// What became of a request.
pub struct Answer {
    /// BlueZ's answer, or its error
    pub message: Option<Message>,
    pub error: Option<String>,
}

impl Answer {
    /// None came.
    pub fn none(error: &str) -> Self {
        Self {
            message: None,
            error: Some(error.into()),
        }
    }
}

struct Waiting {
    serial: u32,
    until: Ms,
    epoch: u32,
    request: Request,
}

/// What an answer brings that the agent hears of only when all the messages that are there have been handled.
pub enum News {
    /// a request that could not be sent
    Unsent(u32, Request),
    Paired(String, Result<(), String>),
    Connected(String, bool),
    Powered(bool),
}

pub struct Bluez {
    pub connection: Connection,
    world: Rc<dyn World>,
    /// bluetoothd's own name on the bus; "" until it answered
    pub owner: RefCell<String>,
    /// counts the times org.bluez changed hands
    pub epoch: Cell<u32>,
    last_call: Cell<Call>,
    /// agent requests that wait for an answer
    held: RefCell<BTreeMap<Call, Message>>,
    waiting: RefCell<Vec<Waiting>>,
    pub news: RefCell<Vec<News>>,
}

impl Bluez {
    pub fn new(connection: Connection, world: Rc<dyn World>) -> Self {
        Self {
            connection,
            world,
            owner: RefCell::default(),
            epoch: Cell::new(0),
            last_call: Cell::new(0),
            held: RefCell::default(),
            waiting: RefCell::default(),
            news: RefCell::default(),
        }
    }

    /// Whether a message is bluetoothd's. The system bus lets only root call the agent (BlueZ's bluetooth.conf), but any
    /// program may send it a signal, so a game could tell it that bluetoothd went away or that a controller came.
    pub fn sent(&self, message: &Message) -> bool {
        let owner = self.owner.borrow();
        !owner.is_empty() && message.sender() == *owner
    }

    pub fn hold(&self, message: Message) -> Call {
        let call = self.last_call.get() + 1;
        self.last_call.set(call);
        self.held.borrow_mut().insert(call, message);
        call
    }

    /// The requests that wait need no answer any more.
    pub fn drop_held(&self) {
        self.held.borrow_mut().clear();
    }

    pub fn send(&self, message: Option<Message>) {
        if let Some(message) = message {
            self.connection.send(&message);
        }
    }

    fn answer(&self, call: Call, with: impl FnOnce(&Message) -> Option<Message>) {
        let held = self.held.borrow_mut().remove(&call);
        self.send(held.as_ref().and_then(with));
    }

    fn ask(&self, call: Option<Message>) -> Option<Message> {
        self.connection.ask(&call?, ASK_MOST as i32)
    }

    fn get_objects() -> Option<Message> {
        Message::call(BLUEZ, "/", OBJECT_MANAGER, "GetManagedObjects", &[])
    }

    fn objects(&self) -> Option<Objects> {
        objects(&self.ask(Self::get_objects())?)
    }

    /// Sends a call (None: there was no memory for it) whose answer comes out of [`Bluez::answered`] or
    /// [`Bluez::expired`], or is [`News::Unsent`].
    fn request(&self, call: Option<Message>, timeout: Ms, request: Request) {
        let epoch = self.epoch.get();
        match call.and_then(|call| self.connection.send(&call)) {
            None => self.news.borrow_mut().push(News::Unsent(epoch, request)),
            Some(serial) => self.waiting.borrow_mut().push(Waiting {
                serial,
                until: self.world.now() + timeout,
                epoch,
                request,
            }),
        }
    }

    /// The request that a message answers, and the epoch it was made in.
    pub fn answered(&self, message: &Message) -> Option<(u32, Request)> {
        let serial = message.answers()?;
        let mut waiting = self.waiting.borrow_mut();
        let i = waiting.iter().position(|w| w.serial == serial)?;
        let waiting = waiting.remove(i);
        Some((waiting.epoch, waiting.request))
    }

    /// The requests that got no answer in time, or `all` that wait.
    pub fn expired(&self, all: bool) -> Vec<(u32, Request)> {
        let now = self.world.now();
        let mut waiting = self.waiting.borrow_mut();
        let expired = waiting.extract_if(.., |w| all || now >= w.until);
        expired.map(|w| (w.epoch, w.request)).collect()
    }

    /// When the next request expires.
    pub fn next_deadline(&self) -> Option<Ms> {
        self.waiting.borrow().iter().map(|w| w.until).min()
    }

    /// Whether messages or news wait, for which poll would not wake.
    pub fn has_more(&self) -> bool {
        !self.news.borrow().is_empty() || self.connection.has_more()
    }

    // ---- the registrations ----

    /// Registers the agent with the capability "KeyboardDisplay": Nano can show a code and the user can type one, so BlueZ
    /// picks the pairing method the other device's capability allows (numeric comparison, pass key entry or display, or
    /// Just Works), as Android's stack does.
    pub fn register_agent(&self) {
        let args = [path(AGENT_PATH), Value::text(crate::daemon::CAPABILITY)];
        self.manage("RegisterAgent", &args, Request::RegisterAgent);
    }

    pub fn become_default(&self) {
        let args = [path(AGENT_PATH)];
        self.manage("RequestDefaultAgent", &args, Request::BecomeDefault);
    }

    fn manage(&self, method: &str, args: &[Value], request: Request) {
        let manager = "org.bluez.AgentManager1";
        let call = Message::call(BLUEZ, "/org/bluez", manager, method, args);
        self.request(call, REGISTER_MOST, request);
    }

    pub fn find_controllers(&self) {
        self.request(Self::get_objects(), REGISTER_MOST, Request::Controllers);
    }

    pub fn register_player(&self, controller: String, player: &Player) {
        let args = [path(PLAYER_PATH), all_properties(player)];
        let call = Message::call(BLUEZ, &controller, MEDIA, "RegisterPlayer", &args);
        self.request(call, REGISTER_MOST, Request::RegisterPlayer(controller));
    }
}

fn path(path: &CStr) -> Value {
    Value::Path(path.to_string_lossy().into_owned())
}

/// Properties.Set of a yes.
fn set(path: &str, interface: &str, name: &str) -> Option<Message> {
    let args = [
        Value::text(interface),
        Value::text(name),
        Value::variant(Value::Bool(true)),
    ];
    Message::call(BLUEZ, path, PROPERTIES, "Set", &args)
}

impl Bus for Bluez {
    fn reply_pin(&self, call: Call, pin: &str) {
        self.answer(call, |m| m.answer(&[Value::text(pin)]));
    }

    fn reply_passkey(&self, call: Call, passkey: u32) {
        self.answer(call, |m| m.answer(&[Value::U32(passkey)]));
    }

    fn reply_ok(&self, call: Call) {
        self.answer(call, |m| m.answer(&[]));
    }

    fn reject(&self, call: Call, why: &str, canceled: bool) {
        let name = if canceled {
            "org.bluez.Error.Canceled"
        } else {
            "org.bluez.Error.Rejected"
        };
        self.answer(call, |m| m.error(name, why));
    }

    fn device(&self, path: &str) -> Device {
        let call = Message::call(BLUEZ, path, PROPERTIES, "GetAll", &[Value::text(DEVICE)]);
        let answer = self.ask(call).and_then(|m| m.values().into_iter().next());
        device(path, &answer.map(properties).unwrap_or_default())
    }

    fn devices(&self) -> Option<Vec<Device>> {
        let objects = self.objects()?;
        let devices = objects
            .iter()
            .filter_map(|(path, interfaces)| Some(device(path, interfaces.get(DEVICE)?)));
        Some(devices.collect())
    }

    fn pair(&self, path: &str, timeout: Ms) {
        let call = Message::call(BLUEZ, path, DEVICE, "Pair", &[]);
        self.request(call, timeout, Request::Pair(path.into()));
    }

    fn cancel_pairing(&self, path: &str) {
        let call = Message::call(BLUEZ, path, DEVICE, "CancelPairing", &[]);
        self.send(call.map(Message::without_answer));
    }

    fn set_trusted(&self, path: &str) {
        let call = set(path, DEVICE, "Trusted");
        self.request(call, REGISTER_MOST, Request::Trust(path.into()));
    }

    fn connect(&self, path: &str, timeout: Ms) {
        let call = Message::call(BLUEZ, path, DEVICE, "Connect", &[]);
        self.request(call, timeout, Request::Connect(path.into()));
    }

    /// Every controller: which of two the sleep turned off (bluetoothctl's own choice) is not known here, and one that is
    /// on stays so.
    fn power_on(&self, timeout: Ms) {
        let objects = self.objects().unwrap_or_default();
        let has_adapter = |(path, interfaces): (String, BTreeMap<_, _>)| {
            interfaces.contains_key(ADAPTER).then_some(path)
        };
        let controllers: Vec<_> = objects.into_iter().filter_map(has_adapter).collect();
        if controllers.is_empty() {
            return self.news.borrow_mut().push(News::Powered(false));
        }
        let powering = Rc::new(Powering {
            left: Cell::new(controllers.len()),
            on: Cell::new(false),
        });
        for path in controllers {
            let call = set(&path, ADAPTER, "Powered");
            self.request(call, timeout, Request::PowerOn(path, powering.clone()));
        }
    }
}

impl MediaBus for Bluez {
    /// A signal nobody has asked for goes no further than the bus. RegisterPlayer carries the state as it was when it was
    /// sent, and what changes before its answer is here is told as well.
    fn player_changed(&self, player: &Player, what: Change) {
        if self.owner.borrow().is_empty() {
            return;
        }
        let changed = some_properties(player, |name| match name {
            "PlaybackStatus" => what.status,
            "Metadata" => what.metadata,
            "Position" => what.position,
            _ => false,
        });
        let args = [Value::text(PLAYER), changed, Value::Empty("s")];
        self.send(Message::signal(
            PLAYER_PATH,
            PROPERTIES,
            "PropertiesChanged",
            &args,
        ));
    }
}
