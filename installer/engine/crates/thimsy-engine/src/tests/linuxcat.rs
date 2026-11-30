//! The Thimsy Linux cards file: parsing and every check (linux-cfw-flow 4).

use super::linux::{fixture, fixture_json, parse_value, DEVICE};
use crate::error::{code_of, Code};
use crate::linuxcat::{self, Level, Status};
use serde_json::json;

fn refused(v: &serde_json::Value, want: &str) {
    let err = parse_value(v).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadPackage, "{err:#}");
    let msg = format!("{err:#}");
    assert!(msg.contains(want), "{msg} should mention {want:?}");
}

fn device_mut<'a>(v: &'a mut serde_json::Value, id: &str) -> &'a mut serde_json::Value {
    v["devices"]
        .as_array_mut()
        .unwrap()
        .iter_mut()
        .find(|d| d["id"] == id)
        .unwrap()
}

#[test]
fn fixture_loads_with_its_devices() {
    let c = fixture();
    assert_eq!(c.release, "0.1.0-test");
    let d = c.device(DEVICE).unwrap();
    assert_eq!(d.status, Status::Imported);
    assert_eq!(d.level, Level::Built);
    assert!(d.installable());
    assert_eq!(d.reason_text(), None);
    // Imported without a board identity: not offered yet.
    let s = c.device("test-arc-s").unwrap();
    assert!(!s.installable());
    assert_eq!(s.reason_text().as_deref(), Some("Not ready yet"));
    // Deferred: its reason.
    let rp5 = c.device("test-rp5").unwrap();
    assert_eq!(
        rp5.reason_text().as_deref(),
        Some("Not offered: Needs OpenABL written to internal storage (wave 3, SD-only principle)")
    );
    assert_eq!(code_of(&c.device("nope").unwrap_err()).0, Code::BadInput);
}

#[test]
fn parts_come_in_layout_order() {
    let c = fixture();
    let d = c.device(DEVICE).unwrap();
    let names: Vec<&str> = c
        .parts_of(d)
        .unwrap()
        .iter()
        .map(|(_, _, _, p)| p.name.as_str())
        .collect();
    assert_eq!(names, linuxcat::PART_NAMES);
}

#[test]
fn card_files_are_the_file_entries_and_chosen_packs() {
    let c = fixture();
    let d = c.device(DEVICE).unwrap();
    let packs = c.packs_of(d, &[]).unwrap();
    assert!(packs.is_empty(), "the pack is off by default");
    let files: Vec<&str> = c
        .card_files(d, &packs)
        .iter()
        .map(|f| f.path.as_str())
        .collect();
    // Sorted, and the built-in file is in the kernel, not on the card.
    assert_eq!(
        files,
        [
            "LICENCES/LICENCE.rtlwifi_firmware.txt",
            "rtl_bt/rtl8821cs_config.bin",
            "rtl_bt/rtl8821cs_fw.bin",
            "rtw88/rtw8821c_fw.bin"
        ]
    );
    let packs = c.packs_of(d, &["usb-adapters".to_string()]).unwrap();
    assert_eq!(c.card_files(d, &packs).len(), 5);
    let err = c.packs_of(d, &["nope".to_string()]).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput);
}

#[test]
fn firmware_json_has_sorted_keys_and_no_spaces() {
    let c = fixture();
    let d = c.device(DEVICE).unwrap();
    let files = c.card_files(d, &[]);
    let raw = String::from_utf8(c.firmware_json(d, &[], &files)).unwrap();
    assert!(raw.starts_with("{\"device\":\"test-arc-d\",\"files\":[{\"bytes\":"), "{raw}");
    assert!(!raw.contains(": ") && !raw.contains(", "), "{raw}");
    assert!(raw.contains("\"source\":\"linux-firmware 20260309\""), "{raw}");
    assert!(raw.contains("\"source\":\"ROCKNIX 20261101\""), "{raw}");
    assert!(raw.contains("\"format\":1"));
}

#[test]
fn readme_is_filled_in_with_crlf() {
    let c = fixture();
    let d = c.device(DEVICE).unwrap();
    let r = String::from_utf8(c.readme(d, c.layout_of(d).unwrap()).unwrap()).unwrap();
    // The fork's README (cards-sample.json): model, release and device.
    assert!(r.starts_with("Thimsy OS Linux 0.1.0-test for the Test RG ARC-D\r\n===="));
    assert!(r.ends_with("\r\nDevice id: test-arc-d\r\n"), "{r}");
    assert!(!r.replace("\r\n", "").contains('\n'));
    let mut v = fixture_json();
    v["layouts"]["testcard"]["info"]["readme"] = json!("Hello @NAME@\n");
    refused(&v, "@NAME@");
}

