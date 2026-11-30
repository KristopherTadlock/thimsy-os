//! What a Thimsy Linux card for one device holds, and the steps the Done
//! screen shows: the `linux-catalog` and `card-plan` lines
//! (linux-cfw-flow 5.2, 5.3). The catalog carries facts, not sentences;
//! the sentences are made here, in English, and translated through
//! `catalog/i18n` like every other text the engine shows.

use crate::catalog::Artifact;
use crate::error::{code_of, Code};
use crate::events::{Event, Reporter, Sink};
use crate::fetch::Cache;
use crate::i18n::tr;
use crate::linuxcat::{BackKind, Cards, Device, Internal, Load, Loaded, Pack, Scope, StartKind};
use anyhow::Result;
use serde_json::{json, Value};
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;

/// The largest variant picture fetched.
const PICTURE_MAX: u64 = 8 << 20;

/// Drops every event: `linux-catalog` prints one line only.
struct Quiet;
impl Sink for Quiet {
    fn emit(&self, _: &Event) {}
}

/// A reporter that prints nothing, for fetching the pictures.
pub fn quiet() -> Reporter {
    Reporter::new(Arc::new(Quiet))
}

/// Where variant pictures are cached: `pictures` in this user's state
/// folder (the temporary folder when there is none).
pub fn pictures_dir() -> PathBuf {
    crate::cardwrite::state_dir(std::env::consts::OS, &|k| std::env::var_os(k))
        .map(|d| d.join("pictures"))
        .unwrap_or_else(|| std::env::temp_dir().join("thimsy-installer-pictures"))
}

/// Fetches the variant pictures of `cards` into `dir` on demand (linux-cfw-
/// flow 5.2): each from its addresses, checked by size and sha256, under
/// the start of its sha256 and its name; one already there and checked is
/// kept. Returns the local copies by sha256. A picture that can't be had
/// is left out (the app shows an icon in its place), and after one that
/// can't be downloaded the rest aren't tried, so a computer that is offline
/// isn't kept waiting.
pub fn fetch_pictures(cards: &Cards, dir: &Path, rep: &Reporter) -> BTreeMap<String, PathBuf> {
    let mut out = BTreeMap::new();
    let mut cache = match Cache::new(dir.to_path_buf(), Vec::new()) {
        Ok(c) => c,
        Err(e) => {
            rep.warn(format!("no folder for the variant pictures: {e:#}"));
            return out;
        }
    };
    cache.read_timeout = Duration::from_secs(15);
    cache.retry_delay = Duration::from_millis(500);
    for q in cards.questions.values().flatten() {
        for a in &q.answers {
            let Some(p) = &a.picture else {
                continue;
            };
            if out.contains_key(&p.sha256) || p.urls.is_empty() || p.bytes > PICTURE_MAX {
                continue;
            }
            let art = Artifact {
                id: p.file.clone(),
                file: crate::cardwrite::cached_as(&p.sha256, &p.file),
                size: p.bytes,
                sha256: p.sha256.clone(),
                urls: p.urls.clone(),
                note: None,
            };
            match cache.get(&art, rep) {
                Ok(path) => {
                    out.insert(p.sha256.clone(), path);
                }
                Err(e) => {
                    rep.warn(format!("the picture {}: {e:#}", p.file));
                    if code_of(&e).0 != Code::HashMismatch {
                        return out;
                    }
                }
            }
        }
    }
    out
}

/// Key names (DEVICE-CATALOG 4.1's key ids), in English. Letters are kept
/// as they are; the rest are translated.
pub fn key_name(id: &str) -> String {
    match id {
        "power" => tr("Power"),
        "volume_up" => tr("Volume Up"),
        "volume_down" => tr("Volume Down"),
        "function" => tr("Function"),
        "home" => tr("Home"),
        "select" => tr("Select"),
        "start" => tr("Start"),
        "menu" => tr("Menu"),
        other => other.to_ascii_uppercase(),
    }
}

/// Single words this module translates, which `i18n::source_strings`
/// doesn't find by itself (it takes only texts with a space from `tr`).
pub const WORDS: &[&str] = &[
    "Power", "Function", "Home", "Select", "Start", "Menu", "System",
];

