// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Blkid against images built here byte by byte: exFAT, FAT32, FAT16, NTFS, BitLocker, ext4, GPT and MBR.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/VolumePolicy.h"
#include "gtest/gtest.h"
#include "io/Blkid.h"

using namespace thimsy::session;

namespace {

struct Image {
    std::vector<uint8_t> b;
    explicit Image(size_t size) : b(size, 0) {}
    void u8(size_t off, uint8_t v) { b[off] = v; }
    void u16(size_t off, uint16_t v) {
        b[off] = v & 0xFF;
        b[off + 1] = v >> 8;
    }
    void u32(size_t off, uint32_t v) {
        for (int i = 0; i < 4; ++i) b[off + i] = (v >> (8 * i)) & 0xFF;
    }
    void u64(size_t off, uint64_t v) {
        for (int i = 0; i < 8; ++i) b[off + i] = (v >> (8 * i)) & 0xFF;
    }
    void str(size_t off, const char* s) { memcpy(&b[off], s, strlen(s)); }
    void utf16(size_t off, const char* s) {
        for (size_t i = 0; s[i]; ++i) u16(off + 2 * i, static_cast<uint8_t>(s[i]));
    }
    Reader reader() const {
        return [this](uint64_t off, void* buf, size_t len) {
            if (off + len > b.size()) return false;
            memcpy(buf, &b[off], len);
            return true;
        };
    }
};

// GUID text -> GPT's mixed-endian bytes.
void guid(Image* img, size_t off, const char* text) {
    unsigned v[16];
    sscanf(text, "%2x%2x%2x%2x-%2x%2x-%2x%2x-%2x%2x-%2x%2x%2x%2x%2x%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
           &v[6], &v[7], &v[8], &v[9], &v[10], &v[11], &v[12], &v[13], &v[14], &v[15]);
    uint8_t order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    for (int i = 0; i < 16; ++i) img->b[off + i] = static_cast<uint8_t>(v[order[i]]);
}

// exFAT: 512-byte sectors, 8 sectors per cluster, heap at sector 64, root directory at cluster 4.
Image exfat(bool dirty, const char* label) {
    Image img(64 * 512 + 8 * 4096);
    img.u8(0, 0xEB);
    img.str(3, "EXFAT   ");
    img.u32(88, 64);        // ClusterHeapOffset
    img.u32(96, 4);         // FirstClusterOfRootDirectory
    img.u32(100, 0x9602C755);
    img.u16(106, dirty ? 0x0002 : 0);
    img.u8(108, 9);         // BytesPerSectorShift
    img.u8(109, 3);         // SectorsPerClusterShift
    img.u16(510, 0xAA55);
    size_t root = 64 * 512 + (4 - 2) * 4096;
    img.u8(root, 0x81);     // allocation bitmap entry first
    if (label) {
        img.u8(root + 32, 0x83);
        img.u8(root + 33, static_cast<uint8_t>(strlen(label)));
        img.utf16(root + 34, label);
    }
    return img;
}

// FAT32: 512-byte sectors, 1 sector per cluster, 32 reserved, 2 FATs of 600 sectors, root cluster 2.
Image fat32(bool bootDirty, bool fatClean, const char* rootLabel) {
    Image img(2 * 1024 * 1024);
    img.u8(0, 0xEB);
    img.u8(1, 0x58);
    img.u8(2, 0x90);
    img.str(3, "MSWIN4.1");
    img.u16(11, 512);
    img.u8(13, 1);
    img.u16(14, 32);
    img.u8(16, 2);
    img.u16(17, 0);
    img.u16(19, 0);
    img.u8(21, 0xF8);
    img.u16(22, 0);
    img.u32(32, 70000);
    img.u32(36, 600);
    img.u32(44, 2);
    img.u8(65, bootDirty ? 0x01 : 0x00);
    img.u8(66, 0x29);
    img.u32(67, 0x1234ABCD);
    img.str(71, "BOOTLABEL  ");
    img.str(82, "FAT32   ");
    img.u16(510, 0xAA55);
    size_t fat = 32 * 512;
    img.u32(fat, 0x0FFFFFF8);
    img.u32(fat + 4, fatClean ? 0x0FFFFFFF : 0x07FFFFFF);
    size_t root = (32 + 2 * 600) * 512;
    if (rootLabel) {
        img.str(root, "LONGNAME   ");  // a long-name entry first, skipped
        img.u8(root + 11, 0x0F);
        char name[12];
        snprintf(name, sizeof name, "%-11s", rootLabel);
        img.str(root + 32, name);
        img.u8(root + 32 + 11, 0x08);
    }
    return img;
}

// FAT16: 512-byte sectors, 4 sectors per cluster, 4 reserved, 2 FATs of 32 sectors, 512 root entries.
Image fat16(bool fatClean) {
    Image img(1024 * 1024);
    img.u8(0, 0xEB);
    img.u8(1, 0x3C);
    img.u8(2, 0x90);
    img.u16(11, 512);
    img.u8(13, 4);
    img.u16(14, 4);
    img.u8(16, 2);
    img.u16(17, 512);
    img.u16(19, 40000);
    img.u8(21, 0xF8);
    img.u16(22, 32);
    img.u8(37, 0);
    img.u8(38, 0x29);
    img.u32(39, 0x00C0FFEE);
    img.str(43, "NO NAME    ");
    img.str(54, "FAT16   ");
    img.u16(510, 0xAA55);
    size_t fat = 4 * 512;
    img.u16(fat, 0xFFF8);
    img.u16(fat + 2, fatClean ? 0xFFFF : 0x7FFF);
    return img;
}

Image ext4() {
    Image img(4096);
    img.u16(1024 + 56, 0xEF53);
    img.u16(1024 + 58, 0x0001);
    const uint8_t uuid[16] = {0x0b, 0x1c, 0x2d, 0x3e, 0x4f, 0x50, 0x41, 0x62, 0x83, 0x94, 0xa5, 0xb6, 0xc7, 0xd8, 0xe9, 0xfa};
    memcpy(&img.b[1024 + 104], uuid, 16);
    img.str(1024 + 120, "storage");
    return img;
}

// NTFS as Windows formats a small drive: 512-byte sectors, 4 KiB clusters, 1 KiB MFT records. The MFT is at
// cluster 4, the journal at cluster 16. Its places in the image:
constexpr size_t kNtfsMft = 4 * 4096, kNtfsLog = 16 * 4096, kNtfsVolume = kNtfsMft + 3 * 1024,
                 kNtfsLogRecord = kNtfsMft + 2 * 1024;

// Puts the block-end marks in place, as a record is written (call it last).
void ntfsProtect(Image* img, size_t at, size_t size) {
    const size_t usa = at + img->b[at + 4] + 256u * img->b[at + 5];
    img->u16(usa, 0x0007);
    for (size_t i = 0; i < size / 512; ++i) {
        const size_t end = at + 512 * (i + 1) - 2;
        img->u16(usa + 2 + 2 * i, static_cast<uint16_t>(img->b[end] | img->b[end + 1] << 8));
        img->u16(end, 0x0007);
    }
}

void ntfsRecordHead(Image* img, size_t at) {
    img->str(at, "FILE");
    img->u16(at + 4, 48);    // the update sequence
    img->u16(at + 6, 3);
    img->u16(at + 20, 56);   // the first attribute
    img->u16(at + 22, 1);    // in use
    img->u32(at + 28, 1024);
}

struct NtfsOpts {
    uint16_t volumeFlags = 0;
    const char* label = "GAMES";
    int log = 0;                 // 0: emptied (all 0xFF); 1: restart pages
    uint16_t inUse[2] = {0xFFFF, 0xFFFF}, logFlags[2] = {0, 0}, major[2] = {1, 1};
    uint64_t lsn[2] = {100, 101};
};

Image ntfs(const NtfsOpts& o = {}) {
    Image img(24 * 4096);
    img.u8(0, 0xEB);
    img.str(3, "NTFS    ");
    img.u16(11, 512);
    img.u8(13, 8);
    img.u8(21, 0xF8);
    img.u64(40, 24 * 8);     // sectors
    img.u64(48, 4);          // $MFT
    img.u64(56, 12);         // its mirror
    img.u8(64, 0xF6);        // 1 KiB records
    img.u8(68, 0x01);        // an index block is one cluster
    img.u64(72, 0x01D7A5B2C3E4F506ull);
    img.u16(510, 0xAA55);

    // $Volume: its name and its information.
    ntfsRecordHead(&img, kNtfsVolume);
    size_t at = kNtfsVolume + 56;
    const size_t chars = strlen(o.label), nameLen = (24 + 2 * chars + 7) / 8 * 8;
    img.u32(at, 0x60);
    img.u32(at + 4, static_cast<uint32_t>(nameLen));
    img.u32(at + 16, static_cast<uint32_t>(2 * chars));
    img.u16(at + 20, 24);
    img.utf16(at + 24, o.label);
    at += nameLen;
    img.u32(at, 0x70);
    img.u32(at + 4, 40);
    img.u32(at + 16, 12);
    img.u16(at + 20, 24);
    img.u8(at + 24 + 8, 3);
    img.u8(at + 24 + 9, 1);
    img.u16(at + 24 + 10, o.volumeFlags);
    at += 40;
    img.u32(at, 0xFFFFFFFF);
    img.u32(kNtfsVolume + 24, static_cast<uint32_t>(at + 8 - kNtfsVolume));
    ntfsProtect(&img, kNtfsVolume, 1024);

    // $LogFile: 16 KiB in two runs, the second one before the first.
    ntfsRecordHead(&img, kNtfsLogRecord);
    at = kNtfsLogRecord + 56;
    img.u32(at, 0x80);
    img.u32(at + 4, 72);
    img.u8(at + 8, 1);
    img.u64(at + 24, 3);        // the last cluster
    img.u16(at + 32, 64);       // where the runs are
    img.u64(at + 40, 16384);
    img.u64(at + 48, 16384);
    img.u64(at + 56, 16384);
    img.u8(at + 64, 0x11);      // 3 clusters at 16
    img.u8(at + 65, 3);
    img.u8(at + 66, 16);
    img.u8(at + 67, 0x11);      // 1 cluster at 16 - 2
    img.u8(at + 68, 1);
    img.u8(at + 69, 0xFE);
    img.u32(at + 72, 0xFFFFFFFF);
    img.u32(kNtfsLogRecord + 24, 56 + 72 + 8);
    ntfsProtect(&img, kNtfsLogRecord, 1024);

    memset(&img.b[kNtfsLog], 0xFF, 3 * 4096);
    for (int i = 0; o.log == 1 && i < 2; ++i) {
        const size_t p = kNtfsLog + 4096u * static_cast<size_t>(i);
        memset(&img.b[p], 0, 4096);
        img.str(p, "RSTR");
        img.u16(p + 4, 30);
        img.u16(p + 6, 9);
        img.u32(p + 16, 4096);
        img.u32(p + 20, 4096);
        img.u16(p + 24, 48);
        img.u16(p + 26, 1);
        img.u16(p + 28, o.major[i]);
        img.u64(p + 48, o.lsn[i]);
        img.u16(p + 48 + 12, o.inUse[i]);
        img.u16(p + 48 + 14, o.logFlags[i]);
        ntfsProtect(&img, p, 4096);
    }
    return img;
}

FsInfo probed(const Image& img) {
    FsInfo fs;
    probeFs(img.reader(), &fs);
    return fs;
}

// A GPT with Thimsy's card layout (E.6): entries 1-4 and optionally 5.
Image gpt(const char* gamesType) {
    Image img(64 * 512);
    img.u16(510, 0xAA55);
    img.u8(446 + 4, 0xEE);
    img.u32(446 + 8, 1);
    img.u32(446 + 12, 0xFFFFFFFF);
    const uint32_t count = 128, esize = 128;
    struct E {
        const char* type;
        const char* name;
        uint64_t first, last;
    } es[] = {
        {kTypeLinuxReserved, "uboot", 16384, 32767},
        {kTypeLinuxReserved, "boot", 49152, 131071},
        {"B921B045-1DF0-41C3-AF44-4C6F280D3FAE", "root", 212992, 2310143},
        {kTypeLinuxHome, "data", 4407296, 4931583},
        {gamesType, "games", 4931584, 30000000},
    };
    size_t arr = 2 * 512;
    for (int i = 0; i < 5; ++i) {
        if (!es[i].type) continue;
        size_t e = arr + i * esize;
        guid(&img, e, es[i].type);
        guid(&img, e + 16, "11111111-2222-3333-4444-555555555555");
        img.u8(e + 16, static_cast<uint8_t>(i + 1));
        img.u64(e + 32, es[i].first);
        img.u64(e + 40, es[i].last);
        img.utf16(e + 56, es[i].name);
    }
    size_t h = 512;
    img.str(h, "EFI PART");
    img.u32(h + 8, 0x00010000);
    img.u32(h + 12, 92);
    img.u64(h + 24, 1);
    img.u64(h + 72, 2);
    img.u32(h + 80, count);
    img.u32(h + 84, esize);
    img.u32(h + 88, crc32(&img.b[arr], count * esize));
    img.u32(h + 16, crc32(&img.b[h], 92));
    return img;
}

}  // namespace

