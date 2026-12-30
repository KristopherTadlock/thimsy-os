// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use crate::core::protocol::*;

const PHONE: &str = "AA:BB:CC:DD:EE:FF";

#[test]
fn macs_and_paths() {
    assert_eq!(mac(b"AA:BB:CC:DD:EE:FF").as_deref(), Some(PHONE));
    assert_eq!(
        mac(b"aa:bb:cc:dd:ee:0f").as_deref(),
        Some("AA:BB:CC:DD:EE:0F")
    );
    assert_eq!(mac(b"AA:BB:CC:DD:EE"), None);
    assert_eq!(mac(b"AA-BB-CC-DD-EE-FF"), None);
    assert_eq!(mac(b"AA:BB:CC:DD:EE:FG"), None);
    let of = |path| mac_of_path(path);
    assert_eq!(
        of("/org/bluez/hci0/dev_AA_BB_CC_DD_EE_0F"),
        "AA:BB:CC:DD:EE:0F"
    );
    assert_eq!(
        of("/org/bluez/hci0/dev_aa_bb_cc_dd_ee_0f"),
        "AA:BB:CC:DD:EE:0F"
    );
    assert_eq!(of("/org/bluez/hci0"), "");
    assert_eq!(of("/org/bluez/hci0/dev_AA_BB"), "");
}

#[test]
fn passkeys() {
    assert_eq!(passkey_text(1234), "001234");
    assert_eq!(passkey_text(999_999), "999999");
    assert_eq!(parse_passkey(b"012345"), Some(12345));
    assert_eq!(parse_passkey(b"1234567"), None);
    assert_eq!(parse_passkey(b"12a4"), None);
    assert_eq!(parse_passkey(b""), None);
    assert_eq!(valid_pin(b"0000").as_deref(), Some("0000"));
    assert!(valid_pin(b"Ab1!Ab1!Ab1!Ab1!").is_some());
    assert_eq!(valid_pin(b""), None);
    assert_eq!(valid_pin(b"Ab1!Ab1!Ab1!Ab1!x"), None); // 17
    assert_eq!(valid_pin(b"12 34"), None);
    assert_eq!(valid_pin(b"12\t34"), None);
}

#[test]
fn pair_command() {
    let parse = |value: &str| parse_pair_cmd(value.as_bytes());
    let command = |seq, mode| {
        Some(PairCmd {
            seq,
            mac: PHONE.into(),
            mode,
        })
    };
    assert_eq!(parse("7\taa:bb:cc:dd:ee:ff\task"), command(7, Mode::Ask));
    assert_eq!(
        parse("8\tAA:BB:CC:DD:EE:FF\tpin\t1234"),
        command(8, Mode::Pin("1234".into()))
    );
    assert_eq!(parse("9\tAA:BB:CC:DD:EE:FF\tauto"), command(9, Mode::Auto));
    assert_eq!(
        parse("9\tAA:BB:CC:DD:EE:FF\tauto\t"),
        command(9, Mode::Auto)
    );
    for bad in [
        "0\tAA:BB:CC:DD:EE:FF\tauto", // no sequence 0
        "x\tAA:BB:CC:DD:EE:FF\tauto",
        "1\tAA:BB:CC:DD:EE\tauto",
        "1\tAA:BB:CC:DD:EE:FF\tpin", // a PIN mode needs its PIN
        "1\tAA:BB:CC:DD:EE:FF\tpin\t12 34",
        "1\tAA:BB:CC:DD:EE:FF\tauto\t1234",
        "1\tAA:BB:CC:DD:EE:FF\treboot",
    ] {
        assert_eq!(parse(bad), None, "{bad}");
    }
}

