// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The volume policy: which partitions are drives, and the check-mount-remove life of a drive.
// The device names follow the ARC-D: mmcblk0 the eMMC, mmcblk1 the boot card (slot 1), mmcblk2 a
// second card.
#include <set>
#include <string>
#include <vector>

#include "core/VolumePolicy.h"
#include "gtest/gtest.h"
#include "thimsy/json.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

const uint64_t kGiB = 1024ull * 1024 * 1024;

BlockDev part(const std::string& disk, int n, const std::string& name, const std::string& type) {
    BlockDev d;
    d.disk = disk;
    d.name = disk + "p" + std::to_string(n);
    d.partition = true;
    d.partn = n;
    d.partName = name;
    d.table = "gpt";
    d.partType = type;
    d.sizeBytes = 8 * kGiB;
    d.kind = "sd";
    return d;
}

// An exFAT drive here was not cleanly unmounted, so it is checked before its mount
// (ACleanExfatDriveIsMountedWithoutACheck has a clean one).
BlockDev withFs(BlockDev d, const std::string& fs, const std::string& serial, bool dirty = false) {
    d.fs.type = fs;
    d.fs.serial = serial;
    d.fs.label = "THIMSY";
    d.fs.dirty = dirty || fs == "exfat";
    return d;
}

BootDisk bootCard() {
    BootDisk b;
    b.disk = "mmcblk1";
    return b;
}

bool isDrive(const BlockDev& d, const BootDisk& b = bootCard()) {
    return classify(d, b, PolicyConfig()).disposition == Disposition::Drive;
}

int count(const std::vector<VolAction>& a, VolActKind k) {
    int n = 0;
    for (const VolAction& x : a) {
        if (x.kind == k) ++n;
    }
    return n;
}

const VolAction* find(const std::vector<VolAction>& a, VolActKind k) {
    for (const VolAction& x : a) {
        if (x.kind == k) return &x;
    }
    return nullptr;
}

VolState stateOf(const VolumeManager& m, const std::string& dev) {
    auto it = m.volumes().find(dev);
    if (it == m.volumes().end()) {
        ADD_FAILURE() << dev << " is not listed";
        return VolState::Unsupported;
    }
    return it->second.state;
}

// A USB drive's partition: its name sorts after every card's.
BlockDev usbPart(const std::string& name, const std::string& fs, const std::string& serial) {
    BlockDev d = withFs(part(name.substr(0, 3), 1, "", kTypeBasicData), fs, serial);
    d.name = name;
    d.kind = "usb";
    return d;
}

}  // namespace

// --- classify ------------------------------------------------------------------------------------

TEST(Classify, ThePartitionTypesAreTheOnesOnRealCards) {
    // As the UEFI and Discoverable Partitions specifications have them, and D60firstboot, genimage.cfg
    // and every PC write them. The other tests use the names, so a slip in one would not show there.
    EXPECT_STREQ(kTypeBasicData, "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7");
    EXPECT_STREQ(kTypeLinuxData, "0FC63DAF-8483-4772-8E79-3D69D8477DE4");
    EXPECT_STREQ(kTypeLinuxReserved, "8DA63339-0007-60C0-C436-083AC8230908");
    EXPECT_STREQ(kTypeLinuxHome, "933AC7E1-2EB4-4F13-B844-0E14E2AEF915");
}

TEST(Classify, TheBootDisksGamesPartitionIsADriveOnceItIsBasicData) {
    EXPECT_TRUE(isDrive(part("mmcblk1", 5, "games", kTypeBasicData)));
    // Still being made by D60firstboot: typed Linux reserved.
    EXPECT_FALSE(isDrive(part("mmcblk1", 5, "games", kTypeLinuxReserved)));
}

TEST(Classify, OtherPartitionsOfTheBootDiskAreNotDrives) {
    EXPECT_FALSE(isDrive(part("mmcblk1", 4, "data", kTypeLinuxHome)));
    EXPECT_FALSE(isDrive(part("mmcblk1", 3, "root", "B921B045-1DF0-41C3-AF44-4C6F280D3FAE")));
    EXPECT_FALSE(isDrive(part("mmcblk1", 1, "uboot", kTypeLinuxReserved)));
    // A basic-data partition on the root device without the games name: not a drive either.
    EXPECT_FALSE(isDrive(part("mmcblk1", 6, "stuff", kTypeBasicData)));
    // The games name with an unreadable table: the type can't be checked, so no.
    BlockDev unread = part("mmcblk1", 5, "games", "");
    unread.table = "";
    EXPECT_FALSE(isDrive(unread));
}

TEST(Classify, ASecondCardWithADataPartition) {
    // Another Thimsy card in slot 2: its data partition (Linux home) is never a drive...
    EXPECT_FALSE(isDrive(part("mmcblk2", 4, "data", kTypeLinuxHome)));
    // ...even when its table can't be read and only the name is known...
    BlockDev unread = part("mmcblk2", 4, "data", "");
    unread.table = "";
    EXPECT_FALSE(isDrive(unread));
    // ...but its games partition is, like any basic-data or Linux-data partition.
    EXPECT_TRUE(isDrive(part("mmcblk2", 5, "games", kTypeBasicData)));
    EXPECT_TRUE(isDrive(part("mmcblk2", 1, "", kTypeLinuxData)));
    EXPECT_FALSE(isDrive(part("mmcblk2", 5, "games", kTypeLinuxReserved)));
}

TEST(Classify, ASecondNeverBootedCardsInfoStubIsNotADriveWhenItsTableIsRead) {
    // A second Thimsy card that never booted still has its 1 MiB info stub: FAT12, typed basic data
    // until its first boot retypes it (OA-33). Its type passes, but name and size mark it a stub.
    BlockDev info = withFs(part("mmcblk2", 5, "info", kTypeBasicData), "vfat", "1234-ABCD");
    info.sizeBytes = 1024 * 1024;
    EXPECT_FALSE(isDrive(info));
    EXPECT_NE(classify(info, bootCard(), PolicyConfig()).reason.find("info stub"), std::string::npos);
    // Up to 2 MiB counts as the stub.
    info.sizeBytes = 2 * 1024 * 1024;
    EXPECT_FALSE(isDrive(info));
    // Just over 2 MiB is not a stub.
    info.sizeBytes = 2 * 1024 * 1024 + 512;
    EXPECT_TRUE(isDrive(info));
}

TEST(Classify, ASecondNeverBootedCardsInfoStubIsNotADriveWhenItsTableIsUnread) {
    // With the table unread, only the name and size are known.
    BlockDev info = withFs(part("mmcblk2", 5, "info", ""), "vfat", "1234-ABCD");
    info.table = "";
    info.sizeBytes = 1024 * 1024;
    EXPECT_FALSE(isDrive(info));
    EXPECT_NE(classify(info, bootCard(), PolicyConfig()).reason.find("info stub"), std::string::npos);
}

TEST(Classify, ALargeUserPartitionNamedInfoIsStillADrive) {
    // Someone's own 8 GiB partition that happens to be named info: not a Thimsy stub.
    EXPECT_TRUE(isDrive(withFs(part("mmcblk2", 1, "info", kTypeBasicData), "exfat", "5678-9ABC")));
}

TEST(Classify, TheEmmcIsNeverADrive) {
    BlockDev d = part("mmcblk0", 17, "userdata", kTypeBasicData);
    d.emmc = true;  // device/type is MMC
    EXPECT_FALSE(isDrive(d));
    EXPECT_NE(classify(d, bootCard(), PolicyConfig()).reason.find("eMMC"), std::string::npos);
    BlockDev hw;
    hw.name = "mmcblk0boot0";
    hw.disk = "mmcblk0boot0";
    hw.sizeBytes = 4 * 1024 * 1024;
    EXPECT_FALSE(isDrive(hw));
    hw.name = hw.disk = "mmcblk0rpmb";
    EXPECT_FALSE(isDrive(hw));
    // Booted from the eMMC itself: still nothing of it.
    BootDisk b;
    b.disk = "mmcblk0";
    b.emmc = true;
    EXPECT_FALSE(isDrive(d, b));
}

TEST(Classify, WholeDisksAndOddDevices) {
    BlockDev disk;
    disk.name = disk.disk = "sda";
    disk.sizeBytes = 16 * kGiB;
    disk.diskHasPartitions = true;
    EXPECT_FALSE(isDrive(disk));
    disk.diskHasPartitions = false;  // a superfloppy USB stick
    EXPECT_TRUE(isDrive(disk));
    BlockDev loop = disk;
    loop.name = loop.disk = "loop0";
    EXPECT_FALSE(isDrive(loop));
    BlockDev ext;
    ext.name = "sda2";
    ext.disk = "sda";
    ext.partition = true;
    ext.table = "mbr";
    ext.partType = "05";
    ext.sizeBytes = 1024;
    EXPECT_FALSE(isDrive(ext));
    ext.sizeBytes = 8 * kGiB;
    EXPECT_FALSE(isDrive(ext));
    for (const char* type : {"0f", "85", "ee"}) {
        ext.partType = type;
        EXPECT_FALSE(isDrive(ext)) << type;
    }
    ext.partType = "0c";
    EXPECT_TRUE(isDrive(ext));
    ext.sizeBytes = 1024 * 1024 - 512;  // under 1 MiB, whatever its type
    EXPECT_FALSE(isDrive(ext));
    ext.sizeBytes = 1024 * 1024;
    EXPECT_TRUE(isDrive(ext));
}