TEST(Blkid, Crc32) {
    EXPECT_EQ(crc32("123456789", 9), 0xCBF43926u);
    EXPECT_EQ(crc32("", 0), 0u);
}

TEST(Blkid, ExfatSerialLabelAndDirtyFlag) {
    FsInfo fs;
    Image img = exfat(false, "THIMSY");
    ASSERT_TRUE(probeFs(img.reader(), &fs));
    EXPECT_EQ(fs.type, "exfat");
    EXPECT_EQ(fs.serial, "9602-C755");
    EXPECT_EQ(fs.label, "THIMSY");
    EXPECT_FALSE(fs.dirty);
    Image dirty = exfat(true, nullptr);
    ASSERT_TRUE(probeFs(dirty.reader(), &fs));
    EXPECT_TRUE(fs.dirty);
    EXPECT_EQ(fs.label, "");
}

TEST(Blkid, Fat32ReadsTheRootDirectoryLabelAndBothDirtyFlags) {
    FsInfo fs;
    Image clean = fat32(false, true, "GAMES");
    ASSERT_TRUE(probeFs(clean.reader(), &fs));
    EXPECT_EQ(fs.type, "vfat");
    EXPECT_EQ(fs.serial, "1234-ABCD");
    EXPECT_EQ(fs.label, "GAMES");
    EXPECT_FALSE(fs.dirty);
    Image noRootLabel = fat32(false, true, nullptr);
    ASSERT_TRUE(probeFs(noRootLabel.reader(), &fs));
    EXPECT_EQ(fs.label, "BOOTLABEL");
    Image bootDirty = fat32(true, true, nullptr);
    ASSERT_TRUE(probeFs(bootDirty.reader(), &fs));
    EXPECT_TRUE(fs.dirty);
    Image fatDirty = fat32(false, false, nullptr);
    ASSERT_TRUE(probeFs(fatDirty.reader(), &fs));
    EXPECT_TRUE(fs.dirty);
}

