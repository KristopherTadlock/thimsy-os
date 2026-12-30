// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Debug (parity-14; FEATURE-GAPS S-21): USB Debugging and Wireless Debugging on Linux are SSH. It owns D50ssh at
//! runtime: start while either persist.thimsy.usb.debug or persist.thimsy.ssh.enabled is on, stop when both are off,
//! one action at a time (the latest wanted state is queued, as the Clock module does for D40time). It publishes whether
//! root has a password or key of the user's own ([`CREDENTIAL_KEY`], which Nano reads without blocking) and sets a
//! password Nano hands over in a file of its own folder (debug:set-password:<nonce>, piped to thimsy-ssh-passwd as
//! root; the text never reaches the store, a command line or a log). It asks Android's per-network question (NanoPrompt
//! adb_wifi) when Wireless Debugging is on and the joined network is not trusted: Deny turns Wireless Debugging off,
//! "Always allow" adds the BSSID to the trusted file ([`TRUSTED_FILE`]), and leaving the network ([`LEFT_LOOKS`] looks
//! without one) turns it off and takes an open question down. It publishes [`TRUSTED_NOW_KEY`] for ssh-gate. Dev images
//! keep D50ssh's default (an unset persist.thimsy.ssh.enabled is on, trusted, and asks nothing; the credential rule is
//! not enforced there). The one difference from Android: no per-computer RSA question on USB; the password or key the
//! user set is the authorization (PARITY).

use std::fmt::Write as _;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write as _};
use std::os::fd::{AsFd, AsRawFd, RawFd};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};
use std::os::unix::net::UnixDatagram;
use std::rc::Rc;

use thimsy_base::atomic_file::{self, WriteOptions, make_dirs, read_regular};
use thimsy_base::sys::{
    O_DIRECTORY, O_NOFOLLOW, O_NONBLOCK, c_string, code, effective_ids, strerror,
};
use thimsy_base::{show, users};

use crate::core::bytes::{trimmed, whole_number};
use super::battery::PROMPT_DIR;
use crate::core::Ms;
use crate::core::module::{
    Answer, Context, Declarations, Module, Request, SleepPhase, SpawnSpec, ok, rank, refuse,
};
use crate::io::proc::exit_code;
use crate::io::sys::{as_standard_input, open_in, remove_in};

pub fn make() -> Box<dyn Module> {
    make_with(Hooks::default())
}

/// What the tests replace.
#[derive(Default)]
pub struct Hooks {
    /// The joined Wi-Fi network, in place of wpa_supplicant's answer: it is there at once.
    pub network: Option<Box<dyn Fn() -> Option<Network>>>,
    /// A fresh nonce, in place of /dev/urandom's
    pub nonce: Option<Box<dyn Fn() -> String>>,
}

pub fn make_with(hooks: Hooks) -> Box<dyn Module> {
    Box::new(Debug {
        hooks,
        ..Debug::default()
    })
}

pub const USB_DEBUG_KEY: &str = "persist.thimsy.usb.debug";
pub const SSH_ENABLED_KEY: &str = "persist.thimsy.ssh.enabled";
/// Wireless Debugging's trusted networks, one BSSID a line, in root's own SSH folder (0700, made by D50ssh): as many as
/// Android keeps (a store key holds 91 bytes, five BSSIDs), and nano cannot write it.
pub const TRUSTED_FILE: &str = "/storage/.config/thimsy/ssh/wifi_trusted";
/// "1" while Wi-Fi peers may come in
pub const TRUSTED_NOW_KEY: &str = "sys.thimsy.ssh.wifi_trusted_now";
/// "1" while root has a password or key of the user's own, "0" otherwise (Nano's Debug seam)
pub const CREDENTIAL_KEY: &str = "sys.thimsy.ssh.credential";
/// "1" while root has a password of the user's own, whatever keys there are, "0" otherwise: Nano's Debugging Password
/// row (CU-DEBUG-PASSWORD-1)
pub const PASSWORD_KEY: &str = "sys.thimsy.ssh.password";
/// thimsy-ssh-passwd's exit status for the published default password on a release image, and the answer that Nano
/// knows it by (its platform/linux/Debug.cpp)
pub const PUBLIC_STATUS: i32 = 3;
const PUBLIC_ANSWER: &str = "error:public password";
/// NanoPrompt's kReqProp (nano/NanoPrompt.h)
pub const REQUEST_KEY: &str = "sys.gammaos.prompt.req";
/// NanoPrompt's kReplyProp
pub const REPLY_KEY: &str = "sys.gammaos.prompt.reply";
/// D50ssh's HASH_FILE
pub const HASH_FILE: &str = "/storage/.config/thimsy/ssh/root.hash";
/// S00base binds the folder root in it over /root: this copy on the data partition is what dropbear reads.
const HOME_ROOT: &str = "/storage/.config/thimsy/home";
/// Nano's own folder, where it leaves a password to set, and how that file's name starts
pub const NANO_DIR: &str = "/run/thimsy/nano";
const PASSWORD_FILE_PREFIX: &str = "sshpw.";
const MAX_PASSWORD_FILE: usize = 256;
/// D50ssh's public default password hash (its DEFAULT_HASH; test_rcs.py pins it)
pub const DEFAULT_HASH: &str = "$6$ThimsyDefault$HvvFMeHJl6X.ngQJ2.fYnAJiy/MIecv8PGnn/4p.5aAHxhy.QBMOSlNQaDhaRzchIaXO1YtP4D5fKhrMHDNcN.";
/// How often the joined network is read while Wireless Debugging is on
pub const WIFI_POLL: Ms = 5000;
/// The network is left once this many looks in a row found none: 25 to 30 s, long enough for a roam and for Wi-Fi to
/// come back after a sleep. [`TRUSTED_NOW_KEY`] is "0" from the first of them.
pub const LEFT_LOOKS: u32 = 6;

