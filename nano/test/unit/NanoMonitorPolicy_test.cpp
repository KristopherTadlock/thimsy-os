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

// NanoMonitorPolicy against nano-144's own rules: test/fixtures/monitor_policy/cases.tsv is what
// GammaosScreenArrangement and GammaosEdid give (tools/monitor-policy/gen_cases.py runs them), and
// every line must come out the same here. Then the cases nano-144's check names, by hand.

#include <gtest/gtest.h>

#include <math.h>
#include <stdio.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "NanoMonitorPolicy.h"
#include "nano_test_util.h"

using namespace android;
using monpolicy::Mode;

namespace {

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        const size_t at = s.find(sep, start);
        out.push_back(s.substr(start, at == std::string::npos ? std::string::npos : at - start));
        if (at == std::string::npos) return out;
        start = at + 1;
    }
}

// "WxH@R" as Java's Float.toString wrote it (strtof reads it back to the same float).
Mode mode(const std::string& s) {
    Mode m;
    char rate[32] = {};
    EXPECT_EQ(3, sscanf(s.c_str(), "%dx%d@%31s", &m.width, &m.height, rate)) << s;
    m.hz = strtof(rate, nullptr);
    return m;
}

std::vector<Mode> modes(const std::string& s) {
    std::vector<Mode> out;
    if (s.empty()) return out;
    for (const auto& one : split(s, ' ')) out.push_back(mode(one));
    return out;
}

void size(const std::string& s, int* w, int* h) { ASSERT_EQ(2, sscanf(s.c_str(), "%dx%d", w, h)) << s; }

std::string sizeText(bool ok, int w, int h) { return ok ? std::to_string(w) + "x" + std::to_string(h) : "null"; }

std::string modeText(const Mode* m) { return m ? std::to_string(m->width) + "x" + std::to_string(m->height) : "-"; }

std::vector<uint8_t> hex(const std::string& s) {
    std::vector<uint8_t> out;
    if (s == "-") return out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(uint8_t(strtoul(s.substr(i, 2).c_str(), nullptr, 16)));
    return out;
}

std::string bytesHex(const std::vector<uint8_t>& d) {
    std::string out;
    char b[3];
    for (uint8_t x : d) {
        snprintf(b, sizeof(b), "%02x", x);
        out += b;
    }
    return out;
}

std::string unbar(std::string s) {
    for (char& c : s) if (c == '|') c = '\n';
    return s;
}

// Java's Math.round on a float.
long jround(float v) { return long(floorf(v + 0.5f)); }

