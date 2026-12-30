// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Debug (parity-14): D50ssh follows the two debugging switches, one action at a time; the credential rule refuses both
//! without the user's own password or key and is published for Nano (sys.thimsy.ssh.credential); a password Nano leaves
//! in its folder goes to thimsy-ssh-passwd; an untrusted Wi-Fi network gets one adb_wifi question in NanoPrompt's own
//! shape (Deny turns Wireless Debugging off, Always trusts the BSSID, a question that no longer matters is cancelled);
//! dev images keep D50ssh's default.

use std::cell::{Cell, RefCell};
use std::os::unix::fs::{PermissionsExt, symlink};
use std::os::unix::net::{SocketAddr, UnixDatagram};
use std::rc::Rc;

use crate::core::NEVER;
use crate::core::module::SleepPhase;
use crate::modules::debug::*;
use crate::testing::{Rig, text};

const NONCE: &str = "0123456789abcdef";
const USER_HASH: &str = "$6$usersalt$Q0mVtH0bd6gHq3HfY6U5O1";
const KEYS_FILE: &str = "/storage/.config/thimsy/home/root/.ssh/authorized_keys";
const REQUEST_FILE: &str = "/storage/.config/thimsy/data/system/nano_prompt/current.json";
const DEV_PROPS: &str = "ro.thimsy.build.type=dev\n";
const HOME: &str = "aa:bb:cc:dd:ee:ff";
const CAFE: &str = "11:22:33:44:55:66";
const WORK: &str = "22:33:44:55:66:77";

fn network(ssid: &str, bssid: &str) -> Network {
    Network {
        ssid: ssid.into(),
        bssid: bssid.into(),
    }
}

#[derive(Default)]
struct Wifi {
    network: RefCell<Option<Network>>,
    reads: Cell<u32>,
}

struct DebugRig {
    rig: Rig,
    wifi: Rc<Wifi>,
}

impl std::ops::Deref for DebugRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

impl DebugRig {
    /// Started, with these files.
    fn with(files: &[(&str, &str)], hooks: Hooks, wifi: Rc<Wifi>) -> Self {
        let rig = Rig::of(make_with(hooks), "{}");
        for (name, text) in files {
            rig.write(name, text);
        }
        rig.start();
        Self { rig, wifi }
    }

    /// The network is what the test says it is.
    fn files(files: &[(&str, &str)]) -> Self {
        let wifi = Rc::<Wifi>::default();
        let seen = Rc::clone(&wifi);
        let hooks = Hooks {
            network: Some(Box::new(move || {
                seen.reads.set(seen.reads.get() + 1);
                seen.network.borrow().clone()
            })),
            nonce: Some(Box::new(|| NONCE.into())),
        };
        Self::with(files, hooks, wifi)
    }

    /// With a password of the user's own.
    fn new() -> Self {
        Self::files(&[(HASH_FILE, USER_HASH)])
    }

    /// On the public default password, an image with this build.props.
    fn props(props: &str) -> Self {
        Self::files(&[("/usr/share/thimsy/build.props", props)])
    }

    fn join(&self, ssid: &str, bssid: &str) {
        *self.wifi.network.borrow_mut() = Some(network(ssid, bssid));
    }

    fn leave(&self) {
        *self.wifi.network.borrow_mut() = None;
    }

    /// On the network at home, Wireless Debugging just switched on.
    fn asked_at_home() -> Self {
        let r = Self::new();
        r.join("Home", HOME);
        r.set_key(SSH_ENABLED_KEY, "1");
        r
    }

    /// And allowed there, this once.
    fn allowed_at_home() -> Self {
        let r = Self::asked_at_home();
        r.reply(&r.shown(), NONCE, "allow", false);
        assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
        r
    }

    /// Of a request that was answered later
    fn last_answer(&self) -> String {
        self.answers.borrow().last().cloned().unwrap_or_default()
    }

    fn reply(&self, shown: &str, nonce: &str, said: &str, always: bool) {
        let always = u8::from(always);
        let reply = format!("{shown}|{nonce}|answer|10|{said}|20|always={always}");
        self.set_key(REPLY_KEY, &reply);
    }

    /// The D50ssh actions started so far ("start", "stop").
    fn ssh(&self) -> Vec<String> {
        let spawned = self.spawned();
        let argv = spawned.iter().map(|spec| spec.argv.iter().map(text));
        argv.filter_map(|argv| match &argv.collect::<Vec<_>>()[..] {
            [program, action] if program.contains("D50ssh") => Some(action.clone()),
            _ => None,
        })
        .collect()
    }

