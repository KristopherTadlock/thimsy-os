// An earlier build's MaliSX2 moved to the image's release (NanoMaliSx2Upgrade): which files are
// Thimsy's earlier release, and the whole run on a scratch root (Dolphin, ARMSX2, hakuX, GPU Drivers).

#include <gtest/gtest.h>

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include <set>
#include <string>
#include <vector>

#include "NanoMaliSx2Upgrade.h"
#include "nano_test_fs.h"
#include "nano_test_zip.h"

using namespace android::malisx2up;
using nanotest::TempDir;

namespace {

const char kNewVersion[] = "0.7.1+11f03ca291";
const char kNewZip[] = "malisx2-0.7.1.zip";
const char kNewLib[] = "\x7f" "ELF malisx2 0.7.1";

uint32_t crc32Of(const std::string& s) { return (uint32_t)crc32(0L, (const Bytef*)s.data(), (uInt)s.size()); }

// s with four bytes added that make its CRC-32 want: a few bytes stand for a release's 13 MB library.
std::string withCrc(std::string s, uint32_t want) {
    uint32_t c = ~want;   // CRC-32's 32 steps for those four bytes, backwards
    for (int k = 0; k < 32; k++) c = (c & 0x80000000u) ? ((c ^ 0xedb88320u) << 1) | 1u : c << 1;
    c ^= ~crc32Of(s);
    for (int k = 0; k < 4; k++) s += (char)(uint8_t)(c >> (8 * k));
    return s;
}

// The earlier releases' libraries, by the CRC-32s of the real zips' (OWNER_DECISIONS_45.md, malisx2up53-2),
// written out here so that a slip in the table shows.
const std::string kOldLib = withCrc("\x7f" "ELF malisx2 0.6.1", 0x4fe7b5fcu);
const std::string kOlderLib = withCrc("\x7f" "ELF malisx2 0.4.0", 0x80638fbau);
const char kUsersLib[] = "\x7f" "ELF the user's own build";

std::string metaOf(const std::string& version, const std::string& vendor = "malisx2",
                   const std::string& lib = "libvulkan_malisx2.so") {
    return "{\n  \"schemaVersion\": 1,\n  \"name\": \"malisx2 " + version + "\",\n  \"author\": \"malisx2\",\n"
           "  \"packageVersion\": \"" + version + "\",\n  \"vendor\": \"" + vendor + "\",\n"
           "  \"driverVersion\": \"44.1.0\",\n  \"minApi\": 29,\n  \"libraryName\": \"" + lib + "\"\n}\n";
}

const char kDesc061[] = "Clean-room Vulkan driver for Arm Mali on kbase (malisx2 VER): Mali-G620/G720 (v12), Mali-G615/G715 "
                        "(v11), Mali-G310/G510/G610/G710 (v10), Mali-G57/G68/G77/G78/G78AE (v9) and Mali-G31/G51/G52/G76 (v7).";

// The meta.json a release zip holds, byte for byte (unzip -p of the published zips).
std::string realMeta(const std::string& ver, const std::string& hash, const std::string& desc) {
    std::string d = desc;
    d.replace(d.find("VER"), 3, ver + "+" + hash);
    return "{\n  \"schemaVersion\": 1,\n  \"name\": \"malisx2 " + ver + " (" + hash + ")\",\n  \"description\": \"" + d +
           "\",\n  \"author\": \"malisx2\",\n  \"packageVersion\": \"" + ver + "+" + hash +
           "\",\n  \"vendor\": \"malisx2\",\n  \"driverVersion\": \"44.1.0\",\n  \"minApi\": 29,\n"
           "  \"libraryName\": \"libvulkan_malisx2.so\"\n}\n";
}

std::string realMeta061() { return realMeta("0.6.1", "9fbc7da290", kDesc061); }
std::string realMeta040() {
    return realMeta("0.4.0", "63e307e63a",
        "Clean-room Vulkan driver for Arm Mali on kbase (malisx2 VER): Mali-G615/G715 (v11), Mali-G57/G68/G77/G78/G78AE "
        "(v9) and Mali-G52/G76 (v7).");
}

void mkdirs(const std::string& p) {
    for (size_t i = 1; i <= p.size(); i++)
        if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0771);
}

void put(const std::string& p, const std::string& text, mode_t mode = 0660) {
    mkdirs(p.substr(0, p.rfind('/')));
    const int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
    ASSERT_GE(fd, 0) << p;
    ASSERT_EQ((ssize_t)text.size(), write(fd, text.data(), text.size()));
    close(fd);
    chmod(p.c_str(), mode);
}

std::string get(const std::string& p) {
    std::string out;
    const int fd = open(p.c_str(), O_RDONLY);
    if (fd < 0) return "<none>";
    char buf[4096];
    for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0;) out.append(buf, (size_t)n);
    close(fd);
    return out;
}

bool exists(const std::string& p) {
    struct stat st;
    return lstat(p.c_str(), &st) == 0;
}

std::vector<uint8_t> bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

