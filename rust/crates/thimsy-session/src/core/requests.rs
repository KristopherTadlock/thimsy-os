// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Requests from Nano (IMPLEMENTATION F.1). Nano writes the config-store key sys.thimsy.session.request; the session
//! answers in sys.thimsy.session.done. The format (linux/docs/session.md is the contract):
//!
//! ```text
//!   request  [<seq>:]<verb>[:<arg>]     e.g. "17:eject:9602-C755", "sleep"
//!   done     <seq>:ok | <seq>:error:<why>   (the verb instead of <seq> when none was given)
//!   taken    <seq>, the last request read; 0 when that one had no number
//! ```
//!
//! The key may hold several requests, one a line, oldest first: Nano keeps those the session has not read yet (by
//! sys.thimsy.session.taken) in front of its next one ([`new_requests`]). padd asks in a key of its own,
//! sys.thimsy.padd.request, in the same lines, and gets no answer (thimsy/padd_protocol.h).
//!
//! `<seq>` is a decimal number that Nano increments per request. A request is acted on at every write of the key (the
//! session watches the file, not the value), except that a numbered request that repeats the last one handled is
//! ignored while the key has held nothing else ([`RequestFilter`]).
//!
//! Verbs: sleep, poweroff, reboot, quit-game, eject:<volume id>, scrape, restart-nano, brightness:<0-100>,
//! volume:<0-100>, take-ownership:<volume id> (OA-29: the user agreed that a read-only ext4 drive's top folder becomes
//! nano's), keep-read-only:<volume id> (the user declined: the drive stays read-only, and Nano is not asked again for
//! it).
//!
//! sys.powerctl, which Nano writes on Android ("shutdown[,reason]", "reboot[,reason]"), is read too: it becomes
//! poweroff or reboot.
//!
//! Session modules (core/module.rs) add verbs without a change to this table: each claims a prefix in a [`VerbTable`],
//! and a request that the built-in table refuses goes to the module whose prefix matches it ([`Verb::Module`]).
//! Built-ins always win, so a module cannot take over "sleep" or "eject".

use thimsy_base::show;

use super::bytes::trimmed;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Verb {
    #[default]
    Sleep,
    PowerOff,
    Reboot,
    QuitGame,
    Eject,
    Scrape,
    RestartNano,
    Brightness,
    TakeOwnership,
    KeepReadOnly,
    Volume,
    /// A verb that a session module claimed ([`Request::name`], [`Request::module`])
    Module,
}

struct BuiltIn {
    name: &'static str,
    verb: Verb,
    needs_arg: bool,
}

const fn built_in(name: &'static str, verb: Verb, needs_arg: bool) -> BuiltIn {
    BuiltIn {
        name,
        verb,
        needs_arg,
    }
}

const VERBS: [BuiltIn; 11] = [
    built_in("sleep", Verb::Sleep, false),
    built_in("poweroff", Verb::PowerOff, false),
    built_in("reboot", Verb::Reboot, false),
    built_in("quit-game", Verb::QuitGame, false),
    built_in("eject", Verb::Eject, true),
    built_in("scrape", Verb::Scrape, false),
    built_in("restart-nano", Verb::RestartNano, false),
    built_in("brightness", Verb::Brightness, true),
    built_in("take-ownership", Verb::TakeOwnership, true),
    built_in("keep-read-only", Verb::KeepReadOnly, true),
    built_in("volume", Verb::Volume, true),
];

