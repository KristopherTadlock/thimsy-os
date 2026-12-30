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

// Emulator definitions: see NanoEmuDefs.h.

#include "NanoEmuDefs.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <set>

#include "NanoJson.h"

namespace android {
namespace nanoemudefs {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return s;
}

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool validId(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    if (!((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= '0' && s[0] <= '9'))) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    return true;
}

// An Android package name or another platform-neutral emulator key: letters, digits, '.', '_', '-'.
bool validPackage(const std::string& s) {
    if (s.empty() || s.size() > 128) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == '-'))
            return false;
    return true;
}

bool validSystem(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
    return true;
}

// ".iso": a dot, then 1 to 16 lower-case letters, digits, '_' or '-'.
bool validExtension(const std::string& s) {
    if (s.size() < 2 || s.size() > 17 || s[0] != '.') return false;
    for (size_t i = 1; i < s.size(); i++) {
        const char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

bool hasControl(const std::string& s) {
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7f) return true;
    return false;
}

// The placeholders of a template, each checked; false with *why for an unknown one or a stray brace.
// allowUrl: s is a browser definition's argv item, where {url} may stand alone as the whole item
// (CU-BROWSER); a {url} inside a larger item, or anywhere else, is refused like an unknown name.
bool checkPlaceholders(const std::string& s, std::string* why, bool allowUrl = false) {
    if (allowUrl && s == "{url}") return true;
    size_t pos = 0;
    while (pos < s.size()) {
        const size_t open = s.find_first_of("{}", pos);
        if (open == std::string::npos) return true;
        if (s[open] == '}') {
            *why = "a '}' with no '{' in \"" + s + "\"";
            return false;
        }
        const size_t close = s.find('}', open + 1);
        if (close == std::string::npos) {
            *why = "a '{' with no '}' in \"" + s + "\"";
            return false;
        }
        const std::string name = s.substr(open + 1, close - open - 1);
        if (!knownPlaceholder(name)) {
            *why = "unknown placeholder {" + name + "}";
            return false;
        }
        pos = close + 1;
    }
    return true;
}

// An absolute path with no "." or ".." part and no empty part; a leading placeholder ({card}/...,
// {home}/...) stands for an absolute path. Placeholders are checked separately.
bool validPath(const std::string& p, bool placeholderStart) {
    if (p.empty() || p.size() > 1024 || hasControl(p)) return false;
    if (p[0] != '/' && !(placeholderStart && p[0] == '{')) return false;
    size_t pos = p[0] == '/' ? 1 : 0;
    while (pos <= p.size()) {
        size_t end = p.find('/', pos);
        if (end == std::string::npos) end = p.size();
        const std::string part = p.substr(pos, end - pos);
        if (part == "." || part == "..") return false;
        if (part.empty() && end != p.size()) return false;   // "//"
        pos = end + 1;
    }
    return true;
}

bool readSmall(const std::string& path, size_t max, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (uint64_t)st.st_size > max) {
        close(fd);
        return false;
    }
    out->clear();
    char buf[8192];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            close(fd);
            return false;
        }
        if (n == 0) break;
        out->append(buf, (size_t)n);
        if (out->size() > max) {
            close(fd);
            return false;
        }
    }
    close(fd);
    return true;
}

// ---- field readers: each sets *why and returns false on a wrong type or value ----

bool readString(const njson::Value& obj, const char* key, std::string* out, std::string* why, bool required = false) {
    const njson::Value* v = obj.find(key);
    if (!v) {
        if (required) *why = std::string("'") + key + "' is missing";
        return !required;
    }
    if (!v->isString() || hasControl(v->str)) {
        *why = std::string("'") + key + "' is not a string";
        return false;
    }
    *out = v->str;
    return true;
}

bool readStrings(const njson::Value& obj, const char* key, std::vector<std::string>* out, std::string* why,
                 size_t max = 256) {
    const njson::Value* v = obj.find(key);
    if (!v) return true;
    if (!v->isArray() || v->arr.size() > max) {
        *why = std::string("'") + key + "' is not a list of at most " + std::to_string(max) + " strings";
        return false;
    }
    for (const njson::Value& e : v->arr) {
        if (!e.isString() || e.str.empty() || hasControl(e.str)) {
            *why = std::string("'") + key + "' holds an item that is not a non-empty string";
            return false;
        }
        out->push_back(e.str);
    }
    return true;
}

bool readExtensions(const std::vector<std::string>& in, std::vector<std::string>* out, std::string* why) {
    std::set<std::string> seen;
    for (const std::string& raw : in) {
        const std::string e = lower(raw[0] == '.' ? raw : "." + raw);
        if (!validExtension(e)) {
            *why = "extension \"" + raw + "\" is not a file type";
            return false;
        }
        if (seen.insert(e).second) out->push_back(e);
    }
    return true;
}

bool onlyKeys(const njson::Value& obj, const std::set<std::string>& keys, const char* what, std::string* why) {
    for (const auto& kv : obj.obj) {
        if (!keys.count(kv.first)) {
            *why = std::string(what) + ": unknown key '" + kv.first + "'";
            return false;
        }
    }
    return true;
}

// A rotation's settings (W40-D2e): with mode config, the ini file (a path template, "{config}"
// when not given) and the settings for each of the four launch rotations, every one given:
// {"0": {"<section>": {"<key>": "<value>"}}, "90": ..., "180": ..., "270": ...}. Sections and keys
// are plain names, values strings with no control character; at most kMaxRotationSettings settings
// a rotation. Only an image definition writes into a settings file (a user definition would steer
// Nano's writes). Mode sdl may have them too (CU-APPS-TURN-5: a program with a turn of its own that
// must stay off while Thimsy's SDL turns it); any other mode takes neither key.
constexpr size_t kMaxRotationSettings = 16;