// A driver zip: meta.json and the library (deflated, as MaliSX2's), with their real CRC-32s.
void zipAt(const std::string& path, const std::string& meta, const std::string& lib, bool extra = false) {
    mkdirs(path.substr(0, path.rfind('/')));
    std::vector<nanotest::ZipMember> members;
    members.push_back({"meta.json", bytes(meta), 8});
    members.push_back({"libvulkan_malisx2.so", bytes(lib), 8});
    if (extra) members.push_back({"README.md", bytes("x"), 0});
    ASSERT_TRUE(nanotest::writeFile(path, nanotest::makeZip(members)));
}

// Thimsy's earlier zips: the real meta.json and a library with the real one's CRC-32.
void oldZipAt(const std::string& path) { zipAt(path, realMeta061(), kOldLib); }
void olderZipAt(const std::string& path) { zipAt(path, realMeta040(), kOlderLib); }

std::string newZipBytes(const TempDir& t) { return get(t / "system/etc/malisx2-0.7.1.zip"); }

// A device root: the image with 0.7.1 (and, as on a real image, nothing of the earlier releases), the
// three apps installed.
struct Device {
    TempDir t{"malisx2up"};
    std::set<std::string> running;
    std::function<bool()> stop;
    Device() {
        zipAt(t / "system/etc/malisx2-0.7.1.zip", metaOf(kNewVersion), kNewLib);
        put(t / "system/etc/Mesa-PanVK-26.3.1-thimsy8.zip", "panvk");
        std::string list;
        for (const char* pkg : {kDolphin, kArmsx2, kHakux}) {
            mkdirs(t / "data/data/" + pkg);
            list += std::string(pkg) + " " + std::to_string(getuid()) + " 0 /data/user/0/" + pkg + " default:targetSdkVersion=34 none 0 1\n";
        }
        put(t / "data/system/packages.list", list);
        mkdirs(t / "data/media/0/Android/data");
    }
    Result run() {
        Env env;
        env.root = t.path();
        env.running = [this](const std::string& pkg) { return running.count(pkg) > 0; };
        env.stop = stop;
        return upgrade(env);
    }
    std::string dolphin() const { return t / "data/data/org.dolphinemu.dolphinemu/files/GPUDrivers/Extracted"; }
    std::string gfx() const { return t / "data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GFX.ini"; }
    std::string armsx2(const char* id) const { return t / "data/data/com.armsx2/files/drivers/" + id; }
    std::string hakuxDrv() const { return t / "data/data/com.rfandango.haku_x/files/gpu_driver"; }
    std::string hakuxStore() const { return t / "data/media/0/Android/data/com.rfandango.haku_x/files/gpu_drivers"; }
    std::string gpuDrivers() const { return t / "data/media/0/GPU Drivers"; }
};

const char kOldId[] = "armsx2libmali-v0.6.1-malisx2-0.6.1-9fbc7da290";
const char kOlderId[] = "armsx2libmali-v0.4.0-malisx2-0.4.0-63e307e63a";

void unpackOld(const std::string& dir, const char* version = "0.6.1+9fbc7da290") {
    put(dir + "/meta.json", metaOf(version));
    put(dir + "/libvulkan_malisx2.so", std::string(version) == "0.4.0+63e307e63a" ? kOlderLib : kOldLib);
}

void expectNew(const std::string& dir) {
    EXPECT_EQ(metaOf(kNewVersion), get(dir + "/meta.json")) << dir;
    EXPECT_EQ(std::string(kNewLib), get(dir + "/libvulkan_malisx2.so")) << dir;
}

}  // namespace

TEST(MaliSx2Meta, VersionOnlyOfMaliSx2sOwnMeta) {
    EXPECT_EQ("0.6.1+9fbc7da290", metaVersion(metaOf("0.6.1+9fbc7da290")));
    EXPECT_EQ(kNewVersion, metaVersion(metaOf(kNewVersion)));
    EXPECT_EQ("", metaVersion(metaOf("0.6.1+9fbc7da290", "Mesa")));                  // PanVK, Turnip
    EXPECT_EQ("", metaVersion(metaOf("0.6.1+9fbc7da290", "malisx2", "libvulkan_panfrost.so")));
    EXPECT_EQ("", metaVersion("{\"vendor\": \"malisx2\""));                           // cut short
    EXPECT_EQ("", metaVersion(""));
}

TEST(MaliSx2Meta, EarlierReleasesAreThimsysShippedOnes) {
    ASSERT_EQ(2u, earlierReleases().size());
    const Release* r = releaseByVersion("0.6.1+9fbc7da290");
    ASSERT_TRUE(r != nullptr);
    EXPECT_EQ(r, releaseByZip("malisx2-0.6.1.zip"));
    EXPECT_STREQ(kOldId, r->armsx2Id);
    EXPECT_EQ(0x5237d9a5u, r->metaCrc);
    EXPECT_EQ(0x4fe7b5fcu, r->libCrc);
    r = releaseByVersion("0.4.0+63e307e63a");
    ASSERT_TRUE(r != nullptr);
    EXPECT_EQ(r, releaseByZip("malisx2-0.4.0.zip"));
    EXPECT_STREQ(kOlderId, r->armsx2Id);
    EXPECT_EQ(0xb2e475bdu, r->metaCrc);
    EXPECT_EQ(0x80638fbau, r->libCrc);
    EXPECT_TRUE(releaseByVersion(kNewVersion) == nullptr);
    EXPECT_TRUE(releaseByVersion("0.7.0+7ff78affed") == nullptr);   // never shipped: a user's own
    EXPECT_TRUE(releaseByZip(kNewZip) == nullptr);
}

