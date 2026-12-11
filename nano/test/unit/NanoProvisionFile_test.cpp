// NanoProvisionFile: an emulator's settings file written by a provision rule (the hotkey profiles'
// rules, NanoHotkeys.cpp; Linux's per-launch rotation settings, W40-D2e): the ini format, the set
// rule with its starting file, the lock every provisioning run takes, and what is left alone.

#include <gtest/gtest.h>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>

#include "NanoProvisionFile.h"
#include "nano_test_fs.h"

using namespace android;
namespace prov = android::nanoprovision;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void spit(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    f << text;
}

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

}  // namespace

TEST(ProvisionFile, SetRuleChangesOnlyItsKeysInItsSection) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "scummvm.ini";
    spit(ini, "[scummvm]\nrotation_mode=0\ngfx_mode=opengl\n\n[monkey1]\nrotation_mode=180\n");
    prov::provisionFile(ini, prov::iniSetRule("scummvm", {{"rotation_mode", "270"}}));
    EXPECT_EQ("[scummvm]\nrotation_mode = 270\ngfx_mode=opengl\n\n[monkey1]\nrotation_mode=180\n", slurp(ini));
    // The same value again writes nothing (the file keeps its inode).
    struct stat before, after;
    ASSERT_EQ(0, stat(ini.c_str(), &before));
    prov::provisionFile(ini, prov::iniSetRule("scummvm", {{"rotation_mode", "270"}}));
    ASSERT_EQ(0, stat(ini.c_str(), &after));
    EXPECT_EQ(before.st_ino, after.st_ino);
}

TEST(ProvisionFile, SetRuleAddsAMissingSectionAndMakesAMissingFile) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "a.ini";
    spit(ini, "[Graphics]\nX = 1\n");
    prov::provisionFile(ini, prov::iniSetRule("Other", {{"K", "v"}}));
    EXPECT_EQ("[Graphics]\nX = 1\n[Other]\nK = v\n", slurp(ini));
    const std::string fresh = dir / "b.ini";
    prov::provisionFile(fresh, prov::iniSetRule("scummvm", {{"rotation_mode", "90"}}));
    EXPECT_EQ("[scummvm]\nrotation_mode = 90\n", slurp(fresh));
    // A missing folder is the emulator's to make: nothing is written.
    prov::provisionFile(dir / "none/c.ini", prov::iniSetRule("s", {{"k", "v"}}));
    EXPECT_FALSE(exists(dir / "none"));
}

TEST(ProvisionFile, LeavesALinkAlone) {
    nanotest::TempDir dir("provision");
    spit(dir / "real.ini", "[s]\nk = 0\n");
    ASSERT_EQ(0, symlink((dir / "real.ini").c_str(), (dir / "link.ini").c_str()));
    prov::provisionFile(dir / "link.ini", prov::iniSetRule("s", {{"k", "1"}}));
    EXPECT_EQ("[s]\nk = 0\n", slurp(dir / "real.ini"));
}

TEST(ProvisionFile, LockedRunsEachRuleUnderTheLock) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "x.ini";
    const std::string lock = dir / "provision.lock";
    ASSERT_TRUE(prov::provisionFileLocked(lock, ini, {prov::iniSetRule("a", {{"k", "1"}}),
                                                      prov::iniSetRule("b", {{"k", "2"}})}));
    EXPECT_EQ("[a]\nk = 1\n[b]\nk = 2\n", slurp(ini));
    // The lock is released afterwards.
    const int fd = open(lock.c_str(), O_RDWR | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    EXPECT_EQ(0, flock(fd, LOCK_EX | LOCK_NB));
    close(fd);
    // No lock file can be made: nothing written.
    EXPECT_FALSE(prov::provisionFileLocked(dir / "none/lock", dir / "y.ini", {prov::iniSetRule("a", {{"k", "1"}})}));
    EXPECT_FALSE(exists(dir / "y.ini"));
}
