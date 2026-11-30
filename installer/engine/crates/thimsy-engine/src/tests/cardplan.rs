//! The `linux_catalog` and `card_plan` lines and the Done step's guides
//! (linux-cfw-flow 5.2, 5.3).

use super::linux::{fixture, fixture_json, parse_value, DEVICE};
use crate::cardplan::{self, guides};
use crate::error::{code_of, Code};
use serde_json::{json, Value};

fn titles(v: &Value, key: &str) -> Vec<String> {
    v[key]
        .as_array()
        .unwrap()
        .iter()
        .map(|s| s["title"].as_str().unwrap().to_string())
        .collect()
}

#[test]
fn plan_sizes_add_up() {
    let c = fixture();
    let p = cardplan::plan_line(&c, DEVICE, &[], None).unwrap();
    assert_eq!(p["type"], "card_plan");
    assert_eq!(p["installable"], true);
    assert_eq!(p["level"], "built");
    let parts = p["parts"].as_array().unwrap();
    assert_eq!(parts.len(), 5);
    assert_eq!(parts[0]["name"], "idbloader");
    assert_eq!(parts[0]["title"], "Boot loader");
    assert_eq!(parts[3]["title"], "System");
    // Parts and their bmaps, plus each firmware file once: the link is a
    // copy of a file already counted.
    let parts_dl: u64 = parts
        .iter()
        .map(|x| x["download_bytes"].as_u64().unwrap())
        .sum();
    assert_eq!(parts_dl, 1000 + 2000 + 3000 + 4000 + 5000 + 5 * 500);
    assert_eq!(p["download_bytes"], parts_dl + 1000 + 2000 + 300);
    let fw = &p["firmware"];
    assert_eq!(fw["files"], 4);
    assert_eq!(fw["bytes"], 1000 + 2000 + 2000 + 300);
    assert_eq!(
        fw["sources"],
        serde_json::json!(["ROCKNIX 20261101", "linux-firmware 20260309"])
    );
    assert_eq!(p["image_bytes"], 8 << 20);
    assert_eq!(p["min_bytes"], 16 << 20);
    assert!(p["space"].is_null());
    let packs = p["packs"].as_array().unwrap();
    assert_eq!(packs[0]["id"], "usb-adapters");
    assert_eq!(packs[0]["on"], false);
}

#[test]
fn a_pack_adds_its_files() {
    let c = fixture();
    let p = cardplan::plan_line(&c, DEVICE, &["usb-adapters".into()], None).unwrap();
    assert_eq!(p["firmware"]["files"], 5);
    assert_eq!(p["packs"][0]["on"], true);
    let err = cardplan::plan_line(&c, DEVICE, &["nope".into()], None).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadInput);
}

/// The fixture with its device's pack changed by `f`.
fn with_pack(f: impl FnOnce(&mut Value)) -> serde_json::Value {
    let mut v = fixture_json();
    let d = v["devices"]
        .as_array_mut()
        .unwrap()
        .iter_mut()
        .find(|d| d["id"] == DEVICE)
        .unwrap();
    f(&mut d["packs"][0]);
    v
}

#[test]
fn the_pack_is_explained_in_plain_words() {
    let p = cardplan::plan_line(&fixture(), DEVICE, &[], None).unwrap();
    let pack = &p["packs"][0];
    assert_eq!(pack["id"], "usb-adapters");
    assert_eq!(pack["name"], "USB Wi-Fi and Bluetooth adapters");
    assert_eq!(pack["summary"], "Firmware for USB Wi-Fi and Bluetooth adapters");
    assert_eq!(pack["default"], false);
    assert_eq!(pack["fits"], true);
    assert!(pack["note"].is_null());
    assert_eq!(pack["bytes"], 500);
}

#[test]
fn a_default_pack_is_on_without_asking() {
    let c = parse_value(&with_pack(|p| p["default"] = json!(true))).unwrap();
    let p = cardplan::plan_line(&c, DEVICE, &[], None).unwrap();
    let pack = &p["packs"][0];
    assert_eq!(pack["default"], true);
    assert_eq!(pack["on"], true);
    assert_eq!(pack["fits"], true);
    assert_eq!(
        pack["note"],
        "Always on for this device: its Wi-Fi comes from a USB adapter."
    );
    assert_eq!(p["firmware"]["files"], 5);
    assert_eq!(p["firmware"]["bytes"], 1000 + 2000 + 2000 + 300 + 500);
    // Its file is downloaded too; asking for it as well changes nothing.
    let off = cardplan::plan_line(&fixture(), DEVICE, &[], None).unwrap();
    assert_eq!(
        p["download_bytes"].as_u64().unwrap(),
        off["download_bytes"].as_u64().unwrap() + 500
    );
    let asked = cardplan::plan_line(&c, DEVICE, &["usb-adapters".into()], None).unwrap();
    assert_eq!(asked["download_bytes"], p["download_bytes"]);
    assert_eq!(asked["firmware"]["files"], 5);
}

