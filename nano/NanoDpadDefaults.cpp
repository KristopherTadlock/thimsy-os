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

// NanoDpadDefaults.h.

#include "NanoDpadDefaults.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>

#include "NanoAtomicFile.h"
#include "NanoEsdeSystemName.h"
#include "NanoJson.h"
#include "NanoSystemsHeal.h"   // nanosys::FileLock

namespace android {
namespace dpaddefault {

namespace {

constexpr size_t kMaxStoreBytes = 1 << 20;

std::string lowered(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// The platform's own name for another of its names.
std::string canon(const std::string& low) {
    if (low == "dc") return "dreamcast";
    if (low == "wiiware") return "wii";
    const std::string alias = esdesys::emuCatalogAlias(low);
    return alias.empty() ? low : alias;
}

const char* const kSectionNames[] = {"platforms", "games"};

}  // namespace

bool leftStickPlatform(const std::string& platform) {
    for (const char* p : kLeftStickPlatforms)
        if (platform == p) return true;
    return false;
}

std::string platformOf(const std::string& romDir, const std::string& shortname) {
    for (const std::string& raw : {romDir, esdesys::secondSystemOf(romDir), shortname}) {
        const std::string name = canon(lowered(raw));
        if (leftStickPlatform(name)) return name;
    }
    return canon(lowered(romDir.empty() ? shortname : romDir));
}

std::string gameKey(const std::string& platform, const std::string& entryPath) {
    const std::string file = entryPath.substr(entryPath.find_last_of('/') + 1);
    if (platform.empty() || file.empty()) return std::string();
    return platform + "/" + file;
}

std::string platformOfKey(const std::string& key) {
    const size_t at = key.find('/');
    return at == std::string::npos ? std::string() : key.substr(0, at);
}

Store load(const std::string& file) {
    Store s;
    if (access(file.c_str(), F_OK) != 0) {
        s.readable = errno == ENOENT;
        return s;
    }
    std::string text;
    FILE* f = fopen(file.c_str(), "rbe");
    if (f) {
        char buf[4096];
        size_t n;
        while (text.size() <= kMaxStoreBytes && (n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
        fclose(f);
    }
    njson::Value root;
    if (!f || text.size() > kMaxStoreBytes || !njson::parse(text, &root) || !root.isObject() ||
        root.getInt("version") != 1) {
        s.readable = false;
        return s;
    }
    for (Section section : {Section::Platform, Section::Game}) {
        const njson::Value* o = root.find(kSectionNames[(int)section]);
        if (!o || !o->isObject()) continue;
        auto& into = section == Section::Platform ? s.platforms : s.games;
        for (const auto& kv : o->obj) {
            dpadaxis::Mode m;
            const std::string v = kv.second.asString();
            if (!v.empty() && dpadaxis::parse(v, &m)) into[kv.first] = m;
        }
    }
    return s;
}

bool save(const std::string& file, Section section, const std::string& key, std::optional<dpadaxis::Mode> mode) {
    if (key.empty()) return false;
    const nanosys::FileLock lock(file + ".lock");
    Store s = load(file);
    if (!s.readable) return false;
    auto& map = section == Section::Platform ? s.platforms : s.games;
    if (mode) {
        map[key] = *mode;
    } else if (!map.erase(key)) {
        return true;   // nothing to remove: the file is not touched
    }
    njson::Value root = njson::Value::makeObject();
    root.set("version") = njson::Value::makeNumber(1);
    for (Section each : {Section::Platform, Section::Game}) {
        njson::Value o = njson::Value::makeObject();
        for (const auto& kv : each == Section::Platform ? s.platforms : s.games)
            o.set(kv.first) = njson::Value::makeString(dpadaxis::name(kv.second));
        root.set(kSectionNames[(int)each]) = std::move(o);
    }
    return atomicfile::writeFile(file, njson::serialize(root, true) + "\n", 0600);
}

std::optional<dpadaxis::Mode> chosen(const Store& s, Section section, const std::string& key,
                                     const dpadaxis::Sticks& sticks) {
    const auto& map = section == Section::Platform ? s.platforms : s.games;
    const auto it = map.find(key);
    if (it == map.end() || !dpadaxis::allowed(it->second, sticks)) return std::nullopt;
    return it->second;
}

dpadaxis::Default resolve(const Store& s, const dpadaxis::Sticks& sticks, const std::string& platform,
                          const std::string& game, std::optional<dpadaxis::Mode> shipped) {
    dpadaxis::Default d;
    if (auto m = chosen(s, Section::Game, game, sticks)) {
        d.mode = *m;
        d.source = dpadaxis::Source::Game;
    } else if (shipped && dpadaxis::allowed(*shipped, sticks)) {
        d.mode = *shipped;
        d.source = dpadaxis::Source::Shipped;
    } else if (auto p = chosen(s, Section::Platform, platform, sticks)) {
        d.mode = *p;
        d.source = dpadaxis::Source::Platform;
    } else if (leftStickPlatform(platform) && dpadaxis::allowed(dpadaxis::Mode::Left, sticks)) {
        d.mode = dpadaxis::Mode::Left;
    }
    return d;
}

std::string published(const Store& s, const dpadaxis::Sticks& sticks, const std::string& platform,
                      const std::string& game, std::optional<dpadaxis::Mode> shipped, const std::string& package) {
    if (!dpadaxis::defaultsShown(sticks)) return std::string();
    dpadaxis::Default d = resolve(s, sticks, platform, game, shipped);
    d.package = package;
    return dpadaxis::defaultValue(d);
}

std::string publishedForApp(const Store& s, const dpadaxis::Sticks& sticks, const std::vector<std::string>& platforms,
                            const std::string& package) {
    if (!dpadaxis::defaultsShown(sticks) || platforms.empty()) return std::string();
    std::optional<dpadaxis::Mode> common;
    bool same = true;
    for (size_t i = 0; i < platforms.size(); ++i) {
        if (!leftStickPlatform(platforms[i])) return std::string();
        const auto m = chosen(s, Section::Platform, platforms[i], sticks);
        if (i == 0) common = m;
        else if (m != common) same = false;
    }
    dpadaxis::Default d;
    d.mode = dpadaxis::Mode::Left;
    if (same && common) {
        d.mode = *common;
        d.source = dpadaxis::Source::Platform;
    }
    d.package = package;
    return dpadaxis::defaultValue(d);
}

}  // namespace dpaddefault
}  // namespace android