const DEFERRED_LOG: &str = "/run/thimsy/log/deferred.log";
const D50SSH: &str = "/etc/init.d/deferred/D50ssh";
const SSH_PASSWD: &str = "/usr/sbin/thimsy-ssh-passwd";
const MIB: u64 = 1 << 20;

const TIMER_WIFI: i32 = 1;
const FD_WPA: i32 = 1;

// ---- The credential -------------------------------------------------------------------------------------------------

fn lines(text: &[u8]) -> impl Iterator<Item = &[u8]> {
    text.split(|c| *c == b'\n')
}

fn first_line(text: &[u8]) -> &[u8] {
    lines(text).next().unwrap_or_default()
}

/// A crypt(3) hash D50ssh takes (its valid_hash): '$', one of `[0-9a-z]`, anything, '$', at least one more character;
/// and only `[A-Za-z0-9./$=]` throughout, so nothing that could end a shadow field or line.
pub fn valid_hash(hash: &[u8]) -> bool {
    let [b'$', id, rest @ ..] = hash else {
        return false;
    };
    let second = rest.iter().position(|c| *c == b'$');
    let allowed = |c: &u8| c.is_ascii_alphanumeric() || matches!(c, b'.' | b'/' | b'$' | b'=');
    (id.is_ascii_digit() || id.is_ascii_lowercase())
        && second.is_some_and(|at| at + 1 < rest.len())
        && hash.iter().all(allowed)
}

/// Root has a password of the user's own: the hash file's first line is a valid hash that is not the public default.
pub fn password_own(hash_file: &[u8]) -> bool {
    let hash = trimmed(first_line(hash_file));
    valid_hash(hash) && hash != DEFAULT_HASH.as_bytes()
}

/// The credential rule: the user's own password ([`password_own`]) or an authorized key (a line that is neither blank
/// nor a comment). An empty hash file reads as the default.
pub fn credential_set(hash_file: &[u8], authorized_keys: &[u8]) -> bool {
    let is_key = |line: &[u8]| !matches!(trimmed(line), [] | [b'#', ..]);
    password_own(hash_file) || lines(authorized_keys).any(is_key)
}

// ---- The trusted networks -------------------------------------------------------------------------------------------

/// Whether a list of BSSIDs, one a line (commas are taken too), holds one. Case makes no difference.
pub fn trusted_contains(list: &[u8], bssid: &[u8]) -> bool {
    let bssid = trimmed(bssid);
    let mut items = list.split(|c| matches!(c, b',' | b'\n'));
    !bssid.is_empty() && items.any(|item| trimmed(item).eq_ignore_ascii_case(bssid))
}

/// The list with one more, in lower case on a line of its own.
pub fn trusted_add(list: &[u8], bssid: &[u8]) -> Vec<u8> {
    let bssid = trimmed(bssid).to_ascii_lowercase();
    let mut out = list.to_vec();
    if bssid.is_empty() || trusted_contains(list, &bssid) {
        return out;
    }
    if out.last().is_some_and(|c| *c != b'\n') {
        out.push(b'\n');
    }
    out.extend(bssid);
    out.push(b'\n');
    out
}

// ---- The question ---------------------------------------------------------------------------------------------------

fn json_string(text: &[u8]) -> Vec<u8> {
    let mut out = vec![b'"'];
    for &c in text {
        match c {
            b'"' | b'\\' => out.extend([b'\\', c]),
            0..0x20 => out.extend(format!("\\u{c:04x}").bytes()),
            _ => out.push(c),
        }
    }
    out.push(b'"');
    out
}