TEST(Classify, VirtualDevicesAndPartitionsOfAnUnreadTableAreNotDrives) {
    BlockDev dev;
    dev.sizeBytes = kGiB;
    for (const char* name : {"loop0", "ram0", "zram0", "dm-0", "md0", "nbd0", "mtdblock0", "sr0", "fd0"}) {
        dev.name = dev.disk = name;
        EXPECT_FALSE(isDrive(dev)) << name;
    }
    // A card or a PC's disk whose table can't be read: nothing tells its system partitions from the rest.
    for (const char* name : {"uboot", "data", "games", "EFI system partition", ""}) {
        BlockDev unread = part("mmcblk2", 1, name, "");
        unread.table = "";
        EXPECT_FALSE(isDrive(unread)) << name;
    }
}

TEST(Classify, APartitionLeftFromAnOlderTableIsNotADrive) {
    // A Thimsy card written over with another system's MBR image: the kernel still finds the old GPT at
    // the card's end and shows the old games partition, across the new system's storage.
    BlockDev old = withFs(part("mmcblk2", 6, "games", kTypeBasicData), "exfat", "9602-C755");
    old.table = "mbr";
    old.partType = "";
    old.whereListed = false;
    EXPECT_FALSE(isDrive(old));
    VolumeManager m;
    EXPECT_TRUE(m.onDevice(old, bootCard()).empty());   // neither checked nor mounted
    EXPECT_TRUE(m.volumes().empty());
    // The old first partition can carry the new first one's type.
    old.partn = 1;
    old.partType = "0c";
    EXPECT_FALSE(isDrive(old));
    old.whereListed = true;
    EXPECT_TRUE(isDrive(old));
}

TEST(Classify, APcsOwnPartitionsOnAnMbrDiskAreNotDrives) {
    // A Ventoy stick: its games on the first partition (07), its boot files on the second (ef, FAT).
    BlockDev usb = usbPart("sda1", "exfat", "4E21-0000");
    usb.table = "mbr";
    usb.partType = "07";
    EXPECT_TRUE(isDrive(usb));
    for (const char* type : {"00", "ef", "12", "27", "82", "8e", "fd"}) {
        usb.partType = type;
        EXPECT_FALSE(isDrive(usb)) << type;
    }
    for (const char* type : {"01", "04", "06", "07", "0b", "0c", "0e", "83"}) {
        usb.partType = type;
        EXPECT_TRUE(isDrive(usb)) << type;
    }
    usb.partType = "";   // a logical partition: the table read has the four primary ones only
    EXPECT_TRUE(isDrive(usb));
}

TEST(Classify, VolumeIds) {
    FsInfo f;
    f.type = "exfat";
    f.serial = "9602-C755";
    EXPECT_EQ(volumeIdFor(f), "9602-C755");
    f.serial = "0000-0000";
    EXPECT_EQ(volumeIdFor(f), "");
    f.serial = "";
    EXPECT_EQ(volumeIdFor(f), "");
    f.type = "ext4";
    f.serial = "0b1c2d3e-0000-4000-8000-00000000abcd";
    EXPECT_EQ(volumeIdFor(f), "0b1c2d3e-0000-4000-8000-00000000abcd");
    f.serial = "00000000-0000-0000-0000-000000000000";
    EXPECT_EQ(volumeIdFor(f), "");
    f.type = "ntfs";   // as Android's vold names its folder
    f.serial = "01D7A5B2C3E4F506";
    EXPECT_EQ(volumeIdFor(f), "01D7A5B2C3E4F506");
    for (const char* bad : {"0000000000000000", "", "01D7A5B2", "01d7a5b2c3e4f506", "../../../../etc/x"}) {
        f.serial = bad;
        EXPECT_EQ(volumeIdFor(f), "") << bad;
    }
    f.type = "bitlocker";
    f.serial = "01D7A5B2C3E4F506";
    EXPECT_EQ(volumeIdFor(f), "");
}

TEST(Classify, MountOptionsAndChecks) {
    // OA-27: FAT's files look owned by nano (uid 1000) and are group library's to write, for games and apps (ROOT-ORDERS-1).
    EXPECT_EQ(fatOwnerOptions(), "uid=1000,gid=1003,fmask=0002,dmask=0002");
    EXPECT_EQ(mountOptions("vfat", false),
              "utf8,shortname=mixed,dirsync,noatime,nodev,nosuid,noexec,flush,uid=1000,gid=1003,fmask=0002,dmask=0002");
    EXPECT_EQ(mountOptions("exfat", false), "dirsync,noatime,nodev,nosuid,noexec,uid=1000,gid=1003,fmask=0002,dmask=0002");
    EXPECT_EQ(mountOptions("exfat", true), "ro,dirsync,noatime,nodev,nosuid,noexec,uid=1000,gid=1003,fmask=0002,dmask=0002");
    EXPECT_EQ(mountOptions("ext4", false), "noatime,nodev,nosuid,noexec,nosymfollow");
    // CU-DRIVERS-4: as exFAT's, never the driver's own errors=continue, and never a way round a dirty volume.
    EXPECT_EQ(mountOptions("ntfs", false),
              "errors=remount-ro,windows_names,nocase,iocharset=utf8,dirsync,noatime,nodev,nosuid,noexec,nosymfollow,"
              "uid=1000,gid=1003,fmask=0002,dmask=0002");
    EXPECT_EQ(mountOptions("ntfs", true), "ro," + mountOptions("ntfs", false));
    EXPECT_FALSE(hasMountOption(mountOptions("ntfs", false), "force"));
    // Every drive is nosuid and nodev (the syscall mounter adds both again, W8-IDMAP-13).
    for (const char* fs : {"vfat", "exfat", "ntfs", "ext4"}) {
        for (bool ro : {false, true}) {
            EXPECT_TRUE(hasMountOption(mountOptions(fs, ro), "nosuid")) << fs;
            EXPECT_TRUE(hasMountOption(mountOptions(fs, ro), "nodev")) << fs;
        }
    }
    FsInfo f;
    f.type = "vfat";
    EXPECT_FALSE(fsckNeeded(f, false));
    f.dirty = true;
    EXPECT_TRUE(fsckNeeded(f, false));
    EXPECT_FALSE(fsckNeeded(f, true));
    f.type = "exfat";
    EXPECT_TRUE(fsckNeeded(f, false));
    EXPECT_FALSE(fsckNeeded(f, true));
    f.dirty = false;
    EXPECT_FALSE(fsckNeeded(f, false));  // OA-13: a clean card mounts with no check
    f.type = "ext4";
    EXPECT_TRUE(fsckNeeded(f, false));   // e2fsck looks at the state itself
    EXPECT_FALSE(fsckNeeded(f, true));
    f.type = "ntfs";                     // there is no program that checks it
    f.dirty = true;
    EXPECT_FALSE(fsckNeeded(f, false));
}

// --- the manager ---------------------------------------------------------------------------------

// What the exit status of a check means: 1 is "errors corrected" for all three programs; e2fsck
// adds 2, "and restart" (which matters for a root filesystem only). Anything else is not mounted.
TEST(VolumeManager, AMendedDriveIsMountedAndADamagedOneIsNot) {
    struct Case {
        const char* fs;
        const char* serial;
        int exitCode;
        bool mounts;
    };
    const char* const kUuid = "0b1c2d3e-0000-4000-8000-00000000abcd";
    const Case cases[] = {
        {"vfat", "1234-ABCD", 0, true},   {"vfat", "1234-ABCD", 1, true},   {"vfat", "1234-ABCD", 2, false},
        {"exfat", "1234-ABCD", 0, true},  {"exfat", "1234-ABCD", 1, true},  {"exfat", "1234-ABCD", 2, false},
        {"exfat", "1234-ABCD", 4, false}, {"ext4", kUuid, 0, true},         {"ext4", kUuid, 1, true},
        {"ext4", kUuid, 2, true},         {"ext4", kUuid, 3, true},         {"ext4", kUuid, 4, false},
        {"ext4", kUuid, 8, false},        {"ext4", kUuid, -1, false},
    };
    for (const Case& c : cases) {
        VolumeManager m;
        std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), c.fs, c.serial, true),
                                              bootCard());
        ASSERT_EQ(count(a, VolActKind::Fsck), 1) << c.fs;
        m.takeChanged();
        a = m.onFsckDone(a[0].job, c.exitCode);
        EXPECT_EQ(count(a, VolActKind::Mount), c.mounts ? 1 : 0) << c.fs << " exit " << c.exitCode;
        EXPECT_EQ(stateOf(m, "mmcblk2p1"), c.mounts ? VolState::Checking : VolState::CheckFailed)
            << c.fs << " exit " << c.exitCode;
        EXPECT_EQ(m.takeChanged(), !c.mounts) << c.fs << " exit " << c.exitCode;  // a failure is published
    }
}

TEST(VolumeManager, ACleanExfatDriveIsMountedWithoutACheck) {
    VolumeManager m;
    BlockDev d = withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "9602-C755");
    d.fs.dirty = false;
    const std::vector<VolAction> a = m.onDevice(d, bootCard());
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Mount);
    EXPECT_EQ(a[0].mountPoint, "/storage/9602-C755");
}

