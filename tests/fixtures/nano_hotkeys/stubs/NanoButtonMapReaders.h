// What NanoHotkeys.cpp uses of Nano's NanoButtonMapReaders.h (a Dolphin disc's id, for the Wii layouts'
// launch watch), for building it on the host. The readers have their own host test
// (test_nano_units.py button map readers): here no disc is read.
#pragma once

#include <string>

namespace android {
namespace bmap {
struct ReaderEnv {
    std::string root;
};
struct DolphinDisc {
    std::string id6;
    int rev = 0;
    bool isWii = false, isGc = false;
};
inline DolphinDisc dolphinDisc(const ReaderEnv&, const std::string&, const std::string&) { return DolphinDisc(); }
}  // namespace bmap
}  // namespace android
