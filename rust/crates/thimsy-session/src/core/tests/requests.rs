// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use crate::core::requests::*;
use crate::testing::text;

fn request(value: &str) -> Request {
    with(value, None)
}

fn with(value: &str, modules: Option<&VerbTable>) -> Request {
    parse_request(value.as_bytes(), modules).unwrap_or_else(|why| panic!("{value}: {why}"))
}

fn refused(value: &str) -> String {
    parse_request(value.as_bytes(), None).expect_err(value)
}

fn table(verbs: &[&str]) -> VerbTable {
    let mut table = VerbTable::default();
    for (owner, verb) in verbs.iter().enumerate() {
        table.add(verb, owner).expect(verb);
    }
    table
}

fn lines(value: &str, last: &str) -> Vec<String> {
    let new = new_requests(value.as_bytes(), last.as_bytes());
    new.iter().map(text).collect()
}

fn taken(value: &str) -> String {
    text(taken_value(value.as_bytes()))
}

#[test]
fn plain_and_numbered() {
    let r = request("sleep");
    assert_eq!((r.verb, &*r.seq), (Verb::Sleep, ""));
    let r = request("17:eject:9602-C755");
    assert_eq!(
        (r.verb, &*r.seq, &*r.arg),
        (Verb::Eject, "17", &b"9602-C755"[..])
    );
    assert_eq!(request("3:quit-game\n").verb, Verb::QuitGame);
    assert_eq!(request("brightness:40").arg, b"40");
    assert_eq!(request("9:restart-nano").verb, Verb::RestartNano);
    assert_eq!(request("scrape").verb, Verb::Scrape);
    assert_eq!(request("poweroff").verb, Verb::PowerOff);
    assert_eq!(request("reboot").verb, Verb::Reboot);
    let id = b"0b1c2d3e-0000-4000-8000-00000000abcd";
    let r = request("21:take-ownership:0b1c2d3e-0000-4000-8000-00000000abcd");
    assert_eq!(
        (r.verb, &*r.seq, &*r.arg),
        (Verb::TakeOwnership, "21", &id[..])
    );
    assert_eq!(r.verb.name(), "take-ownership");
    let r = request("22:keep-read-only:0b1c2d3e-0000-4000-8000-00000000abcd");
    assert_eq!((r.verb, &*r.arg), (Verb::KeepReadOnly, &id[..]));
    assert_eq!(r.verb.name(), "keep-read-only");
    let r = request("23:volume:45");
    assert_eq!((r.verb, &*r.arg), (Verb::Volume, &b"45"[..]));
    assert_eq!(r.verb.name(), "volume");
    request("volume:0");
    request("volume:100");
}

#[test]
fn refuses_bad_ones() {
    assert!(refused("dance").contains("unknown"));
    for bad in [
        "eject",
        "eject:",
        "sleep:now",
        "brightness:101",
        "brightness:-1",
        "volume",
        "volume:101",
        "volume:-5",
        "volume:loud",
        "eject:../../etc",
        "take-ownership",
        "take-ownership:",
        "take-ownership:../../etc",
        "take-ownership:a b",
        "keep-read-only",
        "keep-read-only:../x",
        "",
    ] {
        refused(bad);
    }
}

#[test]
fn powerctl() {
    let verb = |value: &str| parse_powerctl(value.as_bytes()).map(|r| r.verb);
    assert_eq!(verb("shutdown"), Some(Verb::PowerOff));
    assert_eq!(verb("shutdown,userrequested"), Some(Verb::PowerOff));
    assert_eq!(verb("reboot,recovery"), Some(Verb::Reboot));
    assert_eq!(verb("sleep"), None);
}

#[test]
fn done_values() {
    assert_eq!(
        text(done_value(&request("17:eject:9602-C755"), "ok")),
        "17:ok"
    );
    let quit = request("quit-game");
    assert_eq!(
        text(done_value(&quit, "error:no game")),
        "quit-game:error:no game"
    );
    assert_eq!(done_value(&quit, &"x".repeat(200)).len(), 91);
}

