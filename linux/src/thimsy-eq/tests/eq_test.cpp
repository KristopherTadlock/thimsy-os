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

// thimsy-eq's cores (DECISIONS.md CU-EQ): GammaEqDsp.h's property calls on a snapshot (Android's
// libcutils rules), the gate (Android's rule with Linux's card and jack), the chain against the
// golden vectors (tests/gen_golden.py's independent working of the same chain), and the store
// watch with a fake watcher.

#include <dirent.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>

#include "EqChain.h"
#include "EqGate.h"
#include "EqProps.h"
#include "EqWatch.h"
#include "gtest/gtest.h"
#include "thimsy/config.h"
#include "thimsy/watch.h"

using namespace thimsyeq;

namespace {

Snapshot snapOf(const std::map<std::string, std::string>& kv) {
    Snapshot s;
    for (const auto& p : kv) s.values.emplace(p.first, p.second);
    s.routeCard = parseCardIndex(s.find(kKeyAudioCard));
    return s;
}

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

struct TempDir {
    TempDir() {
        const char* t = getenv("TMPDIR");
        std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-eq-test-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (mkdtemp(buf.data()) != nullptr) path = buf.data();
    }
    ~TempDir() {
        if (!path.empty()) removeTree(path);
    }
    std::string path;
};

// ---- The golden vectors -------------------------------------------------------------------------

struct GoldenCase {
    std::string name;
    std::map<std::string, std::string> props;
    std::vector<int16_t> out;
};

struct Golden {
    unsigned rate = 0;
    size_t frames = 0;
    std::vector<int16_t> in;
    std::vector<GoldenCase> cases;
};

bool readHexBlock(std::istream& f, std::vector<int16_t>* out) {
    std::string line;
    while (std::getline(f, line)) {
        if (line == "end") return true;
        std::istringstream ls(line);
        std::string w;
        while (ls >> w) out->push_back(static_cast<int16_t>(static_cast<uint16_t>(strtoul(w.c_str(), nullptr, 16))));
    }
    return false;
}

bool loadGolden(Golden* g, std::string* err) {
    std::ifstream f(THIMSY_EQ_GOLDEN);
    if (!f) {
        *err = std::string("cannot open ") + THIMSY_EQ_GOLDEN;
        return false;
    }
    std::string line;
    GoldenCase* cur = nullptr;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line.compare(0, 5, "rate ") == 0) {
            g->rate = static_cast<unsigned>(strtoul(line.c_str() + 5, nullptr, 10));
        } else if (line.compare(0, 7, "frames ") == 0) {
            g->frames = strtoul(line.c_str() + 7, nullptr, 10);
        } else if (line == "input") {
            if (!readHexBlock(f, &g->in)) break;
        } else if (line.compare(0, 5, "case ") == 0) {
            g->cases.push_back(GoldenCase());
            cur = &g->cases.back();
            cur->name = line.substr(5);
        } else if (line.compare(0, 5, "prop ") == 0 && cur != nullptr) {
            // "prop KEY VALUE": the value is the rest of the line, leading spaces included.
            const size_t sp = line.find(' ', 5);
            if (sp == std::string::npos) continue;
            cur->props[line.substr(5, sp - 5)] = line.substr(sp + 1);
        } else if (line == "output" && cur != nullptr) {
            if (!readHexBlock(f, &cur->out)) break;
        }
    }
    if (g->rate == 0 || g->in.size() != g->frames * 2 || g->cases.empty()) {
        *err = "malformed golden file";
        return false;
    }
    for (const GoldenCase& c : g->cases) {
        if (c.out.size() != g->in.size()) {
            *err = "case " + c.name + ": output length";
            return false;
        }
    }
    return true;
}

// The chain over the input in uneven pieces, as periods come.
std::vector<int16_t> runChunked(EqChain* chain, const std::vector<int16_t>& in) {
    static const size_t kSizes[] = {1, 7, 255, 256, 257, 300, 512, 31, 1000};
    std::vector<int16_t> buf = in;
    size_t frames = buf.size() / 2, done = 0, k = 0;
    while (done < frames) {
        size_t n = kSizes[k++ % (sizeof(kSizes) / sizeof(kSizes[0]))];
        if (n > frames - done) n = frames - done;
        chain->process(buf.data() + 2 * done, n);
        done += n;
    }
    return buf;
}

// Within one step: the model rounds expf and powf through double, the C library rounds them itself.
constexpr int kToleranceLsb = 1;

}  // namespace

