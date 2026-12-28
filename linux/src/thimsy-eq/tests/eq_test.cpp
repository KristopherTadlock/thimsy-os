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
// golden vectors (tests/gen_golden.py's independent working of the same chain), what each setting does
// to a tone, and the store watch with a fake watcher.

#include <dirent.h>
#include <locale.h>
#include <math.h>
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
#include "GammaEqDsp.h"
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
    size_t at = 0;                             // not 0: from this frame on, `then` are the settings
    std::map<std::string, std::string> then;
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
        } else if (line.compare(0, 3, "at ") == 0 && cur != nullptr) {
            cur->at = strtoul(line.c_str() + 3, nullptr, 10);
        } else if ((line.compare(0, 5, "prop ") == 0 || line.compare(0, 5, "then ") == 0) && cur != nullptr) {
            // "prop KEY VALUE": the value is the rest of the line, leading spaces included.
            const size_t sp = line.find(' ', 5);
            if (sp == std::string::npos) continue;
            (line[0] == 'p' ? cur->props : cur->then)[line.substr(5, sp - 5)] = line.substr(sp + 1);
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

// Frames `from` to `to` of buf through the chain, in uneven pieces, as periods come.
void runPieces(EqChain* chain, std::vector<int16_t>* buf, size_t from, size_t to) {
    static const size_t kSizes[] = {1, 7, 255, 256, 257, 300, 512, 31, 1000};
    size_t k = 0;
    while (from < to) {
        const size_t n = std::min(kSizes[k++ % (sizeof(kSizes) / sizeof(kSizes[0]))], to - from);
        chain->process(buf->data() + 2 * from, n);
        from += n;
    }
}

std::vector<int16_t> runChunked(EqChain* chain, const std::vector<int16_t>& in) {
    std::vector<int16_t> buf = in;
    runPieces(chain, &buf, 0, buf.size() / 2);
    return buf;
}

// A golden case over the input: whole, or in pieces.
std::vector<int16_t> runCase(const GoldenCase& c, const Golden& g, bool pieces) {
    EqChain chain;
    const Snapshot first = snapOf(c.props), then = snapOf(c.then);
    chain.start(&first, g.rate);
    EXPECT_TRUE(chain.busy()) << c.name;
    std::vector<int16_t> buf = g.in;
    const auto run = [&](size_t from, size_t to) {
        if (pieces)
            runPieces(&chain, &buf, from, to);
        else
            chain.process(buf.data() + 2 * from, to - from);
    };
    run(0, c.at);
    if (c.at > 0) chain.set(&then);
    run(c.at, g.frames);
    return buf;
}

// Within one step: the model rounds expf, powf and the like through double, the C library itself.
constexpr int kToleranceLsb = 1;

}  // namespace

// ---- GammaEqDsp.h's property calls ------------------------------------------------------------

TEST(PropertyShim, ReadsTheScopesSnapshotOnly) {
    char v[PROPERTY_VALUE_MAX] = {};
    EXPECT_EQ(property_get("persist.sys.spk.eq.bass", v, "1.0"), 3);   // no scope: unset
    EXPECT_STREQ(v, "1.0");
    const Snapshot s = snapOf({{"persist.sys.spk.eq.bass", "0.75"}});
    {
        PropScope scope(s);
        EXPECT_EQ(property_get("persist.sys.spk.eq.bass", v, "1.0"), 4);
        EXPECT_STREQ(v, "0.75");
        EXPECT_EQ(property_get("persist.sys.spk.eq.mid", v, nullptr), 0);
        EXPECT_STREQ(v, "");
        const Snapshot inner = snapOf({});
        {
            PropScope nested(inner);
            EXPECT_EQ(property_get("persist.sys.spk.eq.bass", v, "x"), 1);
        }
        EXPECT_EQ(property_get("persist.sys.spk.eq.bass", v, "x"), 4);   // the outer scope is back
    }
    EXPECT_EQ(property_get("persist.sys.spk.eq.bass", v, ""), 0);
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
        const std::vector<int16_t> out = runCase(c, g, true);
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
    for (const GoldenCase& c : g.cases) EXPECT_TRUE(runCase(c, g, false) == runCase(c, g, true)) << c.name;
}

