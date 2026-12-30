// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! USB file transfer's rules (mtp_plan.md M4): the cable from extcon and the UDC, device.json's gadget block, the
//! sixteen slots and which drive takes which, the messages a slot change needs, umtprd.conf, the hashed serial, and the
//! connection's life: after Nano's first frame, one responder per connection, the bind window, the back-off, unplug,
//! chargers and sleep.

use thimsy_base::json::{self, Value};

use crate::core::usb_gadget::*;
use crate::core::{Ms, NEVER};
use crate::testing::text;
use thimsy_base::users::{GID_NANO, UID_NANO};

const NONE_REPLACED: [bool; SLOT_COUNT] = [false; SLOT_COUNT];

fn parsed(text: &str) -> Value {
    json::parse(text.as_bytes(), Default::default()).expect(text)
}

fn gadget(text: &str) -> Result<Gadget, String> {
    gadget_from(&parsed(text))
}

/// volumes.json's entry of a mounted drive.
fn volume(id: &str, kind: &str, boot: bool) -> String {
    volume_as(id, kind, boot, "mounted", false, "")
}

fn volume_as(id: &str, kind: &str, boot: bool, state: &str, ro: bool, owner: &str) -> String {
    let owner = match owner {
        "" => String::new(),
        owner => format!(r#","ownership":"{owner}""#),
    };
    format!(
        r#"{{"id":"{id}","state":"{state}","path":"/storage/{id}","kind":"{kind}","boot_disk":{boot},"read_only":{ro}{owner}}}"#
    )
}

fn owned_by(id: &str, owner: &str) -> String {
    volume_as(id, "usb", false, "mounted", false, owner)
}

fn drives(volumes: &[String]) -> Vec<Drive> {
    let list = volumes.join(",");
    mounted_drives(&parsed(&format!(r#"{{"version":1,"volumes":[{list}]}}"#)))
}

fn update(table: &mut SlotTable, volumes: &[String]) -> Vec<SlotChange> {
    table.update(&drives(volumes), &NONE_REPLACED).0
}

fn id_at(table: &SlotTable, slot: usize) -> String {
    table.at(slot).map_or_else(String::new, |f| text(&f.id))
}

fn id_of(fill: &Option<SlotFill>) -> String {
    fill.as_ref().map_or_else(String::new, |f| text(&f.id))
}

fn generation(fill: Option<&SlotFill>) -> u64 {
    fill.map_or(0, |f| f.generation)
}

fn read_only(table: &SlotTable, slot: usize) -> bool {
    table.at(slot).is_some_and(|f| f.read_only)
}

#[test]
fn extcon_lines() {
    for (state, cable) in [
        ("USB=1\nUSB-HOST=0\nSDP=1\nCDP=0\nDCP=0\n", Some(Cable::Sdp)),
        ("USB=1\nCDP=1\n", Some(Cable::Cdp)),
        ("USB=0\nDCP=1\n", Some(Cable::Dcp)), // a charger, whatever else is set
        ("USB=1\n", Some(Cable::Sdp)),        // a PHY that reports USB alone
        ("USB=0\nUSB-HOST=0\nSDP=0\n", Some(Cable::None)),
        // Not the device port's: a jack, the host port's.
        ("HEADPHONE=1\nMICROPHONE=0\n", None),
        ("USB-HOST=1\n", None),
        ("", None),
    ] {
        assert_eq!(extcon_cable(state.as_bytes()), cable, "{state}");
    }
    assert!(Cable::Sdp.is_computer());
    assert!(Cable::Cdp.is_computer());
    assert!(!Cable::Dcp.is_computer());
    assert!(!Cable::None.is_computer());
}

#[test]
fn the_udc_state() {
    assert_eq!(udc_cable(b"not attached\n"), Cable::None);
    assert_eq!(udc_cable(b""), Cable::None);
    assert_eq!(udc_cable(b"powered"), Cable::Sdp);
    assert_eq!(udc_cable(b"configured\n"), Cable::Sdp);
}

#[test]
fn the_gadget_block() {
    let g = gadget(
        r#"{"usb":{"gadget":{"udc":"fcc00000.usb","role":"peripheral","cable":"extcon","max_speed":"high-speed"}}}"#,
    )
    .expect("a gadget");
    assert_eq!(g.udc, "fcc00000.usb");
    assert_eq!(g.cable, CableSource::Extcon);
    assert_eq!(g.max_speed, "high-speed");
    // The schema's defaults.
    let g = gadget(r#"{"usb":{"gadget":{"udc":"musb-hdrc.2.auto"}}}"#).expect("a gadget");
    assert_eq!(g.cable, CableSource::Extcon);
    assert_eq!(g.max_speed, "high-speed");

    let why = |text: &str| gadget(text).expect_err(text);
    assert!(why("{}").contains("no usb.gadget"));
    why(r#"{"usb":{"gadget":{"udc":"../../x"}}}"#);
    why(r#"{"usb":{"gadget":{}}}"#);
    assert!(why(r#"{"usb":{"gadget":{"udc":"a.usb","role":"host"}}}"#).contains("only peripheral"));
    why(r#"{"usb":{"gadget":{"udc":"a.usb","cable":"typec"}}}"#);
    why(r#"{"usb":{"gadget":{"udc":"a.usb","max_speed":"warp"}}}"#);
}

#[test]
fn sixteen_fixed_slots() {
    assert_eq!(SLOTS.len(), 16);
    assert_eq!(SLOTS[0].name, "Game card");
    assert_eq!(slot_path(0), "/run/thimsy/mtp/game");
    assert_eq!(SLOTS[1].name, "SD card");
    assert_eq!(SLOTS[4].name, "SD card 4");
    assert_eq!(SLOTS[5].name, "USB drive 1");
    assert_eq!(slot_path(15), "/run/thimsy/mtp/usb11");
    let count = |kind| SLOTS.iter().filter(|s| s.kind == kind).count();
    assert_eq!(count(SlotKind::Sd), 4);
    assert_eq!(count(SlotKind::Usb), 11);
}

#[test]
fn only_mounted_drives_are_offered() {
    let d = drives(&[
        volume("AAAA-0001", "sd", true),
        volume_as("BBBB-0002", "sd", false, "checking", false, ""),
        volume_as("CCCC-0003", "usb", false, "ejected", false, ""),
        volume_as("DDDD-0004", "usb", false, "duplicate", false, ""),
        volume("", "usb", false),
    ]);
    assert_eq!(d.len(), 1);
    assert_eq!(text(&d[0].id), "AAAA-0001");
    assert_eq!(d[0].slot_kind(), SlotKind::Game);
    // A path outside /storage is never bound.
    let bad = parsed(r#"{"volumes":[{"id":"X","state":"mounted","path":"/etc"}]}"#);
    assert!(mounted_drives(&bad).is_empty());
}

#[test]
fn a_drives_block_device_is_read_from_volumes_json() {
    let d = mounted_drives(&parsed(
        r#"{"volumes":[{"id":"A","state":"mounted","path":"/storage/A","dev":"/dev/mmcblk1p6"},
            {"id":"B","state":"mounted","path":"/storage/B","dev":"/dev/../etc/x"},
            {"id":"C","state":"mounted","path":"/storage/C"}]}"#,
    ));
    let devices: Vec<_> = d.iter().map(|d| text(&d.dev)).collect();
    assert_eq!(devices, ["/dev/mmcblk1p6", "", ""]);
}

#[test]
fn each_kind_takes_the_lowest_free_slot_and_keeps_it() {
    let mut t = SlotTable::default();
    let (ch, unplaced) = t.update(
        &drives(&[
            volume("G", "sd", true),
            volume("S1", "sd", false),
            volume("S2", "sd", false),
            volume("U1", "usb", false),
            volume("V1", "virtio", false),
        ]),
        &NONE_REPLACED,
    );
    assert!(unplaced.is_empty());
    assert_eq!(ch.len(), 5);
    assert_eq!(id_at(&t, 0), "G");
    assert_eq!(id_at(&t, 1), "S1");
    assert_eq!(id_at(&t, 2), "S2");
    assert_eq!(id_at(&t, 5), "U1");
    assert_eq!(id_at(&t, 6), "V1");
    let u1 = generation(t.at(5));

    // U1 stays; S1 goes; a new USB drive takes usb3 (usb1 and usb2 are taken).
    let ch = update(
        &mut t,
        &[
            volume("G", "sd", true),
            volume("S2", "sd", false),
            volume("U1", "usb", false),
            volume("V1", "virtio", false),
            volume("U2", "usb", false),
        ],
    );
    assert_eq!(ch.len(), 2);
    assert_eq!(ch[0].slot, 1); // the emptying first
    assert_eq!(id_of(&ch[0].before), "S1");
    assert!(ch[0].after.is_none());
    assert_eq!(ch[1].slot, 7);
    assert_eq!(id_of(&ch[1].after), "U2");
    assert_eq!(generation(t.at(5)), u1);
    assert!(t.at(1).is_none());

    // A new SD partition fills the freed "SD card" slot.
    let ch = update(
        &mut t,
        &[
            volume("G", "sd", true),
            volume("S2", "sd", false),
            volume("S3", "sd", false),
            volume("U1", "usb", false),
            volume("V1", "virtio", false),
            volume("U2", "usb", false),
        ],
    );
    assert_eq!(ch.len(), 1);
    assert_eq!(ch[0].slot, 1);
    assert_eq!(id_of(&ch[0].after), "S3");
}

#[test]
fn a_full_kind_leaves_the_drive_out() {
    let mut t = SlotTable::default();
    let mut volumes: Vec<_> = (0..12)
        .map(|i| volume(&format!("U{i}"), "usb", false))
        .collect();
    let (_, unplaced) = t.update(&drives(&volumes), &NONE_REPLACED);
    assert_eq!(unplaced, [b"U11"]);
    // U3 goes: the waiting drive takes its slot (usb4).
    volumes.remove(3);
    let (ch, unplaced) = t.update(&drives(&volumes), &NONE_REPLACED);
    assert!(unplaced.is_empty());
    assert_eq!(ch.len(), 1); // one change: the slot went from U3 to U11
    assert_eq!(ch[0].slot, 8);
    assert_eq!(id_of(&ch[0].before), "U3");
    assert_eq!(id_of(&ch[0].after), "U11");
}

#[test]
fn a_remounted_drive_is_a_new_filling() {
    let mut t = SlotTable::default();
    update(&mut t, &[volume("U", "usb", false)]);
    let first = generation(t.at(5));
    // Now read-only.
    let ch = update(&mut t, &[volume_as("U", "usb", false, "mounted", true, "")]);
    assert_eq!(ch.len(), 1);
    assert_eq!(generation(ch[0].before.as_ref()), first);
    assert_ne!(generation(ch[0].after.as_ref()), first);
    assert!(read_only(&t, 5));
}

/// A card pulled and put in again unseen reads the same in volumes.json; its new mount is a new filling in the same
/// slot, and the other drives keep theirs.
#[test]
fn a_drive_mounted_anew_at_the_same_path_is_a_new_filling() {
    let mut t = SlotTable::default();
    let d = drives(&[volume("G", "sd", true), volume("S", "sd", false)]);
    t.update(&d, &NONE_REPLACED);
    let (game, card) = (generation(t.at(0)), generation(t.at(1)));
    let mut replaced = NONE_REPLACED;
    replaced[1] = true;
    let (ch, _) = t.update(&d, &replaced);
    assert_eq!(ch.len(), 1);
    assert_eq!(ch[0].slot, 1);
    assert_eq!(generation(ch[0].before.as_ref()), card);
    assert_eq!(id_of(&ch[0].after), "S");
    assert_ne!(generation(ch[0].after.as_ref()), card);
    assert_eq!(generation(t.at(0)), game);
}

/// OA-29: an ext4 drive the session mounted read-only for nano (no decision yet, declined, or a filesystem that went
/// read-only) has "read_only" false in volumes.json, since the device is writable. Its slot was writable all the same:
/// the bind's remount set no read-only flag.
#[test]
fn a_drive_read_only_for_nano_is_read_only_for_the_computer() {
    let d = drives(&[
        owned_by("A", "needs_decision"),
        owned_by("B", "declined"),
        owned_by("C", "fs_error"),
        owned_by("D", "nano"),
        owned_by("E", "idmapped"),
        volume("F", "usb", false),
        volume_as("G", "usb", false, "mounted", true, ""),
    ]);
    let read: Vec<_> = d.iter().map(|d| d.read_only).collect();
    assert_eq!(read, [true, true, true, false, false, false, true]);

    // take-ownership makes it writable for Nano: a new filling, so the slot is bound again writable.
    let mut t = SlotTable::default();
    update(&mut t, &[owned_by("A", "needs_decision")]);
    assert!(read_only(&t, 5));
    let first = generation(t.at(5));
    let ch = update(&mut t, &[owned_by("A", "nano")]);
    assert_eq!(ch.len(), 1);
    assert_ne!(generation(ch[0].after.as_ref()), first);
    assert!(!read_only(&t, 5));
}

#[test]
fn the_messages_a_slot_change_needs() {
    let game = volume("G", "sd", true);
    let mut t = SlotTable::default();
    update(&mut t, std::slice::from_ref(&game));
    let mut s = SlotSync::new(&t.generations());
    assert!(s.pending().is_empty());
    let one = |s: &SlotSync, text: &str| {
        let messages = s.pending();
        assert_eq!(messages.len(), 1);
        assert_eq!(messages[0].text, text);
        messages[0].clone()
    };

    update(&mut t, &[game.clone(), volume("U", "usb", false)]);
    s.want = t.generations();
    // Unquoted: uMTP compares the name with strcmp.
    let m = one(&s, "mount:USB drive 1");
    s.sent(&m);
    assert!(s.in_step());

    // Another drive in usb1.
    update(&mut t, &[game.clone(), volume("U2", "usb", false)]);
    s.want = t.generations();
    let m = one(&s, "unmount:USB drive 1");
    s.sent(&m);
    let m = one(&s, "mount:USB drive 1");
    s.sent(&m);
    assert!(s.in_step());

    update(&mut t, &[game]);
    s.want = t.generations();
    let m = one(&s, "unmount:USB drive 1");
    assert!(m.text.len() < 128); // uMTP's message size, with the NUL
}

#[test]
fn the_responder_config() {
    let mut filled = [false; SLOT_COUNT];
    filled[0] = true;
    filled[5] = true;
    let info = ConfInfo {
        product: b"Kris's \"ARC\" #1".into(),
        serial: "0123456789ABCDEF".into(),
        version: b"0.4.0".into(),
    };
    let conf = |info: &ConfInfo, filled: &[bool; SLOT_COUNT], read_only: &[bool; SLOT_COUNT]| {
        text(render_conf(info, filled, read_only))
    };
    let c = conf(&info, &filled, &[false; SLOT_COUNT]);
    for line in [
        "loop_on_disconnect 0\n",
        "storage \"/run/thimsy/mtp/game\" \"Game card\" \"rw,removable\"\n",
        "storage \"/run/thimsy/mtp/sd\" \"SD card\" \"rw,removable,notmounted\"\n",
        "storage \"/run/thimsy/mtp/usb1\" \"USB drive 1\" \"rw,removable\"\n",
        "storage \"/run/thimsy/mtp/usb11\" \"USB drive 11\" \"rw,removable,notmounted\"\n",
        "manufacturer \"Thimsy\"\n",
        "product \"Kris's ARC 1\"\n", // no quote or # in a value
        "serial \"0123456789ABCDEF\"\n",
        "firmware_version \"0.4.0\"\n",
        "usb_functionfs_mode 0x1\n",
        "usb_dev_path \"/run/thimsy/usb/ffs/ep0\"\n",
        "usb_epint_path \"/run/thimsy/usb/ffs/ep3\"\n",
        "usb_vendor_id 0x1D6B\n",
        "usb_product_id 0x0100\n",
    ] {
        assert!(c.contains(line), "{line}");
    }
    assert_eq!(c.matches("\nstorage ").count(), 16);
    // nano-144 mtpjam-4: no fsync per file.
    assert!(!c.contains("sync_when_close"));

    // A filled slot whose drive is read-only is offered read-only; the flag of an empty slot is not used (its line
    // stays as it was: the drive that fills it later is not known yet).
    let mut read_only = [false; SLOT_COUNT];
    read_only[5] = true;
    read_only[6] = true;
    let r = conf(&info, &filled, &read_only);
    for line in [
        "storage \"/run/thimsy/mtp/game\" \"Game card\" \"rw,removable\"\n",
        "storage \"/run/thimsy/mtp/usb1\" \"USB drive 1\" \"ro,removable\"\n",
        "storage \"/run/thimsy/mtp/usb2\" \"USB drive 2\" \"rw,removable,notmounted\"\n",
    ] {
        assert!(r.contains(line), "{line}");
    }

    let none = [false; SLOT_COUNT];
    let bare = conf(&ConfInfo::default(), &none, &none);
    assert!(bare.contains("product \"Thimsy\"\n"));
    assert!(!bare.contains("serial \""));
}

/// The responder runs as Nano's user, so Nano's transfer watch can read its threads' io counts (/proc shows them to the
/// same user only) and FunctionFS's files must be that user's.
#[test]
fn function_fs_is_mounted_for_the_responders_user() {
    const { assert!(RUN_AS_NANO) };
    assert_eq!(ffs_mount_data(true, 1000, 1000), "uid=1000,gid=1000");
    let data = ffs_mount_data(RUN_AS_NANO, UID_NANO, GID_NANO);
    assert_eq!(data, "uid=1000,gid=1000");
    assert_eq!(ffs_mount_data(false, 1000, 1000), ""); // root's: the kernel's defaults
}

#[test]
fn strings_fit_umtps_parser() {
    assert_eq!(conf_string(b"a\"b#c\nd\te"), b"abcde");
    assert_eq!(conf_string(b""), b"");
    let cut = conf_string("é".repeat(70).as_bytes()); // two bytes each
    assert!(cut.len() <= 126);
    assert_eq!(cut.len() % 2, 0); // cut at a whole character
}

#[test]
fn the_serial_is_a_hash() {
    let a = serial_for(b"c3d9b8674f4b94f6\n");
    assert_eq!(a.len(), 16);
    let hex = |c: u8| c.is_ascii_digit() || (b'A'..=b'F').contains(&c);
    assert!(a.bytes().all(hex));
    assert_eq!(a, serial_for(b"c3d9b8674f4b94f6\0")); // the device tree's NUL
    assert_ne!(a, serial_for(b"c3d9b8674f4b94f7"));
    assert!(!a.contains("c3d9"));
    // Written out: another value makes every unit new to its computers.
    assert_eq!(a, "F01D8ECA70FDE889");
    assert_eq!(serial_for(b""), "");
    assert_eq!(serial_for(b" \n"), "");
}

#[test]
fn the_back_off() {
    assert_eq!(retry_delay(1), 1000);
    assert_eq!(retry_delay(2), 2000);
    assert_eq!(retry_delay(3), 5000);
    assert_eq!(retry_delay(4), 10000);
    assert_eq!(retry_delay(5), 30000);
    assert_eq!(retry_delay(40), 30000);
}

/// A connection with the cable from extcon, or `from_udc`, for which Nano has drawn at 0.
fn ready(from_udc: bool) -> Connection {
    let mut c = Connection::new(true, from_udc);
    c.set_ready(0);
    c
}

/// A connection driven to "connected", and the time then.
fn up() -> (Connection, Ms) {
    let mut c = Connection::new(true, false);
    c.set_ready(1000);
    c.set_cable(Cable::Sdp, 1000);
    assert_eq!(c.take(), [Act::StartResponder]);
    c.started(Some(500), 1000);
    let t = 1000 + BIND_FIRST_MS;
    c.tick(t);
    assert_eq!(c.take(), [Act::Bind]);
    c.bind_done(BindResult::Ok, t);
    c.set_udc_state(b"configured\n");
    assert_eq!(c.state(), "connected");
    (c, t)
}

#[test]
fn nothing_before_nanos_first_frame() {
    let mut c = Connection::new(true, false);
    c.set_cable(Cable::Sdp, 0);
    assert!(c.take().is_empty());
    assert_eq!(c.state(), "connecting"); // due once Nano has drawn
    c.set_ready(10);
    assert_eq!(c.take(), [Act::StartResponder]);

    // No gadget: never.
    let mut none = Connection::new(false, false);
    none.set_ready(0);
    none.set_cable(Cable::Sdp, 0);
    assert!(none.take().is_empty());
}

#[test]
fn one_responder_then_the_bind_is_retried_while_busy() {
    let mut c = ready(false);
    assert_eq!(c.state(), "unplugged");
    c.set_cable(Cable::Cdp, 1000);
    assert_eq!(c.take(), [Act::StartResponder]);
    c.started(Some(500), 1000);
    assert_eq!(c.responder(), Some(500));
    assert_eq!(c.next_deadline(), 1000 + BIND_FIRST_MS);
    c.tick(1050);
    assert!(c.take().is_empty());
    c.tick(1100);
    assert_eq!(c.take(), [Act::Bind]);
    c.bind_done(BindResult::Busy, 1100); // umtprd has not written its descriptors yet
    assert_eq!(c.next_deadline(), 1200);
    c.tick(1200);
    assert_eq!(c.take(), [Act::Bind]);
    c.bind_done(BindResult::Ok, 1200);
    assert_eq!(c.state(), "connecting");
    c.set_udc_state(b"addressed");
    assert_eq!(c.state(), "connecting");
    c.set_udc_state(b"configured");
    assert_eq!(c.state(), "connected");
    assert!(c.configured());
    c.set_udc_state(b"suspended"); // the computer sleeps: no messages until it is back
    assert!(!c.configured());
}

#[test]
fn a_bind_that_never_takes_fails() {
    let mut c = ready(false);
    c.set_cable(Cable::Sdp, 0);
    c.take();
    c.started(Some(500), 0);
    let mut t = BIND_FIRST_MS;
    while t < BIND_WINDOW_MS {
        c.tick(t);
        assert_eq!(c.take(), [Act::Bind]);
        c.bind_done(BindResult::Busy, t);
        t += BIND_RETRY_MS;
    }
    c.tick(t);
    c.take();
    c.bind_done(BindResult::Busy, t);
    assert_eq!(c.take(), [Act::StopResponder]); // never bound: nothing to unbind
    assert_eq!(c.state(), "failed:bind");
    assert_eq!(c.responder(), None);
    // Tried again after the back-off.
    c.tick(t + 999);
    assert!(c.take().is_empty());
    c.tick(t + 1000);
    assert_eq!(c.take(), [Act::StartResponder]);
}

#[test]
fn unplug_and_chargers() {
    let (mut c, t) = up();
    c.set_cable(Cable::None, t);
    let ended = [Act::Unbind, Act::StopResponder, Act::BumpSerial];
    assert_eq!(c.take(), ended);
    assert_eq!(c.state(), "unplugged");
    assert_eq!(c.responder(), None);
    c.set_cable(Cable::Dcp, t);
    assert!(c.take().is_empty());
    assert_eq!(c.state(), "charger");
    c.set_cable(Cable::Sdp, t);
    assert_eq!(c.take(), [Act::StartResponder]); // a fresh responder per connection
}

#[test]
fn a_responder_that_ends_is_started_again() {
    let (mut c, t) = up();
    c.exited(499, t); // not ours
    assert!(c.take().is_empty());
    c.exited(500, t);
    assert_eq!(c.take(), [Act::Unbind, Act::BumpSerial]);
    assert_eq!(c.state(), "failed:responder");
    c.tick(t + retry_delay(1));
    assert_eq!(c.take(), [Act::StartResponder]);
    c.started(None, t + retry_delay(1)); // it could not even start
    assert_eq!(c.state(), "failed:start");
    assert_eq!(c.next_deadline(), t + retry_delay(1) + retry_delay(2));
}

/// The likeliest failure on a new unit: the responder ends at its start, or the kernel refuses the bind.
#[test]
fn a_failure_before_the_bind_is_tried_again_too() {
    let mut c = ready(false);
    c.set_cable(Cable::Sdp, 0);
    c.take();
    c.started(Some(500), 0);
    c.exited(500, 50); // never bound: nothing to unbind, no connection to report
    assert!(c.take().is_empty());
    assert_eq!(c.state(), "failed:responder");
    c.tick(50 + retry_delay(1));
    assert_eq!(c.take(), [Act::StartResponder]);

    c.started(Some(501), 2000);
    c.tick(2000 + BIND_FIRST_MS);
    assert_eq!(c.take(), [Act::Bind]);
    c.bind_done(BindResult::Error, 2100);
    assert_eq!(c.take(), [Act::StopResponder]);
    assert_eq!(c.state(), "failed:bind");
    assert_eq!(c.next_deadline(), 2100 + retry_delay(2));

    // Unplugged and plugged in again: tried at once, and the back-off starts over.
    c.set_cable(Cable::None, 2200);
    assert_eq!(c.state(), "unplugged");
    assert_eq!(c.next_deadline(), NEVER);
    c.set_cable(Cable::Sdp, 2300);
    assert_eq!(c.take(), [Act::StartResponder]);
    c.started(None, 2300);
    assert_eq!(c.state(), "failed:start");
    assert_eq!(c.next_deadline(), 2300 + retry_delay(1));
}

#[test]
fn transfer_on_retries_a_failure_now_and_keeps_a_connection() {
    let (mut c, t) = up();
    c.transfer_on(t); // Nano's row, or Nano started again: the computer keeps its session
    assert!(c.take().is_empty());
    assert_eq!(c.state(), "connected");
    c.exited(500, t);
    c.take();
    c.transfer_on(t + 10);
    assert_eq!(c.take(), [Act::StartResponder]);
}

#[test]
fn sleep_ends_the_connection_and_wake_starts_another() {
    let (mut c, t) = up();
    c.sleep();
    let ended = [Act::Unbind, Act::StopResponder, Act::BumpSerial];
    assert_eq!(c.take(), ended);
    assert!(!c.active());
    c.set_cable(Cable::Sdp, t); // nothing starts while asleep
    assert!(c.take().is_empty());
    c.wake(t + 5000);
    assert_eq!(c.take(), [Act::StartResponder]);
}

#[test]
fn the_sessions_stop_ends_it() {
    let (mut c, t) = up();
    c.stop();
    let ended = [Act::Unbind, Act::StopResponder, Act::BumpSerial];
    assert_eq!(c.take(), ended);
    c.set_cable(Cable::Sdp, t);
    assert!(c.take().is_empty());
}

#[test]
fn a_long_connection_resets_the_back_off() {
    let (mut c, t) = up();
    c.exited(500, t + 10); // a quick failure: first back-off
    c.take();
    let t = t + 10 + retry_delay(1);
    c.tick(t);
    c.take();
    c.started(Some(501), t);
    c.tick(t + BIND_FIRST_MS);
    c.take();
    c.bind_done(BindResult::Ok, t + BIND_FIRST_MS);
    let end = t + BIND_FIRST_MS + STEADY_MS;
    c.exited(501, end); // after a minute: the back-off starts over
    c.take();
    assert_eq!(c.next_deadline(), end + retry_delay(1));
}

// ---- What a session that restarts finds (W40-D8d) -------------------------------------------------------------------

fn drive(id: &str, kind: &str, boot_disk: bool, read_only: bool) -> Drive {
    Drive {
        id: id.into(),
        path: format!("/storage/{id}").into(),
        kind: kind.into(),
        boot_disk,
        read_only,
        dev: Vec::new(),
    }
}

#[test]
fn render_and_parse() {
    let mut t = SlotTable::default();
    let card = drive("9602-C755", "sd", true, false);
    let stick = drive("AAAA-0001", "usb", false, true);
    t.update(&[card, stick], &NONE_REPLACED);
    let mut bound = [0; SLOT_COUNT];
    let mut have = [0; SLOT_COUNT];
    bound[0] = generation(t.at(0));
    bound[5] = generation(t.at(5));
    have[0] = bound[0]; // shown
    have[2] = 77; // a drive no longer bound, still shown
    let kept = render_kept(&t, &bound, &have);
    assert_eq!(
        text(&kept),
        "0\t1\tsame\t0\t9602-C755\t/storage/9602-C755\n\
         2\t0\tstale\t0\t-\t-\n\
         5\t1\tnone\t1\tAAAA-0001\t/storage/AAAA-0001\n"
    );
    let k = parse_kept(&kept);
    assert_eq!(k.len(), 3);
    assert_eq!(k[0].slot, 0);
    assert!(k[0].bound);
    assert_eq!(k[0].shown, Shown::Same);
    assert_eq!(k[0].id, b"9602-C755");
    assert!(!k[1].bound);
    assert_eq!(k[1].shown, Shown::Stale);
    assert!(k[2].read_only);
    assert_eq!(k[2].shown, Shown::None);
    assert_eq!(k[2].path, b"/storage/AAAA-0001");
}

#[test]
fn bad_lines_are_left_out() {
    let lines = [
        "16\t1\tsame\t0\tX\t/storage/X",     // no such slot
        "1\t1\tsame\t0\tX\t/data/X",         // outside /storage
        "1\t1\tsame\t0\tX\t/storage/../etc", // climbs out
        "1\t2\tsame\t0\tX\t/storage/X",      // bound is 0 or 1
        "1\t1\tmaybe\t0\tX\t/storage/X",     // shown is none, same or stale
        "2\t0\tnone\t0\t-\t-",               // nothing to keep
        "x\t1\tsame\t0\tX\t/storage/X",
        "3\t1\tsame\t0\tX",             // a field short
        "4\t1\tsame\t0\tY\t/storage/Y", // no newline at the end: still a line
    ];
    let k = parse_kept(lines.join("\n").as_bytes());
    assert_eq!(k.len(), 1);
    assert_eq!(k[0].slot, 4);
    assert_eq!(k[0].id, b"Y");
}

#[test]
fn seed_gives_new_generations_and_slot_of_finds_the_drive() {
    let mut t = SlotTable::default();
    let g = t.seed(5, b"AAAA-0001", b"/storage/AAAA-0001", false);
    assert_ne!(g, 0);
    assert_eq!(t.slot_of(b"AAAA-0001"), Some(5));
    assert_eq!(t.slot_of(b"nope"), None);
    // A drive that is still mounted keeps the seeded slot.
    let stick = drive("AAAA-0001", "usb", false, false);
    let other = drive("BBBB-0002", "usb", false, false);
    let (c, _) = t.update(&[other, stick], &NONE_REPLACED);
    assert_eq!(c.len(), 1);
    assert_eq!(c[0].slot, 6);
    assert_eq!(generation(t.at(5)), g);
}

#[test]
fn an_adopted_connection_is_up() {
    let mut c = Connection::new(true, false);
    c.adopt(4242, 1000);
    assert_eq!(c.responder(), Some(4242));
    assert!(c.take().is_empty());
    assert_eq!(c.state(), "connecting");
    c.set_udc_state(b"configured");
    assert_eq!(c.state(), "connected");
    c.set_cable(Cable::Sdp, 1000);
    assert!(c.take().is_empty()); // kept
    c.set_cable(Cable::None, 1100);
    let ended = [Act::Unbind, Act::StopResponder, Act::BumpSerial];
    assert_eq!(c.take(), ended);
    let mut unsupported = Connection::new(false, false);
    unsupported.adopt(4242, 1000);
    assert_eq!(unsupported.responder(), None);
}

#[test]
fn the_extcon_that_shows_a_cable_is_the_one_read() {
    let host_port = "USB=0\nUSB-HOST=1\n";
    let device_port = "USB=1\nUSB-HOST=0\nSDP=1\n";
    let pick = |states: &[&str]| text(pick_extcon(states));
    // The host port's is listed first and has a USB line: the first one alone would hide the cable.
    assert_eq!(
        pick(&["HEADPHONE=1\n", host_port, device_port]),
        device_port
    );
    assert_eq!(pick(&[device_port, host_port]), device_port);
    // No cable anywhere: the first with a USB device-side line.
    let none = ["HEADPHONE=1\n", host_port, "USB=0\nSDP=0\n"];
    assert_eq!(pick(&none), host_port);
    assert_eq!(pick(&["HEADPHONE=1\n", "USB-HOST=1\n"]), "");
    assert_eq!(pick(&[]), "");
}

/// usb.gadget.cable "udc": the UDC reads "not attached" until a gadget is bound, so the gadget is bound first and the
/// cable is read after.
#[test]
fn a_udc_cable_source_binds_before_any_cable() {
    let mut c = Connection::new(true, true);
    c.set_cable(udc_cable(b"not attached"), 0);
    assert!(c.take().is_empty()); // not before Nano's first frame
    assert_eq!(c.state(), "unplugged");
    c.set_ready(10);
    assert_eq!(c.take(), [Act::StartResponder]);
    assert_eq!(c.state(), "unplugged");
    c.started(Some(500), 10);
    c.set_cable(udc_cable(b"not attached"), 50); // the poll, still nothing bound
    assert!(c.take().is_empty());
    c.tick(10 + BIND_FIRST_MS);
    assert_eq!(c.take(), [Act::Bind]);
    c.bind_done(BindResult::Ok, 110);
    // Bound and waiting: nothing ends it, however long.
    c.set_cable(udc_cable(b"not attached"), 5000);
    c.set_udc_state(b"not attached");
    c.tick(5000);
    assert!(c.take().is_empty());
    assert_eq!(c.state(), "unplugged");
    assert_eq!(c.responder(), Some(500));
    // A computer.
    c.set_cable(udc_cable(b"powered"), 6000);
    c.set_udc_state(b"powered");
    assert_eq!(c.state(), "connecting");
    c.set_cable(udc_cable(b"configured"), 7000);
    c.set_udc_state(b"configured");
    assert_eq!(c.state(), "connected");
    assert!(c.take().is_empty());
}

#[test]
fn a_udc_cable_source_starts_a_fresh_connection_after_a_host_left() {
    let mut c = ready(true);
    c.take();
    c.started(Some(500), 0);
    c.tick(BIND_FIRST_MS);
    c.take();
    c.bind_done(BindResult::Ok, BIND_FIRST_MS);
    c.set_cable(Cable::Sdp, 1000);
    c.set_udc_state(b"configured");
    assert_eq!(c.state(), "connected");
    // The host goes: the connection ends as at any unplug, and the next responder waits until the old one has had its
    // second to close ep0.
    c.set_cable(udc_cable(b"not attached"), 2000);
    let ended = [Act::Unbind, Act::StopResponder, Act::BumpSerial];
    assert_eq!(c.take(), ended);
    assert_eq!(c.state(), "unplugged");
    assert_eq!(c.next_deadline(), 2000 + UDC_RESTART_MS);
    c.set_cable(udc_cable(b"not attached"), 2500);
    assert!(c.take().is_empty());
    c.set_cable(udc_cable(b"not attached"), 2000 + UDC_RESTART_MS);
    assert_eq!(c.take(), [Act::StartResponder]);
    // That one, never seen by a host, ends at sleep with no news for Nano's serial.
    c.started(Some(501), 3000);
    c.tick(3000 + BIND_FIRST_MS);
    c.take();
    c.bind_done(BindResult::Ok, 3100);
    c.sleep();
    assert_eq!(c.take(), [Act::Unbind, Act::StopResponder]);
    c.set_cable(udc_cable(b"not attached"), 5000);
    assert!(c.take().is_empty()); // asleep
    c.wake(5000);
    assert_eq!(c.take(), [Act::StartResponder]);
}

#[test]
fn a_udc_cable_sources_responder_that_ends_is_started_again_after_the_back_off() {
    let mut c = ready(true);
    c.take();
    c.started(Some(500), 0);
    c.tick(BIND_FIRST_MS);
    c.take();
    c.bind_done(BindResult::Ok, BIND_FIRST_MS);
    c.exited(500, 200); // no cable, and it must still come back: nothing else would ever bind
    assert_eq!(c.take(), [Act::Unbind]);
    assert_eq!(c.state(), "failed:responder");
    c.set_cable(udc_cable(b"not attached"), 300); // the poll does not cut the back-off short
    assert!(c.take().is_empty());
    assert_eq!(c.next_deadline(), 200 + retry_delay(1));
    c.tick(200 + retry_delay(1));
    assert_eq!(c.take(), [Act::StartResponder]);
    c.started(None, 1300);
    assert_eq!(c.next_deadline(), 1300 + retry_delay(2));
}

#[test]
fn the_gadget_plan() {
    let off = gadget_plan(false);
    assert_eq!(off.functions, ["ffs.mtp"]);
    assert_eq!(off.product_id, 0x0100);
    assert_eq!(off.configuration, "MTP");
    assert_eq!(off.device_class, [0, 0, 0]);
    let on = gadget_plan(true);
    assert_eq!(on.functions, ["ffs.mtp", "ncm.usb0"]);
    assert_eq!(on.product_id, 0x0104);
    assert_eq!(on.configuration, "MTP + Debug");
    // Misc/IAD while composite: Windows' composite driver binds NCM beside MTP by it.
    assert_eq!(on.device_class, [0xEF, 0x02, 0x01]);
    assert_eq!(debug_state(false, true), "off");
    assert_eq!(debug_state(true, false), "waiting");
    assert_eq!(debug_state(true, true), "up");
    // udhcpd serves the one computer on the NCM function's own network device.
    assert_eq!(
        render_udhcpd_conf("usb1"),
        "start 10.73.0.2\nend 10.73.0.2\ninterface usb1\noption subnet 255.255.255.252\nmax_leases 1\n\
         lease_file /run/thimsy/usb/udhcpd.leases\n"
    );
    assert!(render_udhcpd_conf("").contains("interface usb0\n"));
}

#[test]
fn toggling_restarts_a_connection_that_is_up() {
    let mut c = ready(true);
    c.take();
    c.started(Some(500), 0);
    c.tick(BIND_FIRST_MS);
    c.take();
    c.bind_done(BindResult::Ok, BIND_FIRST_MS);
    c.restart(1000); // USB Debugging toggled: unbind, stop, start again
    let acts = c.take();
    assert!(acts.contains(&Act::Unbind));
    assert!(acts.contains(&Act::StopResponder));
}
