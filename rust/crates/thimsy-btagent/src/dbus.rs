// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! libdbus (the reference implementation, AFL-2.1 or GPL-2.0+, linked dynamically): a connection to the system bus, and
//! messages with their values read and written whole ([`Value`]). Every call into it is here; rust/abi.sh holds the
//! numbers and structs below against its headers.
//!
//! libdbus calls back in two places only, for a message to an object of this program and for one that is no call to it, and
//! both do no more than keep the message ([`Inbox`]); [`Connection::take`] hands it out when libdbus has returned. So
//! nothing that handles a message runs inside libdbus, and it may make calls of its own.
//!
//! The answers to calls are messages like any other, known by [`Message::answers`]: their time limits are the caller's.
//! libdbus's own list of the calls that wait (DBusPendingCall), its watches and its timeouts are for main loops that it has
//! to be fitted into; this one has a single descriptor to wait on.

use std::cell::RefCell;
use std::collections::VecDeque;
use std::ffi::{CStr, CString, c_char, c_int, c_uint, c_void};
use std::marker::{PhantomData, PhantomPinned};
use std::ptr::{NonNull, null, null_mut};
use std::rc::Rc;

use thimsy_base::sys::{POLLIN, POLLOUT, PollFd};

const BUS_SYSTEM: c_int = 1;
const DISPATCH_DATA_REMAINS: c_int = 0;
const HANDLER_RESULT_HANDLED: c_int = 0;
const HANDLER_RESULT_NOT_YET_HANDLED: c_int = 1;

pub const MESSAGE_TYPE_METHOD_CALL: c_int = 1;
pub const MESSAGE_TYPE_METHOD_RETURN: c_int = 2;
pub const MESSAGE_TYPE_ERROR: c_int = 3;

const TYPE_INVALID: c_int = 0;
const TYPE_ARRAY: c_int = 97; // a
const TYPE_BOOLEAN: c_int = 98; // b
const TYPE_BYTE: c_int = 121; // y
const TYPE_DICT_ENTRY: c_int = 101; // e
const TYPE_DOUBLE: c_int = 100; // d
const TYPE_INT64: c_int = 120; // x
const TYPE_OBJECT_PATH: c_int = 111; // o
const TYPE_STRING: c_int = 115; // s
const TYPE_UINT16: c_int = 113; // q
const TYPE_UINT32: c_int = 117; // u
const TYPE_VARIANT: c_int = 118; // v

/// A type of C's that is only pointed to.
macro_rules! opaque {
    ($($name:ident)*) => {$(
        #[repr(C)]
        struct $name {
            _nothing: [u8; 0],
            _not: PhantomData<(*mut u8, PhantomPinned)>,
        }
    )*};
}
opaque!(DBusConnection DBusMessage);

/// Space for an iterator, which holds nothing to give back: libdbus's own fields, all "don't use this".
#[repr(C)]
struct Iter {
    pointers: [*mut c_void; 2],
    numbers: [c_int; 10],
    pads: [*mut c_void; 2],
}

#[repr(C)]
struct Error {
    name: *const c_char,
    message: *const c_char,
    bits: c_uint,
    padding1: *mut c_void,
}

type OnMessage = unsafe extern "C" fn(*mut DBusConnection, *mut DBusMessage, *mut c_void) -> c_int;

#[repr(C)]
struct VTable {
    unregister_function: Option<unsafe extern "C" fn(*mut DBusConnection, *mut c_void)>,
    message_function: Option<OnMessage>,
    pads: [Option<unsafe extern "C" fn(*mut c_void)>; 4],
}

/// Checked by rust/abi.sh, which reads these lines.
macro_rules! same_in_c {
    ($rust:ty, $c:ident, $member:ident, $place:expr) => {
        const _: () = assert!(std::mem::offset_of!($rust, $member) == $place);
    };
}
same_in_c!(Error, DBusError, name, 0);
same_in_c!(Error, DBusError, message, 8);
same_in_c!(Error, DBusError, padding1, 24);
same_in_c!(VTable, DBusObjectPathVTable, message_function, 8);
const _: () =
    assert!(size_of::<Iter>() == 72 && size_of::<Error>() == 32 && size_of::<VTable>() == 48);

