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

// The Linux Emulators: see Emulators.h.

#define LOG_TAG "ThimsyEmulators"

#include "Emulators.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>
#include <thimsy/json.h>

#include "Launcher.h"
#include "NanoEmuDefs.h"
#include "NanoJson.h"
#include "NanoPlatform.h"

namespace nanolinux {

namespace {

namespace emudefs = android::nanoemudefs;
namespace njson = android::njson;

std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return s;
}

bool fail(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}

// [a-z0-9_.-]{1,64}: an ES-DE folder name (NanoEmuDefs' validSystem).
bool goodSystem(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
    return true;
}

// [a-z0-9_]{1,64}: a core's name as a definition writes it.
bool goodCore(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}

// A definition's file, whole, up to NanoEmuDefs' size limit.
bool readDefinitionFile(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "rbe");
    if (!f) return false;
    out->clear();
    char buf[8192];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        out->append(buf, n);
        if (out->size() > emudefs::kMaxFileBytes) {
            ok = false;
            break;
        }
    }
    if (ferror(f)) ok = false;
    fclose(f);
    return ok;
}

// A devices block, as NanoEmuDefs reads the definition's own (families lower case).
bool parseDevices(const njson::Value& v, emudefs::Devices* out, std::string* why) {
    if (!v.isObject()) return fail(why, "devices is not an object");
    for (const auto& kv : v.obj) {
        if (kv.first == "families" || kv.first == "not_families") {
            std::vector<std::string>* list = kv.first == "families" ? &out->families : &out->notFamilies;
            if (!kv.second.isArray() || kv.second.arr.size() > 64)
                return fail(why, "devices." + kv.first + " is not a list of at most 64 families");
            for (const njson::Value& f : kv.second.arr) {
                if (!f.isString() || f.str.empty()) return fail(why, "devices." + kv.first + " holds a non-family");
                list->push_back(lower(f.str));
            }
        } else if (kv.first == "min_ram_mb") {
            const int mb = kv.second.asInt(-1);
            if (!kv.second.isNumber() || mb < 0 || mb > 1 << 20)
                return fail(why, "devices.min_ram_mb is not a size in MiB");
            out->minRamMb = mb;
        } else {
            return fail(why, "devices: unknown key '" + kv.first + "'");
        }
    }
    return true;
}

// The shipped file whose defaults and core options stand for a definition: its own, or the one a user
// definition replaced. "" for a user definition of its own: those are never read.
const std::string& shippedFile(const emudefs::Definition& def) {
    return def.origin == emudefs::Origin::Image ? def.file : def.replaces;
}

// A default's devices block names this device. Stricter than visibleOn, where an unknown fact hides
// nothing: a device-specific default applies only where the facts it names are known and match, so
// a device whose family or memory is not known gets the plain default.
bool defaultApplies(const emudefs::Devices& devices, const emudefs::DeviceFacts& facts) {
    const std::string family = lower(facts.family);
    if (!devices.families.empty()) {
        bool listed = false;
        for (const std::string& f : devices.families) listed = listed || f == family;
        if (family.empty() || !listed) return false;
    }
    if (!devices.notFamilies.empty()) {
        if (family.empty()) return false;
        for (const std::string& f : devices.notFamilies)
            if (f == family) return false;
    }
    if (devices.minRamMb > 0 && (facts.ramMb <= 0 || facts.ramMb < devices.minRamMb)) return false;
    return true;
}

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

void logErrors(const emudefs::LoadResult& r) {
    for (const std::string& e : r.errors) ALOGW("emulator definition refused: %s", e.c_str());
    for (const std::string& n : r.notes) ALOGW("emulator definition: %s", n.c_str());
}

class LinuxEmulators : public nanoplat::Emulators {
 public:
    explicit LinuxEmulators(EmulatorsOptions options) : options_(std::move(options)) {
        facts_ = options_.facts ? *options_.facts : deviceFacts();
        if (options_.defs) {
            own_ = emudefs::load(*options_.defs);
            logErrors(own_);
            root_ = options_.defs->root;
        }
    }

