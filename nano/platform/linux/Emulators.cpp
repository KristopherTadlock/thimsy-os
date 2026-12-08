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

#include <stdlib.h>
#include <sys/stat.h>

#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "Launcher.h"
#include "NanoEmuDefs.h"
#include "NanoPlatform.h"

namespace nanolinux {

namespace {

nanoplat::SystemEmulator core(const char* system, const char* name) {
    nanoplat::SystemEmulator e;
    e.system = system;
    e.coreSo = std::string(name) + "_libretro_android.so";
    return e;
}

namespace emudefs = android::nanoemudefs;

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

void logErrors(const emudefs::LoadResult& r) {
    for (const std::string& e : r.errors) ALOGW("emulator definition refused: %s", e.c_str());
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
        return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
    }

    bool appInstalled(const std::string& package) override {
        if (package.empty()) return true;
        return runnableDefinition(defs(), package, facts_, root_) != nullptr;
    }

    std::vector<nanoplat::SystemEmulator> imageDefaults() override { return defaultEmulators(); }

    bool shippedLabelPicks() override { return false; }   // no Linux build has shipped (OA-55 Q5)

 private:
    const std::vector<emudefs::Definition>& defs() const {
        return options_.defs ? own_.defs : emulatorDefinitions().defs;
    }

    const EmulatorsOptions options_;
    emudefs::DeviceFacts facts_;
    emudefs::LoadResult own_;   // the options' own definitions (tests), else the process's
    std::string root_;
};

}  // namespace

const std::vector<nanoplat::SystemEmulator>& defaultEmulators() {
    // Keyed by the ES-DE folder names Nano's systems use; Nano's built-in systems first, in
    // kXmbSystemDefs' order (PSP has no entry: PPSSPP is a standalone, whose launch LAUNCH-NANO writes;
    // CORES moves this table into the definitions, CU-EMU-DEFS-4).
    static const std::vector<nanoplat::SystemEmulator> kTable = {
        core("nes", "mesen"),
        core("snes", "snes9x"),
        core("gb", "sameboy"),
        core("gbc", "sameboy"),
        core("gba", "mgba"),
        core("n64", "mupen64plus_next"),
        core("nds", "melondsds"),
        core("genesis", "genesis_plus_gx"),
        core("mastersystem", "genesis_plus_gx"),
        core("gamegear", "genesis_plus_gx"),
        core("psx", "pcsx_rearmed"),
        core("dreamcast", "flycast"),
        core("ngpc", "mednafen_ngp"),
        core("pico8", "fake08"),
        // Other systems a card's systems.json can name, with a core the image ships.
        core("megadrive", "genesis_plus_gx"),
        core("segacd", "genesis_plus_gx"),
        core("sega32x", "picodrive"),
        core("ngp", "mednafen_ngp"),
        core("pcengine", "mednafen_pce_fast"),
        core("atari2600", "stella"),
        core("atari5200", "a5200"),
        core("atari7800", "prosystem"),
        core("atarilynx", "mednafen_lynx"),
        core("colecovision", "gearcoleco"),
        core("msx", "bluemsx"),
        core("virtualboy", "mednafen_vb"),
        core("wonderswan", "mednafen_wswan"),
        core("wonderswancolor", "mednafen_wswan"),
        core("3do", "opera"),
        core("saturn", "yabasanshiro"),
        core("fbneo", "fbneo"),
        core("arcade", "mamearcade"),
        core("mame", "mame2003_plus"),
    };
    return kTable;
}

const char kUserDefinitionsDir[] = "/storage/.config/thimsy/emulators";

const emudefs::LoadResult& emulatorDefinitions() {
    static emudefs::LoadResult result;
    static std::once_flag once;
    std::call_once(once, []() {
        emudefs::LoadOptions o;
        o.userDirs = {kUserDefinitionsDir};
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

std::unique_ptr<nanoplat::Emulators> makeEmulators(EmulatorsOptions options) {
    return std::unique_ptr<nanoplat::Emulators>(new LinuxEmulators(std::move(options)));
}

}  // namespace nanolinux