TEST(Blkid, Fat16) {
    FsInfo fs;
    Image img = fat16(true);
    ASSERT_TRUE(probeFs(img.reader(), &fs));
    EXPECT_EQ(fs.type, "vfat");
    EXPECT_EQ(fs.serial, "00C0-FFEE");
    EXPECT_EQ(fs.label, "");  // "NO NAME"
    EXPECT_FALSE(fs.dirty);
    Image dirty = fat16(false);
    ASSERT_TRUE(probeFs(dirty.reader(), &fs));
    EXPECT_TRUE(fs.dirty);
}

TEST(Blkid, NtfsSerialAndLabel) {
    const FsInfo fs = probed(ntfs());
    EXPECT_EQ(fs.type, "ntfs");
    EXPECT_EQ(fs.serial, "01D7A5B2C3E4F506");
    EXPECT_EQ(fs.label, "GAMES");
    EXPECT_FALSE(fs.dirty);
    NtfsOpts none;
    none.label = "";
    EXPECT_EQ(probed(ntfs(none)).label, "");
    EXPECT_FALSE(probed(ntfs(none)).dirty);
}

TEST(Blkid, ANtfsVolumeWindowsMarkedIsUnclean) {
    // Dirty, a journal to resize, to upgrade at the next mount, mounted by an old Windows; chkdsk at work.
    for (uint16_t flag : {0x0001, 0x0002, 0x0004, 0x0020, 0x4000, 0x8000}) {
        NtfsOpts o;
        o.volumeFlags = flag;
        const FsInfo fs = probed(ntfs(o));
        EXPECT_EQ(fs.type, "ntfs") << flag;
        EXPECT_TRUE(fs.dirty) << flag;
        EXPECT_EQ(fs.label, "GAMES") << flag;
    }
    NtfsOpts o;
    o.volumeFlags = 0x0010;   // says nothing of its state (its change journal is being deleted)
    EXPECT_FALSE(probed(ntfs(o)).dirty);
}

