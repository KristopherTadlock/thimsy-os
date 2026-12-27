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

#include "NanoArcadeRemap.h"

#include <errno.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <set>

#include "NanoAppFiles.h"
#include "NanoAtomicFile.h"
#include "NanoButtonMapArcade.h"
#include "NanoJson.h"
#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"

namespace android {
namespace nanoarcade {

namespace arc = android::bmap::arcade;

// RetroArch's RetroPad ids in its remap order (input_remap_ids); the .rmp names them so.
static const char* const kPadNames[16] = {"b", "y", "select", "start", "up", "down", "left", "right",
                                          "a", "x", "l", "r", "l2", "r2", "l3", "r3"};

NeoLayout neoLayoutFrom(const std::string& prop) { return prop == "classic" ? NeoLayout::kClassic : NeoLayout::kMini; }

const char* choiceId(Choice c) {
    switch (c) {
        case Choice::kCoreDefault: return "core";
        case Choice::kFightPad: return "fight";
        case Choice::kAuto: break;
    }
    return "auto";
}

Choice choiceFrom(const std::string& id) {
    if (id == "core") return Choice::kCoreDefault;
    if (id == "fight") return Choice::kFightPad;
    return Choice::kAuto;
}

const char* choiceLabel(Choice c) {
    switch (c) {
        case Choice::kCoreDefault: return "Core default";
        case Choice::kFightPad: return "Fight pad";
        case Choice::kAuto: break;
    }
    return "Auto";
}

Choice nextChoice(Choice c) {
    switch (c) {
        case Choice::kAuto: return Choice::kCoreDefault;
        case Choice::kCoreDefault: return Choice::kFightPad;
        case Choice::kFightPad: break;
    }
    return Choice::kAuto;
}

Choice shownChoice(Choice c, const std::string& core) {
    return core == "mamearcade" && c == Choice::kFightPad ? Choice::kAuto : c;
}

Choice nextChoice(Choice c, const std::string& core) {
    if (core == "mamearcade") return shownChoice(c, core) == Choice::kAuto ? Choice::kCoreDefault : Choice::kAuto;
    return nextChoice(c);
}

namespace {

constexpr size_t kMaxSmall = 1u << 20;   // Nano's own choices file
// RetroArch's own settings (retroarch.cfg, retroarch-core-options.cfg with every core's options, .opt and
// override files): read as the Button Map's readers read them (bmapsize56), so a large file is not taken
// for none (RetroArch's defaults: remaps on).
constexpr size_t kMaxRaSettings = appdef::kMaxSettingsFile;

// A whole small file, no link followed; false when missing, not a file or larger than max.
bool readSmall(const std::string& path, std::string* out, size_t max = kMaxSmall) {
    out->clear();
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size <= max;
    if (ok) {
        out->resize((size_t)st.st_size);
        size_t got = 0;
        while (got < out->size()) {
            const ssize_t n = read(fd, &(*out)[got], out->size() - got);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            got += (size_t)n;
        }
        ok = got == out->size();
    }
    close(fd);
    return ok;
}

using Cfg = std::map<std::string, std::string>;

// Each line of a RetroArch file that sets something, as RetroArch reads it (nanora::cfgLine): its key, its
// value, and what follows the value, which RetroArch ignores.
void eachSetting(const std::string& text,
                 const std::function<void(const std::string& key, const std::string& value, const std::string& rest)>& fn) {
    for (size_t pos = 0; pos < text.size();) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string l = text.substr(pos, eol - pos);
        pos = eol + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ' || l.back() == '\t')) l.pop_back();
        nanora::CfgLine c;
        if (!nanora::cfgLine(l, &c)) continue;
        const size_t rest = c.quoted && c.end < l.size() ? c.end + 1 : c.end;
        fn(c.key, l.substr(c.begin, c.end - c.begin), l.substr(rest));
    }
}

// A RetroArch file's settings: of two lines with one key RetroArch keeps the first.
Cfg parseCfg(const std::string& text) {
    Cfg c;
    eachSetting(text, [&c](const std::string& key, const std::string& v, const std::string&) {
        if (!key.empty()) c.emplace(key, v);
    });
    return c;
}

std::string value(const Cfg& c, const std::string& k, const std::string& def = std::string()) {
    auto it = c.find(k);
    return it == c.end() ? def : it->second;
}

// A setting that is on or off, as RetroArch reads it: "true" or "1", "false" or "0", else its default.
bool isOn(const Cfg& c, const std::string& k, bool def) {
    const std::string v = value(c, k);
    if (v == "true" || v == "1") return true;
    if (v == "false" || v == "0") return false;
    return def;
}

std::string dirOf(const std::string& p) {
    const size_t s = p.find_last_of('/');
    return s == std::string::npos ? std::string() : p.substr(0, s);
}

std::string baseOf(const std::string& p) { return p.substr(p.find_last_of('/') + 1); }

std::string stemOf(const std::string& p) {
    const std::string b = baseOf(p);
    const size_t dot = b.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? b : b.substr(0, dot);
}

bool safeName(const std::string& n) {
    return !n.empty() && n != "." && n != ".." && n.find('/') == std::string::npos && n.size() < 256;
}

std::string trimSlash(std::string d) {
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    return d;
}

bool lower(const std::string& s, std::initializer_list<const char*> words) {
    std::string l = s;
    for (char& c : l) c = (char)tolower((unsigned char)c);
    for (const char* w : words)
        if (l.find(w) != std::string::npos) return true;
    return false;
}

njson::Value loadChoices(const std::string& file) {
    std::string text;
    njson::Value v;
    if (!readSmall(file, &text) || !njson::parse(text, &v) || !v.isObject()) v = njson::Value::makeObject();
    return v;
}

}  // namespace

Choice choiceFor(const std::string& file, const std::string& set) {
    const njson::Value v = loadChoices(file);
    const njson::Value* c = v.find(set);
    return c && c->isString() ? choiceFrom(c->str) : Choice::kAuto;
}

bool setChoice(const std::string& file, const std::string& set, Choice c) {
    if (set.empty()) return false;
    njson::Value v = loadChoices(file);
    v.obj.erase(std::remove_if(v.obj.begin(), v.obj.end(),
                               [&](const std::pair<std::string, njson::Value>& kv) { return kv.first == set; }),
                v.obj.end());
    if (c != Choice::kAuto) {
        if (v.obj.size() >= 20000) return false;
        v.set(set) = njson::Value::makeString(choiceId(c));
    }
    return atomicfile::writeFile(file, njson::serialize(v, true) + "\n", 0600);
}

std::string libraryFor(const std::string& core) {
    if (core == "fbneo") return "FinalBurn Neo";
    if (core == "mamearcade") return "MAME";
    if (core == "mame2003_plus") return "MAME 2003-Plus";
    return std::string();
}

int retroPadId(const std::string& name) {
    for (int i = 0; i < 16; i++)
        if (name == kPadNames[i]) return i;
    return -1;
}

GameFacts gameFacts(const std::string& arcadeDir, const std::string& core, const std::string& romPath) {
    GameFacts g;
    g.core = core;
    g.set = arc::arcadeKey(romPath);
    const std::string table = arc::tableFor(core);
    if (table.empty() || arcadeDir.empty() || g.set.empty()) return g;
    arc::ArcadeHeader h;
    arc::ArcadeGame game;
    if (arc::lookupArcadeGame(arcadeDir + "/" + table, g.set, &game, &h) != arc::Lookup::kFound) return g;
    g.found = true;
    g.cls = game.cls;
    g.buttons = game.buttons;
    for (const auto& l : game.labels)
        if (lower(l, {"punch", "kick"})) g.punchKick = true;
    auto ids = [](const arc::ArcadeHeader& hdr, const std::string& name) {
        std::vector<std::string> out;
        auto it = hdr.layouts.find(name);
        if (it != hdr.layouts.end())
            for (const auto& e : it->second)
                if (e.find('=') == std::string::npos) out.push_back(e.empty() ? std::string("-") : e);
        return out;
    };
    if (core == "mamearcade") {
        auto it = game.layout.find("on");
        if (it != game.layout.end()) {
            g.mameProfile = it->second;
            g.coreIds = ids(h, it->second);
        }
    } else if (core == "fbneo") {
        auto c = game.layout.find("c"), m = game.layout.find("m");
        if (c != game.layout.end()) g.coreIds = ids(h, c->second);
        g.modernIsClassic = !g.coreIds.empty() && m != game.layout.end() && ids(h, m->second) == g.coreIds;
    } else if (core == "mame2003_plus") {
        g.coreIds = ids(h, "1");
        // MAME's profile for the same set says what kind of fighter it is (sf6, mk).
        arc::ArcadeHeader mh;
        arc::ArcadeGame mg;
        if (arc::lookupArcadeGame(arcadeDir + "/mame.tsv", g.set, &mg, &mh) == arc::Lookup::kFound) {
            auto it = mg.layout.find("on");
            if (it != mg.layout.end()) g.mameProfile = it->second;
        }
    }
    return g;
}

std::map<int, int> buttonRemap(const std::vector<std::string>& coreIds, const std::map<int, std::string>& target) {
    std::map<int, int> m;
    std::set<int> slots, ids;
    for (const auto& kv : target) {
        const int k = kv.first;
        if (k < 1 || (size_t)k > coreIds.size()) continue;
        const int s = retroPadId(kv.second), id = retroPadId(coreIds[(size_t)k - 1]);
        if (s < 0 || id < 0 || slots.count(s) || ids.count(id)) continue;
        m[s] = id;
        slots.insert(s);
        ids.insert(id);
    }
    // A position whose own id another now sends, and that is not targeted itself, takes an id no
    // position sends any more: the remap stays a permutation.
    std::vector<int> needSlot, freeId;
    for (int id : ids)
        if (!slots.count(id)) needSlot.push_back(id);
    for (int s : slots)
        if (!ids.count(s)) freeId.push_back(s);
    for (size_t i = 0; i < needSlot.size() && i < freeId.size(); i++) m[needSlot[i]] = freeId[i];
    for (auto it = m.begin(); it != m.end();) it = it->first == it->second ? m.erase(it) : std::next(it);
    return m;
}

Wanted wantedRemap(const GameFacts& g, NeoLayout neo, Choice choice, bool mameProfilesOn) {
    Wanted w;
    if (!g.found || choice == Choice::kCoreDefault) return w;
    const std::string head = "# Thimsy's arcade layout for " + g.set +
                             " (Thimsy OS, arcade_controls_plan.md 6.2). Save a remap of your own in RetroArch"
                             " (Quick Menu > Controls) and it replaces this file.\n";
    auto device = [&](const char* id, const char* why) {
        w.write = true;
        w.keys = {"input_libretro_device_p1"};
        w.values = {{"input_libretro_device_p1", id}};
        w.text = head + "input_libretro_device_p1 = \"" + id + "\"\n";
        w.why = why;
    };
    auto buttons = [&](const std::map<int, std::string>& target, const char* why) {
        const std::map<int, int> m = buttonRemap(g.coreIds, target);
        if (m.empty()) return;
        if (!w.write) w.text = head;   // else beside the device type
        w.write = true;
        w.why = why;
        for (const auto& kv : m) {
            const std::string key = std::string("input_player1_btn_") + kPadNames[kv.first];
            w.keys.push_back(key);
            w.values[key] = std::to_string(kv.second);
            w.text += key + " = \"" + std::to_string(kv.second) + "\"\n";
        }
    };
    static const std::map<int, std::string> kMini = {{1, "y"}, {2, "b"}, {3, "x"}, {4, "a"}};      // A W, B S, C N, D E
    static const std::map<int, std::string> kClassic = {{1, "b"}, {2, "a"}, {3, "y"}, {4, "x"}};   // A S, B E, C W, D N
    const bool neoGame = g.cls == "neogeo";
    if (g.core == "fbneo") {
        if (choice == Choice::kFightPad) {
            device("517", "Fight pad: FinalBurn Neo's Modern device");
            // The Neo Geo PCB sets, where that device moves nothing: its layout by button keys.
            if (neoGame && g.modernIsClassic) buttons(kMini, "Fight pad: FinalBurn Neo's Modern layout for a Neo Geo PCB");
        }
        // The Neo Geo PCB sets: Modern is Classic for them, so the mini layout takes button keys.
        else if (neoGame && neo == NeoLayout::kMini && g.modernIsClassic) buttons(kMini, "Neo Geo PCB: the NEOGEO mini layout");
        else if (neoGame && neo == NeoLayout::kMini) device("517", "Neo Geo: the NEOGEO mini layout (Modern device)");
    } else if (g.core == "mamearcade") {
        // MAME has no device types: Fight pad is Auto. With its profiles off the player chose MAME's
        // numbered layout, which is left as it is.
        if (neoGame && mameProfilesOn) {
            if (neo == NeoLayout::kMini && g.mameProfile != "neo") buttons(kMini, "Neo Geo: layout B / C to the NEOGEO mini layout");
            else if (neo == NeoLayout::kClassic) buttons(kClassic, "Neo Geo: the Classic layout");
        }
    } else if (g.core == "mame2003_plus") {
        if (choice == Choice::kFightPad) device("257", "Fight pad: MAME 2003-Plus's Fightstick device");
        // Mortal Kombat (mk, mk2, mk3 and their clones): MAME 2003-Plus numbers the buttons Low Punch,
        // Low Kick, High Punch, High Kick, Block, Block 2 (midtunit.c, midwunit.c), so its own RetroPad
        // device already puts them where MAME's Mortal Kombat profile does (Low Punch B, Low Kick A,
        // High Punch Y, High Kick X, Block L, Block 2 R): nothing to even out.
        else if (g.mameProfile == "mk") return w;
        else if (g.mameProfile == "sf6" || (g.buttons == 6 && g.punchKick)) device("769", "6-button fighter: the 6-Button device");
        else if (neoGame && neo == NeoLayout::kMini) buttons(kMini, "Neo Geo: the NEOGEO mini layout");
    }
    return w;
}

Act planRemap(const Existing& ex, const Wanted& w) {
    if (ex.game && !ex.gameOwned) return Act::kNone;              // the player's game remap
    if (ex.folder || ex.core) return ex.game ? Act::kDelete : Act::kNone;   // the player's wins
    if (!w.write) return ex.game ? Act::kDelete : Act::kNone;
    if (ex.game && (ex.gameText == w.text || ex.gameAsWanted)) return Act::kNone;
    return Act::kWrite;
}

namespace {

// key is prefix + a port number 1..16 (RetroArch's MAX_USERS) + suffix.
bool portKey(const std::string& key, const char* prefix, const char* suffix, unsigned* port) {
    const size_t p = strlen(prefix), s = strlen(suffix);
    if (key.size() <= p + s || key.compare(0, p, prefix) != 0 || key.compare(key.size() - s, s, suffix) != 0) return false;
    const std::string n = key.substr(p, key.size() - p - s);
    if (n.empty() || n.size() > 2 || n[0] == '0') return false;
    for (char c : n)
        if (!isdigit((unsigned char)c)) return false;
    *port = (unsigned)atoi(n.c_str());
    return *port >= 1 && *port <= 16;
}

}  // namespace

bool raSaveValue(const std::string& key, const Settings& inForce, std::string* value) {
    // RetroArch's defaults (config.def.h; configuration.c config_set_defaults and
    // input_remapping_set_defaults).
    static const std::pair<const char*, const char*> kTurbo[] = {
        {"input_turbo_enable", "true"}, {"input_turbo_allow_dpad", "false"}, {"input_turbo_mode", "0"},
        {"input_turbo_bind", "-1"},     {"input_turbo_button", "0"},         {"input_turbo_period", "6"},
        {"input_turbo_duty_cycle", "0"}};
    std::string def;
    bool known = false;
    for (const auto& t : kTurbo)
        if (key == t.first) {
            def = t.second;
            known = true;
        }
    unsigned n = 0;
    if (known) {
        // a turbo setting
    } else if (portKey(key, "input_libretro_device_p", "", &n)) {
        def = "1";   // RETRO_DEVICE_JOYPAD
    } else if (portKey(key, "input_player", "_analog_dpad_mode", &n)) {
        def = "0";   // ANALOG_DPAD_NONE
    } else if (portKey(key, "input_remap_port_p", "", &n)) {
        def = std::to_string(n - 1);
    } else {
        return false;
    }
    auto it = inForce.find(key);
    *value = it != inForce.end() ? it->second : def;
    return true;
}

bool setsOnly(const Settings& values, const std::string& text, const Settings& inForce) {
    if (values.empty()) return false;
    // Every line counts, also one RetroArch passes over (a second line of a key, a remark after a value):
    // neither Thimsy nor RetroArch writes such a line, so the player did.
    std::set<std::string> seen;
    bool only = true;
    eachSetting(text, [&](const std::string& key, const std::string& v, const std::string& rest) {
        std::string want;
        auto it = values.find(key);
        if (it != values.end()) {
            want = it->second;
            seen.insert(key);
        } else if (!raSaveValue(key, inForce, &want)) {
            only = false;
        }
        if (v != want || !rest.empty()) only = false;
    });
    return only && seen.size() == values.size();
}

std::string remapRecordKey(const std::string& file) {
    const size_t name = file.find_last_of('/');
    if (name == std::string::npos || name == 0) return file;
    const size_t lib = file.find_last_of('/', name - 1);
    if (lib == std::string::npos || lib + 1 >= name) return file;
    return "retroarch-remaps/" + file.substr(lib + 1);
}

bool ownsRemap(const std::string& sidecar, const std::string& file, const std::string& text, const Settings& inForce) {
    nanoowned::FileRecord r;
    if (!nanoowned::fileRecord(sidecar, remapRecordKey(file), &r) && !nanoowned::fileRecord(sidecar, file, &r))
        return false;
    if (r.sha256 == nanoowned::sha256Hex(text)) return true;
    return r.owner == kOwner && setsOnly(r.values, text, inForce);
}

namespace {

// libretro MAME's button profiles as RetroArch reads its options for the game: the game's .opt, the
// content folder's, else MAME.opt, or with global_core_options RetroArch's one file (NanoRaConfig's
// coreOptFor: core_options_path, else retroarch-core-options.cfg beside cfgPath, retroarch.cfg).
bool mameProfilesOn(const Cfg& cfg, const std::string& cfgPath, const std::string& cfgDir, const std::string& stem, const std::string& contentDir,
                    const std::function<std::string(const std::string&)>& raw) {
    std::string text;
    const std::string base = cfgDir + "/MAME/";
    const bool perGame = isOn(cfg, "game_specific_options", true);
    bool got = (perGame && safeName(stem) && readSmall(raw(base + stem + ".opt"), &text, kMaxRaSettings)) ||
               (perGame && safeName(contentDir) && readSmall(raw(base + contentDir + ".opt"), &text, kMaxRaSettings));
    if (!got && !isOn(cfg, "global_core_options", false))
        got = readSmall(raw(base + "MAME.opt"), &text, kMaxRaSettings);
    if (!got) {
        const std::string global = value(cfg, "core_options_path");
        got = readSmall(raw(global.empty() ? dirOf(cfgPath) + "/retroarch-core-options.cfg" : global), &text, kMaxRaSettings);
    }
    return got && value(parseCfg(text), "mame_buttons_profiles") == "enabled";
}

// Whether the core reads the game's buttons elsewhere with the device type `device` than with RetroArch's
// plain RetroPad, which Thimsy's button keys are made for. A type the core does not have is the RetroPad.
bool deviceMovesButtons(const Launch& l, const std::string& device) {
    arc::ArcadeHeader h;
    arc::ArcadeGame game;
    if (arc::lookupArcadeGame(l.arcadeDir + "/" + arc::tableFor(l.core), arc::arcadeKey(l.romPath), &game, &h) !=
        arc::Lookup::kFound)
        return false;
    const arc::ArcadeLayout theirs = arc::layoutFor(game, h, l.core, atoi(device.c_str()), false);
    return theirs.ok && theirs.joy != arc::layoutFor(game, h, l.core, 1, false).joy;
}

}  // namespace

Ran beforeLaunch(const Launch& l, std::string* why) {
    auto say = [&](const std::string& s) { if (why) *why = s; };
    const std::string lib = libraryFor(l.core);
    if (lib.empty() || l.romPath.empty()) return Ran::kNotArcade;
    if (l.retroarchRunning) {
        say("RetroArch is running");
        return Ran::kRetroArchRuns;
    }
    auto raw = [&](const std::string& p) { return l.raw ? l.raw(p) : p; };
    struct stat st;
    // A settings file that is there but cannot be read (a failing card, a link) may turn remaps off or set
    // a device type: nothing is written on a guess.
    std::string unread;
    auto settingsIn = [&](const std::string& path) {
        std::string text;
        if (!readSmall(raw(path), &text, kMaxRaSettings) && lstat(raw(path).c_str(), &st) == 0) unread = path;
        return parseCfg(text);
    };
    const std::string cfgPath = l.raConfig.empty() ? l.defaultCfg : l.raConfig;
    const Cfg cfg = settingsIn(cfgPath);
    if (!unread.empty()) {
        say("could not read " + unread);
        return Ran::kFailed;
    }
    if (!isOn(cfg, "auto_remaps_enable", true)) {
        say("RetroArch's remap files are off");
        return Ran::kRemapsOff;
    }
    std::string cfgDir = value(cfg, "rgui_config_directory");
    if (cfgDir.empty() || cfgDir == "default") cfgDir = l.defaultCfgDir;
    std::string remapDir = value(cfg, "input_remapping_directory");
    if (remapDir.empty() || remapDir == "default") remapDir = cfgDir + "/remaps";
    cfgDir = trimSlash(cfgDir);
    remapDir = trimSlash(remapDir);
    const std::string stem = stemOf(l.romPath), contentDir = baseOf(dirOf(l.romPath));
    if (!safeName(stem)) return Ran::kNotArcade;
    const std::string folder = remapDir + "/" + lib;
    const std::string game = folder + "/" + stem + ".rmp";
    // The settings in force for the game as RetroArch layers them (its core, content folder and game
    // overrides over retroarch.cfg): what its save on exit puts in the remap file (raSaveValue).
    Settings inForce = cfg;
    if (isOn(cfg, "auto_overrides_enable", true)) {
        for (const std::string& n : {lib, contentDir, stem})
            if (safeName(n))
                for (const auto& kv : settingsIn(cfgDir + "/" + lib + "/" + n + ".cfg")) inForce[kv.first] = kv.second;
    }
    if (!unread.empty()) {
        say("could not read " + unread);
        return Ran::kFailed;
    }
    const bool profiles = l.core == "mamearcade" && mameProfilesOn(cfg, cfgPath, cfgDir, stem, contentDir, raw);
    Wanted w = wantedRemap(gameFacts(l.arcadeDir, l.core, l.romPath), l.neo, l.choice, profiles);
    // An Auto device type gives way to one the player set (retroarch.cfg, a core, folder or game
    // override): RetroArch applies the game remap after the overrides, so Thimsy's would replace it.
    // So do button keys when that device type has the buttons elsewhere: the keys would mix them up.
    // Fight pad is the player's choice in Nano: written.
    std::string theirDevice;
    if (w.write && l.choice != Choice::kFightPad) {
        const std::string set = value(inForce, "input_libretro_device_p1");
        if (!set.empty() && set != "1" && (w.values.count("input_libretro_device_p1") || deviceMovesButtons(l, set))) {
            theirDevice = set;
            w = Wanted();
        }
    }
    const std::string key = remapRecordKey(game);
    Existing ex;
    ex.game = lstat(raw(game).c_str(), &st) == 0;
    if (ex.game && S_ISREG(st.st_mode) && readSmall(raw(game), &ex.gameText, 256u << 10)) {
        ex.gameOwned = ownsRemap(l.sidecar, game, ex.gameText, inForce);
        ex.gameAsWanted = ex.gameOwned && w.write && setsOnly(w.values, ex.gameText, inForce);
    }
    // The player's folder and core remap. Not theirs: the game file itself, which a game in a folder of its
    // own name has for its folder's too (kof98/kof98.zip; in any letter case on a card, so by the file and
    // not the name), and the file Thimsy wrote for the game the folder is named after.
    const dev_t gameDev = ex.game ? st.st_dev : 0;
    const ino_t gameIno = ex.game ? st.st_ino : 0;
    // The path Thimsy's file at `path` is recorded by; "" when the file is the player's. A card finds
    // sf2.rmp for a folder SF2 too: then the record's own spelling, if that names the same file.
    auto recordedAs = [&](const std::string& path, const struct stat& s) {
        std::string text;
        if (!readSmall(raw(path), &text, 256u << 10)) return std::string();
        if (ownsRemap(l.sidecar, path, text, inForce)) return path;
        for (const auto& r : nanoowned::fileRecords(l.sidecar, kOwner)) {
            if (strcasecmp(r.file.c_str(), remapRecordKey(path).c_str()) != 0) continue;
            const std::string as = folder + "/" + baseOf(r.file);
            struct stat o;
            if (lstat(raw(as).c_str(), &o) == 0 && o.st_dev == s.st_dev && o.st_ino == s.st_ino &&
                ownsRemap(l.sidecar, as, text, inForce))
                return as;
        }
        return std::string();
    };
    std::string foldersGame;   // Thimsy's file for the game the folder is named after, when it is another game
    auto players = [&](const std::string& path) {
        struct stat s;
        if (lstat(raw(path).c_str(), &s) != 0) return false;
        if (ex.game && s.st_dev == gameDev && s.st_ino == gameIno) return false;
        foldersGame = recordedAs(path, s);
        return foldersGame.empty();
    };
    ex.core = players(folder + "/" + lib + ".rmp");
    foldersGame.clear();
    ex.folder = safeName(contentDir) && players(folder + "/" + contentDir + ".rmp");
    // Deletes Thimsy's file and its record.
    auto drop = [&](const std::string& file) {
        const int err = nanora::raRemoveFileIf(
            raw(file), [&](const std::string& cur) { return ownsRemap(l.sidecar, file, cur, inForce); });
        if (err && err != ENOENT) {
            say("could not delete " + file + ": " + strerror(err));
            return false;
        }
        nanoowned::forgetFile(l.sidecar, remapRecordKey(file));
        if (remapRecordKey(file) != file) nanoowned::forgetFile(l.sidecar, file);   // a record under the full path
        return true;
    };
    const Act act = planRemap(ex, w);
    // Without a file of its own the game would get that other game's from RetroArch, as its folder's remap,
    // over Core default and over the player's device type or core remap. It goes: that game's next start
    // writes it again.
    const bool noneOfItsOwn = act == Act::kDelete || (act == Act::kNone && !ex.game);
    if (noneOfItsOwn && !foldersGame.empty() && !drop(foldersGame)) return Ran::kFailed;
    switch (act) {
        case Act::kNone:
            if (ex.game && !ex.gameOwned) say("the player's game remap " + game);
            else if (ex.folder || ex.core) say("the player's folder or core remap");
            else if (!theirDevice.empty()) say("the player's device type " + theirDevice + " (retroarch.cfg or an override)");
            if (ex.game && ex.gameOwned && w.write) return Ran::kKept;
            if (noneOfItsOwn && !foldersGame.empty()) {
                say("deleted " + foldersGame + ": it is another game's, and RetroArch would use it for this one");
                return Ran::kDeleted;
            }
            return Ran::kNothing;
        case Act::kDelete: {
            if (!drop(game)) return Ran::kFailed;
            say(ex.folder || ex.core       ? "deleted " + game + ": the player's folder or core remap wins"
                : !theirDevice.empty() ? "deleted " + game + ": the player's device type " + theirDevice + " wins"
                                       : "deleted " + game);
            return Ran::kDeleted;
        }
        case Act::kWrite: {
            int err = nanora::raMakeDirLike(raw(remapDir));
            if (!err) err = nanora::raMakeDirLike(raw(folder));
            if (!err)
                err = nanora::raReplaceFile(raw(game), w.text, [&](bool exists, const std::string& cur) {
                    return !exists || ownsRemap(l.sidecar, game, cur, inForce);
                });
            if (err) {
                say("could not write " + game + ": " + strerror(err));
                return Ran::kFailed;
            }
            nanoowned::FileRecord r;
            r.file = key;
            r.owner = kOwner;
            r.keys = w.keys;
            r.values = w.values;
            r.sha256 = nanoowned::sha256Hex(w.text);
            if (!nanoowned::recordFile(l.sidecar, r)) {
                // Unrecorded, the file would be the player's for good: it goes again (the next launch
                // tries anew).
                nanora::raRemoveFileIf(raw(game), [&](const std::string& cur) { return cur == w.text; });
                say("could not record " + game + " in the ownership sidecar: not kept");
                return Ran::kFailed;
            }
            if (key != game) nanoowned::forgetFile(l.sidecar, game);   // a record under the full path
            say("wrote " + game + " (" + w.why + ")");
            return Ran::kWrote;
        }
    }
    return Ran::kNothing;
}

int removeOwned(const std::string& sidecar, const std::string& remapDir,
                const std::function<std::string(const std::string&)>& raw, const Settings& inForce) {
    static const std::string kKeyHead = "retroarch-remaps/";
    int n = 0;
    for (const auto& r : nanoowned::fileRecords(sidecar, kOwner)) {
        std::string file = r.file;
        if (file.compare(0, kKeyHead.size(), kKeyHead) == 0) {
            if (remapDir.empty()) continue;   // nowhere to look: kept for a reset that names the folder
            file = trimSlash(remapDir) + "/" + file.substr(kKeyHead.size());
        }
        const std::string path = raw ? raw(file) : file;
        const int err = nanora::raRemoveFileIf(path, [&](const std::string& cur) {
            return nanoowned::sha256Hex(cur) == r.sha256 || setsOnly(r.values, cur, inForce);
        });
        if (err == 0) n++;
        // Gone already, or now the player's: the record has nothing left to guard.
        if (err == 0 || err == ENOENT || err == ECANCELED) nanoowned::forgetFile(sidecar, r.file);
    }
    return n;
}

}  // namespace nanoarcade
}  // namespace android
