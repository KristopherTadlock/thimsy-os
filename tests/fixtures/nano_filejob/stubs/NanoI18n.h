// What the copy engine uses of Nano's NanoI18n.h, for building it on the host: English.
#pragma once

namespace android {
inline const char* trDyn(const char* english) __attribute__((format_arg(1)));
inline const char* trDyn(const char* english) { return english; }
}  // namespace android