TEST(MaliSx2Package, TheImagesOneNewRelease) {
    Device d;
    oldZipAt(d.t / "system/etc/malisx2-0.6.1.zip");   // an earlier release beside it is never the one
    Package p = findPackage(d.t / "system/etc");
    ASSERT_TRUE(p.ok);
    EXPECT_EQ(kNewZip, p.name);
    EXPECT_EQ(kNewVersion, p.version);
    EXPECT_EQ(metaOf(kNewVersion), p.meta);
    EXPECT_TRUE(zipIs(p.path, p.metaCrc, p.libCrc));
    // Two new ones: which would be a guess.
    zipAt(d.t / "system/etc/malisx2-0.8.0.zip", metaOf("0.8.0+abc"), kNewLib);
    EXPECT_FALSE(findPackage(d.t / "system/etc").ok);
    unlink((d.t / "system/etc/malisx2-0.8.0.zip").c_str());
    // A zip with more than the driver, or a meta.json that is not MaliSX2's: none.
    zipAt(d.t / "system/etc/malisx2-0.7.1.zip", metaOf(kNewVersion), kNewLib, true);
    EXPECT_FALSE(findPackage(d.t / "system/etc").ok);
    zipAt(d.t / "system/etc/malisx2-0.7.1.zip", metaOf(kNewVersion, "Mesa"), kNewLib);
    EXPECT_FALSE(findPackage(d.t / "system/etc").ok);
    // An image that ships an earlier release only: nothing to move to, and nothing is touched.
    unlink((d.t / "system/etc/malisx2-0.7.1.zip").c_str());
    unpackOld(d.dolphin());
    const Result r = d.run();
    EXPECT_EQ(Outcome::kNothing, r.outcome);
    EXPECT_EQ(std::string(kOldLib), get(d.dolphin() + "/libvulkan_malisx2.so"));
}

TEST(MaliSx2Upgrade, FreshInstallHasNothingToMove) {
    Device d;
    // Setup's own 0.7.1, as a fresh install has it.
    put(d.dolphin() + "/meta.json", metaOf(kNewVersion));
    put(d.dolphin() + "/libvulkan_malisx2.so", kNewLib);
    put(d.armsx2("armsx2libmali-v0.7.1-malisx2-0.7.1-11f03ca291") + "/meta.json", metaOf(kNewVersion));
    put(d.hakuxStore() + "/malisx2-0.7.1.zip", newZipBytes(d.t));
    put(d.gpuDrivers() + "/malisx2-0.7.1.zip", newZipBytes(d.t));
    const Result r = d.run();
    EXPECT_EQ(Outcome::kNothing, r.outcome);
    EXPECT_TRUE(r.changed.empty());
    // No app data at all: nothing either, and nothing made.
    Device bare;
    EXPECT_EQ(Outcome::kNothing, bare.run().outcome);
    EXPECT_FALSE(exists(bare.dolphin()));
    EXPECT_FALSE(exists(bare.hakuxStore()));
    EXPECT_FALSE(exists(bare.gpuDrivers()));
}

TEST(MaliSx2Upgrade, DolphinsThimsyDriverMovesInPlaceAndStaysPicked) {
    Device d;
    unpackOld(d.dolphin());
    put(d.gfx(), "[Settings]\nDriverLibName = libvulkan_malisx2.so\n");
    const Result r = d.run();
    EXPECT_EQ(Outcome::kDone, r.outcome);
    expectNew(d.dolphin());
    struct stat st;
    ASSERT_EQ(0, stat((d.dolphin() + "/libvulkan_malisx2.so").c_str(), &st));
    EXPECT_EQ(0660u, st.st_mode & 0777);   // the old file's mode
    EXPECT_EQ("[Settings]\nDriverLibName = libvulkan_malisx2.so\n", get(d.gfx()));   // no settings edit
    // Nothing else in the folder.
    int n = 0;
    if (DIR* dir = opendir(d.dolphin().c_str())) {
        while (const dirent* e = readdir(dir)) if (e->d_name[0] != '.') n++;
        closedir(dir);
    }
    EXPECT_EQ(2, n);
}

TEST(MaliSx2Upgrade, DolphinTheUsersChoiceStays) {
    // The system driver picked over Thimsy's MaliSX2 (an empty DriverLibName): the files move (so
    // picking MaliSX2 again gets 0.7.1), the choice stays.
    Device d;
    unpackOld(d.dolphin());
    put(d.gfx(), "[Settings]\nDriverLibName = \n");
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    expectNew(d.dolphin());
    EXPECT_EQ("[Settings]\nDriverLibName = \n", get(d.gfx()));
    // A driver the user imported (PanVK, or a MaliSX2 release Thimsy never shipped): left as it is.
    for (const std::string& meta : {metaOf("26.3.1", "Mesa", "vulkan.panfrost.so"), metaOf("0.7.0+7ff78affed")}) {
        Device u;
        put(u.dolphin() + "/meta.json", meta);
        put(u.dolphin() + "/libvulkan_malisx2.so", kOldLib);
        const Result r = u.run();
        EXPECT_EQ(Outcome::kNothing, r.outcome);
        EXPECT_EQ(meta, get(u.dolphin() + "/meta.json"));
        EXPECT_EQ(std::string(kOldLib), get(u.dolphin() + "/libvulkan_malisx2.so"));
    }
}