#[test]
fn rejects_unknown_fields() {
    let mut v = fixture_json();
    v["extra"] = json!(1);
    refused(&v, "extra");
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["firmware"][0]["colour"] = json!("blue");
    refused(&v, "colour");
}

#[test]
fn newer_format_needs_newer_installer() {
    let mut v = fixture_json();
    v["format"] = json!(2);
    // A newer format may have anything in it: refused by its number.
    v["something_new"] = json!(true);
    let err = parse_value(&v).unwrap_err();
    let (code, hint) = code_of(&err);
    assert_eq!(code, Code::BadPackage);
    assert!(hint.unwrap().contains("newer Thimsy Installer"));
    let mut v = fixture_json();
    v["kind"] = json!("thimsy-package");
    refused(&v, "kind");
}

#[test]
fn newer_min_installer_refused() {
    let mut v = fixture_json();
    v["min_installer"] = json!("9.0.0");
    let err = parse_value(&v).unwrap_err();
    assert!(code_of(&err).1.unwrap().contains("newer Thimsy Installer"));
    let mut v = fixture_json();
    v["min_installer"] = json!("soon");
    refused(&v, "min_installer");
    // null is the same as none.
    let mut v = fixture_json();
    v["min_installer"] = serde_json::Value::Null;
    parse_value(&v).unwrap();
}

#[test]
fn malformed_sha256_refused() {
    let mut v = fixture_json();
    v["parts"][0]["sha256"] = json!("ABC");
    refused(&v, "sha256");
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["firmware"][0]["sha256"] = json!("A".repeat(64));
    refused(&v, "sha256");
}

#[test]
fn http_url_refused() {
    let mut v = fixture_json();
    v["parts"][0]["urls"] = json!(["http://example.com/x.zst"]);
    refused(&v, "https://");
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["firmware"][0]["urls"] = json!(["ftp://example.com/x"]);
    refused(&v, "https://");
    // Test builds also take file:// addresses (the built fixture uses them).
    let mut v = fixture_json();
    v["parts"][0]["urls"] = json!(["file:///tmp/x.zst"]);
    parse_value(&v).unwrap();
    // card-assemble takes them in every build; nothing takes http://.
    assert!(linuxcat::url_ok("file:///tmp/x.zst", true));
    assert!(linuxcat::url_ok("https://example.com/x", false));
    assert!(!linuxcat::url_ok("http://example.com/x", true));
}

#[test]
fn firmware_path_rules() {
    for bad in [
        "/abs/x.bin",
        "a/../x.bin",
        "a\\x.bin",
        "a/x:y.bin",
        "a//x.bin",
        "a/x.bin.",
        "a/x? .bin",
    ] {
        assert!(linuxcat::path_problem(bad).is_some(), "{bad}");
        let mut v = fixture_json();
        device_mut(&mut v, DEVICE)["firmware"][0]["path"] = json!(bad);
        refused(&v, "firmware");
    }
    assert!(linuxcat::path_problem("brcm/brcmfmac43455-sdio.AW-CM256SM.txt").is_none());
    assert!(linuxcat::path_problem("a b/c,d.bin").is_none());
    assert!(linuxcat::path_problem(&"x".repeat(256)).is_some());
}

#[test]
fn case_only_clash_refused() {
    let mut v = fixture_json();
    let d = device_mut(&mut v, DEVICE);
    let mut twin = d["firmware"][0].clone();
    twin["path"] = json!("RTW88/rtw8821c_fw.bin");
    d["firmware"].as_array_mut().unwrap().push(twin);
    refused(&v, "only by case");
    // A file where another file's folder is.
    let mut v = fixture_json();
    let d = device_mut(&mut v, DEVICE);
    let mut clash = d["firmware"][0].clone();
    clash["path"] = json!("rtw88");
    d["firmware"].as_array_mut().unwrap().push(clash);
    refused(&v, "both a file and a folder");
    // A built-in pack file isn't on the card: no clash.
    let mut v = fixture_json();
    let d = device_mut(&mut v, DEVICE);
    let mut builtin = d["packs"][0]["firmware"][0].clone();
    builtin["path"] = json!("RTW88/rtw8821c_fw.bin");
    builtin["load"] = json!("builtin");
    d["packs"][0]["firmware"].as_array_mut().unwrap().push(builtin);
    parse_value(&v).unwrap();
}

