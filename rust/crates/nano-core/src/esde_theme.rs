// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Reads an ES-DE theme set into the elements of its views, each with its properties (nano/NanoEsdeTheme.h,
//! nano/docs/THEME_ENGINE.md for the format).
//!
//! The order is that of ES-DE's ThemeData. A variable gets its value where it is defined, and a property where its view
//! is read, from the variables there are at that moment. In each file come its own variables, then its color scheme,
//! font size and language, its includes with all that is in them, its views, and last its variants and aspect ratios.
//! Which value a property ends up with depends on that order: a theme that sets its positions for 4:3 in a file that
//! theme.xml includes before its own views relies on it.
//!
//! A theme comes from the network or from a card. It reads and names files in its own folder alone, and it is refused
//! once it takes more than its share ([`variables`]).

mod capabilities;
mod properties;
mod text;
mod variables;

use std::borrow::Cow;
use std::cmp::Ordering;
use std::collections::BTreeMap;
use std::ffi::OsString;
use std::os::unix::ffi::OsStringExt;
use std::sync::atomic::AtomicBool;

use crate::esde_files::read_file;
use crate::wire::{Element as ListElement, Out, Put};
use crate::xml::{self, Document};

pub use capabilities::{
    Animation, Capabilities, Capability, Transitions, read as read_capabilities, variant_for_media,
};
pub use properties::{Kind, Value};
pub use variables::Stats;

use text::{folder_of, is_in, is_relative, names, normalized, resolved, trim};
use variables::{Budget, DOES_NOT_APPLY, Stop, System, Variables, put_in};

/// Elements of one view: each is drawn in every frame. The rest are left out.
const MAX_ELEMENTS: usize = 2000;
/// Includes inside each other.
const MAX_INCLUDES: usize = 40;
/// Log lines about paths outside the theme's folder.
const MAX_PATH_WARNINGS: usize = 8;

/// The theme to load, and the choices made in it.
#[derive(Clone, Debug, Default)]
pub struct Request {
    pub folder: Vec<u8>,
    /// A folder in it with a theme.xml of its own, which is taken before the theme's.
    pub system: Vec<u8>,
    pub variant: Vec<u8>,
    pub color_scheme: Vec<u8>,
    /// "" or "automatic" for the one nearest to the screen.
    pub aspect_ratio: Vec<u8>,
    pub font_size: Vec<u8>,
    /// Width by height.
    pub screen: f32,
    /// Nano's language, as "en_US".
    pub locale: Vec<u8>,
    /// The variables there are before the theme's own: `system.theme` and so on.
    pub variables: Vec<(Vec<u8>, Vec<u8>)>,
}
crate::wire_struct!(Request {
    folder,
    system,
    variant,
    color_scheme,
    aspect_ratio,
    font_size,
    screen,
    locale,
    variables
});

