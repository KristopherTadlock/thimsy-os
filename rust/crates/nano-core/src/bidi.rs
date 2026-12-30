// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoBidi.h: a line of text in the order in which it is drawn.
//!
//! The menu draws a line's characters from left to right. So what is written from right to left is turned round before
//! that: Arabic letters take the form of their place in the word, and right-to-left runs are reversed, while Latin words
//! and numbers in them keep their order. This is the small part of the Unicode bidirectional algorithm (UAX #9) that
//! Nano needs, without its embedding controls:
//!
//! - the line's direction comes from [`reads_rtl`];
//! - a combining mark has its letter's direction and stays behind it;
//! - a number keeps the percent, currency or degree sign that touches it, in the order it was written, in Arabic too, and
//!   is one number across the dot, comma, colon, slash or hyphen between two digits (rule W4);
//! - a pair of brackets has one direction at both ends (rule N0);
//! - what has no direction joins the runs beside it where they have the same one, and has the line's elsewhere;
//! - brackets are mirrored in reversed runs.
//!
//! Where the whole algorithm would tear apart what Nano writes, this keeps it together on purpose: a number and the Latin
//! unit or name after it ("1.5 GB", "1920 x 1080", "1 / 3"), the dot or slash that a file type or a path starts with
//! (".m3u"), and the fields of a legend, which '|' or two spaces separate.
//!
//! The joiners are obeyed and then left out with the other characters of no width: no font has signs for them.

mod arabic;

use crate::utf8::characters;

/// The left-to-right mark.
const LRM: &str = "\u{200e}";
const JOINER: char = '\u{200d}';
const NON_JOINER: char = '\u{200c}';

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Class {
    Left,
    Right,
    Number,
    /// Belongs to the number it touches, and is neutral elsewhere.
    Sign,
    Neutral,
    Mark,
}
use Class::{Left, Mark, Neutral, Number, Right, Sign};

/// Left out of what is drawn: spaces of no width, direction controls, joiners, variation selectors, the byte order mark,
/// and the tags that spell the flags of England, Scotland and Wales.
fn has_no_width(c: char) -> bool {
    matches!(c, '\u{61c}' | '\u{200b}'..='\u{200f}' | '\u{202a}'..='\u{202e}' | '\u{2060}'..='\u{2064}'
        | '\u{2066}'..='\u{206f}' | '\u{fe00}'..='\u{fe0f}' | '\u{feff}' | '\u{e0000}'..='\u{e007f}')
}

/// Drawn over the letter before it. It stays there in the line, and letters connect across it.
fn is_mark(c: char) -> bool {
    matches!(c, '\u{300}'..='\u{36f}' // Latin, Greek, Cyrillic
        | '\u{591}'..='\u{5c7}' // Hebrew points
        | '\u{610}'..='\u{61a}' | '\u{64b}'..='\u{65f}' | '\u{670}' | '\u{6d6}'..='\u{6dc}' | '\u{6df}'..='\u{6e4}'
        | '\u{6e7}'..='\u{6e8}' | '\u{6ea}'..='\u{6ed}' | '\u{8d3}'..='\u{8ff}') // Arabic
}

/// Hebrew, Arabic and their presentation forms. The marks and digits of these blocks are asked for before.
fn is_rtl_letter(c: char) -> bool {
    matches!(c, '\u{590}'..='\u{6ff}' | '\u{750}'..='\u{77f}' | '\u{8a0}'..='\u{8d2}' | '\u{fb1d}'..='\u{fb4f}'
        | '\u{fb50}'..='\u{fdff}' | '\u{fe70}'..='\u{fefe}')
}

/// Arabic's two rows of digits too, the first with its percent sign and separators.
fn is_digit(c: char) -> bool {
    matches!(c, '0'..='9' | '\u{660}'..='\u{66c}' | '\u{6f0}'..='\u{6f9}')
}

/// # $ %, currencies, degree, plus-minus, per mille, primes.
fn is_number_sign(c: char) -> bool {
    matches!(c, '#'..='%' | '\u{a2}'..='\u{a5}' | '\u{b0}' | '\u{b1}' | '\u{2030}'..='\u{2034}'
        | '\u{20a0}'..='\u{20cf}')
}