TEST(VolumeManager, AnExfatDriveIsCheckedThenMounted) {
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk1", 5, "games", kTypeBasicData), "exfat", "9602-C755"),
                                          bootCard());
    ASSERT_EQ(a.size(), 1u);
    ASSERT_EQ(a[0].kind, VolActKind::Fsck);
    EXPECT_EQ(a[0].fs, "exfat");
    EXPECT_EQ(stateOf(m, "mmcblk1p5"), VolState::Checking);
    a = m.onFsckDone(a[0].job, 1);  // errors corrected
    ASSERT_EQ(a.size(), 1u);
    ASSERT_EQ(a[0].kind, VolActKind::Mount);
    EXPECT_EQ(a[0].mountPoint, "/storage/9602-C755");
    EXPECT_EQ(a[0].options, "dirsync,noatime,nodev,nosuid,noexec,uid=1000,gid=1003,fmask=0002,dmask=0002");
    EXPECT_TRUE(m.onMountDone("mmcblk1p5", true, "").empty());
    EXPECT_EQ(stateOf(m, "mmcblk1p5"), VolState::Mounted);

    ASSERT_TRUE(m.takeChanged());
    json::Value j = m.toJson();
    ASSERT_EQ(j["volumes"].size(), 1u);
    const json::Value& v = j["volumes"][size_t{0}];
    EXPECT_EQ(v["id"].asString(), "9602-C755");
    EXPECT_EQ(v["state"].asString(), "mounted");
    EXPECT_EQ(v["path"].asString(), "/storage/9602-C755");
    EXPECT_EQ(v["media_rw"].asString(), "/mnt/media_rw/9602-C755");
    EXPECT_EQ(v["dev"].asString(), "/dev/mmcblk1p5");
    EXPECT_TRUE(v["boot_disk"].asBool());
    EXPECT_EQ(v["label"].asString(), "THIMSY");
    EXPECT_EQ(v["partition"].asInt(), 5);
    // The rest of what linux/docs/session.md promises a reader.
    EXPECT_EQ(j["version"].asInt(), 1);
    EXPECT_EQ(v["disk"].asString(), "mmcblk1");
    EXPECT_EQ(v["fs"].asString(), "exfat");
    EXPECT_EQ(v["kind"].asString(), "sd");
    EXPECT_FALSE(v["read_only"].asBool());
    EXPECT_EQ(v["size_bytes"].asInt(), static_cast<int64_t>(8 * kGiB));
}

TEST(VolumeManager, AUsbStickThatTurnsItselfReadOnlyIsListedSo) {
    // Worn-out flash does that while it is in; the kernel says "change". Nano must not offer it for
    // moving games onto.
    VolumeManager m;
    BlockDev usb = usbPart("sda1", "vfat", "1234-ABCD");
    m.onDevice(usb, bootCard());
    m.onMountDone("sda1", true, "");
    m.takeChanged();
    usb.readOnly = true;
    EXPECT_TRUE(m.onDevice(usb, bootCard()).empty());
    EXPECT_TRUE(m.takeChanged());
    EXPECT_TRUE(m.toJson()["volumes"][size_t{0}]["read_only"].asBool());
    // Said once; and a mount is not made writable by the device saying otherwise later.
    usb.readOnly = false;
    EXPECT_TRUE(m.onDevice(usb, bootCard()).empty());
    EXPECT_FALSE(m.takeChanged());
    EXPECT_TRUE(m.byId("1234-ABCD")->readOnly);
}

TEST(VolumeManager, ACardPulledFromItsReaderIsDetachedAndItsCloneUsed) {
    // A card with no partition table in a USB reader: the reader's disk stays, "changed" to no size.
    VolumeManager m;
    BlockDev reader = withFs(BlockDev(), "vfat", "1234-ABCD");
    reader.name = reader.disk = "sda";
    reader.kind = "usb";
    reader.sizeBytes = 8 * kGiB;
    m.onDevice(reader, bootCard());
    m.onMountDone("sda", true, "");
    EXPECT_TRUE(m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard()).empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Duplicate);
    reader.sizeBytes = 0;
    reader.fs = FsInfo();
    std::vector<VolAction> a = m.onDevice(reader, bootCard());
    ASSERT_EQ(a.size(), 2u);
    EXPECT_EQ(a[0].kind, VolActKind::Unmount);  // first: both use /storage/1234-ABCD
    EXPECT_EQ(a[0].dev, "sda");
    EXPECT_TRUE(a[0].lazy);
    EXPECT_EQ(a[1].kind, VolActKind::Mount);
    EXPECT_EQ(a[1].dev, "mmcblk2p1");
    EXPECT_EQ(m.volumes().count("sda"), 0u);
}

TEST(VolumeManager, ACleanFatCardMountsWithoutACheckAndADirtyOneIsChecked) {
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"),
                                          bootCard());
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Mount);
    VolumeManager m2;
    a = m2.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD", true), bootCard());
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Fsck);
}

TEST(VolumeManager, CardRemovedMidMount) {
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "AAAA-0001"),
                                          bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    int job = a[0].job;
    a = m.onRemoved("mmcblk2p1");
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::KillFsck);
    EXPECT_EQ(a[0].job, job);
    EXPECT_TRUE(m.volumes().empty());
    // The killed check reports later: nothing is mounted.
    EXPECT_TRUE(m.onFsckDone(job, -1).empty());
    EXPECT_TRUE(m.onFsckDone(job, 0).empty());
    // The same card back in: a new check, a new job.
    a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "AAAA-0001"), bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    EXPECT_NE(a[0].job, job);
    EXPECT_TRUE(m.onFsckDone(job, 0).empty());  // the old job still means nothing
}

TEST(VolumeManager, CardRemovedWhileMountedIsDetached) {
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"),
                                          bootCard());
    m.onMountDone("mmcblk2p1", true, "");
    a = m.onRemoved("mmcblk2p1");
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Unmount);
    EXPECT_TRUE(a[0].lazy);
    EXPECT_EQ(a[0].mountPoint, "/storage/1234-ABCD");
    EXPECT_TRUE(m.volumes().empty());
}

// Clones (OA-64 A54): drives with one id are one card. The one attached first is used; the others
// wait as duplicates until it goes, then the next is used.
TEST(VolumeManager, OfTwoClonesTheOneAttachedFirstIsUsed) {
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "9602-C755"),
                                          bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    int jobA = a[0].job;
    BlockDev usb = withFs(part("sda", 1, "", kTypeBasicData), "exfat", "9602-C755");
    usb.name = "sda1";
    usb.kind = "usb";
    a = m.onDevice(usb, bootCard());
    EXPECT_TRUE(a.empty());  // the first card's check goes on; the clone is neither checked nor mounted
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Checking);
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Duplicate);
    json::Value j = m.toJson();  // sorted by kernel name: mmcblk2p1, sda1
    EXPECT_EQ(j["volumes"][size_t{0}]["state"].asString(), "checking");
    EXPECT_EQ(j["volumes"][size_t{1}]["state"].asString(), "duplicate");
    EXPECT_NE(j["volumes"][size_t{1}]["error"].asString().find("mmcblk2p1"), std::string::npos);
    a = m.onFsckDone(jobA, 0);
    ASSERT_EQ(count(a, VolActKind::Mount), 1);
    EXPECT_EQ(find(a, VolActKind::Mount)->dev, "mmcblk2p1");
    m.onMountDone("mmcblk2p1", true, "");
    // The one used goes: the clone is used in its place.
    a = m.onRemoved("mmcblk2p1");
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    EXPECT_EQ(find(a, VolActKind::Fsck)->dev, "sda1");
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Checking);
}

TEST(VolumeManager, AClonePutBesideAMountedCardIsIgnored) {
    VolumeManager m;
    m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard());
    m.onMountDone("mmcblk2p1", true, "");
    BlockDev usb = withFs(part("sda", 1, "", kTypeBasicData), "vfat", "1234-ABCD");
    usb.name = "sda1";
    std::vector<VolAction> a = m.onDevice(usb, bootCard());
    EXPECT_TRUE(a.empty());  // the card in use is not unmounted
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Mounted);
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Duplicate);
    EXPECT_EQ(m.byId("1234-ABCD")->dev, "mmcblk2p1");
    // Removing the ignored clone changes nothing for the card in use.
    EXPECT_TRUE(m.onRemoved("sda1").empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Mounted);
}

TEST(VolumeManager, AtStartTheLowerSlotIsUsed) {
    // D10cards sends the adds in /sys/class/block's name order: the boot card's games partition
    // (slot 1), then the card in slot 2, then a USB drive. A slot-2 clone of the boot card's games
    // partition, and a USB clone of it, are ignored.
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk1", 5, "games", kTypeBasicData), "exfat", "5E1F-0A11"),
                                          bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "5E1F-0A11"), bootCard());
    EXPECT_TRUE(a.empty());
    BlockDev usb = withFs(part("sda", 1, "", kTypeBasicData), "exfat", "5E1F-0A11");
    usb.name = "sda1";
    usb.kind = "usb";
    EXPECT_TRUE(m.onDevice(usb, bootCard()).empty());
    EXPECT_EQ(stateOf(m, "mmcblk1p5"), VolState::Checking);
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Duplicate);
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Duplicate);
    // The slot-2 clone goes: the boot card is still the one used, the USB clone still ignored.
    EXPECT_TRUE(m.onRemoved("mmcblk2p1").empty());
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Duplicate);
}

