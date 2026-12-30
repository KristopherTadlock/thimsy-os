// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What a launch is: /run/thimsy/launch.json (linux/docs/session.md, "Launches", is the contract; Nano writes it),
//! checked against its emulator definition.

use std::collections::BTreeMap;

use nano_rules::keep_rule::{self, Parked, ParkedUse};
use thimsy_base::json::{self, ParseOptions, Value};
use thimsy_base::{atomic_file, show};

use crate::core::Ms;
use crate::core::env::is_env_name;
use crate::core::launch_views::user_emulator_home;
use crate::core::module::{Context, GameInfo};
use crate::modules::shader_preload::KEY_SAFE_MODE;

pub const LAUNCH_JSON: &str = "/run/thimsy/launch.json";
/// Emulator definitions (per_device_config_plan.md 2.8). A user definition with a shipped id replaces it
/// (user_emulators_plan.md 4), so it is read first.
pub const USER_DEFINITIONS: &str = "/storage/.config/thimsy/emulators";
pub const SHIPPED_DEFINITIONS: &str = "/usr/share/thimsy/emulators";

/// The stage's graceful step when launch.json has no close_grace_ms: the stage's own default.
pub const STAGE_GRACE_MS: Ms = 3000;

/// launch.json's strings are file names as the drive has them, not always UTF-8.
const FILE_NAMES: ParseOptions = ParseOptions { any_bytes: true };

#[derive(Clone, Debug)]
pub struct Spec {
    /// The emulator definition's id
    pub definition: String,
    /// The file Nano read it from: user or image; empty when not said
    pub definition_from: &'static str,
    /// retroarch, standalone, port or app; empty until the definition says
    pub kind: Vec<u8>,
    pub argv: Vec<Vec<u8>>,
    /// launch.json's "env", in file order
    pub env: Vec<(String, Vec<u8>)>,
    /// kms, or wayland (O7's Stage)
    pub display: &'static str,
    /// linked, preload or none; empty until defaulted by kind
    pub hook: &'static str,
    /// system or preload
    pub sdl: &'static str,
    /// aarch64 or armhf; empty when unknown
    pub abi: &'static str,
    /// The connector, e.g. "DSI-1"; empty for the default
    pub output: Vec<u8>,
    /// 0, 90, 180 or 270
    pub rotation: i32,
    /// The stage's graceful step
    pub close_grace: Ms,
    /// The game's working directory; empty leaves the session's
    pub cwd: Vec<u8>,
    pub rom: Vec<u8>,
    /// The page a browser launch opens; empty for a plain start of the browser
    pub url: Vec<u8>,
    /// The definition says so (CU-BROWSER); launch.json alone never does.
    pub browser: bool,
    /// The definition is the user's own, from [`USER_DEFINITIONS`].
    pub user_definition: bool,
    /// Its settings folder, when that is one to open to it (core/launch_views.rs)
    pub user_home: Option<Vec<u8>>,
    /// Every top-level text field
    pub extra: BTreeMap<Vec<u8>, Vec<u8>>,
    /// launch.json itself, to write it back
    pub text: Vec<u8>,
}

impl Default for Spec {
    fn default() -> Self {
        Self {
            definition: String::new(),
            definition_from: "",
            kind: Vec::new(),
            argv: Vec::new(),
            env: Vec::new(),
            display: "kms",
            hook: "",
            sdl: "system",
            abi: "",
            output: Vec::new(),
            rotation: 0,
            close_grace: STAGE_GRACE_MS,
            cwd: Vec::new(),
            rom: Vec::new(),
            url: Vec::new(),
            browser: false,
            user_definition: false,
            user_home: None,
            extra: BTreeMap::new(),
            text: Vec::new(),
        }
    }
}

/// `[a-z0-9][a-z0-9._-]{0,63}`: a file name under the definition folders.
pub fn valid_definition_id(id: &[u8]) -> bool {
    let plain = |c: &u8| c.is_ascii_lowercase() || c.is_ascii_digit();
    id.len() <= 64
        && id.first().is_some_and(plain)
        && id.iter().all(|c| plain(c) || matches!(c, b'.' | b'_' | b'-'))
}

