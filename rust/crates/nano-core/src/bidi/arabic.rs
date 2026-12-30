// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The forms of the Arabic letters: alone, at a word's end, at its start and within it, by what a letter connects to.
//! Made once by a script that was not kept: change the table here.

/// A letter's presentation forms, by the sides it can connect on.
#[derive(Clone, Copy)]
pub enum Forms {
    /// Never.
    Alone(char),
    /// To the letter before it: alone, at the end.
    Before([char; 2]),
    /// On both sides: alone, at the end, at the start, within.
    Both([char; 4]),
}
use Forms::{Alone, Before, Both};

impl Forms {
    pub fn joins_before(self) -> bool {
        !matches!(self, Alone(_))
    }

    pub fn joins_after(self) -> bool {
        matches!(self, Both(_))
    }

    /// The form where the letters beside it connect or do not.
    pub fn with(self, before: bool, after: bool) -> char {
        match self {
            Alone(form) => form,
            Before(forms) => forms[usize::from(before)],
            Both(forms) => forms[usize::from(before) + 2 * usize::from(after)],
        }
    }
}

pub fn forms_of(letter: char) -> Option<Forms> {
    let at = LETTERS.binary_search_by_key(&letter, |l| l.0).ok()?;
    Some(LETTERS[at].1)
}

/// The sign for lam and this alef after it: alone, and after a letter that connects.
pub fn lam_alef(alef: char) -> Option<[char; 2]> {
    match alef {
        '\u{622}' => Some(['\u{fef5}', '\u{fef6}']),
        '\u{623}' => Some(['\u{fef7}', '\u{fef8}']),
        '\u{625}' => Some(['\u{fef9}', '\u{fefa}']),
        '\u{627}' => Some(['\u{fefb}', '\u{fefc}']),
        _ => None,
    }
}

