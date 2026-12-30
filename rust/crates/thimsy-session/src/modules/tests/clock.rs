// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Clock on the fake clocks (--fake-hw: files under the root): set-time sets the system clock and the RTC and refuses
//! bad times; sync-time runs "D40time sync" and is answered when it ends, every waiting request at once, with the RTC
//! written after a good sync; Set via Internet starts and stops the daemon one run at a time, the newest switch
//! winning; the RTC is written at stop while NTP is on.

use crate::modules::clock::*;
use crate::testing::Rig;

const NOON: i64 = 1767268800000; // 2026-01-01 12:00:00 UTC
const FAKE_CLOCK: &str = "/run/fake-hw/clock";
const FAKE_RTC: &str = "/run/fake-hw/rtc";

fn started() -> Rig {
    let rig = Rig::of(make(), "{}");
    rig.start();
    rig
}

/// The programs started so far, by their names and arguments.
fn scripts(rig: &Rig) -> Vec<String> {
    let line = |argv: String| argv.rsplit('/').next().unwrap_or_default().to_owned();
    rig.spawned_args(0).into_iter().map(line).collect()
}

fn last_answer(rig: &Rig) -> String {
    rig.answers.borrow().last().cloned().unwrap_or_default()
}

#[test]
fn rules_epoch_ms() {
    let parse = |text: &str| parse_epoch_ms(text.as_bytes());
    assert_eq!(parse("1767268800000"), Some(NOON));
    assert_eq!(parse(""), None);
    assert_eq!(parse("-1"), None);
    assert_eq!(parse("17672688000x0"), None);
    assert_eq!(parse("1000"), None); // 1970: before the RTC's range
    assert_eq!(parse("4102444800000"), None); // 2100
    assert_eq!(parse("946684800000"), Some(946684800000)); // 2000-01-01, the first
    assert_eq!(parse("1234567890123456"), None); // too long
    assert_eq!(utc_text(NOON / 1000), "2026-01-01 12:00:00");
    assert_eq!(utc_text(0), "1970-01-01 00:00:00");
}

#[test]
fn set_time_sets_the_system_clock_and_the_rtc() {
    let rig = started();
    assert!(rig.running("Clock"));
    assert_eq!(rig.ask("3:set-time:1767268800000"), "ok");
    assert_eq!(rig.read(FAKE_CLOCK), "1767268800000\n");
    assert_eq!(rig.read(FAKE_RTC), "2026-01-01 12:00:00\n");
    assert!(rig.logged("clock set to 2026-01-01 12:00:00 UTC"));
    assert!(rig.spawned().is_empty());
}

#[test]
fn set_time_refuses_bad_times() {
    let rig = started();
    assert_eq!(rig.ask("set-time:yesterday"), "error:bad time 'yesterday'");
    assert_eq!(rig.ask("set-time:"), "error:bad time ''");
    assert_eq!(rig.ask("set-time:99"), "error:bad time '99'");
    assert!(!rig.exists(FAKE_CLOCK));
    assert!(!rig.exists(FAKE_RTC));
}

#[test]
fn sync_time_answers_when_d40time_ends() {
    let rig = started();
    assert_eq!(rig.ask("5:sync-time"), "");
    assert_eq!(rig.ask("6:sync-time"), ""); // joins the run already going
    assert_eq!(scripts(&rig), ["D40time sync"]);
    let spec = &rig.spawned()[0];
    assert_eq!(spec.argv[0], rig.root().at("/etc/init.d/deferred/D40time"));
    assert_eq!(spec.log_file, rig.root().at("/run/thimsy/log/deferred.log"));
    assert!(rig.answers.borrow().is_empty());
    rig.write(FAKE_CLOCK, "1767268800000\n"); // what ntpd set
    assert!(rig.finish(0, 0));
    assert_eq!(*rig.answers.borrow(), ["5:ok", "6:ok"]);
    assert_eq!(rig.read(FAKE_RTC), "2026-01-01 12:00:00\n");
    // A failed exchange: no server answered (D40time sync exits 1); the RTC is left alone.
    rig.write(FAKE_RTC, "old\n");
    assert_eq!(rig.ask("7:sync-time"), "");
    assert!(rig.finish(1, 1));
    assert_eq!(last_answer(&rig), "7:error:no time server answered");
    assert_eq!(rig.read(FAKE_RTC), "old\n");
    assert_eq!(rig.ask("8:sync-time"), "");
    assert!(rig.finish(2, 2));
    assert_eq!(last_answer(&rig), "8:error:D40time sync exited 2");
    assert_eq!(
        rig.ask("sync-time:now"),
        "error:sync-time takes no argument"
    );
}