#[test]
fn a_pack_that_doesnt_fit_is_refused_not_squeezed_in() {
    // 2 MB of adapter firmware: more than the 1 MiB info partition holds.
    let v = with_pack(|p| p["firmware"][0]["bytes"] = json!(2_000_000));
    let c = parse_value(&v).unwrap();
    let p = cardplan::plan_line(&c, DEVICE, &[], None).unwrap();
    let pack = &p["packs"][0];
    assert_eq!(pack["fits"], false);
    assert_eq!(pack["on"], false);
    assert_eq!(
        pack["note"],
        "It doesn't fit on this device's card, so it can't be added."
    );
    assert_eq!(p["firmware"]["files"], 4);
    // Asked for anyway: refused, with what to do.
    let err = cardplan::plan_line(&c, DEVICE, &["usb-adapters".into()], None).unwrap_err();
    let (code, hint) = code_of(&err);
    assert_eq!(code, Code::BadInput);
    assert_eq!(
        hint.as_deref(),
        Some("This extra doesn't fit on this device's card. Turn it off, then try again.")
    );
    assert!(format!("{err:#}").contains("usb-adapters"), "{err:#}");
}

#[test]
fn a_default_pack_that_doesnt_fit_refuses_the_cards_file() {
    let v = with_pack(|p| {
        p["default"] = json!(true);
        p["firmware"][0]["bytes"] = json!(2_000_000);
    });
    let err = parse_value(&v).unwrap_err();
    assert_eq!(code_of(&err).0, Code::BadPackage);
    assert!(format!("{err:#}").contains("test-arc-d's firmware"), "{err:#}");
}

#[test]
fn a_device_that_isnt_installable_says_why() {
    let c = fixture();
    let p = cardplan::plan_line(&c, "test-rp5", &[], None).unwrap();
    assert_eq!(p["installable"], false);
    assert!(p["reason"].as_str().unwrap().starts_with("Not offered: "));
}

#[test]
fn space_with_keep_in() {
    let c = fixture();
    let dir = tempfile::tempdir().unwrap();
    let p = cardplan::plan_line(&c, DEVICE, &[], Some(dir.path())).unwrap();
    let s = &p["space"];
    assert_eq!(s["need"], p["download_bytes"]);
    assert_eq!(s["ok"], true);
    // A part already kept isn't needed again.
    let cache = dir.path().join("cache").join("linux");
    std::fs::create_dir_all(&cache).unwrap();
    let root = c.parts.iter().find(|x| x.name == "root").unwrap();
    let kept = crate::cardwrite::cached_as(&root.sha256, &root.file);
    std::fs::write(cache.join(kept), vec![0u8; root.bytes as usize]).unwrap();
    let p = cardplan::plan_line(&c, DEVICE, &[], Some(dir.path())).unwrap();
    assert_eq!(
        p["space"]["need"].as_u64().unwrap(),
        p["download_bytes"].as_u64().unwrap() - root.bytes
    );
    // Its bmap too; a file under its bare name is someone else's.
    let b = &root.bmap;
    let kept = crate::cardwrite::cached_as(&b.sha256, &b.file);
    std::fs::write(cache.join(kept), vec![0u8; b.bytes as usize]).unwrap();
    let boot = c.parts.iter().find(|x| x.name == "boot").unwrap();
    std::fs::write(cache.join(&boot.file), vec![0u8; boot.bytes as usize]).unwrap();
    let p = cardplan::plan_line(&c, DEVICE, &[], Some(dir.path())).unwrap();
    assert_eq!(
        p["space"]["need"].as_u64().unwrap(),
        p["download_bytes"].as_u64().unwrap() - root.bytes - b.bytes
    );
}

#[test]
fn guides_for_android_device() {
    let c = fixture();
    let g = guides(c.device(DEVICE).unwrap(), true, false);
    assert_eq!(
        titles(&g, "insert"),
        [
            "Take the card out of this computer.",
            "Put it in slot 1 (TF1) of your Test RG ARC-D."
        ]
    );
    assert_eq!(
        titles(&g, "boot"),
        ["Turn the Test RG ARC-D on. It starts Thimsy from the card."]
    );
    assert!(titles(&g, "first_boot")[0].contains("up to 3 minutes"));
    let notes = titles(&g, "notes");
    assert!(notes[0].starts_with("To start Android again"));
    assert_eq!(notes[1], "This card only starts on this model: Test RG ARC-D.");
    assert_eq!(notes.len(), 4);
}

#[test]
fn guides_for_a_device_that_needs_keys() {
    // test-arc-s: one slot, hold Volume Down and Power, no internal system.
    let c = fixture();
    let g = guides(c.device("test-arc-s").unwrap(), true, false);
    assert_eq!(titles(&g, "insert")[1], "Put it in your Test RG ARC-S's card slot.");
    assert_eq!(
        titles(&g, "boot"),
        ["Hold Volume Down and Power and turn the Test RG ARC-S on. Let go when the screen lights up."]
    );
    // No way back to an internal system: no sentence for it.
    assert!(titles(&g, "notes")[0].starts_with("This card only starts"));
}

