// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! CEA-608 (line 21) captions of ATSC pictures as timed texts (nano/NanoCea608.h). The states and the characters are as
//! in VLC's modules/codec/cc.c, the way they stand in a picture (GA94) as in its cc.h.

const ROWS: usize = 15;
const COLUMNS: usize = 32;
/// How long a caption stays when nothing changes it. Its erase may have been lost, and it must not stay for good; but a
/// caption held over a long scene must not go while the programme still shows it.
const MOST_HOLD: f64 = 16.0;
/// Only the captions around the place that plays are drawn, so old ones go.
const MOST_CUES: usize = 256;

/// The screen's row for each number in a preamble code; None: the code is none.
const PREAMBLE_ROW: [Option<usize>; 16] = [
    Some(10),
    None,
    Some(0),
    Some(1),
    Some(2),
    Some(3),
    Some(11),
    Some(12),
    Some(13),
    Some(14),
    Some(4),
    Some(5),
    Some(6),
    Some(7),
    Some(8),
    Some(9),
];

/// A caption, in seconds.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Cue {
    pub start: f64,
    pub end: f64,
    pub text: Vec<u8>,
}
crate::wire_struct!(Cue { start, end, text });

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Mode {
    /// Written behind the screen and shown at once.
    PopUp,
    /// So many rows that move up.
    RollUp(usize),
    PaintOn,
    /// Text that is no caption.
    Text,
}

/// The characters of a row, None while nothing was written there.
type Row = Option<[u8; COLUMNS]>;

/// Whose bytes come now. Codes below 0x10 begin other data (XDS) in the second field.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Channel {
    None,
    First,
    Second,
    Other,
}

#[derive(Debug)]
pub struct Decoder {
    /// Which of the picture's two fields, and which channel in it.
    second_field: bool,
    selected: Channel,

    screens: [[Row; ROWS]; 2],
    displayed: usize,
    row: usize,
    /// COLUMNS: the row is full.
    column: usize,
    mode: Mode,
    roll_up_row: usize,
    channel: Channel,
    /// The last pair, to leave out a control code's second copy.
    last: Option<[u8; 2]>,

    saw_data: bool,
    has_captions: bool,
    cues: Vec<Cue>,
    shown: Vec<u8>,
}

impl Decoder {
    /// 0 to 3 for CC1 to CC4.
    pub fn new(channel: i32) -> Self {
        let channel = channel.clamp(0, 3);
        Self {
            second_field: channel >= 2,
            selected: if channel % 2 == 0 {
                Channel::First
            } else {
                Channel::Second
            },
            screens: [[None; ROWS]; 2],
            displayed: 0,
            row: 0,
            column: 0,
            mode: Mode::PopUp,
            roll_up_row: 0,
            channel: Channel::None,
            last: None,
            saw_data: false,
            has_captions: false,
            cues: Vec::new(),
            shown: Vec::new(),
        }
    }

    pub fn channel(&self) -> i32 {
        i32::from(self.second_field) * 2 + i32::from(self.selected == Channel::Second)
    }

    /// Any data was seen for this channel's field.
    pub fn saw_data(&self) -> bool {
        self.saw_data
    }

    /// A caption that is not empty was made.
    pub fn has_captions(&self) -> bool {
        self.has_captions
    }

    pub fn cues(&self) -> &[Cue] {
        &self.cues
    }

    /// One picture's captions: the bytes after the "GA94" and 0x03, which begin with their count, and the picture's time.
    /// True when the list of captions changed.
    pub fn feed(&mut self, data: &[u8], time: f64) -> bool {
        const PROCESS: u8 = 0x40;
        let Some((&[flags, _reserved], rest)) = data.split_first_chunk() else {
            return false;
        };
        let size = usize::from(flags & 0x1f) * 3;
        let Some((packets, &[0xff, ..])) = rest.split_at_checked(size) else {
            return false; // cut off
        };
        if flags & PROCESS == 0 {
            return false;
        }
        let mut changed = false;
        for &[head, first, second] in packets.as_chunks().0 {
            const VALID: u8 = 0x04;
            // 0 and 1 are the two fields of line 21, the others DTVCC.
            if head & VALID != 0 && head & 3 == u8::from(self.second_field) {
                self.saw_data = true;
                changed |= self.pair([first, second]);
            }
        }
        changed && self.show(time)
    }