// ---- GammaEqDsp.h's property calls ------------------------------------------------------------

TEST(PropertyShim, ReadsTheScopesSnapshotOnly) {
    char v[PROPERTY_VALUE_MAX] = {};
    EXPECT_EQ(property_get("persist.sys.spk.peq.b0", v, "1.0"), 3);   // no scope: unset
    EXPECT_STREQ(v, "1.0");
    const Snapshot s = snapOf({{"persist.sys.spk.peq.b0", "0.75"}});
    {
        PropScope scope(s);
        EXPECT_EQ(property_get("persist.sys.spk.peq.b0", v, "1.0"), 4);
        EXPECT_STREQ(v, "0.75");
        EXPECT_EQ(property_get("persist.sys.spk.peq.b1", v, nullptr), 0);
        EXPECT_STREQ(v, "");
        const Snapshot inner = snapOf({});
        {
            PropScope nested(inner);
            EXPECT_EQ(property_get("persist.sys.spk.peq.b0", v, "x"), 1);
        }
        EXPECT_EQ(property_get("persist.sys.spk.peq.b0", v, "x"), 4);   // the outer scope is back
    }
    EXPECT_EQ(property_get("persist.sys.spk.peq.b0", v, ""), 0);
}

TEST(PropertyShim, AndroidsBoolRules) {
    const Snapshot s = snapOf({{"a", "1"}, {"b", "y"}, {"c", "yes"}, {"d", "on"}, {"e", "true"},
                               {"f", "0"}, {"g", "n"}, {"h", "no"}, {"i", "off"}, {"j", "false"},
                               {"k", "TRUE"}, {"l", "2"}});
    PropScope scope(s);
    for (const char* k : {"a", "b", "c", "d", "e"}) EXPECT_EQ(static_cast<int>(property_get_bool(k, 0)), 1) << k;
    for (const char* k : {"f", "g", "h", "i", "j"}) EXPECT_EQ(static_cast<int>(property_get_bool(k, 1)), 0) << k;
    for (const char* k : {"k", "l", "unset"}) {
        EXPECT_EQ(static_cast<int>(property_get_bool(k, 1)), 1) << k;
        EXPECT_EQ(static_cast<int>(property_get_bool(k, 0)), 0) << k;
    }
}

TEST(PropertyShim, AndroidsInt32Rules) {
    const Snapshot s = snapOf({{"a", "12abc"}, {"b", "0x10"}, {"c", "010"}, {"d", " -7"}, {"e", "x"},
                               {"f", "4294967296"}, {"g", "99999999999999999999999"}});
    PropScope scope(s);
    EXPECT_EQ(property_get_int32("a", 0), 12);
    EXPECT_EQ(property_get_int32("b", 0), 16);
    EXPECT_EQ(property_get_int32("c", 0), 8);
    EXPECT_EQ(property_get_int32("d", 0), -7);
    EXPECT_EQ(property_get_int32("e", 5), 5);
    EXPECT_EQ(property_get_int32("f", 5), 5);   // outside int32_t
    EXPECT_EQ(property_get_int32("g", 5), 5);   // overflow
    EXPECT_EQ(property_get_int32("unset", 9), 9);
}

TEST(PropertyShim, ValuesAreCutAtAndroidsLength) {
    const std::string longValue(120, '7');
    const Snapshot s = snapOf({{"k", longValue}});
    PropScope scope(s);
    char v[PROPERTY_VALUE_MAX] = {};
    EXPECT_EQ(property_get("k", v, nullptr), PROPERTY_VALUE_MAX - 1);
    EXPECT_EQ(strlen(v), static_cast<size_t>(PROPERTY_VALUE_MAX - 1));
}

TEST(Snapshot, CardIndex) {
    const std::string zero = "0", seven = "7", bt = "bluealsa", neg = "-1", sp = " 1";
    EXPECT_EQ(parseCardIndex(&zero), 0);
    EXPECT_EQ(parseCardIndex(&seven), 7);
    EXPECT_EQ(parseCardIndex(&bt), -1);
    EXPECT_EQ(parseCardIndex(&neg), -1);
    EXPECT_EQ(parseCardIndex(&sp), -1);
    EXPECT_EQ(parseCardIndex(nullptr), -1);
}

// ---- The gate -----------------------------------------------------------------------------------