    bool coreInstalled(const std::string& coreSo) override {
        if (coreSo.empty()) return true;
        const std::string name = launcher::coreName(coreSo);
        if (name.empty()) return false;
        struct stat st;
        const std::string path = options_.coreDir + "/" + name + "_libretro.so";
        if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) return false;
        // OA-22: a core whose definition does not show this device is not there (CU-CORES-5).
        return !coreHiddenOn(defs(), coreSo, facts_);
    }

    bool appInstalled(const std::string& package) override {
        if (package.empty()) return true;
        return runnableDefinition(defs(), package, facts_, root_) != nullptr;
    }

    // No package list here: a runnable definition is what makes a standalone ready to pick. A list
    // that is there all the same is not ours (/data is on the storage partition), and says nothing.
    bool catalogAppReady(const std::string& package, bool /*inPackageList*/) override {
        return appInstalled(package);
    }

    bool choicesReady() override { return !defs().empty(); }   // read once, at the first question

    std::vector<nanoplat::SystemEmulator> imageDefaults() override {
        std::lock_guard<std::mutex> lock(defaultsMu_);
        if (!defaultsRead_) {
            defaults_ = imageDefaultsFor(defs(), facts_, root_);
            defaultsRead_ = true;
            if (defaults_.empty())
                ALOGE("no image emulator definition names a default emulator: Nano falls back to its built-in defaults");
            else
                ALOGI("image default emulators: %zu systems", defaults_.size());
        }
        return defaults_;
    }

    bool shippedLabelPicks() override { return false; }   // no Linux build has shipped (OA-55 Q5)

    std::vector<nanoplat::CoreOptions> coreOptions() override { return coreOptionsFor(defs(), facts_, root_); }

    std::optional<std::vector<nanoplat::PadActionApp>> padActionApps() override {
        return padActionAppsFor(defs(), facts_, root_);
    }

    std::optional<std::vector<nanoplat::ListedApp>> applications() override {
        return applicationsFor(defs(), facts_, root_);
    }

    std::vector<nanoplat::PlatformSystem> platformSystems() override {
        return platformSystemsFor(defs(), facts_, root_);
    }

    std::vector<nanoplat::OwnEmulator> ownEmulators() override { return ownEmulatorsFor(defs(), facts_, root_); }

    bool listsBrowsers() override { return true; }   // CU-BROWSER: from the definitions, below
    std::optional<std::vector<nanoplat::BrowserApp>> browsers() override {
        return browsersFor(defs(), facts_, root_);
    }

 private:
    const std::vector<emudefs::Definition>& defs() const {
        return options_.defs ? own_.defs : emulatorDefinitions().defs;
    }

    const EmulatorsOptions options_;
    emudefs::DeviceFacts facts_;
    emudefs::LoadResult own_;   // the options' own definitions (tests), else the process's
    std::string root_;
    std::mutex defaultsMu_;
    bool defaultsRead_ = false;   // imageDefaults reads the definitions' files once
    std::vector<nanoplat::SystemEmulator> defaults_;
};

}  // namespace

bool parseImageDefaults(const std::string& text, emudefs::Kind kind, std::vector<ImageDefault>* out,
                        std::string* error) {
    out->clear();
    njson::Value root;
    if (!njson::parse(text, &root) || !root.isObject()) return fail(error, "not a JSON object");
    const njson::Value* list = root.find("defaults");
    if (!list) return true;
    if (!list->isArray() || list->arr.size() > kMaxImageDefaults)
        return fail(error, "defaults is not a list of at most " + std::to_string(kMaxImageDefaults) + " entries");
    for (const njson::Value& e : list->arr) {
        if (!e.isObject()) return fail(error, "a defaults entry is not an object");
        ImageDefault d;
        for (const auto& kv : e.obj) {
            if (kv.first == "system" || kv.first == "core") {
                if (!kv.second.isString()) return fail(error, "defaults: '" + kv.first + "' is not a string");
                (kv.first == "system" ? d.system : d.core) = kv.second.str;
            } else if (kv.first == "devices") {
                std::string why;
                if (!parseDevices(kv.second, &d.devices, &why)) return fail(error, "defaults: " + why);
                d.hasDevices = true;
            } else {
                return fail(error, "defaults: unknown key '" + kv.first + "'");
            }
        }
        d.system = lower(d.system);
        if (!goodSystem(d.system))
            return fail(error, "defaults: system \"" + d.system + "\" is not an ES-DE folder name");
        if (kind == emudefs::Kind::RetroArch) {
            if (!goodCore(d.core))
                return fail(error, "defaults: " + d.system + "'s core \"" + d.core + "\" is not a core's name");
        } else if (!d.core.empty()) {
            return fail(error, "defaults: only a RetroArch definition's default names a core (" + d.system + ")");
        }
        out->push_back(std::move(d));
    }
    return true;
}