impl Verb {
    /// "module" for [`Verb::Module`]: [`Request::name`] has the module's own.
    pub fn name(self) -> &'static str {
        VERBS
            .iter()
            .find(|b| b.verb == self)
            .map_or("module", |b| b.name)
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Request {
    /// Empty when the request had none
    pub seq: String,
    pub verb: Verb,
    pub arg: Vec<u8>,
    /// [`Verb::Module`] only: the prefix the module claimed, such as "perf:". `arg` is the text after it, and after its
    /// ':' when the prefix has none.
    pub name: String,
    /// [`Verb::Module`] only: the owner's number in the [`VerbTable`]
    pub module: Option<usize>,
    /// Nobody waits on it: sys.powerctl, padd's, or one that a module made (`Context::request`). The session writes
    /// sys.thimsy.session.done for the others only.
    pub unanswered: bool,
}

fn all_digits(s: &[u8]) -> bool {
    !s.is_empty() && s.len() <= 18 && s.iter().all(u8::is_ascii_digit)
}

/// The text before and after the first ':'.
fn at_colon(s: &[u8]) -> (&[u8], Option<&[u8]>) {
    match s.iter().position(|c| *c == b':') {
        Some(at) => (&s[..at], Some(&s[at + 1..])),
        None => (s, None),
    }
}

fn printable(s: &[u8], space_ok: bool) -> bool {
    s.iter()
        .all(|c| (0x21..=0x7e).contains(c) || (*c == b' ' && space_ok))
}

fn find_built_in(word: &[u8]) -> Option<&'static BuiltIn> {
    VERBS.iter().find(|b| b.name.as_bytes() == word)
}

/// The verbs modules claim. A prefix is printable ASCII without spaces. It matches a request body (the text after
/// "<seq>:") that equals it, or that starts with it when it ends in ':', or that starts with it followed by ':'. So
/// "perf:" matches "perf:max", "launch" matches "launch" and "launch:x", and "reboot:safe" matches "reboot:safe" but
/// not "reboot:safely". The longest matching prefix wins.
#[derive(Clone, Debug, Default)]
pub struct VerbTable {
    entries: Vec<(String, usize)>,
}

impl VerbTable {
    /// Refuses, with why, an empty or malformed prefix (a space or control byte, a leading ':', a first word of digits
    /// only, which would read as a `<seq>`), one already claimed, or one that a built-in verb takes first: a built-in's
    /// bare name ("sleep"), or anything that starts with the name of a built-in that takes an argument ("eject:x").
    /// "reboot:safe" and "reboot:" are allowed: the built-in reboot takes no argument, so it refuses those bodies.
    pub fn add(&mut self, prefix: &str, owner: usize) -> Result<(), String> {
        let bytes = prefix.as_bytes();
        if bytes.is_empty() {
            return Err("empty verb".into());
        }
        if !printable(bytes, false) {
            return Err(format!("verb '{prefix}' has a space or a control byte"));
        }
        if bytes[0] == b':' {
            return Err(format!("verb '{prefix}' starts with ':'"));
        }
        let (word, _) = at_colon(bytes);
        if all_digits(word) {
            return Err(format!("verb '{prefix}' would read as a sequence number"));
        }
        if let Some(b) = find_built_in(word) {
            if b.needs_arg {
                return Err(format!(
                    "verb '{prefix}' belongs to the built-in {}",
                    b.name
                ));
            }
            if word.len() == bytes.len() {
                return Err(format!("verb '{prefix}' is a built-in"));
            }
        }
        if self.entries.iter().any(|(p, _)| p == prefix) {
            return Err(format!("verb '{prefix}' is claimed already"));
        }
        self.entries.push((prefix.into(), owner));
        Ok(())
    }

    /// The longest prefix that matches `body`: its owner, itself and the rest. A prefix that ends in ':' or '-' matches
    /// any body that starts with it ("perf:fixed-" takes "perf:fixed-on"); any other the same word, or the word and ':'
    /// with the argument after it ("launch" takes "launch:now", never "launcher").
    pub fn find<'a>(&self, body: &'a [u8]) -> Option<(usize, &str, &'a [u8])> {
        let open = |prefix: &str| prefix.ends_with([':', '-']);
        let mut best: Option<(usize, &str, &[u8])> = None;
        for (prefix, owner) in &self.entries {
            let Some(rest) = body.strip_prefix(prefix.as_bytes()) else {
                continue;
            };
            let fits = rest.is_empty() || open(prefix) || rest[0] == b':';
            if fits && best.is_none_or(|(_, b, _)| prefix.len() > b.len()) {
                best = Some((*owner, prefix, rest));
            }
        }
        best.map(|(owner, prefix, rest)| {
            let rest = match rest {
                [b':', arg @ ..] if !open(prefix) => arg,
                _ => rest,
            };
            (owner, prefix, rest)
        })
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    pub fn prefixes(&self) -> Vec<&str> {
        self.entries.iter().map(|(p, _)| p.as_str()).collect()
    }
}

