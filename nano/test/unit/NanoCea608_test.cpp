/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// nano/NanoCea608.cpp on whole cc_data payloads, one per picture, as a US broadcast carries them: each
// byte with its parity bit, each control code sent twice.
#include <gtest/gtest.h>

#include <stdint.h>

#include <string>
#include <vector>

#include "NanoCea608.h"

using android::NanoCea608;

namespace {

const char kNote[] = "\xe2\x99\xaa";
const char kEAcute[] = "\xc3\x89";
const std::string kLetters31 = "ABCDEFGHIJKLMNOPQRSTUVWXYZABCDE";

uint8_t withParity(int c) {
    int ones = 0;
    for (int bit = 0; bit < 7; bit++) ones += (c >> bit) & 1;
    return (uint8_t)(ones % 2 ? c : c | 0x80);
}

// A programme's captions as they arrive. CC1 is in field 1, CC3 in field 2.
class Programme {
public:
    explicit Programme(int channel = 0) : mField(channel >> 1) { mCaptions.setChannel(channel); }

    void pair(int a, int b) { picture(withParity(a), withParity(b)); }
    void damaged(int a, int b) { picture((uint8_t)(withParity(a) ^ 0x80), withParity(b)); }
    void control(int a, int b) { pair(a, b); pair(a, b); }
    void text(const std::string& s) {
        for (size_t i = 0; i < s.size(); i += 2) pair(s[i], i + 1 < s.size() ? s[i + 1] : 0);
    }
    void wait(double seconds) { mNow += seconds; }

    // A pop-up caption is written unseen on the bottom row, then shown.
    void beginPopUp() { control(0x14, 0x20); control(0x14, 0x2e); control(0x14, 0x70); }
    void showPopUp() { control(0x14, 0x2f); }
    void erase() { control(0x14, 0x2c); }
    // Live captions on the bottom row, the older rows above: 0x25 is two rows, 0x26 three.
    void beginRollUp(int rows) { control(0x14, rows); control(0x14, 0x2d); control(0x14, 0x70); }
    void newLine() { control(0x14, 0x2d); }
    void backspace() { control(0x14, 0x21); }

    double now() const { return mNow; }
    NanoCea608::Cue last() const {
        std::vector<NanoCea608::Cue> cues;
        mCaptions.copyCues(cues);
        return cues.empty() ? NanoCea608::Cue() : cues.back();
    }

private:
    // One picture: this field's pair, the other field's padding and an unused digital caption entry.
    void picture(uint8_t a, uint8_t b) {
        const uint8_t mine = (uint8_t)(0xfc | mField), other = (uint8_t)(0xfc | (1 - mField));
        const std::vector<uint8_t> payload = {0x40 | 3, 0xff, mine, a, b, other, 0x80, 0x80,
                                              0xfa, 0x00, 0x00, 0xff};
        mCaptions.feedGa94(payload.data(), payload.size(), mNow);
        mNow += 1001.0 / 30000.0;
    }

    int mField;
    double mNow = 100.0;
    NanoCea608 mCaptions;
};

}  // namespace

// ---- control codes are sent twice ----

TEST(NanoCea608, TwoMusicNotesAreTwo) {
    Programme p;
    p.beginPopUp();
    p.control(0x11, 0x37);
    p.control(0x11, 0x37);
    p.showPopUp();
    EXPECT_EQ(std::string(kNote) + kNote, p.last().text);
}

TEST(NanoCea608, ALiveCaptionersBackspacesEachTakeALetter) {
    Programme p;
    p.beginRollUp(0x25);
    p.text("THEIR");
    for (int i = 0; i < 3; i++) p.backspace();
    EXPECT_EQ("TH", p.last().text);
    p.text("ERE");
    EXPECT_EQ("THERE", p.last().text);
}

TEST(NanoCea608, EachNewLineScrollsOneRow) {
    Programme p;
    p.beginRollUp(0x26);
    p.text("ONE");
    p.newLine();
    p.text("TWO");
    EXPECT_EQ("ONE\nTWO", p.last().text);
    p.newLine();
    p.newLine();
    EXPECT_EQ("TWO", p.last().text);
}

// ---- damaged pairs ----

TEST(NanoCea608, ADamagedPairLosesItsOwnLettersOnly) {
    Programme p;
    p.beginPopUp();
    p.text("HELL");
    p.damaged('O', ' ');
    p.text("THERE");
    p.showPopUp();
    EXPECT_EQ("HELLTHERE", p.last().text);
}

TEST(NanoCea608, ADamagedCopyOfAControlCodeLosesNothing) {
    for (const bool first : {true, false}) {
        Programme p;
        p.control(0x14, 0x20);
        p.control(0x14, 0x2e);
        if (first) p.damaged(0x14, 0x70);
        p.pair(0x14, 0x70);
        if (!first) p.damaged(0x14, 0x70);
        p.text("HELLO");
        p.showPopUp();
        EXPECT_EQ("HELLO", p.last().text) << (first ? "first copy" : "second copy");
    }
}

// Field 2 also carries the programme's name and rating (XDS), between the captions.
TEST(NanoCea608, AProgrammeNameWithADamagedStartStaysOutOfTheCaption) {
    Programme p(2);
    p.beginRollUp(0x25);
    p.text("GOOD");
    p.damaged(0x01, 0x03);
    p.text("NEWS");
    p.pair(0x0f, 0x2d);
    p.control(0x14, 0x25);
    p.text(" DAY");
    EXPECT_EQ("GOOD DAY", p.last().text);
}

// ---- how long a caption stays ----

TEST(NanoCea608, ACaptionStaysOverALongScene) {
    Programme p;
    p.beginPopUp();
    p.text("[MUSIC]");
    p.showPopUp();
    // Its erase never comes: it goes by itself, but not within a scene of 15 seconds.
    EXPECT_GT(p.last().endSec, p.last().startSec + 15.0);
    EXPECT_LT(p.last().endSec, p.last().startSec + 20.0);
    p.wait(12.0);
    const double erased = p.now();
    p.erase();
    EXPECT_EQ("[MUSIC]", p.last().text);
    EXPECT_DOUBLE_EQ(erased, p.last().endSec);
}

// ---- a row of all 32 columns ----

TEST(NanoCea608, AnAccentedCapitalEndsAFullRow) {
    Programme p;
    p.beginPopUp();
    p.text(kLetters31 + "E");       // the plain letter, for a receiver without the accented one
    p.control(0x12, 0x21);
    p.showPopUp();
    EXPECT_EQ(kLetters31 + kEAcute, p.last().text);
}

TEST(NanoCea608, ABackspaceAfterAFullRowTakesItsLastLetter) {
    Programme p;
    p.beginRollUp(0x25);
    p.text(kLetters31 + "X");
    p.backspace();
    EXPECT_EQ(kLetters31, p.last().text);
}

TEST(NanoCea608, LettersPastAFullRowReplaceItsLastOne) {
    Programme p;
    p.beginPopUp();
    p.text(kLetters31 + "XYZ");
    p.showPopUp();
    EXPECT_EQ(kLetters31 + "Z", p.last().text);
}
