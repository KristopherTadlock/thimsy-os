// What the copy engine uses of Nano's NanoScraper.h, for building it on the host.
#pragma once

#include <string.h>

#include <string>

namespace android {
namespace nanoscraper {

// /storage/<volume> or /mnt/media_rw/<volume>: never made by a mkdir (NanoScraper.h's).
inline bool isVolumeRoot(const std::string& p) {
    for (const char* pre : {"/storage/", "/mnt/media_rw/"}) {
        const size_t n = strlen(pre);
        if (p.compare(0, n, pre) == 0 && p.find('/', n) == std::string::npos) return true;
    }
    return p == "/storage" || p == "/mnt/media_rw";
}

}  // namespace nanoscraper
}  // namespace android
