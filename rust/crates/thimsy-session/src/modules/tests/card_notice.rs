// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! CardNotice: one wrong_table notice for each time a card or drive that volumes.json names in wrong_table is put in.
//! Which disks are named is the volume policy's. And the notice for an NTFS drive that is read-only for what Windows
//! left on it (CU-DRIVERS-4).

use std::cell::Cell;
use std::rc::Rc;

use crate::core::host::ModuleHost;
use crate::core::usb_gadget::{VOLUMES_JSON, VOLUMES_SERIAL_KEY};
use crate::modules::battery::{TOAST_KEY, notice_json};
use crate::modules::card_notice::*;
use crate::testing::{FakeServices, Rig, text};

const TOAST: &str = "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
const NOTHING: &str = r#"{"version": 1, "volumes": []}"#;
const CARD: &str = r#"{"version": 1, "volumes": [], "wrong_table": ["mmcblk2"]}"#;
const CARD_AND_USB: &str = r#"{"version": 1, "volumes": [], "wrong_table": ["mmcblk2", "sda"]}"#;

/// A USB drive that is mounted read-only for this reason.
fn read_only(why: &str) -> String {
    let id = r#""dev": "/dev/sda1", "id": "01D7A5B2C3E4F506""#;
    let state = r#""state": "mounted", "read_only": true"#;
    format!(r#"{{"version": 1, "volumes": [{{{id}, {state}, "read_only_why": "{why}"}}]}}"#)
}

struct Session {
    rig: Rig,
    serial: Cell<u32>,
}

impl std::ops::Deref for Session {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

impl Session {
    /// Started, with the folder that the session makes.
    fn new() -> Self {
        let services = FakeServices::new("{}", "");
        services.write("/run/thimsy/session/x", "");
        let session = Self {
            rig: Rig::new(vec![make()], services),
            serial: Cell::new(0),
        };
        session.start();
        session
    }

    /// The next session, over the same files and keys.
    fn again(self) -> Self {
        self.host.stop();
        let next = Self {
            rig: Rig {
                services: Rc::clone(&self.services),
                host: Rc::new(ModuleHost::new(vec![make()])),
            },
            serial: self.serial.clone(),
        };
        next.start();
        next
    }

    /// The session writes the list of its volumes.
    fn publish(&self, volumes: &str) {
        self.write(VOLUMES_JSON, volumes);
        self.serial.set(self.serial.get() + 1);
        self.set_key(VOLUMES_SERIAL_KEY, &self.serial.get().to_string());
    }

    /// It does, and the list stays as it is.
    fn settle(&self, volumes: &str) {
        self.publish(volumes);
        self.advance(STILL);
    }

    fn notices(&self) -> String {
        self.value(TOAST_KEY)
    }

    #[track_caller]
    fn banner(&self, generation: i64, notice: &str) {
        let json = text(notice_json(generation, notice, "", 10000));
        assert_eq!(self.read(TOAST), json);
    }
}

#[test]
fn says_it_once_for_a_card_that_is_put_in() {
    let session = Session::new();
    assert!(session.running("CardNotice"));
    session.settle(NOTHING);
    assert_eq!(session.notices(), "");
    session.publish(CARD);
    session.advance(STILL - 1);
    assert_eq!(session.notices(), "");
    session.advance(1);
    assert_eq!(session.notices(), "1");
    session.banner(1, "wrong_table");
    // The list changes for something else while the card stays in.
    session.publish(
        r#"{"version": 1, "volumes": [{"id": "9602-C755", "state": "mounted"}], "wrong_table": ["mmcblk2"]}"#,
    );
    session.advance(60000);
    assert_eq!(session.notices(), "1");
}

#[test]
fn a_drive_that_turns_up_a_moment_later_makes_it_nothing() {
    let session = Session::new();
    session.publish(CARD); // the left-over partition is announced first
    session.advance(1500);
    session.publish(r#"{"version": 1, "volumes": [{"id": "9602-C755", "state": "mounted"}]}"#);
    session.advance(60000);
    assert_eq!(session.notices(), "");
}

#[test]
fn put_in_again_says_it_again() {
    let session = Session::new();
    session.settle(CARD);
    session.set(SHOWN_KEY, "1"); // Nano showed it
    session.settle(NOTHING);
    assert_eq!(session.notices(), "1"); // and may still be showing it
    session.settle(CARD);
    assert_eq!(session.notices(), "2");
}

#[test]
fn two_at_once_are_one_notice_and_a_second_later_is_another() {
    let both = Session::new();
    both.settle(CARD_AND_USB);
    assert_eq!(both.notices(), "1");

    let later = Session::new();
    later.settle(CARD);
    later.settle(CARD_AND_USB);
    assert_eq!(later.notices(), "2");
    later.settle(CARD); // the USB drive is out, the card is still the one told of
    assert_eq!(later.notices(), "2");
}

#[test]
fn a_session_started_again_does_not_repeat_it() {
    let session = Session::new();
    session.settle(CARD);
    assert_eq!(session.notices(), "1");
    assert_eq!(session.read(TOLD_FILE), "mmcblk2\n");
    let session = session.again();
    session.publish(NOTHING); // before its scan, in the same turn of the session's loop
    session.publish(CARD);
    session.advance(60000);
    assert_eq!(session.notices(), "1");
    session.settle(CARD_AND_USB); // a drive put in since is still told of
    assert_eq!(session.notices(), "2");
}

#[test]
fn an_ntfs_drive_that_is_read_only_says_why_once() {
    let reasons = [
        ("unclean", "drive_unclean"),
        ("hibernated", "drive_hibernated"),
    ];
    for (why, notice) in reasons {
        let drive = read_only(why);
        let session = Session::new();
        session.settle(&drive);
        assert_eq!(session.notices(), "1");
        session.banner(1, notice);
        session.set(SHOWN_KEY, "1");
        let session = session.again(); // a session started again does not repeat it
        session.publish(&drive);
        session.advance(60000);
        assert_eq!(session.notices(), "1");
        session.settle(NOTHING); // taken out, and put in again
        assert_eq!(session.notices(), "1");
        session.settle(&drive);
        assert_eq!(session.notices(), "2");
    }
}

#[test]
fn a_read_only_drive_with_no_reason_or_not_mounted_says_nothing() {
    let session = Session::new();
    // A stick with a write-protect switch, a reason this build does not know, and a drive that did not mount.
    for about in [
        r#""state": "mounted", "read_only": true"#,
        r#""state": "mounted", "read_only": true, "read_only_why": "else""#,
        r#""state": "mount_failed", "read_only": true, "read_only_why": "unclean""#,
    ] {
        let volume = format!(r#"{{"dev": "/dev/sda1", {about}}}"#);
        session.publish(&format!(r#"{{"version": 1, "volumes": [{volume}]}}"#));
        session.advance(60000);
        assert_eq!(session.notices(), "", "{about}");
    }
}

#[test]
fn a_read_only_drive_nobody_was_told_of_goes_with_its_notice() {
    let session = Session::new();
    session.settle(&read_only("unclean"));
    session.settle(NOTHING);
    assert_eq!(session.notices(), "1|hide");
}

#[test]
fn a_wrong_table_and_a_read_only_drive_are_said_one_after_the_other() {
    let session = Session::new();
    let mut both = read_only("unclean");
    both.insert_str(both.len() - 1, r#", "wrong_table": ["mmcblk2"]"#);
    session.settle(&both);
    session.banner(1, "wrong_table");
    session.advance(SHOWN - 1);
    assert_eq!(session.notices(), "1");
    session.advance(1);
    session.banner(2, "drive_unclean");
}

/// Written while no Nano looked (a game was starting): the home would find it at its next start.
#[test]
fn one_that_nobody_saw_goes_with_its_card() {
    let session = Session::new();
    session.settle(CARD_AND_USB);
    session.settle(CARD);
    assert_eq!(session.notices(), "1"); // one of the two is still in
    let session = session.again(); // also when the session was started again meanwhile
    session.settle(NOTHING);
    assert_eq!(session.notices(), "1|hide");
    session.settle(CARD);
    assert_eq!(session.notices(), "2");
}

#[test]
fn another_notice_written_since_stays() {
    let session = Session::new();
    session.settle(CARD);
    session.write(TOAST, notice_json(2, "battery_low", "20", 4000));
    session.set(TOAST_KEY, "2");
    session.settle(NOTHING);
    assert_eq!(session.notices(), "2");
}

#[test]
fn nothing_from_a_list_that_is_missing_or_broken() {
    let session = Session::new();
    session.set_key(VOLUMES_SERIAL_KEY, "900001");
    session.advance(STILL);
    session.settle("{\"wrong_table\": [");
    assert_eq!(session.notices(), "");
}