#[link(name = "dbus-1")]
unsafe extern "C" {
    fn dbus_bus_add_match(on: *mut DBusConnection, rule: *const c_char, error: *mut Error);
    fn dbus_bus_get_private(bus: c_int, error: *mut Error) -> *mut DBusConnection;
    fn dbus_bus_name_has_owner(on: *mut DBusConnection, name: *const c_char, e: *mut Error) -> u32;
    fn dbus_connection_add_filter(
        on: *mut DBusConnection,
        function: OnMessage,
        data: *mut c_void,
        free: Option<unsafe extern "C" fn(*mut c_void)>,
    ) -> u32;
    fn dbus_connection_close(on: *mut DBusConnection);
    fn dbus_connection_dispatch(on: *mut DBusConnection) -> c_int;
    fn dbus_connection_get_dispatch_status(on: *mut DBusConnection) -> c_int;
    fn dbus_connection_get_is_connected(on: *mut DBusConnection) -> u32;
    fn dbus_connection_get_unix_fd(on: *mut DBusConnection, fd: *mut c_int) -> u32;
    fn dbus_connection_has_messages_to_send(on: *mut DBusConnection) -> u32;
    fn dbus_connection_read_write(on: *mut DBusConnection, timeout: c_int) -> u32;
    fn dbus_connection_register_object_path(
        on: *mut DBusConnection,
        path: *const c_char,
        vtable: *const VTable,
        data: *mut c_void,
    ) -> u32;
    fn dbus_connection_send(on: *mut DBusConnection, m: *mut DBusMessage, serial: *mut u32) -> u32;
    fn dbus_connection_send_with_reply_and_block(
        on: *mut DBusConnection,
        message: *mut DBusMessage,
        timeout: c_int,
        error: *mut Error,
    ) -> *mut DBusMessage;
    fn dbus_connection_set_exit_on_disconnect(on: *mut DBusConnection, exit: u32);
    fn dbus_connection_unref(connection: *mut DBusConnection);
    fn dbus_error_free(error: *mut Error);
    fn dbus_error_init(error: *mut Error);
    fn dbus_message_get_error_name(m: *mut DBusMessage) -> *const c_char;
    fn dbus_message_get_interface(m: *mut DBusMessage) -> *const c_char;
    fn dbus_message_get_member(m: *mut DBusMessage) -> *const c_char;
    fn dbus_message_get_no_reply(m: *mut DBusMessage) -> u32;
    fn dbus_message_get_path(m: *mut DBusMessage) -> *const c_char;
    fn dbus_message_get_reply_serial(m: *mut DBusMessage) -> u32;
    fn dbus_message_get_sender(m: *mut DBusMessage) -> *const c_char;
    fn dbus_message_get_signature(m: *mut DBusMessage) -> *const c_char;
    fn dbus_message_get_type(m: *mut DBusMessage) -> c_int;
    fn dbus_message_iter_abandon_container(it: *mut Iter, inner: *mut Iter);
    fn dbus_message_iter_append_basic(it: *mut Iter, kind: c_int, value: *const c_void) -> u32;
    fn dbus_message_iter_close_container(it: *mut Iter, inner: *mut Iter) -> u32;
    fn dbus_message_iter_get_arg_type(it: *mut Iter) -> c_int;
    fn dbus_message_iter_get_basic(it: *mut Iter, value: *mut c_void);
    fn dbus_message_iter_init(m: *mut DBusMessage, it: *mut Iter) -> u32;
    fn dbus_message_iter_init_append(m: *mut DBusMessage, it: *mut Iter);
    fn dbus_message_iter_next(it: *mut Iter) -> u32;
    fn dbus_message_iter_open_container(
        it: *mut Iter,
        kind: c_int,
        signature: *const c_char,
        inner: *mut Iter,
    ) -> u32;
    fn dbus_message_iter_recurse(it: *mut Iter, inner: *mut Iter);
    fn dbus_message_new_error(
        call: *mut DBusMessage,
        name: *const c_char,
        text: *const c_char,
    ) -> *mut DBusMessage;
    fn dbus_message_new_method_call(
        bus_name: *const c_char,
        path: *const c_char,
        interface: *const c_char,
        method: *const c_char,
    ) -> *mut DBusMessage;
    fn dbus_message_new_method_return(call: *mut DBusMessage) -> *mut DBusMessage;
    fn dbus_message_new_signal(
        path: *const c_char,
        interface: *const c_char,
        name: *const c_char,
    ) -> *mut DBusMessage;
    fn dbus_message_ref(m: *mut DBusMessage) -> *mut DBusMessage;
    fn dbus_message_set_no_reply(m: *mut DBusMessage, no_reply: u32);
    fn dbus_message_unref(m: *mut DBusMessage);
    fn dbus_validate_path(path: *const c_char, error: *mut Error) -> u32;
}