/// What a part is, for the Downloads step.
pub fn part_title(name: &str) -> String {
    match name {
        "idbloader" => tr("Boot loader"),
        "uboot" => tr("Boot loader (second stage)"),
        "boot" => tr("Linux kernel and device tree"),
        "root" => tr("System"),
        "data" => tr("Settings partition"),
        other => other.to_string(),
    }
}

/// The id of the USB adapter pack (DEVICE-CATALOG 4.3, OA-62): the
/// firmware of common USB Wi-Fi and Bluetooth adapter chips.
pub const USB_ADAPTERS: &str = "usb-adapters";

/// A pack's name, for the Downloads step. Pack ids are a small fixed set
/// the installer knows (DEVICE-CATALOG 4.3); another one shows the
/// catalog's name.
pub fn pack_title(p: &Pack) -> String {
    match p.id.as_str() {
        USB_ADAPTERS => tr("USB Wi-Fi and Bluetooth adapters"),
        _ => tr(&p.name),
    }
}

/// What a pack is, in plain words.
pub fn pack_summary(p: &Pack) -> String {
    match p.id.as_str() {
        USB_ADAPTERS => tr("Firmware for USB Wi-Fi and Bluetooth adapters"),
        _ => String::new(),
    }
}

/// Why a pack is always on, or why it can't be added (`fits` false), or
/// None.
pub fn pack_note(p: &Pack, fits: bool) -> Option<String> {
    if p.default && p.id == USB_ADAPTERS {
        Some(tr("Always on for this device: its Wi-Fi comes from a USB adapter."))
    } else if !fits {
        Some(tr("It doesn't fit on this device's card, so it can't be added."))
    } else {
        None
    }
}

/// The bytes a pack adds to the card: its files the device's own list
/// doesn't already hold (the fork leaves those out of the pack already).
pub fn pack_bytes(d: &Device, p: &Pack) -> u64 {
    let own: BTreeSet<&str> = d
        .firmware
        .iter()
        .filter(|f| f.scope == Scope::Device && f.load == Load::File)
        .map(|f| f.path.as_str())
        .collect();
    p.firmware
        .iter()
        .filter(|f| f.load == Load::File && !own.contains(f.path.as_str()))
        .map(|f| f.bytes)
        .sum()
}

/// `keys` joined with the language's "and".
pub fn join_keys(keys: &[String]) -> String {
    let names: Vec<String> = keys.iter().map(|k| key_name(k)).collect();
    match names.split_last() {
        None => String::new(),
        Some((last, [])) => last.clone(),
        Some((last, rest)) => tr("{first} and {second}")
            .replace("{first}", &rest.join(", "))
            .replace("{second}", last),
    }
}

fn step(text: String) -> Value {
    json!({"title": text, "body": "", "link": null})
}

