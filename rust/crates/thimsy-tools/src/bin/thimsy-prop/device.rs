// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The keys that device.json gives.

use thimsy_base::config::is_valid_key;
use thimsy_base::json::{self, Value, WriteOptions};
use thimsy_base::show;

use crate::boot::{Source, Warnings};

/// The key's part that a name from a file becomes: anything but letters, digits, '_' and '-' is '_'.
pub fn key_part(name: &[u8]) -> String {
    let legal = |c: &u8| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'-');
    name.iter()
        .map(|c| if legal(c) { char::from(*c) } else { '_' })
        .collect()
}

/// A string, a bool or a number as a value; None for null, an array and an object.
pub fn scalar(value: &Value) -> Option<Vec<u8>> {
    match value {
        Value::String(s) => Some(s.clone()),
        Value::Bool(b) => Some(b.to_string().into_bytes()),
        Value::Int(_) | Value::Float(_) => Some(json::write(value, WriteOptions::default())),
        Value::Null | Value::Array(_) | Value::Object(_) => None,
    }
}

/// The display controller's video port that a member of a "panels" block is for: "0" to "3".
fn port(name: &[u8]) -> Option<String> {
    let port = key_part(name);
    matches!(port.as_bytes(), [b'0'..=b'3']).then_some(port)
}

/// device.json: explicit "props" (ro.* only), then the Android match keys from "product" (I24), then
/// ro.thimsy.device.<name> for top-level scalars, ro.thimsy.device.panel.<name> and ro.thimsy.device.audio.<name> (the
/// card D20sound waits for), then the keys derived from the fan, leds, touch, sensors, slide, pad and panels blocks.
pub fn source(d: &Value, path: &[u8], warnings: &mut Warnings) -> Source {
    let mut out = Source::new(path);
    let file = show(path);
    for (key, value) in d["props"].members() {
        match scalar(value) {
            Some(value) if key.starts_with(b"ro.") && is_valid_key(key) => out.add(key, &value),
            _ => warnings.say(format_args!(
                "{file}: props.{} ignored (only ro.* keys with scalar values)",
                show(key)
            )),
        }
    }
    product(d, &mut out);

    // The keys the init scripts (lib.sh's thimsy_family, S03modules), thimsy-session and Nano's control keys read: the
    // family, and "modules" (the out-of-tree modules S03modules loads) as one space-separated value.
    if let Some(family) = scalar(&d["family"]) {
        out.add(b"ro.thimsy.family", &family);
    }
    let modules = &d["modules"];
    if !matches!(modules, Value::Null | Value::Array(_)) {
        warnings.say(format_args!("{file}: modules ignored (not an array)"));
    }
    let mut names: Vec<&[u8]> = Vec::new();
    for module in modules.elements() {
        match module.as_bytes() {
            Some(name) if !name.is_empty() && key_part(name).as_bytes() == name => names.push(name),
            _ => warnings.say(format_args!(
                "{file}: a module name is ignored (not [A-Za-z0-9_-]+)"
            )),
        }
    }
    out.add(b"ro.thimsy.modules", &names.join(&b' '));

    let mut device = |name: &str, value: &[u8]| {
        out.add(format!("ro.thimsy.device.{name}").as_bytes(), value);
    };
    for (key, value) in d.members() {
        if let Some(value) = scalar(value) {
            device(&key_part(key), &value);
        }
    }
    // touch: the calibration flags (swap_xy, invert_x, invert_y) Nano's mounting of the touchscreen reads, W40-C10
    // (nano/platform/linux/InputPolicy.h).
    for section in ["panel", "audio", "touch"] {
        for (key, value) in d[section].members() {
            if let Some(value) = scalar(value) {
                device(&format!("{section}.{}", key_part(key)), &value);
            }
        }
    }
    // The device keys Nano's capability rules read (docs/linux/IMPLEMENTATION.md B.9 "Device keys", CU-REG-NANO-16):
    // derived from the blocks, since none of them is a top-level scalar. A block that is absent writes nothing, which
    // reads as false.
    let is_object = |v: &Value| matches!(v, Value::Object(_));
    if is_object(&d["fan"]) {
        device("fan", b"1"); // not the importer's "fans"
    }
    // leds: the RGB block thimsy-session's Leds module drives (RGB-LED, CU-RGB-LED-2), not the importer's list of
    // plain LED nodes nor a block whose control facts are still pending.
    let leds = &d["leds"];
    let zones = &leds["zones"];
    if is_object(leds)
        && leds["backend"].as_bytes() != Some(b"pending")
        && zones.elements().len() + zones.members().len() > 0
    {
        device("leds", b"1");
    }
    if d["touch"]["present"].as_bool(false) {
        device("touch", b"1");
    }
    if !d["sensors"]["accel"].is_null() {
        device("accelerometer", b"1");
    }
    if is_object(&d["slide"]) {
        device("slide", b"1");
    }
    pad(&d["pad"], &mut device);
    panels(&d["panels"], &mut device);
    out
}