std::string got(const std::vector<std::string>& in) {
    const std::string kind = in[0];
    if (kind == "auto") {
        return std::to_string(monpolicy::autoMode(modes(in[4]), atoi(in[3].c_str()), in[1] == "1", in[2] == "1"));
    }
    if (kind == "nativeauto") {
        int w = 0, h = 0;
        size(in[4], &w, &h);
        return std::to_string(
                monpolicy::autoMode(modes(in[5]), atoi(in[3].c_str()), in[1] == "1", in[2] == "1", w, h));
    }
    if (kind == "held") {
        int w = 0, h = 0;
        size(in[4], &w, &h);
        Mode trial, stored;
        const bool hasTrial = in[5] != "-";
        const bool hasStored = in[6] != "-";
        if (hasTrial) trial = mode(in[5]);
        if (hasStored) stored = mode(in[6]);
        const auto c = monpolicy::monitorMode(modes(in[7]), atoi(in[3].c_str()), hasTrial ? &trial : nullptr,
                                              hasStored ? &stored : nullptr, in[1] == "1", in[2] == "1", w, h);
        return std::to_string(c.index) + " " + c.why;
    }
    if (kind == "refuse") {
        const std::string r = monpolicy::tryRefusal(modes(in[4]), mode(in[3]), in[1] == "1", in[2] == "1");
        return r.empty() ? "-" : r;
    }
    if (kind == "order") {
        std::string out;
        for (int i : monpolicy::listOrder(modes(in[3]), in[1] == "1", in[2] == "1")) {
            out += (out.empty() ? "" : " ") + std::to_string(i);
        }
        return out.empty() ? "-" : out;
    }
    if (kind == "rank") {
        return std::to_string(monpolicy::autoRank(atoi(in[1].c_str()), atoi(in[2].c_str()), strtof(in[3].c_str(), nullptr)));
    }
    if (kind == "native") {
        int w = 0, h = 0;
        size(in[1], &w, &h);
        int nw = 0, nh = 0;
        const bool ok = monpolicy::nativeSize(w, h, &nw, &nh);
        int aw = nw, ah = nh;
        if (ok) monpolicy::autoSize(&aw, &ah);
        return sizeText(ok, nw, nh) + "\t" + sizeText(ok, aw, ah);
    }
    if (kind == "text") {
        Mode m{1920, 1080, strtof(in[1].c_str(), nullptr)};
        return monpolicy::text(m);
    }
    if (kind == "parse") {
        Mode m;
        if (!monpolicy::parse(in[1], &m)) return "-";
        return monpolicy::text(m);
    }
    if (kind == "key") {
        const std::string k = monpolicy::monitorKey(in[1], in[2], atoi(in[3].c_str()), in[4]);
        return k.empty() ? "-" : k;
    }
    if (kind == "edid") {
        const auto d = hex(in[1]);
        monpolicy::Edid e;
        if (!monpolicy::parseEdid(d.data(), d.size(), &e)) return "null";
        return e.pnpId + " " + std::to_string(e.productId) + " " + std::to_string(e.width) + "x" +
               std::to_string(e.height) + " " + std::to_string(jround(e.hz * 100.0f));
    }
    if (kind == "store") {
        auto s = monpolicy::Store::parse(unbar(in[1]));
        std::string out = s.format();
        const auto dropped = s.settle(in[2] == "1", in[3] == "1");
        std::string list;
        for (const auto& k : dropped) list += (list.empty() ? "" : ",") + k;
        out += "\t" + s.format() + "\t" + (list.empty() ? "-" : list);
        for (char& c : out) if (c == '\n') c = '|';
        return out;
    }
    return "unknown kind " + kind;
}

TEST(NanoMonitorPolicy, MatchesNano144Rules) {
    std::ifstream in(nanotest::fixture("monitor_policy/cases.tsv"));
    ASSERT_TRUE(in.good()) << nanotest::fixture("monitor_policy/cases.tsv");
    std::string line;
    int cases = 0;
    int wrong = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto fields = split(line, '\t');
        size_t arrow = 0;
        while (arrow < fields.size() && fields[arrow] != "=>") arrow++;
        ASSERT_LT(arrow, fields.size()) << line;
        std::string want;
        for (size_t i = arrow + 1; i < fields.size(); i++) want += (i > arrow + 1 ? "\t" : "") + fields[i];
        const std::string have = got(std::vector<std::string>(fields.begin(), fields.begin() + arrow));
        cases++;
        if (have != want && ++wrong <= 20) ADD_FAILURE() << line << "\n  got " << have;
    }
    EXPECT_EQ(0, wrong) << "of " << cases;
    EXPECT_GT(cases, 3000);
}