/// What an element is (its tag) and its name.
type Key = (&'static str, Vec<u8>);
type Properties = BTreeMap<Vec<u8>, Value>;

/// One view, "system" or "gamelist". The keys give the elements their order.
#[derive(Debug, Default, PartialEq)]
pub struct View {
    pub elements: BTreeMap<Key, Properties>,
}

impl View {
    /// The elements' places as they are drawn: by their zIndex, and in their own order where that is the same.
    pub fn draw_order(&self) -> Vec<u32> {
        let depth = |((kind, _), properties): (&Key, &Properties)| match properties
            .get(b"zIndex".as_slice())
        {
            Some(Value::Float(depth)) => *depth,
            _ => default_depth(kind),
        };
        let depths: Vec<f32> = self.elements.iter().map(depth).collect();
        let mut order: Vec<u32> = (0..depths.len() as u32).collect();
        order.sort_by(|&a, &b| {
            let (a, b) = (depths[a as usize], depths[b as usize]);
            a.partial_cmp(&b).unwrap_or(Ordering::Equal)
        });
        order
    }
}

impl Put for View {
    fn put(&self, out: &mut Out) {
        out.list(self.elements.len());
        for ((kind, name), properties) in &self.elements {
            out.put((*kind, name));
            out.list(properties.len());
            for one in properties {
                out.put(one);
            }
        }
        out.put(self.draw_order());
    }
}
impl ListElement for View {}

fn default_depth(kind: &str) -> f32 {
    match kind {
        "image" | "video" => 30.0,
        "animation" | "badges" => 35.0,
        "gamelistinfo" | "rating" => 45.0,
        "carousel" | "grid" | "textlist" => 50.0,
        "helpsystem" | "systemstatus" | "clock" => 1000.0,
        _ => 40.0,
    }
}

/// What a load gives.
#[derive(Debug, Default, PartialEq)]
pub struct Loaded {
    /// Why there is no theme; empty when there is one.
    pub error: String,
    pub capabilities: Option<Capabilities>,
    /// The aspect ratio that was taken.
    pub aspect_ratio: Vec<u8>,
    /// How the system view goes over into a game list, and back.
    pub to_gamelist: Animation,
    pub to_system: Animation,
    pub stats: Stats,
    /// The views by name; none when there is no theme.
    pub views: BTreeMap<&'static str, View>,
}

impl Put for Loaded {
    fn put(&self, out: &mut Out) {
        out.put((&self.error, &self.capabilities, &self.aspect_ratio));
        out.put((self.to_gamelist, self.to_system, self.stats));
        out.list(self.views.len());
        for one in &self.views {
            out.put(one);
        }
    }
}

/// Loads a theme. `cancelled` ends it at any time, and `log` gets a line about each thing in the theme that is left
/// out.
pub fn load(request: &Request, cancelled: &AtomicBool, log: &mut dyn FnMut(&[u8])) -> Loaded {
    let mut loaded = Loaded::default();
    let Some(capabilities) = capabilities::read(&request.folder) else {
        loaded.error = "missing or invalid capabilities.xml".into();
        return loaded;
    };
    let mut loader = Loader::new(request, &capabilities, cancelled, log);
    loaded.error = match loader.run(request) {
        Ok(()) => {
            loaded.views = std::mem::take(&mut loader.views);
            String::new()
        }
        Err(error) => error,
    };
    loaded.aspect_ratio = loader.choice.aspect_ratio;
    (loaded.to_gamelist, loaded.to_system) = loader.transitions;
    loaded.stats = loader.budget.stats;
    loaded.capabilities = Some(capabilities);
    loaded
}

/// Which of the theme's blocks count.
struct Choice {
    variant: Vec<u8>,
    color_scheme: Vec<u8>,
    aspect_ratio: Vec<u8>,
    font_size: Vec<u8>,
    language: Vec<u8>,
}

impl Choice {
    fn new(request: &Request, capabilities: &Capabilities) -> Self {
        // One that the theme does not have is its first; any where it has none.
        let one_of = |wanted: &Vec<u8>, all: &[Capability]| match all.first() {
            Some(first) if !all.iter().any(|one| one.name == *wanted) => first.name.clone(),
            _ => wanted.clone(),
        };
        Self {
            variant: one_of(&request.variant, &capabilities.variants),
            color_scheme: one_of(&request.color_scheme, &capabilities.color_schemes),
            aspect_ratio: aspect_ratio(
                &request.aspect_ratio,
                &capabilities.aspect_ratios,
                request.screen,
            ),
            font_size: font_size(&request.font_size, &capabilities.font_sizes),
            language: language(&request.locale, &capabilities.languages),
        }
    }
}

/// ES-DE's default is "medium", and it sorts a theme's sizes with that one first, so the first in the file is not what
/// an unknown size stands for: only a theme without a medium one has its first.
fn font_size(wanted: &[u8], all: &[Vec<u8>]) -> Vec<u8> {
    let has = |size: &[u8]| all.iter().any(|one| one == size);
    match all.first() {
        _ if has(wanted) => wanted.to_vec(),
        Some(first) if !has(b"medium") => first.clone(),
        _ => b"medium".to_vec(),
    }
}

/// ES-DE's identifiers and the numbers it compares with the screen (ThemeData's sAspectRatioMap).
const ASPECT_RATIOS: [(&str, f32); 23] = [
    ("16:9", 1.7777),
    ("16:9_vertical", 0.5625),
    ("16:10", 1.6),
    ("16:10_vertical", 0.625),
    ("3:2", 1.5),
    ("3:2_vertical", 0.6667),
    ("4:3", 1.3333),
    ("4:3_vertical", 0.75),
    ("5:3", 1.6667),
    ("5:3_vertical", 0.6),
    ("5:4", 1.25),
    ("5:4_vertical", 0.8),
    ("8:7", 1.1429),
    ("8:7_vertical", 0.875),
    ("19.5:9", 2.1667),
    ("19.5:9_vertical", 0.4615),
    ("20:9", 2.2222),
    ("20:9_vertical", 0.45),
    ("21:9", 2.3703),
    ("21:9_vertical", 0.4219),
    ("32:9", 3.5555),
    ("32:9_vertical", 0.2813),
    ("1:1", 1.0),
];

/// One that the theme does not have is "automatic", as one that was kept from another theme may be. That starts from
/// 16:9, as ES-DE does, and takes another only where it is nearer to the screen: on a 16:9 screen a theme that has
/// 16:10 and no 16:9 shows its plain layout. A theme without any aspect ratios takes no part in this.
fn aspect_ratio(wanted: &[u8], all: &[Vec<u8>], screen: f32) -> Vec<u8> {
    if all.is_empty() || (wanted != b"automatic" && all.iter().any(|one| one == wanted)) {
        return wanted.to_vec();
    }
    let mut best = ("16:9", (ASPECT_RATIOS[0].1 - screen).abs());
    for one in all {
        let known = ASPECT_RATIOS
            .iter()
            .find(|(name, _)| name.as_bytes() == one);
        if let Some((name, ratio)) = known {
            let distance = (ratio - screen).abs();
            if distance < best.1 {
                best = (name, distance);
            }
        }
    }
    best.0.into()
}

/// As ES-DE's automatic one: Nano's, else the first of the same language, else American English, which every theme with
/// languages has to have. Nothing for a theme without.
fn language(locale: &[u8], all: &[Vec<u8>]) -> Vec<u8> {
    if all.is_empty() {
        return Vec::new();
    }
    let start = |name: &[u8]| name[..name.len().min(2)].to_vec();
    all.iter()
        .find(|one| *one == locale)
        .or_else(|| all.iter().find(|one| start(one) == start(locale)))
        .map_or_else(|| b"en_US".to_vec(), Clone::clone)
}

struct Loader<'a> {
    choice: Choice,
    /// The theme's sets of animations, and those that count: its first, or the one its variant names.
    all_transitions: &'a [Transitions],
    transitions: (Animation, Animation),
    /// The theme's folder without "." and "..", and where it really is.
    folder: Vec<u8>,
    real_folder: Vec<u8>,
    /// The files that are being read, each included by the one before.
    including: Vec<Vec<u8>>,
    variables: Variables,
    views: BTreeMap<&'static str, View>,
    budget: Budget<'a>,
    path_warnings: usize,
    log: &'a mut dyn FnMut(&[u8]),
}