fn product(d: &Value, out: &mut Source) {
    let field = |name: &str, fallback: &str| {
        let own = scalar(&d["product"][name]).filter(|v| !v.is_empty());
        own.or_else(|| scalar(&d[fallback])).unwrap_or_default()
    };
    let only = |name: &str| scalar(&d["product"][name]).unwrap_or_default();
    let fields = [
        ("manufacturer", only("manufacturer")),
        ("model", field("model", "model")),
        ("brand", only("brand")),
        ("device", field("device", "id")),
        ("name", field("name", "id")),
    ];
    for part in ["", "vendor.", "odm."] {
        for (name, value) in &fields {
            out.add(format!("ro.product.{part}{name}").as_bytes(), value);
        }
    }
    out.add(b"ro.board.platform", &field("platform", "family"));
}

fn pad(pad: &Value, device: &mut impl FnMut(&str, &[u8])) {
    let labels = &pad["labels"];
    // The function button's printed name, and that no Back button goes with it: Nano names it in its prompts, and
    // holding it is then the way Home (NanoDeviceKeys.cpp fromDeviceProps), as thimsy-padd decides from the same block.
    let hotkey = &pad["hotkey"];
    if let Some(button) = hotkey["button"].as_bytes() {
        if let Some(label) = labels.find(button).and_then(Value::as_bytes) {
            device("function_label", label);
        }
        if hotkey["back"].is_null() {
            device("function_only", b"1");
        }
    }
    // The names printed on the handheld's buttons, a key each: the button map names them so
    // (nanoseam::builtInButtonLabel, nano/platform/linux/ButtonMapPaths.cpp).
    for (button, label) in labels.members() {
        if let Some(label) = label.as_bytes() {
            device(&format!("button_label.{}", key_part(button)), label);
        }
    }
    // How its four letters lie ("nintendo", "xbox", "saturn": the RG ARC's six): the button map shows the RG ARC's as
    // games get them (nano/platform/linux/ButtonMapPaths.cpp, CU-ARCD-LABELS-3).
    if let Some(faces) = pad["face_layout"].as_bytes() {
        device("face_layout", faces);
    }
    // How many analog sticks the handheld has, "0" too: a launch tells the program (THIMSY_PAD_STICKS,
    // nano/platform/linux/Launcher.h), so ScummVM's D-pad moves its pointer where there is none. A pad block that does
    // not say (pad.sticks left out) writes nothing: not known.
    if let Value::Array(sticks) = &pad["sticks"] {
        device("sticks", sticks.len().to_string().as_bytes());
    }
}

fn panels(panels: &Value, device: &mut impl FnMut(&str, &[u8])) {
    if let Some(count) = panels["count"].as_int().filter(|n| *n >= 1) {
        device("panels", count.to_string().as_bytes());
    }
    // DUAL-PANEL (CU-DUAL-PANEL-1): which panel is Nano's main one, and a panel mounted turned, by the display
    // controller's video port (the CRTC's index), as nano-144's primary_display and persist.gsf.rot.<port> name them on
    // Android.
    if let Some(main) = panels["main"].as_int().filter(|n| (0..=3).contains(n)) {
        device("panels.main", main.to_string().as_bytes());
    }
    for (name, value) in panels["mount_rotation"].members() {
        if let (Some(port), Some(turn)) = (port(name), value.as_int()) {
            device(
                &format!("panels.mount_rotation.{port}"),
                turn.to_string().as_bytes(),
            );
        }
    }
    // DUAL-PANEL-b2 (CU-DUAL-PANEL-6): each panel's backlight, by video port, as a name under /sys/class/backlight (the
    // Control Center's brightness sliders; nano-144's persist.gammaos.nano.cc.bl_bottom and bl_top). A name that could
    // leave that folder is skipped.
    for (name, value) in panels["backlight"].members() {
        let (Some(port), Some(light)) = (port(name), value.as_bytes()) else {
            continue;
        };
        let legal = |c: &u8| c.is_ascii_alphanumeric() || b"_-.:".contains(c);
        if (1..=64).contains(&light.len()) && light[0] != b'.' && light.iter().all(legal) {
            device(&format!("panels.backlight.{port}"), light);
        }
    }
    // DUAL-PANEL-b3 (CU-DUAL-PANEL-7): each panel's touch screen, by video port, as its evdev name (the Control Center's
    // touches; nano-144's persist.gammaos.nano.cc.touchdev and cc.topdev). Printable ASCII, not starting with a space,
    // and short enough for a key's value.
    for (name, value) in panels["touch"].members() {
        let (Some(port), Some(screen)) = (port(name), value.as_bytes()) else {
            continue;
        };
        let printable = |c: &u8| (b' '..=b'~').contains(c);
        if (1..=79).contains(&screen.len()) && screen[0] != b' ' && screen.iter().all(printable) {
            device(&format!("panels.touch.{port}"), screen);
        }
    }
}