TEST(Chain, TheSameSettingsAgainChangeNothing) {
    // A write of any EQ key (the menu's counter too) brings a new snapshot: no fade, no step in the sound.
    Golden g;
    std::string err;
    ASSERT_TRUE(loadGolden(&g, &err)) << err;
    const Snapshot settings = snapOf(g.cases.front().props);
    std::map<std::string, std::string> counted = g.cases.front().props;
    counted["persist.sys.spk.peq.seq"] = "7";
    const Snapshot again = snapOf(counted);
    EqChain once, twice;
    once.start(&settings, g.rate);
    twice.start(&settings, g.rate);
    std::vector<int16_t> a = g.in, b = g.in;
    const size_t half = g.frames / 2;
    once.process(a.data(), g.frames);
    twice.process(b.data(), half);
    twice.set(&again);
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
        {{"persist.sys.gammaeq.postgain_db", "0.80"}},
        {{"persist.sys.spk.lbp", "1"}, {"persist.sys.spk.lbp.thr", "0.15"}},
        {{"persist.sys.spk.mp", "1"}, {"persist.sys.spk.mp.thr", "0.25"}},
        {{"persist.sys.spk.wide", "1"}, {"persist.sys.spk.wide.mix", "0.35"}, {"persist.sys.spk.wide.pre", "0.90"}},
        {{"persist.sys.spk.cryst", "1"}, {"persist.sys.spk.cryst.amount", "2.5"}, {"persist.sys.spk.cryst.mix", "0.95"}},
    };
    Golden g;
    std::string err;
    ASSERT_TRUE(loadGolden(&g, &err)) << err;
    std::vector<std::vector<int16_t>> want;
    for (const auto& kv : settings) {
        const Snapshot settingsOf = snapOf(kv);
        EqChain chain;
        chain.start(&settingsOf, 48000);
        want.push_back(runChunked(&chain, g.in));
    }
    const CommaLocale comma;
    if (comma.name == nullptr) {
        // scripts/ci_host_libraries.sh makes German for GitHub's runners: there the case must run.
        const char* ci = getenv("GITHUB_ACTIONS");
        ASSERT_TRUE(ci == nullptr || strcmp(ci, "true") != 0) << "no locale with a decimal comma on a CI runner";
        GTEST_SKIP() << "no locale with a decimal comma is installed";
    }
    ASSERT_EQ(atof("0.80"), 0.0) << comma.name;   // what loadParams() would read
    for (size_t i = 0; i < settings.size(); i++) {
        const Snapshot settingsOf = snapOf(settings[i]);
        EqChain chain;
        chain.start(&settingsOf, 48000);
        EXPECT_TRUE(want[i] == runChunked(&chain, g.in)) << comma.name << ", " << settings[i].begin()->first;
    }
    EXPECT_EQ(atof("0.80"), 0.0) << "the game's own locale was changed";
}

// ---- What the settings do -----------------------------------------------------------------------

namespace {

using Settings = std::map<std::string, std::string>;

const char* const kBandKeys[gammaeq::kBands] = {"persist.sys.spk.eq.bass", "persist.sys.spk.eq.low_mid",
                                                "persist.sys.spk.eq.mid", "persist.sys.spk.eq.high_mid",
                                                "persist.sys.spk.eq.treble"};

gammaeq::Params paramsOf(const Settings& kv) {
    const Snapshot s = snapOf(kv);
    const PropScope scope(s);
    return gammaeq::loadParams();
}

// A tone, the same in both channels or opposite in them.
std::vector<float> tone(double hz, double amp, size_t frames, unsigned rate = 48000, bool opposite = false) {
    std::vector<float> x(2 * frames);
    for (size_t i = 0; i < frames; i++) {
        const float v = static_cast<float>(amp * sin(2.0 * M_PI * hz * static_cast<double>(i) / rate));
        x[2 * i] = v;
        x[2 * i + 1] = opposite ? -v : v;
    }
    return x;
}

std::vector<float> sumOf(std::vector<float> a, const std::vector<float>& b) {
    for (size_t i = 0; i < a.size(); i++) a[i] += b[i];
    return a;
}

std::vector<float> played(const Settings& kv, std::vector<float> x, unsigned rate = 48000) {
    gammaeq::Chain chain;
    chain.start(paramsOf(kv), rate);
    chain.process(x.data(), x.size() / 2);
    return x;
}

// How loud hz is in the left channel's second half: 1 for a full-scale tone.
double levelOf(const std::vector<float>& x, double hz, unsigned rate = 48000) {
    const size_t frames = x.size() / 2, from = frames / 2;
    double s = 0.0, c = 0.0;
    for (size_t i = from; i < frames; i++) {
        const double w = 2.0 * M_PI * hz * static_cast<double>(i) / rate;
        s += x[2 * i] * sin(w);
        c += x[2 * i] * cos(w);
    }
    return 2.0 * sqrt(s * s + c * c) / static_cast<double>(frames - from);
}

double decibels(double ratio) { return 20.0 * log10(ratio); }

// The largest step from one sample to the next in the left channel, from a frame on.
float largestStep(const std::vector<float>& x, size_t from = 0) {
    float step = 0.f;
    for (size_t i = from + 1; i < x.size() / 2; i++) step = std::max(step, fabsf(x[2 * i] - x[2 * i - 2]));
    return step;
}

float peakOf(const std::vector<float>& x) {
    float peak = 0.f;
    for (const float v : x) peak = std::max(peak, fabsf(v));
    return peak;
}

}  // namespace