    /// Whether the caption on the screen may be another one now.
    fn pair(&mut self, raw: [u8; 2]) -> bool {
        let codes = raw.map(|c| c & 0x7f);
        if codes == [0, 0]
            || !self.follow_channel(raw)
            || self.channel != self.selected
            || codes[0] < 0x10
        {
            return false;
        }
        if codes[0] < 0x20 && self.last == Some(codes) {
            // Control codes are sent twice: this is the second copy. The next equal pair is a new code (two music
            // notes, three backspaces).
            self.last = None;
            return false;
        }
        self.last = Some(codes);
        self.code(codes)
    }

    /// False for a damaged pair (parity). Only that pair is lost: the letters after it still belong to the same channel,
    /// and a damaged control code comes a second time.
    fn follow_channel(&mut self, raw: [u8; 2]) -> bool {
        let first = raw[0] & 0x7f;
        if raw.iter().any(|c| c.count_ones() % 2 == 0) {
            // The start of an XDS packet comes once: its text must not get into the caption.
            if self.second_field && first < 0x10 {
                self.channel = Channel::Other;
            }
            return false;
        }
        match first {
            ..0x10 => self.channel = Channel::Other,
            0x10..0x18 => self.channel = Channel::First,
            0x18..0x20 => self.channel = Channel::Second,
            _ => {}
        }
        true
    }

    fn code(&mut self, [first, second]: [u8; 2]) -> bool {
        // The second channel's control codes are the first's, eight further on.
        let first = if (0x18..0x20).contains(&first) {
            first - 8
        } else {
            first
        };
        let written = match (first, second) {
            (0x11, 0x20..0x30) | (0x17, 0x2e..0x30) => {
                // Colours and fonts are not drawn; the code takes a place.
                self.move_cursor(1);
                false
            }
            (0x11, 0x30..0x40) => {
                self.write(second + 0x50); // 0x80 to 0x8f
                true
            }
            (0x12 | 0x13, 0x20..0x40) => {
                // It takes the place of the plain character written before it.
                self.move_cursor(-1);
                self.write(second + if first == 0x12 { 0x70 } else { 0x90 }); // 0x90 to 0xaf, 0xb0 to 0xcf
                true
            }
            (0x14 | 0x15, 0x20..0x30) => return self.command(second),
            (0x17, 0x21..0x24) => {
                self.move_cursor(isize::from(second as i8 - 0x20));
                false
            }
            (0x10, 0x40..0x60) | (0x11..0x18, 0x40..) => {
                self.preamble(first, second);
                false
            }
            (0x20.., _) => {
                self.write(first);
                if second >= 0x20 {
                    self.write(second);
                }
                true
            }
            _ => false,
        };
        // What is written behind the screen is not to be seen yet.
        written && self.mode != Mode::PopUp
    }

    fn command(&mut self, code: u8) -> bool {
        match code {
            0x20 => self.mode = Mode::PopUp,
            0x21 => {
                self.backspace();
                return self.mode != Mode::PopUp;
            }
            // Delete to the end of the row.
            0x24 => {
                let (row, column) = (self.row, self.column);
                if let Some(row) = &mut self.screen()[row] {
                    row[column..].fill(b' ');
                }
            }
            0x25..=0x27 => {
                let clears = matches!(self.mode, Mode::PopUp | Mode::PaintOn);
                if clears {
                    self.screens = [[None; ROWS]; 2];
                }
                let mode = Mode::RollUp(usize::from(code - 0x23));
                if mode != self.mode {
                    self.mode = mode;
                    self.column = 0;
                    self.row = self.roll_up_row;
                }
                return clears;
            }
            0x29 => self.mode = Mode::PaintOn,
            0x2b => self.mode = Mode::Text,
            // Erase what is shown; what is behind it.
            0x2c => {
                self.screens[self.displayed] = [None; ROWS];
                return true;
            }
            0x2e => self.screens[1 - self.displayed] = [None; ROWS],
            // Carriage return.
            0x2d => {
                self.roll_up();
                return self.mode != Mode::PopUp;
            }
            // The end of a caption: it is shown.
            0x2f => {
                if self.mode != Mode::PaintOn {
                    self.displayed = 1 - self.displayed;
                }
                self.mode = Mode::PopUp;
                (self.row, self.column) = (0, 0);
                return true;
            }
            _ => {}
        }
        false
    }

    /// A row, and a column in steps of four.
    fn preamble(&mut self, first: u8, second: u8) {
        let Some(row) = PREAMBLE_ROW[usize::from(first << 1 & 0x0e | second >> 5 & 1)] else {
            return;
        };
        if self.mode != Mode::Text {
            self.row = row;
        }
        self.roll_up_row = row;
        self.column = match second & 0x1f {
            indent @ 0x10.. => usize::from(indent - 0x10) / 2 * 4,
            _ => 0,
        };
    }

