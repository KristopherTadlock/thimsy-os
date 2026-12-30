// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The elements a theme can have and their properties, and a property's value read from its text.

use std::collections::HashMap;
use std::sync::LazyLock;

use crate::number::{leading_float, leading_unsigned};
use crate::wire::{Element, Out, Put};
use crate::xml::is_space;

use super::text::trim;

/// What a property's text says.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    /// Two numbers.
    Pair,
    Path,
    /// `RRGGBB` or `RRGGBBAA`.
    Color,
    Text,
    Float,
    Unsigned,
    Bool,
}

#[derive(Clone, Debug, PartialEq)]
pub enum Value {
    Pair([f32; 2]),
    Path(Vec<u8>),
    /// 0xRRGGBBAA
    Color(u32),
    Text(Vec<u8>),
    Float(f32),
    Unsigned(u32),
    Bool(bool),
}

/// As its nanoesde::PropType and what is in it.
impl Put for Value {
    fn put(&self, out: &mut Out) {
        match self {
            Value::Pair(pair) => out.put((1, pair[0], pair[1])),
            Value::Path(path) => out.put((2, path)),
            Value::Text(text) => out.put((3, text)),
            Value::Color(color) => out.put((4, color)),
            Value::Unsigned(number) => out.put((5, number)),
            Value::Float(number) => out.put((6, number)),
            Value::Bool(yes) => out.put((7, yes)),
        }
    }
}
impl Element for Value {}

impl Value {
    /// The value of a property that is no path, from its text, which is not empty and has no space around it. What does
    /// not fit its kind is 0, and a color white.
    pub fn read(kind: Kind, text: &[u8]) -> Value {
        match kind {
            Kind::Pair => Value::Pair(pair(text)),
            Kind::Path => Value::Path(text.to_vec()),
            Kind::Color => Value::Color(color(text)),
            Kind::Text => Value::Text(text.to_vec()),
            Kind::Float => {
                Value::Float(leading_float(text).map_or(0.0, |(number, _)| tame(number)))
            }
            // The low half of what C's strtoul gives.
            Kind::Unsigned => Value::Unsigned(leading_unsigned(text, 10) as u32),
            // As ES-DE, by its first letter: "True", "yes" and "1" are all yes.
            Kind::Bool => Value::Bool(text.first().is_some_and(|c| b"1tTyY".contains(c))),
        }
    }
}

/// A theme's number: not "nan" or "inf" (0), and within 10000 either way, far past any position, size or time.
fn tame(number: f32) -> f32 {
    if number.is_finite() {
        number.clamp(-10000.0, 10000.0)
    } else {
        0.0
    }
}

fn pair(mut text: &[u8]) -> [f32; 2] {
    let mut pair = [0.0; 2];
    for one in &mut pair {
        while let [c, rest @ ..] = text
            && is_space(*c)
        {
            text = rest;
        }
        let Some((number, size)) = leading_float(text) else {
            break;
        };
        *one = tame(number);
        text = &text[size..];
    }
    pair
}

fn color(text: &[u8]) -> u32 {
    let digits = trim(text);
    let digits = digits.strip_prefix(b"#").unwrap_or(digits);
    match digits.len() {
        6 => leading_unsigned(&[digits, b"FF"].concat(), 16) as u32,
        8 => leading_unsigned(digits, 16) as u32,
        _ => u32::MAX,
    }
}

/// An element's properties by their names.
pub type Table = HashMap<&'static [u8], Kind>;