#[test]
fn guides_not_ejected_and_keep_mode() {
    let c = fixture();
    let g = guides(c.device(DEVICE).unwrap(), false, true);
    assert_eq!(
        titles(&g, "insert")[0],
        "Eject the card in your computer's file manager, then take it out."
    );
    assert_eq!(
        titles(&g, "first_boot"),
        ["The first start finds your games drive and keeps it."]
    );
}

#[test]
fn keys_join_with_and() {
    assert_eq!(cardplan::join_keys(&["power".into()]), "Power");
    assert_eq!(
        cardplan::join_keys(&["volume_up".into(), "a".into(), "start".into()]),
        "Volume Up, A and Start"
    );
}

#[test]
fn guides_translated() {
    let cat = crate::catalog::Catalog::bundled().unwrap();
    crate::i18n::set_language("de", &cat.files).unwrap();
    let c = fixture();
    let g = guides(c.device("test-arc-s").unwrap(), true, false);
    crate::i18n::set_language("en", &cat.files).unwrap();
    assert_eq!(
        titles(&g, "boot")[0],
        "Halte Leiser und Ein/Aus gedrückt und schalte Test RG ARC-S ein. Lass los, wenn der Bildschirm aufleuchtet."
    );
}

#[test]
fn catalog_groups_variants_into_one_product() {
    let c = fixture();
    let loaded = crate::linuxcat::Loaded {
        cards: c,
        source: "bundled",
    };
    let v = cardplan::catalog_line(Some(&loaded), &Default::default());
    assert_eq!(v["type"], "linux_catalog");
    assert_eq!(v["source"], "bundled");
    let products = v["products"].as_array().unwrap();
    let ids: Vec<&str> = products.iter().map(|p| p["id"].as_str().unwrap()).collect();
    assert_eq!(ids, ["test-arc-d", "test-arc-s", "test-rp5", "test-h700"]);
    let h700 = &products[3];
    assert_eq!(h700["devices"].as_array().unwrap().len(), 2);
    let q = &h700["questions"][0];
    assert_eq!(q["id"], "ddr");
    assert_eq!(q["text"], "Which memory does your Test RG35XX Plus have?");
    assert_eq!(q["answers"][1]["value"], "ddr3");
    let arc = &products[0]["devices"][0];
    assert_eq!(arc["installable"], true);
    assert!(arc["download_bytes"].as_u64().unwrap() > 0);
    assert_eq!(products[0]["soc"], "Rockchip RK3566");
    let rp5 = &products[2]["devices"][0];
    assert_eq!(rp5["installable"], false);
    assert!(rp5["download_bytes"].is_null());
    // No cards file at all.
    let none = cardplan::catalog_line(None, &Default::default());
    assert_eq!(none["source"], "none");
    assert!(none["products"].as_array().unwrap().is_empty());
}

#[test]
fn variant_pictures_are_fetched_checked_and_cached() {
    let dir = tempfile::tempdir().unwrap();
    let png = b"\x89PNG a picture of the label".to_vec();
    let src = dir.path().join("ddr4.png");
    std::fs::write(&src, &png).unwrap();
    let mut c = fixture();
    let answers = &mut c.questions.get_mut("h700").unwrap()[0].answers;
    answers[0].picture = Some(crate::linuxcat::Remote {
        file: "ddr4.png".into(),
        bytes: png.len() as u64,
        sha256: crate::util::sha256_hex(&png),
        urls: vec![super::linux::file_url(&src)],
    });
    // A picture that isn't the file the cards file lists.
    answers[1].picture = Some(crate::linuxcat::Remote {
        file: "ddr3.png".into(),
        bytes: png.len() as u64,
        sha256: "0".repeat(64),
        urls: vec![super::linux::file_url(&src)],
    });
    let cache = dir.path().join("pictures");
    let (rep, _) = super::linux::reporter();
    let pictures = cardplan::fetch_pictures(&c, &cache, &rep);
    assert_eq!(pictures.len(), 1);
    let path = pictures[&crate::util::sha256_hex(&png)].clone();
    assert!(path.starts_with(&cache));
    assert_eq!(std::fs::read(&path).unwrap(), png);
    let loaded = crate::linuxcat::Loaded {
        cards: c,
        source: "bundled",
    };
    let v = cardplan::catalog_line(Some(&loaded), &pictures);
    let answers = &v["products"][3]["questions"][0]["answers"];
    let ddr4 = &answers[0]["picture"];
    assert_eq!(ddr4["path"], path.to_str().unwrap());
    assert_eq!(ddr4["url"], super::linux::file_url(&src));
    assert!(answers[1]["picture"]["path"].is_null());
    // Kept: the next listing needs the source no more.
    std::fs::remove_file(&src).unwrap();
    let again = cardplan::fetch_pictures(&loaded.cards, &cache, &rep);
    assert_eq!(again.get(&crate::util::sha256_hex(&png)), Some(&path));
}