TEST(Sound, NothingSetLeavesTheSamplesAlone) {
    // Enable EQ on, nothing else: the plugin's plain copy, and the samples as they were.
    const std::vector<float> in = tone(440.0, 0.9, 1000);
    for (const Settings& kv : std::vector<Settings>{
                 {}, {{"persist.sys.gammaeq.preamp_db", "0"}, {"persist.sys.spk.eq.bass", "0"}, {"persist.sys.spk.lbp", "0"}}}) {
        gammaeq::Chain chain;
        chain.start(paramsOf(kv), 48000);
        EXPECT_FALSE(chain.busy());
        EXPECT_TRUE(played(kv, in) == in);
    }
    for (const char* key : {"persist.sys.spk.wide", "persist.sys.spk.eq.mid", "persist.sys.gammaeq.postgain_db"}) {
        gammaeq::Chain chain;
        chain.start(paramsOf({{key, "1"}}), 48000);
        EXPECT_TRUE(chain.busy()) << key;
    }
}

TEST(Sound, EachBandMovesItsOwnPitchAndLeavesFarOnesAlone) {
    // The shelves give half their value at the frequency they are named for, and all of it beyond.
    const struct {
        double centre, atCentre, whole, far;
    } bands[gammaeq::kBands] = {
            {180, 0.5, 40, 5000}, {500, 1.0, 500, 10000}, {1200, 1.0, 1200, 60}, {3000, 1.0, 3000, 100}, {7000, 0.5, 16000, 200},
    };
    for (const unsigned rate : {44100u, 48000u}) {
        for (int i = 0; i < gammaeq::kBands; i++) {
            for (const int db : {12, -12}) {
                const Settings kv = {{kBandKeys[i], std::to_string(db)}};
                const double headroom = gammaeq::headroomDb(paramsOf(kv), rate);
                const auto change = [&](double hz) {
                    const size_t frames = rate * 2 / 5;   // whole waves of every pitch used here
                    return decibels(levelOf(played(kv, tone(hz, 0.1, frames, rate), rate), hz, rate) / 0.1) + headroom;
                };
                EXPECT_NEAR(change(bands[i].centre), db * bands[i].atCentre, 0.2) << kBandKeys[i] << " " << rate;
                EXPECT_NEAR(change(bands[i].whole), db, 0.3) << kBandKeys[i] << " " << rate;
                EXPECT_NEAR(change(bands[i].far), 0.0, 0.2) << kBandKeys[i] << " " << rate;
            }
        }
    }
    // Treble lies above what an 8 kHz stream holds.
    gammaeq::Chain slow;
    slow.start(paramsOf({{kBandKeys[4], "12"}}), 8000);
    EXPECT_FALSE(slow.busy());
}

TEST(Sound, ARaisedBandLowersTheInputAndACutDoesNot) {
    EXPECT_NEAR(gammaeq::headroomDb(paramsOf({{kBandKeys[0], "12"}}), 48000.0), 5.1, 0.1);
    EXPECT_NEAR(gammaeq::headroomDb(paramsOf({{kBandKeys[4], "12"}}), 48000.0), 3.5, 0.1);
    EXPECT_EQ(gammaeq::headroomDb(paramsOf({{kBandKeys[1], "-6"}}), 48000.0), 0.0);
    EXPECT_EQ(gammaeq::headroomDb(paramsOf({}), 48000.0), 0.0);
}