TEST(Blkid, ANtfsJournalStillOpenIsUnclean) {
    NtfsOpts closed;
    closed.log = 1;
    EXPECT_FALSE(probed(ntfs(closed)).dirty);
    struct Case {
        const char* what;
        uint16_t inUse[2], flags[2], major[2];
        uint64_t lsn[2];
        bool dirty;
    };
    const Case cases[] = {
        {"open in the newer page", {0xFFFF, 0}, {0, 0}, {1, 1}, {100, 101}, true},
        {"open in the newer page, the first", {0, 0xFFFF}, {0, 0}, {1, 1}, {102, 101}, true},
        {"open in the older page only", {0, 0xFFFF}, {0, 0}, {1, 1}, {100, 101}, false},
        {"a client is listed, but the volume was let go", {0, 0}, {2, 2}, {1, 1}, {100, 101}, false},
        {"Windows 8 and later has it in use", {0xFFFF, 0xFFFF}, {2, 2}, {2, 2}, {100, 101}, true},
        {"the newer of the two only", {0xFFFF, 0xFFFF}, {2, 2}, {1, 2}, {100, 101}, true},
        {"neither is newer, and one is open", {0xFFFF, 0}, {0, 0}, {1, 1}, {100, 100}, true},
    };
    for (const Case& c : cases) {
        NtfsOpts o;
        o.log = 1;
        for (int i = 0; i < 2; ++i) {
            o.inUse[i] = c.inUse[i];
            o.logFlags[i] = c.flags[i];
            o.major[i] = c.major[i];
            o.lsn[i] = c.lsn[i];
        }
        EXPECT_EQ(probed(ntfs(o)).dirty, c.dirty) << c.what;
    }
}

TEST(Blkid, ANtfsJournalThatCannotBeUnderstoodIsUnclean) {
    NtfsOpts o;
    o.log = 1;
    const Image good = ntfs(o);
    struct Case {
        const char* what;
        size_t off;
        uint8_t v;
    };
    const Case cases[] = {
        {"a torn page", kNtfsLog + 4096 + 1022, 0x55},
        {"no page", kNtfsLog, 'X'},
        {"a page size of nothing", kNtfsLog + 17, 0},
        {"an odd page size", kNtfsLog + 16, 1},
        {"a restart area past its block", kNtfsLog + 25, 0xFF},
        {"an update sequence past its block", kNtfsLog + 5, 0xFF},
        {"runs past the attribute", kNtfsLogRecord + 56 + 32, 0xF0},
        {"a run past the drive", kNtfsLogRecord + 56 + 66, 23},
        {"a run before the drive", kNtfsLogRecord + 56 + 66, 0x80},
        {"a sparse run", kNtfsLogRecord + 56 + 64, 0x01},
        {"a run length of 15 bytes", kNtfsLogRecord + 56 + 64, 0x1F},
        {"a compressed journal", kNtfsLogRecord + 56 + 12, 1},
        {"a journal in its record", kNtfsLogRecord + 56 + 8, 0},
        {"a journal of no size", kNtfsLogRecord + 56 + 49, 0},
        {"room for a journal of 1 TB", kNtfsLogRecord + 56 + 45, 1},
        {"a journal of 1 TB", kNtfsLogRecord + 56 + 53, 1},
        {"a journal of which 1 TB was written", kNtfsLogRecord + 56 + 61, 1},
        {"an attribute of no length", kNtfsLogRecord + 56 + 4, 0},
        {"an attribute past its record", kNtfsLogRecord + 56 + 6, 1},
        {"a journal that is deleted", kNtfsLogRecord + 22, 0},
        {"no $Volume", kNtfsVolume, 'B'},
        {"a torn $Volume", kNtfsVolume + 510, 0x55},
        {"attributes that start nowhere", kNtfsVolume + 21, 0xFF},
    };
    ASSERT_FALSE(probed(good).dirty);
    for (const Case& c : cases) {
        Image img = good;
        img.u8(c.off, c.v);
        const FsInfo fs = probed(img);
        EXPECT_EQ(fs.type, "ntfs") << c.what;
        EXPECT_EQ(fs.serial, "01D7A5B2C3E4F506") << c.what;
        EXPECT_TRUE(fs.dirty) << c.what;
    }
    // One stray byte in a journal that says it is empty.
    Image stray = ntfs();
    stray.u8(kNtfsLog + 5000, 0);
    EXPECT_TRUE(probed(stray).dirty);
}

