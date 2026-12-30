// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A theme's capabilities.xml: what there is to choose in it.

use crate::xml::{self, Document};

use super::text::trim;
use crate::esde_files::read_file;

/// A capabilities.xml over 1 MB is none.
const MAX_BYTES: u64 = 1 << 20;

/// A variant or a color scheme.
#[derive(Clone, Debug, PartialEq)]
pub struct Capability {
    pub name: Vec<u8>,
    pub label: Vec<u8>,
    pub selectable: bool,
    /// The variant for a system without videos, and the one for a system without media; empty for none.
    pub no_videos: Vec<u8>,
    pub no_media: Vec<u8>,
    /// Which media the second is about: it counts when no game of the system has any of these.
    pub no_media_types: Vec<Vec<u8>>,
}
crate::wire_struct!(Capability {
    name,
    label,
    selectable,
    no_videos,
    no_media,
    no_media_types
});

/// How one view goes over into another (nanoesde::XsAnim).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Animation {
    #[default]
    Instant,
    Slide,
    Fade,
}
crate::wire_enum!(Animation { Instant = 0, Slide = 1, Fade = 2 });

/// A named set of them.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Transitions {
    pub name: Vec<u8>,
    pub system_to_system: Animation,
    pub system_to_gamelist: Animation,
    pub gamelist_to_gamelist: Animation,
    pub gamelist_to_system: Animation,
}
crate::wire_struct!(Transitions {
    name,
    system_to_system,
    system_to_gamelist,
    gamelist_to_gamelist,
    gamelist_to_system
});

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Capabilities {
    /// The name to show, if it has one.
    pub theme_name: Vec<u8>,
    pub variants: Vec<Capability>,
    pub color_schemes: Vec<Capability>,
    pub font_sizes: Vec<Vec<u8>>,
    pub aspect_ratios: Vec<Vec<u8>>,
    pub languages: Vec<Vec<u8>>,
    pub transitions: Vec<Transitions>,
}
crate::wire_struct!(Capabilities {
    theme_name,
    variants,
    color_schemes,
    font_sizes,
    aspect_ratios,
    languages,
    transitions
});

/// An element's text without the space around it; nothing when it has none.
fn text_of(element: xml::Element) -> Vec<u8> {
    element
        .text()
        .map_or_else(Vec::new, |text| trim(&text).to_vec())
}

fn name_of(element: xml::Element) -> Vec<u8> {
    element
        .attribute("name")
        .map_or_else(Vec::new, |name| name.into_owned())
}

/// The capabilities of the theme in this folder. None: there are none, and it is no theme.
pub fn read(folder: &[u8]) -> Option<Capabilities> {
    let path = [folder, b"/capabilities.xml"].concat();
    let metadata = std::fs::metadata(crate::path(&path)).ok()?;
    if !metadata.is_file() || metadata.len() > MAX_BYTES {
        return None;
    }
    let text = read_file(&path)?;
    let document = Document::parse(&text)?;
    let root = document.top().child("themeCapabilities")?;

    let mut all = Capabilities::default();
    for one in root.children() {
        match one.name() {
            b"variant" => all.variants.push(variant(one)),
            b"colorScheme" => all.color_schemes.push(named(one)),
            b"transitions" => all.transitions.push(transitions(one)),
            _ if one.text().is_none() => {}
            // As ES-DE shows it.
            b"themeName" => all.theme_name = text_of(one),
            b"fontSize" => all.font_sizes.push(text_of(one)),
            b"aspectRatio" => all.aspect_ratios.push(text_of(one)),
            b"language" => all.languages.push(text_of(one)),
            _ => {}
        }
    }
    all.variants.retain(|one| !one.name.is_empty());
    all.color_schemes.retain(|one| !one.name.is_empty());
    all.transitions.retain(|one| !one.name.is_empty());
    Some(all)
}

fn named(element: xml::Element) -> Capability {
    Capability {
        name: name_of(element),
        label: label(element),
        selectable: true,
        no_videos: Vec::new(),
        no_media: Vec::new(),
        no_media_types: Vec::new(),
    }
}

fn variant(element: xml::Element) -> Capability {
    let mut variant = named(element);
    for one in element.children() {
        match one.name() {
            // As ES-DE: yes, unless it begins as "0", "false" and "no" do.
            b"selectable" => {
                variant.selectable = !text_of(one).first().is_some_and(|c| b"0fFnN".contains(c));
            }
            b"override" => {
                let text = |name| one.child(name).map_or_else(Vec::new, text_of);
                let variant_to_use = text("useVariant");
                if variant_to_use.is_empty() {
                    continue;
                }
                match text("trigger").as_slice() {
                    b"noVideos" => variant.no_videos = variant_to_use,
                    b"noMedia" => {
                        variant.no_media = variant_to_use;
                        let list = text("mediaType");
                        let types = list
                            .split(|&c| c == b',' || xml::is_space(c))
                            .filter(|one| !one.is_empty());
                        variant.no_media_types.extend(types.map(<[u8]>::to_vec));
                        // ES-DE's for an empty list.
                        if variant.no_media_types.is_empty() {
                            variant.no_media_types.push(b"miximage".to_vec());
                        }
                    }
                    _ => {}
                }
            }
            _ => {}
        }
    }
    variant
}

/// A theme can have a label for each language. Nano's options are in English, so the American one is taken, else the
/// British, else the one of no language, else the first there is.
fn label(element: xml::Element) -> Vec<u8> {
    let labels: Vec<_> = element
        .children_named("label")
        .map(|one| (one.attribute("language"), text_of(one)))
        .filter(|(_, text)| !text.is_empty())
        .collect();
    let of = |language: Option<&[u8]>| labels.iter().find(|(l, _)| l.as_deref() == language);
    of(Some(b"en_US"))
        .or_else(|| of(Some(b"en_GB")))
        .or_else(|| of(None))
        .or_else(|| labels.first())
        .map_or_else(Vec::new, |(_, text)| text.clone())
}

fn transitions(element: xml::Element) -> Transitions {
    let mut all = Transitions {
        name: name_of(element),
        ..Transitions::default()
    };
    for one in element.children() {
        let place = match one.name() {
            b"systemToSystem" => &mut all.system_to_system,
            b"systemToGamelist" => &mut all.system_to_gamelist,
            b"gamelistToGamelist" => &mut all.gamelist_to_gamelist,
            b"gamelistToSystem" => &mut all.gamelist_to_system,
            _ => continue,
        };
        *place = match text_of(one).as_slice() {
            b"slide" => Animation::Slide,
            b"fade" => Animation::Fade,
            _ => Animation::Instant,
        };
    }
    all
}

/// The variant to load for a system: the one that the variant in use names for a system without media, else without
/// videos, where the system has none; else `selected` as it is. The variant in use is `selected`, or the theme's first
/// when none was selected or one that the theme does not have, as when it is loaded. `has_media` says whether a game of
/// the system has media of any of these types, and is only asked when that matters.
pub fn variant_for_media(
    selected: &[u8],
    variants: &[Capability],
    mut has_media: impl FnMut(&[Vec<u8>]) -> bool,
) -> Vec<u8> {
    let used = variants
        .iter()
        .find(|one| one.name == selected)
        .or(variants.first());
    let instead = used.and_then(|used| {
        if !used.no_media.is_empty() && !has_media(&used.no_media_types) {
            Some(&used.no_media)
        } else if !used.no_videos.is_empty() && !has_media(&[b"video".to_vec()]) {
            Some(&used.no_videos)
        } else {
            None
        }
        .filter(|instead| **instead != used.name)
    });
    instead.map_or(selected, Vec::as_slice).to_vec()
}