TEST(Sound, NothingPassesFullScale) {
    // A full-scale square wave with every band and gain at its highest, the limiter's hardest work.
    std::vector<float> square(2 * 9600);
    for (size_t i = 0; i < square.size() / 2; i++) square[2 * i] = square[2 * i + 1] = i % 480 < 240 ? 1.f : -1.f;
    Settings kv = {{"persist.sys.gammaeq.preamp_db", "6"}, {"persist.sys.gammaeq.postgain_db", "12"}};
    for (const char* key : kBandKeys) kv[key] = "12";
    const std::vector<float> loud = played(kv, square);
    EXPECT_LE(peakOf(loud), 1.0001f);
    EXPECT_GT(peakOf(loud), 0.99f);
}

TEST(Sound, ASliderMovedWhileSoundPlaysDoesNotClick) {
    for (const size_t at : {4800u, 4860u, 4920u, 5040u}) {
        gammaeq::Chain chain;
        chain.start(paramsOf({}), 48000);
        std::vector<float> x = tone(100.0, 0.3, 9600);
        chain.process(x.data(), at);
        chain.set(paramsOf({{kBandKeys[0], "12"}}));
        chain.process(x.data() + 2 * at, 9600 - at);
        const float after = largestStep(x, 7200);   // the raised tone's own
        EXPECT_GT(after, 0.007f);
        EXPECT_LE(largestStep(x), after * 1.05f) << at;
    }
}

TEST(Sound, TheEqSwitchedOffUnderALoudSoundDoesNotJump) {
    // The last limiter holds the tone down at that moment; the plain input comes back within the fade.
    const std::vector<float> in = tone(100.0, 0.9, 9600);
    const Settings kv = {{kBandKeys[0], "12"}, {"persist.sys.gammaeq.preamp_db", "6"}};
    for (const size_t at : {4800u, 4920u, 5100u}) {
        gammaeq::Chain chain;
        chain.start(paramsOf(kv), 48000);
        std::vector<float> x = in;
        chain.process(x.data(), at);
        chain.bypass();
        EXPECT_TRUE(chain.busy());
        chain.process(x.data() + 2 * at, 9600 - at);
        EXPECT_FALSE(chain.busy());
        EXPECT_LT(largestStep(x, at - 200), 0.016f) << at;   // the tone's own step is 0.0118
        const size_t done = at + chain.fadeFrames();
        EXPECT_TRUE(std::equal(x.begin() + static_cast<long>(2 * done), x.end(), in.begin() + static_cast<long>(2 * done)));
    }
}

TEST(Sound, ChangesDuringAFadeEndAtTheNewest) {
    const Settings last = {{kBandKeys[2], "-9"}};
    gammaeq::Chain chain;
    chain.start(paramsOf({}), 48000);
    std::vector<float> x = tone(1200.0, 0.3, 9600);
    chain.set(paramsOf({{kBandKeys[2], "12"}}));
    chain.process(x.data(), 300);
    chain.set(paramsOf({{kBandKeys[2], "3"}}));
    chain.set(paramsOf(last));
    chain.process(x.data() + 600, 9300);
    EXPECT_NEAR(decibels(levelOf(x, 1200.0) / 0.3), -9.0, 0.1);
}

TEST(Sound, BassLimiterHoldsTheBassAndNothingElse) {
    const Settings on = {{"persist.sys.spk.lbp", "1"}, {"persist.sys.spk.lbp.thr", "0.30"}};
    const std::vector<float> x = played(on, sumOf(tone(80.0, 0.9, 36000), tone(2000.0, 0.09, 36000)));
    EXPECT_NEAR(levelOf(x, 80.0), 0.34, 0.03);
    EXPECT_NEAR(levelOf(x, 2000.0), 0.09, 0.002);
    // The slowest attack is slower, not weaker.
    Settings slow = on;
    slow["persist.sys.spk.lbp.atk"] = "50";
    EXPECT_NEAR(levelOf(played(slow, tone(80.0, 0.9, 36000)), 80.0), 0.34, 0.03);
    // Bass Frequency says what counts as bass.
    Settings at = on;
    at["persist.sys.spk.lbp.fc"] = "40";
    EXPECT_NEAR(levelOf(played(at, tone(200.0, 0.9, 36000)), 200.0), 0.9, 0.001);
    at["persist.sys.spk.lbp.fc"] = "400";
    EXPECT_NEAR(levelOf(played(at, tone(200.0, 0.9, 36000)), 200.0), 0.37, 0.03);
}

