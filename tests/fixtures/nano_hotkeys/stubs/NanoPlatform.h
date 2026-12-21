// What NanoHotkeysRun.cpp uses of NanoPlatform.h (the platform's part of the hotkey Host:
// running emulators, RetroArch's files, core options), for building it on the host. The
// fixture drives provisionForLaunch/provisionFile directly, so these are never called.
#pragma once

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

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
    virtual RetroArchFiles retroarchFiles() const { return {}; }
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
    std::unique_ptr<Launcher> launcher;
    std::unique_ptr<Emulators> emulators;
};

inline const Platform& get() {
    static const Platform platform;
    return platform;
}

}  // namespace nanoplat