bool iniName(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s)
        if (!(isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.' || c == ' ')) return false;
    return s.front() != ' ' && s.back() != ' ';
}

bool parseRotationConfig(const njson::Value& r, Origin origin, Rotation* out, std::string* why) {
    const bool named = r.find("file") || r.find("values");
    if (out->mode != "config" && !(out->mode == "sdl" && named)) {
        if (named) {
            *why = "rotation's file and values go with mode config or sdl only";
            return false;
        }
        return true;
    }
    if (origin == Origin::User) {
        *why = "rotation settings are for the image's definitions only";
        return false;
    }
    if (!readString(r, "file", &out->file, why)) return false;
    if (out->file.empty()) out->file = "{config}";
    if (!validPath(out->file, true) || !checkPlaceholders(out->file, why)) {
        if (why->empty()) *why = "rotation file \"" + out->file + "\" is not an absolute path";
        return false;
    }
    const njson::Value* values = r.find("values");
    if (!values || !values->isObject()) {
        *why = "rotation mode " + out->mode + " needs its values";
        return false;
    }
    for (const auto& rot : values->obj) {
        const int deg = rot.first == "0" ? 0 : rot.first == "90" ? 90 : rot.first == "180" ? 180
                      : rot.first == "270" ? 270 : -1;
        if (deg < 0 || !rot.second.isObject()) {
            *why = "rotation values: \"" + rot.first + "\" is not 0, 90, 180 or 270 with its sections";
            return false;
        }
        std::vector<RotationSetting>& list = out->values[deg];
        for (const auto& sec : rot.second.obj) {
            if (!iniName(sec.first) || !sec.second.isObject() || sec.second.obj.empty()) {
                *why = "rotation values: [" + sec.first + "] is not a section name with its settings";
                return false;
            }
            for (const auto& kv : sec.second.obj) {
                if (!iniName(kv.first) || kv.first.find(' ') != std::string::npos || !kv.second.isString()
                    || hasControl(kv.second.str) || list.size() >= kMaxRotationSettings) {
                    *why = "rotation values: " + kv.first + " is not a setting name with a string value";
                    return false;
                }
                list.push_back(RotationSetting{sec.first, kv.first, kv.second.str});
            }
        }
        if (list.empty()) {
            *why = "rotation values: \"" + rot.first + "\" sets nothing";
            return false;
        }
    }
    if (out->values.size() != 4) {
        *why = "rotation needs the values for 0, 90, 180 and 270";
        return false;
    }
    return true;
}

bool parseEntry(const njson::Value& e, Origin origin, const std::string& defId, const std::string& userDir,
                bool browser, LinuxLaunch* out, std::string* why) {
    if (!e.isObject()) {
        *why = "a launch.linux entry is not an object";
        return false;
    }
    static const std::set<std::string> kKeys = {
        "id", "name", "systems", "argv", "env", "cwd", "core", "core_file", "frontend", "extensions", "hook",
        "display", "sdl", "rotation", "first_frame_timeout_s", "close", "exit_key"};
    if (!onlyKeys(e, kKeys, "launch.linux", why)) return false;
    if (!readString(e, "id", &out->id, why, true)) return false;
    if (!validId(out->id)) {
        *why = "launch.linux id \"" + out->id + "\" is not [a-z0-9][a-z0-9-]*";
        return false;
    }
    const std::string where = "launch.linux '" + out->id + "': ";
    if (!readString(e, "name", &out->name, why)) return false;
    if (!readStrings(e, "systems", &out->systems, why)) return false;
    for (auto& s : out->systems) {
        s = lower(s);
        if (!validSystem(s)) {
            *why = where + "system \"" + s + "\" is not an ES-DE folder name";
            return false;
        }
    }
    if (!readStrings(e, "argv", &out->argv, why, kMaxArgv)) return false;
    if (out->argv.empty()) {
        *why = where + "argv is missing or empty";
        return false;
    }
    if (!validPath(out->argv[0], false) || out->argv[0].find('{') != std::string::npos) {
        *why = where + "argv[0] is not an absolute path with no placeholder";
        return false;
    }
    if (origin == Origin::User) {
        // A user definition runs only a program of the image or one under its own folder
        // (user_emulators_plan.md 1a's imported rule).
        const std::string own = userDir.empty() ? std::string() : userDir + "/" + defId + "/";
        if (!startsWith(out->argv[0], "/usr/") && !startsWith(out->argv[0], "/opt/") &&
            (own.empty() || !startsWith(out->argv[0], own))) {
            *why = where + "argv[0] is neither in the image (/usr, /opt) nor under its own folder " + own;
            return false;
        }
    }
    for (const std::string& t : out->argv)
        if (!checkPlaceholders(t, why, browser)) {
            *why = where + *why;
            return false;
        }
    if (const njson::Value* env = e.find("env")) {
        if (!env->isObject() || env->obj.size() > 64) {
            *why = where + "env is not an object of at most 64 names";
            return false;
        }
        for (const auto& kv : env->obj) {
            const std::string& name = kv.first;
            bool ok = !name.empty() && name.size() <= 128 && !(name[0] >= '0' && name[0] <= '9');
            for (char c : name)
                ok = ok && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
            if (!ok || !kv.second.isString() || hasControl(kv.second.str)) {
                *why = where + "env '" + name + "' is not NAME: \"value\"";
                return false;
            }
            // The plane hook is the session's to preload (SHADER-PKG), and a user definition never
            // changes where libraries come from.
            if (origin == Origin::User && (name == "LD_PRELOAD" || name == "LD_LIBRARY_PATH" || name == "LD_AUDIT")) {
                *why = where + "a user definition may not set " + name;
                return false;
            }
            if (!checkPlaceholders(kv.second.str, why)) {
                *why = where + *why;
                return false;
            }
            out->env.emplace_back(name, kv.second.str);
        }
    }
    if (!readString(e, "cwd", &out->cwd, why)) return false;
    if (!out->cwd.empty() && (!validPath(out->cwd, true) || !checkPlaceholders(out->cwd, why))) {
        *why = where + "cwd is not an absolute path";
        return false;
    }
    if (!readString(e, "core", &out->core, why)) return false;
    if (!out->core.empty()) {
        bool ok = out->core.size() <= 64;
        for (char c : out->core) ok = ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
        if (!ok) {
            *why = where + "core \"" + out->core + "\" is not a core's name";
            return false;
        }
    }
    if (!readString(e, "core_file", &out->coreFile, why)) return false;
    if (!out->coreFile.empty()) {
        const size_t at = out->coreFile.find("{core}");
        if (at == std::string::npos || out->coreFile.find('/') != std::string::npos ||
            out->coreFile.find('{', at + 1) != std::string::npos || !endsWith(out->coreFile, ".so")) {
            *why = where + "core_file is not a file name template with one {core}, ending .so";
            return false;
        }
    }
    std::string frontend;
    if (!readString(e, "frontend", &frontend, why)) return false;
    if (!frontend.empty()) {
        if (frontend != "libretro") {
            *why = where + "frontend \"" + frontend + "\" is not libretro";
            return false;
        }
        if (origin != Origin::Image) {
            *why = where + "only an image definition takes systems.json's libretro-core launches";
            return false;
        }
        if (out->coreFile.empty()) {
            *why = where + "a libretro frontend entry needs core_file";
            return false;
        }
        out->frontendLibretro = true;
    }
    std::vector<std::string> exts;
    if (!readStrings(e, "extensions", &exts, why)) return false;
    if (!readExtensions(exts, &out->extensions, why)) {
        *why = where + *why;
        return false;
    }
    std::string s;
    if (!readString(e, "hook", &s, why)) return false;
    out->hookStated = !s.empty();
    if (s.empty() || s == "preload") out->hook = Hook::Preload;
    else if (s == "linked") out->hook = Hook::Linked;
    else if (s == "none") out->hook = Hook::None;
    else {
        *why = where + "hook \"" + s + "\" is not preload, linked or none";
        return false;
    }
    s.clear();
    if (!readString(e, "display", &s, why)) return false;
    if (s.empty() || s == "kms") out->display = Display::Kms;
    else if (s == "wayland") out->display = Display::Wayland;
    else {
        *why = where + "display \"" + s + "\" is not kms or wayland";
        return false;
    }
    if (const njson::Value* v = e.find("sdl")) {
        if (!v->isBool()) {
            *why = where + "sdl is not true or false";
            return false;
        }
        out->sdl = v->b;
    }
    if (const njson::Value* r = e.find("rotation")) {
        if (!r->isObject() || !onlyKeys(*r, {"mode", "file", "values"}, "rotation", why)) {
            if (why->empty()) *why = "rotation is not an object";
            *why = where + *why;
            return false;
        }
        if (!readString(*r, "mode", &out->rotation.mode, why)) return false;
        if (out->rotation.mode.empty()) out->rotation.mode = "none";
        static const std::set<std::string> kModes = {"none", "sdl", "hook", "config"};
        if (!kModes.count(out->rotation.mode)) {
            *why = where + "rotation mode \"" + out->rotation.mode + "\" is not none, sdl, hook or config";
            return false;
        }
        if (!parseRotationConfig(*r, origin, &out->rotation, why)) {
            *why = where + *why;
            return false;
        }
    }
    if (const njson::Value* v = e.find("first_frame_timeout_s")) {
        const int t = v->asInt(-1);
        if (!v->isNumber() || t < 1 || t > kMaxFirstFrameS || (double)t != v->num) {
            *why = where + "first_frame_timeout_s is not a whole number from 1 to " + std::to_string(kMaxFirstFrameS);
            return false;
        }
        out->firstFrameTimeoutS = t;
    }
    if (const njson::Value* c = e.find("close")) {
        if (!c->isObject() || !onlyKeys(*c, {"step", "key", "grace_ms", "clean"}, "close", why)) {
            if (why->empty()) *why = "close is not an object";
            *why = where + *why;
            return false;
        }
        std::string step;
        if (!readString(*c, "step", &step, why)) return false;
        if (step.empty() || step == "sigterm") out->close.step = CloseStep::Sigterm;
        else if (step == "retroarch_quit") out->close.step = CloseStep::RetroarchQuit;
        else if (step == "key") out->close.step = CloseStep::Key;
        else {
            *why = where + "close step \"" + step + "\" is not sigterm, retroarch_quit or key";
            return false;
        }
        if (!readString(*c, "key", &out->close.key, why)) return false;
        if (out->close.step == CloseStep::Key && !startsWith(out->close.key, "KEY_")) {
            *why = where + "close step key needs an evdev key name (KEY_ESC)";
            return false;
        }
        if (const njson::Value* g = c->find("grace_ms")) {
            const int ms = g->asInt(-1);
            if (!g->isNumber() || ms < 0 || ms > 60000) {
                *why = where + "close grace_ms is not 0 to 60000";
                return false;
            }
            out->close.graceMs = ms;
        }
        if (const njson::Value* v = c->find("clean")) {
            if (!v->isBool()) {
                *why = where + "close clean is not true or false";
                return false;
            }
            out->close.clean = v->b;
        }
        // RetroArch ends without its save on Close Game (OA-80), so it is never asked there.
        if (out->close.clean && out->close.step == CloseStep::RetroarchQuit) {
            *why = where + "close clean is for a program that ends on SIGTERM";
            return false;
        }
    }
    if (!readString(e, "exit_key", &out->exitKey, why)) return false;
    return true;
}

// A slot the installer does not know refuses a definition of the image's (its own build made it), and
// is left out of a user's: that file may come from an older image whose installer knew the slot, and
// the emulator it names must keep starting.
bool parseBios(const njson::Value& v, Origin origin, std::vector<BiosTarget>* out, std::vector<std::string>* notes,
               std::string* why) {
    if (!v.isArray() || v.arr.size() > 16) {
        *why = "bios is not a list of at most 16 targets";
        return false;
    }
    static const std::set<std::string> kSlots = {"retroarch", "ppsspp_font", "scummvm", "flycast", "yabasanshiro2",
                                                 "seedlessds", "joey64", "hakux", "hakux_c"};
    for (const njson::Value& b : v.arr) {
        if (!b.isObject() || !onlyKeys(b, {"slot", "dir", "no_card_dir"}, "bios", why)) {
            if (why->empty()) *why = "a bios target is not an object";
            return false;
        }
        BiosTarget t;
        if (!readString(b, "slot", &t.slot, why, true) || !readString(b, "dir", &t.dir, why, true) ||
            !readString(b, "no_card_dir", &t.noCardDir, why))
            return false;
        if (!kSlots.count(t.slot)) {
            const std::string unknown = "bios slot \"" + t.slot + "\" is not one the installer knows";
            if (origin == Origin::User) {
                notes->push_back(unknown + ", left out");
                continue;
            }
            *why = unknown;
            return false;
        }
        for (const std::string* p : {&t.dir, &t.noCardDir}) {
            if (p->empty()) continue;
            if (!validPath(*p, true) || !checkPlaceholders(*p, why)) {
                if (why->empty()) *why = "bios dir \"" + *p + "\" is not an absolute path";
                return false;
            }
        }
        out->push_back(t);
    }
    return true;
}

bool validCardFolder(const std::string& s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    return true;
}

// "PSP/SAVEDATA": a path under another folder that cannot leave it.
bool validRelative(const std::string& p) {
    return !p.empty() && p[0] != '/' && p.back() != '/' && p.find_first_of("{}\\") == std::string::npos && validPath("/" + p, false);
}

// storage.card_folder and files.shared (CU-CARD-FILES). Nano moves the files these name and deletes the old
// ones, so they are the image's to say: a user's definition that has them is told they are not read.
bool parseSharedFiles(const njson::Value& root, Origin origin, Definition* out, std::string* why) {
    const njson::Value* storage = root.find("storage");
    const njson::Value* files = root.find("files");
    if (origin == Origin::User) {
        if (storage) out->notes.push_back("\"storage\" is read from the image's definitions only");
        if (files) out->notes.push_back("\"files\" is read from the image's definitions only");
        return true;
    }
    if (storage) {
        if (!storage->isObject() || !onlyKeys(*storage, {"card_folder"}, "storage", why)) {
            if (why->empty()) *why = "storage is not an object";
            return false;
        }
        if (!readString(*storage, "card_folder", &out->cardFolder, why, true)) return false;
        if (!validCardFolder(out->cardFolder)) {
            *why = "storage.card_folder \"" + out->cardFolder + "\" is not [a-z0-9_-]{1,32}";
            return false;
        }
    }
    if (!files) return true;
    if (!files->isObject() || !onlyKeys(*files, {"shared"}, "files", why)) {
        if (why->empty()) *why = "files is not an object";
        return false;
    }
    const njson::Value* list = files->find("shared");
    if (!list || !list->isArray() || list->arr.empty() || list->arr.size() > kMaxSharedFiles) {
        *why = "files.shared is not a list of 1 to " + std::to_string(kMaxSharedFiles) + " entries";
        return false;
    }
    if (out->cardFolder.empty()) {
        *why = "files.shared needs storage.card_folder";
        return false;
    }
    // Both bases are the program's own XDG folders beside each other, never a folder of the user's: what is here
    // is moved, and the old copy deleted.
    std::string home = out->configHome;
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    // hakuX has one folder for its settings and data, the share one: config.home is that itself.
    const std::string kShare = "/.local/share/" + out->cardFolder;
    size_t at = home.find("/.config/");
    if (at == std::string::npos && home.size() > kShare.size() &&
        home.compare(home.size() - kShare.size(), kShare.size(), kShare) == 0)
        at = home.size() - kShare.size();
    if (at == std::string::npos || at == 0) {
        *why = "files.shared needs a config.home in a .config folder, or its own in .local/share";
        return false;
    }
    const std::string share = home.substr(0, at) + kShare;
    static const std::set<std::string> kClasses = {"drive", "saves", "states", "bios", "content"};
    std::set<std::string> seen;
    for (const njson::Value& e : list->arr) {
        if (!e.isObject() || !onlyKeys(e, {"base", "rel", "card", "class", "unit", "point"}, "files.shared", why)) {
            if (why->empty()) *why = "a files.shared entry is not an object";
            return false;
        }
        std::string base, rel, cls, unit = "file", point = "link";
        SharedFiles f;
        if (!readString(e, "base", &base, why, true) || !readString(e, "rel", &rel, why) ||
            !readString(e, "class", &cls, why, true) || !readString(e, "unit", &unit, why) ||
            !readString(e, "point", &point, why))
            return false;
        const std::string what = "files.shared \"" + rel + "\": ";
        if (!kClasses.count(cls)) {
            *why = what + "class \"" + cls + "\" is not drive, saves, states, bios or content";
            return false;
        }
        if (unit != "file" && unit != "folder") {
            *why = what + "unit \"" + unit + "\" is not file or folder";
            return false;
        }
        if (point != "link" && point != "none") {
            *why = what + "point \"" + point + "\" is not link or none";
            return false;
        }
        if (base != "config" && base != "share") {
            *why = what + "base \"" + base + "\" is not config or share";
            return false;
        }
        f.local = base == "config" ? home : share;
        f.link = point == "link";
        f.whole = unit == "folder";
        if (f.whole && !f.link) {   // deleted file by file where they are: a power cut would leave half a save
            *why = what + "unit folder needs point link";
            return false;
        }
        std::string folder = rel;
        const size_t star = rel.find('*');
        if (star != std::string::npos) {
            const size_t slash = rel.find_last_of('/');
            f.pattern = slash == std::string::npos ? rel : rel.substr(slash + 1);
            folder = slash == std::string::npos ? std::string() : rel.substr(0, slash);
            if (f.link || f.whole || folder.find('*') != std::string::npos || f.pattern.find('*') != f.pattern.rfind('*')) {
                *why = what + "one '*', in the last name, and only with point none and unit file";
                return false;
            }
        }
        if ((!folder.empty() && !validRelative(folder)) || (!f.pattern.empty() && !validRelative(f.pattern))) {
            *why = what + "is not a path inside its base";
            return false;
        }
        // The program's own settings folder stays: the session gives it a view of its own (LaunchViews.cpp).
        if (folder.empty() && f.link && base == "config") {
            *why = what + "the config folder itself cannot be a link";
            return false;
        }
        f.card = folder;
        if (e.find("card")) {
            if (!readString(e, "card", &f.card, why)) return false;
            if (!f.card.empty() && (!validRelative(f.card) || f.card.find('*') != std::string::npos)) {
                *why = what + "card \"" + f.card + "\" is not a path inside the emulator's folder";
                return false;
            }
        }
        if (!folder.empty()) f.local += "/" + folder;
        if (f.link && f.card.empty() && !e.find("card")) {
            *why = what + "a link to the card's folder itself says so with card \"\"";
            return false;
        }
        if (!seen.insert(f.local + "\n" + f.pattern).second) {
            *why = what + "is there twice";
            return false;
        }
        out->shared.push_back(std::move(f));
    }
    return true;
}

// The picture Applications shows (CU-APP-ICONS): a PNG in the image, or for a user's definition in its
// own folder too. One that breaks the rule refuses a definition of the image's; a user's keeps working
// without its picture.
bool parseIcon(const njson::Value& v, Origin origin, const std::string& defId, const std::string& userDir,
               Definition* out, std::string* why) {
    const std::string own = origin == Origin::User && !userDir.empty() ? userDir + "/" + defId + "/" : std::string();
    if (v.isString() && validPath(v.str, false) && endsWith(v.str, ".png") &&
        (startsWith(v.str, "/usr/") || (!own.empty() && startsWith(v.str, own)))) {
        out->icon = v.str;
        return true;
    }
    *why = "icon is not the path of a .png file under /usr/" + (own.empty() ? std::string() : " or " + own);
    if (origin == Origin::Image) return false;
    out->notes.push_back(*why + ", left out");
    why->clear();
    return true;
}

}  // namespace