TEST(Gate, AndroidsRule) {
    GateFacts f;
    EXPECT_FALSE(eqOn(f));   // the default: Enable EQ off
    f.enable = true;
    EXPECT_TRUE(eqOn(f));    // on the speaker, nothing plugged in
    f.headphones = true;
    EXPECT_FALSE(eqOn(f));   // Speaker Only: not on headphones
    f.force = true;
    EXPECT_TRUE(eqOn(f));    // force: every output
    f.force = false;
    f.speakerOnly = false;
    EXPECT_TRUE(eqOn(f));    // Speaker Only off: every output
    f.speakerOnly = true;
    f.headphones = false;
    f.speakerRouted = false;
    EXPECT_FALSE(eqOn(f));   // the HDMI card (or A2DP)
    f.enable = false;
    f.force = true;
    f.speakerOnly = false;
    EXPECT_FALSE(eqOn(f));   // nothing runs without Enable EQ
}

TEST(Gate, FactsFromTheSnapshot) {
    // Defaults: off, not forced, Speaker Only on.
    GateFacts f = gateFacts(snapOf({}), false, 1, 1);
    EXPECT_FALSE(f.enable);
    EXPECT_FALSE(f.force);
    EXPECT_TRUE(f.speakerOnly);
    EXPECT_TRUE(f.speakerRouted);
    EXPECT_FALSE(f.headphones);

    const Snapshot s = snapOf({{"persist.sys.gammaeq.enable", "on"}, {"persist.sys.gammaeq.spk_only", "0"},
                               {"persist.sys.gammaeq.force", "yes"}, {"sys.thimsy.audio.headphones", "1"},
                               {"sys.thimsy.audio.card", "0"}});
    f = gateFacts(s, false, 1, 1);
    EXPECT_TRUE(f.enable);
    EXPECT_TRUE(f.force);
    EXPECT_FALSE(f.speakerOnly);
    EXPECT_TRUE(f.headphones);
    EXPECT_TRUE(f.speakerRouted);    // launch mode: the card the stream opened on (1, built-in)
    f = gateFacts(s, true, 1, 1);
    EXPECT_FALSE(f.speakerRouted);   // live: the session moved the stream to card 0 (HDMI)
    EXPECT_FALSE(gateFacts(s, false, 0, 1).speakerRouted);
    // A key that names no card (A2DP later): live streams use the card they opened on.
    EXPECT_TRUE(gateFacts(snapOf({{"sys.thimsy.audio.card", "bluealsa"}}), true, 1, 1).speakerRouted);
    EXPECT_FALSE(gateFacts(snapOf({{"sys.thimsy.audio.headphones", "0"}}), false, 1, 1).headphones);
}

TEST(Gate, StreamCard) {
    EXPECT_EQ(streamCard(false, 0, 1), 1);
    EXPECT_EQ(streamCard(true, 0, 1), 0);
    EXPECT_EQ(streamCard(true, -1, 1), 1);
}

// ---- The chain against the golden vectors -------------------------------------------------------

TEST(Chain, MatchesTheGoldenVectors) {
    Golden g;
    std::string err;
    ASSERT_TRUE(loadGolden(&g, &err)) << err;
    EXPECT_EQ(g.rate, 48000u);
    EXPECT_GE(g.cases.size(), 9u);
    for (const GoldenCase& c : g.cases) {
        EqChain chain;
        chain.load(snapOf(c.props), g.rate);
        EXPECT_TRUE(chain.active()) << c.name;
        const std::vector<int16_t> out = runChunked(&chain, g.in);
        int worst = 0;
        size_t off = 0;
        for (size_t i = 0; i < out.size(); i++) {
            const int d = abs(static_cast<int>(out[i]) - static_cast<int>(c.out[i]));
            if (d > 0) off++;
            if (d > worst) worst = d;
        }
        EXPECT_LE(worst, kToleranceLsb) << c.name << ": " << off << " samples differ, by up to " << worst;
        // Almost every sample is exact: a stage out of order or a wrong key would move most of them.
        EXPECT_LE(off, out.size() / 100) << c.name;
    }
}

TEST(Chain, PiecesDoNotChangeTheResult) {
    Golden g;
    std::string err;
    ASSERT_TRUE(loadGolden(&g, &err)) << err;
    for (const GoldenCase& c : g.cases) {
        EqChain whole, pieces;
        whole.load(snapOf(c.props), g.rate);
        pieces.load(snapOf(c.props), g.rate);
        std::vector<int16_t> a = g.in;
        whole.process(a.data(), a.size() / 2);
        EXPECT_TRUE(a == runChunked(&pieces, g.in)) << c.name;
    }
}

