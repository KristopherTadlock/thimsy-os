// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoTextWrap.h: where a text's lines break.

/// How many places a question names. A line has rarely more words; one with more takes another question.
const AT_ONCE: usize = 16;
/// The same of a question about words by themselves: a description's are fewer.
const ATOMS_AT_ONCE: usize = 64;

/// Whoever draws the text. The menu wraps the description under the selection for every picture, and each question
/// crosses to C++, so one names all the places that may be next.
pub trait Measure {
    /// How many of these parts of `text` fit into a line, counted from the first; it stops at one that does not. Each
    /// part is from one byte up to another.
    fn fitting(&mut self, text: &[u8], parts: &[(usize, usize)]) -> usize;
}

/// [`Measure::fitting`] of parts in rising order, with no more of the text than they need.
fn fitting(text: &[u8], parts: &[(usize, usize)], measure: &mut impl Measure) -> usize {
    let (Some(&(start, _)), Some(&(_, end))) = (parts.first(), parts.last()) else {
        return 0;
    };
    let parts: Vec<_> = parts.iter().map(|p| (p.0 - start, p.1 - start)).collect();
    measure.fitting(&text[start..end], &parts)
}

/// One character: what its code point is to line breaks, and its bytes.
struct Character {
    is_space: bool,
    class: u8,
    from: usize,
    to: usize,
}

fn characters(text: &[u8]) -> Vec<Character> {
    let mut all = Vec::with_capacity(text.len());
    let mut from = 0;
    while let Some(&first) = text.get(from) {
        let len = match first {
            0xf0.. => 4,
            0xe0.. => 3,
            0xc0.. => 2,
            _ => 1,
        };
        let bytes = &text[from..text.len().min(from + len)];
        // What the first byte says beside its length. One that is cut off after it stands for itself.
        let own = match bytes.len() {
            1 => 0xff,
            len => 0x7f >> len,
        };
        let code = bytes[1..].iter().fold(u32::from(first & own), |code, &b| {
            code << 6 | u32::from(b & 0x3f)
        });
        let to = from + bytes.len();
        all.push(Character {
            is_space: code == u32::from(b' '),
            class: class_of(code),
            from,
            to,
        });
        from = to;
    }
    all
}

fn is_mark(c: u32) -> bool {
    matches!(c, 0x300..=0x36f | 0x591..=0x5c7 | 0x610..=0x61a | 0x64b..=0x65f | 0x670 | 0x6d6..=0x6ed
        | 0xe31 | 0xe34..=0xe3a | 0xe47..=0xe4e
        | 0x1ab0..=0x1aff | 0x20d0..=0x20ff | 0xfe00..=0xfe0f | 0xfe20..=0xfe2f | 0x200c | 0x200d | 0x3099 | 0x309a)
}

/// Closing punctuation, small kana, iteration marks and the long vowel mark, wide and narrow.
#[rustfmt::skip]
fn may_not_start(c: u32) -> bool {
    char::from_u32(c).is_some_and(|c| matches!(c,
        ')' | ']' | '}' | ',' | '.' | '!' | '?' | ':' | ';' | '%' | '’' | '”' | '…'
        | '、' | '。' | '，' | '．' | '・' | '：' | '；' | '？' | '！' | 'ー' | '～' | '〜'
        | '」' | '』' | '）' | '】' | '〕' | '〉' | '》' | '］' | '｝' | '〙' | '〗' | '〟'
        | '々' | '〻' | 'ゝ' | 'ゞ' | 'ヽ' | 'ヾ'
        | 'ぁ' | 'ぃ' | 'ぅ' | 'ぇ' | 'ぉ' | 'っ' | 'ゃ' | 'ゅ' | 'ょ' | 'ゎ' | 'ゕ' | 'ゖ'
        | 'ァ' | 'ィ' | 'ゥ' | 'ェ' | 'ォ' | 'ッ' | 'ャ' | 'ュ' | 'ョ' | 'ヮ' | 'ヵ' | 'ヶ' | '\u{31f0}'..='\u{31ff}'
        | '｡' | '｣' | '､' | '･' | 'ｧ'..='ｰ' | 'ﾞ' | 'ﾟ'))
}