// ---- values ------------------------------------------------------------------------------------

/// A value in a message. A text is UTF-8 with no NUL, which libdbus sees to in what it reads.
#[derive(Clone, Debug, PartialEq)]
pub enum Value {
    Bool(bool),
    Byte(u8),
    U16(u16),
    U32(u32),
    I64(i64),
    Double(f64),
    Text(String),
    Path(String),
    Variant(Box<Value>),
    /// one of a dictionary, which is an array of these
    Entry(Box<(Value, Value)>),
    /// values of one type
    Array(Vec<Value>),
    /// for a message to send: an array with nothing in it, of the type with this signature
    Empty(&'static str),
    /// a value read of any other type
    Other,
}

impl Value {
    pub fn text(text: &str) -> Self {
        Self::Text(text.into())
    }

    pub fn variant(value: Self) -> Self {
        Self::Variant(Box::new(value))
    }

    /// `{sv}`, as a dictionary of properties has them.
    pub fn property(name: &str, value: Self) -> Self {
        Self::Entry(Box::new((Self::text(name), Self::variant(value))))
    }

    /// An array, which is one of the type `of` when it is empty.
    pub fn array(values: Vec<Self>, of: &'static str) -> Self {
        if values.is_empty() {
            Self::Empty(of)
        } else {
            Self::Array(values)
        }
    }