#[test]
fn sync_time_that_cannot_start() {
    let rig = started();
    rig.fail_spawn.set(true);
    assert_eq!(rig.ask("1:sync-time"), "error:cannot run D40time");
    rig.fail_spawn.set(false);
    assert_eq!(rig.ask("2:sync-time"), ""); // a later one runs
    assert_eq!(scripts(&rig), ["D40time sync"]);
}

#[test]
fn set_via_internet_starts_and_stops_the_daemon() {
    let rig = started();
    // On by default (unset): turning it on changes nothing.
    rig.set_key(NTP_KEY, "1");
    assert!(rig.spawned().is_empty());
    rig.set_key(NTP_KEY, "0");
    assert_eq!(scripts(&rig), ["D40time stop"]);
    // Flipped twice while the stop runs: one start afterwards, then nothing more.
    rig.set_key(NTP_KEY, "1");
    rig.set_key(NTP_KEY, "0");
    rig.set_key(NTP_KEY, "1");
    assert_eq!(scripts(&rig).len(), 1);
    assert!(rig.finish(0, 0));
    assert_eq!(scripts(&rig), ["D40time stop", "D40time start"]);
    assert!(rig.finish(1, 0));
    assert_eq!(scripts(&rig).len(), 2);
    // Off, and on again while the stop runs: the start follows it, once.
    rig.set_key(NTP_KEY, "0");
    rig.set_key(NTP_KEY, "1");
    assert!(rig.finish(2, 0));
    assert_eq!(scripts(&rig)[2..], ["D40time stop", "D40time start"]);
    assert!(rig.finish(3, 0));
    assert_eq!(scripts(&rig).len(), 4);
}

#[test]
fn the_rtc_is_written_at_stop_while_ntp_is_on() {
    let rig = started();
    rig.write(FAKE_CLOCK, "1767268800000\n");
    rig.host.stop();
    assert_eq!(rig.read(FAKE_RTC), "2026-01-01 12:00:00\n");

    let rig = Rig::of(make(), "{}");
    rig.set(NTP_KEY, "0");
    rig.start();
    rig.write(FAKE_CLOCK, "1767268800000\n");
    rig.host.stop();
    assert!(!rig.exists(FAKE_RTC));
}

/// The RTC's own form has the weekday from Sunday and the day of the year from 0 too.
#[test]
fn the_rtcs_time_has_the_weekday_and_the_day_of_the_year() {
    let day = |days: i64| {
        let time = utc(days * 86400 + 86399);
        let at = (time.hour, time.minute, time.second);
        assert_eq!((at, time.summer), ((23, 59, 59), 0));
        let date = (time.year + 1900, time.month + 1, time.day);
        (date, time.weekday, time.yearday)
    };
    assert_eq!(day(0), ((1970, 1, 1), 4, 0));
    assert_eq!(day(11016), ((2000, 2, 29), 2, 59)); // a century with a leap day
    assert_eq!(day(20088), ((2024, 12, 31), 2, 365));
    assert_eq!(day(20454), ((2026, 1, 1), 4, 0));
    assert_eq!(day(-1), ((1969, 12, 31), 3, 364));
}
