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

// Tests the on-screen keyboard's text rules (NanoOskText.h).

#include <gtest/gtest.h>

#include <string>

#include "NanoOskText.h"

namespace android {
namespace {

using namespace nanoosk;

TEST(NanoOskText, TheCaretStepsOverWholeCharacters) {
    const std::string s = "a\xc3\xa9\xe0\xb8\x81";   // a é ก
    EXPECT_EQ(nextStart(s, 0), 1);
    EXPECT_EQ(nextStart(s, 1), 3);
    EXPECT_EQ(nextStart(s, 3), 6);
    EXPECT_EQ(nextStart(s, 6), 6);
    EXPECT_EQ(prevStart(s, 6), 3);
    EXPECT_EQ(prevStart(s, 3), 1);
    EXPECT_EQ(prevStart(s, 0), 0);
    EXPECT_EQ(prevStart(s, 99), 3);   // a caret left past a text that got shorter
}

TEST(NanoOskText, TypingGoesInAtTheCaret) {
    std::string s = "ac";
    int caret = 1;
    insertAtCaret(s, caret, "\xc3\xa9");
    EXPECT_EQ(s, "a\xc3\xa9""c");
    EXPECT_EQ(caret, 3);
    caret = 50;
    insertAtCaret(s, caret, "d");
    EXPECT_EQ(s, "a\xc3\xa9""cd");
    EXPECT_EQ(caret, 5);
}

TEST(NanoOskText, TextPastTheLimitIsCutBetweenCharacters) {
    std::string s(kTextCap - 3, 'x');
    int caret = (int)s.size();
    insertAtCaret(s, caret, "\xc3\xa9\xc3\xa9");   // four bytes, room for three
    EXPECT_EQ(s.size(), kTextCap - 1);
    EXPECT_EQ(s.substr(s.size() - 2), "\xc3\xa9");
    EXPECT_EQ(caret, (int)s.size());
    insertAtCaret(s, caret, "yz");
    EXPECT_EQ(s.size(), kTextCap);
    insertAtCaret(s, caret, "!");
    EXPECT_EQ(s.size(), kTextCap);
    EXPECT_EQ(s.back(), 'y');
}

TEST(NanoOskText, APastedPasswordLosesItsLineEnd) {
    EXPECT_EQ(cleanPaste("hunter2\r\n", 100), "hunter2");
    EXPECT_EQ(cleanPaste("\n\thunter2", 100), "hunter2");
    EXPECT_EQ(cleanPaste(" two words ", 100), " two words ");   // spaces are the text's own
}

TEST(NanoOskText, APasteOfSeveralLinesBecomesOneLine) {
    EXPECT_EQ(cleanPaste("one\r\n\ttwo\nthree", 100), "one two three");
}

TEST(NanoOskText, APasteBringsNoInvisibleOrBrokenCharacters) {
    EXPECT_EQ(cleanPaste("a\x1b[0mb\x7f", 100), "a[0mb");
    EXPECT_EQ(cleanPaste("\xef\xbb\xbf""a\xe2\x80\xae""b\xe2\x80\x8b""c", 100), "abc");   // BOM, RLO, ZWSP
    EXPECT_EQ(cleanPaste("a\xff\xc3", 100), "a");
    EXPECT_EQ(cleanPaste("a\xc0\xaf""b", 100), "ab");           // an overlong slash
    EXPECT_EQ(cleanPaste("a\xed\xa0\x80""b", 100), "ab");       // a surrogate
    EXPECT_EQ(cleanPaste(std::string("ab\0cd", 5), 100), "ab");
    // The joiners that Persian and Indic text need stay.
    EXPECT_EQ(cleanPaste("a\xe2\x80\x8c""b", 100), "a\xe2\x80\x8c""b");
}

TEST(NanoOskText, APasteIsCutBetweenCharacters) {
    EXPECT_EQ(cleanPaste("ab\xc3\xa9", 3), "ab");
    EXPECT_EQ(cleanPaste("ab\xc3\xa9", 4), "ab\xc3\xa9");
    EXPECT_EQ(cleanPaste("ab\nc", 3), "ab");
}

TEST(NanoOskText, WipingOverwritesTheText) {
    std::string s = "a password that is too long to be kept inside the string object";
    const char* p = s.data();
    const size_t n = s.size();
    wipe(s);
    EXPECT_TRUE(s.empty());
    ASSERT_EQ(s.data(), p);   // the same memory, still the string's own
    for (size_t i = 0; i < n; i++) EXPECT_EQ(p[i], '\0') << i;
}

float ten(int, int) { return 10.0f; }

TEST(NanoOskText, AShortTextIsShownWhole) {
    int start = -1, end = -1;
    float before = -1.0f;
    visibleText("abcde", 2, 100.0f, ten, &start, &end, &before);
    EXPECT_EQ(start, 0);
    EXPECT_EQ(end, 5);
    EXPECT_FLOAT_EQ(before, 20.0f);
}

TEST(NanoOskText, ALongTextIsShownAroundTheCaret) {
    const std::string s(50, 'a');
    int start = -1, end = -1;
    float before = -1.0f;
    visibleText(s, 25, 100.0f, ten, &start, &end, &before);
    EXPECT_EQ(start, 17);
    EXPECT_EQ(end, 27);
    EXPECT_FLOAT_EQ(before, 80.0f);
    visibleText(s, 50, 100.0f, ten, &start, &end, &before);   // at the end the room is used up
    EXPECT_EQ(start, 40);
    EXPECT_EQ(end, 50);
    visibleText(s, 0, 100.0f, ten, &start, &end, &before);
    EXPECT_EQ(start, 0);
    EXPECT_EQ(end, 10);
}

TEST(NanoOskText, ALongTextIsMeasuredOnlyWhereItIsShown) {
    const std::string s(100000, 'a');
    int start = 0, end = 0, asked = 0;
    float before = 0.0f;
    visibleText(s, 50000, 100.0f, [&](int, int) { asked++; return 10.0f; }, &start, &end, &before);
    EXPECT_LE(asked, 12);
}

float thirty(int) { return 30.0f; }

TEST(NanoOskText, TheFocusedCandidateIsInView) {
    EXPECT_EQ(firstCandidate(0, -1, 9, 100.0f, thirty), 0);
    EXPECT_EQ(firstCandidate(0, 2, 9, 100.0f, thirty), 0);   // three fit
    EXPECT_EQ(firstCandidate(0, 3, 9, 100.0f, thirty), 1);
    EXPECT_EQ(firstCandidate(4, 3, 9, 100.0f, thirty), 3);
    EXPECT_EQ(firstCandidate(8, -1, 4, 100.0f, thirty), 0);  // the list got shorter
    EXPECT_EQ(firstCandidate(0, 5, 9, 10.0f, thirty), 5);    // one wider than the bar
}

}  // namespace
}  // namespace android