/// Spaces, punctuation, arrows, symbols, and the punctuation of Chinese and Japanese. What is in no list here is a
/// left-to-right letter, so that a script this does not know keeps its order.
fn is_neutral(c: char) -> bool {
    matches!(c, ' '..='/' | '\t' | '\n' | ':'..='@' | '['..='`' | '{'..='~' | '\u{a0}'..='\u{bf}' | '\u{d7}' | '\u{f7}'
        | '\u{2000}'..='\u{2bff}' | '\u{3000}'..='\u{3020}' | '\u{fe30}'..='\u{fe6f}' | '\u{ff01}'..='\u{ff0f}'
        | '\u{ff1a}'..='\u{ff20}' | '\u{ff3b}'..='\u{ff40}' | '\u{ff5b}'..='\u{ff65}')
}

fn class_of(c: char) -> Class {
    match c {
        _ if is_mark(c) => Mark,
        _ if is_digit(c) => Number,
        _ if is_number_sign(c) => Sign,
        _ if is_rtl_letter(c) => Right,
        _ if is_neutral(c) => Neutral,
        _ => Left,
    }
}

/// All of them neutral. Opening and closing: ASCII, angle quotes, mathematical angles, and those of a Japanese title.
const BRACKETS: [(char, char); 15] = [
    ('(', ')'),
    ('[', ']'),
    ('{', '}'),
    ('<', '>'),
    ('«', '»'),
    ('‹', '›'),
    ('⟨', '⟩'),
    ('〈', '〉'),
    ('《', '》'),
    ('「', '」'),
    ('『', '』'),
    ('【', '】'),
    ('（', '）'),
    ('［', '］'),
    ('｛', '｝'),
];

fn is_opening(c: char) -> bool {
    is_neutral(c) && BRACKETS.iter().any(|b| b.0 == c)
}

/// The other bracket of its pair; None for anything else.
fn partner(c: char) -> Option<char> {
    if !is_neutral(c) {
        return None;
    }
    BRACKETS.iter().find_map(|&(open, close)| match c {
        _ if c == open => Some(close),
        _ if c == close => Some(open),
        _ => None,
    })
}

/// A text's characters; a byte that belongs to none is a replacement character.
fn decode(text: &[u8]) -> impl Iterator<Item = char> {
    characters(text).map(|c| c.unwrap_or(char::REPLACEMENT_CHARACTER))
}

/// A path or an address reads from its first letter in every language, folder by folder.
fn is_path(text: &[u8]) -> bool {
    let word = text.split(|&c| c == b' ').next().unwrap_or_default();
    word.starts_with(b"/") || word.windows(3).any(|w| w == b"://")
}

/// Whether the text reads from right to left as a whole. Where Nano's own language does (`rtl_language`), that is each
/// text with a letter that does, also one that begins with a Latin name or a size ("1.5 GB free of 100 GB"). Elsewhere,
/// and for a path, the first letter decides. A text of [`ltr`] never does.
pub fn reads_rtl(text: &[u8], rtl_language: bool) -> bool {
    if text.starts_with(LRM.as_bytes()) {
        return false;
    }
    let any = rtl_language && !is_path(text);
    decode(text)
        .filter(|&c| !has_no_width(c))
        .map(class_of)
        .find(|&class| class == Right || class == Left && !any)
        == Some(Right)
}

/// Whether it has a letter that reads from right to left.
pub fn has_rtl(text: &[u8]) -> bool {
    decode(text).any(|c| !has_no_width(c) && class_of(c) == Right)
}

/// The text to be drawn from left to right whatever letters it has: the end of a path, which nothing in the text itself
/// tells from a sentence.
pub fn ltr(text: &[u8]) -> Vec<u8> {
    // As far as C reads the text.
    let read = text.split(|&c| c == 0).next().unwrap_or_default();
    if has_rtl(read) {
        [LRM.as_bytes(), text].concat()
    } else {
        text.to_vec()
    }
}

/// Whether the nearest letter on this side connects to the one between. Marks and what has no width are looked through; a
/// joiner makes the connection, a non-joiner keeps it from being made.
fn joins<'a>(beside: impl Iterator<Item = &'a char>, connects: fn(arabic::Forms) -> bool) -> bool {
    for &c in beside {
        match c {
            JOINER => return true,
            NON_JOINER => return false,
            _ if is_mark(c) || has_no_width(c) => {}
            _ => return arabic::forms_of(c).is_some_and(connects),
        }
    }
    false
}