bool knownPlaceholder(const std::string& name) {
    static const std::set<std::string> kNames = {"file.path", "file.dir", "file.name", "file.stem", "file.content",
                                                 "core.path", "home", "config", "append", "card"};
    return kNames.count(name) > 0;
}

const char* kindName(Kind kind) {
    switch (kind) {
        case Kind::RetroArch: return "retroarch";
        case Kind::Standalone: return "standalone";
        case Kind::Port: return "port";
        case Kind::App: return "app";
    }
    return "standalone";
}

namespace {

// The top-level keys the schema and the plans it names have. Any other in a user definition is a typing
// mistake its author gets told of.
bool knownTopKey(const std::string& key) {
    static const std::set<std::string> kKeys = {
        "schema", "id", "name", "kind", "browser", "icon", "packages", "systems", "extensions", "cores", "config",
        "game_list", "bios", "devices", "launch", "defaults", "core_options", "notes",
        // Other plans' (the schema's description), and one older images had.
        "files", "storage", "actions", "provision", "players", "folders"};
    return kKeys.count(key) > 0;
}

// Why Linux cannot start a definition; "" when it can.
std::string cannotStart(const Definition& def, const std::string& root) {
    if (def.launch.empty()) return "it has no launch.linux entry";
    if (installed(def, root)) return std::string();
    return "its program " + def.launch[0].argv[0] + " is not there, or not executable (chmod +x)";
}

}  // namespace