/// Without a NUL or a line's end
fn is_one_line(text: &[u8]) -> bool {
    !text.iter().any(|c| matches!(c, 0 | b'\n'))
}

/// A text field; empty when it is missing or no text.
fn field<'a>(v: &'a Value, key: &str) -> &'a [u8] {
    v[key].as_bytes().unwrap_or_default()
}

/// A text field with a few known values, the default among them when it is not empty.
fn choice(
    v: &Value,
    key: &str,
    default: &'static str,
    known: &[&'static str],
) -> Result<&'static str, String> {
    let Some(value) = v[key].as_bytes() else {
        return Ok(default);
    };
    let mut all = known.iter().copied().chain([default]);
    all.find(|one| one.as_bytes() == value).ok_or_else(|| {
        let (last, first) = known.split_last().unwrap_or((&"", &[]));
        format!("\"{key}\" must be {} or {last}", first.join(", "))
    })
}

fn parse_argv(argv: &Value) -> Result<Vec<Vec<u8>>, &'static str> {
    if argv.elements().is_empty() {
        return Err("\"argv\" must be a list of strings");
    }
    let word = |v: &Value| {
        let word = v.as_bytes().filter(|w| !w.is_empty() && !w.contains(&0));
        word.map(<[u8]>::to_vec)
    };
    let words = argv.elements().iter().map(word).collect::<Option<_>>();
    words.ok_or("\"argv\" must be a list of non-empty strings")
}

fn parse_env(env: &Value) -> Result<Vec<(String, Vec<u8>)>, String> {
    if !matches!(env, Value::Null | Value::Object(_)) {
        return Err("\"env\" must be an object of strings".into());
    }
    let entry = |(name, value): &(Vec<u8>, Value)| {
        let good = is_env_name(name).then(|| String::from_utf8(name.clone()).ok());
        let value = value.as_bytes().filter(|value| is_one_line(value));
        let entry = good.flatten().zip(value.map(<[u8]>::to_vec));
        entry.ok_or_else(|| format!("bad \"env\" entry \"{}\"", show(name)))
    };
    env.members().iter().map(entry).collect()
}

/// Parses launch.json. An error for bad JSON, a version other than 1, no definition, an empty or non-text argv, an env
/// that is not an object of NAME: text, a bad rotation or close_grace_ms (0 to 60000), or a definition_from, display,
/// hook, sdl or abi outside its set.
pub fn parse_spec(text: &[u8]) -> Result<Spec, String> {
    let v = json::parse(text, FILE_NAMES).map_err(|why| format!("not JSON: {why}"))?;
    if !matches!(v, Value::Object(_)) {
        return Err("not a JSON object".into());
    }
    if v.find(b"version").is_some_and(|n| n.as_int() != Some(1)) {
        return Err("version must be 1".into());
    }
    let definition = Some(field(&v, "definition")).filter(|id| valid_definition_id(id));
    let definition = definition.ok_or("no valid \"definition\"")?;
    let texts = v.members().iter().filter_map(|(key, value)| {
        let value = value.as_bytes()?;
        Some((key.clone(), value.to_vec()))
    });
    let mut spec = Spec {
        definition: show(definition).into_owned(),
        definition_from: choice(&v, "definition_from", "", &["user", "image"])?,
        kind: field(&v, "kind").into(),
        argv: parse_argv(&v["argv"])?,
        env: parse_env(&v["env"])?,
        output: field(&v, "output").into(),
        rom: field(&v, "rom").into(),
        extra: texts.collect(),
        text: text.into(),
        ..Spec::default()
    };
    if let Some(rotation) = v.find(b"rotation") {
        let known = [0, 90, 180, 270].into_iter();
        spec.rotation = known
            .into_iter()
            .find(|turn| rotation.as_int() == Some(i64::from(*turn)))
            .ok_or("\"rotation\" must be 0, 90, 180 or 270")?;
    }
    let grace = &v["close_grace_ms"];
    if !grace.is_null() {
        let grace = grace.as_int().filter(|ms| (0..=60000).contains(ms));
        spec.close_grace = grace.ok_or("\"close_grace_ms\" must be 0 to 60000")?;
    }
    spec.display = choice(&v, "display", "kms", &["kms", "wayland"])?;
    spec.hook = choice(&v, "hook", "", &["linked", "preload", "none"])?;
    spec.sdl = choice(&v, "sdl", "system", &["system", "preload"])?;
    spec.abi = choice(&v, "abi", "", &["aarch64", "armhf"])?;
    spec.cwd = field(&v, "cwd").into();
    if !spec.cwd.is_empty() && !(spec.cwd.starts_with(b"/") && is_one_line(&spec.cwd)) {
        return Err("\"cwd\" must be an absolute path".into());
    }
    if field(&v, "browser") == b"1" {
        spec.url = field(&v, "url").into(); // a page is a browser's alone
    }
    Ok(spec)
}