/// NanoPrompt's adb_wifi request file, in the shape that nano/NanoPrompt.h documents and its parseRequest checks (every
/// field, options and default included), written again here (I5).
pub fn prompt_request_json(id: i64, nonce: &str, network: &Network) -> Vec<u8> {
    [
        format!("{{\"v\":1,\"id\":{id},\"type\":\"adb_wifi\",\"nonce\":").as_bytes(),
        &json_string(nonce.as_bytes()),
        b",\"timeout_ms\":120000,\"args\":{\"ssid\":",
        &json_string(&network.ssid),
        b",\"bssid\":",
        &json_string(&network.bssid),
        b"},\"checkbox\":{\"id\":\"always\"},\"options\":[\"deny\",\"allow\"],\"default\":\"deny\"}",
    ]
    .concat()
}

/// What the player said to a question.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Reply {
    Deny,
    Allow { always: bool },
}

/// Nano's answer in [`REPLY_KEY`] to the question `shown` ("<id>.<seq>"):
///   <id>.<seq>|<nonce, or - on a deny>|answer|<shownMs>|allow or deny|<pressMs>|always=<0|1>
/// An allow must carry the nonce; anything else is not an answer.
pub fn parse_prompt_reply(value: &[u8], shown: &str, nonce: &str) -> Option<Reply> {
    let fields: Vec<&[u8]> = value.split(|c| *c == b'|').collect();
    let [id, their_nonce, b"answer", up, said, pressed, always] = fields[..] else {
        return None;
    };
    let number = |s| whole_number(s, 18).is_some();
    if id != shown.as_bytes() || !number(up) || !number(pressed) {
        return None;
    }
    let always = match always {
        b"always=0" => false,
        b"always=1" => true,
        _ => return None,
    };
    match said {
        b"allow" if !nonce.is_empty() && their_nonce == nonce.as_bytes() => {
            Some(Reply::Allow { always })
        }
        b"deny" => Some(Reply::Deny),
        _ => None,
    }
}

/// A 16-digit lower-case hex nonce (the prompt's and the password file's).
pub fn valid_nonce(nonce: &[u8]) -> bool {
    nonce.len() == 16 && nonce.iter().all(|c| matches!(c, b'0'..=b'9' | b'a'..=b'f'))
}

/// The password in the text of Nano's file: its first line, without a CR at its end. None when it is empty, or the file
/// held a NUL.
pub fn password_line(text: &[u8]) -> Option<&[u8]> {
    let line = first_line(text);
    let line = line.strip_suffix(b"\r").unwrap_or(line);
    (!line.is_empty() && !text.contains(&0)).then_some(line)
}

/// Overwrites what a password was in.
fn wipe(text: &mut [u8]) {
    text.fill(0);
    std::hint::black_box(text);
}

// ---- The joined network ---------------------------------------------------------------------------------------------

/// A Wi-Fi network that the device has joined.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Network {
    /// As the user knows it
    pub ssid: Vec<u8>,
    /// Never empty
    pub bssid: Vec<u8>,
}

/// STATUS writes a network's name escaped (wpa_supplicant's printf_encode): \" and \\, and \xNN for each byte of a
/// letter that is not ASCII. Those are undone; an escaped control character stays as written, so none reaches the
/// question or the log.
fn network_name(escaped: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(escaped.len());
    let mut rest = escaped;
    while let [first, ..] = rest {
        let (byte, used) = undo_escape(rest).unwrap_or((*first, 1));
        out.push(byte);
        rest = &rest[used..];
    }
    out
}

/// The byte that an escape at the start of a text stands for, and the escape's length.
fn undo_escape(text: &[u8]) -> Option<(u8, usize)> {
    let digit = |c: &u8| u8::try_from(char::from(*c).to_digit(16)?).ok();
    match text {
        [b'\\', c @ (b'\\' | b'"'), ..] => Some((*c, 2)),
        [b'\\', b'x', high, low, ..] => {
            let (high, low) = (digit(high)?, digit(low)?);
            (high >= 8).then_some((high << 4 | low, 4))
        }
        _ => None,
    }
}

/// The joined network in wpa_supplicant's STATUS reply; None unless it says wpa_state=COMPLETED.
pub fn parse_wpa_status(reply: &[u8]) -> Option<Network> {
    let mut network = Network::default();
    let mut completed = false;
    for line in lines(reply) {
        if let Some(ssid) = line.strip_prefix(b"ssid=") {
            network.ssid = network_name(ssid);
        } else if let Some(bssid) = line.strip_prefix(b"bssid=") {
            network.bssid = bssid.to_vec();
        } else if line == b"wpa_state=COMPLETED" {
            completed = true;
        }
    }
    Some(network).filter(|network| completed && !network.bssid.is_empty())
}