bool parse(const std::string& text, Origin origin, Definition* out, std::string* error, const std::string& userDir) {
    *out = Definition();
    out->origin = origin;
    std::string why;
    auto fail = [&](const std::string& w) {
        *error = w;
        return false;
    };
    if (text.size() > kMaxFileBytes) return fail("larger than " + std::to_string(kMaxFileBytes) + " bytes");
    njson::Value root;
    if (!njson::parse(text, &root) || !root.isObject()) return fail("not a JSON object");
    const njson::Value* schema = root.find("schema");
    if (!schema || !schema->isNumber() || schema->asInt(-1) != kSchema)
        return fail("'schema' is not " + std::to_string(kSchema));
    if (!readString(root, "id", &out->id, &why, true)) return fail(why);
    if (!validId(out->id)) return fail("id \"" + out->id + "\" is not [a-z0-9][a-z0-9-]*");
    if (origin == Origin::User)
        for (const auto& kv : root.obj)
            if (!knownTopKey(kv.first)) out->notes.push_back("unknown key \"" + kv.first + "\", not read");
    if (!readString(root, "name", &out->name, &why, true)) return fail(why);
    if (out->name.empty() || out->name.size() > 64) return fail("name is empty or longer than 64 bytes");

    std::string kind;
    if (!readString(root, "kind", &kind, &why, true)) return fail(why);
    if (kind == "retroarch") out->kind = Kind::RetroArch;
    else if (kind == "standalone") out->kind = Kind::Standalone;
    else if (kind == "port") out->kind = Kind::Port;
    else if (kind == "app") out->kind = Kind::App;
    else return fail("kind \"" + kind + "\" is not retroarch, standalone, port or app");

    if (const njson::Value* b = root.find("browser")) {
        if (!b->isBool()) return fail("'browser' is not true or false");
        out->browser = b->b;
        if (out->browser && out->kind != Kind::App) return fail("only a definition of kind app is a browser");
    }
    if (const njson::Value* icon = root.find("icon"))
        if (!parseIcon(*icon, origin, out->id, userDir, out, &why)) return fail(why);

    if (!readStrings(root, "packages", &out->packages, &why, 16)) return fail(why);
    for (const std::string& p : out->packages)
        if (!validPackage(p)) return fail("package \"" + p + "\" is not a package name");
    if (!readStrings(root, "systems", &out->systems, &why)) return fail(why);
    for (auto& s : out->systems) {
        s = lower(s);
        if (!validSystem(s)) return fail("system \"" + s + "\" is not an ES-DE folder name");
    }

    if (const njson::Value* ex = root.find("extensions")) {
        if (ex->isString()) {
            if (ex->str != "core_info") return fail("extensions is a list, or \"core_info\" for a RetroArch definition");
            if (out->kind != Kind::RetroArch) return fail("only a RetroArch definition reads its cores' info files");
            out->extensionsFromCoreInfo = true;
        } else {
            std::vector<std::string> raw;
            if (!readStrings(root, "extensions", &raw, &why)) return fail(why);
            if (!readExtensions(raw, &out->extensions, &why)) return fail(why);
        }
    }
    if (const njson::Value* cores = root.find("cores")) {
        if (!cores->isObject() || !onlyKeys(*cores, {"dir", "info_dir"}, "cores", &why))
            return fail(why.empty() ? "cores is not an object" : why);
        if (!readString(*cores, "dir", &out->coreDir, &why) || !readString(*cores, "info_dir", &out->coreInfoDir, &why))
            return fail(why);
        for (const std::string* p : {&out->coreDir, &out->coreInfoDir})
            if (!p->empty() && (!validPath(*p, false) || p->find_first_of("{}") != std::string::npos))
                return fail("cores: \"" + *p + "\" is not an absolute path with no placeholder");
    }
    if (out->kind == Kind::RetroArch && out->coreDir.empty()) return fail("a RetroArch definition needs cores.dir");
    if (out->extensionsFromCoreInfo && out->coreInfoDir.empty())
        return fail("extensions \"core_info\" needs cores.info_dir");

    if (const njson::Value* cfg = root.find("config")) {
        if (!cfg->isObject() || !onlyKeys(*cfg, {"home", "main"}, "config", &why))
            return fail(why.empty() ? "config is not an object" : why);
        if (!readString(*cfg, "home", &out->configHome, &why) || !readString(*cfg, "main", &out->configMain, &why))
            return fail(why);
        for (const std::string* p : {&out->configHome, &out->configMain})
            if (!p->empty() && (!validPath(*p, false) || p->find_first_of("{}") != std::string::npos))
                return fail("config: \"" + *p + "\" is not an absolute path with no placeholder");
    }
    if (!readString(root, "game_list", &out->gameList, &why)) return fail(why);
    if (!out->gameList.empty()) {
        if (out->gameList != "scummvm_ini") return fail("game_list \"" + out->gameList + "\" is not scummvm_ini");
        if (out->configMain.empty()) return fail("game_list scummvm_ini reads config.main, which is missing");
    }
    if (const njson::Value* b = root.find("bios"))
        if (!parseBios(*b, origin, &out->bios, &out->notes, &why)) return fail(why);
    if (!parseSharedFiles(root, origin, out, &why)) return fail(why);
    if (const njson::Value* d = root.find("devices")) {
        if (!d->isObject() || !onlyKeys(*d, {"families", "not_families", "min_ram_mb"}, "devices", &why))
            return fail(why.empty() ? "devices is not an object" : why);
        if (!readStrings(*d, "families", &out->devices.families, &why, 64) ||
            !readStrings(*d, "not_families", &out->devices.notFamilies, &why, 64))
            return fail(why);
        for (auto* list : {&out->devices.families, &out->devices.notFamilies})
            for (auto& fam : *list) fam = lower(fam);
        if (const njson::Value* r = d->find("min_ram_mb")) {
            const int mb = r->asInt(-1);
            if (!r->isNumber() || mb < 0 || mb > 1 << 20) return fail("devices.min_ram_mb is not a size in MiB");
            out->devices.minRamMb = mb;
        }
    }

    const njson::Value* launch = root.find("launch");
    const njson::Value* linuxList = launch && launch->isObject() ? launch->find("linux") : nullptr;
    if (launch && !launch->isObject()) return fail("launch is not an object");
    if (linuxList) {   // not "linux": GNU modes predefine it as a macro
        if (!linuxList->isArray() || linuxList->arr.empty() || linuxList->arr.size() > kMaxEntries)
            return fail("launch.linux is not a list of 1 to " + std::to_string(kMaxEntries) + " entries");
        std::set<std::string> ids;
        bool frontend = false;
        for (const njson::Value& e : linuxList->arr) {
            LinuxLaunch entry;
            if (!parseEntry(e, origin, out->id, userDir, out->browser, &entry, &why)) return fail(why);
            if (!ids.insert(entry.id).second) return fail("launch.linux id \"" + entry.id + "\" is there twice");
            if (entry.frontendLibretro) {
                if (frontend) return fail("two launch.linux entries are the libretro frontend");
                if (out->kind != Kind::RetroArch) return fail("only a RetroArch definition is the libretro frontend");
                frontend = true;
            }
            out->launch.push_back(std::move(entry));
        }
    }
    // A definition Linux runs names what it opens; one with no Linux entry is Android's alone.
    if (!out->launch.empty() && out->systems.empty()) {
        bool any = false;
        for (const LinuxLaunch& e : out->launch) any = any || !e.systems.empty();
        if (!any && out->kind != Kind::App) return fail("no systems: the definition opens nothing");
    }
    return true;
}