impl Spec {
    /// Its package, as the parked list names it: launch.json's, else the definition's id.
    pub fn package(&self) -> &[u8] {
        match self.named_package() {
            b"" => self.definition.as_bytes(),
            package => package,
        }
    }

    /// launch.json's "package"; empty when it has none.
    pub fn named_package(&self) -> &[u8] {
        self.extra
            .get(&b"package"[..])
            .map_or(b"", Vec::as_slice)
    }

    /// A kept launch that comes back on another screen (`output`, empty for the built-in one): the spec, and its
    /// launch.json text, name it from then on. `rotation` stays the one the program was started with, which Nano's live
    /// turn counts from (GamePause.cpp), and the program no longer turns itself.
    pub fn move_to(&mut self, output: &[u8]) {
        if let Ok(mut v @ Value::Object(_)) = json::parse(&self.text, FILE_NAMES) {
            v.set("output", output);
            // Thimsy's SDL turns a program only on the screen it was started on: a live turn is the hook's now.
            if v.find(b"sdl_program").is_some() {
                v.set("sdl_program", "0");
            }
            self.text = json::write(&v, Default::default());
        }
        self.output = output.into();
    }

    /// What it means for the parked launches (nano_rules::keep_rule), which come oldest first.
    pub fn choice<'a>(&self, parked: impl IntoIterator<Item = Parked<'a>>) -> ParkedUse {
        keep_rule::parked_choice(parked, self.package(), &self.rom, &self.url)
    }

    /// The game that the modules hear of for its environment.
    pub fn game_info(&self) -> GameInfo {
        // Not the page either: only this module needs it (keep_rule), and it may be private.
        const LEFT_OUT: [&[u8]; 6] = [
            b"definition",
            b"kind",
            b"abi",
            b"display",
            b"browser",
            b"url",
        ];
        let mut extra = self.extra.clone();
        extra.retain(|name, _| !LEFT_OUT.contains(&&name[..]));
        // The defaults the spec filled in, as fields (the raw hook mode and SDL choice), and the launch's rotation, for
        // ShaderPreload's THIMSY_PANEL_ROTATION (CU-SHADER-PKG-4)
        extra.insert(b"hook".into(), self.hook.into());
        extra.insert(b"sdl".into(), self.sdl.into());
        extra.insert(b"rotation".into(), self.rotation.to_string().into());
        if self.browser {
            extra.insert(b"browser".into(), b"1".into());
        }
        GameInfo {
            definition: self.definition.clone().into(),
            kind: self.kind.clone(),
            abi: self.abi.into(),
            hook: if self.hook == "none" { "off" } else { "on" }.into(),
            display: self.display.into(),
            extra,
        }
    }
}

// ---- The definition -------------------------------------------------------------------------------------------------

/// The kind a definition file states: its top-level "kind", else the first launch.linux entry's (an object, or a list
/// of objects). Empty when it states none.
pub fn definition_kind(definition: &Value) -> &[u8] {
    let linux = &definition["launch"]["linux"];
    let entry = linux.elements().first().unwrap_or(linux);
    let kind = definition["kind"].as_bytes();
    kind.or(entry["kind"].as_bytes()).unwrap_or_default()
}