TEST(VolumeManager, TheDriveOfAnIdIsTheCloneInUse) {
    // A USB clone mounted first, then its twin in slot 2, whose name sorts before it. Eject asks
    // about the drive by its id: the one that is mounted is meant, not the one that waits.
    VolumeManager m;
    m.onDevice(usbPart("sda1", "vfat", "1234-ABCD"), bootCard());
    m.onMountDone("sda1", true, "");
    EXPECT_TRUE(m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard()).empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Duplicate);
    EXPECT_EQ(m.byId("1234-ABCD")->dev, "sda1");
    std::vector<VolAction> a;
    std::string err;
    ASSERT_TRUE(m.eject("1234-ABCD", &a, &err)) << err;
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].dev, "sda1");
    // Ejected, it keeps its place: its twin does not come up under the id just let go.
    EXPECT_TRUE(m.onUnmountDone("sda1", true, "").empty());
    EXPECT_EQ(m.byId("1234-ABCD")->state, VolState::Ejected);
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Duplicate);
    // Taken out: now the twin is used.
    a = m.onRemoved("sda1");
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Mount);
    EXPECT_EQ(a[0].dev, "mmcblk2p1");
}

TEST(VolumeManager, ACloneIsUsedWhenTheFirstOnesCheckFails) {
    // The card in slot 2 is damaged; the copy of it in a USB reader is not.
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "9602-C755"),
                                          bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    const int job = a[0].job;
    EXPECT_TRUE(m.onDevice(usbPart("sda1", "exfat", "9602-C755"), bootCard()).empty());
    a = m.onFsckDone(job, 4);
    ASSERT_EQ(a.size(), 1u);
    ASSERT_EQ(a[0].kind, VolActKind::Fsck);
    EXPECT_EQ(a[0].dev, "sda1");
    a = m.onFsckDone(a[0].job, 0);
    ASSERT_EQ(count(a, VolActKind::Mount), 1);
    m.onMountDone("sda1", true, "");
    EXPECT_EQ(m.byId("9602-C755")->dev, "sda1");
    // The damaged one still says what is wrong with it, and going away it changes nothing.
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::CheckFailed);
    EXPECT_NE(m.volumes().at("mmcblk2p1").error.find("exit 4"), std::string::npos);
    EXPECT_TRUE(m.onRemoved("mmcblk2p1").empty());
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Mounted);
}

TEST(VolumeManager, ACloneIsUsedWhenTheFirstOneCannotBeMounted) {
    VolumeManager m;
    m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard());
    EXPECT_TRUE(m.onDevice(usbPart("sda1", "vfat", "1234-ABCD"), bootCard()).empty());
    std::vector<VolAction> a = m.onMountDone("mmcblk2p1", false, "Invalid argument");
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Mount);
    EXPECT_EQ(a[0].dev, "sda1");
    // Neither can be mounted: both say so, and neither is tried again and again.
    EXPECT_TRUE(m.onMountDone("sda1", false, "Invalid argument").empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::MountFailed);
    EXPECT_EQ(stateOf(m, "sda1"), VolState::MountFailed);
    // A copy put in beside a card that failed earlier is used at once.
    VolumeManager later;
    later.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard());
    later.onMountDone("mmcblk2p1", false, "Invalid argument");
    a = later.onDevice(usbPart("sda1", "vfat", "1234-ABCD"), bootCard());
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Mount);
    EXPECT_EQ(stateOf(later, "mmcblk2p1"), VolState::MountFailed);
}

TEST(VolumeManager, OfTwoWaitingClonesTheEarlierOneIsNext) {
    VolumeManager m;
    m.onDevice(usbPart("sda1", "vfat", "1234-ABCD"), bootCard());
    m.onMountDone("sda1", true, "");
    m.onDevice(usbPart("sdb1", "vfat", "1234-ABCD"), bootCard());
    m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard());  // sorts first
    std::vector<VolAction> a = m.onRemoved("sda1");
    ASSERT_EQ(count(a, VolActKind::Mount), 1);
    EXPECT_EQ(find(a, VolActKind::Mount)->dev, "sdb1");
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Duplicate);
}

TEST(VolumeManager, ARespawnedSessionLooksAtWhatItFoundMountedFirst) {
    // Two clean FAT clones, the USB one mounted. In name order the card in slot 2 would come first
    // and, with no check to wait for, be mounted over the USB drive at the same folder.
    VolumeManager m;
    m.adoptMounted("sda1", "1234-ABCD");
    const std::vector<std::string> order = m.coldplugOrder({"mmcblk1", "mmcblk2", "mmcblk2p1", "sda", "sda1"});
    EXPECT_EQ(order, std::vector<std::string>({"sda1", "mmcblk1", "mmcblk2", "mmcblk2p1", "sda"}));
    EXPECT_TRUE(m.onDevice(usbPart("sda1", "vfat", "1234-ABCD"), bootCard()).empty());
    EXPECT_TRUE(m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard()).empty());
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Mounted);
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Duplicate);
}

TEST(VolumeManager, ARespawnedSessionKeepsTheCloneItFoundMounted) {
    // The USB clone was attached first and is mounted, but the kernel's "add" for the slot-2 clone
    // comes before it. The mount the session adopted wins: the other's check is stopped.
    VolumeManager m;
    m.adoptMounted("sda1", "9602-C755");
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "9602-C755"),
                                          bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    int job = a[0].job;
    BlockDev usb = withFs(part("sda", 1, "", kTypeBasicData), "exfat", "9602-C755");
    usb.name = "sda1";
    usb.kind = "usb";
    a = m.onDevice(usb, bootCard());
    ASSERT_EQ(count(a, VolActKind::KillFsck), 1);
    EXPECT_EQ(find(a, VolActKind::KillFsck)->job, job);
    EXPECT_EQ(count(a, VolActKind::Mount), 0);
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Mounted);
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Duplicate);
    EXPECT_TRUE(m.onFsckDone(job, 0).empty());  // the stopped check means nothing
}

TEST(VolumeManager, TheGamesPartitionAppearsReservedAndIsAcceptedAfterItsChange) {
    VolumeManager m;
    BlockDev games = withFs(part("mmcblk1", 5, "games", kTypeLinuxReserved), "exfat", "5E1F-0A11");
    EXPECT_TRUE(m.onDevice(games, bootCard()).empty());
    EXPECT_TRUE(m.volumes().empty());
    games.partType = kTypeBasicData;  // D60firstboot retyped it and wrote "change"
    std::vector<VolAction> a = m.onDevice(games, bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    // The same change again (or D10cards' coldplug) does nothing more.
    EXPECT_TRUE(m.onDevice(games, bootCard()).empty());
}

TEST(VolumeManager, EmmcPartitionsNeverShowUp) {
    VolumeManager m;
    BlockDev d = withFs(part("mmcblk0", 17, "userdata", kTypeBasicData), "ext4",
                        "0b1c2d3e-0000-4000-8000-00000000abcd");
    d.emmc = true;
    EXPECT_TRUE(m.onDevice(d, bootCard()).empty());
    EXPECT_TRUE(m.volumes().empty());
}

TEST(VolumeManager, EjectUnmountsFully) {
    VolumeManager m;
    m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard());
    m.onMountDone("mmcblk2p1", true, "");
    std::vector<VolAction> a;
    std::string err;
    EXPECT_FALSE(m.eject("FFFF-FFFF", &a, &err));
    EXPECT_FALSE(err.empty());
    ASSERT_TRUE(m.eject("1234-ABCD", &a, &err));
    ASSERT_EQ(a.size(), 1u);
    EXPECT_FALSE(a[0].lazy);
    // Busy first: still mounted, with the reason.
    m.onUnmountDone("mmcblk2p1", false, "Device or resource busy");
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Mounted);
    EXPECT_NE(m.byId("1234-ABCD")->error.find("busy"), std::string::npos);
    m.onUnmountDone("mmcblk2p1", true, "");
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Ejected);
    // An ejected drive stays ejected on a coldplug repeat; removing it drops it.
    EXPECT_TRUE(m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard()).empty());
    EXPECT_TRUE(m.onRemoved("mmcblk2p1").empty());
}

TEST(VolumeManager, AFailedCheckIsShownAndNotMounted) {
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "AAAA-0001"),
                                          bootCard());
    EXPECT_TRUE(m.onFsckDone(a[0].job, 4).empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::CheckFailed);
    EXPECT_EQ(m.toJson()["volumes"][size_t{0}]["state"].asString(), "check_failed");
    // The same drive announced again is not checked again; taken out and put in, it is.
    EXPECT_TRUE(m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "AAAA-0001"), bootCard()).empty());
    m.onRemoved("mmcblk2p1");
    a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "AAAA-0001"), bootCard());
    EXPECT_EQ(count(a, VolActKind::Fsck), 1);
}

// CU-DRIVERS-4.
constexpr const char* kNtfsId = "01D7A5B2C3E4F506";