TEST(Sound, MidProtectorHoldsWhatLiesBetweenItsCorners) {
    const Settings on = {{"persist.sys.spk.mp", "1"}, {"persist.sys.spk.mp.thr", "0.30"}};
    EXPECT_NEAR(levelOf(played(on, tone(1000.0, 0.9, 24000)), 1000.0), 0.30, 0.02);
    EXPECT_NEAR(levelOf(played(on, tone(60.0, 0.9, 24000)), 60.0), 0.9, 0.01);
    // Close corners still pass their own middle whole.
    Settings narrow = on;
    narrow["persist.sys.spk.mp.hpf"] = "1000";
    narrow["persist.sys.spk.mp.lpf"] = "2000";
    EXPECT_NEAR(levelOf(played(narrow, tone(1500.0, 0.9, 24000)), 1500.0), 0.33, 0.03);
    EXPECT_NEAR(levelOf(played(narrow, tone(300.0, 0.9, 24000)), 300.0), 0.9, 0.01);
    // Opposite in the two channels: held as well.
    EXPECT_NEAR(levelOf(played(on, tone(1000.0, 0.9, 24000, 48000, true)), 1000.0), 0.30, 0.02);
}

TEST(Sound, ALimiterHoldsASoundInOneSpeakerAndKeepsTheOtherSilent) {
    const struct {
        const char* on;
        const char* thr;
        double hz;
    } limiters[] = {{"persist.sys.spk.lbp", "persist.sys.spk.lbp.thr", 80.0},
                    {"persist.sys.spk.mp", "persist.sys.spk.mp.thr", 1000.0}};
    for (const auto& l : limiters) {
        std::vector<float> x = tone(l.hz, 0.9, 24000);
        for (size_t i = 0; i < x.size(); i += 2) x[i + 1] = 0.f;
        x = played({{l.on, "1"}, {l.thr, "0.30"}}, x);
        EXPECT_NEAR(levelOf(x, l.hz), 0.32, 0.04) << l.on;
        for (size_t i = 0; i < x.size(); i += 2) ASSERT_EQ(x[i + 1], 0.f) << l.on;
    }
}

TEST(Sound, ALimitersFrequencyMovedWhileItHoldsDoesNotLetGo) {
    // With the slowest attack a level measured afresh came through at almost 0.9 for some 50 ms.
    const struct {
        double hz;
        Settings before;
        const char* slider;
        const char* moved;
    } cases[] = {
            {60.0,
             {{"persist.sys.spk.lbp", "1"}, {"persist.sys.spk.lbp.thr", "0.30"}, {"persist.sys.spk.lbp.atk", "50"},
              {"persist.sys.spk.lbp.fc", "200"}},
             "persist.sys.spk.lbp.fc", "205"},
            {1000.0,
             {{"persist.sys.spk.mp", "1"}, {"persist.sys.spk.mp.thr", "0.30"}, {"persist.sys.spk.mp.atk", "50"},
              {"persist.sys.spk.mp.hpf", "200"}},
             "persist.sys.spk.mp.hpf", "210"},
    };
    for (const auto& c : cases) {
        Settings after = c.before;
        after[c.slider] = c.moved;
        gammaeq::Chain chain;
        chain.start(paramsOf(c.before), 48000);
        std::vector<float> x = tone(c.hz, 0.9, 48000);
        chain.process(x.data(), 36000);
        chain.set(paramsOf(after));
        chain.process(x.data() + 2 * 36000, 12000);
        EXPECT_LT(peakOf(std::vector<float>(x.begin() + 2 * 36000, x.end())), 0.35f) << c.slider;
    }
}

TEST(Sound, LimitersWithNothingToHoldLeaveTheSamples) {
    const std::vector<float> in = sumOf(tone(80.0, 0.3, 4800), tone(1000.0, 0.4, 4800));
    EXPECT_TRUE(played({{"persist.sys.spk.lbp", "1"}, {"persist.sys.spk.mp", "1"}}, in) == in);
}