#[test]
fn pair_reply() {
    let parse = |value: &str| parse_pair_reply(value.as_bytes());
    assert_eq!(parse("cancel"), Some(PairReply::Back));
    assert_eq!(parse("3 confirm"), Some(PairReply::To(3, Answer::Confirm)));
    let pin = |seq, pin: &str| Some(PairReply::To(seq, Answer::Pin(pin.into())));
    assert_eq!(parse("4 pin 0000"), pin(4, "0000"));
    assert_eq!(parse("4 pin   12 34 "), pin(4, "12 34"));
    assert_eq!(parse("5 cancel"), Some(PairReply::To(5, Answer::Cancel)));
    assert_eq!(parse("confirm"), None);
    assert_eq!(parse("5 maybe"), None);
    assert_eq!(parse(""), None);
}

/// NanoMenuPS3Menu.cpp reads `<seq>\t<variant>\t<key>` and `<mac>\t<name>\t<variant>\t<passkey>`.
#[test]
fn requests_for_the_wizard() {
    assert_eq!(
        format_pair_request(2, variant::CONFIRM, "012345"),
        "2\t2\t012345"
    );
    assert_eq!(
        format_inbound(PHONE, "Pad\tPro\n", variant::CONSENT, ""),
        "AA:BB:CC:DD:EE:FF\tPad Pro \t3\t"
    );
    // A long name is cut so the value fits 91 bytes, never inside a UTF-8 character.
    let value = format_inbound(PHONE, &"é".repeat(40), variant::CONFIRM, "123456");
    assert!(value.len() <= 91, "{value}");
    let (name, rest) = value[PHONE.len() + 1..].split_once('\t').unwrap();
    assert_eq!(name, "é".repeat(name.len() / 2));
    assert_eq!(rest, "2\t123456");
}

#[test]
fn inbound_reply() {
    let phone = |accept| Some((PHONE.into(), accept));
    assert_eq!(
        parse_inbound_reply(b"aa:bb:cc:dd:ee:ff accept"),
        phone(true)
    );
    assert_eq!(
        parse_inbound_reply(b"AA:BB:CC:DD:EE:FF reject"),
        phone(false)
    );
    assert_eq!(parse_inbound_reply(b"AA:BB:CC:DD:EE:FF"), None);
    assert_eq!(parse_inbound_reply(b"AA:BB:CC:DD:EE:FF yes"), None);
}

#[test]
fn errors() {
    assert_eq!(
        short_error("org.bluez.Error.AuthenticationFailed"),
        "AuthenticationFailed"
    );
    assert_eq!(short_error("NoDots"), "NoDots");
    assert_eq!(short_error(""), "Failed");
    assert_eq!(split_seq(b"12 ok"), Some((12, &b"ok"[..])));
    assert_eq!(split_seq(b"ok"), None);
}

/// The other ends write these names out themselves: Nano's wizard and its Linux Network, and thimsy-session's BtSleep. A
/// name that differs here would end every registration without a word.
#[test]
fn the_keys_nano_and_the_session_use() {
    assert_eq!(keys::PAIR_REQUEST, "sys.gammaos.bt.pair_request");
    assert_eq!(keys::PAIR_REPLY, "sys.gammaos.bt.pair_reply");
    assert_eq!(keys::INBOUND_OPEN, "sys.gammaos.bt.inbound_open");
    assert_eq!(keys::INBOUND, "sys.gammaos.bt.inbound");
    assert_eq!(keys::PASSKEY, "sys.gammaos.bt.passkey");
    assert_eq!(keys::PK_VARIANT, "sys.gammaos.bt.pk_variant");
    assert_eq!(keys::READY, "sys.thimsy.btagent.ready");
    assert_eq!(keys::PAIR_CMD, "sys.thimsy.bt.pair_cmd");
    assert_eq!(keys::PAIR_RESULT, "sys.thimsy.bt.pair_result");
    assert_eq!(keys::INBOUND_REPLY, "sys.thimsy.bt.inbound_reply");
    assert_eq!(keys::RESUME, "sys.thimsy.bt.resume");
    assert_eq!(keys::POWER_STATE, "sys.thimsy.power.state");
}