/// Each Arabic letter in the form of its place. Lam and alef become one sign; the marks written between them follow it.
fn shape(line: &[char]) -> Vec<char> {
    let mut out = Vec::with_capacity(line.len());
    let mut i = 0;
    while let Some(&c) = line.get(i) {
        let (left, rest) = (&line[..i], &line[i + 1..]);
        let before = || joins(left.iter().rev(), arabic::Forms::joins_after);
        i += 1;
        if c == '\u{644}' {
            let marks = rest.iter().take_while(|&&c| is_mark(c)).count();
            if let Some(signs) = rest.get(marks).and_then(|&alef| arabic::lam_alef(alef)) {
                out.push(signs[usize::from(before())]);
                out.extend_from_slice(&rest[..marks]);
                i += marks + 1;
                continue;
            }
        }
        out.push(arabic::forms_of(c).map_or(c, |forms| {
            let before = forms.joins_before() && before();
            let after = forms.joins_after() && joins(rest.iter(), arabic::Forms::joins_before);
            forms.with(before, after)
        }));
    }
    out
}

/// The end of the run from `from` on for which `belongs` holds.
fn run(from: usize, end: usize, belongs: impl Fn(usize) -> bool) -> usize {
    (from..end).find(|&i| !belongs(i)).unwrap_or(end)
}

/// A number counts as right-to-left for the brackets around it (rule N0).
fn strong(class: Class) -> Class {
    if class == Number { Right } else { class }
}

/// Rule N0: both ends of a pair of brackets have one direction, so that "(USA)" after a Latin name in a Hebrew line keeps
/// its closing bracket. Text of the line's direction in it decides; where it has only the other one, the text before.
fn pair_brackets(line: &[char], own: Class, classes: &mut [Class]) {
    let mut open: Vec<usize> = Vec::new();
    let mut pairs = Vec::new();
    for (i, &c) in line.iter().enumerate() {
        if classes[i] != Neutral {
            continue;
        }
        if is_opening(c) {
            // The standard's limit.
            if open.len() >= 63 {
                break;
            }
            open.push(i);
        } else if let Some(at) =
            partner(c).and_then(|want| open.iter().rposition(|&o| line[o] == want))
        {
            pairs.push((open[at], i));
            open.truncate(at);
        }
    }
    pairs.sort_unstable();
    for (from, to) in pairs {
        let mut inside = classes[from + 1..to].iter().filter(|&&c| c != Neutral);
        let Some(&first) = inside.next() else {
            continue; // nothing in it: neutral like the rest
        };
        let direction = if strong(first) == own || inside.any(|&c| strong(c) == own) {
            own
        } else {
            let before = classes[..from].iter().rfind(|&&c| c != Neutral);
            before.map_or(own, |&c| strong(c))
        };
        classes[from] = direction;
        classes[to] = direction;
    }
}