TEST(Sound, OldSettingsWithNoRowAreNotHeard) {
    // The two Parametric EQs, Cryst Limit and Widener Centre of older builds, still in the store.
    const Settings old = {
            {"persist.sys.spk.peq", "1"},           {"persist.sys.spk.peq.b0", "0"},
            {"persist.sys.spk.peq.b1", "4"},        {"persist.sys.spk.peq.b2", "2"},
            {"persist.sys.spk.peq.a1", "0.5"},      {"persist.sys.spk.peq.pregain", "3"},
            {"persist.sys.spk.peq.limit", "0.1"},   {"persist.sys.spk.peq.keepheadroom", "0"},
            {"persist.sys.spk.peq2", "1"},          {"persist.sys.spk.peq2.b0", "0.5"},
            {"persist.sys.spk.cryst.limit", "0.3"}, {"persist.sys.spk.wide.fc", "500"},
    };
    EXPECT_TRUE(gammaeq::sameParams(paramsOf(old), paramsOf({})));
    const std::vector<float> in = tone(300.0, 0.9, 1000);
    EXPECT_TRUE(played(old, in) == in);
}

TEST(Sound, ValuesNoSliderHasCountAsTheNearestOne) {
    // The GammaEQ app, older builds' wider sliders, a hand-edited file.
    EXPECT_EQ(paramsOf({{"persist.sys.spk.lbp.thr", "0"}}).bassThr, 0.05f);
    EXPECT_EQ(paramsOf({{"persist.sys.spk.lbp.thr", "2.5"}}).bassThr, 1.f);
    EXPECT_EQ(paramsOf({{"persist.sys.spk.lbp.fc", "20"}}).bassHz, 40.f);
    EXPECT_EQ(paramsOf({{kBandKeys[0], "1e9"}}).band[0], 12.f);
    EXPECT_EQ(paramsOf({{kBandKeys[0], "-inf"}}).band[0], -12.f);
    EXPECT_EQ(paramsOf({{kBandKeys[0], "nan"}}).band[0], 0.f);
    EXPECT_EQ(paramsOf({{"persist.sys.spk.mp.thr", "nan"}}).midThr, 0.60f);
}

TEST(Sound, ASampleThatIsNoNumberDoesNotSilenceTheRest) {
    // An app on Android may send one.
    gammaeq::Chain chain;
    chain.start(paramsOf({{kBandKeys[0], "6"}, {"persist.sys.spk.lbp", "1"}, {"persist.sys.spk.mp", "1"},
                          {"persist.sys.spk.wide", "1"}}),
                48000);
    std::vector<float> x = tone(1000.0, 0.3, 9600);
    x[2 * 100 + 1] = NAN;
    x[2 * 700] = INFINITY;
    chain.process(x.data(), 9600);
    for (const float v : x) ASSERT_TRUE(isfinite(v));
    EXPECT_GT(levelOf(x, 1000.0), 0.1);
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
    ASSERT_TRUE(writer->set("persist.sys.spk.eq.bass", "1.25"));
    w->push(thimsy::Watcher::Event{dir.path + "/config/thimsy", "persist.props", thimsy::Watcher::kWritten});
    ASSERT_TRUE(waitGeneration(watch, g0));
    uint32_t g1 = 0;
    std::shared_ptr<const Snapshot> s1;
    ASSERT_TRUE(watch.tryLatest(&s1, &g1));
    ASSERT_TRUE(s1->find("persist.sys.spk.eq.bass") != nullptr);
    EXPECT_EQ(*s1->find("persist.sys.spk.eq.bass"), "1.25");
    EXPECT_NE(g1, g0);
    // The old snapshot is unchanged: the audio thread may still be loading from it.
    EXPECT_TRUE(s->find("persist.sys.spk.eq.bass") == nullptr);

    // A run key: the session's jack.
    ASSERT_TRUE(writer->set("sys.thimsy.audio.headphones", "1"));
    w->push(thimsy::Watcher::Event{roots.runDir, "sys.thimsy.audio.headphones", thimsy::Watcher::kWritten});
    ASSERT_TRUE(waitGeneration(watch, g1));
    std::shared_ptr<const Snapshot> s2 = watch.latest();
    ASSERT_TRUE(s2->find("sys.thimsy.audio.headphones") != nullptr);
    EXPECT_EQ(*s2->find("sys.thimsy.audio.headphones"), "1");

    // A removed key leaves the snapshot.
    const uint32_t g2 = watch.generation();
    ASSERT_TRUE(writer->set("persist.sys.spk.eq.bass", ""));
    w->push(thimsy::Watcher::Event{dir.path + "/config/thimsy", "persist.props", thimsy::Watcher::kWritten});
    ASSERT_TRUE(waitGeneration(watch, g2));
    EXPECT_TRUE(watch.latest()->find("persist.sys.spk.eq.bass") == nullptr);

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