TEST(MaliSx2Upgrade, Armsx2ThimsyFoldersMoveInPlaceKeepingTheirNames) {
    Device d;
    unpackOld(d.armsx2(kOldId));
    put(d.armsx2(kOldId) + "/cache/pipeline.bin", "cache");        // the driver's own cache folder stays
    unpackOld(d.armsx2(kOlderId), "0.4.0+63e307e63a");            // an install from before 2026-11-23
    unpackOld(d.armsx2("armsx2libmali-v0.7.0-malisx2-0.7.0-7ff78affed"), "0.7.0+7ff78affed");   // the user's own
    put(d.armsx2("armsx2turnip-v25-turnip") + "/meta.json", metaOf("25", "Mesa", "libvulkan_freedreno.so"));
    const std::string prefs = "<map>\n    <string name=\"customDriverId\">" + std::string(kOldId) + "</string>\n</map>\n";
    put(d.t / "data/data/com.armsx2/shared_prefs/ARMSX2.xml", prefs);
    const Result r = d.run();
    EXPECT_EQ(Outcome::kDone, r.outcome);
    expectNew(d.armsx2(kOldId));
    expectNew(d.armsx2(kOlderId));
    EXPECT_EQ("cache", get(d.armsx2(kOldId) + "/cache/pipeline.bin"));
    EXPECT_EQ(metaOf("0.7.0+7ff78affed"), get(d.armsx2("armsx2libmali-v0.7.0-malisx2-0.7.0-7ff78affed") + "/meta.json"));
    EXPECT_EQ(std::string(kOldLib), get(d.armsx2("armsx2libmali-v0.7.0-malisx2-0.7.0-7ff78affed") + "/libvulkan_malisx2.so"));
    EXPECT_EQ(metaOf("25", "Mesa", "libvulkan_freedreno.so"), get(d.armsx2("armsx2turnip-v25-turnip") + "/meta.json"));
    EXPECT_FALSE(exists(d.armsx2("armsx2libmali-v0.7.1-malisx2-0.7.1-11f03ca291")));   // no second entry
    EXPECT_EQ(prefs, get(d.t / "data/data/com.armsx2/shared_prefs/ARMSX2.xml"));      // the pick names it still
}

TEST(MaliSx2Upgrade, HakuxListAndTheDriverInUse) {
    Device d;
    oldZipAt(d.hakuxStore() + "/malisx2-0.6.1.zip");
    put(d.hakuxStore() + "/Mesa-PanVK-26.3.1-thimsy8.zip", "panvk");
    unpackOld(d.hakuxDrv());
    put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    const Result r = d.run();
    EXPECT_EQ(Outcome::kDone, r.outcome);
    expectNew(d.hakuxDrv());
    EXPECT_EQ(kNewZip, get(d.hakuxDrv() + "/.hakux_package"));   // no newline, as hakuX writes it
    EXPECT_FALSE(exists(d.hakuxStore() + "/malisx2-0.6.1.zip"));
    EXPECT_EQ(newZipBytes(d.t), get(d.hakuxStore() + "/malisx2-0.7.1.zip"));
    EXPECT_EQ("panvk", get(d.hakuxStore() + "/Mesa-PanVK-26.3.1-thimsy8.zip"));
    struct stat st;
    ASSERT_EQ(0, stat((d.hakuxStore() + "/malisx2-0.7.1.zip").c_str(), &st));
    EXPECT_EQ(0660u, st.st_mode & 0777);   // as vold gives an app's own files there
}