/// A theme file's text and where it really is.
struct File {
    text: Vec<u8>,
    real: Vec<u8>,
}

fn real_path(path: &[u8]) -> Option<Vec<u8>> {
    let real = std::fs::canonicalize(crate::path(path)).ok()?;
    Some(OsString::from(real).into_vec())
}

impl<'a> Loader<'a> {
    fn new(
        request: &Request,
        capabilities: &'a Capabilities,
        cancelled: &'a AtomicBool,
        log: &'a mut dyn FnMut(&[u8]),
    ) -> Self {
        let mut loader = Self {
            choice: Choice::new(request, capabilities),
            all_transitions: &capabilities.transitions,
            transitions: Default::default(),
            folder: normalized(&request.folder),
            real_folder: real_path(&request.folder).unwrap_or_default(),
            including: Vec::new(),
            variables: request.variables.iter().cloned().collect(),
            views: BTreeMap::new(),
            budget: Budget::new(cancelled),
            path_warnings: 0,
            log,
        };
        if let Some(first) = capabilities.transitions.first() {
            loader.set_transitions(first);
        }
        loader
    }

    fn warn(&mut self, parts: &[&[u8]]) {
        (self.log)(&parts.concat());
    }

    fn run(&mut self, request: &Request) -> Result<(), String> {
        let own = [&request.folder, b"/".as_slice(), &request.system].concat();
        let file = [&own, &request.folder]
            .map(|folder| [folder, b"/theme.xml".as_slice()].concat())
            .into_iter()
            .find(|file| crate::path(file).exists())
            .ok_or("missing theme.xml")?;

        let refused = |theme: &mut Self, why: &str| {
            let folder = &request.folder;
            theme.warn(&[b"theme ", folder, b" refused: ", why.as_bytes()]);
        };
        let file_read = match self.file(&file) {
            Ok(read) => read,
            Err(Stop::Cancelled) => return Err("cancelled".into()),
            Err(Stop::Limit(why)) => {
                refused(self, why);
                return Err(why.into());
            }
        };
        let read = file_read.ok_or("theme.xml parse error")?;
        let document = self.document(&read, &file).ok_or("theme.xml parse error")?;
        let root = document
            .top()
            .child("theme")
            .ok_or("theme.xml parse error")?;
        self.including.push(read.real.clone());
        let done = self.theme(root, folder_of(&file));
        self.budget.stats.vars = self.variables.len();
        // A cancel counts at any time, also after the last file.
        match done.and_then(|()| self.budget.go_on()) {
            Ok(()) => {}
            Err(Stop::Cancelled) => return Err("cancelled".into()),
            Err(Stop::Limit(why)) => {
                refused(self, why);
                return Err(format!("theme too large: {why}"));
            }
        }
        for view in self.views.values_mut() {
            keep_one_primary(view);
        }
        Ok(())
    }