TEST(Blkid, ANtfsBootSectorThatCannotBeTrueIsNoFilesystem) {
    const Image good = ntfs();
    struct Case {
        const char* what;
        size_t off;
        uint64_t v;
        int bytes;
    };
    const Case cases[] = {
        {"no signature", 510, 0, 2},
        {"a sector of 100 bytes", 11, 100, 2},
        {"no sectors in a cluster", 13, 0, 1},
        {"three sectors in a cluster", 13, 3, 1},
        {"a cluster of 4 MiB", 13, 0xF3, 1},
        {"a FAT's reserved sectors", 14, 32, 2},
        {"a FAT's sector count", 32, 70000, 4},
        {"no clusters", 40, 7, 8},
        {"more clusters than there can be", 40, ~0ull, 8},
        {"no MFT", 48, 0, 8},
        {"the MFT past the end", 48, 24, 8},
        {"its mirror past the end", 56, ~0ull, 8},
        {"no record size", 64, 0, 1},
        {"a record of 256 bytes", 64, 0xF8, 1},
        {"a record of 2 GiB", 64, 0xE1, 1},
        {"a record of two clusters", 64, 2, 1},
        {"no index size", 68, 0, 1},
    };
    for (const Case& c : cases) {
        Image img = good;
        for (int i = 0; i < c.bytes; ++i) img.u8(c.off + static_cast<size_t>(i), (c.v >> (8 * i)) & 0xFF);
        EXPECT_EQ(probed(img).type, "") << c.what;
    }
    // Nor is an ext4 superblock looked for behind it, left from what the drive was before.
    Image old = good;
    old.u64(48, 0);
    const Image ext = ext4();
    memcpy(&old.b[1024], &ext.b[1024], 1024);
    EXPECT_EQ(probed(old).type, "");
}

// Whatever a drive holds, the probe reads inside its own buffers (this runs under the sanitizers) and ends.
TEST(Blkid, ANtfsImageWithAnyByteChangedIsReadSafely) {
    NtfsOpts o;
    o.log = 1;
    const Image good = ntfs(o);
    std::vector<size_t> places;
    for (size_t i = 0; i < 80; ++i) places.push_back(i);
    for (size_t at : {kNtfsVolume, kNtfsLogRecord, kNtfsLog}) {
        for (size_t i = 0; i < 160; ++i) places.push_back(at + i);
    }
    Image img = good;
    for (size_t at : places) {
        for (int v : {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF}) {
            img.b[at] = static_cast<uint8_t>(v);
            const FsInfo fs = probed(img);
            EXPECT_TRUE(fs.type.empty() || fs.type == "ntfs") << at;
        }
        img.b[at] = good.b[at];
    }
}

TEST(Blkid, ABitlockerDriveIsKnownByItsOwnSignature) {
    Image fixed = ntfs();
    fixed.str(3, "-FVE-FS-");
    EXPECT_EQ(probed(fixed).type, "bitlocker");
    EXPECT_EQ(probed(fixed).serial, "");
    // To Go on a USB drive: a FAT32 drive to look at, which must not be written to as one.
    const uint8_t toGo[16] = {0x3b, 0xd6, 0x67, 0x49, 0x29, 0x2e, 0xd8, 0x4a,
                              0x83, 0x99, 0xf6, 0xa3, 0x39, 0xe3, 0xd0, 0x01};
    const uint8_t usedOnly[16] = {0x3b, 0x4d, 0xa8, 0x92, 0x80, 0xdd, 0x0e, 0x4d,
                                  0x9e, 0x4e, 0xb1, 0xe3, 0x28, 0x4e, 0xae, 0xd8};
    for (const uint8_t* id : {toGo, usedOnly}) {
        Image usb = fat32(false, true, "GAMES");
        ASSERT_EQ(probed(usb).type, "vfat");
        memcpy(&usb.b[424], id, 16);
        EXPECT_EQ(probed(usb).type, "bitlocker");
        EXPECT_EQ(probed(usb).label, "");
    }
}