    /// The n-th child ends.
    #[track_caller]
    fn ended(&self, n: usize, code: i32) {
        assert!(self.finish(n, code));
    }

    /// The id.seq of the question shown now.
    fn shown(&self) -> String {
        self.value(REQUEST_KEY)
    }

    /// Looks at the joined network, one every WIFI_POLL.
    fn looks(&self, n: u32) {
        for _ in 0..n {
            self.advance(WIFI_POLL);
        }
    }

    fn sleep(&self) {
        self.sleep_steps(SleepPhase::PreSuspend);
    }

    /// The module wrote a persist key itself: the session's watch on the persist file tells the modules, as here.
    fn sync(&self) {
        self.host.persist_changed();
    }
}

fn password_file() -> String {
    format!("{NANO_DIR}/sshpw.{NONCE}")
}

fn set_password(number: u32) -> String {
    format!("{number}:debug:set-password:{NONCE}")
}

// ---- The rules ------------------------------------------------------------------------------------------------------

#[test]
fn credential_rule() {
    let own = |hash: &str, keys: &str| credential_set(hash.as_bytes(), keys.as_bytes());
    assert!(!own("", ""));
    assert!(!own(DEFAULT_HASH, ""));
    assert!(!own(&format!("{DEFAULT_HASH}\n"), ""));
    assert!(own(&format!("{USER_HASH}\n"), ""));
    assert!(own("", "ssh-ed25519 AAAA user@host\n"));
    assert!(!own("  \n", " \n"));
    // What D50ssh would lock (not a hash) is no password of the user's.
    assert!(!own("not a hash\n", ""));
    assert!(!own("$6$salt$abc:0:0\n", ""));
    // Comments alone are no key.
    assert!(!own("", "# my laptop\n\n  # another\n"));
    assert!(own("", "# my laptop\nssh-rsa AAAA x\n"));
}

/// Nano's Debugging Password row: a password alone, whatever keys there are.
#[test]
fn password_own_is_the_hash_alone() {
    assert!(!password_own(b""));
    assert!(!password_own(format!("{DEFAULT_HASH}\n").as_bytes()));
    assert!(!password_own(b"not a hash\n"));
    assert!(password_own(format!("{USER_HASH}\n").as_bytes()));
}

#[test]
fn valid_hash_is_d50sshs() {
    assert!(valid_hash(USER_HASH.as_bytes()));
    assert!(valid_hash(DEFAULT_HASH.as_bytes()));
    // The script's pattern asks for one more character after the second '$', whatever it is.
    assert!(valid_hash(b"$6$x$"));
    for bad in [
        "",
        "$6$",
        "plain$6$x$y",
        "$6$s a$h",
        "$6$s$h\n",
        "$A$s$h",
        "$6$s$h:",
    ] {
        assert!(!valid_hash(bad.as_bytes()), "{bad}");
    }
}

#[test]
fn trusted_list() {
    let add = |list: &str, bssid: &str| text(trusted_add(list.as_bytes(), bssid.as_bytes()));
    let has = |list: &str, bssid: &str| trusted_contains(list.as_bytes(), bssid.as_bytes());
    assert!(!has("", HOME));
    assert!(!has(HOME, ""));
    let list = add("", "AA:BB:CC:DD:EE:FF");
    assert_eq!(list, format!("{HOME}\n"));
    assert!(has(&list, HOME));
    assert_eq!(add(&list, HOME), list);
    let list = add(&list, CAFE);
    assert_eq!(list, format!("{HOME}\n{CAFE}\n"));
    assert!(has(&list, CAFE));
    assert!(has(" aa:bb:cc:dd:ee:ff , x", "AA:BB:CC:DD:EE:FF"));
    assert_eq!(add("x", CAFE), format!("x\n{CAFE}\n"));
    assert_eq!(add("", " "), "");
    // More than a store key could hold (91 bytes: five BSSIDs) is kept.
    let many = (0..20).fold(String::new(), |list, n| {
        add(&list, &format!("aa:bb:cc:dd:ee:{n:02x}"))
    });
    assert!(has(&many, "aa:bb:cc:dd:ee:00"));
    assert!(has(&many, "aa:bb:cc:dd:ee:13"));
}

