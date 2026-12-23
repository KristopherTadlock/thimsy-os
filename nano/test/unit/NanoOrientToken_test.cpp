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

// nano/NanoOrientToken.h (parity item 20): every rule and precedence, the ROM game, and the old
// Android answer for apps and the home over every input combination.

#include "NanoOrientToken.h"

#include <map>
#include <string>

#include <gtest/gtest.h>

namespace ot = android::orienttoken;

namespace {

ot::Lookup entries(std::map<std::string, std::string> m) {
    return [m](const std::string& pkg) {
        auto it = m.find(pkg);
        return it == m.end() ? std::string() : it->second;
    };
}

// orientationTick's answer before parity item 20, for the combinations it could see.
std::string oldResolve(bool nanoInFront, const std::string& mode, const std::string& nanoSetting,
                       const std::string& launchedPkg, const ot::Lookup& entry) {
    const std::string nano = nanoSetting.empty() ? "landscape" : nanoSetting;
    if (nanoInFront) return nano;
    if (mode == "force_landscape") return "landscape";
    if (mode == "force_portrait") return "portrait";
    if (mode == "force_rev_landscape") return "rev_landscape";
    if (mode == "force_rev_portrait") return "rev_portrait";
    if (launchedPkg.empty()) return nano;
    const std::string e = entry(launchedPkg);
    return e.empty() ? "none" : e;
}

}  // namespace

TEST(OrientToken, RulesAndPrecedence) {
    const auto look = entries({{"app.a", "portrait"}, {"com.retroarch.aarch64", "rev_portrait"}});
    ot::Inputs in;
    in.nanoSetting = "rev_landscape";
    in.orientMode = "force_portrait";
    in.launchedPkg = "app.a";
    in.nanoInFront = true;
    EXPECT_EQ(ot::resolve(in, look), "rev_landscape");  // rule 1 beats force and per-app
    in.nanoInFront = false;
    EXPECT_EQ(ot::resolve(in, look), "portrait");       // rule 2 beats per-app
    in.orientMode = "normal";
    EXPECT_EQ(ot::resolve(in, look), "portrait");       // rule 3: the app's entry
    in.launchedPkg = "app.b";
    EXPECT_EQ(ot::resolve(in, look), "none");           // rule 3, no entry: the app's own request
    in.launchedPkg.clear();
    EXPECT_EQ(ot::resolve(in, look), "rev_landscape");  // rule 4, nothing in front
    in.nanoSetting.clear();
    EXPECT_EQ(ot::resolve(in, look), "landscape");      // unset reads as landscape
}

TEST(OrientToken, ForceModes) {
    ot::Inputs in;
    in.launchedPkg = "app.a";
    const auto look = entries({{"app.a", "landscape"}});
    for (const auto& c : {std::pair<const char*, const char*>{"force_landscape", "landscape"},
                          {"force_portrait", "portrait"}, {"force_rev_landscape", "rev_landscape"},
                          {"force_rev_portrait", "rev_portrait"}}) {
        in.orientMode = c.first;
        EXPECT_EQ(ot::resolve(in, look), c.second) << c.first;
    }
    in.orientMode = "force_sideways";  // unknown: not a force, falls through
    EXPECT_EQ(ot::resolve(in, look), "landscape");
}

TEST(OrientToken, RomGame) {
    const auto look = entries({{"com.retroarch.aarch64", "portrait"}});
    ot::Inputs in;
    in.nanoSetting = "landscape";
    in.appLaunched = true;
    in.launchApp = "com.retroarch.aarch64";
    EXPECT_EQ(ot::resolve(in, look), "portrait");  // the emulator's entry turns its games
    EXPECT_EQ(ot::targetPackage(in), "com.retroarch.aarch64");
    in.launchApp = "org.ppsspp.ppsspp";            // no entry: Nano's own setting, as before
    EXPECT_EQ(ot::resolve(in, look), "landscape");
    in.appLaunched = false;                        // no game in front
    in.launchApp = "com.retroarch.aarch64";
    EXPECT_EQ(ot::resolve(in, look), "landscape");
    EXPECT_EQ(ot::targetPackage(in), "");
    in.launchedPkg = "app.a";                      // an app wins over the ROM fields
    in.appLaunched = true;
    EXPECT_EQ(ot::targetPackage(in), "app.a");
    EXPECT_EQ(ot::resolve(in, look), "none");
}

