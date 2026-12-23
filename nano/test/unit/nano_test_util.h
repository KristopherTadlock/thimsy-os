// Shared helpers for the Nano host tests.
#pragma once

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <string>

namespace nanotest {

// The checked-in fixtures. Soong installs `data` next to the test binary, keeping the path relative
// to the module directory (<bin dir>/test/fixtures); NANO_TEST_FIXTURES overrides it for a binary
// run from somewhere else.
inline std::string fixtureDir() {
    if (const char* env = getenv("NANO_TEST_FIXTURES")) return env;
    char exe[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return "test/fixtures";
    exe[n] = '\0';
    std::string dir(exe);
    dir.resize(dir.find_last_of('/'));
    return dir + "/test/fixtures";
}

inline std::string fixture(const std::string& rel) { return fixtureDir() + "/" + rel; }

// The build repo, whose mods/ some tests hold Nano's catalogues to. THIMSY_DIR names it (every host runner
// sets it) and is taken as it is: a file missing from it then fails the test, not skips it. Without it,
// ~/thimsy when that has FILE; else "".
inline std::string buildRepo(const std::string& file) {
    if (const char* env = getenv("THIMSY_DIR"); env && *env) return env;
    const char* home = getenv("HOME");
    const std::string repo = std::string(home ? home : "") + "/thimsy";
    return access((repo + "/" + file).c_str(), R_OK) == 0 ? repo : std::string();
}

// A fresh, empty directory under $TMPDIR (or /tmp), removed by the caller if it cares. Without one the
// program ends: an empty path would put the test's files at the root of the host.
inline std::string makeTempDir(const char* tag) {
    const char* base = getenv("TMPDIR");
    std::string t = std::string(base && *base ? base : "/tmp") + "/nano_" + tag + "_XXXXXX";
    if (!mkdtemp(&t[0])) {
        perror(("mkdtemp " + t).c_str());
        abort();
    }
    return t;
}

}  // namespace nanotest
