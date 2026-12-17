// What NanoHotkeys.cpp uses of Nano's NanoOwnedFiles.h (the ownership sidecar), for building it on
// the host; the sidecar has its own host tests (test_nano_units.py ownedfiles, mameprofiles). The
// records the L3/R3 screen keys keep (ProvisionState, "<file>#l3r3") live in memory here, one store
// per sidecar path; testOwnedFiles() lets a test look at them or clear them.
#pragma once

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
    *out = f->second;
    return true;
}

inline bool recordFile(const std::string& sidecar, const FileRecord& r) {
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