TEST(Chain, ReloadingTheSameKeysKeepsTheFilters) {
    // Android reloads every stage once a second without clearing its state; a reload here (any key
    // change) must not put a step into the sound either.
    Golden g;
    std::string err;
    ASSERT_TRUE(loadGolden(&g, &err)) << err;
    const GoldenCase& c = g.cases.front();
    EqChain once, twice;
    once.load(snapOf(c.props), g.rate);
    twice.load(snapOf(c.props), g.rate);
    std::vector<int16_t> a = g.in, b = g.in;
    const size_t half = g.frames / 2;
    once.process(a.data(), g.frames);
    twice.process(b.data(), half);
    twice.load(snapOf(c.props), g.rate);
    twice.process(b.data() + 2 * half, g.frames - half);
    EXPECT_TRUE(a == b);
}

// Sets LC_NUMERIC to an installed locale with a decimal comma, and puts "C" back at the end.
struct CommaLocale {
    CommaLocale() {
        for (const char* n : {"de_DE.UTF-8", "fr_FR.UTF-8", "es_ES.UTF-8", "it_IT.UTF-8"}) {
            if (setlocale(LC_NUMERIC, n) != nullptr && strcmp(localeconv()->decimal_point, ",") == 0) {
                name = n;
                return;
            }
        }
        setlocale(LC_NUMERIC, "C");
    }
    ~CommaLocale() { setlocale(LC_NUMERIC, "C"); }
    const char* name = nullptr;
};

TEST(Chain, AGameWithADecimalCommaHearsTheSameSound) {
    // The menu writes a point in every language; a game that has taken German would read 0.80 as 0.
    const std::vector<std::map<std::string, std::string>> settings = {
        {{"persist.sys.spk.peq", "1"}, {"persist.sys.spk.peq.b0", "0.80"}},
        {{"persist.sys.spk.lbp", "1"}, {"persist.sys.spk.lbp.thr", "0.60"}},
        {{"persist.sys.spk.mp", "1"}, {"persist.sys.spk.mp.thr", "0.50"}},
        {{"persist.sys.spk.wide", "1"}, {"persist.sys.spk.wide.mix", "0.35"}, {"persist.sys.spk.wide.pre", "0.90"}},
        {{"persist.sys.spk.cryst", "1"}, {"persist.sys.spk.cryst.amount", "2.5"}, {"persist.sys.spk.cryst.mix", "0.95"}},
    };
    Golden g;
    std::string err;
    ASSERT_TRUE(loadGolden(&g, &err)) << err;
    std::vector<std::vector<int16_t>> want;
    for (const auto& kv : settings) {
        EqChain chain;
        chain.load(snapOf(kv), 48000);
        want.push_back(runChunked(&chain, g.in));
    }
    const CommaLocale comma;
    if (comma.name == nullptr) {
        // scripts/ci_host_libraries.sh makes German for GitHub's runners: there the case must run.
        const char* ci = getenv("GITHUB_ACTIONS");
        ASSERT_TRUE(ci == nullptr || strcmp(ci, "true") != 0) << "no locale with a decimal comma on a CI runner";
        GTEST_SKIP() << "no locale with a decimal comma is installed";
    }
    ASSERT_EQ(atof("0.80"), 0.0) << comma.name;   // what the stages' loaders would read
    for (size_t i = 0; i < settings.size(); i++) {
        EqChain chain;
        chain.load(snapOf(settings[i]), 48000);
        EXPECT_TRUE(want[i] == runChunked(&chain, g.in)) << comma.name << ", " << settings[i].begin()->first;
    }
    EXPECT_EQ(atof("0.80"), 0.0) << "the game's own locale was changed";
}

TEST(Chain, NothingOnIsInactive) {
    EqChain chain;
    chain.load(snapOf({}), 48000);
    EXPECT_FALSE(chain.active());
    chain.load(snapOf({{"persist.sys.gammaeq.preamp_db", "0"}, {"persist.sys.spk.peq", "0"}}), 48000);
    EXPECT_FALSE(chain.active());
    chain.load(snapOf({{"persist.sys.spk.wide", "1"}}), 48000);
    EXPECT_TRUE(chain.active());
    chain.load(snapOf({{"persist.sys.gammaeq.postgain_db", "-1"}}), 48000);
    EXPECT_TRUE(chain.active());
}