TEST(MaliSx2Upgrade, HakuxOnAnotherDriverKeepsIt) {
    // PanVK in use (setup's default) or the system driver: the list moves, the driver in use stays.
    Device d;
    oldZipAt(d.hakuxStore() + "/malisx2-0.6.1.zip");
    put(d.hakuxDrv() + "/meta.json", metaOf("26.3.1", "Mesa", "vulkan.panfrost.so"));
    put(d.hakuxDrv() + "/.hakux_package", "Mesa-PanVK-26.3.1-thimsy8.zip");
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    EXPECT_EQ("Mesa-PanVK-26.3.1-thimsy8.zip", get(d.hakuxDrv() + "/.hakux_package"));
    EXPECT_EQ(metaOf("26.3.1", "Mesa", "vulkan.panfrost.so"), get(d.hakuxDrv() + "/meta.json"));
    EXPECT_TRUE(exists(d.hakuxStore() + "/malisx2-0.7.1.zip"));
    // A zip of that name that is not Thimsy's release (the user's own build): left, and so is its driver.
    Device u;
    zipAt(u.hakuxStore() + "/malisx2-0.6.1.zip", realMeta061(), kUsersLib);
    put(u.hakuxDrv() + "/meta.json", metaOf("0.6.1-custom"));
    put(u.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    EXPECT_EQ(Outcome::kNothing, u.run().outcome);
    EXPECT_TRUE(exists(u.hakuxStore() + "/malisx2-0.6.1.zip"));
    EXPECT_FALSE(exists(u.hakuxStore() + "/malisx2-0.7.1.zip"));
    EXPECT_EQ("malisx2-0.6.1.zip", get(u.hakuxDrv() + "/.hakux_package"));
}

TEST(MaliSx2Upgrade, GpuDriversCopyIsReplaced) {
    Device d;
    oldZipAt(d.gpuDrivers() + "/malisx2-0.6.1.zip");
    put(d.gpuDrivers() + "/Mesa-PanVK-26.3.1-thimsy8.zip", "panvk");
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    EXPECT_FALSE(exists(d.gpuDrivers() + "/malisx2-0.6.1.zip"));
    EXPECT_EQ(newZipBytes(d.t), get(d.gpuDrivers() + "/malisx2-0.7.1.zip"));
    EXPECT_EQ("panvk", get(d.gpuDrivers() + "/Mesa-PanVK-26.3.1-thimsy8.zip"));
}

TEST(MaliSx2Upgrade, ASecondRunChangesNothing) {
    Device d;
    unpackOld(d.dolphin());
    unpackOld(d.armsx2(kOldId));
    unpackOld(d.hakuxDrv());
    put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    oldZipAt(d.hakuxStore() + "/malisx2-0.6.1.zip");
    oldZipAt(d.gpuDrivers() + "/malisx2-0.6.1.zip");
    const Result first = d.run();
    EXPECT_EQ(Outcome::kDone, first.outcome);
    EXPECT_EQ(5u, first.changed.size());
    struct stat before, after;
    ASSERT_EQ(0, stat((d.dolphin() + "/libvulkan_malisx2.so").c_str(), &before));
    const Result second = d.run();
    EXPECT_EQ(Outcome::kNothing, second.outcome);
    EXPECT_TRUE(second.changed.empty());
    ASSERT_EQ(0, stat((d.dolphin() + "/libvulkan_malisx2.so").c_str(), &after));
    EXPECT_EQ(before.st_ino, after.st_ino);   // not written again
}

TEST(MaliSx2Upgrade, ARunningAppIsLeftForTheNextRun) {
    Device d;
    unpackOld(d.dolphin());
    unpackOld(d.armsx2(kOldId));
    unpackOld(d.hakuxDrv());
    put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    oldZipAt(d.hakuxStore() + "/malisx2-0.6.1.zip");
    oldZipAt(d.gpuDrivers() + "/malisx2-0.6.1.zip");
    d.running = {kDolphin, kHakux};
    Result r = d.run();
    EXPECT_EQ(Outcome::kWaiting, r.outcome);
    EXPECT_EQ(std::string(kOldLib), get(d.dolphin() + "/libvulkan_malisx2.so"));
    EXPECT_EQ("malisx2-0.6.1.zip", get(d.hakuxDrv() + "/.hakux_package"));
    EXPECT_TRUE(exists(d.hakuxStore() + "/malisx2-0.6.1.zip"));
    expectNew(d.armsx2(kOldId));                                    // ARMSX2 was not running
    EXPECT_TRUE(exists(d.gpuDrivers() + "/malisx2-0.7.1.zip"));       // no app's
    d.running.clear();
    r = d.run();
    EXPECT_EQ(Outcome::kDone, r.outcome);
    expectNew(d.dolphin());
    expectNew(d.hakuxDrv());
    EXPECT_FALSE(exists(d.hakuxStore() + "/malisx2-0.6.1.zip"));
    EXPECT_EQ(Outcome::kNothing, d.run().outcome);
}

TEST(MaliSx2Upgrade, ARunCutOffPartWayIsFinished) {
    Device d;
    // hakuX: its meta.json moved, its marker not yet; the list's new zip copied, the old not yet removed.
    put(d.hakuxDrv() + "/meta.json", metaOf(kNewVersion));
    put(d.hakuxDrv() + "/libvulkan_malisx2.so", kNewLib);
    put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    oldZipAt(d.hakuxStore() + "/malisx2-0.6.1.zip");
    put(d.hakuxStore() + "/malisx2-0.7.1.zip", newZipBytes(d.t));
    // Dolphin: its library written, its meta.json not yet.
    put(d.dolphin() + "/meta.json", metaOf("0.6.1+9fbc7da290"));
    put(d.dolphin() + "/libvulkan_malisx2.so", kNewLib);
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    EXPECT_EQ(kNewZip, get(d.hakuxDrv() + "/.hakux_package"));
    EXPECT_FALSE(exists(d.hakuxStore() + "/malisx2-0.6.1.zip"));
    expectNew(d.dolphin());
    // A zip of the new name that is something else: the old one stays, and the run says it failed.
    Device u;
    oldZipAt(u.gpuDrivers() + "/malisx2-0.6.1.zip");
    put(u.gpuDrivers() + "/malisx2-0.7.1.zip", "not a zip");
    EXPECT_EQ(Outcome::kFailed, u.run().outcome);
    EXPECT_TRUE(exists(u.gpuDrivers() + "/malisx2-0.6.1.zip"));
    EXPECT_EQ("not a zip", get(u.gpuDrivers() + "/malisx2-0.7.1.zip"));
}

TEST(MaliSx2Upgrade, AWriteThatFailsIsTriedAgain) {
    Device d;
    put(d.dolphin() + "/meta.json", metaOf("0.6.1+9fbc7da290"));
    mkdirs(d.dolphin() + "/libvulkan_malisx2.so");   // a folder in the library's place: never written through
    unpackOld(d.armsx2(kOldId));
    EXPECT_EQ(Outcome::kFailed, d.run().outcome);
    EXPECT_EQ(metaOf("0.6.1+9fbc7da290"), get(d.dolphin() + "/meta.json"));   // meta.json last: still the old
    expectNew(d.armsx2(kOldId));                                               // the others still move
    // With an app running as well it is still a failure: maliSx2UpgradeFollow stops after three of those, and
    // tries a waiting one after every game.
    unpackOld(d.hakuxDrv());
    put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    mkdirs(d.hakuxStore());
    d.running = {kHakux};
    EXPECT_EQ(Outcome::kFailed, d.run().outcome);
    d.running.clear();
    rmdir((d.dolphin() + "/libvulkan_malisx2.so").c_str());
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    expectNew(d.dolphin());
    expectNew(d.hakuxDrv());
}

TEST(MaliSx2Meta, RealReleasesMetaText) {
    // The real meta.json of each release: its version read, and (for the earlier ones) its CRC-32 the table's,
    // which shows the text here is the zip's own.
    const std::string m040 = realMeta040();
    const std::string m061 = realMeta061();
    const std::string m071 = realMeta("0.7.1", "11f03ca291", kDesc061);
    EXPECT_EQ("0.4.0+63e307e63a", metaVersion(m040));
    EXPECT_EQ("0.6.1+9fbc7da290", metaVersion(m061));
    EXPECT_EQ("0.7.1+11f03ca291", metaVersion(m071));
    EXPECT_EQ(releaseByVersion("0.4.0+63e307e63a")->metaCrc, crc32Of(m040));
    EXPECT_EQ(releaseByVersion("0.6.1+9fbc7da290")->metaCrc, crc32Of(m061));
    EXPECT_EQ(0x638ce4edu, crc32Of(m071));   // 0.7.1's zip directory
    // The image's real 0.7.1 meta.json makes it the release to move to.
    Device d;
    zipAt(d.t / "system/etc/malisx2-0.7.1.zip", m071, kNewLib);
    const Package pkg = findPackage(d.t / "system/etc");
    ASSERT_TRUE(pkg.ok);
    EXPECT_EQ("0.7.1+11f03ca291", pkg.version);
    EXPECT_EQ(0x638ce4edu, pkg.metaCrc);
}

TEST(MaliSx2Meta, LeftoverTempNames) {
    EXPECT_TRUE(isLeftoverTemp("libvulkan_malisx2.so.1234-1240.nanotmp"));
    EXPECT_TRUE(isLeftoverTemp("meta.json.9-9.nanotmp"));
    EXPECT_TRUE(isLeftoverTemp(".hakux_package.77-78.nanotmp"));
    EXPECT_FALSE(isLeftoverTemp("libvulkan_malisx2.so"));
    EXPECT_FALSE(isLeftoverTemp("libvulkan_malisx2.so.nanotmp"));          // no pid-tid
    EXPECT_FALSE(isLeftoverTemp("libvulkan_malisx2.so.12.nanotmp"));
    EXPECT_FALSE(isLeftoverTemp("libvulkan_malisx2.so.a-1.nanotmp"));
    EXPECT_FALSE(isLeftoverTemp("libvulkan_malisx2.so.-1.nanotmp"));
    EXPECT_FALSE(isLeftoverTemp("other.so.12-13.nanotmp"));                // not one of the driver's files
    EXPECT_FALSE(isLeftoverTemp("meta.json.12-13.tmp"));
}

TEST(MaliSx2Upgrade, LeftoverTempFilesAreRemoved) {
    // A run cut off mid-write (the boot home exiting at the first game, a power loss): its temp files go at the
    // next run; anything else in the folder stays.
    Device d;
    unpackOld(d.dolphin());
    put(d.dolphin() + "/libvulkan_malisx2.so.812-830.nanotmp", "half a library");
    put(d.dolphin() + "/notes.nanotmp", "not ours");
    unpackOld(d.armsx2(kOldId));
    put(d.armsx2(kOldId) + "/meta.json.812-831.nanotmp", "{");
    // hakuX: meta.json moved, its marker cut off mid-write.
    put(d.hakuxDrv() + "/meta.json", metaOf(kNewVersion));
    put(d.hakuxDrv() + "/libvulkan_malisx2.so", kNewLib);
    put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    put(d.hakuxDrv() + "/.hakux_package.812-832.nanotmp", "malisx2-0.7");
    oldZipAt(d.hakuxStore() + "/malisx2-0.6.1.zip");
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    expectNew(d.dolphin());
    expectNew(d.armsx2(kOldId));
    EXPECT_EQ(kNewZip, get(d.hakuxDrv() + "/.hakux_package"));
    EXPECT_FALSE(exists(d.dolphin() + "/libvulkan_malisx2.so.812-830.nanotmp"));
    EXPECT_FALSE(exists(d.armsx2(kOldId) + "/meta.json.812-831.nanotmp"));
    EXPECT_FALSE(exists(d.hakuxDrv() + "/.hakux_package.812-832.nanotmp"));
    EXPECT_EQ("not ours", get(d.dolphin() + "/notes.nanotmp"));
}

TEST(MaliSx2Upgrade, Armsx2RunningIsLeftForTheNextRun) {
    Device d;
    unpackOld(d.armsx2(kOldId));
    unpackOld(d.dolphin());
    d.running = {kArmsx2};
    EXPECT_EQ(Outcome::kWaiting, d.run().outcome);
    EXPECT_EQ(std::string(kOldLib), get(d.armsx2(kOldId) + "/libvulkan_malisx2.so"));
    EXPECT_EQ(metaOf("0.6.1+9fbc7da290"), get(d.armsx2(kOldId) + "/meta.json"));
    expectNew(d.dolphin());   // Dolphin was not running
    d.running.clear();
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    expectNew(d.armsx2(kOldId));
}

TEST(MaliSx2Upgrade, GpuDriversOlderZipIsReplaced) {
    // Builds before 2026-11-23 put malisx2-0.4.0.zip in /sdcard/GPU Drivers.
    Device d;
    olderZipAt(d.gpuDrivers() + "/malisx2-0.4.0.zip");
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    EXPECT_FALSE(exists(d.gpuDrivers() + "/malisx2-0.4.0.zip"));
    EXPECT_EQ(newZipBytes(d.t), get(d.gpuDrivers() + "/malisx2-0.7.1.zip"));
    // Both earlier zips there: both go, one new zip.
    Device b;
    olderZipAt(b.gpuDrivers() + "/malisx2-0.4.0.zip");
    oldZipAt(b.gpuDrivers() + "/malisx2-0.6.1.zip");
    EXPECT_EQ(Outcome::kDone, b.run().outcome);
    EXPECT_FALSE(exists(b.gpuDrivers() + "/malisx2-0.4.0.zip"));
    EXPECT_FALSE(exists(b.gpuDrivers() + "/malisx2-0.6.1.zip"));
    EXPECT_EQ(newZipBytes(b.t), get(b.gpuDrivers() + "/malisx2-0.7.1.zip"));
}

TEST(MaliSx2Upgrade, AGameStartingStopsTheRun) {
    auto fill = [](Device& d) {
        unpackOld(d.dolphin());
        unpackOld(d.armsx2(kOldId));
        unpackOld(d.hakuxDrv());
        put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
        oldZipAt(d.hakuxStore() + "/malisx2-0.6.1.zip");
        oldZipAt(d.gpuDrivers() + "/malisx2-0.6.1.zip");
    };
    // A game already starting: nothing written at all.
    Device d;
    fill(d);
    d.stop = []() { return true; };
    EXPECT_EQ(Outcome::kWaiting, d.run().outcome);
    EXPECT_EQ(std::string(kOldLib), get(d.dolphin() + "/libvulkan_malisx2.so"));
    EXPECT_EQ(std::string(kOldLib), get(d.armsx2(kOldId) + "/libvulkan_malisx2.so"));
    EXPECT_EQ("malisx2-0.6.1.zip", get(d.hakuxDrv() + "/.hakux_package"));
    EXPECT_TRUE(exists(d.hakuxStore() + "/malisx2-0.6.1.zip"));
    EXPECT_FALSE(exists(d.hakuxStore() + "/malisx2-0.7.1.zip"));
    EXPECT_FALSE(exists(d.gpuDrivers() + "/malisx2-0.7.1.zip"));
    // One starting after Dolphin's step: Dolphin moved, the rest not, and once it is back home the rest moves.
    Device g;
    fill(g);
    int asked = 0;
    g.stop = [&asked]() { return ++asked > 1; };
    EXPECT_EQ(Outcome::kWaiting, g.run().outcome);
    expectNew(g.dolphin());
    EXPECT_EQ(std::string(kOldLib), get(g.armsx2(kOldId) + "/libvulkan_malisx2.so"));
    EXPECT_TRUE(exists(g.gpuDrivers() + "/malisx2-0.6.1.zip"));
    g.stop = []() { return false; };
    EXPECT_EQ(Outcome::kDone, g.run().outcome);
    expectNew(g.armsx2(kOldId));
    expectNew(g.hakuxDrv());
    EXPECT_FALSE(exists(g.gpuDrivers() + "/malisx2-0.6.1.zip"));
    EXPECT_EQ(Outcome::kNothing, g.run().outcome);
}

TEST(MaliSx2Upgrade, HakuxInUseMovesOnlyWithTheNewZipInItsList) {
    // Thimsy's 0.6.1 in use, its zip gone from the list: the new zip is put in the list, so the marker names a
    // package hakuX has.
    Device d;
    unpackOld(d.hakuxDrv());
    put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    mkdirs(d.hakuxStore());
    EXPECT_EQ(Outcome::kDone, d.run().outcome);
    expectNew(d.hakuxDrv());
    EXPECT_EQ(kNewZip, get(d.hakuxDrv() + "/.hakux_package"));
    EXPECT_EQ(newZipBytes(d.t), get(d.hakuxStore() + "/malisx2-0.7.1.zip"));
    // The list's malisx2-0.6.1.zip is not Thimsy's: it stays, and the new zip is put beside it.
    Device f;
    unpackOld(f.hakuxDrv());
    put(f.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    zipAt(f.hakuxStore() + "/malisx2-0.6.1.zip", realMeta061(), kUsersLib);
    EXPECT_EQ(Outcome::kDone, f.run().outcome);
    expectNew(f.hakuxDrv());
    EXPECT_EQ(kNewZip, get(f.hakuxDrv() + "/.hakux_package"));
    EXPECT_TRUE(exists(f.hakuxStore() + "/malisx2-0.6.1.zip"));
    EXPECT_EQ(newZipBytes(f.t), get(f.hakuxStore() + "/malisx2-0.7.1.zip"));
    // Another file already named malisx2-0.7.1.zip in the list (the user's): their driver in use stays as it is.
    Device u;
    unpackOld(u.hakuxDrv());
    put(u.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    put(u.hakuxStore() + "/malisx2-0.7.1.zip", "the user's own");
    const Result r = u.run();
    EXPECT_EQ(Outcome::kNothing, r.outcome);
    EXPECT_EQ("malisx2-0.6.1.zip", get(u.hakuxDrv() + "/.hakux_package"));
    EXPECT_EQ(std::string(kOldLib), get(u.hakuxDrv() + "/libvulkan_malisx2.so"));
    EXPECT_EQ("the user's own", get(u.hakuxStore() + "/malisx2-0.7.1.zip"));
}

TEST(MaliSx2Upgrade, AUsersOwnBuildOfAnEarlierReleaseStays) {
    // Built from 0.6.1's source, so with its very meta.json, and imported: it is nowhere replaced.
    Device d;
    auto unpackUsers = [](const std::string& dir) {
        put(dir + "/meta.json", realMeta061());
        put(dir + "/libvulkan_malisx2.so", kUsersLib);
    };
    unpackUsers(d.dolphin());
    unpackUsers(d.armsx2(kOldId));
    unpackUsers(d.hakuxDrv());
    put(d.hakuxDrv() + "/.hakux_package", "malisx2-0.6.1.zip");
    zipAt(d.hakuxStore() + "/malisx2-0.6.1.zip", realMeta061(), kUsersLib);
    zipAt(d.gpuDrivers() + "/malisx2-0.6.1.zip", realMeta061(), kUsersLib);
    const std::string zip = get(d.gpuDrivers() + "/malisx2-0.6.1.zip");
    const Result r = d.run();
    EXPECT_EQ(Outcome::kNothing, r.outcome);
    EXPECT_TRUE(r.changed.empty());
    for (const std::string& dir : {d.dolphin(), d.armsx2(kOldId), d.hakuxDrv()}) {
        EXPECT_EQ(realMeta061(), get(dir + "/meta.json")) << dir;
        EXPECT_EQ(std::string(kUsersLib), get(dir + "/libvulkan_malisx2.so")) << dir;
    }
    EXPECT_EQ("malisx2-0.6.1.zip", get(d.hakuxDrv() + "/.hakux_package"));
    EXPECT_EQ(zip, get(d.hakuxStore() + "/malisx2-0.6.1.zip"));
    EXPECT_EQ(zip, get(d.gpuDrivers() + "/malisx2-0.6.1.zip"));
    EXPECT_FALSE(exists(d.hakuxStore() + "/malisx2-0.7.1.zip"));
    EXPECT_FALSE(exists(d.gpuDrivers() + "/malisx2-0.7.1.zip"));
    // Built with its debug information, so larger than Nano reads (64 MiB): left too.
    const off_t big = (off_t)64 << 20;
    for (const std::string& dir : {d.dolphin(), d.armsx2(kOldId), d.hakuxDrv()})
        ASSERT_EQ(0, truncate((dir + "/libvulkan_malisx2.so").c_str(), big)) << dir;   // sparse: no real bytes written
    EXPECT_EQ(Outcome::kNothing, d.run().outcome);
    for (const std::string& dir : {d.dolphin(), d.armsx2(kOldId), d.hakuxDrv()}) {
        struct stat st;
        ASSERT_EQ(0, stat((dir + "/libvulkan_malisx2.so").c_str(), &st)) << dir;
        EXPECT_EQ(big, st.st_size) << dir;
        EXPECT_EQ(realMeta061(), get(dir + "/meta.json")) << dir;
    }
    EXPECT_EQ("malisx2-0.6.1.zip", get(d.hakuxDrv() + "/.hakux_package"));
    // The release's own library packed again with a changed meta.json: the user's too.
    zipAt(d.gpuDrivers() + "/malisx2-0.6.1.zip", metaOf("0.6.1+9fbc7da290"), kOldLib);
    EXPECT_EQ(Outcome::kNothing, d.run().outcome);
    EXPECT_TRUE(exists(d.gpuDrivers() + "/malisx2-0.6.1.zip"));
}