    fn signature(&self) -> String {
        match self {
            Self::Bool(_) => "b".into(),
            Self::Byte(_) => "y".into(),
            Self::U16(_) => "q".into(),
            Self::U32(_) => "u".into(),
            Self::I64(_) => "x".into(),
            Self::Double(_) => "d".into(),
            Self::Text(_) => "s".into(),
            Self::Path(_) => "o".into(),
            Self::Variant(_) => "v".into(),
            Self::Entry(entry) => format!("{{{}{}}}", entry.0.signature(), entry.1.signature()),
            Self::Array(values) => {
                format!(
                    "a{}",
                    values.first().map(Self::signature).unwrap_or_default()
                )
            }
            Self::Empty(of) => format!("a{of}"),
            Self::Other => String::new(),
        }
    }
}

fn new_iter() -> Iter {
    Iter {
        pointers: [null_mut(); 2],
        numbers: [0; 10],
        pads: [null_mut(); 2],
    }
}

/// C's text, "" for none.
///
/// # Safety
///
/// Null, or a string with its NUL that lives through the call.
unsafe fn text_of(text: *const c_char) -> String {
    if text.is_null() {
        return String::new();
    }
    // SAFETY: the caller's promise.
    unsafe { CStr::from_ptr(text) }
        .to_string_lossy()
        .into_owned()
}

/// A text for C, up to a NUL in it.
fn c_text(text: &str) -> CString {
    CString::new(text.split('\0').next().unwrap_or_default()).unwrap_or_default()
}

/// The value at an iterator, which stands on one, with all that is in it. libdbus lets nothing be nested deeper than 64.
///
/// # Safety
///
/// `it` reads a message that lives through the call.
unsafe fn read(it: &mut Iter) -> Value {
    // SAFETY: the caller's promise, for this and each block below; get_basic writes a value of the type that the iterator
    // stands on, which each arm has room for, and a text is the message's own.
    let kind = unsafe { dbus_message_iter_get_arg_type(it) };
    macro_rules! basic {
        ($type:ty) => {{
            let mut value = <$type>::default();
            // SAFETY: as above.
            unsafe { dbus_message_iter_get_basic(it, (&raw mut value).cast()) };
            value
        }};
    }
    let mut string = || {
        let mut value: *const c_char = null();
        // SAFETY: as above.
        unsafe {
            dbus_message_iter_get_basic(it, (&raw mut value).cast());
            text_of(value)
        }
    };
    match kind {
        TYPE_STRING => Value::Text(string()),
        TYPE_OBJECT_PATH => Value::Path(string()),
        TYPE_BOOLEAN => Value::Bool(basic!(u32) != 0),
        TYPE_BYTE => Value::Byte(basic!(u8)),
        TYPE_UINT16 => Value::U16(basic!(u16)),
        TYPE_UINT32 => Value::U32(basic!(u32)),
        TYPE_INT64 => Value::I64(basic!(i64)),
        TYPE_DOUBLE => Value::Double(basic!(f64)),
        TYPE_VARIANT | TYPE_DICT_ENTRY | TYPE_ARRAY => {
            let mut inner = new_iter();
            // SAFETY: as above; the iterator stands on a container.
            let mut values = unsafe {
                dbus_message_iter_recurse(it, &mut inner);
                read_all(&mut inner)
            };
            match (kind, values.pop()) {
                (TYPE_ARRAY, last) => {
                    values.extend(last);
                    Value::Array(values)
                }
                (TYPE_VARIANT, Some(value)) => Value::variant(value),
                (TYPE_DICT_ENTRY, Some(value)) => match values.pop() {
                    Some(key) => Value::Entry(Box::new((key, value))),
                    None => Value::Other,
                },
                _ => Value::Other,
            }
        }
        _ => Value::Other,
    }
}

/// The values from an iterator on.
///
/// # Safety
///
/// As for [`read`].
unsafe fn read_all(it: &mut Iter) -> Vec<Value> {
    let mut values = Vec::new();
    // SAFETY: the caller's promise.
    while unsafe { dbus_message_iter_get_arg_type(it) } != TYPE_INVALID {
        // SAFETY: as above, and the iterator stands on a value.
        unsafe {
            values.push(read(it));
            dbus_message_iter_next(it);
        }
    }
    values
}

/// Appends a value. False: no memory for it, or no value to send, and the message is of no use.
///
/// # Safety
///
/// `it` appends to a message, or to a container of one that is open, that lives through the call.
unsafe fn write(it: &mut Iter, value: &Value) -> bool {
    // SAFETY: the caller's promise, for each block below; what is passed is a value of the type named, a text with its NUL
    // that lives through the call.
    let basic = |it: &mut Iter, kind, value: *const c_void| unsafe {
        dbus_message_iter_append_basic(it, kind, value) != 0
    };
    let string = |it: &mut Iter, kind, text: &str| {
        let text = c_text(text);
        let start = text.as_ptr();
        basic(it, kind, (&raw const start).cast())
    };
    let (kind, of, inside) = match value {
        Value::Bool(v) => {
            let v = u32::from(*v);
            return basic(it, TYPE_BOOLEAN, (&raw const v).cast());
        }
        Value::Byte(v) => return basic(it, TYPE_BYTE, (&raw const *v).cast()),
        Value::U16(v) => return basic(it, TYPE_UINT16, (&raw const *v).cast()),
        Value::U32(v) => return basic(it, TYPE_UINT32, (&raw const *v).cast()),
        Value::I64(v) => return basic(it, TYPE_INT64, (&raw const *v).cast()),
        Value::Double(v) => return basic(it, TYPE_DOUBLE, (&raw const *v).cast()),
        Value::Text(v) => return string(it, TYPE_STRING, v),
        Value::Path(v) => return string(it, TYPE_OBJECT_PATH, v),
        Value::Other => return false,
        Value::Variant(v) => (TYPE_VARIANT, Some(v.signature()), vec![&**v]),
        Value::Entry(v) => (TYPE_DICT_ENTRY, None, vec![&v.0, &v.1]),
        Value::Array(v) => (
            TYPE_ARRAY,
            v.first().map(Value::signature),
            v.iter().collect(),
        ),
        Value::Empty(of) => (TYPE_ARRAY, Some((*of).into()), vec![]),
    };
    let of = of.map(|of| c_text(&of));
    let of = of.as_ref().map_or(null(), |of| of.as_ptr());
    let mut inner = new_iter();
    // SAFETY: as above; the signature is the values' own, and what was opened is closed or given up.
    unsafe {
        if dbus_message_iter_open_container(it, kind, of, &mut inner) == 0 {
            return false;
        }
        if !inside.iter().all(|value| write(&mut inner, value)) {
            dbus_message_iter_abandon_container(it, &mut inner);
            return false;
        }
        dbus_message_iter_close_container(it, &mut inner) != 0
    }
}

// ---- messages ----------------------------------------------------------------------------------

/// A message: one reference to libdbus's own.
pub struct Message(NonNull<DBusMessage>);

impl Drop for Message {
    fn drop(&mut self) {
        // SAFETY: the reference this has, given back once.
        unsafe { dbus_message_unref(self.raw()) };
    }
}

impl Message {
    fn raw(&self) -> *mut DBusMessage {
        self.0.as_ptr()
    }