/// Opening brackets and quotes.
#[rustfmt::skip]
fn may_not_end(c: u32) -> bool {
    char::from_u32(c).is_some_and(|c| matches!(c,
        '(' | '[' | '{' | '‘' | '“' | '「' | '『' | '（' | '【' | '〔' | '〈' | '《' | '［' | '｛' | '〘' | '〖' | '〝' | '｢'))
}

/// textwrap::cjk: Chinese and Japanese, with their punctuation, kana, bopomofo and wide forms.
fn is_cjk(c: u32) -> bool {
    matches!(c, 0x2e80..=0x312f | 0x3190..=0x9fff | 0xf900..=0xfaff | 0xfe30..=0xfe4f | 0xff00..=0xff9f
        | 0x20000..=0x3ffff)
}

/// What a character has to do with line breaks, one bit for each. The C++ side has the same numbers.
pub mod class {
    /// No line breaks before it: a mark, a Thai vowel that follows its consonant.
    pub const STAYS_WITH_LAST: u8 = 1;
    /// No line breaks after it: a joiner, a Thai vowel that leads its consonant.
    pub const KEEPS_NEXT: u8 = 2;
    pub const CJK: u8 = 4;
    pub const MAY_NOT_START: u8 = 8;
    pub const MAY_NOT_END: u8 = 16;
}

pub fn class_of(c: u32) -> u8 {
    // Most of most texts.
    if u8::try_from(c).is_ok_and(|c| c.is_ascii_alphanumeric() || c == b' ') {
        return 0;
    }
    let stays = is_mark(c) || matches!(c, 0xe30 | 0xe32 | 0xe33 | 0xe45);
    let keeps = matches!(c, 0x200d | 0xe40..=0xe44);
    [
        (stays, class::STAYS_WITH_LAST),
        (keeps, class::KEEPS_NEXT),
        (is_cjk(c), class::CJK),
        (may_not_start(c), class::MAY_NOT_START),
        (may_not_end(c), class::MAY_NOT_END),
    ]
    .iter()
    .map(|&(is, bit)| if is { bit } else { 0 })
    .sum()
}

/// The classes of the 256 characters from 256 times this number on.
pub fn class_page(page: u32) -> Vec<u8> {
    (0..256)
        .map(|c| class_of(page.saturating_mul(256).saturating_add(c)))
        .collect()
}

/// textwrap::clusterBreak, of two classes.
fn cluster_break(before: u8, c: u8) -> bool {
    before & class::KEEPS_NEXT == 0 && c & class::STAYS_WITH_LAST == 0
}

/// textwrap::cjkBreak, of two classes.
fn cjk_break(before: u8, c: u8) -> bool {
    (before | c) & class::CJK != 0
        && cluster_break(before, c)
        && c & class::MAY_NOT_START == 0
        && before & class::MAY_NOT_END == 0
}

/// What stands between two places where a line may break.
struct Atom<'a> {
    text: &'a [u8],
    /// A space came before it.
    spaced: bool,
    /// Wider than a line on its own.
    wide: bool,
}

