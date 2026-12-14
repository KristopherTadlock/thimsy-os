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
    EXPECT_TRUE(prov::provisionFile(ini, prov::iniSetRule("scummvm", {{"rotation_mode", "270"}})));
    EXPECT_EQ("[scummvm]\nrotation_mode = 270\ngfx_mode=opengl\n\n[monkey1]\nrotation_mode=180\n", slurp(ini));
    // The same value again writes nothing (the file keeps its inode).
    struct stat before, after;
    ASSERT_EQ(0, stat(ini.c_str(), &before));
    // Nothing to write is still the rule holding: true.
    EXPECT_TRUE(prov::provisionFile(ini, prov::iniSetRule("scummvm", {{"rotation_mode", "270"}})));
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
    EXPECT_TRUE(prov::provisionFile(fresh, prov::iniSetRule("scummvm", {{"rotation_mode", "90"}})));
    EXPECT_EQ("[scummvm]\nrotation_mode = 90\n", slurp(fresh));
    // A missing folder is the emulator's to make: nothing is written, and the caller is told so.
    EXPECT_FALSE(prov::provisionFile(dir / "none/c.ini", prov::iniSetRule("s", {{"k", "v"}})));
    EXPECT_FALSE(exists(dir / "none"));
    // A missing file with no starting file in the rule is the emulator's to make too.
    njson::Value bare = prov::iniSetRule("s", {{"k", "v"}});
    bare.set("template") = njson::Value::makeString("");
    EXPECT_FALSE(prov::provisionFile(dir / "d.ini", bare));
    EXPECT_FALSE(exists(dir / "d.ini"));
}

TEST(ProvisionFile, LeavesALinkAlone) {
    nanotest::TempDir dir("provision");
    spit(dir / "real.ini", "[s]\nk = 0\n");
    ASSERT_EQ(0, symlink((dir / "real.ini").c_str(), (dir / "link.ini").c_str()));
    EXPECT_FALSE(prov::provisionFile(dir / "link.ini", prov::iniSetRule("s", {{"k", "1"}})));
    EXPECT_EQ("[s]\nk = 0\n", slurp(dir / "real.ini"));
}

// Review fix for #20: a run that wrote nothing is not a success. The lock was taken, so `locked`
// tells the two failures apart; a rule that fails does not stop the next one.
TEST(ProvisionFile, LockedSaysWhenARuleWasNotApplied) {
    nanotest::TempDir dir("provision");
    const std::string lock = dir / "provision.lock";
    spit(dir / "real.ini", "[s]\nk = 0\n");
    ASSERT_EQ(0, symlink((dir / "real.ini").c_str(), (dir / "link.ini").c_str()));
    bool locked = false;
    EXPECT_FALSE(prov::provisionFileLocked(lock, dir / "link.ini", {prov::iniSetRule("s", {{"k", "1"}})}, &locked));
    EXPECT_TRUE(locked);
    EXPECT_EQ("[s]\nk = 0\n", slurp(dir / "real.ini"));
    // One rule of two fails (an unknown format): false, and the other is still applied.
    njson::Value unknown = prov::iniSetRule("a", {{"k", "1"}});
    unknown.set("format") = njson::Value::makeString("toml");
    locked = false;
    EXPECT_FALSE(prov::provisionFileLocked(lock, dir / "x.ini", {unknown, prov::iniSetRule("b", {{"k", "2"}})}, &locked));
    EXPECT_TRUE(locked);
    EXPECT_EQ("[a]\n[b]\nk = 2\n", slurp(dir / "x.ini"));
    // The lock cannot be taken: false, and locked says nothing was tried.
    locked = true;
    EXPECT_FALSE(prov::provisionFileLocked(dir / "none/lock", dir / "y.ini", {prov::iniSetRule("a", {{"k", "1"}})},
                                           &locked));
    EXPECT_FALSE(locked);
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