#[test]
fn a_repeated_sequence_number_is_dropped() {
    let mut f = RequestFilter::default();
    let (a, b, c) = (request("5:sleep"), request("6:sleep"), request("sleep"));
    assert!(f.accept(&a));
    assert!(!f.accept(&a));
    assert!(f.accept(&b));
    assert!(f.accept(&c));
    assert!(f.accept(&c));
}

/// Nano numbers a request from the key's value (ControlKeys.cpp nextRequest): after an unnumbered request, padd's
/// pad-shell, quit-game or dock-wake, its next one is 1 again. That 1 is a new request, also when the last numbered one
/// handled was a 1.
#[test]
fn a_numbered_request_after_an_unnumbered_one_is_new() {
    let modules = table(&["pad-shell", "dock-wake", "launch"]);
    for unnumbered in ["pad-shell", "quit-game", "dock-wake"] {
        let mut f = RequestFilter::default();
        let first = with("1:sleep", Some(&modules));
        let between = with(unnumbered, Some(&modules));
        let next = with("1:launch", Some(&modules));
        assert!(f.accept(&first));
        assert!(!f.accept(&first)); // the same write seen twice
        assert!(f.accept(&between));
        assert!(f.accept(&next), "after {unnumbered}");
        assert!(!f.accept(&next)); // and that one seen twice is still one request
        // The very same text as before the unnumbered one, too.
        assert!(f.accept(&between));
        assert!(f.accept(&first), "after {unnumbered}");
        assert!(!f.accept(&first));
    }
}

/// The same for a value that is no request (the session forgets at a value that does not parse and at an empty key):
/// Nano's next number is 1 again.
#[test]
fn a_numbered_request_after_a_forgotten_one_is_new() {
    let mut f = RequestFilter::default();
    let a = request("1:sleep");
    assert!(f.accept(&a));
    assert!(!f.accept(&a));
    f.forget();
    assert!(f.accept(&a));
    assert!(!f.accept(&a));
}

/// An unnumbered request the session never read (Nano's write came before the session woke) leaves the same number on
/// another request: it is not a repeat.
#[test]
fn the_same_number_on_another_request_is_new() {
    let modules = table(&["perf:", "launch"]);
    let read = |value| with(value, Some(&modules));
    let mut f = RequestFilter::default();
    let (launch, eject_b, perf_auto) = (
        read("1:launch"),
        read("1:eject:BBBB-0002"),
        read("1:perf:auto"),
    );
    assert!(f.accept(&read("1:sleep")));
    assert!(f.accept(&launch));
    assert!(!f.accept(&launch));
    assert!(f.accept(&read("1:eject:AAAA-0001")));
    assert!(f.accept(&eject_b));
    assert!(!f.accept(&eject_b));
    assert!(f.accept(&read("1:perf:max")));
    assert!(f.accept(&perf_auto));
    assert!(!f.accept(&perf_auto));
}

/// OA-27: the game pid Nano wrote is signalled only when it is the games' user's and none of the session, padd and
/// Nano.
#[test]
fn game_pid_owner_check() {
    let launches = [1001, 1002]; // game and app (ROOT-ORDERS-1)
    let allowed = |pid, uid| game_pid_allowed(pid, uid, &launches, 10, 20, 30);
    assert!(allowed(500, 1001));
    assert!(allowed(500, 1002));
    assert!(!allowed(500, 1000)); // Nano's own process
    assert!(!allowed(500, 1003));
    assert!(!allowed(500, 0)); // a root process
    assert!(!game_pid_allowed(500, 1001, &[], 10, 20, 30));
    assert!(!allowed(1, 1001));
    assert!(!allowed(0, 1001));
    assert!(!allowed(10, 1001)); // the session
    assert!(!allowed(20, 1001)); // padd
    assert!(!allowed(30, 1001)); // Nano
    assert!(game_pid_allowed(20, 1001, &launches, 10, 0, 0)); // no padd or Nano known
}