    /// A call with its arguments. None: `path` is no path, or there is no memory for it.
    pub fn call(
        to: &str,
        path: &str,
        interface: &str,
        method: &str,
        args: &[Value],
    ) -> Option<Self> {
        let (to, path) = (c_text(to), c_text(path));
        let (interface, method) = (c_text(interface), c_text(method));
        // SAFETY: strings with their NUL, copied; no error is asked for. The new message's one reference is taken.
        let message = unsafe {
            if dbus_validate_path(path.as_ptr(), null_mut()) == 0 {
                return None;
            }
            dbus_message_new_method_call(
                to.as_ptr(),
                path.as_ptr(),
                interface.as_ptr(),
                method.as_ptr(),
            )
        };
        NonNull::new(message).map(Self)?.with(args)
    }

    pub fn signal(path: &CStr, interface: &str, name: &str, args: &[Value]) -> Option<Self> {
        let (interface, name) = (c_text(interface), c_text(name));
        // SAFETY: strings with their NUL, copied; the new message's one reference is taken.
        let message =
            unsafe { dbus_message_new_signal(path.as_ptr(), interface.as_ptr(), name.as_ptr()) };
        NonNull::new(message).map(Self)?.with(args)
    }

    /// The answer to this call.
    pub fn answer(&self, values: &[Value]) -> Option<Self> {
        // SAFETY: a message that lives through the call; the new one's reference is taken.
        let message = unsafe { dbus_message_new_method_return(self.raw()) };
        NonNull::new(message).map(Self)?.with(values)
    }

    /// The error that answers this call.
    pub fn error(&self, name: &str, text: &str) -> Option<Self> {
        let (name, text) = (c_text(name), c_text(text));
        // SAFETY: a message that lives through the call and strings with their NUL, copied; the new message's reference
        // is taken.
        let message = unsafe { dbus_message_new_error(self.raw(), name.as_ptr(), text.as_ptr()) };
        NonNull::new(message).map(Self)
    }

