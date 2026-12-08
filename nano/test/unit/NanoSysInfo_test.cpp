// System Information's System Software lines (NanoSysInfo.h): the Thimsy release, the Thimsy commit
// (ro.thimsy.commit) and the LineageOS version, moved there from Quick Menu > Device.

#include <gtest/gtest.h>

#include <string>

#include "NanoSysInfo.h"

using namespace android::nanosysinfo;

namespace {
VersionProps thimsyBuild() {
    VersionProps p;
    p.thimsyVersion = "1.0a";
    p.thimsyRelease = "test 45";
    p.thimsyCommit = "4bf96ed";
    p.lineageBuildVersion = "21.0";
    return p;
}
}  // namespace

TEST(SysInfo, ReleaseCommitAndLineageInThatOrder) {
    EXPECT_EQ(systemSoftwareLines(thimsyBuild(), "Commit %s"), "Thimsy 1.0a test 45\nCommit 4bf96ed\nLineageOS 21.0");
}

TEST(SysInfo, TheCommitLineIsTranslatedAndKeepsADirtyMark) {
    VersionProps p = thimsyBuild();
    p.thimsyCommit = "4bf96ed-dirty";
    EXPECT_EQ(commitLine(p.thimsyCommit, "コミット %s"), "コミット 4bf96ed-dirty");
    EXPECT_EQ(systemSoftwareLines(p, "提交 %s"), "Thimsy 1.0a test 45\n提交 4bf96ed-dirty\nLineageOS 21.0");
    // A translation without its %s still names the commit.
    EXPECT_EQ(commitLine("4bf96ed", "Commit"), "Commit 4bf96ed");
}

TEST(SysInfo, ABuildWithoutACommitOrReleaseLeavesThoseOut) {
    VersionProps p = thimsyBuild();
    p.thimsyCommit.clear();
    p.thimsyRelease.clear();
    EXPECT_EQ(systemSoftwareLines(p, "Commit %s"), "Thimsy 1.0a\nLineageOS 21.0");
    EXPECT_EQ(commitLine("", "Commit %s"), "");
}

TEST(SysInfo, WithoutThimsyPropertiesTheGammaosVersionShows) {
    VersionProps p;
    p.gammaosVersion = "1.4.4";
    p.gammaosVariant = "Full";
    EXPECT_EQ(releaseName(p), "Thimsy 1.4.4 (Full)");
    p.gammaosVariant.clear();
    EXPECT_EQ(releaseName(p), "Thimsy 1.4.4");
    EXPECT_EQ(releaseName(VersionProps()), "");
    EXPECT_EQ(systemSoftwareLines(VersionProps(), "Commit %s"), "");
}

TEST(SysInfo, LineageVersionFromAStockVersionOnly) {
    VersionProps p;
    p.lineageVersion = "21.0-20261002-UNOFFICIAL-arm64_bgN";
    EXPECT_EQ(lineageName(p), "LineageOS 21.0");
    // GammaOS and Thimsy rename ro.lineage.version: a name is not a version.
    p.lineageVersion = "GammaOS_Next_1.4.4";
    EXPECT_EQ(lineageName(p), "");
    // ro.lineage.build.version wins.
    p.lineageBuildVersion = "21.0";
    EXPECT_EQ(lineageName(p), "LineageOS 21.0");
}