TEST(Chain, ClampsAtFullScale) {
    EqChain chain;
    chain.load(snapOf({{"persist.sys.gammaeq.preamp_db", "6"}}), 48000);
    std::vector<int16_t> x = {30000, -30000, 100, -100};
    chain.process(x.data(), 2);
    EXPECT_EQ(x[0], 32767);
    EXPECT_EQ(x[1], -32768);
    EXPECT_EQ(x[2], 200);   // 6 dB is 1.9953: 199.53 rounds to 200
    EXPECT_EQ(x[3], -200);
}

TEST(Chain, ParametricBand0AtZeroIsSilent) {
    // The menu's PEQ1 Band 0 goes down to 0, and its help text says there may be no sound. At 1 the
    // sound is the input again.
    std::map<std::string, std::string> kv = {{"persist.sys.spk.peq", "1"}, {"persist.sys.spk.peq.b0", "0"}};
    const std::vector<int16_t> in = {12000, -9000, -32768, 32767, 1, -1, 250, 31000};
    const std::vector<int16_t> silence(in.size(), 0);
    EqChain chain;
    chain.load(snapOf(kv), 48000);
    std::vector<int16_t> x = in;
    chain.process(x.data(), x.size() / 2);
    EXPECT_TRUE(x == silence);
    kv["persist.sys.spk.peq.b0"] = "1";
    chain.load(snapOf(kv), 48000);
    x = in;
    chain.process(x.data(), x.size() / 2);
    EXPECT_TRUE(x == in);
}

TEST(Chain, AParametricBandChangedWhileSoundPlaysLeavesTheFilterAfterOneFrame) {
    // Band 1 at 0.5 holds half of the last frame for the next one. Set back to 0, that half is still
    // heard once (the state is kept, so there is no gap), and then the sound is the input.
    std::map<std::string, std::string> kv = {{"persist.sys.spk.peq", "1"}, {"persist.sys.spk.peq.b1", "0.5"}};
    const std::vector<int16_t> in = {12000, -9000, -32768, 32767, 1, -1, 250, 31000};
    EqChain chain;
    chain.load(snapOf(kv), 48000);
    std::vector<int16_t> x = in;
    chain.process(x.data(), x.size() / 2);
    kv["persist.sys.spk.peq.b1"] = "0";
    chain.load(snapOf(kv), 48000);
    x = in;
    chain.process(x.data(), x.size() / 2);
    std::vector<int16_t> want = in;
    want[0] = 12125;   // 12000 + 250 / 2
    want[1] = 6500;    // -9000 + 31000 / 2
    EXPECT_TRUE(x == want);
}

// The loudest sample of x.
static int peakOf(const std::vector<int16_t>& x) {
    int peak = 0;
    for (const int16_t v : x) peak = std::max(peak, abs(static_cast<int>(v)));
    return peak;
}

TEST(Chain, AThresholdAtZeroLeavesAlmostNoSound) {
    // Bass Threshold and Mid Threshold go down to 0, and their help texts say there may be almost no
    // sound: only a low-pass at about 40 Hz is left. The Mid Protector does it to what both channels
    // share and leaves the rest alone. Raised again, the sound is the input again.
    std::vector<int16_t> same, opposite;   // a 1 kHz square wave, alike in both channels, and not
    for (int i = 0; i < 960; i++) {
        const int16_t v = i % 48 < 24 ? 10000 : -10000;
        same.push_back(v);
        same.push_back(v);
        opposite.push_back(v);
        opposite.push_back(static_cast<int16_t>(-v));
    }
    for (const char* stage : {"persist.sys.spk.lbp", "persist.sys.spk.mp"}) {
        const std::string thr = std::string(stage) + ".thr";
        EqChain chain, other;
        chain.load(snapOf({{stage, "1"}, {thr, "0"}}), 48000);
        std::vector<int16_t> x = same;
        chain.process(x.data(), x.size() / 2);
        EXPECT_LT(peakOf(x), 2000) << stage;
        chain.load(snapOf({{stage, "1"}, {thr, "0.85"}}), 48000);
        x = same;
        chain.process(x.data(), x.size() / 2);
        EXPECT_TRUE(x == same) << stage;

        other.load(snapOf({{stage, "1"}, {thr, "0"}}), 48000);
        x = opposite;
        other.process(x.data(), x.size() / 2);
        if (thr == "persist.sys.spk.mp.thr") {
            EXPECT_TRUE(x == opposite);
        } else {
            EXPECT_LT(peakOf(x), 2000);
        }
    }
}

// ---- The store watch ----------------------------------------------------------------------------