    /// Reads a theme file, which counts against the theme's limits. None: it is missing, no file, or outside the
    /// theme's folder.
    fn file(&mut self, path: &[u8]) -> Result<Option<File>, Stop> {
        self.budget.go_on()?;
        let Some(real) = real_path(path) else {
            return Ok(None);
        };
        // Links are followed, so where it really is counts.
        if !is_in(&real, &self.real_folder) {
            self.warn(&[b"include outside the theme folder ignored: ", path]);
            return Ok(None);
        }
        let Ok(metadata) = std::fs::metadata(crate::path(&real)) else {
            return Ok(None);
        };
        if !metadata.is_file() {
            return Ok(None);
        }
        self.budget.file(metadata.len())?;
        let text = read_file(&real).unwrap_or_default();
        Ok(Some(File { text, real }))
    }

    fn document<'d>(&mut self, file: &'d File, path: &[u8]) -> Option<Document<'d>> {
        let document = Document::parse(&file.text);
        if document.is_none() {
            self.warn(&[b"XML parse failed: ", path]);
        }
        document
    }

    fn put_in<'t>(&mut self, text: &'t [u8], system: System) -> Result<Cow<'t, [u8]>, Stop> {
        put_in(text, &self.variables, system, &mut self.budget)
    }

    /// A theme file. `base` is the folder it is in, as its paths see it.
    fn theme(&mut self, root: xml::Element, base: &[u8]) -> Result<(), Stop> {
        self.budget.go_on()?;
        self.transitions(root);
        self.block(root, base)?;
        self.variants(root, base)?;
        self.aspect_ratios(root, base)
    }

    /// What a file, a variant and an aspect ratio have in common.
    fn block(&mut self, node: xml::Element, base: &[u8]) -> Result<(), Stop> {
        self.variables(node, base)?;
        for one in node.children_named("colorScheme") {
            // Unlike a variant, a color scheme has no name for all.
            let times = times(one, &[&self.choice.color_scheme]);
            self.settings(one, times, base)?;
        }
        for one in node.children_named("fontSize") {
            let times = times(one, &[&self.choice.font_size, b"all"]);
            self.settings(one, times, base)?;
        }
        for one in node.children_named("language") {
            let times = match one.attribute("name") {
                Some(_) => times(one, &[&self.choice.language]),
                None => 1,
            };
            self.settings(one, times, base)?;
        }
        self.includes(node, base)?;
        self.views(node, base)
    }

    fn settings(&mut self, node: xml::Element, times: usize, base: &[u8]) -> Result<(), Stop> {
        for _ in 0..times {
            self.variables(node, base)?;
            self.includes(node, base)?;
        }
        Ok(())
    }

    fn variants(&mut self, node: xml::Element, base: &[u8]) -> Result<(), Stop> {
        for one in node.children_named("variant") {
            for _ in 0..times(one, &[&self.choice.variant, b"all"]) {
                self.transitions(one);
                self.block(one, base)?;
                self.aspect_ratios(one, base)?;
            }
        }
        Ok(())
    }

    fn aspect_ratios(&mut self, node: xml::Element, base: &[u8]) -> Result<(), Stop> {
        for one in node.children_named("aspectRatio") {
            for _ in 0..times(one, &[&self.choice.aspect_ratio]) {
                self.block(one, base)?;
            }
        }
        Ok(())
    }

    /// `<transitions>name</transitions>` takes one of the capabilities' sets.
    fn transitions(&mut self, node: xml::Element) {
        let Some(name) = node.child("transitions").and_then(xml::Element::text) else {
            return;
        };
        let name = trim(&name);
        if let Some(set) = self.all_transitions.iter().find(|one| one.name == name) {
            self.set_transitions(set);
        }
    }

    fn set_transitions(&mut self, set: &Transitions) {
        self.transitions = (set.system_to_gamelist, set.gamelist_to_system);
    }

    fn variables(&mut self, node: xml::Element, base: &[u8]) -> Result<(), Stop> {
        for block in node.children_named("variables") {
            for one in block.children() {
                self.budget.value()?;
                let text = one.text().unwrap_or_default();
                let value = self.put_in(&text, System::Kept)?;
                let value = trim(&value);
                if value.is_empty() {
                    continue; // as ES-DE
                }
                // Such a path starts from the file that defines the variable, wherever it is used.
                let value = if is_relative(value) {
                    resolved(value, base)
                } else {
                    value.to_vec()
                };
                self.variables.insert(one.name().to_vec(), value);
            }
        }
        Ok(())
    }

    fn includes(&mut self, node: xml::Element, base: &[u8]) -> Result<(), Stop> {
        for one in node.children_named("include") {
            let Some(text) = one.text() else { continue };
            // With the system's names in it: a theme can have a file for each.
            let path = resolved(&self.put_in(trim(&text), System::Resolved)?, base);
            let Some(file) = self.file(&path)? else {
                continue;
            };
            let Some(document) = self.document(&file, &path) else {
                continue;
            };
            let Some(root) = document.top().child("theme") else {
                continue;
            };
            // A file that includes itself, directly or through others, twice each time, would double the work at every
            // level.
            if self.including.contains(&file.real) {
                self.warn(&[b"include cycle ignored: ", &path]);
                continue;
            }
            if self.including.len() > MAX_INCLUDES {
                continue;
            }
            self.including.push(file.real.clone());
            self.theme(root, folder_of(&path))?;
            self.including.pop();
        }
        Ok(())
    }

    fn views(&mut self, node: xml::Element, base: &[u8]) -> Result<(), Stop> {
        for block in node.children_named("view") {
            let list = block.attribute("name").unwrap_or_default();
            for name in names(&list) {
                let views: &[&'static str] = match name {
                    b"all" => &["system", "gamelist"],
                    b"system" => &["system"],
                    b"gamelist" => &["gamelist"],
                    _ => continue,
                };
                for view in views {
                    self.view(view, block, base)?;
                }
            }
        }
        Ok(())
    }

    fn view(&mut self, view: &'static str, block: xml::Element, base: &[u8]) -> Result<(), Stop> {
        self.views.entry(view).or_default();
        for one in block.children() {
            let Some((kind, known)) = properties::of(one.name()) else {
                continue;
            };
            let list = one.attribute("name").unwrap_or_default();
            for name in names(&list) {
                self.budget.value()?;
                let key = (kind, name.to_vec());
                let elements = &mut self.views.entry(view).or_default().elements;
                if elements.len() >= MAX_ELEMENTS && !elements.contains_key(&key) {
                    continue;
                }
                let mut element = elements.remove(&key).unwrap_or_default();
                for property in one.children() {
                    self.budget.value()?;
                    if let Some((name, value)) = self.property(property, known, base)? {
                        element.insert(name, value);
                    }
                }
                let elements = &mut self.views.entry(view).or_default().elements;
                elements.insert(key, element);
            }
        }
        Ok(())
    }

    /// A property's name and value. None for one that Nano does not know, or that is empty or does not apply.
    fn property(
        &mut self,
        property: xml::Element,
        known: &properties::Table,
        base: &[u8],
    ) -> Result<Option<(Vec<u8>, Value)>, Stop> {
        let mut name = property.name().to_vec();
        let kind = match property.name() {
            // An icon of the theme's own for a badge or a button, kept as "customIcon:<which>".
            b"customIcon" | b"customButtonIcon" | b"customBadgeIcon" => {
                let which = ["icon", "button", "badge"]
                    .into_iter()
                    .find_map(|which| property.attribute(which));
                let Some(which) = which else { return Ok(None) };
                name.extend([b":", which.as_ref()].concat());
                Kind::Path
            }
            name => match known.get(name) {
                Some(kind) => *kind,
                None => return Ok(None),
            },
        };
        let system = match kind {
            Kind::Path => System::Kept,
            _ => System::Resolved,
        };
        let raw = property.text().unwrap_or_default();
        let text = self.put_in(&raw, system)?;
        let text = trim(&text);
        if text.is_empty() || text.contains(&DOES_NOT_APPLY) {
            return Ok(None);
        }
        if kind != Kind::Path {
            return Ok(Some((name, Value::read(kind, text))));
        }
        // A theme may not point a picture, a font or a sound at the rest of the file system.
        let path = resolved(text, base);
        if !is_in(&path, &self.folder) {
            if self.path_warnings < MAX_PATH_WARNINGS {
                self.warn(&[b"path outside the theme folder ignored: ", &path]);
            }
            self.path_warnings += 1;
            return Ok(None);
        }
        Ok(Some((name, Value::Path(path))))
    }
}

/// How many of the names that a block has are wanted: it is read once for each.
fn times(node: xml::Element, wanted: &[&[u8]]) -> usize {
    let list = node.attribute("name").unwrap_or_default();
    let names = names(&list);
    names.iter().filter(|name| wanted.contains(name)).count()
}

/// ES-DE makes one carousel, grid or text list of a view: the first by its key. It gets the properties of all others of
/// its kind too, a later one's over an earlier one's, and those of another kind are left out. A theme that has one for
/// both views under two names, "system-carousel,games-carousel", has two in each view otherwise, and the empty one is
/// drawn over the other.
fn keep_one_primary(view: &mut View) {
    let is_primary = |kind: &str| matches!(kind, "carousel" | "grid" | "textlist");
    let mut primaries = view
        .elements
        .extract_if(.., |(kind, _), _| is_primary(kind));
    let Some((key, mut properties)) = primaries.next() else {
        return;
    };
    for ((kind, _), more) in primaries {
        if kind == key.0 {
            properties.extend(more);
        }
    }
    view.elements.insert(key, properties);
}

#[cfg(test)]
mod tests;