TEST(VolumeManager, ACleanNtfsDriveIsMountedWritableAsAnExfatOne) {
    VolumeManager m;
    const std::vector<VolAction> a = m.onDevice(usbPart("sda1", "ntfs", kNtfsId), bootCard());
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Mount);
    EXPECT_EQ(a[0].fs, "ntfs");
    EXPECT_EQ(a[0].mountPoint, std::string("/storage/") + kNtfsId);
    EXPECT_EQ(a[0].options, mountOptions("ntfs", false));
    EXPECT_FALSE(a[0].forNano);
    m.onMountDone("sda1", true, "");
    json::Value v = m.toJson()["volumes"][size_t{0}];
    EXPECT_EQ(v["state"].asString(), "mounted");
    EXPECT_EQ(v["fs"].asString(), "ntfs");
    EXPECT_FALSE(v["read_only"].asBool());
    EXPECT_EQ(v.find("read_only_why"), nullptr);
}

TEST(VolumeManager, AnUncleanNtfsDriveIsMountedReadOnlyAndSaysWhy) {
    VolumeManager m;
    BlockDev d = usbPart("sda1", "ntfs", kNtfsId);
    d.fs.dirty = true;
    const std::vector<VolAction> a = m.onDevice(d, bootCard());
    ASSERT_EQ(a.size(), 1u);   // no check: nothing here can repair it
    EXPECT_EQ(a[0].kind, VolActKind::Mount);
    EXPECT_EQ(a[0].options, mountOptions("ntfs", true));
    m.onMountDone("sda1", true, "", Ownership::None, ReadOnlyWhy::Unclean);
    json::Value v = m.toJson()["volumes"][size_t{0}];
    EXPECT_EQ(v["state"].asString(), "mounted");
    EXPECT_TRUE(v["read_only"].asBool());
    EXPECT_EQ(v["read_only_why"].asString(), "unclean");
}

TEST(VolumeManager, AnNtfsDriveWithAHibernatedWindowsIsReadOnlyAndSaysWhy) {
    // The volume itself is clean, and the driver finds Windows' memory on it as it mounts.
    for (bool dirty : {false, true}) {
        VolumeManager m;
        BlockDev d = usbPart("sda1", "ntfs", kNtfsId);
        d.fs.dirty = dirty;
        m.onDevice(d, bootCard());
        m.onMountDone("sda1", true, "", Ownership::None, ReadOnlyWhy::Hibernated);
        json::Value v = m.toJson()["volumes"][size_t{0}];
        EXPECT_TRUE(v["read_only"].asBool());
        EXPECT_EQ(v["read_only_why"].asString(), "hibernated");
    }
}

TEST(VolumeManager, AWriteProtectedNtfsStickIsNotBlamedOnWindows) {
    VolumeManager m;
    BlockDev d = usbPart("sda1", "ntfs", kNtfsId);
    d.readOnly = true;
    d.fs.dirty = true;
    const std::vector<VolAction> a = m.onDevice(d, bootCard());
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].options, mountOptions("ntfs", true));
    m.onMountDone("sda1", true, "", Ownership::None, ReadOnlyWhy::Unclean);
    json::Value v = m.toJson()["volumes"][size_t{0}];
    EXPECT_TRUE(v["read_only"].asBool());
    EXPECT_EQ(v.find("read_only_why"), nullptr);
}

TEST(VolumeManager, AnNtfsDriveInUseIsNotCalledUnclean) {
    // The driver marks the volume while it is mounted for writing, and the kernel says "change" for it.
    VolumeManager m;
    BlockDev d = usbPart("sda1", "ntfs", kNtfsId);
    m.onDevice(d, bootCard());
    m.onMountDone("sda1", true, "");
    m.takeChanged();
    d.fs.dirty = true;
    EXPECT_TRUE(m.onDevice(d, bootCard()).empty());
    EXPECT_FALSE(m.takeChanged());
    EXPECT_FALSE(m.byId(kNtfsId)->readOnly);

    VolumeManager respawned;
    respawned.adoptMounted("sda1", kNtfsId);
    EXPECT_TRUE(respawned.onDevice(d, bootCard()).empty());
    EXPECT_FALSE(respawned.byId(kNtfsId)->readOnly);

    VolumeManager respawnedReadOnly;
    respawnedReadOnly.adoptMounted("sda1", kNtfsId, Ownership::None, ReadOnlyWhy::Hibernated);
    EXPECT_TRUE(respawnedReadOnly.onDevice(d, bootCard()).empty());
    EXPECT_TRUE(respawnedReadOnly.byId(kNtfsId)->readOnly);
    EXPECT_EQ(respawnedReadOnly.byId(kNtfsId)->readOnlyWhy, ReadOnlyWhy::Hibernated);
}

TEST(VolumeManager, AnNtfsMountTakesItsTimeAndIsKnownByItsJob) {
    VolumeManager m;
    BlockDev d = usbPart("sda1", "ntfs", kNtfsId);
    std::vector<VolAction> a = m.onDevice(d, bootCard());
    ASSERT_EQ(a.size(), 1u);
    const int first = a[0].job;
    EXPECT_GT(first, 0);
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Checking);
    EXPECT_TRUE(m.mountAwaited("sda1", first));
    EXPECT_FALSE(m.mountAwaited("sda1", first + 1));
    EXPECT_FALSE(m.mountAwaited("sdb1", first));
    // The driver marks the volume while the mount is under way: it is not unclean for that.
    d.fs.dirty = true;
    EXPECT_TRUE(m.onDevice(d, bootCard()).empty());
    EXPECT_FALSE(m.byId(kNtfsId)->readOnly);

    // Pulled and put in again: the first mount's end is not the second one's.
    m.onRemoved("sda1");
    EXPECT_FALSE(m.mountAwaited("sda1", first));
    d.fs.dirty = false;
    a = m.onDevice(d, bootCard());
    ASSERT_EQ(a.size(), 1u);
    EXPECT_NE(a[0].job, first);
    EXPECT_FALSE(m.mountAwaited("sda1", first));
    EXPECT_TRUE(m.mountAwaited("sda1", a[0].job));
    m.onMountDone("sda1", true, "");
    EXPECT_FALSE(m.mountAwaited("sda1", a[0].job));
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Mounted);
}

TEST(VolumeManager, OnlyAnNtfsMountHasAJob) {
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(usbPart("sda1", "exfat", "9602-C755"), bootCard());
    ASSERT_EQ(a.size(), 1u);
    if (a[0].kind == VolActKind::Fsck) a = m.onFsckDone(a[0].job, 0);
    ASSERT_EQ(count(a, VolActKind::Mount), 1);
    EXPECT_EQ(a.back().job, 0);
}

TEST(VolumeManager, AnNtfsDriveIsEjectedAsAnyOther) {
    VolumeManager m;
    m.onDevice(usbPart("sda1", "ntfs", kNtfsId), bootCard());
    m.onMountDone("sda1", true, "");
    std::vector<VolAction> a;
    std::string err;
    EXPECT_TRUE(m.eject(kNtfsId, &a, &err)) << err;
    EXPECT_EQ(count(a, VolActKind::Unmount), 1);
}

TEST(VolumeManager, ABitlockerDriveIsNeverMounted) {
    VolumeManager m;
    EXPECT_TRUE(m.onDevice(usbPart("sda1", "bitlocker", ""), bootCard()).empty());
    EXPECT_EQ(stateOf(m, "sda1"), VolState::Unsupported);
    EXPECT_NE(m.toJson()["volumes"][size_t{0}]["error"].asString().find("BitLocker"), std::string::npos);
}

TEST(VolumeManager, TheBootCardsGamesDriveIsNeverNtfs) {
    VolumeManager m;
    EXPECT_TRUE(m.onDevice(withFs(part("mmcblk1", 5, "games", kTypeBasicData), "ntfs", kNtfsId), bootCard()).empty());
    EXPECT_EQ(stateOf(m, "mmcblk1p5"), VolState::Unsupported);
}

TEST(VolumeManager, NoFilesystemOrNoSerial) {
    VolumeManager m;
    BlockDev raw = part("mmcblk2", 1, "", kTypeBasicData);
    EXPECT_TRUE(m.onDevice(raw, bootCard()).empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Unsupported);
    BlockDev zero = withFs(part("mmcblk2", 2, "", kTypeBasicData), "vfat", "0000-0000");
    EXPECT_TRUE(m.onDevice(zero, bootCard()).empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p2"), VolState::NoId);
    // Neither counts as a twin of anything.
    BlockDev zero2 = withFs(part("mmcblk2", 3, "", kTypeBasicData), "vfat", "0000-0000");
    EXPECT_TRUE(m.onDevice(zero2, bootCard()).empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p3"), VolState::NoId);
}

TEST(VolumeManager, ARespawnedSessionAdoptsAnExistingMount) {
    VolumeManager m;
    m.adoptMounted("mmcblk2p1", "AAAA-0001");
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "AAAA-0001"),
                                          bootCard());
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Mounted);
}

TEST(VolumeManager, ADriveReformattedWhileInIsRemountedUnderItsNewId) {
    VolumeManager m;
    m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"), bootCard());
    m.onMountDone("mmcblk2p1", true, "");
    std::vector<VolAction> a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "4321-DCBA"),
                                          bootCard());
    ASSERT_EQ(count(a, VolActKind::Unmount), 1);
    EXPECT_EQ(find(a, VolActKind::Unmount)->mountPoint, "/storage/1234-ABCD");
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    EXPECT_EQ(m.byId("4321-DCBA")->dev, "mmcblk2p1");
}

// --- ext2/3/4 drives for Nano (OA-29) ----------------------------------------------------------