#[test]
fn one_path_listed_as_two_files_refused() {
    // The device's file and a pack's at one path, with other contents: the
    // card would silently keep one of them.
    let mut v = fixture_json();
    let d = device_mut(&mut v, DEVICE);
    let mut twin = d["packs"][0]["firmware"][0].clone();
    twin["path"] = json!("rtw88/rtw8821c_fw.bin");
    d["packs"][0]["firmware"].as_array_mut().unwrap().push(twin);
    refused(&v, "listed twice");
    // The same file twice is fine.
    let mut v = fixture_json();
    let d = device_mut(&mut v, DEVICE);
    let mut same = d["firmware"][0].clone();
    same["scope"] = json!("pack");
    d["packs"][0]["firmware"].as_array_mut().unwrap().push(same);
    parse_value(&v).unwrap();
}

#[test]
fn link_must_name_the_same_file() {
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["firmware"][2]["link_to"] = json!("rtw88/rtw8821c_fw.bin");
    refused(&v, "links to");
}

#[test]
fn firmware_must_fit_info() {
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["firmware"][0]["bytes"] = json!(2_000_000);
    let err = parse_value(&v).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadPackage);
    assert!(format!("{err:#}").contains("info partition is full"), "{err:#}");
}

#[test]
fn layout_rules() {
    let entry = |v: &mut serde_json::Value, i: usize| -> serde_json::Value {
        v["layouts"]["testcard"]["entries"][i].clone()
    };
    // Not aligned to 1 MiB.
    let mut v = fixture_json();
    v["layouts"]["testcard"]["entries"][1]["offset"] = json!(2_097_152 + 4096);
    refused(&v, "aligned");
    // Out of order.
    let mut v = fixture_json();
    let e0 = entry(&mut v, 0);
    let e1 = entry(&mut v, 1);
    v["layouts"]["testcard"]["entries"][0] = e1;
    v["layouts"]["testcard"]["entries"][1] = e0;
    refused(&v, "out of order");
    // Two entries Android mounts.
    let mut v = fixture_json();
    v["layouts"]["testcard"]["entries"][3]["type_guid"] =
        json!("0FC63DAF-8483-4772-8E79-3D69D8477DE4");
    refused(&v, "Android mounts");
    // The games start isn't 2 MiB after info.
    let mut v = fixture_json();
    v["layouts"]["testcard"]["games_start"] = json!(10 * 1_048_576);
    refused(&v, "games");
    // The image doesn't end 1 MiB after info.
    let mut v = fixture_json();
    v["layouts"]["testcard"]["image_bytes"] = json!(9 * 1_048_576);
    refused(&v, "1 MiB after info");
    // A raw region over the primary GPT.
    let mut v = fixture_json();
    v["layouts"]["testcard"]["regions"][0]["offset"] = json!(4096);
    refused(&v, "region");
}

#[test]
fn installable_rules() {
    // A part that doesn't fit its place.
    let mut v = fixture_json();
    v["parts"][2]["image_bytes"] = json!(2 * 1_048_576);
    refused(&v, "doesn't fit");
    // A key the installer doesn't know.
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["boot"]["start"] = json!({"kind": "hold", "keys": ["turbo"]});
    refused(&v, "unknown key");
    // Holding keys, and none named.
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["boot"]["start"] = json!({"kind": "hold"});
    refused(&v, "needs keys");
    // A card too small to hold the image and a games drive.
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["card"]["min_bytes"] = json!(4 * 1_048_576);
    refused(&v, "min_bytes");
    // A missing part.
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["card"]["parts"]
        .as_object_mut()
        .unwrap()
        .remove("root");
    refused(&v, "root part");
    // Not checked in full when it isn't installable (no board identity).
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["boot"]["board_id"] = json!(null);
    device_mut(&mut v, DEVICE)["card"]["parts"]
        .as_object_mut()
        .unwrap()
        .remove("root");
    let c = parse_value(&v).unwrap();
    assert!(!c.device(DEVICE).unwrap().installable());
    // Deferred needs a reason.
    let mut v = fixture_json();
    device_mut(&mut v, "test-rp5")
        .as_object_mut()
        .unwrap()
        .remove("reason");
    refused(&v, "reason");
}