/// A socket to D30net's wpa_supplicant (/run/wpa_supplicant/<iface>): a non-blocking datagram socket bound to an
/// abstract name the kernel picks (nothing made in /tmp or the root).
fn connect_to_wpa(ctx: &Context) -> io::Result<UnixDatagram> {
    let dir = ctx.path("/run/wpa_supplicant");
    let names = fs::read_dir(thimsy_base::path(&dir))?.map_while(Result::ok);
    let names: Vec<_> = names
        .map(|entry| entry.file_name())
        .filter(|name| !name.as_bytes().starts_with(b"."))
        .collect();
    let wlan0 = names.iter().find(|name| *name == "wlan0");
    let interface = wlan0.or(names.first()).ok_or(io::ErrorKind::NotFound)?;
    // An address without any name, which a socket that was never bound has, asks for such an abstract name.
    let anyone = UnixDatagram::unbound()?.local_addr()?;
    let socket = UnixDatagram::bind_addr(&anyone)?;
    socket.set_nonblocking(true)?;
    let path = [&dir, b"/".as_slice(), interface.as_bytes()].concat();
    socket.connect(thimsy_base::path(&path))?;
    Ok(socket)
}

/// Its answers come through [`Module::on_fd_ready`].
struct Wpa {
    socket: UnixDatagram,
    /// STATUS was sent, and no answer has come.
    pending: bool,
}

// ---- The module -----------------------------------------------------------------------------------------------------

/// A question about a network, on screen until it is answered or taken down.
struct Question {
    network: Network,
    nonce: String,
}

/// D50ssh's two actions.
#[derive(Clone, Copy)]
enum Ssh {
    Start,
    Stop,
}

impl Ssh {
    fn name(self) -> &'static str {
        match self {
            Self::Start => "start",
            Self::Stop => "stop",
        }
    }
}

#[derive(Default)]
struct Debug {
    hooks: Hooks,
    dev_image: bool,

    want_ssh: bool,
    /// What D50ssh did last; None until its first action ends, so the first look always acts
    ssh_runs: Option<bool>,
    /// An action of D50ssh's runs now.
    acting: bool,
    start_failed: bool,

    /// Wireless Debugging is on and polled (not the dev default).
    wifi_on: bool,
    wpa: Option<Wpa>,
    /// The last look found a network.
    joined: bool,
    /// Looks in a row that found none, while one is asked about or allowed
    away_looks: u32,
    asked: Option<Question>,
    /// The BSSID of the network whose peers may come in
    allowed: Option<Vec<u8>>,
    /// The last question's id; 0 before the first
    prompt_id: i64,

    /// Who asked for the password that is being set
    password_for: Option<Request>,
}

/// The number of a question's one show is always 1.
fn shown_as(id: i64) -> String {
    format!("{id}.1")
}

/// A regular file's text, read without following a link; empty when there is none such.
fn read_no_follow(path: &[u8], max: u64) -> Vec<u8> {
    read_regular(path, max).unwrap_or_default()
}

fn publish_credential(ctx: &Context) -> bool {
    let hash = read_no_follow(&ctx.path(HASH_FILE), 4096);
    let home = ctx.path(HOME_ROOT);
    let at = |name: &str| [&home, name.as_bytes()].concat();
    let is_link = |path: Vec<u8>| {
        let about = fs::symlink_metadata(thimsy_base::path(&path));
        about.is_ok_and(|about| about.is_symlink())
    };
    let linked = ["", "/root", "/root/.ssh"].map(at).into_iter().any(is_link);
    let keys = if linked {
        Vec::new()
    } else {
        read_no_follow(&at("/root/.ssh/authorized_keys"), MIB)
    };
    let own = credential_set(&hash, &keys);
    let password = password_own(&hash);
    ctx.set(CREDENTIAL_KEY, if own { "1" } else { "0" });
    ctx.set(PASSWORD_KEY, if password { "1" } else { "0" });
    own
}

/// Nano's password, from its file in its own folder: a regular file of Nano's (or this process's), of one name, at most
/// [`MAX_PASSWORD_FILE`] bytes, opened without following a link or waiting on a FIFO. The name goes whatever it was.
fn take_password_file(ctx: &Context, nonce: &str) -> Result<Vec<u8>, String> {
    let folder = OpenOptions::new()
        .read(true)
        .custom_flags(O_DIRECTORY | O_NOFOLLOW)
        .open(thimsy_base::path(&ctx.path(NANO_DIR)))
        .map_err(|e| format!("cannot open {NANO_DIR}: {}", strerror(code(&e))))?;
    let none = |_| "no password file".to_owned();
    let name = c_string(format!("{PASSWORD_FILE_PREFIX}{nonce}").as_bytes()).map_err(none)?;
    let opened = open_in(&folder, &name, O_NOFOLLOW | O_NONBLOCK, 0);
    let about = opened.as_ref().ok().and_then(|file| file.metadata().ok());
    let _ = remove_in(&folder, &name, false); // a link or a FIFO left under the name goes too
    let file = opened.map_err(none)?;
    let nanos = about.is_some_and(|about| {
        about.is_file()
            && (about.uid() == users::UID_NANO || about.uid() == effective_ids().0)
            && about.nlink() == 1
            && about.len() <= MAX_PASSWORD_FILE as u64
    });
    if !nanos {
        return Err("the password file is not one Nano made".into());
    }
    // Room for all of it from the start, so that no copy is left behind as it grows
    let mut text = Vec::with_capacity(MAX_PASSWORD_FILE + 1);
    let _ = file.take(MAX_PASSWORD_FILE as u64 + 1).read_to_end(&mut text);
    if text.len() > MAX_PASSWORD_FILE {
        wipe(&mut text);
        return Err("the password file is too long".into());
    }
    Ok(text)
}