/// Parity item 4: the Launch module claims "next" beside "launch" (Nano's overlay asks for the next game of the running
/// launch, with the shared sequence number, and waits for its answer).
#[test]
fn the_launch_modules_next_verb() {
    let mut modules = VerbTable::default();
    modules.add("launch", 3).expect("launch");
    modules.add("next", 3).expect("next");
    let r = with("41:next", Some(&modules));
    assert_eq!(
        (r.verb, &*r.name, r.module),
        (Verb::Module, "next", Some(3))
    );
    assert_eq!((&*r.seq, &*r.arg), ("41", &b""[..]));
    assert_eq!(text(done_value(&r, "ok")), "41:ok");
    assert_eq!(
        text(done_value(&r, "error:not between games")),
        "41:error:not between games"
    );
    // An argument reaches the module, which refuses it ("next takes no argument").
    let r = with("42:next:x", Some(&modules));
    assert_eq!((&*r.name, &*r.arg), ("next", &b"x"[..]));
    // Not a prefix of another word.
    assert!(parse_request(b"43:nextgame", Some(&modules)).is_err());
    // The same number on next after launch is another request.
    let mut f = RequestFilter::default();
    assert!(f.accept(&with("44:launch", Some(&modules))));
    assert!(f.accept(&with("44:next", Some(&modules))));
}

/// Several requests in the key: Nano wrote them while the session was away from it (a wake, a mount).
#[test]
fn several_waiting_requests_are_taken_in_order_and_once() {
    let waking = "14:wake\n15:perf:stock\n16:launch";
    assert_eq!(
        lines(waking, "13:sleep"),
        ["14:wake", "15:perf:stock", "16:launch"]
    );
    assert_eq!(taken(waking), "16");
    assert_eq!(
        new_requests(waking.as_bytes(), &last_request(waking.as_bytes())).len(),
        0
    ); // the same write seen twice
    // Nano had not seen yet that 14 and 15 were read.
    assert_eq!(lines(waking, "15:perf:stock"), ["16:launch"]);
    // Nor that 15 was, which a newer one has replaced since.
    assert_eq!(
        lines("14:wake\n16:perf:max", "15:perf:stock"),
        ["16:perf:max"]
    );
    // After an unnumbered request, read or not, the numbers begin again.
    assert_eq!(
        lines("1:perf:max\n2:launch", "pad-shell"),
        ["1:perf:max", "2:launch"]
    );
    assert_eq!(
        lines("1:perf:max\n2:launch", "16:launch"),
        ["1:perf:max", "2:launch"]
    );
}

/// Power pressed again while the session still stops Wi-Fi for the sleep: Nano's home is awake.
#[test]
fn a_wake_asked_during_the_sleeps_steps_is_seen() {
    let waits = |value: &str, last: &str| wake_waits(value.as_bytes(), last.as_bytes());
    assert!(waits("14:wake", "13:sleep"));
    assert!(waits("14:wake\n15:perf:stock", "13:sleep"));
    assert!(!waits("13:sleep", "13:sleep"));
    assert!(!waits("14:volume:40", "13:sleep"));
    // The wake of the last sleep, read then: the Power key's own sleep leaves the key as it is.
    assert!(!waits("14:wake", "14:wake"));
    assert!(!waits("14:wake\n15:perf:stock", "15:perf:stock"));
    assert!(!waits("", ""));
}

/// One request in the key is RequestFilter's to judge, as ever.
#[test]
fn a_single_request_is_given_as_it_is() {
    assert_eq!(lines("5:sleep", "5:sleep"), ["5:sleep"]);
    assert_eq!(lines("3:quit-game\n", "5:sleep"), ["3:quit-game"]);
    assert_eq!(lines("", "5:sleep").len(), 0);
    assert_eq!(taken("5:sleep"), "5");
    assert_eq!(taken("quit-game"), "0");
    assert_eq!(taken("brightness:40"), "0");
    assert_eq!(taken(""), "0");
}

#[test]
fn padds_lines_are_taken_once() {
    use thimsy_base::padd::request_value;
    let two = request_value(&request_value(b"", "pad-shell"), "quit-game");
    assert_eq!(lines(&text(&two), ""), ["1:pad-shell", "2:quit-game"]);
    let three = request_value(&two, "wake");
    let last = text(last_request(&two));
    assert_eq!(lines(&text(three), &last), ["3:wake"]);
}
