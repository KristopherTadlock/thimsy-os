// What NanoHotkeys.cpp uses of Nano's NanoRaConfig.h, for building it on the host. A test may put
// RetroArch's default config folder and the lock elsewhere, and names the config RetroArch's
// launches pass in the test.ra_launch_config property (unset: the default one). D1's MAME migration
// (arcade_controls_plan.md §6.3) has its own host test (test_nano_units.py mameprofiles): here it
// finds no file and does nothing. W40-D2d's core options file is the one in the default config
// folder (the real choice, from the config's own folder settings, is NanoRaConfig_test's), and its
// folders are made as plain folders.
#pragma once

#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>

namespace android {
namespace nanora {
inline char kRaDefCfgDir[512] = "/storage/emulated/0/Android/data/com.retroarch.aarch64/files";
inline char kRaConfigLock[512] = "/data/system/gammaos-hotkeys.lock";
inline char kMultitapLock[512] = "/data/system/gammaos-multitap.lock";
inline constexpr const char* kRaDirProp = "persist.gammaos.retroarch.dir";
inline constexpr const char* kRaDefSd = "/storage/emulated/0/RetroArch";
inline constexpr const char* kRaDefCfgRaw = "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
inline std::string raLaunchConfigNow(const std::string&, std::string*) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("test.ra_launch_config", v, "");
    return v[0] ? std::string(v) : std::string(kRaDefCfgDir) + "/retroarch.cfg";
}
inline std::string raRawPath(const std::string& p) { return p; }

struct MameMigration {
    std::string defaultCfg, launchCfg, defaultDir, sidecar;
    bool retroarchRunning = false;
    std::function<std::string(const std::string&)> raw;
};
enum class MameMigrated : uint8_t { kDone, kAlreadyDone, kRetroArchRuns, kNoFile, kFailed };
inline MameMigrated migrateMameProfiles(const MameMigration&, std::vector<std::string>*) { return MameMigrated::kNoFile; }

// RetroArch's menu on L1 + R1 + Start + Select, once: its test is NanoRaConfig_test. Here it only notes the
// configs it is asked for.
enum class RaMenu : uint8_t { kSet, kKept, kAlreadyDone, kNoFile, kWaits };
inline std::vector<std::string>& testMenuCombo() {
    static std::vector<std::string> v;
    return v;
}
inline RaMenu raMenuComboOnce(const std::string& cfg, const std::string&,
                              const std::function<std::string(const std::string&)>&, bool nanosSeven) {
    testMenuCombo().push_back(cfg + (nanosSeven ? " 7" : ""));
    return RaMenu::kNoFile;
}

struct CoreOptions {
    std::string library;
    std::vector<std::pair<std::string, std::string>> options;
};
inline std::vector<std::string> coreOptFiles(const std::vector<std::string>& configs, const std::string& defaultDir,
                                             const std::string& library,
                                             const std::function<std::string(const std::string&)>& raw) {
    std::vector<std::string> out;
    for (const std::string& c : configs) {
        if (c.empty()) continue;
        const std::string opt = (raw ? raw(defaultDir) : defaultDir) + "/" + library + "/" + library + ".opt";
        if (std::find(out.begin(), out.end(), opt) == out.end()) out.push_back(opt);
    }
    return out;
}
// The two writers Nano's shader placement uses (owner54-6), as plain file calls: the folder made when its parent
// is there; the file written when `may` says yes.
inline int raMakeDirLike(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode) ? 0 : ENOTDIR;
    return mkdir(path.c_str(), 0771) == 0 ? 0 : errno;
}
inline int raEditFile(const std::string&, const std::function<bool(std::string*)>&) { return ENOENT; }
inline int raReplaceFile(const std::string& path, const std::string& text,
                         const std::function<bool(bool exists, const std::string& current)>& may) {
    struct stat st;
    const bool exists = lstat(path.c_str(), &st) == 0;
    if (!may(exists, std::string())) return ECANCELED;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return errno;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return fclose(f) == 0 && ok ? 0 : EIO;
}
// The provisioning lock, polled (the real one has its own test, test_padmerge56_fix_r5_prov.py).
inline bool raLockWithin(int fd, int waitMs) {
    for (int ms = 0;; ms += 20) {
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) return true;
        if (ms >= waitMs) return false;
        usleep(20000);
    }
}
// The per-game multitap writer (padmerge56 Q12) has its own host test; here it does nothing, unless a
// test sets testMultitap (one pass of the writer).
struct Multitap {
    std::string raConfig, sidecar, defaultCfgDir;
    bool retroarchRunning = false;
    int maxFiles = 0, maxMs = 0;
    std::function<std::string(const std::string&)> raw;
};
enum class MultitapRan : uint8_t { kDone, kFailed, kNoTable, kPart };
inline std::function<MultitapRan(const Multitap&)>& testMultitap() {
    static std::function<MultitapRan(const Multitap&)> f;
    return f;
}
inline MultitapRan writeMultitapOnce(const Multitap& m, int* written, std::string*) {
    if (written) *written = 0;
    return testMultitap() ? testMultitap()(m) : MultitapRan::kDone;
}
}  // namespace nanora
}  // namespace android