namespace {

const char kExtId[] = "0b1c2d3e-0000-4000-8000-00000000abcd";

BlockDev extDrive(bool readOnly = false) {
    BlockDev d = withFs(part("mmcblk2", 1, "", kTypeLinuxData), "ext4", kExtId);
    d.readOnly = readOnly;
    return d;
}

// The drive checked and its Mount action returned.
VolAction checkedExt(VolumeManager* m, bool readOnly = false) {
    std::vector<VolAction> a = m->onDevice(extDrive(readOnly), bootCard());
    if (!readOnly) {
        if (a.size() != 1 || a[0].kind != VolActKind::Fsck) {
            ADD_FAILURE() << "no check was started";
            return VolAction(VolActKind::Fsck);
        }
        a = m->onFsckDone(a[0].job, 0);
    }
    if (a.size() != 1 || a[0].kind != VolActKind::Mount) {
        ADD_FAILURE() << "the drive was not to be mounted";
        return VolAction(VolActKind::Fsck);
    }
    return a[0];
}

const json::Value& firstVolume(const json::Value& j) { return j["volumes"][size_t{0}]; }

}  // namespace

TEST(VolumeManager, OnlyWritableExtDrivesAreMountedForNano) {
    EXPECT_TRUE(mountsForNano("ext4", false));
    EXPECT_FALSE(mountsForNano("ext4", true));
    EXPECT_FALSE(mountsForNano("exfat", false));
    EXPECT_FALSE(mountsForNano("vfat", false));

    VolumeManager m;
    VolAction a = checkedExt(&m);
    ASSERT_EQ(a.kind, VolActKind::Mount);
    EXPECT_TRUE(a.forNano);
    EXPECT_EQ(a.options, "noatime,nodev,nosuid,noexec,nosymfollow");
    EXPECT_EQ(a.mountPoint, std::string("/storage/") + kExtId);

    VolumeManager ro;
    a = checkedExt(&ro, true);
    ASSERT_EQ(a.kind, VolActKind::Mount);
    EXPECT_FALSE(a.forNano);
    EXPECT_EQ(a.options, "ro,noatime,nodev,nosuid,noexec,nosymfollow");

    // A root Nano: mounted as they are.
    PolicyConfig rootNano;
    rootNano.nanoRunsAsNano = false;
    VolumeManager asRoot(rootNano);
    a = checkedExt(&asRoot);
    ASSERT_EQ(a.kind, VolActKind::Mount);
    EXPECT_FALSE(a.forNano);
    VolumeManager adopted(rootNano);
    adopted.adoptMounted("mmcblk2p1", kExtId, Ownership::Idmapped);
    EXPECT_TRUE(adopted.onDevice(extDrive(), bootCard()).empty());
    EXPECT_EQ(adopted.byId(kExtId)->ownership, Ownership::None);

    VolumeManager fat;
    std::vector<VolAction> f = fat.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD"),
                                            bootCard());
    ASSERT_EQ(f.size(), 1u);
    EXPECT_FALSE(f[0].forNano);
    fat.onMountDone("mmcblk2p1", true, "");
    EXPECT_EQ(firstVolume(fat.toJson()).find("ownership"), nullptr);
}

TEST(VolumeManager, TheMountsOwnershipIsListed) {
    VolumeManager m;
    ASSERT_EQ(checkedExt(&m).kind, VolActKind::Mount);
    EXPECT_TRUE(m.onMountDone("mmcblk2p1", true, "", Ownership::Idmapped).empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Mounted);
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::Idmapped);
    EXPECT_EQ(firstVolume(m.toJson())["ownership"].asString(), "idmapped");
    // Ejected: nothing to say about ownership any more.
    std::vector<VolAction> a;
    std::string err;
    ASSERT_TRUE(m.eject(kExtId, &a, &err));
    m.onUnmountDone("mmcblk2p1", true, "");
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::None);
    EXPECT_EQ(firstVolume(m.toJson()).find("ownership"), nullptr);

    VolumeManager failed;
    checkedExt(&failed);
    failed.onMountDone("mmcblk2p1", false, "Invalid argument", Ownership::Nano);
    EXPECT_EQ(stateOf(failed, "mmcblk2p1"), VolState::MountFailed);
    EXPECT_EQ(failed.byId(kExtId)->ownership, Ownership::None);

    EXPECT_STREQ(toString(Ownership::Nano), "nano");
    EXPECT_STREQ(toString(Ownership::NeedsDecision), "needs_decision");
}

TEST(VolumeManager, AReadOnlyFallbackWaitsForTheUsersDecision) {
    VolumeManager m;
    checkedExt(&m);
    m.onMountDone("mmcblk2p1", true, "", Ownership::NeedsDecision);
    EXPECT_EQ(firstVolume(m.toJson())["ownership"].asString(), "needs_decision");
    m.takeChanged();

    std::vector<VolAction> a;
    std::string err;
    ASSERT_TRUE(m.takeOwnership(kExtId, &a, &err)) << err;
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::TakeOwnership);
    EXPECT_EQ(a[0].dev, "mmcblk2p1");
    EXPECT_EQ(a[0].fs, "ext4");
    EXPECT_EQ(a[0].mountPoint, std::string("/storage/") + kExtId);
    EXPECT_EQ(a[0].options, "noatime,nodev,nosuid,noexec,nosymfollow");
    EXPECT_TRUE(a[0].forNano);

    EXPECT_TRUE(m.onTakeOwnershipDone("mmcblk2p1", true, true, "").empty());
    EXPECT_TRUE(m.takeChanged());
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::Nano);
    EXPECT_EQ(firstVolume(m.toJson())["ownership"].asString(), "nano");
    // Asked again: nothing is pending now.
    a.clear();
    EXPECT_FALSE(m.takeOwnership(kExtId, &a, &err));
    EXPECT_NE(err.find("no ownership decision pending"), std::string::npos);
    EXPECT_TRUE(a.empty());
}

TEST(VolumeManager, TakeOwnershipIsRefusedForOtherDrives) {
    VolumeManager m;
    std::vector<VolAction> a;
    std::string err;
    EXPECT_FALSE(m.takeOwnership(kExtId, &a, &err));
    EXPECT_EQ(err, std::string("no mounted drive ") + kExtId);
    checkedExt(&m);  // being checked: not mounted yet
    EXPECT_FALSE(m.takeOwnership(kExtId, &a, &err));
    m.onMountDone("mmcblk2p1", true, "", Ownership::Idmapped);
    EXPECT_FALSE(m.takeOwnership(kExtId, &a, &err));
    EXPECT_NE(err.find("no ownership decision pending"), std::string::npos);
    EXPECT_TRUE(a.empty());
}

TEST(VolumeManager, AFailedTakeOwnershipKeepsTheReadOnlyMountOrLosesIt) {
    VolumeManager m;
    checkedExt(&m);
    m.onMountDone("mmcblk2p1", true, "", Ownership::NeedsDecision);
    m.onTakeOwnershipDone("mmcblk2p1", false, true, "chown of the top folder: Read-only file system");
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Mounted);
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::NeedsDecision);
    EXPECT_EQ(m.byId(kExtId)->error, "taking ownership failed: chown of the top folder: Read-only file system");

    m.onTakeOwnershipDone("mmcblk2p1", false, false, "moving the mount: Device or resource busy");
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::MountFailed);
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::None);
    // Its mount is gone, so pulling the card unmounts nothing.
    EXPECT_TRUE(m.onRemoved("mmcblk2p1").empty());

    // With a clone waiting, that one is used.
    VolumeManager two;
    checkedExt(&two);
    two.onMountDone("mmcblk2p1", true, "", Ownership::NeedsDecision);
    EXPECT_TRUE(two.onDevice(usbPart("sda1", "ext4", kExtId), bootCard()).empty());
    std::vector<VolAction> a = two.onTakeOwnershipDone("mmcblk2p1", false, false, "moving the mount: I/O error");
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    EXPECT_EQ(a[0].dev, "sda1");
    EXPECT_EQ(stateOf(two, "mmcblk2p1"), VolState::MountFailed);
}

TEST(VolumeManager, ARespawnedSessionKeepsAnAdoptedMountsOwnership) {
    EXPECT_EQ(ownershipOfMount("ext4", "rw,nosuid,nodev,noexec,noatime,idmapped", "rw"), Ownership::Idmapped);
    EXPECT_EQ(ownershipOfMount("ext4", "ro,nosuid,nodev,noexec,noatime", "rw,errors=remount-ro"),
              Ownership::NeedsDecision);
    EXPECT_EQ(ownershipOfMount("ext4", "rw,nosuid,nodev,noexec,noatime", "rw"), Ownership::Nano);
    EXPECT_EQ(ownershipOfMount("exfat", "ro,nosuid", "ro"), Ownership::None);
    EXPECT_EQ(ownershipOfMount("ext4", "rw,noatime", "rw,errors=remount-ro"), Ownership::Nano);
    // The superblock went read-only by itself: a filesystem error, whatever the mount says.
    EXPECT_EQ(ownershipOfMount("ext4", "ro,nosuid,nodev", "ro,errors=remount-ro"), Ownership::FsError);
    EXPECT_EQ(ownershipOfMount("ext4", "rw,nosuid,nodev,idmapped", "ro"), Ownership::FsError);
    // From Linux 6.15 on ext4 leaves the superblock "rw" then and adds a word of its own.
    EXPECT_EQ(ownershipOfMount("ext4", "rw,nosuid,nodev,idmapped", "rw,errors=remount-ro,emergency_ro"),
              Ownership::FsError);

    VolumeManager m;
    m.adoptMounted("mmcblk2p1", kExtId, Ownership::NeedsDecision);
    EXPECT_TRUE(m.onDevice(extDrive(), bootCard()).empty());
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Mounted);
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::NeedsDecision);
    std::vector<VolAction> a;
    std::string err;
    EXPECT_TRUE(m.takeOwnership(kExtId, &a, &err)) << err;

    // A read-only device's drive was mounted "ro" as it always is: no decision to make.
    VolumeManager ro;
    ro.adoptMounted("mmcblk2p1", kExtId, Ownership::NeedsDecision);
    EXPECT_TRUE(ro.onDevice(extDrive(true), bootCard()).empty());
    EXPECT_EQ(ro.byId(kExtId)->ownership, Ownership::None);

    // One whose filesystem went read-only since: reported as an error.
    VolumeManager bad;
    bad.adoptMounted("mmcblk2p1", kExtId, Ownership::FsError);
    EXPECT_TRUE(bad.onDevice(extDrive(), bootCard()).empty());
    EXPECT_EQ(stateOf(bad, "mmcblk2p1"), VolState::Mounted);
    EXPECT_EQ(firstVolume(bad.toJson())["ownership"].asString(), "fs_error");
    EXPECT_NE(bad.byId(kExtId)->error.find("read-only after an error"), std::string::npos);
}