/// The Done step's instructions for `d` (linux-cfw-flow 5.3): `ejected`
/// false when the card couldn't be ejected, `ready` true when the card
/// already has its games drive (kept, or made by the card writer), so the
/// first start only finds it.
pub fn guides(d: &Device, ejected: bool, ready: bool) -> Value {
    let Some(boot) = &d.boot else {
        return json!({"insert": [], "boot": [], "first_boot": [], "notes": []});
    };
    let device = &d.name;
    let fill = |s: String| {
        s.replace("{device}", device)
            .replace("{slot}", &boot.slot.to_string())
            .replace("{label}", boot.slot_label.as_deref().unwrap_or(""))
            .replace("{minutes}", &boot.first_boot_minutes.to_string())
    };
    let mut insert = vec![if ejected {
        tr("Take the card out of this computer.")
    } else {
        tr("Eject the card in your computer's file manager, then take it out.")
    }];
    insert.push(fill(if boot.slots <= 1 {
        tr("Put it in your {device}'s card slot.")
    } else if boot.slot_label.as_deref().is_some_and(|l| !l.is_empty()) {
        tr("Put it in slot {slot} ({label}) of your {device}.")
    } else {
        tr("Put it in slot {slot} of your {device}.")
    }));
    let keys = join_keys(&boot.start.keys);
    let start = match boot.start.kind {
        StartKind::None => tr("Turn the {device} on. It starts Thimsy from the card."),
        StartKind::Hold => {
            tr("Hold {keys} and turn the {device} on. Let go when the screen lights up.")
        }
        StartKind::Menu => tr(
            "Hold {keys} while you turn the {device} on, then choose the card in the menu.",
        ),
    };
    let start = fill(start).replace("{keys}", &keys);
    let first = if ready {
        tr("The first start finds your games drive and keeps it.")
    } else {
        fill(tr("The first start takes longer, up to {minutes} minutes, while Thimsy sets up the games drive on the card. Don't turn it off."))
    };
    let mut notes = Vec::new();
    match (boot.back_to_internal.kind, boot.internal) {
        (BackKind::RemoveCard, Internal::Android) => notes.push(tr("To start Android again, turn the device off and take the card out. Android and the internal storage are not changed.")),
        (BackKind::RemoveCard, _) => notes.push(tr(
            "To start the device's own system again, turn it off and take the card out.",
        )),
        (BackKind::Hold, _) => notes.push(
            tr("To start Android with the card in, hold {keys} while you turn the device on.")
                .replace("{keys}", &join_keys(&boot.back_to_internal.keys)),
        ),
        (BackKind::None, _) => {}
    }
    notes.push(fill(tr("This card only starts on this model: {device}.")));
    notes.push(tr(
        "If Android or a computer offers to format or set up the card, choose No or Cancel.",
    ));
    notes.push(tr(
        "After the first start the card shows one drive, THIMSY, for your games.",
    ));
    json!({
        "insert": insert.into_iter().map(step).collect::<Vec<_>>(),
        "boot": [step(start)],
        "first_boot": [step(first)],
        "notes": notes.into_iter().map(step).collect::<Vec<_>>(),
    })
}

/// The bytes a card's downloads take, counting a file shared by two parts
/// or listed twice once: its parts and their bmaps, and its firmware (and
/// the fixes tar when a file comes from it).
pub fn download_bytes(cards: &Cards, d: &Device, packs: &[String]) -> Result<(u64, u64)> {
    let mut seen = BTreeSet::new();
    let mut parts = 0u64;
    for (_, _, _, p) in cards.parts_of(d)? {
        if seen.insert(p.sha256.clone()) {
            parts += p.bytes;
        }
        if seen.insert(p.bmap.sha256.clone()) {
            parts += p.bmap.bytes;
        }
    }
    let chosen = cards.packs_of(d, packs)?;
    let mut firmware = 0u64;
    let mut fixes = false;
    for f in cards.card_files(d, &chosen) {
        if f.link_to.is_some() {
            continue;
        }
        if f.source.kind == "thimsy-release" {
            fixes = true;
        } else if seen.insert(f.sha256.clone()) {
            firmware += f.bytes;
        }
    }
    if fixes {
        if let Some(t) = &cards.fixes {
            firmware += t.bytes;
        }
    }
    Ok((parts, firmware))
}