    fn with(self, values: &[Value]) -> Option<Self> {
        let mut it = new_iter();
        // SAFETY: the iterator appends to this message, which nothing else has yet.
        let whole = unsafe {
            dbus_message_iter_init_append(self.raw(), &mut it);
            values.iter().all(|value| write(&mut it, value))
        };
        whole.then_some(self)
    }

    pub fn values(&self) -> Vec<Value> {
        let mut it = new_iter();
        // SAFETY: the iterator reads this message, which lives through the block.
        unsafe {
            if dbus_message_iter_init(self.raw(), &mut it) == 0 {
                return vec![];
            }
            read_all(&mut it)
        }
    }

    /// One of its header's fields, "" when it has none.
    fn field(&self, get: unsafe extern "C" fn(*mut DBusMessage) -> *const c_char) -> String {
        // SAFETY: a message that lives through the call, and a text of its own or null.
        unsafe { text_of(get(self.raw())) }
    }

    /// Such as [`MESSAGE_TYPE_ERROR`].
    pub fn kind(&self) -> c_int {
        // SAFETY: a message that lives through the call.
        unsafe { dbus_message_get_type(self.raw()) }
    }

    pub fn path(&self) -> String {
        self.field(dbus_message_get_path)
    }

    pub fn interface(&self) -> String {
        self.field(dbus_message_get_interface)
    }

    pub fn member(&self) -> String {
        self.field(dbus_message_get_member)
    }

    pub fn sender(&self) -> String {
        self.field(dbus_message_get_sender)
    }

    pub fn error_name(&self) -> String {
        self.field(dbus_message_get_error_name)
    }

    pub fn signature(&self) -> String {
        self.field(dbus_message_get_signature)
    }

    /// The number of the call this answers.
    pub fn answers(&self) -> Option<u32> {
        // SAFETY: a message that lives through the call.
        let serial = unsafe { dbus_message_get_reply_serial(self.raw()) };
        (serial != 0).then_some(serial)
    }

    pub fn wants_answer(&self) -> bool {
        // SAFETY: a message that lives through the call.
        unsafe { dbus_message_get_no_reply(self.raw()) == 0 }
    }

    pub fn without_answer(self) -> Self {
        // SAFETY: a message that is not sent yet.
        unsafe { dbus_message_set_no_reply(self.raw(), 1) };
        self
    }
}

// ---- the connection ----------------------------------------------------------------------------

/// The messages that came, oldest first.
type Inbox = RefCell<VecDeque<Message>>;

/// # Safety
///
/// `message` is one that lives through the call, `inbox` the [`Inbox`] of a [`Connection`] that is open.
unsafe fn keep(message: *mut DBusMessage, inbox: *mut c_void) {
    // SAFETY: the caller's promise; the message gets a reference more.
    let (message, inbox) = unsafe { (dbus_message_ref(message), &*inbox.cast::<Inbox>()) };
    inbox
        .borrow_mut()
        .extend(NonNull::new(message).map(Message));
}

/// A message to an object of this program: a call is kept, to be answered later.
unsafe extern "C" fn on_call(
    _: *mut DBusConnection,
    message: *mut DBusMessage,
    inbox: *mut c_void,
) -> c_int {
    // SAFETY: libdbus's message, and the data given with this function.
    unsafe {
        if dbus_message_get_type(message) != MESSAGE_TYPE_METHOD_CALL {
            return HANDLER_RESULT_NOT_YET_HANDLED;
        }
        keep(message, inbox);
    }
    HANDLER_RESULT_HANDLED
}

/// Any message: a call goes on to its object, and what is none is kept.
unsafe extern "C" fn on_message(
    _: *mut DBusConnection,
    message: *mut DBusMessage,
    inbox: *mut c_void,
) -> c_int {
    // SAFETY: libdbus's message, and the data given with this function.
    unsafe {
        if dbus_message_get_type(message) != MESSAGE_TYPE_METHOD_CALL {
            keep(message, inbox);
        }
    }
    HANDLER_RESULT_NOT_YET_HANDLED
}

const ON_CALL: VTable = VTable {
    unregister_function: None,
    message_function: Some(on_call),
    pads: [None; 4],
};

/// Runs a call that says with a DBusError what went wrong: the error's message.
fn attempt<T>(call: impl FnOnce(*mut Error) -> T) -> Result<T, String> {
    let mut error = Error {
        name: null(),
        message: null(),
        bits: 0,
        padding1: null_mut(),
    };
    // SAFETY: a DBusError to fill in, made empty first and freed after its texts are copied.
    unsafe {
        dbus_error_init(&mut error);
        let done = call(&mut error);
        let result = if error.name.is_null() {
            Ok(done)
        } else {
            Err(text_of(error.message))
        };
        dbus_error_free(&mut error);
        result
    }
}

/// A connection of this program's own to the system bus.
pub struct Connection {
    raw: NonNull<DBusConnection>,
    inbox: Rc<Inbox>,
}

impl Drop for Connection {
    fn drop(&mut self) {
        // SAFETY: a private connection, closed and given back once. Nothing dispatches it any more, so the callbacks that
        // have the inbox are not called.
        unsafe {
            dbus_connection_close(self.raw());
            dbus_connection_unref(self.raw());
        }
    }
}

impl Connection {
    fn raw(&self) -> *mut DBusConnection {
        self.raw.as_ptr()
    }