/// An element that Nano draws, its name and its properties. None for any other.
pub fn of(element: &[u8]) -> Option<(&'static str, &'static Table)> {
    static TABLE: LazyLock<HashMap<&[u8], (&str, Table)>> = LazyLock::new(|| {
        let properties = |kinds: &[(Kind, &'static str)]| {
            let named = |&(kind, names): &(Kind, &'static str)| {
                names
                    .split_whitespace()
                    .map(move |name| (name.as_bytes(), kind))
            };
            kinds.iter().flat_map(named).collect()
        };
        let element =
            |&(name, kinds): &(&'static str, _)| (name.as_bytes(), (name, properties(kinds)));
        ELEMENTS.iter().map(element).collect()
    });
    TABLE
        .get(element)
        .map(|(name, properties)| (*name, properties))
}

/// Mirrors ES-DE's ThemeData::sElementMap, as far as Nano has it.
const ELEMENTS: &[(&str, &[(Kind, &str)])] = &[
    (
        "image",
        &[
            (
                Kind::Pair,
                "pos size maxSize cropSize cropPos origin rotationOrigin tileSize",
            ),
            (Kind::Path, "path default"),
            (Kind::Color, "color colorEnd"),
            (
                Kind::Text,
                "gameselector imageType gradientType interpolation",
            ),
            (
                Kind::Float,
                "rotation cornerRadius brightness opacity saturation zIndex",
            ),
            (
                Kind::Bool,
                "tile visible metadataElement flipHorizontal flipVertical",
            ),
        ],
    ),
    (
        "video",
        &[
            (
                Kind::Pair,
                "pos size maxSize origin imageMaxSize cropSize cropPos",
            ),
            (Kind::Path, "path default defaultImage"),
            (Kind::Color, "color"),
            (Kind::Text, "imageType gameselector interpolation"),
            (
                Kind::Float,
                "delay opacity zIndex cornerRadius videoCornerRadius imageCornerRadius \
                 brightness saturation",
            ),
            (Kind::Bool, "audio pillarboxes visible"),
        ],
    ),
    (
        "animation",
        &[
            (Kind::Pair, "pos size maxSize origin rotationOrigin"),
            (Kind::Path, "path"),
            (Kind::Color, "color colorEnd"),
            (
                Kind::Text,
                "stationary interpolation gradientType direction",
            ),
            (
                Kind::Float,
                "rotation scaleFactor cornerRadius brightness saturation speed opacity zIndex",
            ),
            (Kind::Unsigned, "iterationCount"),
            (Kind::Bool, "metadataElement visible"),
        ],
    ),
    (
        "badges",
        &[
            (Kind::Pair, "pos size origin itemMargin"),
            (
                Kind::Color,
                "badgeIconColor badgeIconColorEnd controllerIconColor folderLinkIconColor",
            ),
            (Kind::Text, "horizontalAlignment direction slots"),
            (Kind::Float, "controllerSize folderLinkSize opacity zIndex"),
            (Kind::Unsigned, "lines itemsPerLine"),
            (Kind::Bool, "visible"),
        ],
    ),
    (
        "text",
        &[
            (
                Kind::Pair,
                "pos size origin rotationOrigin backgroundMargins",
            ),
            (Kind::Path, "fontPath"),
            (Kind::Color, "color backgroundColor"),
            (
                Kind::Text,
                "text systemdata metadata defaultValue containerType horizontalAlignment \
                 verticalAlignment letterCase",
            ),
            (
                Kind::Float,
                "rotation containerScrollSpeed containerStartDelay containerResetDelay \
                 containerScrollGap fontSize backgroundCornerRadius lineSpacing opacity \
                 zIndex",
            ),
            (
                Kind::Bool,
                "container visible systemNameSuffix metadataElement",
            ),
        ],
    ),
    (
        "datetime",
        &[
            (Kind::Pair, "pos size origin"),
            (Kind::Path, "fontPath"),
            (Kind::Color, "color backgroundColor"),
            (
                Kind::Text,
                "metadata defaultValue horizontalAlignment verticalAlignment letterCase \
                 format",
            ),
            (Kind::Float, "fontSize lineSpacing opacity zIndex"),
            (Kind::Bool, "displayRelative visible"),
        ],
    ),
    (
        "gamelistinfo",
        &[
            (Kind::Pair, "pos size origin"),
            (Kind::Path, "fontPath"),
            (Kind::Color, "color backgroundColor"),
            (Kind::Text, "horizontalAlignment verticalAlignment"),
            (Kind::Float, "fontSize opacity zIndex"),
            (Kind::Bool, "visible"),
        ],
    ),
    (
        "rating",
        &[
            (Kind::Pair, "pos size origin"),
            (Kind::Path, "filledPath unfilledPath"),
            (Kind::Color, "color"),
            (Kind::Float, "rotation opacity zIndex"),
            (Kind::Bool, "hideIfZero overlay visible"),
        ],
    ),
    (
        "carousel",
        &[
            (
                Kind::Pair,
                "pos size origin itemSize itemRotationOrigin selectedItemMargins \
                 selectedItemOffset imageCropPos",
            ),
            (
                Kind::Path,
                "staticImage defaultImage defaultFolderImage fontPath",
            ),
            (
                Kind::Color,
                "color colorEnd textColor textBackgroundColor textSelectedColor imageColor \
                 imageSelectedColor",
            ),
            (
                Kind::Text,
                "type imageType imageInterpolation itemHorizontalAlignment \
                 itemVerticalAlignment wheelHorizontalAlignment wheelVerticalAlignment \
                 gradientType text letterCase imageFit",
            ),
            (
                Kind::Float,
                "maxItemCount itemScale itemRotation horizontalOffset verticalOffset \
                 unfocusedItemOpacity unfocusedItemDimming imageSaturation \
                 unfocusedItemSaturation imageCornerRadius fontSize zIndex lineSpacing \
                 textRelativeScale",
            ),
            (Kind::Unsigned, "itemsBeforeCenter itemsAfterCenter"),
            (Kind::Bool, "itemAxisHorizontal"),
        ],
    ),
    (
        "grid",
        &[
            (
                Kind::Pair,
                "pos size origin itemSize itemSpacing imageCropPos",
            ),
            (
                Kind::Path,
                "staticImage defaultImage defaultFolderImage backgroundImage selectorImage \
                 fontPath",
            ),
            (
                Kind::Color,
                "imageColor imageColorEnd imageSelectedColor backgroundColor \
                 backgroundColorEnd selectorColor selectorColorEnd textColor \
                 textSelectedColor textBackgroundColor",
            ),
            (
                Kind::Text,
                "imageType imageFit imageInterpolation selectorLayer text itemTransitions \
                 interpolation rowTransitions letterCase",
            ),
            (
                Kind::Float,
                "itemScale imageRelativeScale imageCornerRadius imageBrightness \
                 imageSaturation backgroundRelativeScale backgroundCornerRadius \
                 selectorRelativeScale selectorCornerRadius textRelativeScale \
                 textBackgroundCornerRadius unfocusedItemOpacity unfocusedItemSaturation \
                 unfocusedItemDimming fontSize lineSpacing zIndex",
            ),
            (
                Kind::Bool,
                "scaleInwards fractionalRows textHorizontalScrolling systemNameSuffix visible",
            ),
        ],
    ),
    (
        "textlist",
        &[
            (Kind::Pair, "pos size origin selectedBackgroundMargins"),
            (Kind::Path, "selectorImagePath fontPath"),
            (
                Kind::Color,
                "selectorColor selectorColorEnd primaryColor secondaryColor selectedColor \
                 selectedSecondaryColor selectedBackgroundColor",
            ),
            (
                Kind::Text,
                "selectorGradientType horizontalAlignment letterCase indicators",
            ),
            (
                Kind::Float,
                "selectorWidth selectorHeight selectorHorizontalOffset selectorVerticalOffset \
                 selectedBackgroundCornerRadius fontSize horizontalMargin lineSpacing zIndex \
                 textHorizontalScrollSpeed textHorizontalScrollDelay textHorizontalScrollGap",
            ),
            (Kind::Bool, "selectorImageTile textHorizontalScrolling"),
        ],
    ),
    (
        "gameselector",
        &[
            (Kind::Text, "selection"),
            (Kind::Unsigned, "gameCount"),
            (Kind::Bool, "allowDuplicates"),
        ],
    ),
    (
        "helpsystem",
        &[
            (
                Kind::Pair,
                "pos origin backgroundHorizontalPadding backgroundVerticalPadding",
            ),
            (Kind::Path, "fontPath"),
            (
                Kind::Color,
                "textColor textColorDimmed iconColor iconColorDimmed backgroundColor",
            ),
            (Kind::Text, "letterCase scope entries"),
            (
                Kind::Float,
                "fontSize entrySpacing iconTextSpacing entryRelativeScale \
                 backgroundCornerRadius opacity",
            ),
        ],
    ),
    (
        "systemstatus",
        &[
            (
                Kind::Pair,
                "pos origin backgroundHorizontalPadding backgroundVerticalPadding",
            ),
            (Kind::Path, "fontPath"),
            (Kind::Color, "color backgroundColor"),
            (Kind::Text, "scope entries"),
            (
                Kind::Float,
                "height backgroundCornerRadius entrySpacing textRelativeScale opacity",
            ),
        ],
    ),
    (
        "clock",
        &[
            (
                Kind::Pair,
                "pos size origin backgroundHorizontalPadding backgroundVerticalPadding",
            ),
            (Kind::Path, "fontPath"),
            (Kind::Color, "color backgroundColor"),
            (
                Kind::Text,
                "horizontalAlignment verticalAlignment scope format",
            ),
            (Kind::Float, "fontSize backgroundCornerRadius opacity"),
        ],
    ),
    ("sound", &[(Kind::Path, "path")]),
];