/// 16 hex digits of the kernel's; empty when it has none.
fn random_nonce() -> String {
    let mut raw = [0; 8];
    let read = File::open("/dev/urandom").and_then(|mut file| file.read_exact(&mut raw));
    let mut out = String::new();
    if read.is_ok() {
        for byte in raw {
            let _ = write!(out, "{byte:02x}");
        }
    }
    out
}

impl Debug {
    // ---- The password ----

    /// debug:set-password:<nonce>: the line goes to thimsy-ssh-passwd --stdin on a pipe, as root (Nano runs as nano and
    /// cannot write root's hash or bind the shadow). Answered when it ends.
    fn set_password(&mut self, ctx: &Context, request: &Request, nonce: &[u8]) -> Answer {
        let Some(nonce) = str::from_utf8(nonce)
            .ok()
            .filter(|n| valid_nonce(n.as_bytes()))
        else {
            return refuse("bad nonce");
        };
        if self.password_for.is_some() {
            return refuse("a password is being set");
        }
        let mut text = match take_password_file(ctx, nonce) {
            Ok(text) => text,
            Err(why) => {
                ctx.log(format!("set-password: {why}"));
                return refuse(why);
            }
        };
        let mut line = Vec::with_capacity(MAX_PASSWORD_FILE + 1);
        line.extend(password_line(&text).unwrap_or_default());
        wipe(&mut text);
        if line.is_empty() {
            return refuse("empty password");
        }
        line.push(b'\n');
        // At most 257 bytes: the pipe takes them whole before the child starts.
        let whole = |mut end: io::PipeWriter| end.write(&line).is_ok_and(|n| n == line.len());
        let piped = io::pipe().map(|(input, end)| (input, whole(end)));
        wipe(&mut line);
        let input = match piped {
            Ok((input, true)) => input,
            Ok((_, false)) => return refuse("pipe write"),
            Err(e) => return refuse(format!("pipe: {}", strerror(code(&e)))),
        };
        let mut spec = SpawnSpec::new([ctx.tool(SSH_PASSWD), b"--stdin".to_vec()]);
        spec.log_file = ctx.path(DEFERRED_LOG);
        spec.pre_exec = Some(Rc::new(move || {
            as_standard_input(input.as_fd()).map_err(|e| format!("dup2: {}", strerror(code(&e))))
        }));
        let started = ctx.spawn_then::<Self>(spec, |module, ctx, _, status| {
            module.password_done(ctx, exit_code(status));
        });
        if started.is_none() {
            return refuse("cannot run thimsy-ssh-passwd");
        }
        self.password_for = Some(request.clone());
        ctx.log("setting root's SSH password (thimsy-ssh-passwd)");
        None
    }

    fn password_done(&mut self, ctx: &Context, code: i32) {
        let request = self.password_for.take();
        // thimsy-ssh-passwd puts the hash into a running SSH itself (D50ssh password).
        publish_credential(ctx);
        let answer = match code {
            0 => {
                ctx.log("root's SSH password set");
                "ok".into()
            }
            PUBLIC_STATUS => {
                ctx.log("root's SSH password not set: the published default is refused");
                PUBLIC_ANSWER.into()
            }
            _ => {
                let why = format!("thimsy-ssh-passwd exited {code}");
                ctx.log(&why);
                format!("error:{why}")
            }
        };
        if let Some(request) = request {
            ctx.answer(&request, &answer);
        }
        self.evaluate(ctx);
    }

    // ---- The switches ----

