// What NanoHotkeys.cpp uses of Nano's NanoOwnedFiles.h (the ownership sidecar), for building it on
// the host; the sidecar has its own host tests (test_nano_units.py ownedfiles, mameprofiles).
#pragma once

namespace android {
namespace nanoowned {
inline constexpr const char* kOwnedFile = "/data/system/nano_pads_owned.json";
}  // namespace nanoowned
}  // namespace android
