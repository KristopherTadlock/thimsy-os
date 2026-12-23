// What NanoHotkeysRun.cpp uses of NanoPlatform.h (the platform's part of the hotkey Host:
// running emulators, RetroArch's files, core options), for building it on the host. A fixture
// that runs the whole of nanohotkeys::provision() gets no running emulator, no core options and
// the RetroArch paths the NanoRaConfig.h stub beside this one names, as the firmware's launcher
// takes them from the real one.
#pragma once

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoRaConfig.h"

namespace nanoplat {

struct RetroArchFiles {
    bool ready = true;
    std::string defaultConfig;
    std::string defaultConfigDir;
    std::string launchConfig;
    std::function<std::string(const std::string&)> raw;
};

struct Launcher {
    virtual ~Launcher() = default;
    virtual std::set<std::string> runningEmulators() const { return {}; }
    virtual RetroArchFiles retroarchFiles() const {
        RetroArchFiles f;
        f.defaultConfigDir = android::nanora::kRaDefCfgDir;
        f.defaultConfig = f.defaultConfigDir + "/retroarch.cfg";
        f.launchConfig = android::nanora::raLaunchConfigNow(std::string(), nullptr);
        f.raw = android::nanora::raRawPath;
        return f;
    }
};

struct CoreOptions {
    std::string library;
    std::vector<std::pair<std::string, std::string>> options;
};

struct Emulators {
    virtual ~Emulators() = default;
    virtual std::vector<CoreOptions> coreOptions() { return {}; }
};

struct Platform {
    std::unique_ptr<Launcher> launcher = std::make_unique<Launcher>();
    std::unique_ptr<Emulators> emulators = std::make_unique<Emulators>();
};

inline const Platform& get() {
    static const Platform platform;
    return platform;
}

}  // namespace nanoplat