LoadResult load(const LoadOptions& options) {
    LoadResult result;
    std::set<std::string> ids;
    auto addNotes = [&](const Definition& def) {
        for (const std::string& note : def.notes) result.notes.push_back(def.file + ": " + note);
    };
    // A package another definition already stands for would start that one (byPackage), never this.
    auto dropTakenPackages = [&](Definition* def) {
        std::vector<std::string> kept;
        for (const std::string& p : def->packages) {
            const Definition* has = byPackage(result.defs, p);
            if (!has || has->id == def->id)
                kept.push_back(p);
            else
                def->notes.push_back("package \"" + p + "\" is already \"" + has->id + "\"'s, left out");
        }
        def->packages = std::move(kept);
    };
    auto readDir = [&](const std::string& dir, Origin origin) {
        if (dir.empty()) return;
        const std::string path = options.root + dir;
        DIR* d = opendir(path.c_str());
        if (!d) return;
        std::vector<std::string> names;
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.empty() || n[0] == '.' || !endsWith(lower(n), ".json")) continue;
            names.push_back(n);
        }
        closedir(d);
        std::sort(names.begin(), names.end());
        if (names.size() > kMaxFilesPerDir) {
            result.errors.push_back(dir + ": more than " + std::to_string(kMaxFilesPerDir) + " files; the rest left out");
            names.resize(kMaxFilesPerDir);
        }
        for (const std::string& n : names) {
            const std::string file = dir + "/" + n;
            std::string text, error;
            if (!readSmall(path + "/" + n, kMaxFileBytes, &text)) {
                result.errors.push_back(file + ": cannot be read, or larger than " + std::to_string(kMaxFileBytes) +
                                        " bytes");
                continue;
            }
            if (origin == Origin::User && options.readable && !options.readable(text, &error)) {
                result.errors.push_back(file + ": " + error);
                continue;
            }
            Definition def;
            if (!parse(text, origin, &def, &error, origin == Origin::User ? dir : std::string())) {
                result.errors.push_back(file + ": " + error);
                continue;
            }
            // S-26b: safe mode sets the ports aside, wherever they come from.
            if (options.safeMode && def.kind == Kind::Port) continue;
            def.file = file;
            // thimsy-session finds a launch's definition by this name: under another, no game would start.
            if (origin == Origin::User && n != def.id + ".json") {
                result.errors.push_back(file + ": a definition with the id \"" + def.id + "\" must be named " + def.id +
                                        ".json");
                continue;
            }
            const std::string why = origin == Origin::User ? cannotStart(def, options.root) : std::string();
            if (!ids.insert(def.id).second) {
                Definition* old = nullptr;
                for (Definition& have : result.defs)
                    if (have.id == def.id) old = &have;
                if (!old || origin != Origin::User || old->origin != Origin::Image) {
                    result.errors.push_back(file + ": id \"" + def.id + "\" is already defined");
                    continue;
                }
                bool frontend = false;
                for (const LinuxLaunch& e : old->launch) frontend = frontend || e.frontendLibretro;
                if (frontend) {
                    result.errors.push_back(file + ": \"" + def.id +
                                            "\" starts the libretro cores and cannot be replaced");
                    continue;
                }
                // A file still being made, or a program copied without its executable bit, takes no shipped
                // emulator away.
                if (!why.empty()) {
                    result.errors.push_back(file + ": " + why + "; the shipped \"" + def.id + "\" stays in use");
                    continue;
                }
                dropTakenPackages(&def);
                addNotes(def);
                def.replaces = old->file;
                for (const std::string& p : old->packages)
                    if (std::find(def.packages.begin(), def.packages.end(), p) == def.packages.end())
                        def.packages.push_back(p);
                // The same emulator, built by the user, with the same folders: its saves stay on the card.
                if (def.configHome == old->configHome) {
                    def.cardFolder = old->cardFolder;
                    def.shared = old->shared;
                }
                *old = std::move(def);
                continue;
            }
            if (origin == Origin::User) dropTakenPackages(&def);
            if (!why.empty()) def.notes.push_back(why + ", so it is not offered");
            addNotes(def);
            result.defs.push_back(std::move(def));
        }
    };
    readDir(options.imageDir, Origin::Image);
    if (!options.safeMode)
        for (const std::string& dir : options.userDirs) readDir(dir, Origin::User);
    return result;
}