TEST(MountInfo, LinesAndSuperblockOptions) {
    const std::string text =
        "22 1 179:3 / / ro,relatime shared:1 - erofs /dev/mmcblk1p3 ro\n"
        "40 22 8:1 / /storage/0b1c2d3e-0000-4000-8000-00000000abcd ro,nosuid,nodev,noexec,noatime shared:9 - "
        "ext4 /dev/sda1 rw,errors=remount-ro\n"
        "41 22 8:17 / /storage/AAAA-0001 rw,nosuid,nodev,noexec,noatime - vfat /dev/sdb1 rw,fmask=0022\n"
        "garbage line\n"
        "42 22 8:33 / /storage/B rw,nosuid,idmapped master:3 shared:4 - ext4 /dev/sdc1 ro,errors=remount-ro";
    std::vector<MountInfo> m = parseMountInfo(text);
    ASSERT_EQ(m.size(), 4u);
    EXPECT_EQ(m[0].mountPoint, "/");
    EXPECT_EQ(m[0].fsType, "erofs");
    EXPECT_EQ(m[1].mountPoint, "/storage/0b1c2d3e-0000-4000-8000-00000000abcd");
    EXPECT_EQ(m[1].mountOptions, "ro,nosuid,nodev,noexec,noatime");
    EXPECT_EQ(m[1].fsType, "ext4");
    EXPECT_EQ(m[1].source, "/dev/sda1");
    EXPECT_EQ(m[1].superOptions, "rw,errors=remount-ro");
    EXPECT_EQ(m[2].source, "/dev/sdb1");   // no optional fields
    EXPECT_EQ(m[3].mountOptions, "rw,nosuid,idmapped");   // two optional fields
    EXPECT_EQ(m[3].superOptions, "ro,errors=remount-ro");
    EXPECT_FALSE(superblockReadOnlyAt(m, "/storage/0b1c2d3e-0000-4000-8000-00000000abcd"));
    EXPECT_TRUE(superblockReadOnlyAt(m, "/storage/B"));
    EXPECT_FALSE(superblockReadOnlyAt(m, "/storage/none"));
    // The topmost mount at a point decides.
    m.push_back(m[1]);
    m.back().superOptions = "ro";
    EXPECT_TRUE(superblockReadOnlyAt(m, "/storage/0b1c2d3e-0000-4000-8000-00000000abcd"));
    m.back().superOptions = "rw,errors=remount-ro,emergency_ro";
    EXPECT_TRUE(superblockReadOnlyAt(m, "/storage/0b1c2d3e-0000-4000-8000-00000000abcd"));
    EXPECT_TRUE(parseMountInfo("").empty());

    EXPECT_TRUE(hasMountOption("rw,nosuid,idmapped", "idmapped"));
    EXPECT_TRUE(hasMountOption("ro", "ro"));
    EXPECT_FALSE(hasMountOption("rw,errors=remount-ro", "ro"));
    EXPECT_FALSE(hasMountOption("", "ro"));
}

TEST(VolumeManager, ADeclinedDriveStaysReadOnlyAndIsNotAskedAgain) {
    // The saved list: one id per line; anything not shaped like an id is dropped.
    const std::set<std::string> ids = {kExtId, "1234-ABCD"};
    EXPECT_EQ(keptReadOnlyText(ids), std::string("0b1c2d3e-0000-4000-8000-00000000abcd\n1234-ABCD\n"));
    EXPECT_EQ(parseKeptReadOnly(keptReadOnlyText(ids)), ids);
    EXPECT_EQ(parseKeptReadOnly(std::string(kExtId) + "\n\n../etc\na b\n1234-ABCD"), ids);
    EXPECT_TRUE(parseKeptReadOnly("").empty());
    EXPECT_EQ(keptReadOnlyText({}), "");

    VolumeManager m;
    std::string err;
    EXPECT_FALSE(m.keepReadOnly(kExtId, &err));
    EXPECT_EQ(err, std::string("no mounted drive ") + kExtId);
    checkedExt(&m);
    m.onMountDone("mmcblk2p1", true, "", Ownership::NeedsDecision);
    m.takeChanged();
    ASSERT_TRUE(m.keepReadOnly(kExtId, &err)) << err;
    EXPECT_TRUE(m.takeChanged());
    EXPECT_EQ(m.keptReadOnly(), std::set<std::string>({kExtId}));
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::Declined);
    EXPECT_EQ(firstVolume(m.toJson())["ownership"].asString(), "declined");
    ASSERT_TRUE(m.keepReadOnly(kExtId, &err)) << err;   // again: nothing changes
    EXPECT_FALSE(m.takeChanged());

    // Pulled and inserted again: still declined, no question.
    m.onRemoved("mmcblk2p1");
    checkedExt(&m);
    m.onMountDone("mmcblk2p1", true, "", Ownership::NeedsDecision);
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::Declined);

    // The user asks after all: taken, and the decline is forgotten.
    std::vector<VolAction> a;
    ASSERT_TRUE(m.takeOwnership(kExtId, &a, &err)) << err;
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::TakeOwnership);
    m.onTakeOwnershipDone("mmcblk2p1", true, true, "");
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::Nano);
    EXPECT_TRUE(m.keptReadOnly().empty());
    EXPECT_FALSE(m.keepReadOnly(kExtId, &err));
    EXPECT_NE(err.find("no ownership decision pending"), std::string::npos);
    m.onRemoved("mmcblk2p1");
    checkedExt(&m);
    m.onMountDone("mmcblk2p1", true, "", Ownership::NeedsDecision);
    EXPECT_EQ(m.byId(kExtId)->ownership, Ownership::NeedsDecision);

    // Declines kept from earlier sessions apply to mounts and to adopted mounts.
    VolumeManager later;
    later.setKeptReadOnly({kExtId});
    checkedExt(&later);
    later.onMountDone("mmcblk2p1", true, "", Ownership::NeedsDecision);
    EXPECT_EQ(later.byId(kExtId)->ownership, Ownership::Declined);
    VolumeManager respawned;
    respawned.setKeptReadOnly({kExtId});
    respawned.adoptMounted("mmcblk2p1", kExtId, Ownership::NeedsDecision);
    respawned.onDevice(extDrive(), bootCard());
    EXPECT_EQ(respawned.byId(kExtId)->ownership, Ownership::Declined);
    // Only a pending decision becomes declined.
    VolumeManager mapped;
    mapped.setKeptReadOnly({kExtId});
    checkedExt(&mapped);
    mapped.onMountDone("mmcblk2p1", true, "", Ownership::Idmapped);
    EXPECT_EQ(mapped.byId(kExtId)->ownership, Ownership::Idmapped);
    EXPECT_FALSE(mapped.keepReadOnly(kExtId, &err));
}

TEST(VolumeManager, AFilesystemGoneReadOnlyIsAnErrorNotADecision) {
    VolumeManager m;
    checkedExt(&m);
    m.onMountDone("mmcblk2p1", true, "", Ownership::FsError);
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::Mounted);
    EXPECT_EQ(firstVolume(m.toJson())["ownership"].asString(), "fs_error");
    EXPECT_EQ(m.byId(kExtId)->error, "the filesystem went read-only after an error; check it on a computer");
    std::vector<VolAction> a;
    std::string err;
    EXPECT_FALSE(m.takeOwnership(kExtId, &a, &err));
    EXPECT_NE(err.find("read-only after an error"), std::string::npos);
    EXPECT_TRUE(a.empty());
    EXPECT_FALSE(m.keepReadOnly(kExtId, &err));
    EXPECT_STREQ(toString(Ownership::FsError), "fs_error");
    EXPECT_STREQ(toString(Ownership::Declined), "declined");

    // Found while taking the top folder: the writable mount was refused because of it.
    VolumeManager t;
    checkedExt(&t);
    t.onMountDone("mmcblk2p1", true, "", Ownership::NeedsDecision);
    t.onTakeOwnershipDone("mmcblk2p1", false, true, "writable mount: Device or resource busy", true);
    EXPECT_EQ(stateOf(t, "mmcblk2p1"), VolState::Mounted);
    EXPECT_EQ(t.byId(kExtId)->ownership, Ownership::FsError);
    EXPECT_NE(t.byId(kExtId)->error.find("read-only after an error"), std::string::npos);
}