std::vector<nanoplat::SystemEmulator> imageDefaultsFor(const std::vector<emudefs::Definition>& defs,
                                                       const emudefs::DeviceFacts& facts, const std::string& root) {
    // parity-03: a default counts only when its emulator is installed on this image. A core
    // default needs the core file in its definition's core folder (and the core not hidden on
    // this device); a standalone default needs its program installed. Among a system's
    // installed candidates: a device-specific default before a plain one, then RetroArch's
    // definition (the light defaults, CU-CORES-2) before another, then definition file order
    // (the order `defs` is loaded in, by file name). A system with no installed candidate gets
    // no default, so the first run disables it on this device instead of listing games that
    // cannot start.
    struct Pick {
        nanoplat::SystemEmulator emulator;
        bool specific = false;    // its default had a devices block
        bool retroarch = false;   // RetroArch's own definition, not a standalone's or a core's
    };
    std::vector<std::string> order;
    std::map<std::string, Pick> picks;
    for (const emudefs::Definition& def : defs) {
        const std::string& shipped = shippedFile(def);
        if (shipped.empty() || !emudefs::visibleOn(def, facts)) continue;
        std::string text, error;
        if (!readDefinitionFile(root + shipped, &text)) {
            ALOGW("%s: cannot be read again for its defaults", shipped.c_str());
            continue;
        }
        std::vector<ImageDefault> list;
        if (!parseImageDefaults(text, def.kind, &list, &error)) {
            ALOGW("%s: defaults refused: %s", shipped.c_str(), error.c_str());
            continue;
        }
        for (const ImageDefault& d : list) {
            if (d.hasDevices && !defaultApplies(d.devices, facts)) continue;
            Pick p;
            p.emulator.system = d.system;
            p.specific = d.hasDevices;
            p.retroarch = def.id == "retroarch";
            if (!d.core.empty()) {
                p.emulator.coreSo = d.core + "_libretro_android.so";
                if (coreHiddenOn(defs, p.emulator.coreSo, facts)) continue;
                if (def.coreDir.empty()) continue;   // no core folder: nowhere the core could be
                struct stat st;
                const std::string so = root + def.coreDir + "/" + d.core + "_libretro.so";
                if (stat(so.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) continue;
            } else {
                if (!emudefs::installed(def, root)) continue;
                p.emulator.package = def.packages.empty() ? "emu:" + def.id : def.packages[0];
            }
            auto it = picks.find(d.system);
            if (it == picks.end()) {
                order.push_back(d.system);
                picks.emplace(d.system, std::move(p));
            } else if (p.specific != it->second.specific ? p.specific
                       : p.retroarch != it->second.retroarch ? p.retroarch : false) {
                it->second = std::move(p);
            }
        }
    }
    std::vector<nanoplat::SystemEmulator> out;
    out.reserve(order.size());
    for (const std::string& s : order) out.push_back(picks[s].emulator);
    return out;
}

bool parseCoreOptions(const std::string& text, emudefs::Kind kind, std::vector<CoreOptionsEntry>* out,
                      std::string* error) {
    out->clear();
    njson::Value root;
    if (!njson::parse(text, &root) || !root.isObject()) return fail(error, "not a JSON object");
    const njson::Value* list = root.find("core_options");
    if (!list) return true;
    (void)kind;   // any kind may carry the list; only a launch entry that names a core uses it
    if (!list->isArray() || list->arr.size() > kMaxCoreOptionEntries)
        return fail(error, "core_options is not a list of at most " + std::to_string(kMaxCoreOptionEntries) + " entries");
    for (const njson::Value& e : list->arr) {
        if (!e.isObject()) return fail(error, "a core_options entry is not an object");
        CoreOptionsEntry c;
        bool hasOptions = false;
        for (const auto& kv : e.obj) {
            if (kv.first == "devices") {
                std::string why;
                if (!parseDevices(kv.second, &c.devices, &why)) return fail(error, "core_options: " + why);
                c.hasDevices = true;
            } else if (kv.first == "options") {
                if (!kv.second.isObject() || kv.second.obj.size() > kMaxCoreOptionsPerEntry)
                    return fail(error, "core_options: options is not an object of at most " +
                                           std::to_string(kMaxCoreOptionsPerEntry) + " values");
                for (const auto& o : kv.second.obj) {
                    bool goodKey = !o.first.empty() && o.first.size() <= 128;
                    for (char ch : o.first)
                        goodKey = goodKey && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                                              (ch >= '0' && ch <= '9') || ch == '_');
                    if (!goodKey) return fail(error, "core_options: \"" + o.first + "\" is not an option's name");
                    if (!o.second.isString()) return fail(error, "core_options: " + o.first + " is not a string");
                    for (unsigned char ch : o.second.str)
                        if (ch < 0x20 || ch == '"')
                            return fail(error, "core_options: " + o.first + "'s value holds a quote or a control character");
                    c.options.emplace_back(o.first, o.second.str);
                }
                hasOptions = true;
            } else {
                return fail(error, "core_options: unknown key '" + kv.first + "'");
            }
        }
        if (!hasOptions) return fail(error, "core_options: an entry has no options");
        out->push_back(std::move(c));
    }
    return true;
}