TEST(Blkid, AHibernatedWindowsIsToldByItsFile) {
    char tmpl[] = "/tmp/thimsy-hiber-XXXXXX";
    ASSERT_NE(mkdtemp(tmpl), nullptr);
    const std::string root = tmpl, file = root + "/hiberfil.sys";
    auto put = [&](const std::string& bytes) {
        FILE* f = fopen(file.c_str(), "w");
        ASSERT_NE(f, nullptr);
        fwrite(bytes.data(), 1, bytes.size(), f);
        fclose(f);
    };
    EXPECT_FALSE(windowsHibernated(root));   // most drives
    put(std::string(8192, '\0'));
    EXPECT_FALSE(windowsHibernated(root));   // Windows is awake, or was shut down
    std::string asleep(8192, '\0');
    asleep.replace(0, 4, "HIBR");
    put(asleep);
    EXPECT_TRUE(windowsHibernated(root));
    put("short");
    EXPECT_TRUE(windowsHibernated(root));
    unlink(file.c_str());
    ASSERT_EQ(symlink("/etc/passwd", file.c_str()), 0);
    EXPECT_FALSE(windowsHibernated(root));   // a link is not followed
    unlink(file.c_str());
    ASSERT_EQ(mkfifo(file.c_str(), 0600), 0);
    EXPECT_FALSE(windowsHibernated(root));   // and nothing is waited for
    unlink(file.c_str());
    rmdir(root.c_str());
}

TEST(Blkid, Ext4UuidAndLabel) {
    FsInfo fs;
    Image img = ext4();
    ASSERT_TRUE(probeFs(img.reader(), &fs));
    EXPECT_EQ(fs.type, "ext4");
    EXPECT_EQ(fs.serial, "0b1c2d3e-4f50-4162-8394-a5b6c7d8e9fa");
    EXPECT_EQ(fs.label, "storage");
}

TEST(Blkid, NothingKnown) {
    FsInfo fs;
    Image zero(8192);
    EXPECT_FALSE(probeFs(zero.reader(), &fs));
    EXPECT_EQ(fs.type, "");
    Image ntfs(8192);
    ntfs.u8(0, 0xEB);
    ntfs.str(3, "NTFS    ");
    ntfs.u16(11, 512);
    ntfs.u8(13, 8);
    ntfs.u16(510, 0xAA55);
    EXPECT_FALSE(probeFs(ntfs.reader(), &fs));
}

TEST(Blkid, GptEntriesWithTypesAndNames) {
    PartTable t;
    std::string err;
    Image img = gpt(kTypeBasicData);
    ASSERT_TRUE(readPartTable(img.reader(), 512, &t, &err));
    EXPECT_EQ(t.scheme, "gpt");
    ASSERT_EQ(t.entries.size(), 5u);
    ASSERT_NE(t.entry(5), nullptr);
    EXPECT_EQ(t.entry(5)->type, kTypeBasicData);
    EXPECT_EQ(t.entry(5)->name, "games");
    EXPECT_EQ(t.entry(4)->type, kTypeLinuxHome);
    EXPECT_EQ(t.entry(1)->type, kTypeLinuxReserved);
    EXPECT_EQ(t.entry(1)->name, "uboot");
    EXPECT_EQ(t.entry(6), nullptr);
    Image reserved = gpt(kTypeLinuxReserved);
    ASSERT_TRUE(readPartTable(reserved.reader(), 512, &t, &err));
    EXPECT_EQ(t.entry(5)->type, kTypeLinuxReserved);
}

TEST(Blkid, GptWithABadCrcIsRefused) {
    PartTable t;
    std::string err;
    Image img = gpt(kTypeBasicData);
    img.b[2 * 512 + 4 * 128 + 56] ^= 1;  // the games name, without fixing the array CRC
    EXPECT_FALSE(readPartTable(img.reader(), 512, &t, &err));
    EXPECT_NE(err.find("CRC"), std::string::npos);
    EXPECT_EQ(t.scheme, "");
}

// The image with a card's length: its GPT also in its last 33 sectors, as the backup.
static Image withBackup(const Image& primary) {
    const size_t sectors = 128, array = sectors - 33, header = sectors - 1;
    Image img(sectors * 512);
    memcpy(img.b.data(), primary.b.data(), primary.b.size());
    memcpy(&img.b[array * 512], &primary.b[2 * 512], 32 * 512);
    memcpy(&img.b[header * 512], &primary.b[512], 512);
    const size_t h = header * 512;
    img.u64(h + 24, header);
    img.u64(h + 72, array);
    img.u32(h + 16, 0);
    img.u32(h + 16, crc32(&img.b[h], 92));
    return img;
}

TEST(Blkid, ATornPrimaryGptIsReadFromItsBackup) {
    // The kernel and U-Boot do the same: without it the boot card's games were not found, and every
    // partition of another card counted as a drive.
    Image img = withBackup(gpt(kTypeBasicData));
    img.b[512 + 60] ^= 1;   // the primary header
    PartTable t;
    std::string err;
    ASSERT_TRUE(readPartTable(img.reader(), 512, &t, &err, img.b.size())) << err;
    EXPECT_EQ(t.scheme, "gpt");
    ASSERT_NE(t.entry(5), nullptr);
    EXPECT_EQ(t.entry(5)->type, kTypeBasicData);
    EXPECT_EQ(t.entry(4)->type, kTypeLinuxHome);
    // Both torn: what is wrong with the primary is said.
    img.b[127 * 512 + 60] ^= 1;
    EXPECT_FALSE(readPartTable(img.reader(), 512, &t, &err, img.b.size()));
    EXPECT_NE(err.find("CRC"), std::string::npos);
    EXPECT_EQ(t.scheme, "");
}