    /// The one that is written to.
    fn screen(&mut self) -> &mut [Row; ROWS] {
        let behind = self.mode == Mode::PopUp;
        &mut self.screens[if behind {
            1 - self.displayed
        } else {
            self.displayed
        }]
    }

    fn move_cursor(&mut self, by: isize) {
        self.column = self.column.saturating_add_signed(by).min(COLUMNS);
    }

    fn write(&mut self, code: u8) {
        if self.mode == Mode::Text {
            return;
        }
        // In a full row each further character replaces the last one.
        let column = self.column.min(COLUMNS - 1);
        let row = self.row;
        self.screen()[row].get_or_insert([b' '; COLUMNS])[column] = code;
        self.move_cursor(1);
    }

    fn backspace(&mut self) {
        if self.mode == Mode::Text || self.column == 0 {
            return;
        }
        self.column -= 1;
        let (row, column) = (self.row, self.column);
        if let Some(row) = &mut self.screen()[row] {
            row[column] = b' ';
        }
    }

    fn roll_up(&mut self) {
        let Mode::RollUp(keep) = self.mode else {
            return;
        };
        let bottom = self.row;
        let top = (bottom + 1).saturating_sub(keep);
        let screen = self.screen();
        // What is above the rows that are kept goes, but for the row right above them.
        screen[..top.saturating_sub(1)].fill(None);
        screen[top..=bottom].rotate_left(1);
        screen[bottom] = None;
        self.column = 0;
    }

    /// The text on the screen: its rows without the blanks at their ends, and without empty ones.
    fn text(&self) -> Vec<u8> {
        let rows = self.screens[self.displayed].iter().flatten();
        let rows = rows.filter_map(|row| {
            let end = row.iter().rposition(|&c| c != b' ')?;
            Some(
                row[..=end]
                    .iter()
                    .map(|&c| character(c))
                    .collect::<String>(),
            )
        });
        rows.collect::<Vec<_>>().join("\n").into_bytes()
    }

    /// Ends the last caption and begins the next where another text is on the screen now.
    fn show(&mut self, time: f64) -> bool {
        let text = self.text();
        if text == self.shown {
            return false;
        }
        let mut changed = false;
        if let Some(last) = self.cues.last_mut().filter(|last| last.end > time) {
            last.end = time;
            changed = true;
        }
        if !text.is_empty() {
            let cue = Cue {
                start: time,
                end: time + MOST_HOLD,
                text: text.clone(),
            };
            // At the limit the first one makes room.
            if self.cues.len() == MOST_CUES {
                self.cues.remove(0);
            }
            self.cues.push(cue);
            self.has_captions = true;
            changed = true;
        }
        self.shown = text;
        changed
    }
}

/// The character of a code: line 21's own set below 0x80, then the three sets of two-byte codes.
fn character(code: u8) -> char {
    /// From 0x80 on.
    const EXTENDED: [char; 80] = [
        '®', '°', '½', '¿', '™', '¢', '£', '♪', 'à', '\u{a0}', 'è', 'â', 'ê', 'î', 'ô',
        'û', // 0x80
        'Á', 'É', 'Ó', 'Ú', 'Ü', 'ü', '\'', '¡', '*', '\'', '-', '©', '℠', '.', '“',
        '”', // 0x90
        'À', 'Â', 'Ç', 'È', 'Ê', 'Ë', 'ë', 'Î', 'Ï', 'ï', 'Ô', 'Ù', 'ù', 'Û', '«',
        '»', // 0xa0
        'Ã', 'ã', 'Í', 'Ì', 'ì', 'Ò', 'ò', 'Õ', 'õ', '{', '}', '\\', '^', '_', '¦',
        '~', // 0xb0
        'Ä', 'ä', 'Ö', 'ö', 'ß', '¥', '¤', '█', 'Å', 'å', 'Ø', 'ø', '┌', '┐', '└',
        '┘', // 0xc0
    ];
    match code {
        0x2a => 'á',
        0x5c => 'é',
        0x5e => 'í',
        0x5f => 'ó',
        0x60 => 'ú',
        0x7b => 'ç',
        0x7c => '÷',
        0x7d => 'Ñ',
        0x7e => 'ñ',
        0x7f => '█',
        0x20..0x7f => code.into(),
        _ => code
            .checked_sub(0x80)
            .and_then(|i| EXTENDED.get(usize::from(i)).copied())
            .unwrap_or('?'),
    }
}

#[cfg(test)]
mod tests;