const Definition* byId(const std::vector<Definition>& defs, const std::string& id) {
    if (id.empty()) return nullptr;
    for (const Definition& d : defs)
        if (d.id == id) return &d;
    return nullptr;
}

const Definition* byPackage(const std::vector<Definition>& defs, const std::string& package) {
    if (package.empty()) return nullptr;
    for (const Definition& d : defs)
        for (const std::string& p : d.packages)
            if (p == package) return &d;
    if (startsWith(package, "emu:")) return byId(defs, package.substr(4));
    return byId(defs, package);
}

const Definition* libretroFrontend(const std::vector<Definition>& defs) {
    for (const Definition& d : defs)
        for (const LinuxLaunch& e : d.launch)
            if (e.frontendLibretro) return &d;
    return nullptr;
}

bool visibleOn(const Definition& def, const DeviceFacts& facts) {
    const std::string family = lower(facts.family);
    if (!family.empty()) {
        for (const std::string& f : def.devices.notFamilies)
            if (f == family) return false;
        if (!def.devices.families.empty() &&
            std::find(def.devices.families.begin(), def.devices.families.end(), family) == def.devices.families.end())
            return false;
    }
    if (def.devices.minRamMb > 0 && facts.ramMb > 0 && facts.ramMb < def.devices.minRamMb) return false;
    return true;
}