    fn evaluate(&mut self, ctx: &Context) {
        let own_credential = publish_credential(ctx);
        let switch = ctx.value(SSH_ENABLED_KEY);
        // Dev images keep D50ssh's default (OA-3): an unset switch is on, on any LAN, asked nothing.
        let dev_default = self.dev_image && switch.is_empty();
        let wifi = switch == b"1" || dev_default;
        let usb = ctx.is_on(USB_DEBUG_KEY);
        // The credential rule's backstop: Nano refuses the toggle, but a key set any other way must not start SSH on
        // the public default password. Dev images keep their public default.
        if (usb || wifi) && !own_credential && !self.dev_image {
            ctx.log("debugging on with no password or key of the user's own: refusing");
            self.turn_wifi_off(ctx);
            self.want_ssh(ctx, false);
            if usb {
                ctx.set(USB_DEBUG_KEY, "0");
            }
            if switch == b"1" {
                ctx.set(SSH_ENABLED_KEY, "0");
            }
            return;
        }
        if !wifi {
            self.turn_wifi_off(ctx);
        } else if dev_default {
            self.stop_looking(ctx);
            ctx.set(TRUSTED_NOW_KEY, "1");
        } else {
            self.admit(ctx);
            if !self.wifi_on {
                self.wifi_on = true;
                self.look(ctx); // read the network now, then every WIFI_POLL
            }
        }
        self.want_ssh(ctx, usb || wifi);
    }

    /// Nothing is polled, nothing asked.
    fn stop_looking(&mut self, ctx: &Context) {
        self.cancel_question(ctx);
        self.close_wpa(ctx);
        ctx.cancel_timer(TIMER_WIFI);
        self.wifi_on = false;
        self.joined = false;
    }

    /// Wireless Debugging is off: no Wi-Fi peer is admitted either.
    fn turn_wifi_off(&mut self, ctx: &Context) {
        self.stop_looking(ctx);
        self.away_looks = 0;
        self.allowed = None;
        ctx.set(TRUSTED_NOW_KEY, "0");
    }

    /// Wi-Fi peers come in only while the last look found the network that is allowed.
    fn admit(&self, ctx: &Context) {
        let open = self.joined && self.allowed.is_some();
        ctx.set(TRUSTED_NOW_KEY, if open { "1" } else { "0" });
    }

    // ---- D50ssh, one action at a time ----

    fn want_ssh(&mut self, ctx: &Context, want: bool) {
        self.want_ssh = want;
        if !want {
            self.start_failed = false;
        }
        self.run_ssh_action(ctx);
    }

    fn run_ssh_action(&mut self, ctx: &Context) {
        if self.acting {
            return; // its end runs this again with the latest wanted state
        }
        if self.ssh_runs == Some(self.want_ssh) {
            return;
        }
        if self.want_ssh && self.start_failed {
            return; // until a switch changes
        }
        let action = if self.want_ssh { Ssh::Start } else { Ssh::Stop };
        let mut spec = SpawnSpec::new([ctx.tool(D50SSH), action.name().into()]);
        spec.log_file = ctx.path(DEFERRED_LOG);
        let started = ctx.spawn_then::<Self>(spec, move |module, ctx, _, status| {
            module.ssh_done(ctx, action, exit_code(status));
        });
        self.acting = started.is_some();
        if !self.acting {
            ctx.log(format!("cannot run D50ssh {}", action.name()));
            self.start_failed |= self.want_ssh;
        }
    }

    fn ssh_done(&mut self, ctx: &Context, action: Ssh, code: i32) {
        self.acting = false;
        match action {
            Ssh::Start => {
                self.ssh_runs = Some(code == 0);
                if code != 0 {
                    ctx.log(format!("D50ssh start exited {code}: SSH is off"));
                    self.start_failed = true;
                }
            }
            Ssh::Stop => {
                self.ssh_runs = Some(false);
                if code != 0 {
                    ctx.log(format!("D50ssh stop exited {code}"));
                }
            }
        }
        self.run_ssh_action(ctx);
    }

    // ---- The joined network ----

    fn look(&mut self, ctx: &Context) {
        if !self.wifi_on {
            return;
        }
        ctx.set_timer_in(TIMER_WIFI, WIFI_POLL);
        if let Some(network) = &self.hooks.network {
            let network = network();
            self.found(ctx, network);
            return;
        }
        // In a whole period: wpa_supplicant is gone or stuck.
        let unanswered = self.wpa.as_ref().is_some_and(|wpa| wpa.pending);
        if unanswered {
            self.close_wpa(ctx);
        }
        let sent = self.ask_status(ctx);
        if unanswered || !sent {
            self.found(ctx, None);
        }
    }

    /// STATUS to wpa_supplicant. False when it cannot be asked.
    fn ask_status(&mut self, ctx: &Context) -> bool {
        if self.wpa.is_none() {
            let Ok(socket) = connect_to_wpa(ctx) else {
                return false;
            };
            if !ctx.watch_fd(socket.as_raw_fd(), FD_WPA, false) {
                return false;
            }
            self.wpa = Some(Wpa {
                socket,
                pending: false,
            });
        }
        let Some(wpa) = &mut self.wpa else {
            return false;
        };
        let sent = wpa.socket.send(b"STATUS").is_ok_and(|n| n == 6);
        wpa.pending = sent;
        if !sent {
            self.close_wpa(ctx);
        }
        sent
    }