/// The `linux_catalog` line, with the local copies of the variant pictures
/// in `pictures` (by sha256, from [`fetch_pictures`]).
pub fn catalog_line(loaded: Option<&Loaded>, pictures: &BTreeMap<String, PathBuf>) -> Value {
    let Some(l) = loaded else {
        return json!({"type": "linux_catalog", "release": null, "manifest_version": null,
            "source": "none", "products": []});
    };
    let cards = &l.cards;
    let mut order: Vec<&str> = Vec::new();
    for d in &cards.devices {
        if !order.contains(&d.product()) {
            order.push(d.product());
        }
    }
    let products: Vec<Value> = order
        .iter()
        .map(|product| {
            let devs: Vec<&Device> = cards
                .devices
                .iter()
                .filter(|d| d.product() == *product)
                .collect();
            let first = devs[0];
            let asked: BTreeSet<&String> = devs.iter().flat_map(|d| d.variant.keys()).collect();
            let questions: Vec<Value> = cards
                .questions
                .get(&first.family)
                .map(Vec::as_slice)
                .unwrap_or(&[])
                .iter()
                .filter(|q| asked.contains(&q.id))
                .map(|q| {
                    let text = match q.id.as_str() {
                        "ddr" => tr("Which memory does your {device} have?"),
                        _ => tr("Which screen does your {device} have?"),
                    };
                    let answers: Vec<Value> = q
                        .answers
                        .iter()
                        .map(|a| {
                            let picture = a.picture.as_ref().map(|p| {
                                json!({"file": p.file, "bytes": p.bytes, "sha256": p.sha256,
                                    "urls": p.urls, "url": p.urls.first(),
                                    "path": pictures.get(&p.sha256)})
                            });
                            json!({"value": a.value, "text": tr(&a.text),
                                "how_to_tell": tr(&a.how_to_tell), "picture": picture})
                        })
                        .collect();
                    json!({"id": q.id, "text": text.replace("{device}", &first.name),
                        "answers": answers})
                })
                .collect();
            let devices: Vec<Value> = devs
                .iter()
                .map(|d| {
                    let download = download_bytes(cards, d, &[])
                        .map(|(p, f)| p + f)
                        .ok()
                        .filter(|_| d.installable());
                    json!({"id": d.id, "answers": d.variant, "status": d.status, "level": d.level,
                        "installable": d.installable(), "reason": d.reason_text(),
                        "min_bytes": d.card.as_ref().map(|c| c.min_bytes),
                        "download_bytes": download})
                })
                .collect();
            json!({"id": product, "name": first.name, "maker": first.maker,
                "family": first.family, "soc": first.soc_name(), "questions": questions,
                "devices": devices})
        })
        .collect();
    json!({"type": "linux_catalog", "release": cards.release,
        "manifest_version": cards.manifest_version, "source": l.source, "products": products})
}

/// The `card_plan` line for `device` with the packs asked for, and the
/// space check when a copy is kept in `keep_in`.
pub fn plan_line(cards: &Cards, device: &str, packs: &[String], keep_in: Option<&Path>) -> Result<Value> {
    let d = cards.device(device)?;
    if !d.installable() {
        return Ok(json!({"type": "card_plan", "device": d.id, "device_name": d.name,
            "release": cards.release, "installable": false, "reason": d.reason_text(),
            "level": d.level, "parts": [], "image_bytes": null, "firmware": null,
            "packs": [], "download_bytes": 0, "min_bytes": null, "recommended_bytes": null,
            "space": null, "guides": guides(d, true, false)}));
    }
    let card = d.card.as_ref().expect("installable");
    let layout = cards.layout_of(d).expect("checked when loaded");
    let parts: Vec<Value> = cards
        .parts_of(d)?
        .into_iter()
        .map(|(_, _, _, p)| {
            json!({"name": p.name, "title": part_title(&p.name), "bytes": p.image_bytes,
                "download_bytes": p.bytes + p.bmap.bytes})
        })
        .collect();
    let chosen = cards.packs_of(d, packs)?;
    cards.check_packs_fit(d, &chosen)?;
    let files = cards.card_files(d, &chosen);
    let sources: BTreeSet<String> = files.iter().map(|f| f.source.display()).collect();
    let list: Vec<Value> = files
        .iter()
        .map(|f| {
            json!({"path": f.path, "purpose": f.purpose, "source": f.source.display(),
                "licence": f.licence, "licence_note": f.licence_note, "bytes": f.bytes})
        })
        .collect();
    let firmware_bytes: u64 = files.iter().map(|f| f.bytes).sum();
    let defaults: Vec<&Pack> = d.packs.iter().filter(|p| p.default).collect();
    let pack_list: Vec<Value> = d
        .packs
        .iter()
        .map(|p| {
            // A default pack fits (checked when the cards file is loaded);
            // another one fits when the card holds it with the defaults.
            let fits = p.default || {
                let mut v = defaults.clone();
                v.push(p);
                cards.packs_fit(d, &v)
            };
            json!({"id": p.id, "name": pack_title(p), "summary": pack_summary(p),
                "note": pack_note(p, fits), "default": p.default, "fits": fits,
                "on": chosen.iter().any(|c| c.id == p.id),
                "bytes": pack_bytes(d, p)})
        })
        .collect();
    let (part_bytes, fw_download) = download_bytes(cards, d, packs)?;
    let download = part_bytes + fw_download;
    let space = keep_in.map(|dir| space(cards, d, packs, dir, download));
    Ok(json!({"type": "card_plan", "device": d.id, "device_name": d.name,
        "release": cards.release, "installable": true, "reason": null, "level": d.level,
        "parts": parts, "image_bytes": layout.image_bytes,
        "firmware": {"files": files.len(), "bytes": firmware_bytes,
            "sources": sources.into_iter().collect::<Vec<_>>(), "list": list},
        "packs": pack_list, "download_bytes": download, "min_bytes": card.min_bytes,
        "recommended_bytes": card.recommended_bytes, "space": space,
        "guides": guides(d, true, false)}))
}