#[test]
fn variant_answers_pick_one_device() {
    let c = fixture();
    let a = c.device("test-h700-ddr4").unwrap();
    assert_eq!(a.product(), "test-h700");
    // Two variants with the same answers.
    let mut v = fixture_json();
    device_mut(&mut v, "test-h700-ddr3")["variant"] = json!({"ddr": "ddr4"});
    refused(&v, "same answers");
    // An answer the question doesn't have.
    let mut v = fixture_json();
    device_mut(&mut v, "test-h700-ddr3")["variant"] = json!({"ddr": "ddr5"});
    refused(&v, "isn't an answer");
    // A question the installer doesn't know.
    let mut v = fixture_json();
    v["questions"]["h700"][0]["id"] = json!("colour");
    refused(&v, "unknown question");
}

#[test]
fn load_reads_a_file_or_the_bundled_copy() {
    let dir = tempfile::tempdir().unwrap();
    let f = dir.path().join("cards.json");
    std::fs::write(&f, super::linux::FIXTURE).unwrap();
    let l = linuxcat::load(&[], Some(f.as_path())).unwrap().unwrap();
    assert_eq!(l.source, "file");
    let files = vec![(
        linuxcat::BUNDLED.to_string(),
        super::linux::FIXTURE.to_string(),
    )];
    let l = linuxcat::load(&files, None).unwrap().unwrap();
    assert_eq!(l.source, "bundled");
    assert!(linuxcat::load(&[], None).unwrap().is_none());
}

#[test]
fn catalog_dir_keeps_the_linux_json() {
    let dir = tempfile::tempdir().unwrap();
    let root = dir.path();
    let bundled = crate::catalog::Catalog::bundled().unwrap();
    for (name, text) in &bundled.files {
        let p = root.join(name);
        std::fs::create_dir_all(p.parent().unwrap()).unwrap();
        std::fs::write(p, text).unwrap();
    }
    std::fs::create_dir_all(root.join("linux")).unwrap();
    std::fs::write(root.join("linux/cards.json"), super::linux::FIXTURE).unwrap();
    // JSON elsewhere isn't a catalog file.
    std::fs::write(root.join("devices/notes.json"), "{}").unwrap();
    let cat = crate::catalog::Catalog::from_dir(root).unwrap();
    assert!(cat.files.iter().any(|(n, _)| n == "linux/cards.json"));
    assert!(!cat.files.iter().any(|(n, _)| n == "devices/notes.json"));
    let l = linuxcat::load(&cat.files, None).unwrap().unwrap();
    assert_eq!(l.cards.release, "0.1.0-test");
}

#[test]
fn source_names() {
    let c = fixture();
    let d = c.device(DEVICE).unwrap();
    assert_eq!(d.firmware[0].source.display(), "linux-firmware 20260309");
    assert_eq!(d.firmware[1].source.display(), "ROCKNIX 20261101");
}

#[test]
fn a_default_pack_is_on_and_a_pack_that_doesnt_fit_is_refused() {
    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["packs"][0]["default"] = json!(true);
    let c = parse_value(&v).unwrap();
    let d = c.device(DEVICE).unwrap();
    assert_eq!(d.default_packs(), ["usb-adapters"]);
    let packs = c.packs_of(d, &[]).unwrap();
    assert_eq!(packs.len(), 1);
    assert!(c.packs_fit(d, &packs));
    c.check_packs_fit(d, &packs).unwrap();
    assert_eq!(c.card_files(d, &packs).len(), 5);

    let mut v = fixture_json();
    device_mut(&mut v, DEVICE)["packs"][0]["firmware"][0]["bytes"] = json!(2_000_000);
    let c = parse_value(&v).unwrap();
    let d = c.device(DEVICE).unwrap();
    let packs = c.packs_of(d, &["usb-adapters".to_string()]).unwrap();
    assert!(!c.packs_fit(d, &packs));
    let err = c.check_packs_fit(d, &packs).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput, "{err:#}");
    // Without it the card is as before.
    assert!(c.packs_fit(d, &[]));
    c.check_packs_fit(d, &[]).unwrap();
}