    fn close_wpa(&mut self, ctx: &Context) {
        if let Some(wpa) = self.wpa.take() {
            ctx.unwatch_fd(wpa.socket.as_raw_fd());
        }
    }

    /// The joined network; None also when wpa_supplicant did not say. Leaving the network turns Wireless Debugging off,
    /// as Android does; a network not trusted is asked about once. Wi-Fi is also away for a moment in a roam and for
    /// several seconds after every sleep (D30net stops it), so only [`LEFT_LOOKS`] looks in a row without a network are
    /// a leaving. Nobody is admitted from the first of them on.
    fn found(&mut self, ctx: &Context, network: Option<Network>) {
        if !self.wifi_on {
            return;
        }
        let Some(network) = network else {
            if self.asked.is_none() && self.allowed.is_none() {
                return;
            }
            self.joined = false;
            self.admit(ctx);
            self.away_looks += 1;
            if self.away_looks < LEFT_LOOKS {
                return;
            }
            ctx.log("left the Wi-Fi network: Wireless Debugging off");
            self.turn_wifi_off(ctx);
            ctx.set(SSH_ENABLED_KEY, "0");
            return;
        };
        let back = !std::mem::replace(&mut self.joined, true);
        self.away_looks = 0;
        if self.allowed.as_ref() == Some(&network.bssid) {
            if back {
                self.admit(ctx);
            }
            return;
        }
        // Another network: what was allowed there is not here.
        if self.allowed.take().is_some() {
            ctx.set(TRUSTED_NOW_KEY, "0");
        }
        let trusted = read_no_follow(&ctx.path(TRUSTED_FILE), MIB);
        if trusted_contains(&trusted, &network.bssid) {
            self.cancel_question(ctx);
            self.allowed = Some(network.bssid);
            self.admit(ctx);
            return;
        }
        let asked = self.asked.as_ref();
        if asked.is_none_or(|question| question.network.bssid != network.bssid) {
            self.ask(ctx, network);
        }
    }

    // ---- The question ----

    fn ask(&mut self, ctx: &Context, network: Network) {
        self.cancel_question(ctx);
        // A fresh random nonce per question: an allow reply must carry it.
        let nonce = self.hooks.nonce.as_ref().map_or_else(random_nonce, |f| f());
        if !valid_nonce(nonce.as_bytes()) {
            ctx.log("cannot ask about the Wi-Fi network: no random nonce");
            return;
        }
        if self.prompt_id == 0 {
            self.prompt_id = ctx.now() / 1000;
        }
        self.prompt_id += 1;
        let dir = ctx.path(PROMPT_DIR);
        let options = WriteOptions {
            durable: false,
            ..WriteOptions::default()
        };
        let request = prompt_request_json(self.prompt_id, &nonce, &network);
        if let Err(why) = write_in(&dir, 0o755, b"current.json", &request, &options) {
            ctx.log(format!("cannot ask about the Wi-Fi network: {why}"));
            return;
        }
        ctx.set(REQUEST_KEY, shown_as(self.prompt_id));
        let (ssid, bssid) = (show(&network.ssid), show(&network.bssid));
        ctx.log(format!("asking about Wireless Debugging on {ssid} ({bssid})"));
        self.asked = Some(Question { network, nonce });
    }

    /// The question no longer matters (answered, Wireless Debugging off, the network left or changed): NanoPrompt's
    /// "<id>.<seq>|cancel" takes it down, as system_server cancels a superseded prompt.
    fn cancel_question(&mut self, ctx: &Context) {
        if self.asked.take().is_some() {
            let shown = shown_as(self.prompt_id);
            ctx.set(REQUEST_KEY, format!("{shown}|cancel"));
        }
    }

    fn hear_reply(&mut self, ctx: &Context) {
        let Some(question) = &self.asked else {
            return;
        };
        let value = ctx.value(REPLY_KEY);
        let shown = shown_as(self.prompt_id);
        let Some(reply) = parse_prompt_reply(&value, &shown, &question.nonce) else {
            return;
        };
        let bssid = question.network.bssid.clone();
        let name = show(&bssid);
        // Withdrawn once answered, as system_server does: the next Nano to take the pop-ups over (the overlay of a game
        // started later) reads the request that stands and would ask it again.
        self.cancel_question(ctx);
        match reply {
            Reply::Allow { always } => {
                if always {
                    trust(ctx, &bssid);
                }
                self.allowed = Some(bssid.clone());
                self.admit(ctx); // not yet when the network is away just now
                let always = if always { " (always)" } else { "" };
                ctx.log(format!("Wireless Debugging allowed on {name}{always}"));
            }
            Reply::Deny => {
                ctx.log(format!(
                    "Wireless Debugging denied on {name}: turning it off"
                ));
                self.turn_wifi_off(ctx);
                ctx.set(SSH_ENABLED_KEY, "0");
            }
        }
    }
}