bool installed(const Definition& def, const std::string& root) {
    if (def.launch.empty() || def.launch[0].argv.empty()) return false;
    const std::string path = root + def.launch[0].argv[0];
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 0111) != 0;
}

bool expand(const std::string& token, const std::map<std::string, std::string>& vars, std::string* out,
            std::string* error) {
    out->clear();
    size_t pos = 0;
    while (pos < token.size()) {
        const size_t open = token.find('{', pos);
        if (open == std::string::npos) {
            out->append(token, pos, std::string::npos);
            break;
        }
        const size_t close = token.find('}', open + 1);
        if (close == std::string::npos) {
            *error = "a '{' with no '}' in \"" + token + "\"";
            return false;
        }
        out->append(token, pos, open - pos);
        const std::string name = token.substr(open + 1, close - open - 1);
        auto it = vars.find(name);
        if (it == vars.end()) {
            *error = "no value for {" + name + "}";
            return false;
        }
        out->append(it->second);
        pos = close + 1;
    }
    return true;
}

bool argvFor(const LinuxLaunch& entry, const std::map<std::string, std::string>& vars, std::vector<std::string>* argv,
             std::string* error) {
    argv->clear();
    for (const std::string& t : entry.argv) {
        if (t == "{url}" && !vars.count("url")) continue;   // no page: the item goes (CU-BROWSER)
        std::string v;
        if (!expand(t, vars, &v, error)) return false;
        argv->push_back(v);
    }
    return !argv->empty();
}