/// The built-in table alone.
fn parse_built_in(s: &[u8], r: &mut Request) -> Result<(), String> {
    let (word, arg) = at_colon(s);
    let found = find_built_in(word).ok_or_else(|| format!("unknown request '{}'", show(word)))?;
    if found.needs_arg && arg.is_none_or(<[u8]>::is_empty) {
        return Err(format!("{} needs an argument", found.name));
    }
    if !found.needs_arg && arg.is_some() {
        return Err(format!("{} takes no argument", found.name));
    }
    let arg = arg.unwrap_or_default();
    let percent = all_digits(arg)
        && arg.len() <= 3
        && arg.iter().fold(0, |n, c| n * 10 + i32::from(c - b'0')) <= 100;
    match found.verb {
        Verb::Brightness if !percent => return Err("brightness must be 0 to 100".into()),
        Verb::Volume if !percent => return Err("volume must be 0 to 100".into()),
        Verb::Eject | Verb::TakeOwnership | Verb::KeepReadOnly
            if !arg.iter().all(|c| c.is_ascii_alphanumeric() || *c == b'-') =>
        {
            return Err("bad volume id".into());
        }
        _ => {}
    }
    r.verb = found.verb;
    r.arg = arg.to_vec();
    Ok(())
}

/// Reads a request's value. An error for an unknown verb, a missing or unexpected argument, or a bad brightness. With
/// `modules` given, a body that the built-in table refuses is a [`Verb::Module`] request when a module's prefix matches
/// it (printable ASCII only; else the error is the built-in's).
pub fn parse_request(value: &[u8], modules: Option<&VerbTable>) -> Result<Request, String> {
    let mut body = trimmed(value);
    let mut r = Request::default();
    if let (seq, Some(rest)) = at_colon(body)
        && all_digits(seq)
    {
        r.seq = show(seq).into_owned();
        body = rest;
    }
    let Err(why) = parse_built_in(body, &mut r) else {
        return Ok(r);
    };
    if !body.is_empty()
        && printable(body, true)
        && let Some((owner, name, arg)) = modules.and_then(|m| m.find(body))
    {
        r.verb = Verb::Module;
        r.name = name.into();
        r.arg = arg.to_vec();
        r.module = Some(owner);
        return Ok(r);
    }
    Err(why)
}

/// sys.powerctl: "shutdown", "shutdown,<reason>", "reboot", "reboot,<reason>".
pub fn parse_powerctl(value: &[u8]) -> Option<Request> {
    let word = trimmed(value).split(|c| *c == b',').next()?;
    let verb = match word {
        b"shutdown" => Verb::PowerOff,
        b"reboot" => Verb::Reboot,
        _ => return None,
    };
    Some(Request {
        verb,
        ..Request::default()
    })
}

/// The sys.thimsy.session.done value for a request and its result ("ok" or "error:<why>"), cut to the store's 91-byte
/// limit. An unnumbered module request answers with its prefix, without a trailing ':' ("perf:ok").
pub fn done_value(r: &Request, result: &str) -> Vec<u8> {
    let head = if !r.seq.is_empty() {
        &r.seq
    } else if r.verb == Verb::Module {
        r.name.trim_end_matches(':')
    } else {
        r.verb.name()
    };
    let mut value = format!("{head}:{result}").into_bytes();
    value.truncate(thimsy_base::config::MAX_VALUE_LENGTH);
    value
}

fn number(digits: &[u8]) -> u64 {
    // At most 18 digits (all_digits).
    digits.iter().fold(0, |n, c| n * 10 + u64::from(c - b'0'))
}