/// A paragraph's atoms, by its spaces, which belong to none, and between Chinese and Japanese characters.
fn atoms<'a>(paragraph: &'a [u8], measure: &mut impl Measure) -> Vec<Atom<'a>> {
    let mut parts: Vec<(usize, usize)> = Vec::new();
    let mut spaced = Vec::new();
    let mut after_space = false;
    let mut before = 0;
    for c in characters(paragraph) {
        if c.is_space {
            after_space = true;
            continue;
        }
        match parts.last_mut() {
            Some(last) if !after_space && !cjk_break(before, c.class) => last.1 = c.to,
            _ => {
                parts.push((c.from, c.to));
                spaced.push(after_space);
            }
        }
        after_space = false;
        before = c.class;
    }
    let mut wide = vec![false; parts.len()];
    let mut asked = 0;
    while asked < parts.len() {
        let next = &parts[asked..parts.len().min(asked + ATOMS_AT_ONCE)];
        let fitting = fitting(paragraph, next, measure);
        asked += fitting;
        if fitting < next.len() {
            wide[asked] = true;
            asked += 1;
        }
    }
    let texts = parts.iter().map(|&(from, to)| &paragraph[from..to]);
    texts
        .zip(spaced)
        .zip(wide)
        .map(|((text, spaced), wide)| Atom { text, spaced, wide })
        .collect()
}

/// An atom that is wider than a line, on lines of its own but for the last, which is returned: more may follow there.
fn split_wide<'a>(
    atom: &'a [u8],
    measure: &mut impl Measure,
    lines: &mut Vec<Vec<u8>>,
) -> &'a [u8] {
    // A character and what stays with it (its marks, a Thai vowel) are measured together.
    let mut ends = Vec::new();
    let mut before = None;
    for c in characters(atom) {
        if before.is_some_and(|before| cluster_break(before, c.class)) {
            ends.push(c.from);
        }
        before = Some(c.class);
    }
    ends.push(atom.len());

    let mut start = 0;
    // The first piece is on the line, whether it fits or not.
    let mut next = 1;
    while next < ends.len() {
        let parts: Vec<_> = ends[next..]
            .iter()
            .take(AT_ONCE)
            .map(|&end| (start, end))
            .collect();
        let fitting = fitting(atom, &parts, measure);
        next += fitting;
        if fitting < parts.len() {
            let end = ends[next - 1];
            lines.push(atom[start..end].to_vec());
            start = end;
            next += 1;
        }
    }
    &atom[start..]
}

/// textwrap::wrap.
pub fn wrap(text: &[u8], measure: &mut impl Measure) -> Vec<Vec<u8>> {
    let mut lines = Vec::new();
    if text.is_empty() {
        return lines;
    }
    for paragraph in text.split(|&c| c == b'\n') {
        let first = lines.len();
        let atoms = atoms(paragraph, measure);
        let mut line = Vec::new();
        let mut i = 0;
        while let Some(atom) = atoms.get(i) {
            if atom.wide {
                if !line.is_empty() {
                    lines.push(std::mem::take(&mut line));
                }
                line = split_wide(atom.text, measure, &mut lines).to_vec();
                i += 1;
                continue;
            }
            if line.is_empty() {
                line = atom.text.to_vec();
                i += 1;
                continue;
            }
            // The line with each of the next atoms.
            let mut longer = line.clone();
            let mut parts = Vec::with_capacity(AT_ONCE);
            for atom in atoms[i..].iter().take_while(|a| !a.wide).take(AT_ONCE) {
                if atom.spaced {
                    longer.push(b' ');
                }
                longer.extend_from_slice(atom.text);
                parts.push((0, longer.len()));
            }
            let fitting = measure.fitting(&longer, &parts);
            i += fitting;
            if fitting > 0 {
                longer.truncate(parts[fitting - 1].1);
                line = longer;
            }
            if fitting < parts.len() {
                lines.push(std::mem::replace(&mut line, atoms[i].text.to_vec()));
                i += 1;
            }
        }
        if !line.is_empty() || lines.len() == first {
            lines.push(line);
        }
    }
    lines
}

