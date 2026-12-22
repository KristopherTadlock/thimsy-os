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

// nano/NanoLogUrl.h: nothing of a stream's login or token reaches the log.

#include "NanoLogUrl.h"

#include <gtest/gtest.h>

TEST(NanoLogUrl, KeepsTheSchemeAndTheHost) {
    EXPECT_EQ("http://tv.example.com", logUrl("http://tv.example.com/live/anna/secret/12.m3u8"));
    EXPECT_EQ("https://tv.example.com:8443", logUrl("https://tv.example.com:8443/get.php?username=anna&password=secret"));
    EXPECT_EQ("https://tv.example.com", logUrl("https://tv.example.com?token=secret"));
    EXPECT_EQ("https://tv.example.com", logUrl("https://tv.example.com#secret"));
    EXPECT_EQ("http://tv.example.com", logUrl("http://tv.example.com"));
    EXPECT_EQ("http://[2001:db8::1]:80", logUrl("http://[2001:db8::1]:80/x"));
}

TEST(NanoLogUrl, DropsTheLogin) {
    EXPECT_EQ("http://tv.example.com", logUrl("http://anna:secret@tv.example.com/a.ts"));
    EXPECT_EQ("http://tv.example.com", logUrl("http://anna:se@cret@tv.example.com/a.ts"));
    EXPECT_EQ("http://tv.example.com", logUrl("http://tv.example.com/a?next=http://anna:secret@x"));
}

TEST(NanoLogUrl, AFileIsNamedAndAnythingElseIsNot) {
    EXPECT_EQ("/storage/emulated/0/Music/a b.mp3", logUrl("/storage/emulated/0/Music/a b.mp3"));
    EXPECT_EQ("(address without a scheme)", logUrl("anna:secret@tv.example.com/a"));
    EXPECT_EQ("(address without a scheme)", logUrl(""));
}