TEST(Blkid, AnOlderGptBesideAnMbrIsNotTheCardsTable) {
    // A Thimsy card with another system's MBR image written over its start: the old GPT is still at the
    // card's end, and with some tools at its start too.
    Image img = withBackup(gpt(kTypeBasicData));
    img.u8(446 + 4, 0x0C);
    img.u32(446 + 8, 8192);
    img.u32(446 + 12, 100000);
    PartTable t;
    ASSERT_TRUE(readPartTable(img.reader(), 512, &t, nullptr, img.b.size()));
    EXPECT_EQ(t.scheme, "mbr");
    ASSERT_EQ(t.entries.size(), 1u);
    EXPECT_TRUE(partitionIsWhereListed(t, 1, 8192, 0, 512));
    EXPECT_FALSE(partitionIsWhereListed(t, 1, 16384, 0, 512));     // the old uboot
    EXPECT_FALSE(partitionIsWhereListed(t, 5, 4931584, 0, 512));   // the old games
    // An old partition that starts where the new one does, but ends inside its filesystem.
    EXPECT_TRUE(partitionIsWhereListed(t, 1, 8192, 100000, 512));
    EXPECT_FALSE(partitionIsWhereListed(t, 1, 8192, 16384, 512));
    // A filesystem with no table at all, on a card that had one: its boot code is where an MBR's
    // entries are.
    img.u8(446, 0x20);
    EXPECT_FALSE(readPartTable(img.reader(), 512, &t, nullptr, img.b.size()));
}

TEST(Blkid, ACardThatCannotBeReadIsNotAWrongTable) {
    PartTable t;
    EXPECT_FALSE(readPartTableFile("/dev/thimsy-no-such-device", 512, &t));
    EXPECT_TRUE(t.unread);
    char path[] = "/tmp/thimsy-table-XXXXXX";
    const int fd = mkstemp(path);
    ASSERT_GE(fd, 0);
    // No length: a reader whose card was just pulled.
    EXPECT_FALSE(readPartTableFile(path, 512, &t));
    EXPECT_TRUE(t.unread);
    // Read, and no table there.
    ASSERT_EQ(ftruncate(fd, 128 * 512), 0);
    EXPECT_FALSE(readPartTableFile(path, 512, &t));
    EXPECT_FALSE(t.unread);
    // A GPT whose entries would lie past the card's end: read, and wrong.
    Image img = gpt(kTypeBasicData);
    img.u64(512 + 72, 1000000);
    img.u32(512 + 16, 0);
    img.u32(512 + 16, crc32(&img.b[512], 92));
    ASSERT_EQ(pwrite(fd, img.b.data(), img.b.size(), 0), static_cast<ssize_t>(img.b.size()));
    EXPECT_FALSE(readPartTableFile(path, 512, &t));
    EXPECT_FALSE(t.unread);
    close(fd);
    unlink(path);
}

TEST(Blkid, WhereATablesPartitionsAre) {
    PartTable t;
    ASSERT_TRUE(readPartTable(gpt(kTypeBasicData).reader(), 512, &t));
    EXPECT_TRUE(partitionIsWhereListed(t, 5, 4931584, 0, 512));
    EXPECT_TRUE(partitionIsWhereListed(t, 5, 0, 0, 512));          // the kernel's start not known
    EXPECT_FALSE(partitionIsWhereListed(t, 5, 4931585, 0, 512));
    EXPECT_FALSE(partitionIsWhereListed(t, 6, 4931584, 0, 512));
    EXPECT_TRUE(partitionIsWhereListed(t, 5, 4931584ull * 8, 0, 4096));   // a drive with 4096-byte sectors
    // Logical partitions, which the table read does not list, lie in the extended one.
    Image img(4096);
    img.u16(510, 0xAA55);
    img.u8(446 + 4, 0x0C);
    img.u32(446 + 8, 2048);
    img.u32(446 + 12, 100000);
    img.u8(446 + 16 + 4, 0x0F);
    img.u32(446 + 16 + 8, 102048);
    img.u32(446 + 16 + 12, 5000);
    ASSERT_TRUE(readPartTable(img.reader(), 512, &t));
    EXPECT_TRUE(partitionIsWhereListed(t, 5, 104096, 0, 512));
    EXPECT_FALSE(partitionIsWhereListed(t, 5, 4931584, 0, 512));
    EXPECT_FALSE(partitionIsWhereListed(t, 3, 104096, 0, 512));
    EXPECT_TRUE(partitionIsWhereListed(t, 5, 104096, 2952, 512));      // up to the extended one's end
    EXPECT_FALSE(partitionIsWhereListed(t, 5, 104096, 2953, 512));     // an old one that goes on past it
}

