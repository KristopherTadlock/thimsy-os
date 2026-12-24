// What NanoHotkeys.cpp uses of Nano's NanoArcadeRemap.h (Thimsy's per-game arcade remaps), for
// building it on the host: no core is an arcade core here, so nanohotkeys::arcadeRemap returns at
// once, unless a test sets testArcadeRun (what each run was given). The writer has its own host test
// (test_nano_units.py arcaderemap).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace android {
namespace nanoarcade {
inline constexpr const char* kNeoLayoutProp = "persist.gammaos.nano.neogeo_layout";
inline constexpr const char* kChoicesFile = "/data/system/nano_arcade_layouts.json";
enum class NeoLayout : uint8_t { kMini, kClassic };
enum class Choice : uint8_t { kAuto, kCoreDefault, kFightPad };
inline NeoLayout neoLayoutFrom(const std::string&) { return NeoLayout::kMini; }
inline Choice choiceFor(const std::string&, const std::string&) { return Choice::kAuto; }
struct Launch {
    std::string core, romPath, arcadeDir, raConfig, defaultCfg, defaultCfgDir;
    NeoLayout neo = NeoLayout::kMini;
    Choice choice = Choice::kAuto;
    bool retroarchRunning = false;
    std::string sidecar;
    std::function<std::string(const std::string&)> raw;
};
inline std::function<void(const Launch&)>& testArcadeRun() {
    static std::function<void(const Launch&)> f;
    return f;
}
inline std::string libraryFor(const std::string&) { return testArcadeRun() ? "library" : std::string(); }
enum class Ran : uint8_t { kNotArcade, kRetroArchRuns, kRemapsOff, kNothing, kKept, kWrote, kDeleted, kFailed };
inline Ran beforeLaunch(const Launch& l, std::string* = nullptr) {
    if (testArcadeRun()) testArcadeRun()(l);
    return Ran::kNotArcade;
}
}  // namespace nanoarcade
}  // namespace android
