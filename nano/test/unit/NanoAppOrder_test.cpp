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

// NanoAppOrder.h: the pinned apps come first in the ES-DE home's Applications.

#include "NanoAppOrder.h"
#include "NanoListMove.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using android::apporder::Order;
using android::apporder::pinnedFirst;
using android::listmove::highlightedRow;

namespace {

using Names = std::vector<std::string>;

struct App { std::string packageName; };

const std::vector<App> kApps = {{"browser"}, {"files"}, {"music"}, {"video"}};

Order orderOf(const std::vector<App>& apps, const Names& pins) {
    return pinnedFirst(apps, [](const App& a) -> const std::string& { return a.packageName; }, pins);
}
Names rows(const std::vector<App>& apps, const Order& order) {
    Names out;
    for (int i : order.at) out.push_back(apps[(size_t)i].packageName);
    return out;
}
// The row the highlight goes to when the pins change from BEFORE to NOW.
int rowAfter(const Names& before, const Names& now, int sel) {
    const std::string on = rows(kApps, orderOf(kApps, before))[(size_t)sel];
    const Order next = orderOf(kApps, now);
    return highlightedRow(next.at, [](int i) { return kApps[(size_t)i].packageName; }, on, sel);
}

}  // namespace

TEST(AppOrder, WithoutPinsTheListIsAsItWas) {
    const Order o = orderOf(kApps, {});
    EXPECT_EQ(rows(kApps, o), (Names{"browser", "files", "music", "video"}));
    EXPECT_EQ(o.pinned, 0);
}

TEST(AppOrder, PinnedAppsComeFirstInTheOrderTheyWerePinned) {
    const Order o = orderOf(kApps, {"video", "files"});
    EXPECT_EQ(rows(kApps, o), (Names{"video", "files", "browser", "music"}));
    EXPECT_EQ(o.pinned, 2);
}

TEST(AppOrder, AnUninstalledPinHasNoRow) {
    const Order o = orderOf(kApps, {"gone", "music"});
    EXPECT_EQ(rows(kApps, o), (Names{"music", "browser", "files", "video"}));
    EXPECT_EQ(o.pinned, 1);
}

TEST(AppOrder, AnAppPinnedTwiceIsListedOnce) {
    const Order o = orderOf(kApps, {"music", "music"});
    EXPECT_EQ(rows(kApps, o), (Names{"music", "browser", "files", "video"}));
    EXPECT_EQ(o.pinned, 1);
}

TEST(AppOrder, NoAppsNoRows) {
    const Order o = orderOf({}, {"music"});
    EXPECT_TRUE(o.at.empty());
    EXPECT_EQ(o.pinned, 0);
}

TEST(AppOrder, EveryAppPinned) {
    const Order o = orderOf(kApps, {"video", "music", "files", "browser"});
    EXPECT_EQ(rows(kApps, o), (Names{"video", "music", "files", "browser"}));
    EXPECT_EQ(o.pinned, 4);
}

TEST(AppOrder, TheHighlightStaysOnTheAppThatIsPinnedOrUnpinned) {
    EXPECT_EQ(rowAfter({}, {"video"}, 3), 0);
    EXPECT_EQ(rowAfter({"video"}, {}, 0), 3);
    EXPECT_EQ(rowAfter({"files"}, {"files", "video"}, 3), 1);
}