TEST(Blkid, AnOldPartitionInsideTodaysExtendedOneIsToldByTheKernelsPartUuid) {
    // A smaller MBR image written raw over a Thimsy card, its extended partition then grown to the card's
    // end: the kernel takes the old GPT there, and its info (5) and games (6) lie inside the extended one.
    Image img(4096);
    img.u16(510, 0xAA55);
    img.u8(446 + 4, 0x0C);
    img.u32(446 + 8, 2048);
    img.u32(446 + 12, 100000);
    img.u8(446 + 16 + 4, 0x05);
    img.u32(446 + 16 + 8, 102048);
    img.u32(446 + 16 + 12, 60000000);
    PartTable t;
    ASSERT_TRUE(readPartTable(img.reader(), 512, &t));
    const std::string gptUuid = "0fc63daf-8483-4772-8e79-3d69d8477de4";
    EXPECT_FALSE(partitionIsWhereListed(t, 5, 4931584, 32768, 512, gptUuid));      // the old info
    EXPECT_FALSE(partitionIsWhereListed(t, 6, 5066752, 50000000, 512, gptUuid));   // the old games
    // The card's own logical partitions, with the PARTUUID an MBR's have, and with none.
    EXPECT_TRUE(partitionIsWhereListed(t, 5, 104096, 4000000, 512, "1a2b3c4d-05"));
    EXPECT_TRUE(partitionIsWhereListed(t, 6, 5066752, 50000000, 512, "00000000-06"));
    EXPECT_TRUE(partitionIsWhereListed(t, 6, 5066752, 50000000, 512, ""));
    // A primary partition that today's table has at that very place and length stays the card's own,
    // whichever table the kernel read it from.
    EXPECT_TRUE(partitionIsWhereListed(t, 1, 2048, 100000, 512, gptUuid));
    // And on a GPT card every partition has a GUID.
    ASSERT_TRUE(readPartTable(gpt(kTypeBasicData).reader(), 512, &t));
    EXPECT_TRUE(partitionIsWhereListed(t, 5, 4931584, 0, 512, gptUuid));
}

TEST(Blkid, AnIsoImagesPartitionWithNoTypeIsInItsTable) {
    // A Linux installer written to a stick: the whole image is a partition of type 00 from sector 0, which
    // the kernel shows, and its EFI files are a second one inside it.
    Image img(4096);
    img.u16(510, 0xAA55);
    img.u8(446, 0x80);
    img.u32(446 + 12, 1000000);
    img.u8(446 + 16 + 4, 0xEF);
    img.u32(446 + 16 + 8, 4000);
    img.u32(446 + 16 + 12, 9000);
    PartTable t;
    ASSERT_TRUE(readPartTable(img.reader(), 512, &t));
    ASSERT_EQ(t.entries.size(), 2u);   // the two empty entries, type 00 with no length, are none
    EXPECT_EQ(t.entry(1)->type, "00");
    EXPECT_TRUE(partitionIsWhereListed(t, 1, 0, 1000000, 512));
    EXPECT_TRUE(partitionIsWhereListed(t, 2, 4000, 9000, 512));
    EXPECT_FALSE(partitionIsWhereListed(t, 1, 16384, 8192, 512));   // an older table's first
}

TEST(Blkid, AnMbrPartitionPastTheCardsEndIsStillTheCardsOwn) {
    // Some cameras write such an entry; the kernel cuts the partition at the card's end.
    Image img(128 * 512);
    img.u16(510, 0xAA55);
    img.u8(446 + 4, 0x0C);
    img.u32(446 + 8, 32);
    img.u32(446 + 12, 1000);
    PartTable t;
    ASSERT_TRUE(readPartTable(img.reader(), 512, &t, nullptr, img.b.size()));
    EXPECT_TRUE(partitionIsWhereListed(t, 1, 32, 96, 512));
    EXPECT_FALSE(partitionIsWhereListed(t, 1, 32, 48, 512));
}

TEST(Blkid, AFileOrAMissingNodeIsHeldByNothing) {
    EXPECT_EQ(deviceHold("/dev/thimsy-no-such-device"), DeviceHold::Free);   // a card that was pulled
    char path[] = "/tmp/thimsy-hold-XXXXXX";
    const int fd = mkstemp(path);
    ASSERT_GE(fd, 0);
    EXPECT_EQ(deviceHold(path), DeviceHold::Free);
    close(fd);
    unlink(path);
}

TEST(Blkid, MbrTypes) {
    Image img(4096);
    img.u16(510, 0xAA55);
    img.u8(446 + 4, 0x0C);
    img.u32(446 + 8, 2048);
    img.u32(446 + 12, 100000);
    img.u8(446 + 16 + 4, 0x05);
    img.u32(446 + 16 + 8, 102048);
    img.u32(446 + 16 + 12, 5000);
    PartTable t;
    ASSERT_TRUE(readPartTable(img.reader(), 512, &t));
    EXPECT_EQ(t.scheme, "mbr");
    ASSERT_EQ(t.entries.size(), 2u);
    EXPECT_EQ(t.entry(1)->type, "0c");
    EXPECT_EQ(t.entry(2)->type, "05");
    Image none(4096);
    EXPECT_FALSE(readPartTable(none.reader(), 512, &t));
}

TEST(Blkid, GuidText) {
    Image img(16);
    guid(&img, 0, kTypeBasicData);
    EXPECT_EQ(guidToString(img.b.data(), true), kTypeBasicData);
    EXPECT_EQ(guidToString(img.b.data(), false), "ebd0a0a2-b9e5-4433-87c0-68b6b72699c7");
}