/// Writes a file into a folder, which is made with this mode when it is missing (no reason is told when that fails).
fn write_in(
    dir: &[u8],
    dir_mode: u32,
    name: &[u8],
    text: &[u8],
    options: &WriteOptions,
) -> Result<(), String> {
    make_dirs(dir, dir_mode).map_err(|_| String::new())?;
    atomic_file::write(&[dir, b"/", name].concat(), text, options).map_err(|why| why.to_string())
}

/// "Always allow on this network": the BSSID joins the trusted file.
fn trust(ctx: &Context, bssid: &[u8]) {
    let list = read_no_follow(&ctx.path(TRUSTED_FILE), MIB);
    let options = WriteOptions {
        mode: 0o600,
        ..WriteOptions::default()
    };
    let (dir, name) = TRUSTED_FILE.rsplit_once('/').unwrap_or_default();
    let (dir, list) = (ctx.path(dir), trusted_add(&list, bssid));
    if let Err(why) = write_in(&dir, 0o700, name.as_bytes(), &list, &options) {
        ctx.log(format!("cannot keep the trusted network {}: {why}", show(bssid)));
    }
}

/// Whether build.props says that this is a dev image. As D50ssh's thimsy_build_prop: the last ro.thimsy.build.type line
/// wins.
fn is_dev_image(props: &[u8]) -> bool {
    let kind = |line| {
        let value = trimmed(line).strip_prefix(b"ro.thimsy.build.type")?;
        value.strip_prefix(b"=")
    };
    lines(props).filter_map(kind).last() == Some(b"dev")
}

impl Module for Debug {
    fn name(&self) -> &'static str {
        "Debug"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb("debug:")
            .watch(USB_DEBUG_KEY)
            .watch(SSH_ENABLED_KEY)
            .watch(REPLY_KEY)
            .sleep_step(SleepPhase::PreSuspend, rank::WIFI, "wifi");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let props = atomic_file::read(&ctx.path("/usr/share/thimsy/build.props"));
        self.dev_image = is_dev_image(&props.unwrap_or_default());
        self.evaluate(ctx);
        true
    }

    /// SSH is a system service (D50ssh at boot follows the same switches), so it outlives a session that stops or
    /// restarts: a debug shell is most useful exactly then. Only what the session decides goes: the open question, and
    /// Wi-Fi's admission (fails closed until a session asks).
    fn stop(&mut self, ctx: &Context) {
        self.cancel_question(ctx);
        self.close_wpa(ctx);
        ctx.cancel_timer(TIMER_WIFI);
        ctx.set(TRUSTED_NOW_KEY, "0");
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        if request.arg == b"password-set" {
            return if publish_credential(ctx) {
                ok()
            } else {
                refuse("no")
            };
        }
        match request.arg.strip_prefix(b"set-password:") {
            Some(nonce) => self.set_password(ctx, request, nonce),
            None => refuse(format!("unknown request debug:{}", show(&request.arg))),
        }
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, _value: &[u8]) {
        if key == REPLY_KEY {
            self.hear_reply(ctx);
            return;
        }
        self.start_failed = false; // a switch changed: a start that failed may be tried again
        self.evaluate(ctx);
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        self.look(ctx);
    }

    fn on_fd_ready(&mut self, ctx: &Context, fd: RawFd, _id: i32) {
        let mut buffer = [0; 4095];
        // Gone when a network that was found turned Wireless Debugging off.
        while let Some(wpa) = self.wpa.as_mut().filter(|w| w.socket.as_raw_fd() == fd) {
            let answer = match wpa.socket.recv(&mut buffer) {
                Err(e) if e.kind() == io::ErrorKind::WouldBlock => return,
                Ok(n) if n > 0 => &buffer[..n],
                _ => {
                    // wpa_supplicant went away: the next look says whether for long.
                    self.close_wpa(ctx);
                    return;
                }
            };
            // An event line (nothing attached: none expected), or a late answer to a query already given up on
            if answer[0] == b'<' || !std::mem::take(&mut wpa.pending) {
                continue;
            }
            self.found(ctx, parse_wpa_status(answer));
        }
    }

    /// Wi-Fi stops for a sleep, and the device may wake on another network: nobody comes in over Wi-Fi until a look has
    /// found the allowed one again. That it is away now is no leaving, so the looks that missed it are counted anew
    /// after each sleep.
    fn on_sleep_step(&mut self, ctx: &Context, _phase: SleepPhase, _id: &str) {
        if !self.wifi_on {
            return;
        }
        self.close_wpa(ctx);
        self.joined = false;
        self.away_looks = 0;
        self.admit(ctx);
    }
}