/// The last line that is shown, with "..." for the lines that are not: cut so that it fits, at a space or a break
/// between Chinese or Japanese characters, else at a character.
pub fn cut(line: &[u8], measure: &mut impl Measure) -> Vec<u8> {
    let with_dots = |line: &[u8]| [line, b"..."].concat();
    let mut line = line;
    while !line.is_empty() {
        let dotted = with_dots(line);
        if measure.fitting(&dotted, &[(0, dotted.len())]) == 1 {
            return dotted;
        }
        let mut character = None;
        let mut word = None;
        let mut after: Option<Character> = None;
        for c in characters(line).into_iter().rev() {
            if let Some(after) = after {
                if after.is_space || cjk_break(c.class, after.class) {
                    word = Some(after.from);
                    break;
                }
                if character.is_none() && cluster_break(c.class, after.class) {
                    character = Some(after.from);
                }
            }
            after = Some(c);
        }
        line = &line[..word.or(character).unwrap_or(0)];
        while let Some(shorter) = line.strip_suffix(b" ") {
            line = shorter;
        }
    }
    with_dots(line)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Lines of so many characters, a mark having no width. Counts what it was asked.
    struct Columns(usize, usize);

    impl Measure for Columns {
        fn fitting(&mut self, text: &[u8], parts: &[(usize, usize)]) -> usize {
            self.1 += 1;
            let wide = |&(from, to): &(usize, usize)| {
                characters(&text[from..to])
                    .iter()
                    .filter(|c| c.class & class::STAYS_WITH_LAST == 0)
                    .count()
                    > self.0
            };
            parts.iter().position(wide).unwrap_or(parts.len())
        }
    }

    fn wrapped(text: &str, columns: usize) -> Vec<String> {
        let lines = wrap(text.as_bytes(), &mut Columns(columns, 0));
        let lines = lines.into_iter().map(|l| String::from_utf8(l).unwrap());
        lines.collect()
    }

    #[test]
    fn words_fill_the_lines() {
        assert_eq!(wrapped("one two  three", 7), ["one two", "three"]);
        assert_eq!(wrapped(" a\n\nb ", 7), ["a", "", "b"]);
        assert_eq!(wrapped("", 7), Vec::<String>::new());
        assert_eq!(wrapped(" ", 7), [""]);
    }

    #[test]
    fn a_line_of_more_words_than_one_question_names() {
        let text = vec!["ab"; 100].join(" ");
        assert_eq!(wrapped(&text, 1000), [text.as_str()]);
        assert_eq!(wrapped(&text, 150).join(" "), text);
        let mut few = Columns(100, 0);
        wrap(text.as_bytes(), &mut few);
        // Two for the words, and up to three for each line.
        assert!(few.1 <= 11, "{}", few.1);
    }

    #[test]
    fn a_wide_word_among_others() {
        assert_eq!(wrapped("a bcdefghij k", 4), ["a", "bcde", "fghi", "j k"]);
        assert_eq!(
            wrapped("abcdefgh", 0),
            ["a", "b", "c", "d", "e", "f", "g", "h"]
        );
        // Thai: a leading vowel and a mark stay with their consonant.
        assert_eq!(wrapped("เก่ากก", 2), ["เก่า", "กก"]);
    }

    #[test]
    fn a_long_word_of_many_pieces() {
        let text = "x".repeat(205);
        let lines = wrapped(&text, 50);
        assert_eq!(lines.len(), 5);
        assert_eq!(lines.concat(), text);
    }

    #[test]
    fn a_cut_line() {
        let cut = |line: &str, columns| {
            String::from_utf8(super::cut(line.as_bytes(), &mut Columns(columns, 0))).unwrap()
        };
        assert_eq!(cut("one two", 10), "one two...");
        assert_eq!(cut("one two", 9), "one...");
        assert_eq!(cut("onetwo", 8), "onetw...");
        assert_eq!(cut("onetwo", 0), "...");
        assert_eq!(cut("", 0), "...");
        assert_eq!(cut("一二三四", 5), "一二...");
    }

    #[test]
    fn bytes_that_are_no_text_go_through() {
        let text = b"\xff\xc3 \xe2\x82\xf0";
        let lines = wrap(text, &mut Columns(100, 0));
        assert_eq!(lines, [text]);
    }
}