/// What keeping a copy of a card's downloads in `dir` needs: the bytes not
/// in its cache yet.
pub fn keep_in_need(cards: &Cards, d: &Device, packs: &[String], dir: &Path) -> Result<u64> {
    let (parts, firmware) = download_bytes(cards, d, packs)?;
    let cached = cached_bytes(cards, d, packs, &dir.join("cache").join("linux"));
    Ok((parts + firmware).saturating_sub(cached))
}

/// The space check for keeping a copy in `dir`: what isn't in its cache yet
/// against the free space of its drive (the `space` command's fields).
fn space(cards: &Cards, d: &Device, packs: &[String], dir: &Path, download: u64) -> Value {
    let cached = cached_bytes(cards, d, packs, &dir.join("cache").join("linux"));
    let need = download.saturating_sub(cached);
    match crate::disk::probe(dir) {
        Ok(p) => {
            let ok = p.free >= need;
            json!({"need": need, "free": p.free, "ok": ok,
                "reason": (!ok).then_some("not_enough_space"),
                "hint": (!ok).then(|| tr("Choose a workspace on a drive with more free space (not FAT32), or free some space."))})
        }
        Err(_) => json!({"need": need, "free": 0, "ok": false, "reason": "probe_failed",
            "hint": tr("The free space on this drive couldn't be checked. Choose another folder for the workspace.")}),
    }
}

/// Bytes of a card's downloads already in the cache folder `cache`, each
/// file counted once, as [`download_bytes`] counts them (the cache names
/// files by sha256 and name: `cardwrite::cached_as`).
fn cached_bytes(cards: &Cards, d: &Device, packs: &[String], cache: &Path) -> u64 {
    let have = |name: String, bytes: u64| {
        std::fs::metadata(cache.join(name)).is_ok_and(|m| m.is_file() && m.len() == bytes)
    };
    let cached_as = crate::cardwrite::cached_as;
    let mut seen = BTreeSet::new();
    let mut n = 0;
    if let Ok(parts) = cards.parts_of(d) {
        for (_, _, _, p) in parts {
            if seen.insert(p.sha256.clone()) && have(cached_as(&p.sha256, &p.file), p.bytes) {
                n += p.bytes;
            }
            let b = &p.bmap;
            if seen.insert(b.sha256.clone()) && have(cached_as(&b.sha256, &b.file), b.bytes) {
                n += b.bytes;
            }
        }
    }
    if let Ok(chosen) = cards.packs_of(d, packs) {
        let mut fixes = false;
        for f in cards.card_files(d, &chosen) {
            if f.link_to.is_some() {
                continue;
            }
            if f.source.kind == "thimsy-release" {
                fixes = true;
            } else if seen.insert(f.sha256.clone())
                && have(crate::cardwrite::cache_name(f), f.bytes)
            {
                n += f.bytes;
            }
        }
        if let Some(t) = cards.fixes.as_ref().filter(|_| fixes) {
            if have(cached_as(&t.sha256, &t.file), t.bytes) {
                n += t.bytes;
            }
        }
    }
    n
}
