// What the copy engine uses of Nano's NanoScraper.h, for building it on the host.
#pragma once

#include <string.h>

#include <string>

namespace android {
namespace nanoscraper {

// NanoScraper.h's own, line for line (FileJobWiring holds them equal).
inline bool isVolumeRoot(const std::string& p) {
    for (const char* pre : {"/storage/", "/mnt/media_rw/", "/mnt/shares/"}) {
        const size_t n = strlen(pre);
        if (p + "/" == pre || (p.compare(0, n, pre) == 0 && p.find('/', n) == std::string::npos)) return true;
    }
    return false;
}

}  // namespace nanoscraper
}  // namespace android