std::vector<nanoplat::CoreOptions> coreOptionsFor(const std::vector<emudefs::Definition>& defs,
                                                  const emudefs::DeviceFacts& facts, const std::string& root) {
    std::vector<nanoplat::CoreOptions> out;
    std::map<std::string, size_t> byCore;   // a core's name -> its place in out
    for (const emudefs::Definition& def : defs) {
        const std::string& shipped = shippedFile(def);
        if (shipped.empty() || !emudefs::visibleOn(def, facts)) continue;
        std::string text, error;
        if (!readDefinitionFile(root + shipped, &text)) {
            ALOGW("%s: cannot be read again for its core options", shipped.c_str());
            continue;
        }
        std::vector<CoreOptionsEntry> list;
        if (!parseCoreOptions(text, def.kind, &list, &error)) {
            ALOGW("%s: core options refused: %s", shipped.c_str(), error.c_str());
            continue;
        }
        std::vector<std::pair<std::string, std::string>> options;
        for (const CoreOptionsEntry& e : list) {
            if (e.hasDevices && !defaultApplies(e.devices, facts)) continue;
            options.insert(options.end(), e.options.begin(), e.options.end());
        }
        if (options.empty()) continue;
        for (const emudefs::LinuxLaunch& launch : def.launch) {
            if (!goodCore(launch.core)) continue;
            struct stat st;
            const std::string so = root + def.coreDir + "/" + launch.core + "_libretro.so";
            if (stat(so.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;   // not on this image
            auto at = byCore.find(launch.core);
            if (at == byCore.end()) {
                std::string info, library;
                if (!readDefinitionFile(root + def.coreInfoDir + "/" + launch.core + "_libretro.info", &info) ||
                    !emudefs::coreInfoValue(info, "corename", &library) || library.empty()) {
                    ALOGW("%s: no corename in its info file: its core options are left out", launch.core.c_str());
                    continue;
                }
                at = byCore.emplace(launch.core, out.size()).first;
                out.push_back(nanoplat::CoreOptions{library, {}});
            }
            nanoplat::CoreOptions& c = out[at->second];
            for (const auto& kv : options) {
                bool have = false;
                for (const auto& h : c.options) have = have || h.first == kv.first;
                if (!have) c.options.push_back(kv);
            }
        }
    }
    return out;
}

bool coreHiddenOn(const std::vector<emudefs::Definition>& defs, const std::string& coreSo,
                  const emudefs::DeviceFacts& facts) {
    const std::string name = lower(launcher::coreName(coreSo));
    if (name.empty()) return false;
    bool named = false;
    for (const emudefs::Definition& def : defs) {
        if (def.origin != emudefs::Origin::Image) continue;
        for (const emudefs::LinuxLaunch& e : def.launch) {
            if (e.core.empty() || lower(e.core) != name) continue;
            if (emudefs::visibleOn(def, facts)) return false;
            named = true;
        }
    }
    return named;
}

std::vector<nanoplat::PadActionApp> padActionAppsFor(const std::vector<emudefs::Definition>& defs,
                                                     const emudefs::DeviceFacts& facts, const std::string& root) {
    std::vector<nanoplat::PadActionApp> out;
    std::set<std::string> ports;
    const emudefs::Definition* retroarch = emudefs::libretroFrontend(defs);
    for (const emudefs::Definition& def : defs) {
        if (def.kind == emudefs::Kind::RetroArch && def.origin == emudefs::Origin::Image && &def != retroarch)
            continue;   // one core's: its games run as RetroArch's definition
        if (!emudefs::installed(def, root) || !emudefs::visibleOn(def, facts)) continue;
        out.push_back({def.id, def.name.empty() ? def.id : def.name});
        if (def.kind == emudefs::Kind::Port) ports.insert(def.id);
    }
    // PortMaster's ports and its own browser have one name: the ports' row says that it is the games'.
    // nano/ps3xmb/i18n has "PortMaster games".
    for (nanoplat::PadActionApp& p : out)
        if (ports.count(p.id) && std::any_of(out.begin(), out.end(), [&](const nanoplat::PadActionApp& o) {
                return o.id != p.id && lower(o.label) == lower(p.label);
            }))
            p.label += " games";
    std::stable_sort(out.begin(), out.end(), [](const nanoplat::PadActionApp& a, const nanoplat::PadActionApp& b) {
        return lower(a.label) < lower(b.label);
    });
    return out;
}

namespace {
bool runnableHere(const emudefs::Definition& def, const emudefs::DeviceFacts& facts, const std::string& root) {
    return emudefs::installed(def, root) && emudefs::visibleOn(def, facts);
}

// A standalone listed in Applications (parity item 19, Q6): it has a launch entry "app" that starts
// it with no content (the Launcher's pickEntry takes it for a start with no ROM).
bool startsWithoutContent(const emudefs::Definition& def) {
    for (const emudefs::LinuxLaunch& e : def.launch)
        if (e.id == "app") return true;
    return false;
}

// The definition's icon file while it is there, else "" (Nano's placeholder, with no file to look for).
std::string iconFile(const emudefs::Definition& def, const std::string& root) {
    if (def.icon.empty()) return std::string();
    const std::string path = root + def.icon;
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 ? path : std::string();
}
}  // namespace

std::vector<nanoplat::ListedApp> applicationsFor(const std::vector<emudefs::Definition>& defs,
                                                 const emudefs::DeviceFacts& facts, const std::string& root) {
    std::vector<nanoplat::ListedApp> out;
    // RetroArch starts in its own menu when no game is named (CU-ARCD-RA-MENU), and is there once: the
    // definitions of single cores (bsnes, gpsp, SwanStation) start the same program.
    const emudefs::Definition* retroarch = emudefs::libretroFrontend(defs);
    for (const emudefs::Definition& def : defs) {
        const bool listed = def.kind == emudefs::Kind::App || &def == retroarch ||
                            (def.kind == emudefs::Kind::Standalone && startsWithoutContent(def));
        if (!listed || !runnableHere(def, facts, root)) continue;
        out.push_back({def.packages.empty() ? "emu:" + def.id : def.packages[0], def.name.empty() ? def.id : def.name,
                       iconFile(def, root)});
    }
    std::stable_sort(out.begin(), out.end(), [](const nanoplat::ListedApp& a, const nanoplat::ListedApp& b) {
        return lower(a.label) < lower(b.label);
    });
    return out;
}

std::vector<nanoplat::PlatformSystem> platformSystemsFor(const std::vector<emudefs::Definition>& defs,
                                                         const emudefs::DeviceFacts& facts, const std::string& root) {
    std::vector<nanoplat::PlatformSystem> out;
    for (const emudefs::Definition& def : defs) {
        if (def.kind != emudefs::Kind::Port || !runnableHere(def, facts, root)) continue;
        bool taken = false;
        for (const auto& p : out) taken = taken || p.romDir == "ports";
        if (taken) continue;   // one ports playlist: the first port definition's
        nanoplat::PlatformSystem p;
        p.romDir = "ports";
        p.name = def.name.empty() ? def.id : def.name;
        p.shortName = "PM";
        p.folder = "/roms/ports";
        p.package = "emu:" + def.id;
        for (const std::string& e : def.extensions) p.exts += (p.exts.empty() ? "" : ",") + e;
        p.gamelist = p.folder + "/gamelist.xml";   // thimsy-portmaster's gamelist-merge.py writes it
        p.icon = iconFile(def, root);
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<nanoplat::OwnEmulator> ownEmulatorsFor(const std::vector<emudefs::Definition>& defs,
                                                   const emudefs::DeviceFacts& facts, const std::string& root) {
    std::vector<nanoplat::OwnEmulator> out;
    for (const emudefs::Definition& def : defs) {
        if (def.origin != emudefs::Origin::User || def.kind != emudefs::Kind::Standalone ||
            !runnableHere(def, facts, root))
            continue;
        std::vector<std::string> systems = def.systems;
        for (const emudefs::LinuxLaunch& e : def.launch)
            if (e.id != "app") systems.insert(systems.end(), e.systems.begin(), e.systems.end());
        std::set<std::string> listed;
        for (const std::string& system : systems) {
            if (!listed.insert(system).second) continue;
            const std::vector<std::string>* exts = &def.extensions;
            for (const emudefs::LinuxLaunch& e : def.launch) {
                if (e.id == "app" || std::find(e.systems.begin(), e.systems.end(), system) == e.systems.end()) continue;
                if (!e.extensions.empty()) exts = &e.extensions;
                break;   // the entry that starts this system's games
            }
            out.push_back({def.name.empty() ? def.id : def.name, "emu:" + def.id, def.packages, system,
                           emudefs::joinExtensions(*exts)});
        }
    }
    return out;
}

std::vector<nanoplat::BrowserApp> browsersFor(const std::vector<emudefs::Definition>& defs,
                                              const emudefs::DeviceFacts& facts, const std::string& root) {
    std::vector<nanoplat::BrowserApp> out;
    for (const emudefs::Definition& def : defs) {
        if (!def.browser || def.launch.empty() || !runnableHere(def, facts, root)) continue;
        const std::string pkg = "emu:" + def.id;
        out.push_back({pkg, def.name.empty() ? def.id : def.name, pkg + "/" + def.launch[0].id});
    }
    std::stable_sort(out.begin(), out.end(), [](const nanoplat::BrowserApp& a, const nanoplat::BrowserApp& b) {
        return lower(a.label) < lower(b.label);
    });
    return out;
}

const char kBrowsersFile[] = "/data/system/nano_browsers.txt";

bool publishBrowserList(const std::vector<nanoplat::BrowserApp>& browsers, const std::string& path) {
    // The parent folders (/data/system is a link into /storage on Linux): made, not assumed.
    for (size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1))
        mkdir(path.substr(0, slash).c_str(), 0755);
    std::string text;
    for (const nanoplat::BrowserApp& b : browsers) {
        // The label is a definition's name, a user's too: a '|' in it would end the field, and the
        // browser would start nothing. (NanoEmuDefs refuses a name with a line break.)
        std::string label = b.label;
        std::replace(label.begin(), label.end(), '|', ' ');
        text += b.package + "|" + label + "|" + b.component + "\n";
    }
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { ALOGW("browsers: cannot write %s", tmp.c_str()); return false; }
    const bool wrote = text.empty() || fwrite(text.data(), 1, text.size(), f) == text.size();
    if (fclose(f) != 0 || !wrote || rename(tmp.c_str(), path.c_str()) != 0) {
        ALOGW("browsers: cannot write %s", path.c_str());
        unlink(tmp.c_str());
        return false;
    }
    chmod(path.c_str(), 0644);
    char gen[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.browsers_generation", gen, "0");
    property_set("sys.gammaos.nano.browsers_generation", std::to_string(atoi(gen) + 1).c_str());
    ALOGI("browsers: %zu listed in %s", browsers.size(), path.c_str());
    return true;
}

const char kAppsListedKey[] = "sys.thimsy.apps.listed";

void publishAppsListed(nanoplat::Emulators& emulators) {
    if (const auto browsers = emulators.browsers()) {
        const char* overridePath = getenv("THIMSY_BROWSERS_FILE");
        publishBrowserList(*browsers, overridePath && *overridePath ? overridePath : kBrowsersFile);
    }
    const auto apps = emulators.applications();
    const bool listed = apps && !apps->empty();
    property_set(kAppsListedKey, listed ? "1" : "0");
    ALOGI("applications: %zu listed", apps ? apps->size() : (size_t)0);
    if (apps)
        for (const nanoplat::ListedApp& a : *apps)
            if (a.icon.empty()) ALOGW("applications: %s has no icon", a.label.c_str());
}

const char kUserDefinitionsDir[] = "/storage/.config/thimsy/emulators";

bool sessionCanRead(const std::string& text, std::string* why) {
    thimsy::json::Value doc;
    return thimsy::json::parse(text, &doc, why);
}

const emudefs::LoadResult& emulatorDefinitions() {
    static emudefs::LoadResult result;
    static std::once_flag once;
    std::call_once(once, []() {
        emudefs::LoadOptions o;
        o.userDirs = {kUserDefinitionsDir};
        o.readable = sessionCanRead;
        o.safeMode = emudefs::safeModeOn(prop(emudefs::kSafeModeKey));
        result = emudefs::load(o);
        logErrors(result);
        ALOGI("emulator definitions: %zu loaded%s", result.defs.size(),
              o.safeMode ? " (safe mode: the image's only, no ports)" : "");
    });
    return result;
}

emudefs::DeviceFacts deviceFacts() {
    static const emudefs::DeviceFacts facts = []() {
        emudefs::DeviceFacts f;
        f.family = prop("ro.thimsy.family");
        f.ramMb = atoi(prop("ro.thimsy.device.ram_mb").c_str());
        if (f.ramMb < 0) f.ramMb = 0;
        return f;
    }();
    return facts;
}

const emudefs::Definition* runnableDefinition(const std::vector<emudefs::Definition>& defs, const std::string& package,
                                              const emudefs::DeviceFacts& facts, const std::string& root) {
    const emudefs::Definition* d = emudefs::byPackage(defs, package);
    if (!d || !emudefs::installed(*d, root) || !emudefs::visibleOn(*d, facts)) return nullptr;
    return d;
}

std::string retroarchDefaultDirFor(const std::vector<emudefs::Definition>& defs, bool state) {
    const emudefs::Definition* ra = emudefs::libretroFrontend(defs);
    if (!ra || ra->configHome.empty()) return std::string();
    std::string home = ra->configHome;
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    if (home == "/") home.clear();   // not "//saves"
    return home + (state ? "/states" : "/saves");
}

std::unique_ptr<nanoplat::Emulators> makeEmulators(EmulatorsOptions options) {
    return std::unique_ptr<nanoplat::Emulators>(new LinuxEmulators(std::move(options)));
}

}  // namespace nanolinux