/// In rising order. `Both` is alone, end, start, within, as the letters' own block has them.
#[rustfmt::skip]
static LETTERS: [(char, Forms); 77] = [
    ('\u{621}', Alone('\u{fe80}')), // hamza
    ('\u{622}', Before(['\u{fe81}', '\u{fe82}'])), // alef with madda above
    ('\u{623}', Before(['\u{fe83}', '\u{fe84}'])), // alef with hamza above
    ('\u{624}', Before(['\u{fe85}', '\u{fe86}'])), // waw with hamza above
    ('\u{625}', Before(['\u{fe87}', '\u{fe88}'])), // alef with hamza below
    ('\u{626}', Both(['\u{fe89}', '\u{fe8a}', '\u{fe8b}', '\u{fe8c}'])), // yeh with hamza above
    ('\u{627}', Before(['\u{fe8d}', '\u{fe8e}'])), // alef
    ('\u{628}', Both(['\u{fe8f}', '\u{fe90}', '\u{fe91}', '\u{fe92}'])), // beh
    ('\u{629}', Before(['\u{fe93}', '\u{fe94}'])), // teh marbuta
    ('\u{62a}', Both(['\u{fe95}', '\u{fe96}', '\u{fe97}', '\u{fe98}'])), // teh
    ('\u{62b}', Both(['\u{fe99}', '\u{fe9a}', '\u{fe9b}', '\u{fe9c}'])), // theh
    ('\u{62c}', Both(['\u{fe9d}', '\u{fe9e}', '\u{fe9f}', '\u{fea0}'])), // jeem
    ('\u{62d}', Both(['\u{fea1}', '\u{fea2}', '\u{fea3}', '\u{fea4}'])), // hah
    ('\u{62e}', Both(['\u{fea5}', '\u{fea6}', '\u{fea7}', '\u{fea8}'])), // khah
    ('\u{62f}', Before(['\u{fea9}', '\u{feaa}'])), // dal
    ('\u{630}', Before(['\u{feab}', '\u{feac}'])), // thal
    ('\u{631}', Before(['\u{fead}', '\u{feae}'])), // reh
    ('\u{632}', Before(['\u{feaf}', '\u{feb0}'])), // zain
    ('\u{633}', Both(['\u{feb1}', '\u{feb2}', '\u{feb3}', '\u{feb4}'])), // seen
    ('\u{634}', Both(['\u{feb5}', '\u{feb6}', '\u{feb7}', '\u{feb8}'])), // sheen
    ('\u{635}', Both(['\u{feb9}', '\u{feba}', '\u{febb}', '\u{febc}'])), // sad
    ('\u{636}', Both(['\u{febd}', '\u{febe}', '\u{febf}', '\u{fec0}'])), // dad
    ('\u{637}', Both(['\u{fec1}', '\u{fec2}', '\u{fec3}', '\u{fec4}'])), // tah
    ('\u{638}', Both(['\u{fec5}', '\u{fec6}', '\u{fec7}', '\u{fec8}'])), // zah
    ('\u{639}', Both(['\u{fec9}', '\u{feca}', '\u{fecb}', '\u{fecc}'])), // ain
    ('\u{63a}', Both(['\u{fecd}', '\u{fece}', '\u{fecf}', '\u{fed0}'])), // ghain
    ('\u{640}', Both(['\u{640}', '\u{640}', '\u{640}', '\u{640}'])), // tatweel (joins both sides, one form)
    ('\u{641}', Both(['\u{fed1}', '\u{fed2}', '\u{fed3}', '\u{fed4}'])), // feh
    ('\u{642}', Both(['\u{fed5}', '\u{fed6}', '\u{fed7}', '\u{fed8}'])), // qaf
    ('\u{643}', Both(['\u{fed9}', '\u{feda}', '\u{fedb}', '\u{fedc}'])), // kaf
    ('\u{644}', Both(['\u{fedd}', '\u{fede}', '\u{fedf}', '\u{fee0}'])), // lam
    ('\u{645}', Both(['\u{fee1}', '\u{fee2}', '\u{fee3}', '\u{fee4}'])), // meem
    ('\u{646}', Both(['\u{fee5}', '\u{fee6}', '\u{fee7}', '\u{fee8}'])), // noon
    ('\u{647}', Both(['\u{fee9}', '\u{feea}', '\u{feeb}', '\u{feec}'])), // heh
    ('\u{648}', Before(['\u{feed}', '\u{feee}'])), // waw
    ('\u{649}', Both(['\u{feef}', '\u{fef0}', '\u{fbe8}', '\u{fbe9}'])), // alef maksura
    ('\u{64a}', Both(['\u{fef1}', '\u{fef2}', '\u{fef3}', '\u{fef4}'])), // yeh
    ('\u{671}', Before(['\u{fb50}', '\u{fb51}'])), // alef wasla
    ('\u{677}', Alone('\u{fbdd}')), // u with hamza above
    ('\u{679}', Both(['\u{fb66}', '\u{fb67}', '\u{fb68}', '\u{fb69}'])), // tteh
    ('\u{67a}', Both(['\u{fb5e}', '\u{fb5f}', '\u{fb60}', '\u{fb61}'])), // tteheh
    ('\u{67b}', Both(['\u{fb52}', '\u{fb53}', '\u{fb54}', '\u{fb55}'])), // beeh
    ('\u{67e}', Both(['\u{fb56}', '\u{fb57}', '\u{fb58}', '\u{fb59}'])), // peh
    ('\u{67f}', Both(['\u{fb62}', '\u{fb63}', '\u{fb64}', '\u{fb65}'])), // teheh
    ('\u{680}', Both(['\u{fb5a}', '\u{fb5b}', '\u{fb5c}', '\u{fb5d}'])), // beheh
    ('\u{683}', Both(['\u{fb76}', '\u{fb77}', '\u{fb78}', '\u{fb79}'])), // nyeh
    ('\u{684}', Both(['\u{fb72}', '\u{fb73}', '\u{fb74}', '\u{fb75}'])), // dyeh
    ('\u{686}', Both(['\u{fb7a}', '\u{fb7b}', '\u{fb7c}', '\u{fb7d}'])), // tcheh
    ('\u{687}', Both(['\u{fb7e}', '\u{fb7f}', '\u{fb80}', '\u{fb81}'])), // tcheheh
    ('\u{688}', Before(['\u{fb88}', '\u{fb89}'])), // ddal
    ('\u{68c}', Before(['\u{fb84}', '\u{fb85}'])), // dahal
    ('\u{68d}', Before(['\u{fb82}', '\u{fb83}'])), // ddahal
    ('\u{68e}', Before(['\u{fb86}', '\u{fb87}'])), // dul
    ('\u{691}', Before(['\u{fb8c}', '\u{fb8d}'])), // rreh
    ('\u{698}', Before(['\u{fb8a}', '\u{fb8b}'])), // jeh
    ('\u{6a4}', Both(['\u{fb6a}', '\u{fb6b}', '\u{fb6c}', '\u{fb6d}'])), // veh
    ('\u{6a6}', Both(['\u{fb6e}', '\u{fb6f}', '\u{fb70}', '\u{fb71}'])), // peheh
    ('\u{6a9}', Both(['\u{fb8e}', '\u{fb8f}', '\u{fb90}', '\u{fb91}'])), // keheh
    ('\u{6ad}', Both(['\u{fbd3}', '\u{fbd4}', '\u{fbd5}', '\u{fbd6}'])), // ng
    ('\u{6af}', Both(['\u{fb92}', '\u{fb93}', '\u{fb94}', '\u{fb95}'])), // gaf
    ('\u{6b1}', Both(['\u{fb9a}', '\u{fb9b}', '\u{fb9c}', '\u{fb9d}'])), // ngoeh
    ('\u{6b3}', Both(['\u{fb96}', '\u{fb97}', '\u{fb98}', '\u{fb99}'])), // gueh
    ('\u{6ba}', Before(['\u{fb9e}', '\u{fb9f}'])), // noon ghunna
    ('\u{6bb}', Both(['\u{fba0}', '\u{fba1}', '\u{fba2}', '\u{fba3}'])), // rnoon
    ('\u{6be}', Both(['\u{fbaa}', '\u{fbab}', '\u{fbac}', '\u{fbad}'])), // heh doachashmee
    ('\u{6c0}', Before(['\u{fba4}', '\u{fba5}'])), // heh with yeh above
    ('\u{6c1}', Both(['\u{fba6}', '\u{fba7}', '\u{fba8}', '\u{fba9}'])), // heh goal
    ('\u{6c5}', Before(['\u{fbe0}', '\u{fbe1}'])), // kirghiz oe
    ('\u{6c6}', Before(['\u{fbd9}', '\u{fbda}'])), // oe
    ('\u{6c7}', Before(['\u{fbd7}', '\u{fbd8}'])), // u
    ('\u{6c8}', Before(['\u{fbdb}', '\u{fbdc}'])), // yu
    ('\u{6c9}', Before(['\u{fbe2}', '\u{fbe3}'])), // kirghiz yu
    ('\u{6cb}', Before(['\u{fbde}', '\u{fbdf}'])), // ve
    ('\u{6cc}', Both(['\u{fbfc}', '\u{fbfd}', '\u{fbfe}', '\u{fbff}'])), // farsi yeh
    ('\u{6d0}', Both(['\u{fbe4}', '\u{fbe5}', '\u{fbe6}', '\u{fbe7}'])), // e
    ('\u{6d2}', Before(['\u{fbae}', '\u{fbaf}'])), // yeh barree
    ('\u{6d3}', Before(['\u{fbb0}', '\u{fbb1}'])), // yeh barree with hamza above
];

#[test]
fn the_letters_are_in_rising_order() {
    assert!(LETTERS.is_sorted_by(|a, b| a.0 < b.0));
}