/// Each character's direction: Left, Right or Number.
fn resolve(line: &[char], own: Class) -> Vec<Class> {
    let n = line.len();
    let mut classes: Vec<Class> = Vec::with_capacity(n);
    for &c in line {
        classes.push(match class_of(c) {
            Mark => classes.last().copied().unwrap_or(Neutral),
            class => class,
        });
    }
    // Signs that touch a digit are part of the number.
    let mut i = 0;
    while i < n {
        if classes[i] != Sign {
            i += 1;
            continue;
        }
        let end = run(i, n, |k| classes[k] == Sign);
        let number = i > 0 && classes[i - 1] == Number || classes.get(end) == Some(&Number);
        classes[i..end].fill(if number { Number } else { Neutral });
        i = end;
    }
    // What separates fields keeps them in the line's order.
    let is_space = |i: usize| line.get(i) == Some(&' ');
    for i in 0..n {
        let two_spaces = is_space(i) && (i > 0 && is_space(i - 1) || is_space(i + 1));
        if matches!(line[i], '|' | '\t' | '\n') || two_spaces {
            classes[i] = own;
        }
    }
    // What a file type, a path or a signed number starts with belongs to it.
    let is_lead = |i: usize| matches!(line[i], '/' | '.' | '*' | '+' | '-' | '\u{2212}');
    let mut i = 0;
    while i < n {
        if !is_lead(i) {
            i += 1;
            continue;
        }
        let end = run(i, n, is_lead);
        let starts = i == 0 || matches!(line[i - 1], ' ' | '"') || is_opening(line[i - 1]);
        if let Some(&class @ (Left | Number)) = classes.get(end)
            && starts
        {
            classes[i..end].fill(class);
        }
        i = end;
    }
    // "91.8", "10:30": one number, so that the unit after it moves all of it and not its last digits.
    for i in 1..n.saturating_sub(1) {
        if classes[i - 1..=i + 1] == [Number, Neutral, Number]
            && matches!(line[i], '.' | ',' | ':' | '/' | '-')
        {
            classes[i] = Number;
        }
    }
    // A number after Latin text, or right before it ("1.5 GB"), is part of that text.
    let mut last = own;
    let mut i = 0;
    while i < n {
        if classes[i] != Number {
            if matches!(classes[i], Left | Right) {
                last = classes[i];
            }
            i += 1;
            continue;
        }
        let end = run(i, n, |k| classes[k] == Number);
        let unit = end + usize::from(is_space(end));
        if last == Left || classes.get(unit) == Some(&Left) {
            classes[i..end].fill(Left);
            last = Left;
        }
        i = end;
    }
    pair_brackets(line, own, &mut classes);
    // What is neutral joins the two sides where these agree. Next to a number, the side that differs from the line wins: a
    // number between Latin parts stays with them in a right-to-left line, and one after a Hebrew word follows it in a
    // left-to-right line. Otherwise the line decides.
    let mut i = 0;
    while i < n {
        if classes[i] != Neutral {
            i += 1;
            continue;
        }
        let end = run(i, n, |k| classes[k] == Neutral);
        let before = if i > 0 { classes[i - 1] } else { own };
        let after = classes.get(end).copied().unwrap_or(own);
        let class = match (before, after) {
            _ if before == after => before,
            (Number, _) => after,
            (_, Number) => before,
            _ => own,
        };
        classes[i..end].fill(class);
        i = end;
    }
    classes
}

/// The text in the order in which it is drawn, its Arabic shaped. The same text where it has nothing of all this.
pub fn visual(text: &[u8], rtl_language: bool) -> Vec<u8> {
    let mut line: Vec<char> = Vec::with_capacity(text.len());
    let (mut rtl, mut no_width) = (false, false);
    for c in decode(text) {
        line.push(c);
        if has_no_width(c) {
            no_width = true;
        } else if class_of(c) == Right {
            rtl = true;
        }
    }
    if !rtl && !no_width {
        return text.to_vec();
    }
    if rtl {
        line = shape(&line);
    }
    line.retain(|&c| !has_no_width(c));
    if !rtl {
        return line.into_iter().collect::<String>().into_bytes();
    }
    let own = if reads_rtl(text, rtl_language) {
        Right
    } else {
        Left
    };

    // Rules I1 and I2: the level of each letter with its marks, odd for right to left.
    let classes = resolve(&line, own);
    let mut order: Vec<(std::ops::Range<usize>, u8)> = Vec::with_capacity(line.len());
    for (i, &c) in line.iter().enumerate() {
        match order.last_mut() {
            Some((cluster, _)) if is_mark(c) => cluster.end = i + 1,
            _ => {
                let level = match classes[i] {
                    Right => 1,
                    Number => 2,
                    _ if own == Right => 2,
                    _ => 0,
                };
                order.push((i..i + 1, level));
            }
        }
    }
    // Rule L2: every run of level 2 is reversed, then every run of level 1 and up.
    for level in [2, 1] {
        for run in order.chunk_by_mut(|a, b| (a.1 >= level) == (b.1 >= level)) {
            if run[0].1 >= level {
                run.reverse();
            }
        }
    }
    // The Arabic forms are a byte longer than the letters.
    let mut out = String::with_capacity(text.len() + text.len() / 2);
    for (cluster, level) in order {
        let first = line[cluster.start];
        out.push(if level == 1 {
            partner(first).unwrap_or(first)
        } else {
            first
        });
        out.extend(&line[cluster][1..]);
    }
    out.into_bytes()
}

#[cfg(test)]
mod tests;