// The owner's monitor and TV, as nano-144's check reads them.
TEST(NanoMonitorPolicy, OwnersMonitors) {
    const auto ktc = hex(
            "00ffffffffffff004d674827010000000e230103803c2178af2b85ac5343a226"
            "0a5054a5cb0081c081fc9500a9c0b300d1c0d1fca9fc565e00a0a0a029503020"
            "350055502100001a000000ff0030303030303030303030303030000000fd0030"
            "901ef03c000a202020202020000000fc004832375331370a202020202020017a");
    monpolicy::Edid e;
    ASSERT_TRUE(monpolicy::parseEdid(ktc.data(), ktc.size(), &e));
    EXPECT_EQ("SKG", e.pnpId);
    EXPECT_EQ(10056, e.productId);
    EXPECT_EQ(2560, e.width);
    EXPECT_EQ(1440, e.height);
    EXPECT_NEAR(59.95f, e.hz, 0.01f);
    EXPECT_EQ("H27S17", e.name);
    EXPECT_EQ(-1, e.modelYear);
    EXPECT_EQ(monpolicy::monitorKey("SKG", "10056", -1, "H27S17"), monpolicy::monitorKey(e));

    const auto tv = hex(
            "00ffffffffffff0020a300000000000025210103808f50780a3041a5554d9c27"
            "105054adcf00714f8140818081009500b300d1c081c004740030f2705a80b058"
            "8a0020c23100001e023a801871382d40582c450020c23100001e000000fc0036"
            "53657269657336350a202020000000fd00174c0f5122000a20202020202001a6");
    ASSERT_TRUE(monpolicy::parseEdid(tv.data(), tv.size(), &e));
    EXPECT_EQ("HEC", e.pnpId);
    EXPECT_EQ(0, e.productId);
    EXPECT_EQ(3840, e.width);
    EXPECT_EQ(2160, e.height);
    EXPECT_NEAR(30.0f, e.hz, 0.01f);
    EXPECT_EQ("6Series65", e.name);

    // The TV: Auto from native 4K is 1080p at 60, not 4K at 30.
    const std::vector<Mode> tvModes = {{3840, 2160, 30}, {2560, 1440, 60}, {1920, 1080, 60}, {1920, 1080, 50},
                                       {1280, 720, 60}};
    EXPECT_EQ(2, monpolicy::autoMode(tvModes, -1, false, true, 3840, 2160));
    // The monitor: Auto is its native 1440p.
    const std::vector<Mode> monModes = {{2560, 1440, 59.95f}, {2560, 1440, 144}, {1920, 1080, 60}};
    EXPECT_EQ(0, monpolicy::autoMode(monModes, -1, false, false, 2560, 1440));
}

TEST(NanoMonitorPolicy, HeldMode) {
    const std::vector<Mode> m = {{3840, 2160, 30}, {2560, 1440, 60}, {1920, 1080, 60}, {1920, 1080, 30}};
    const Mode trial{2560, 1440, 60};
    const Mode stored{1920, 1080, 59.94f};
    auto c = monpolicy::monitorMode(m, -1, &trial, &stored, false, true, 0, 0);
    EXPECT_EQ(1, c.index);
    EXPECT_EQ("trial", c.why);
    c = monpolicy::monitorMode(m, -1, nullptr, &stored, false, true, 0, 0);
    EXPECT_EQ(2, c.index);  // 59.94 stored, 60 listed: the same mode
    EXPECT_EQ("user", c.why);
    c = monpolicy::monitorMode(m, -1, nullptr, nullptr, false, true, 0, 0);
    EXPECT_EQ(2, c.index);
    EXPECT_EQ("auto", c.why);
    // A stored 4K mode on a build that can't show it, and 30 Hz in Dual Screen: Auto.
    const Mode uhd{3840, 2160, 30};
    EXPECT_EQ("auto", monpolicy::monitorMode(m, -1, nullptr, &uhd, false, false, 0, 0).why);
    const Mode slow{1920, 1080, 30};
    EXPECT_EQ("auto", monpolicy::monitorMode(m, -1, nullptr, &slow, true, true, 0, 0).why);
    EXPECT_EQ("user", monpolicy::monitorMode(m, -1, nullptr, &slow, false, true, 0, 0).why);
    EXPECT_EQ("2560x1440@60;trial", monpolicy::propValue(&trial, "trial"));
    EXPECT_EQ("", monpolicy::propValue(nullptr, "auto"));
}

TEST(NanoMonitorPolicy, NativeSize) {
    int w = 0, h = 0;
    ASSERT_TRUE(monpolicy::nativeSize(1366, 768, &w, &h));
    EXPECT_EQ("1365x768", sizeText(true, w, h));
    ASSERT_TRUE(monpolicy::nativeSize(3440, 1440, &w, &h));
    EXPECT_EQ("2560x1440", sizeText(true, w, h));
    EXPECT_FALSE(monpolicy::nativeSize(0, 1080, &w, &h));
}