namespace {

bool waitGeneration(const EqWatch& w, uint32_t old) {
    for (int i = 0; i < 300 && w.generation() == old; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return w.generation() != old;
}

}  // namespace

TEST(Watch, FollowsOtherProcessesWrites) {
    TempDir dir;
    ASSERT_FALSE(dir.path.empty());
    thimsy::ConfigStore::Roots roots;
    roots.persistFile = dir.path + "/config/thimsy/persist.props";
    roots.runDir = dir.path + "/run/props";
    // Nano's and the session's store, in this test another object on the same files.
    std::unique_ptr<thimsy::ConfigStore> writer = thimsy::ConfigStore::open(roots);
    ASSERT_TRUE(writer != nullptr);
    ASSERT_TRUE(writer->set("persist.sys.gammaeq.enable", "1"));
    ASSERT_TRUE(writer->set("sys.thimsy.audio.card", "1"));

    std::unique_ptr<thimsy::FakeWatcher> fake(new thimsy::FakeWatcher());
    thimsy::FakeWatcher* w = fake.get();
    EqWatch::Options o;
    o.roots = roots;
    o.watcher = std::move(fake);
    EqWatch watch(std::move(o));
    ASSERT_TRUE(watch.storeOpen());
    EXPECT_TRUE(watch.watching());

    uint32_t g0 = 0;
    std::shared_ptr<const Snapshot> s = watch.latest(&g0);
    ASSERT_TRUE(s != nullptr);
    ASSERT_TRUE(s->find("persist.sys.gammaeq.enable") != nullptr);
    EXPECT_EQ(*s->find("persist.sys.gammaeq.enable"), "1");
    EXPECT_EQ(s->routeCard, 1);
    EXPECT_EQ(watch.generation(), g0);

    // A persist key: the persist file changes, the watcher says so, a new snapshot comes.
    ASSERT_TRUE(writer->set("persist.sys.spk.peq.b0", "1.25"));
    w->push(thimsy::Watcher::Event{dir.path + "/config/thimsy", "persist.props", thimsy::Watcher::kWritten});
    ASSERT_TRUE(waitGeneration(watch, g0));
    uint32_t g1 = 0;
    std::shared_ptr<const Snapshot> s1;
    ASSERT_TRUE(watch.tryLatest(&s1, &g1));
    ASSERT_TRUE(s1->find("persist.sys.spk.peq.b0") != nullptr);
    EXPECT_EQ(*s1->find("persist.sys.spk.peq.b0"), "1.25");
    EXPECT_NE(g1, g0);
    // The old snapshot is unchanged: the audio thread may still be loading from it.
    EXPECT_TRUE(s->find("persist.sys.spk.peq.b0") == nullptr);

    // A run key: the session's jack.
    ASSERT_TRUE(writer->set("sys.thimsy.audio.headphones", "1"));
    w->push(thimsy::Watcher::Event{roots.runDir, "sys.thimsy.audio.headphones", thimsy::Watcher::kWritten});
    ASSERT_TRUE(waitGeneration(watch, g1));
    std::shared_ptr<const Snapshot> s2 = watch.latest();
    ASSERT_TRUE(s2->find("sys.thimsy.audio.headphones") != nullptr);
    EXPECT_EQ(*s2->find("sys.thimsy.audio.headphones"), "1");

    // A removed key leaves the snapshot.
    const uint32_t g2 = watch.generation();
    ASSERT_TRUE(writer->set("persist.sys.spk.peq.b0", ""));
    w->push(thimsy::Watcher::Event{dir.path + "/config/thimsy", "persist.props", thimsy::Watcher::kWritten});
    ASSERT_TRUE(waitGeneration(watch, g2));
    EXPECT_TRUE(watch.latest()->find("persist.sys.spk.peq.b0") == nullptr);

    // A key the EQ does not read makes no new snapshot.
    const uint32_t g3 = watch.generation();
    ASSERT_TRUE(writer->set("sys.thimsy.hud.volume", "40"));
    w->push(thimsy::Watcher::Event{roots.runDir, "sys.thimsy.hud.volume", thimsy::Watcher::kWritten});
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(watch.generation(), g3);
}

TEST(Watch, NoStoreMeansAnEmptySnapshot) {
    EqWatch::Options o;   // empty roots: the store cannot open
    EqWatch watch(std::move(o));
    EXPECT_FALSE(watch.storeOpen());
    EXPECT_FALSE(watch.watching());
    std::shared_ptr<const Snapshot> s = watch.latest();
    ASSERT_TRUE(s != nullptr);
    EXPECT_TRUE(s->values.empty());
    EXPECT_FALSE(eqOn(gateFacts(*s, false, 0, 0)));
}