    fn inbox(&self) -> *mut c_void {
        Rc::as_ptr(&self.inbox).cast_mut().cast()
    }

    /// DBUS_SYSTEM_BUS_ADDRESS, else libdbus's default socket. An error is why not.
    pub fn open() -> Result<Self, String> {
        // SAFETY: a DBusError to fill in; the new connection is this one's alone.
        let raw = attempt(|error| unsafe { dbus_bus_get_private(BUS_SYSTEM, error) })?;
        Self::on(NonNull::new(raw).ok_or("no system bus")?)
    }

    /// `raw` is a private connection that is this one's alone.
    fn on(raw: NonNull<DBusConnection>) -> Result<Self, String> {
        let inbox = Rc::default();
        let connection = Self { raw, inbox };
        // SAFETY: a connection that is open. The filter's data is the inbox, which lives as long as the connection.
        let filter = unsafe {
            dbus_connection_set_exit_on_disconnect(raw.as_ptr(), 0);
            dbus_connection_add_filter(raw.as_ptr(), on_message, connection.inbox(), None)
        };
        match filter {
            0 => Err("out of memory setting up the bus connection".into()),
            _ => Ok(connection),
        }
    }

    /// Makes `path` an object of this program: the calls to it come out of [`Connection::take`].
    pub fn export(&self, path: &CStr) -> bool {
        // SAFETY: a path with its NUL, copied, as the table is; its data is the inbox, which lives as long as the
        // connection.
        unsafe {
            dbus_connection_register_object_path(self.raw(), path.as_ptr(), &ON_CALL, self.inbox())
                != 0
        }
    }

    /// Asks the bus for the messages that fit a rule, and waits for its answer.
    pub fn watch(&self, rule: &CStr) -> Result<(), String> {
        // SAFETY: a string with its NUL, and a DBusError to fill in.
        attempt(|error| unsafe { dbus_bus_add_match(self.raw(), rule.as_ptr(), error) })
    }

    /// Whether some program has this name, once the bus has answered.
    pub fn has_owner(&self, name: &CStr) -> Result<bool, String> {
        // SAFETY: a string with its NUL, and a DBusError to fill in.
        attempt(|error| unsafe { dbus_bus_name_has_owner(self.raw(), name.as_ptr(), error) != 0 })
    }

    pub fn is_connected(&self) -> bool {
        // SAFETY: a connection that is open.
        unsafe { dbus_connection_get_is_connected(self.raw()) != 0 }
    }