// --- devices still held, and labels --------------------------------------------------------------

TEST(VolumeManager, ADriveAnEarlierMountStillHoldsIsNotMounted) {
    // A USB card reader keeps its device when the card is changed. The game still has a file of the card
    // before open, so that card's mount lives on: no check, no mount, and a copy elsewhere is used.
    VolumeManager m;
    std::vector<VolAction> a = m.onDevice(usbPart("sda1", "exfat", "9602-C755"), bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    const int job = a[0].job;
    m.takeChanged();
    EXPECT_TRUE(m.onFsckDone(job, kDriveStillHeld).empty());
    EXPECT_EQ(stateOf(m, "sda1"), VolState::CheckFailed);
    EXPECT_EQ(m.volumes().at("sda1").error, kStillHeldText);
    EXPECT_TRUE(m.takeChanged());
    a = m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "9602-C755"), bootCard());
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, VolActKind::Mount);
    EXPECT_EQ(a[0].dev, "mmcblk2p1");
    // Taken out and put in again, with the game closed: checked as ever.
    m.onRemoved("mmcblk2p1");
    m.onRemoved("sda1");
    a = m.onDevice(usbPart("sda1", "exfat", "9602-C755"), bootCard());
    EXPECT_EQ(count(a, VolActKind::Fsck), 1);
}

TEST(VolumeManager, ALabelCutInTheMiddleOfALetterHidesNoDrive) {
    // An ext4 label has 16 bytes: five of these letters and the first byte of a sixth. A reader refuses
    // a JSON file with that byte in it, and Nano would then have no drive at all.
    VolumeManager m;
    m.onDevice(withFs(part("mmcblk1", 5, "games", kTypeBasicData), "vfat", "1234-ABCD"), bootCard());
    BlockDev ext = usbPart("sda1", "ext4", "0b1c2d3e-0000-4000-8000-00000000abcd");
    const std::string letters = "\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0\xE3\x83\xBC\xE3\x83\xA0";
    ext.fs.label = letters + "\xE3";
    m.onDevice(ext, bootCard());
    json::Value root;
    std::string err;
    ASSERT_TRUE(json::parse(m.toText(), &root, &err)) << err;
    ASSERT_EQ(root["volumes"].size(), 2u);
    EXPECT_EQ(root["volumes"][size_t{0}]["id"].asString(), "1234-ABCD");
    EXPECT_EQ(root["volumes"][size_t{1}]["label"].asString(), letters + "\xEF\xBF\xBD");
}

// --- The disks that show nothing because of their partition table (volumes.json's wrong_table) ---

namespace {

using Disks = std::vector<std::string>;

// A partition the kernel shows from an older table: not where the card's own has it.
BlockDev leftOver(const std::string& disk, int n) {
    BlockDev d = withFs(part(disk, n, "games", ""), "exfat", "9602-C755");
    d.table = "mbr";
    d.whereListed = false;
    return d;
}

}  // namespace

TEST(WrongTable, ACardWithOnlyLeftOverPartitionsIsNamedOnce) {
    VolumeManager m;
    EXPECT_TRUE(m.wrongTableDisks().empty());
    EXPECT_EQ(m.toJson().find("wrong_table"), nullptr);   // a reader sees no difference on any other card
    m.onDevice(leftOver("mmcblk2", 1), bootCard());
    EXPECT_TRUE(m.takeChanged());
    m.onDevice(leftOver("mmcblk2", 6), bootCard());
    EXPECT_FALSE(m.takeChanged());                 // its second partition says nothing new
    m.onDevice(leftOver("mmcblk2", 1), bootCard());
    EXPECT_FALSE(m.takeChanged());                 // nor does another scan
    EXPECT_EQ(m.wrongTableDisks(), Disks{"mmcblk2"});
    const json::Value j = m.toJson();
    ASSERT_EQ(j["wrong_table"].size(), 1u);
    EXPECT_EQ(j["wrong_table"][size_t{0}].asString(), "mmcblk2");
    EXPECT_EQ(j["volumes"].size(), 0u);
}

TEST(WrongTable, ATableThatIsNoneOrBrokenCountsToo) {
    VolumeManager m;
    BlockDev d = part("mmcblk2", 1, "games", "");
    d.table = "";
    m.onDevice(d, bootCard());
    EXPECT_EQ(m.wrongTableDisks(), Disks{"mmcblk2"});
}

TEST(WrongTable, ACardThatCouldNotBeReadDoesNot) {
    VolumeManager m;
    BlockDev d = part("mmcblk2", 1, "games", "");
    d.table = "";
    d.tableUnread = true;
    EXPECT_FALSE(isDrive(d));
    m.onDevice(d, bootCard());
    EXPECT_TRUE(m.wrongTableDisks().empty());
}

TEST(WrongTable, NotWithAPartitionThatIsListedInAnyState) {
    // Whichever comes first.
    for (const bool driveFirst : {true, false}) {
        VolumeManager m;
        const BlockDev drive = withFs(part("mmcblk2", 1, "", kTypeBasicData), "vfat", "1234-ABCD");
        if (driveFirst) m.onDevice(drive, bootCard());
        m.onDevice(leftOver("mmcblk2", 6), bootCard());
        if (!driveFirst) m.onDevice(drive, bootCard());
        EXPECT_TRUE(m.wrongTableDisks().empty()) << driveFirst;
    }
    // One that is still being checked, and then failed: its own reason is the one to know.
    VolumeManager m;
    const std::vector<VolAction> a =
        m.onDevice(withFs(part("mmcblk2", 1, "", kTypeBasicData), "exfat", "1234-ABCD"), bootCard());
    ASSERT_EQ(count(a, VolActKind::Fsck), 1);
    m.onDevice(leftOver("mmcblk2", 6), bootCard());
    EXPECT_TRUE(m.wrongTableDisks().empty());
    m.onFsckDone(a[0].job, kDriveStillHeld);
    EXPECT_EQ(stateOf(m, "mmcblk2p1"), VolState::CheckFailed);
    EXPECT_TRUE(m.wrongTableDisks().empty());
    // One with a filesystem Thimsy does not know.
    VolumeManager n;
    n.onDevice(part("mmcblk2", 1, "", kTypeBasicData), bootCard());
    EXPECT_EQ(stateOf(n, "mmcblk2p1"), VolState::Unsupported);
    n.onDevice(leftOver("mmcblk2", 6), bootCard());
    EXPECT_TRUE(n.wrongTableDisks().empty());
}

TEST(WrongTable, AnotherDisksDriveDoesNotHideIt) {
    VolumeManager m;
    m.onDevice(withFs(part("mmcblk1", 5, "games", kTypeBasicData), "vfat", "9602-C755"), bootCard());
    m.onDevice(leftOver("mmcblk2", 6), bootCard());
    BlockDev usb = usbPart("sda1", "exfat", "4E21-0000");
    usb.table = "mbr";
    usb.whereListed = false;
    m.onDevice(usb, bootCard());
    EXPECT_EQ(m.wrongTableDisks(), (Disks{"mmcblk2", "sda"}));
}

TEST(WrongTable, NeverTheSystemsOwnDisks) {
    VolumeManager m;
    m.onDevice(leftOver("mmcblk1", 6), bootCard());   // the boot card
    BlockDev emmc = leftOver("mmcblk0", 6);
    emmc.emmc = true;
    m.onDevice(emmc, bootCard());
    EXPECT_TRUE(m.wrongTableDisks().empty());
    m.onDevice(leftOver("mmcblk2", 6), BootDisk());   // which one is the boot card is not known
    EXPECT_TRUE(m.wrongTableDisks().empty());
}

TEST(WrongTable, NotForPartitionsThatAreNeverDrives) {
    // Another system's card, all of it where its table has it: nothing is wrong with the table.
    VolumeManager m;
    for (const char* type : {"00", "ef", "12", "27", "82", "8e", "fd"}) {
        BlockDev d = part("mmcblk2", 1, "", type);
        d.table = "mbr";
        ASSERT_FALSE(isDrive(d)) << type;
        m.onDevice(d, bootCard());
        EXPECT_TRUE(m.wrongTableDisks().empty()) << type;
    }
    m.onDevice(part("mmcblk2", 2, "uboot", kTypeLinuxReserved), bootCard());
    EXPECT_TRUE(m.wrongTableDisks().empty());
}

TEST(WrongTable, ACardTakenOutIsForgottenAndNamedAgainWhenItIsBack) {
    VolumeManager m;
    m.onDevice(leftOver("mmcblk2", 1), bootCard());
    m.onDevice(leftOver("mmcblk2", 6), bootCard());
    m.takeChanged();
    m.onRemoved("mmcblk2p1");
    EXPECT_FALSE(m.takeChanged());
    m.onRemoved("mmcblk2p6");
    EXPECT_TRUE(m.takeChanged());
    EXPECT_TRUE(m.wrongTableDisks().empty());
    m.onDevice(leftOver("mmcblk2", 6), bootCard());
    EXPECT_TRUE(m.takeChanged());
    EXPECT_EQ(m.wrongTableDisks(), Disks{"mmcblk2"});
}