/// NanoPrompt's parseRequest (nano/NanoPrompt.cpp) needs every field, options and default included: the request is
/// pinned field for field (I5: Nano's parser is not linked here).
#[test]
fn prompt_request_is_nano_prompts_shape() {
    let request = prompt_request_json(42, NONCE, &network("Home \"5G\"", HOME));
    let expected = r#"{"v":1,"id":42,"type":"adb_wifi","nonce":"0123456789abcdef","timeout_ms":120000,"args":{"ssid":"Home \"5G\"","bssid":"aa:bb:cc:dd:ee:ff"},"checkbox":{"id":"always"},"options":["deny","allow"],"default":"deny"}"#;
    assert_eq!(text(request), expected);
    // Control characters are escaped, never written raw.
    let request = text(prompt_request_json(1, NONCE, &network("a\nb", HOME)));
    assert!(request.contains("a\\u000ab"));
}

/// Nano's replyAnswer: seven fields, the always flag last.
#[test]
fn prompt_reply_needs_the_nonce_to_allow() {
    let parse =
        |value: &str, shown: &str, nonce: &str| parse_prompt_reply(value.as_bytes(), shown, nonce);
    let reply = |value: &str| parse(value, "3.1", "abc");
    let allow = |always| Some(Reply::Allow { always });
    assert_eq!(reply("3.1|abc|answer|10|allow|20|always=1"), allow(true));
    assert_eq!(reply("3.1|abc|answer|10|allow|20|always=0"), allow(false));
    assert_eq!(reply("3.1|xyz|answer|10|allow|20|always=1"), None);
    let no_nonce = parse("3.1|-|answer|10|allow|20|always=1", "3.1", "");
    assert_eq!(no_nonce, None);
    let deny = reply("3.1|-|answer|10|deny|20|always=0");
    assert_eq!(deny, Some(Reply::Deny));
    for none in [
        // Another request, another show, or not an answer at all
        "4.1|abc|answer|10|allow|20|always=0",
        "31.1|abc|answer|10|allow|20|always=0",
        "3.2|abc|answer|10|allow|20|always=0",
        "3.1|-|shown|10",
        // Malformed fields
        "3.1|abc|answer|10|allow|20",
        "3.1|abc|answer|10|allow|20|always=1|x",
        "3.1|abc|answer|x|allow|20|always=1",
        "3.1|abc|answer|10|allow||always=1",
        "3.1|abc|answer|10|yes|20|always=1",
        "3.1|abc|answer|10|allow|20|always=2",
    ] {
        assert_eq!(reply(none), None, "{none}");
    }
}

#[test]
fn nonce_password_line_and_wpa_status() {
    assert!(valid_nonce(NONCE.as_bytes()));
    for bad in [
        "",
        "0123456789ABCDEF",
        "0123456789abcde",
        "0123456789abcdefa",
        "../../etc/passwdx",
    ] {
        assert!(!valid_nonce(bad.as_bytes()), "{bad}");
    }
    let line = password_line(b"s3cret pass\r\nignored\n");
    assert_eq!(line, Some(&b"s3cret pass"[..]));
    assert_eq!(password_line(b"\nx\n"), None);
    assert_eq!(password_line(b""), None);
    assert_eq!(password_line(b"a\0b\n"), None);
    let joined = parse_wpa_status(
        b"bssid=aa:bb:cc:dd:ee:ff\nfreq=2412\nssid=Home\nid=0\n\
          mode=station\nwpa_state=COMPLETED\nip_address=192.168.1.5\n",
    );
    assert_eq!(joined, Some(network("Home", HOME)));
    let joining = b"bssid=aa:bb:cc:dd:ee:ff\nssid=Home\nwpa_state=ASSOCIATING\n";
    assert_eq!(parse_wpa_status(joining), None);
    assert_eq!(parse_wpa_status(b"wpa_state=DISCONNECTED\n"), None);
}