    /// Sends a message, or keeps it until the bus takes it ([`Connection::poll_fd`]). Its number; None when it can not be
    /// sent.
    pub fn send(&self, message: &Message) -> Option<u32> {
        let mut serial = 0;
        // SAFETY: a message, of which the connection takes a reference of its own, and a number to fill in.
        let sent = unsafe { dbus_connection_send(self.raw(), message.raw(), &mut serial) != 0 };
        (sent && self.is_connected()).then_some(serial)
    }

    /// Sends a call and waits for its answer, `timeout` milliseconds at most; what else comes meanwhile waits for
    /// [`Connection::dispatch`]. None for an error, too.
    pub fn ask(&self, call: &Message, timeout: i32) -> Option<Message> {
        // SAFETY: a message, and a DBusError to fill in; the answer's one reference is taken.
        let answer = attempt(|error| unsafe {
            dbus_connection_send_with_reply_and_block(self.raw(), call.raw(), timeout, error)
        });
        NonNull::new(answer.ok()?).map(Message)
    }

    /// What to wait for before [`Connection::read_write`].
    pub fn poll_fd(&self) -> PollFd {
        let mut fd = -1;
        // SAFETY: a connection that is open, and a number to fill in.
        let sends = unsafe {
            dbus_connection_get_unix_fd(self.raw(), &mut fd);
            dbus_connection_has_messages_to_send(self.raw()) != 0
        };
        PollFd {
            fd,
            events: if sends { POLLIN | POLLOUT } else { POLLIN },
            revents: 0,
        }
    }

    /// Reads and writes what it can without waiting.
    pub fn read_write(&self) {
        // SAFETY: a connection that is open.
        unsafe { dbus_connection_read_write(self.raw(), 0) };
    }

    /// Whether messages wait that were read already.
    pub fn has_more(&self) -> bool {
        // SAFETY: a connection that is open.
        unsafe { dbus_connection_get_dispatch_status(self.raw()) == DISPATCH_DATA_REMAINS }
    }

    /// Hands one message to the callbacks, or to libdbus's own answers (a call to an object that is not there). Whether
    /// more wait.
    pub fn dispatch(&self) -> bool {
        // SAFETY: a connection that is open; the callbacks only keep the message.
        unsafe { dbus_connection_dispatch(self.raw()) == DISPATCH_DATA_REMAINS }
    }

    /// The next message that [`Connection::dispatch`] brought.
    pub fn take(&self) -> Option<Message> {
        self.inbox.borrow_mut().pop_front()
    }
}

#[cfg(test)]
impl Connection {
    /// The bus at `address`: libdbus reads DBUS_SYSTEM_BUS_ADDRESS once, and each test has a bus of its own.
    pub fn open_at(address: &str) -> Result<Self, String> {
        #[link(name = "dbus-1")]
        unsafe extern "C" {
            fn dbus_connection_open_private(
                address: *const c_char,
                error: *mut Error,
            ) -> *mut DBusConnection;
            fn dbus_bus_register(on: *mut DBusConnection, error: *mut Error) -> u32;
        }
        let address = c_text(address);
        // SAFETY: a string with its NUL, and a DBusError to fill in; the new connection is this one's alone.
        let raw =
            attempt(|error| unsafe { dbus_connection_open_private(address.as_ptr(), error) })?;
        let connection = Self::on(NonNull::new(raw).ok_or("no bus")?)?;
        // SAFETY: a connection that is open, and a DBusError to fill in.
        attempt(|error| unsafe { dbus_bus_register(raw, error) })?;
        Ok(connection)
    }

    /// Makes every path an object of this program.
    pub fn export_all(&self) {
        #[link(name = "dbus-1")]
        unsafe extern "C" {
            fn dbus_connection_register_fallback(
                on: *mut DBusConnection,
                path: *const c_char,
                vtable: *const VTable,
                data: *mut c_void,
            ) -> u32;
        }
        // SAFETY: as in `export`.
        let done = unsafe {
            dbus_connection_register_fallback(self.raw(), c"/".as_ptr(), &ON_CALL, self.inbox())
        };
        assert_ne!(done, 0);
    }
}