// Linux's own step (the Java crops 1366 x 768 to 1365 x 768, which no monitor lists).
TEST(NanoMonitorPolicy, RoundedNativeMode) {
    const std::vector<Mode> m = {{1920, 1080, 60}, {1366, 768, 75}, {1366, 768, 59.79f}, {1360, 768, 60},
                                 {854, 480, 60}, {3440, 1440, 60}};
    EXPECT_EQ(2, monpolicy::roundedNativeMode(m, false, false, 1366, 768));
    EXPECT_EQ(4, monpolicy::roundedNativeMode(m, false, false, 854, 480));
    // An ultrawide is cropped, not rounded; a size that isn't cropped is autoMode's.
    EXPECT_EQ(-1, monpolicy::roundedNativeMode(m, false, false, 3440, 1440));
    EXPECT_EQ(-1, monpolicy::roundedNativeMode(m, false, false, 1360, 768));
    EXPECT_EQ(3, monpolicy::autoMode(m, -1, false, false, 1360, 768));
    EXPECT_EQ(-1, monpolicy::roundedNativeMode(m, false, false, 0, 0));
    // Not listed, or only at a film rate: Auto's own steps.
    EXPECT_EQ(-1, monpolicy::roundedNativeMode({{1920, 1080, 60}, {1366, 768, 24}}, false, false, 1366, 768));
}

TEST(NanoMonitorPolicy, Sha256KnownVectors) {
    EXPECT_EQ("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", bytesHex(monpolicy::sha256("")));
    EXPECT_EQ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", bytesHex(monpolicy::sha256("abc")));
    EXPECT_EQ("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
              bytesHex(monpolicy::sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")));
    EXPECT_EQ("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
              bytesHex(monpolicy::sha256(std::string(1000000, 'a'))));
}

TEST(NanoMonitorPolicy, StoreMarkers) {
    auto s = monpolicy::Store::parse("mode 00ff 2560x1440@60\napplying 00ff\n");
    EXPECT_TRUE(s.unplugged("00ff"));
    EXPECT_EQ("mode 00ff 2560x1440@60\n", s.format());
    s = monpolicy::Store::parse("mode 00ff 2560x1440@60\napplying 00ff\n");
    EXPECT_TRUE(s.dropIfApplying("00ff"));
    EXPECT_EQ("nonative 00ff\n", s.format());
    EXPECT_FALSE(s.dropIfApplying("00ff"));
    EXPECT_TRUE(monpolicy::Store::isKey("0123456789abcdef"));
    EXPECT_FALSE(monpolicy::Store::isKey("0123456789ABCDEF"));
    EXPECT_FALSE(monpolicy::Store::isKey(""));
}

TEST(NanoMonitorPolicy, Applying) {
    monpolicy::Applying a;
    a.key = "00ff";
    EXPECT_EQ(-1, a.update(false, 1000));
    EXPECT_EQ(monpolicy::kApplyingMs, a.update(true, 1000));
    EXPECT_EQ(5000, a.update(true, 16000));
    EXPECT_EQ(0, a.update(true, 21000));
    EXPECT_EQ(-1, a.update(false, 22000));
    EXPECT_EQ(monpolicy::kApplyingMs, a.update(true, 23000));
}

TEST(NanoMonitorPolicy, ListText) {
    monpolicy::ListFacts f;
    f.monitor = "HDMI-A-1";
    f.key = "0123456789abcdef";
    f.held = {2560, 1440, 60};
    f.why = "user";
    f.active = {2560, 1440, 60};
    f.autoMode = {1920, 1080, 60};
    f.nativeWidth = 3840;
    f.nativeHeight = 2160;
    const Mode stored{2560, 1440, 60};
    f.stored = &stored;
    f.revert = {2560, 1440, 60};
    f.modes = {{3840, 2160, 30}, {2560, 1440, 60}, {1920, 1080, 59.94f}};
    EXPECT_EQ(
            "monitor HDMI-A-1\nkey 0123456789abcdef\nheld 2560x1440@60 user\nactive 2560x1440@60\n"
            "auto 1920x1080@60\nnative 3840x2160\nnativeauto on\nstored 2560x1440@60\n"
            "revert 2560x1440@60\ntrial none\nmode 3840x2160@30\nmode 2560x1440@60\n"
            "mode 1920x1080@59.94\n",
            monpolicy::listText(f));
    EXPECT_EQ("trial 1920x1080@60 15 2560x1440@60",
              monpolicy::trialText({1920, 1080, 60}, 15000, {2560, 1440, 60}));
    (void)modeText;
}

}  // namespace