/// The question names the network as the user knows it: STATUS escapes every letter that is not ASCII.
#[test]
fn the_networks_name_is_readable() {
    let name = |escaped: &str| {
        let status = format!("bssid={HOME}\nssid={escaped}\nwpa_state=COMPLETED\n");
        text(parse_wpa_status(status.as_bytes()).expect("a network").ssid)
    };
    assert_eq!(name(r#"Caf\xc3\xa9 \"5G\""#), "Caf\u{e9} \"5G\"");
    assert_eq!(name(r"a\\xc3"), r"a\xc3"); // a backslash in the name itself
    assert_eq!(name(r"a\x00\n\x1b"), r"a\x00\n\x1b"); // control characters stay escaped
    assert_eq!(name(r"a\xc"), r"a\xc"); // cut short: as it was
    assert_eq!(name(r"a\"), r"a\");
}

// ---- The module -----------------------------------------------------------------------------------------------------

#[test]
fn ssh_follows_the_switches_one_action_at_a_time() {
    let r = DebugRig::new();
    // The first look always acts: both switches off, so SSH is stopped (a session that started again after a switch
    // went off).
    assert_eq!(r.ssh(), ["stop"]);
    assert_eq!(r.value(CREDENTIAL_KEY), "1");
    r.set_key(USB_DEBUG_KEY, "1");
    assert_eq!(r.ssh().len(), 1); // the stop still runs: the start waits for it
    r.ended(0, 0);
    assert_eq!(r.ssh(), ["stop", "start"]);
    r.set_key(SSH_ENABLED_KEY, "1"); // already starting: nothing more
    r.ended(1, 0);
    assert_eq!(r.ssh().len(), 2);
    r.set_key(USB_DEBUG_KEY, "0"); // Wireless still on
    assert_eq!(r.ssh().len(), 2);
    r.set_key(SSH_ENABLED_KEY, "0");
    assert_eq!(r.ssh(), ["stop", "start", "stop"]);
    // Turned on and off again while the stop runs: the latest wish wins once it ends.
    r.set_key(USB_DEBUG_KEY, "1");
    r.set_key(USB_DEBUG_KEY, "0");
    r.ended(2, 0);
    assert_eq!(r.ssh().len(), 3);
}

#[test]
fn a_start_that_fails_is_not_retried_until_a_switch_changes() {
    let r = DebugRig::new();
    r.ended(0, 0);
    r.set_key(USB_DEBUG_KEY, "1");
    r.ended(1, 1); // port 22 taken
    assert!(r.logged("D50ssh start exited 1"));
    r.advance(60000);
    assert_eq!(r.ssh().len(), 2);
    r.set_key(SSH_ENABLED_KEY, "1");
    assert_eq!(r.ssh(), ["stop", "start", "start"]);
}

#[test]
fn refuses_without_a_credential() {
    let r = DebugRig::files(&[]); // no hash, no key: the public default password
    assert_eq!(r.value(CREDENTIAL_KEY), "0");
    r.ended(0, 0);
    r.set_key(USB_DEBUG_KEY, "1");
    assert_eq!(r.ssh(), ["stop"]);
    assert_eq!(r.value(USB_DEBUG_KEY), "0");
    r.sync();
    assert_eq!(r.ask("1:debug:password-set"), "error:no");
    // A key the user put in root's home (the data partition's copy) is a credential.
    r.write(KEYS_FILE, "ssh-ed25519 AAAA user@host\n");
    assert_eq!(r.ask("2:debug:password-set"), "ok");
    assert_eq!(r.value(CREDENTIAL_KEY), "1");
    assert_eq!(r.value(PASSWORD_KEY), "0"); // still no password
    r.set_key(USB_DEBUG_KEY, "1");
    assert_eq!(r.ssh(), ["stop", "start"]);
}

/// A symbolic link in the rig's root, to another place there.
fn link(r: &DebugRig, name: &str, to: &str) {
    let (from, to) = (r.root().at(name), r.root().at(to));
    symlink(thimsy_base::path(&to), thimsy_base::path(&from)).expect("a link");
}

#[test]
fn a_keys_file_through_a_link_is_no_credential() {
    let r = DebugRig::files(&[]);
    let key = "ssh-ed25519 AAAA user@host\n";
    r.write("/elsewhere/authorized_keys", key);
    r.write("/storage/.config/thimsy/home/root/.keep", "");
    link(&r, "/storage/.config/thimsy/home/root/.ssh", "/elsewhere");
    assert_eq!(r.ask("1:debug:password-set"), "error:no");
}

#[test]
fn sets_the_password_nano_left_in_its_folder() {
    let r = DebugRig::files(&[]);
    r.ended(0, 0);
    let file = password_file();
    r.write(&file, "s3cret pass\n");
    assert_eq!(r.ask(&set_password(5)), ""); // answered when it ends
    assert!(!r.exists(&file)); // taken at once
    let spawned = r.spawned();
    let [_, passwd] = &spawned[..] else {
        panic!("{} programs were started", spawned.len());
    };
    let argv: Vec<_> = passwd.argv.iter().map(text).collect();
    assert_eq!(argv.len(), 2);
    assert!(argv[0].contains("/usr/sbin/thimsy-ssh-passwd"));
    assert_eq!(argv[1], "--stdin");
    assert!(passwd.pre_exec.is_some()); // the line goes on stdin
    for word in passwd.argv.iter().chain(&passwd.env) {
        assert!(!text(word).contains("s3cret"));
    }
    // A second one while it runs is refused.
    r.write(&file, "other\n");
    assert_eq!(r.ask(&set_password(6)), "error:a password is being set");
    // The tool stored the hash.
    r.write(HASH_FILE, format!("{USER_HASH}\n"));
    r.ended(1, 0);
    assert_eq!(r.last_answer(), "5:ok");
    assert_eq!(r.value(CREDENTIAL_KEY), "1");
    // The tool failed: the answer says so.
    r.write(&file, "again\n");
    assert_eq!(r.ask(&set_password(7)), "");
    r.ended(2, 1);
    let failed = "7:error:thimsy-ssh-passwd exited 1";
    assert_eq!(r.last_answer(), failed);
}

/// Changed while SSH runs: the switches stay, SSH is neither stopped nor started again (the tool puts the hash into
/// it), and the row's value follows.
#[test]
fn a_password_changed_while_ssh_runs_leaves_ssh_running() {
    let r = DebugRig::files(&[]);
    r.ended(0, 0);
    r.write(KEYS_FILE, "ssh-ed25519 AAAA user@host\n");
    r.set_key(USB_DEBUG_KEY, "1");
    r.ended(1, 0);
    assert_eq!(r.value(PASSWORD_KEY), "0");
    r.write(&password_file(), "s3cret pass\n");
    assert_eq!(r.ask(&set_password(5)), "");
    r.write(HASH_FILE, format!("{USER_HASH}\n"));
    r.ended(2, 0);
    assert_eq!(r.last_answer(), "5:ok");
    assert_eq!(r.value(PASSWORD_KEY), "1");
    assert_eq!(r.value(USB_DEBUG_KEY), "1");
    assert_eq!(r.ssh(), ["stop", "start"]);
}

/// The published default on a release image: the answer names it, so Nano can say to choose another.
#[test]
fn the_public_passwords_refusal_is_named() {
    let r = DebugRig::new();
    r.ended(0, 0);
    r.write(&password_file(), "thimsy\n");
    assert_eq!(r.ask(&set_password(5)), "");
    r.ended(1, PUBLIC_STATUS);
    assert_eq!(r.last_answer(), "5:error:public password");
    assert_eq!(r.value(PASSWORD_KEY), "1"); // the one set before is kept
}

/// A dev image takes its published default by dropping the user's own password: ok, with none left, and Nano says Not
/// Set (nano/NanoDebugGate.h noticeFor).
#[test]
fn the_default_in_a_dev_image_leaves_no_password() {
    let r = DebugRig::new();
    r.ended(0, 0);
    assert_eq!(r.ask("4:debug:password-set"), "ok");
    assert_eq!(r.value(PASSWORD_KEY), "1");
    r.write(&password_file(), "thimsy\n");
    assert_eq!(r.ask(&set_password(5)), "");
    r.write(HASH_FILE, "");
    r.ended(1, 0);
    assert_eq!(r.last_answer(), "5:ok");
    assert_eq!(r.value(PASSWORD_KEY), "0");
}

/// Stored, but SSH did not take it (the tool's status 1): an error, and the key says it is there.
#[test]
fn a_password_stored_though_the_tool_failed_is_published() {
    let r = DebugRig::files(&[]);
    r.ended(0, 0);
    r.write(&password_file(), "s3cret pass\n");
    assert_eq!(r.ask(&set_password(5)), "");
    r.write(HASH_FILE, format!("{USER_HASH}\n"));
    r.ended(1, 1);
    let failed = "5:error:thimsy-ssh-passwd exited 1";
    assert_eq!(r.last_answer(), failed);
    assert_eq!(r.value(PASSWORD_KEY), "1");
}

#[test]
fn set_password_takes_only_nanos_own_file() {
    let r = DebugRig::files(&[]);
    let bad = "1:debug:set-password:0123456789ABCDEF";
    assert_eq!(r.ask(bad), "error:bad nonce");
    r.write(&format!("{NANO_DIR}/heartbeat"), ""); // Nano's folder, as the session makes it
    assert_eq!(r.ask(&set_password(2)), "error:no password file");
    let file = password_file();
    r.write(&file, "x".repeat(300)); // over 256 bytes
    let not_nanos = "error:the password file is not one Nano made";
    assert_eq!(r.ask(&set_password(3)), not_nanos);
    assert!(!r.exists(&file));
    r.write("/storage/secret", "root's own\n");
    link(&r, &file, "/storage/secret");
    assert_eq!(r.ask(&set_password(4)), "error:no password file");
    let path = r.root().at(&file);
    assert!(!thimsy_base::path(&path).is_symlink()); // the link went
    r.write(&file, "\n");
    assert_eq!(r.ask(&set_password(5)), "error:empty password");
    assert_eq!(r.spawned().len(), 1); // only the first look's stop
}

#[test]
fn no_poll_while_wireless_debugging_is_off() {
    let r = DebugRig::new();
    r.ended(0, 0);
    r.set_key(USB_DEBUG_KEY, "1");
    assert_eq!(r.host.next_deadline(), NEVER);
    assert_eq!(r.wifi.reads.get(), 0);
}

#[test]
fn untrusted_network_is_asked_once_deny_turns_it_off() {
    let r = DebugRig::new();
    r.join("Home", HOME);
    r.ended(0, 0); // the start's own stop
    r.set_key(SSH_ENABLED_KEY, "1");
    r.ended(1, 0);
    assert_eq!(r.wifi.reads.get(), 1); // read at once
    assert_eq!(r.host.next_deadline(), r.clock.get() + WIFI_POLL); // and no sooner again
    let id = r.shown();
    let number = id.strip_suffix(".1").expect("one show");
    let number: i64 = number.parse().expect("a number");
    let request = prompt_request_json(number, NONCE, &network("Home", HOME));
    assert_eq!(r.read(REQUEST_FILE), text(request));
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    r.advance(WIFI_POLL); // the same network: not asked again
    assert_eq!(r.wifi.reads.get(), 2);
    assert_eq!(r.shown(), id);
    r.reply(&id, "-", "deny", false);
    assert_eq!(r.shown(), format!("{id}|cancel")); // answered: no other Nano shows it again
    assert_eq!(r.value(SSH_ENABLED_KEY), "0");
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    r.advance(WIFI_POLL); // off: no more reads
    assert_eq!(r.wifi.reads.get(), 2);
    r.sync();
    assert_eq!(r.ssh(), ["stop", "start", "stop"]); // and SSH ends
}

#[test]
fn always_trusts_the_network_and_leaving_turns_it_off() {
    let r = DebugRig::asked_at_home();
    let id = r.shown();
    // A reply with another nonce is no answer.
    r.reply(&id, "fedcba9876543210", "allow", true);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    r.reply(&id, NONCE, "allow", true);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    let trusted = r.root().at(TRUSTED_FILE);
    let trusted = thimsy_base::path(&trusted);
    let list = std::fs::read(trusted).expect("the trusted networks");
    assert!(trusted_contains(&list, HOME.as_bytes()));
    let about = std::fs::metadata(trusted).expect("the trusted networks");
    assert_eq!(about.permissions().mode() & 0o777, 0o600);
    // Leaving the network turns Wireless Debugging off.
    r.leave();
    r.looks(LEFT_LOOKS);
    assert_eq!(r.value(SSH_ENABLED_KEY), "0");
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    r.sync();
    // On again on that network: trusted, nothing asked.
    r.join("Home", HOME);
    r.set_key(SSH_ENABLED_KEY, "1");
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    assert_eq!(r.shown(), format!("{id}|cancel"));
}

#[test]
fn allow_once_is_for_this_network_only() {
    let r = DebugRig::asked_at_home();
    let first = r.shown();
    r.reply(&first, NONCE, "allow", false);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    let withdrawn = format!("{first}|cancel");
    assert_eq!(r.shown(), withdrawn); // answered: a game's overlay does not ask it again
    assert_eq!(r.read(TRUSTED_FILE), "");
    r.join("Cafe", CAFE);
    r.advance(WIFI_POLL);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    assert_ne!(r.shown(), withdrawn); // a new question for the new network
    assert!(!r.shown().contains("cancel"));
}

/// A roam, or a wpa_supplicant that starts again: a few looks without a network are no leaving, but nobody is admitted
/// meanwhile.
#[test]
fn a_short_loss_of_wifi_keeps_wireless_debugging_on() {
    let r = DebugRig::asked_at_home();
    let id = r.shown();
    r.reply(&id, NONCE, "allow", false);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    // The count starts again each time.
    for usb in ["1", "0"] {
        r.leave();
        r.looks(1);
        assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
        r.set_key(USB_DEBUG_KEY, usb); // another look at the switches opens nothing
        assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
        r.looks(LEFT_LOOKS - 2);
        assert_eq!(r.value(SSH_ENABLED_KEY), "1");
        r.join("Home", HOME);
        r.looks(1);
        assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
        assert_eq!(r.shown(), format!("{id}|cancel")); // allowed before: not asked again
    }
    r.leave();
    r.looks(LEFT_LOOKS - 1);
    assert_eq!(r.value(SSH_ENABLED_KEY), "1");
    r.looks(1);
    assert_eq!(r.value(SSH_ENABLED_KEY), "0");
}

/// Allowed while Wi-Fi is away for a moment: admitted only once the network is there again.
#[test]
fn an_allow_while_wifi_is_away_waits_for_the_network() {
    let r = DebugRig::asked_at_home();
    let id = r.shown();
    r.leave();
    r.looks(1);
    assert_eq!(r.shown(), id); // still asked
    r.reply(&id, NONCE, "allow", false);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    r.join("Home", HOME);
    r.looks(1);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
}

/// Every sleep stops Wi-Fi: Wireless Debugging stays on, but a device that wakes on another network admits nobody
/// there.
#[test]
fn a_sleep_closes_wifi_until_the_allowed_network_is_seen_again() {
    let r = DebugRig::allowed_at_home();
    r.sleep();
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    r.leave(); // awake, not joined yet
    r.looks(2);
    r.join("Home", HOME);
    r.looks(1);
    assert_eq!(r.value(SSH_ENABLED_KEY), "1");
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    r.sleep();
    r.join("Cafe", CAFE);
    r.looks(1);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    assert!(!r.shown().contains("cancel")); // asked about this one
}

/// Woken for a moment and put to sleep again, several times, before Wi-Fi is back: the looks that missed it do not add
/// up over the sleeps.
#[test]
fn short_wakes_without_wifi_do_not_add_up() {
    let r = DebugRig::allowed_at_home();
    r.leave();
    for _ in 0..3 {
        r.sleep();
        r.looks(LEFT_LOOKS - 1);
        assert_eq!(r.value(SSH_ENABLED_KEY), "1");
        assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    }
    r.looks(1); // awake long enough without a network: left
    assert_eq!(r.value(SSH_ENABLED_KEY), "0");
}

/// A dev image's default admits any network: a sleep changes nothing there.
#[test]
fn a_sleep_leaves_a_dev_images_default_alone() {
    let r = DebugRig::props(DEV_PROPS);
    r.sleep();
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
}

/// The question on screen is taken down when it stops mattering (NanoPrompt's "<id>.<seq>|cancel").
#[test]
fn a_question_that_no_longer_matters_is_cancelled() {
    let r = DebugRig::asked_at_home();
    let id = r.shown();
    r.set_key(SSH_ENABLED_KEY, "0"); // turned off while asked
    assert_eq!(r.shown(), format!("{id}|cancel"));

    let r = DebugRig::asked_at_home();
    let id = r.shown();
    r.leave(); // left while asked
    r.looks(LEFT_LOOKS);
    assert_eq!(r.shown(), format!("{id}|cancel"));
    assert_eq!(r.value(SSH_ENABLED_KEY), "0");
    // A reply that comes late changes nothing.
    r.reply(&id, NONCE, "allow", true);
    assert_eq!(r.read(TRUSTED_FILE), "");
}

/// Dev images keep D50ssh's default: an unset switch is on, trusted on any LAN, asked nothing, and the public default
/// password is not refused.
#[test]
fn dev_images_keep_the_ssh_default() {
    let r = DebugRig::props(DEV_PROPS);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    assert_eq!(r.ssh(), ["start"]);
    assert_eq!(r.wifi.reads.get(), 0);
    assert_eq!(r.value(REQUEST_KEY), "");
    assert_eq!(r.value(CREDENTIAL_KEY), "0"); // Nano still asks for a password on a toggle
    // Turned off by the user: off.
    r.ended(0, 0);
    r.set_key(SSH_ENABLED_KEY, "0");
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    assert_eq!(r.ssh(), ["start", "stop"]);
}

/// Only a dev image starts SSH by itself on the public default password. The last build type line counts, as for
/// D50ssh.
#[test]
fn only_a_dev_image_starts_ssh_by_itself() {
    for props in [
        "",
        "ro.thimsy.build.type=release\n",
        "ro.thimsy.build.type=dev\nro.thimsy.build.type=release\n",
    ] {
        let r = DebugRig::props(props);
        assert_eq!(r.value(TRUSTED_NOW_KEY), "0", "{props}");
        r.ended(0, 0);
        r.set_key(SSH_ENABLED_KEY, "1");
        assert_eq!(r.value(SSH_ENABLED_KEY), "0", "{props}");
        assert_eq!(r.ssh(), ["stop"], "{props}");
    }
    // Turned on by the user on a dev image: the network is asked about there too.
    let r = DebugRig::props(DEV_PROPS);
    r.join("Home", HOME);
    r.set_key(SSH_ENABLED_KEY, "1");
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    assert_ne!(r.shown(), "");
}

/// The device moves to another network before the player has answered: an allow for the first one lets nobody in on the
/// second.
#[test]
fn another_network_replaces_the_open_question() {
    let r = DebugRig::new();
    let trusted = format!("{WORK}\n");
    r.write(TRUSTED_FILE, &trusted);
    r.join("Home", HOME);
    r.set_key(SSH_ENABLED_KEY, "1");
    let first = r.shown();
    r.join("Cafe", CAFE);
    r.looks(1);
    let second = r.shown();
    assert_ne!(second, first);
    assert!(!second.contains("cancel"));
    assert!(r.read(REQUEST_FILE).contains(CAFE));
    r.reply(&first, NONCE, "allow", true);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    assert_eq!(r.read(TRUSTED_FILE), trusted);
    assert_eq!(r.shown(), second); // still asked
    // On to a network trusted before: nothing is left to ask.
    r.join("Work", WORK);
    r.looks(1);
    assert_eq!(r.shown(), format!("{second}|cancel"));
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
}

/// A session that stops: SSH and its switch stay as they are, but nobody new comes in over Wi-Fi, and no question stays
/// on screen that nobody would hear the answer to.
#[test]
fn a_stopped_session_closes_wifi_and_its_question() {
    for allowed in [false, true] {
        let r = DebugRig::new();
        r.ended(0, 0);
        r.join("Home", HOME);
        r.set_key(SSH_ENABLED_KEY, "1");
        r.ended(1, 0);
        let id = r.shown();
        if allowed {
            r.reply(&id, NONCE, "allow", false);
        }
        assert_eq!(r.value(TRUSTED_NOW_KEY), if allowed { "1" } else { "0" });
        r.host.stop();
        assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
        assert_eq!(r.shown(), format!("{id}|cancel"));
        assert_eq!(r.value(SSH_ENABLED_KEY), "1");
        assert_eq!(r.ssh(), ["stop", "start"]);
    }
}

/// wpa_supplicant's end of its control socket.
struct FakeWpa {
    socket: UnixDatagram,
    from: RefCell<Option<SocketAddr>>,
}

impl FakeWpa {
    /// The next command waiting; empty when there is none.
    fn command(&self) -> String {
        let mut buffer = [0; 64];
        let Ok((n, from)) = self.socket.recv_from(&mut buffer) else {
            return String::new();
        };
        *self.from.borrow_mut() = Some(from);
        text(&buffer[..n])
    }

    /// Answers whoever sent the last command.
    fn answer(&self, reply: &str) {
        let from = self.from.borrow();
        let from = from.as_ref().expect("someone asked");
        let sent = self.socket.send_to_addr(reply.as_bytes(), from);
        assert_eq!(sent.expect("sent"), reply.len());
    }
}

/// The network as the device learns it, from wpa_supplicant's control socket (the other tests put the answer in its
/// place). One that stops answering counts as no network until it answers again.
#[test]
fn the_joined_network_comes_from_wpa_supplicant() {
    let r = DebugRig::with(&[(HASH_FILE, USER_HASH)], Hooks::default(), Rc::default());
    r.write("/run/wpa_supplicant/.keep", "");
    let path = r.root().at("/run/wpa_supplicant/wlan0");
    let socket = UnixDatagram::bind(thimsy_base::path(&path)).expect("a socket");
    socket.set_nonblocking(true).expect("not blocking");
    let wpa = FakeWpa {
        socket,
        from: RefCell::default(),
    };
    let joined = || {
        assert_eq!(wpa.command(), "STATUS");
        wpa.answer("bssid=aa:bb:cc:dd:ee:ff\nfreq=2437\nssid=Home\nwpa_state=COMPLETED\n");
        let watched: Vec<_> = r.watched.borrow().iter().copied().collect();
        assert_eq!(watched.len(), 1);
        r.host.fd_ready(watched[0]);
    };
    r.set_key(SSH_ENABLED_KEY, "1");
    assert_eq!(r.shown(), ""); // not answered yet
    joined();
    assert_ne!(r.shown(), "");
    let asked = r#""ssid":"Home","bssid":"aa:bb:cc:dd:ee:ff""#;
    assert!(r.read(REQUEST_FILE).contains(asked));
    r.write(TRUSTED_FILE, format!("{HOME}\n"));
    r.looks(1);
    joined();
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    r.looks(1);
    assert_eq!(wpa.command(), "STATUS"); // no answer to this one
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    r.looks(1);
    assert_eq!(r.value(TRUSTED_NOW_KEY), "0");
    joined();
    assert_eq!(r.value(TRUSTED_NOW_KEY), "1");
    assert_eq!(r.value(SSH_ENABLED_KEY), "1");
    r.set_key(SSH_ENABLED_KEY, "0");
    assert!(r.watched.borrow().is_empty()); // off: the socket is closed
}
