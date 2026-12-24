// What NanoHotkeys.cpp uses of Nano's NanoOwnedFiles.h (the ownership sidecar), for building it on
// the host; the sidecar has its own host tests (test_nano_units.py ownedfiles, mameprofiles). The
// records the L3/R3 screen keys keep (ProvisionState, "<file>#l3r3") live in memory here, one store
// per sidecar path; testOwnedFiles() lets a test look at them or clear them.
#pragma once

#include <sys/stat.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace android {
namespace nanoowned {
inline constexpr const char* kOwnedFile = "/data/system/nano_pads_owned.json";

struct FileRecord {
    std::string file;
    std::string owner;
    std::vector<std::string> keys;
    std::map<std::string, std::string> values;
    std::string sha256;
};

// A stand-in for the real SHA-256 (64 lower-case hex digits, deterministic): the sidecar's own
// tests check the real one.
inline std::string sha256Hex(const std::string& data) {
    static const char* const kHex = "0123456789abcdef";
    std::string out;
    size_t h = std::hash<std::string>()(data);
    for (int i = 0; i < 64; i++) {
        out += kHex[h & 15];
        h = (h >> 4) | (h << (sizeof(size_t) * 8 - 4));
    }
    return out;
}

// sidecar -> file -> record
inline std::map<std::string, std::map<std::string, FileRecord>>& testOwnedFiles() {
    static std::map<std::string, std::map<std::string, FileRecord>> store;
    return store;
}

inline bool fileRecord(const std::string& sidecar, const std::string& file, FileRecord* out) {
    auto s = testOwnedFiles().find(sidecar);
    if (s == testOwnedFiles().end()) return false;
    auto f = s->second.find(file);
    if (f == s->second.end()) return false;
    if (f->second.sha256.size() != 64) return false;   // as the real sidecar reads it
    *out = f->second;
    return true;
}

inline bool recordFile(const std::string& sidecar, const FileRecord& r) {
    if (r.file.empty() || r.sha256.size() != 64) return false;   // as the real sidecar refuses it
    struct stat st;   // a folder where the sidecar should be: it cannot be written, as on the device
    if (stat(sidecar.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return false;
    testOwnedFiles()[sidecar][r.file] = r;
    return true;
}

inline bool forgetFile(const std::string& sidecar, const std::string& file) {
    auto s = testOwnedFiles().find(sidecar);
    if (s != testOwnedFiles().end()) s->second.erase(file);
    return true;
}
}  // namespace nanoowned
}  // namespace android
