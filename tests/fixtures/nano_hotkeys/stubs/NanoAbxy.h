// What NanoHotkeys.cpp uses of Nano's NanoAbxy.h, for building it on the host: the virtual pad's node
// test (phys "gammapad-virtual"). No such node on the host.
#pragma once

namespace nanoabxy {
inline bool isGammapadPad(int) { return false; }
}  // namespace nanoabxy