TEST(OrientToken, AndroidUnchangedForAppsAndHome) {
    const auto look = entries({{"app.a", "auto"}});
    for (bool front : {false, true})
        for (const char* mode : {"", "normal", "force_landscape", "force_portrait",
                                 "force_rev_landscape", "force_rev_portrait", "junk"})
            for (const char* nano : {"", "landscape", "portrait", "auto"})
                for (const char* pkg : {"", "app.a", "app.b"}) {
                    ot::Inputs in;
                    in.nanoInFront = front;
                    in.orientMode = mode;
                    in.nanoSetting = nano;
                    in.launchedPkg = pkg;
                    // appLaunched/launchApp unset: the old code's whole world.
                    EXPECT_EQ(ot::resolve(in, look), oldResolve(front, mode, nano, pkg, look))
                        << front << " " << mode << " " << nano << " " << pkg;
                }
}

TEST(OrientToken, TurnFor) {
    EXPECT_EQ(ot::turnFor("landscape"), 0);
    EXPECT_EQ(ot::turnFor("rev_landscape"), 180);
    EXPECT_EQ(ot::turnFor("portrait"), 270);
    EXPECT_EQ(ot::turnFor("rev_portrait"), 90);
    EXPECT_EQ(ot::turnFor("none"), 0);
    EXPECT_EQ(ot::turnFor("auto"), 0);  // Auto without the accelerometer's turn
    EXPECT_EQ(ot::turnFor(""), 0);
    EXPECT_EQ(ot::turnFor("sideways"), 0);
}

TEST(OrientToken, TurnForAutoTakesTheAccelerometer) {
    EXPECT_EQ(ot::turnFor("auto", 90), 90);
    EXPECT_EQ(ot::turnFor("auto", 180), 180);
    EXPECT_EQ(ot::turnFor("auto", 270), 270);
    EXPECT_EQ(ot::turnFor("auto", 0), 0);
    EXPECT_EQ(ot::turnFor("auto", -1), 0);   // nothing published: Landscape, as the home's Auto
    EXPECT_EQ(ot::turnFor("auto", 45), 0);
    // Every other token ignores the sensor.
    for (const char* token : {"landscape", "rev_landscape", "portrait", "rev_portrait", "none", "", "x"})
        EXPECT_EQ(ot::turnFor(token, 90), ot::turnFor(token)) << token;
}

TEST(OrientToken, GameTurn) {
    EXPECT_EQ(ot::gameTurn(0, "landscape", 0), 0);
    EXPECT_EQ(ot::gameTurn(90, "landscape", 0), 90);
    EXPECT_EQ(ot::gameTurn(90, "portrait", 90), 0);         // only Auto reads the sensor
    EXPECT_EQ(ot::gameTurn(270, "rev_landscape", 0), 90);   // past a whole turn
    EXPECT_EQ(ot::gameTurn(270, "auto", 180), 90);
    EXPECT_EQ(ot::gameTurn(90, "auto", 45), 90);            // no turn of the four: Landscape
    EXPECT_EQ(ot::gameTurn(45, "portrait", 0), 270);        // a panel turned by none of the four: unturned
    EXPECT_EQ(ot::gameTurn(-90, "landscape", 0), 0);
}

TEST(OrientToken, ParseApps) {
    const auto m = ot::parseApps(
        R"({"version":1,"apps":{"app.a":"portrait","app.b":"","app.c":3,"app.d":"auto"}})");
    EXPECT_EQ(m.size(), 2u);
    EXPECT_EQ(m.at("app.a"), "portrait");
    EXPECT_EQ(m.at("app.d"), "auto");
    EXPECT_TRUE(ot::parseApps("").empty());
    EXPECT_TRUE(ot::parseApps("{bad json").empty());
    EXPECT_TRUE(ot::parseApps(R"({"apps":[]})").empty());
    EXPECT_TRUE(ot::parseApps(R"([1,2])").empty());
    EXPECT_TRUE(ot::parseApps(R"({"version":1})").empty());
}