std::string coreFileName(const LinuxLaunch& entry, const std::string& core) {
    if (entry.coreFile.empty() || core.empty()) return std::string();
    std::string out = entry.coreFile;
    const size_t at = out.find("{core}");
    if (at == std::string::npos) return std::string();
    out.replace(at, 6, core);
    return out;
}

std::string coreFromPath(const std::string& coreSo) {
    std::string name = coreSo.substr(coreSo.find_last_of('/') == std::string::npos ? 0 : coreSo.find_last_of('/') + 1);
    for (const char* suffix : {"_libretro_android.so", "_libretro.so", ".so"}) {
        if (endsWith(name, suffix)) {
            name.resize(name.size() - strlen(suffix));
            break;
        }
    }
    bool ok = !name.empty() && name.size() <= 64;
    for (char c : name) ok = ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
    return ok ? name : std::string();
}

bool coreInfoValue(const std::string& infoText, const std::string& key, std::string* value) {
    size_t pos = 0;
    while (pos < infoText.size()) {
        size_t end = infoText.find('\n', pos);
        if (end == std::string::npos) end = infoText.size();
        std::string line = infoText.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t b = 0;
        while (b < line.size() && (line[b] == ' ' || line[b] == '\t')) b++;
        if (line.compare(b, key.size(), key) != 0) continue;
        size_t eq = line.find('=', b + key.size());
        if (eq == std::string::npos) continue;
        bool onlySpace = true;
        for (size_t i = b + key.size(); i < eq; i++) onlySpace = onlySpace && (line[i] == ' ' || line[i] == '\t');
        if (!onlySpace) continue;   // supported_extensions_foo = ...
        std::string v = line.substr(eq + 1);
        size_t vb = 0;
        while (vb < v.size() && (v[vb] == ' ' || v[vb] == '\t')) vb++;
        v = v.substr(vb);
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
        *value = v;
        return true;
    }
    return false;
}

std::vector<std::string> parseCoreInfoExtensions(const std::string& infoText) {
    std::vector<std::string> out;
    std::string v;
    if (!coreInfoValue(infoText, "supported_extensions", &v)) return out;
    std::set<std::string> seen;
    size_t p = 0;
    while (p <= v.size()) {
        size_t bar = v.find('|', p);
        if (bar == std::string::npos) bar = v.size();
        std::string e = lower(v.substr(p, bar - p));
        while (!e.empty() && e.back() == ' ') e.pop_back();
        while (!e.empty() && e.front() == ' ') e.erase(0, 1);
        if (!e.empty()) {
            if (e[0] != '.') e = "." + e;
            if (validExtension(e) && seen.insert(e).second) out.push_back(e);
        }
        p = bar + 1;
    }
    return out;
}

std::vector<std::string> extensionsFor(const Definition& def, const std::string& core, const std::string& root) {
    if (def.extensionsFromCoreInfo && !core.empty() && !coreFromPath(core).empty()) {
        std::string text;
        if (readSmall(root + def.coreInfoDir + "/" + coreFromPath(core) + "_libretro.info", 1u << 20, &text))
            return parseCoreInfoExtensions(text);
        return {};
    }
    return def.extensions;
}

std::string joinExtensions(const std::vector<std::string>& exts) {
    std::string out;
    for (const std::string& e : exts) out += (out.empty() ? "" : ",") + e;
    return out;
}

bool safeModeOn(const std::string& value) {
    const std::string v = lower(value);
    return v == "1" || v == "true" || v == "on" || v == "yes";
}

}  // namespace nanoemudefs
}  // namespace android