/// The lines of the key's value to carry out, oldest first. `last` is the last line of the value read before: in a
/// value of several lines, those up to its number were carried out then, unless the numbers have begun again since. A
/// value of one line is given as it is, for [`RequestFilter`].
pub fn new_requests(value: &[u8], last: &[u8]) -> Vec<Vec<u8>> {
    let lines = value
        .split(|c| *c == b'\n')
        .filter(|line| !line.is_empty())
        .map(<[u8]>::to_vec);
    let mut lines: Vec<_> = lines.collect();
    let Some(newest) = lines.last().filter(|_| lines.len() > 1) else {
        return lines;
    };
    if newest == last {
        return Vec::new();
    }
    let read = number(&taken_value(last));
    if number(&taken_value(newest)) > read {
        lines.retain(|line| number(&taken_value(line)) > read);
    } // else begun again at 1
    lines
}

/// The last line of the key's value.
pub fn last_request(value: &[u8]) -> Vec<u8> {
    let s = trimmed(value);
    let line = s.rsplit(|c| *c == b'\n').next();
    line.unwrap_or_default().to_vec()
}

/// What sys.thimsy.session.taken says once the value is read.
pub fn taken_value(value: &[u8]) -> Vec<u8> {
    let line = last_request(value);
    match at_colon(&line) {
        (seq, Some(_)) if all_digits(seq) => seq.to_vec(),
        _ => b"0".to_vec(),
    }
}

/// Whether a `wake` waits in the key, not read yet: Nano woke while the session still put the device to sleep.
pub fn wake_waits(value: &[u8], last: &[u8]) -> bool {
    last_request(value) != last
        && new_requests(value, last)
            .iter()
            .any(|line| *line == [&taken_value(line)[..], b":wake"].concat())
}

/// Drops a numbered request that repeats the last one handled: the same number and the same verb and argument, which is
/// one write of the key seen twice. Nano numbers a request from the key's value as it finds it (ControlKeys.cpp
/// nextRequest: that number plus one, or 1 when the value has no number), so the remembered request counts only while
/// the key still holds it. Anything else in the key in between, an unnumbered request (one written by hand) or a value
/// that is no request, starts Nano's numbers again at 1, and that 1 is a new request even when the last one handled was
/// a 1 too.
#[derive(Default)]
pub struct RequestFilter {
    last: Option<Request>,
}

impl RequestFilter {
    pub fn accept(&mut self, r: &Request) -> bool {
        if r.seq.is_empty() {
            self.forget(); // the next numbered request starts again at 1
            return true;
        }
        // The body too: the same number with another verb is another request (the key held something in between that
        // this process never read).
        let same = |last: &Request| {
            (&last.seq, last.verb, &last.name, &last.arg) == (&r.seq, r.verb, &r.name, &r.arg)
        };
        if self.last.as_ref().is_some_and(same) {
            return false;
        }
        self.last = Some(r.clone());
        true
    }

    /// The key held something that is not a numbered request (a value that is none, or nothing): no request is
    /// remembered.
    pub fn forget(&mut self) {
        self.last = None;
    }
}

/// Whether the pid in sys.thimsy.game.pid may be signalled (OA-27; nonroot_nano_plan.md 4.2): the key's writer is Nano,
/// or the launcher for it, so a wrong pid must not reach a process of root's or of Nano's. The pid must be above 1, not
/// the session, padd or Nano, and its real uid (`pid_uid`) must be one of the users launched programs run as
/// (`game_uids`: game and app, ROOT-ORDERS-1; the test's own user under a test root). padd and Nano are 0 when they do
/// not run.
pub fn game_pid_allowed(
    pid: i32,
    pid_uid: u32,
    game_uids: &[u32],
    own: i32,
    padd: i32,
    nano: i32,
) -> bool {
    pid > 1 && ![own, padd, nano].contains(&pid) && game_uids.contains(&pid_uid)
}