/// The definition folders to search, in order: the user's then the shipped ones, or only the shipped ones in safe mode
/// (sys.thimsy.safe_mode=1; NanoEmuDefs does the same) and for a launch from the image's file (`from`: launch.json's
/// definition_from), whatever the user's folder holds.
pub fn definition_dirs(safe_mode: bool, from: &str) -> &'static [&'static str] {
    if safe_mode || from == "image" {
        &[SHIPPED_DEFINITIONS]
    } else {
        &[USER_DEFINITIONS, SHIPPED_DEFINITIONS]
    }
}

/// Fills the spec's kind from the definition and checks it: a launch.json kind that the definition contradicts is
/// refused, a port needs a definition that says "port" (OA-45), safe mode starts no port, and the kind must be known.
/// Defaults the hook by kind (retroarch: linked; others: preload).
pub fn check_against_definition(
    spec: &mut Spec,
    kind: &[u8],
    browser: bool,
    safe_mode: bool,
) -> Result<(), String> {
    if !kind.is_empty() {
        if !spec.kind.is_empty() && spec.kind != kind {
            let (said, is) = (show(&spec.kind), show(kind));
            return Err(format!(
                "launch.json says kind {said}, the definition says {is}"
            ));
        }
        spec.kind = kind.into();
    }
    match &spec.kind[..] {
        b"" => return Err(format!("no kind for {}", spec.definition)),
        b"retroarch" | b"standalone" | b"app" => {}
        // OA-45: uinput goes only to a port, and only the definition can say it is one.
        b"port" if kind != b"port" => return Err("only a port definition may launch a port".into()),
        b"port" if safe_mode => return Err("safe mode starts no ports".into()),
        b"port" => {}
        other => return Err(format!("unknown kind {}", show(other))),
    }
    if spec.hook.is_empty() {
        spec.hook = match &spec.kind[..] {
            b"retroarch" => "linked",
            _ => "preload",
        };
    }
    // CU-BROWSER: only the definition makes a launch a browser (padd drives it as one), and only an app is one
    // (NanoEmuDefs refuses the rest; a definition read here is held to the same).
    spec.browser = browser && spec.kind == b"app";
    if !spec.browser {
        spec.url.clear();
    }
    Ok(())
}

/// launch.json as it is now, not yet checked against its definition.
pub(super) fn read_launch_json(ctx: &Context) -> Result<Spec, String> {
    let text = atomic_file::read(&ctx.path(LAUNCH_JSON));
    let text = text.map_err(|_| format!("no {LAUNCH_JSON}"))?;
    parse_spec(&text).map_err(|why| format!("launch.json: {why}"))
}

/// Finds the spec's definition file and checks the spec against it. Refused, the spec keeps the kind that it got.
pub(super) fn check_definition(ctx: &Context, spec: &mut Spec) -> Result<(), String> {
    let safe_mode = ctx.store().get_or(KEY_SAFE_MODE, "") == b"1";
    for dir in definition_dirs(safe_mode, spec.definition_from) {
        let path = format!("{dir}/{}.json", spec.definition);
        let Ok(text) = atomic_file::read(&ctx.path(&path)) else {
            continue;
        };
        let definition = json::parse(&text, Default::default()).unwrap_or_default();
        if !matches!(definition, Value::Object(_)) {
            return Err(format!("{path} is not a JSON object"));
        }
        spec.user_definition = *dir == USER_DEFINITIONS;
        let home = field(&definition["config"], "home");
        let home = user_emulator_home(home).filter(|_| spec.user_definition);
        spec.user_home = home.map(<[u8]>::to_vec);
        let browser = matches!(definition.find(b"browser"), Some(Value::Bool(true)));
        let kind = definition_kind(&definition);
        return check_against_definition(spec, kind, browser, safe_mode);
    }
    let only = if safe_mode {
        " (safe mode: shipped ones only)"
    } else {
        ""
    };
    Err(format!("no definition {}{only}", spec.definition))
}
