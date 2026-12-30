// Host tests for NanoArchive (zip via libziparchive, 7z via the LZMA SDK), and comic book manual pages
// read through it (NanoManual).
//
// Zips are built byte by byte at test time so hostile layouts (names, flags, attributes, declared
// sizes) can be written exactly. The 7z fixtures in test/fixtures/archive/ were written by a small
// generator: good.7z (files, a folder, an empty file, "../up.txt", a link, a UTF-8 name), bad.7z
// (good.7z with a damaged stream), copy.7z (method Copy), aes.7z (AES coder), huge.7z (a 600 MB
// declared solid block) and trunc.7z (cut short).

#include "NanoArchive.h"
#include "NanoArchiveMem.h"
#include "NanoManual.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <zlib.h>

#include <linux/magic.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "../unit/nano_test_util.h"

using nanoarc::EntryData;
using nanoarc::Err;
using nanoarc::ExtractResult;
using nanoarc::Format;
using nanoarc::Index;
using nanoarc::Progress;

namespace {

struct ZEntry {
    std::string name;
    std::string data;
    bool deflate = true;
    int64_t declSize = -1;        // uncompressed size to declare; -1 = the real one
    uint16_t flags = 0x0800;      // bit 11: names are UTF-8
    uint32_t mode = 0100644;      // unix mode, stored in the high half of the external attributes
    int method = -1;              // compression method to declare; -1 = the one used
};

void put16(std::string& s, uint16_t v) { s.push_back((char)(v & 0xFF)); s.push_back((char)(v >> 8)); }
void put32(std::string& s, uint32_t v) { put16(s, (uint16_t)(v & 0xFFFF)); put16(s, (uint16_t)(v >> 16)); }

std::string rawDeflate(const std::string& in) {
    z_stream z{};
    deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    std::string out(deflateBound(&z, in.size()) + 16, '\0');
    z.next_in = (Bytef*)in.data();
    z.avail_in = (uInt)in.size();
    z.next_out = (Bytef*)&out[0];
    z.avail_out = (uInt)out.size();
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

std::string buildZip(const std::vector<ZEntry>& entries) {
    std::string out, cd;
    for (const ZEntry& e : entries) {
        const std::string body = e.deflate ? rawDeflate(e.data) : e.data;
        const uint32_t crc = (uint32_t)crc32(0, (const Bytef*)e.data.data(), (uInt)e.data.size());
        const uint32_t usize = e.declSize >= 0 ? (uint32_t)e.declSize : (uint32_t)e.data.size();
        const uint32_t off = (uint32_t)out.size();
        const uint16_t method = (uint16_t)(e.method >= 0 ? e.method : e.deflate ? 8 : 0);
        put32(out, 0x04034b50); put16(out, 20); put16(out, e.flags); put16(out, method);
        put16(out, 0); put16(out, 0x21); put32(out, crc); put32(out, (uint32_t)body.size());
        put32(out, usize); put16(out, (uint16_t)e.name.size()); put16(out, 0);
        out += e.name;
        out += body;
        put32(cd, 0x02014b50); put16(cd, (3 << 8) | 20); put16(cd, 20); put16(cd, e.flags);
        put16(cd, method); put16(cd, 0); put16(cd, 0x21); put32(cd, crc);
        put32(cd, (uint32_t)body.size()); put32(cd, usize); put16(cd, (uint16_t)e.name.size());
        put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0); put32(cd, e.mode << 16); put32(cd, off);
        cd += e.name;
    }
    const uint32_t cdOff = (uint32_t)out.size();
    out += cd;
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0); put16(out, (uint16_t)entries.size());
    put16(out, (uint16_t)entries.size()); put32(out, (uint32_t)cd.size()); put32(out, cdOff); put16(out, 0);
    return out;
}

void writeFile(const std::string& path, const std::string& data) {
    std::ofstream f(path, std::ios::binary);
    f << data;
}

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool exists(const std::string& p) { struct stat st; return lstat(p.c_str(), &st) == 0; }

int countEntries(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return -1;
    int n = 0;
    while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) n++;
    closedir(d);
    return n;
}

void removeTree(const std::string& p) {
    struct stat st;
    if (lstat(p.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(p.c_str())) {
            while (dirent* e = readdir(d))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) removeTree(p + "/" + e->d_name);
            closedir(d);
        }
        rmdir(p.c_str());
    } else {
        unlink(p.c_str());
    }
}

class ArchiveTest : public ::testing::Test {
protected:
    void SetUp() override {
        tmp = nanotest::makeTempDir("arc");
        ASSERT_FALSE(tmp.empty());
    }
    void TearDown() override {
        nanoarc::testMemAvailableKb() = -1;
        nanoarc::testMemTotalKb() = -1;
        removeTree(tmp);
    }
    std::string zip(const std::string& name, const std::vector<ZEntry>& entries) {
        const std::string p = tmp + "/" + name;
        writeFile(p, buildZip(entries));
        return p;
    }
    ExtractResult extractAll(const std::string& arc, const std::string& dest, bool newFolder = true) {
        Progress p;
        return nanoarc::extract(arc, "", dest, newFolder, p);
    }
    std::string tmp;
};

bool hasEntry(const Index& idx, const std::string& path) {
    for (const auto& e : idx.entries) if (e.path == path) return true;
    return false;
}

// This file is built twice. Without a RAR reader (Android's gammaos_nano_archive_tests, and
// archive.mk's check-archive) RAR is refused as an unsupported format (Err::Rar). With one
// (NANO_FEATURE_ARCHIVE_RAR: archive.mk's check-archive-rar, over platform/linux/ArchiveRar.cpp on
// libarchive, as Linux's image builds Nano) a RAR is read. A RAR stub (its signature and nothing
// more) then gives no entries and is never refused as unsupported: the reader finds it damaged
// (Corrupt), or an empty archive, as libarchive reads it.
void expectRarStub(const Index& idx) {
#ifdef NANO_FEATURE_ARCHIVE_RAR
    EXPECT_NE(idx.err, Err::Rar);
    EXPECT_FALSE(nanomanual::unsupportedFormat(idx.err));
    EXPECT_TRUE(idx.entries.empty());
#else
    EXPECT_EQ(idx.err, Err::Rar);
    EXPECT_TRUE(nanomanual::unsupportedFormat(idx.err));
#endif
}

// readEntry on a RAR stub: Err::Rar without a reader; with one, the entry is not there (Open) or the
// stub is damaged (Corrupt).
void expectRarStubEntry(const EntryData& d) {
#ifdef NANO_FEATURE_ARCHIVE_RAR
    EXPECT_TRUE(d.err == Err::Open || d.err == Err::Corrupt) << (int)d.err;
#else
    EXPECT_EQ(d.err, Err::Rar);
#endif
    EXPECT_TRUE(d.data.empty());
}

TEST(ArchiveFormat, ByExtension) {
    EXPECT_EQ(nanoarc::formatFromName("a.zip"), nanoarc::Format::Zip);
    EXPECT_EQ(nanoarc::formatFromName("A.ZIP"), nanoarc::Format::Zip);
    EXPECT_EQ(nanoarc::formatFromName("b.7z"), nanoarc::Format::SevenZip);
    EXPECT_EQ(nanoarc::formatFromName("c.rar"), nanoarc::Format::Rar);
    EXPECT_EQ(nanoarc::formatFromName("d.txt"), nanoarc::Format::None);
}

Format magic(const std::string& head) {
    return nanoarc::formatFromMagic(reinterpret_cast<const uint8_t*>(head.data()), head.size());
}

TEST(ArchiveFormat, ByMagic) {
    EXPECT_EQ(magic(std::string("PK\x03\x04\x14\x00", 6)), Format::Zip);
    EXPECT_EQ(magic(std::string("PK\x05\x06", 4)), Format::Zip);   // an empty zip
    EXPECT_EQ(magic(std::string("7z\xBC\xAF\x27\x1C\x00\x04", 8)), Format::SevenZip);
    EXPECT_EQ(magic(std::string("Rar!\x1A\x07\x00", 7)), Format::Rar);       // RAR 4
    EXPECT_EQ(magic(std::string("Rar!\x1A\x07\x01\x00", 8)), Format::Rar);   // RAR 5
    // Too short, or close but not it.
    EXPECT_EQ(magic(std::string("PK\x03", 3)), Format::None);
    EXPECT_EQ(magic(std::string("7z\xBC\xAF\x27", 5)), Format::None);
    EXPECT_EQ(magic(std::string("Rar!\x1A\x08", 6)), Format::None);
    EXPECT_EQ(magic("%PDF-1.4"), Format::None);
    EXPECT_EQ(magic(""), Format::None);
    EXPECT_EQ(nanoarc::formatFromMagic(nullptr, 0), Format::None);
}

TEST(ArchiveFormat, WhatThisBackEndReads) {
    EXPECT_TRUE(nanoarc::canRead(Format::Zip));
    EXPECT_TRUE(nanoarc::canRead(Format::SevenZip));
#ifdef NANO_FEATURE_ARCHIVE_RAR
    EXPECT_TRUE(nanoarc::canRead(Format::Rar));    // check-archive-rar: Linux's RAR reader
#else
    EXPECT_FALSE(nanoarc::canRead(Format::Rar));   // Android; check-archive
#endif
    EXPECT_FALSE(nanoarc::canRead(Format::None));
}

TEST_F(ArchiveTest, ZipIndexAndExtract) {
    const std::string a = zip("good.zip", {
        {"top.txt", "hello top\n"},
        {"dir/", "", false, -1, 0x0800, 040755},
        {"dir/a.txt", std::string(10000, 'A')},
        {"implicit/c.txt", "c", false},
    });
    Index idx = nanoarc::readIndex(a);
    ASSERT_EQ(idx.err, Err::None);
    EXPECT_TRUE(hasEntry(idx, "top.txt"));
    EXPECT_TRUE(hasEntry(idx, "dir/a.txt"));
    EXPECT_TRUE(hasEntry(idx, "implicit/c.txt"));

    ExtractResult r = extractAll(a, tmp + "/out");
    ASSERT_EQ(r.err, Err::None);
    EXPECT_EQ(r.extracted, 3);
    EXPECT_EQ(readFile(r.dest + "/top.txt"), "hello top\n");
    EXPECT_EQ(readFile(r.dest + "/dir/a.txt"), std::string(10000, 'A'));
    EXPECT_EQ(readFile(r.dest + "/implicit/c.txt"), "c");

    // The folder name is taken: the next Extract Here gets "out (2)".
    ExtractResult r2 = extractAll(a, tmp + "/out");
    ASSERT_EQ(r2.err, Err::None);
    EXPECT_EQ(r2.dest, tmp + "/out (2)");

    // Into an existing folder, files already there are skipped, not overwritten.
    writeFile(tmp + "/out/top.txt", "mine");
    ExtractResult r3 = extractAll(a, tmp + "/out", /*newFolder=*/false);
    ASSERT_EQ(r3.err, Err::None);
    EXPECT_EQ(r3.existing, 3);
    EXPECT_EQ(readFile(tmp + "/out/top.txt"), "mine");
}

TEST_F(ArchiveTest, ZipSelectedFolderLandsUnderItsName) {
    const std::string a = zip("sel.zip", {{"x/y/f.txt", "f"}, {"x/g.txt", "g"}});
    mkdir((tmp + "/d").c_str(), 0755);
    Progress p;
    ExtractResult r = nanoarc::extract(a, "x/y", tmp + "/d", false, p);
    ASSERT_EQ(r.err, Err::None);
    EXPECT_EQ(readFile(tmp + "/d/y/f.txt"), "f");
    EXPECT_FALSE(exists(tmp + "/d/g.txt"));
}

TEST_F(ArchiveTest, ZipHostileNamesAreSkipped) {
    const std::string a = zip("evil.zip", {
        {"ok.txt", "ok"},
        {"../evil.txt", "evil"},
        {"/abs.txt", "abs"},
        {"x/../../evil2.txt", "evil2"},
        {"link", "/etc/passwd", false, -1, 0x0800, 0120777},
        {"win\\back.txt", "backslash"},
    });
    Index idx = nanoarc::readIndex(a);
    ASSERT_EQ(idx.err, Err::None);
    for (const auto& e : idx.entries) {
        EXPECT_EQ(e.path.find(".."), std::string::npos) << e.path;
        EXPECT_NE(e.path[0], '/') << e.path;
    }
    mkdir((tmp + "/box").c_str(), 0755);
    ExtractResult r = extractAll(a, tmp + "/box/out");
    ASSERT_EQ(r.err, Err::None);
    EXPECT_EQ(readFile(r.dest + "/ok.txt"), "ok");
    EXPECT_GE(r.unsafe, 3);
    EXPECT_EQ(r.links, 1);
    EXPECT_FALSE(exists(tmp + "/box/evil.txt"));
    EXPECT_FALSE(exists(tmp + "/evil.txt"));
    EXPECT_FALSE(exists(tmp + "/evil2.txt"));
    EXPECT_FALSE(exists(tmp + "/abs.txt"));
    EXPECT_FALSE(exists(r.dest + "/link"));
    // A backslash is a folder separator in a DOS-made zip, never a file name character.
    EXPECT_TRUE(exists(r.dest + "/win/back.txt"));
    EXPECT_FALSE(exists(r.dest + "/win\\back.txt"));
}

TEST_F(ArchiveTest, ZipNeverFollowsALinkInTheDestination) {
    const std::string outside = tmp + "/outside";
    mkdir(outside.c_str(), 0755);
    const std::string dest = tmp + "/dest";
    mkdir(dest.c_str(), 0755);
    ASSERT_EQ(symlink(outside.c_str(), (dest + "/sub").c_str()), 0);
    const std::string a = zip("sub.zip", {{"sub/x.txt", "x"}, {"sub/deep/y.txt", "y"}, {"z.txt", "z"}});
    ExtractResult r = extractAll(a, dest, /*newFolder=*/false);
    EXPECT_EQ(countEntries(outside), 0);
    EXPECT_EQ(readFile(dest + "/z.txt"), "z");
    EXPECT_GE(r.unsafe, 2);
}

TEST_F(ArchiveTest, ZipSizeMismatchIsCorruptAndRollsBack) {
    ZEntry bomb{"zz/bomb.bin", std::string(1 << 20, '\0')};
    bomb.declSize = 100;
    const std::string a = zip("bomb.zip", {{"a/ok.txt", "fine"}, bomb});
    ExtractResult r = extractAll(a, tmp + "/out");
    EXPECT_EQ(r.err, Err::Corrupt);
    EXPECT_TRUE(r.rolledBack);
    EXPECT_FALSE(exists(tmp + "/out"));
}

TEST_F(ArchiveTest, ZipEncryptedEntriesAreRefused) {
    ZEntry e{"secret.txt", std::string(100, 's')};
    e.flags |= 1;
    const std::string a = zip("enc.zip", {e});
    ExtractResult r = extractAll(a, tmp + "/out");
    EXPECT_EQ(r.err, Err::Encrypted);
    EXPECT_EQ(r.encrypted, 1);
    EXPECT_FALSE(exists(tmp + "/out"));

    // A mix extracts what it can and counts the rest.
    const std::string m = zip("mix.zip", {e, {"plain.txt", "p"}});
    ExtractResult r2 = extractAll(m, tmp + "/mix");
    EXPECT_EQ(r2.err, Err::None);
    EXPECT_EQ(r2.extracted, 1);
    EXPECT_EQ(r2.encrypted, 1);
}

TEST_F(ArchiveTest, ZipNonUtf8NamesAreReported) {
    ZEntry e{std::string("caf\x82_.txt"), "x"};
    e.flags = 0;   // no UTF-8 flag: a CP437 name
    const std::string a = zip("cp437.zip", {e});
    EXPECT_EQ(nanoarc::readIndex(a).err, Err::NameEncoding);
}

TEST_F(ArchiveTest, ZipJunkAndRar) {
    writeFile(tmp + "/junk.zip", std::string(160, 'j'));
    EXPECT_EQ(nanoarc::readIndex(tmp + "/junk.zip").err, Err::Corrupt);
    writeFile(tmp + "/x.rar", std::string("Rar!\x1a\x07\x00", 7));
    expectRarStub(nanoarc::readIndex(tmp + "/x.rar"));
    // Never extracted, with or without a reader (OA-42).
    Progress prog;
    EXPECT_EQ(nanoarc::extract(tmp + "/x.rar", "", tmp + "/out", true, prog).err, Err::Rar);
    EXPECT_EQ(nanoarc::readIndex(tmp + "/missing.zip").err, Err::Open);
}

// Cancels the extraction once the first bytes are written.
Progress* gCancelProg = nullptr;
void cancelOnProgress() {
    if (gCancelProg && gCancelProg->done.load() > 0) gCancelProg->cancel.store(true);
}

TEST_F(ArchiveTest, ZipCancelRollsBack) {
    std::vector<ZEntry> many;
    for (int i = 0; i < 20; i++) many.push_back({"d/f" + std::to_string(i) + ".txt", std::string(1000 + i, 'q')});
    const std::string a = zip("many.zip", many);
    Progress p;
    gCancelProg = &p;
    p.notify = cancelOnProgress;
    ExtractResult r = nanoarc::extract(a, "", tmp + "/out", true, p);
    gCancelProg = nullptr;
    EXPECT_EQ(r.err, Err::Cancelled);
    EXPECT_TRUE(r.rolledBack);
    EXPECT_EQ(r.extracted, 0);
    EXPECT_FALSE(exists(tmp + "/out"));
}

TEST_F(ArchiveTest, CancelBeforeStartWritesNothing) {
    const std::string a = zip("one.zip", {{"a.txt", "a"}});
    Progress p;
    p.cancel = true;
    ExtractResult r = nanoarc::extract(a, "", tmp + "/out", true, p);
    EXPECT_EQ(r.err, Err::Cancelled);
    EXPECT_FALSE(exists(tmp + "/out"));
}

TEST_F(ArchiveTest, CompressRoundTrip) {
    struct statfs fs;
    if (statfs(tmp.c_str(), &fs) == 0 && fs.f_type == TMPFS_MAGIC) GTEST_SKIP() << "temp dir is tmpfs";
    const std::string src = tmp + "/src";
    mkdir(src.c_str(), 0755);
    mkdir((src + "/sub").c_str(), 0755);
    mkdir((src + "/empty").c_str(), 0755);
    std::string bin;
    for (int i = 0; i < 70000; i++) bin.push_back((char)(i * 131 + (i >> 7)));
    writeFile(src + "/a.txt", "alpha");
    writeFile(src + "/sub/b.bin", bin);
    writeFile(src + "/ünï 日本.txt", "utf");
    ASSERT_EQ(symlink("/etc/passwd", (src + "/lnk").c_str()), 0);

    Progress p;
    nanoarc::CompressResult c = nanoarc::compressToZip(src, p);
    ASSERT_EQ(c.err, Err::None) << c.detail;
    EXPECT_EQ(c.zipPath, tmp + "/src.zip");
    EXPECT_EQ(c.links, 1);

    // A second compress does not overwrite the first.
    Progress p2;
    nanoarc::CompressResult c2 = nanoarc::compressToZip(src, p2);
    ASSERT_EQ(c2.err, Err::None);
    EXPECT_EQ(c2.zipPath, tmp + "/src (2).zip");

    Index idx = nanoarc::readIndex(c.zipPath);
    ASSERT_EQ(idx.err, Err::None);
    EXPECT_TRUE(hasEntry(idx, "src/a.txt"));
    EXPECT_TRUE(hasEntry(idx, "src/sub/b.bin"));
    EXPECT_FALSE(hasEntry(idx, "src/lnk"));

    const std::string dest = tmp + "/back";
    mkdir(dest.c_str(), 0755);
    ExtractResult r = extractAll(c.zipPath, dest, false);
    ASSERT_EQ(r.err, Err::None);
    EXPECT_EQ(readFile(dest + "/src/a.txt"), "alpha");
    EXPECT_EQ(readFile(dest + "/src/sub/b.bin"), bin);
    EXPECT_EQ(readFile(dest + "/src/ünï 日本.txt"), "utf");
    struct stat st;
    EXPECT_EQ(stat((dest + "/src/empty").c_str(), &st), 0);

    // A single file zips beside itself.
    Progress p3;
    nanoarc::CompressResult c3 = nanoarc::compressToZip(src + "/a.txt", p3);
    ASSERT_EQ(c3.err, Err::None);
    EXPECT_EQ(c3.zipPath, src + "/a.txt.zip");

    Progress p4;
    EXPECT_EQ(nanoarc::compressToZip(src + "/lnk", p4).err, Err::Link);
}

TEST_F(ArchiveTest, SevenZipRoundTrip) {
    Index idx = nanoarc::readIndex(nanotest::fixture("archive/good.7z"));
    ASSERT_EQ(idx.err, Err::None);
    EXPECT_TRUE(hasEntry(idx, "readme.txt"));
    EXPECT_TRUE(hasEntry(idx, "folder/inner.bin"));
    EXPECT_TRUE(hasEntry(idx, "ünï/日本.txt"));
    EXPECT_FALSE(hasEntry(idx, "../up.txt"));

    ExtractResult r = extractAll(nanotest::fixture("archive/good.7z"), tmp + "/out");
    ASSERT_EQ(r.err, Err::None);
    EXPECT_EQ(r.extracted, 4);
    EXPECT_EQ(r.unsafe, 1);
    EXPECT_EQ(r.links, 1);
    std::string readme;
    for (int i = 0; i < 50; i++) readme += "seven zip\n";
    EXPECT_EQ(readFile(r.dest + "/readme.txt"), readme);
    EXPECT_EQ(readFile(r.dest + "/folder/inner.bin").size(), 3000u);
    EXPECT_EQ(readFile(r.dest + "/empty.txt"), "");
    EXPECT_EQ(readFile(r.dest + "/ünï/日本.txt"), "utf");
    EXPECT_FALSE(exists(r.dest + "/lnk"));
    EXPECT_FALSE(exists(tmp + "/up.txt"));

    ExtractResult c = extractAll(nanotest::fixture("archive/copy.7z"), tmp + "/copy");
    ASSERT_EQ(c.err, Err::None);
    EXPECT_EQ(readFile(c.dest + "/plain.txt"), "copy method");
}

TEST_F(ArchiveTest, SevenZipDamaged) {
    ExtractResult r = extractAll(nanotest::fixture("archive/bad.7z"), tmp + "/bad");
    EXPECT_EQ(r.err, Err::Corrupt);
    EXPECT_TRUE(r.rolledBack);
    EXPECT_FALSE(exists(tmp + "/bad"));
    EXPECT_EQ(nanoarc::readIndex(nanotest::fixture("archive/trunc.7z")).err, Err::Corrupt);
}

TEST_F(ArchiveTest, SevenZipEncrypted) {
    ExtractResult r = extractAll(nanotest::fixture("archive/aes.7z"), tmp + "/aes");
    EXPECT_EQ(r.err, Err::Encrypted);
    EXPECT_FALSE(exists(tmp + "/aes"));
}

TEST_F(ArchiveTest, SevenZipOversizedBlockIsRefusedUpFront) {
    nanoarc::testMemAvailableKb() = 1 << 20;   // 1 GiB free: a block of 448 MiB at most
    ExtractResult r = extractAll(nanotest::fixture("archive/huge.7z"), tmp + "/huge");
    EXPECT_EQ(r.err, Err::BlockTooBig);
    EXPECT_EQ(r.freeBytes, 448ull << 20);
    EXPECT_GT(r.needBytes, r.freeBytes);
    EXPECT_FALSE(exists(tmp + "/huge"));
}

// Closing games is advised only where it can help: the 600 MiB block needs about 1230 MiB free.
TEST_F(ArchiveTest, SevenZipRefusalKnowsWhatTheDeviceCanReach) {
    nanoarc::testMemAvailableKb() = 500 << 10;
    nanoarc::testMemTotalKb() = 1000 << 10;   // a 1 GB device never has that
    ExtractResult r = extractAll(nanotest::fixture("archive/huge.7z"), tmp + "/huge");
    EXPECT_EQ(r.err, Err::BlockTooBig);
    EXPECT_FALSE(r.fitsWhenFree);
    nanoarc::testMemTotalKb() = 3000 << 10;
    r = extractAll(nanotest::fixture("archive/huge.7z"), tmp + "/huge");
    EXPECT_EQ(r.err, Err::BlockTooBig);
    EXPECT_TRUE(r.fitsWhenFree);
}

TEST_F(ArchiveTest, SevenZipOpensWithLittleMemoryFree) {
    nanoarc::testMemAvailableKb() = 1024;   // 1 MiB: a small archive is unpacked all the same
    EXPECT_EQ(extractAll(nanotest::fixture("archive/good.7z"), tmp + "/small").err, Err::None);
}

// ---- comic book manuals: one entry read into memory ---------------------------------------------

constexpr uint64_t kMiB = 1 << 20;

std::string bytes(const EntryData& d) { return std::string(d.data.begin(), d.data.end()); }

TEST_F(ArchiveTest, ReadEntryIntoMemory) {
    const std::string a = zip("Game.cbz", {
        {"p10.jpg", "ten"},
        {"p2.jpg", std::string(5000, 'b')},
        {"notes.txt", "n", false},
        {"dir/", "", false, -1, 0x0800, 040755},
    });
    // A .cbz is a zip that its name does not announce: read as one only when told.
    EXPECT_EQ(nanoarc::readIndex(a).err, Err::Open);
    Index idx = nanoarc::readIndex(a, Format::Zip);
    ASSERT_EQ(idx.err, Err::None);
    EXPECT_TRUE(hasEntry(idx, "p10.jpg"));

    EntryData d = nanoarc::readEntry(a, Format::Zip, "p2.jpg", kMiB, kMiB);
    ASSERT_EQ(d.err, Err::None);
    EXPECT_EQ(bytes(d), std::string(5000, 'b'));
    d = nanoarc::readEntry(a, Format::Zip, "p10.jpg", kMiB, kMiB);
    ASSERT_EQ(d.err, Err::None);
    EXPECT_EQ(bytes(d), "ten");

    // Over the cap, nothing is read.
    d = nanoarc::readEntry(a, Format::Zip, "p2.jpg", 4999, kMiB);
    EXPECT_EQ(d.err, Err::TooBig);
    EXPECT_TRUE(d.data.empty());
    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "p2.jpg", 5000, kMiB).err, Err::None);

    // No such file, and a folder is not one.
    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "missing.jpg", kMiB, kMiB).err, Err::Open);
    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "dir", kMiB, kMiB).err, Err::Open);
    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "", kMiB, kMiB).err, Err::Open);
    EXPECT_EQ(nanoarc::readEntry(tmp + "/missing.cbz", Format::Zip, "p2.jpg", kMiB, kMiB).err, Err::Open);
}

TEST_F(ArchiveTest, ReadEntryRefusesLinksSecretsAndBombs) {
    ZEntry lnk{"link.jpg", "/etc/passwd", false, -1, 0x0800, 0120777};
    ZEntry secret{"secret.jpg", std::string(100, 's')};
    secret.flags |= 1;
    ZEntry bomb{"bomb.jpg", std::string(1 << 20, '\0')};
    bomb.declSize = 100;
    const std::string a = zip("evil.cbz", {lnk, secret, bomb, {"../up.jpg", "up"}});

    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "link.jpg", kMiB, kMiB).err, Err::Link);
    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "secret.jpg", kMiB, kMiB).err, Err::Encrypted);
    // Inflating past its declared size stops at that size.
    EntryData b = nanoarc::readEntry(a, Format::Zip, "bomb.jpg", 1ull << 30, kMiB);
    EXPECT_EQ(b.err, Err::Corrupt);
    EXPECT_TRUE(b.data.empty());
    // An unsafe name is never an entry, by either spelling.
    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "up.jpg", kMiB, kMiB).err, Err::Open);
    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "../up.jpg", kMiB, kMiB).err, Err::Open);
}

TEST_F(ArchiveTest, ReadEntryFromSevenZip) {
    const std::string a = nanotest::fixture("archive/good.7z");
    EntryData d = nanoarc::readEntry(a, Format::SevenZip, "readme.txt", kMiB, kMiB);
    ASSERT_EQ(d.err, Err::None);
    std::string readme;
    for (int i = 0; i < 50; i++) readme += "seven zip\n";
    EXPECT_EQ(bytes(d), readme);
    d = nanoarc::readEntry(a, Format::SevenZip, "folder/inner.bin", kMiB, kMiB);
    ASSERT_EQ(d.err, Err::None);
    EXPECT_EQ(d.data.size(), 3000u);
    d = nanoarc::readEntry(a, Format::SevenZip, "empty.txt", kMiB, kMiB);
    EXPECT_EQ(d.err, Err::None);
    EXPECT_TRUE(d.data.empty());
    // Its link is listed as one, and never read.
    int links = 0;
    for (const auto& e : nanoarc::readIndex(a, Format::SevenZip).entries) {
        if (!e.isLink) continue;
        links++;
        EXPECT_EQ(nanoarc::readEntry(a, Format::SevenZip, e.path, kMiB, kMiB).err, Err::Link) << e.path;
    }
    EXPECT_EQ(links, 1);
}

// The first file entry readIndex lists, or "".
std::string firstFile(const std::string& archive, Format fmt) {
    for (const auto& e : nanoarc::readIndex(archive, fmt).entries)
        if (!e.isDir) return e.path;
    return std::string();
}

TEST_F(ArchiveTest, ReadEntryFromSevenZipRefusals) {
    const std::string aes = nanotest::fixture("archive/aes.7z");
    const std::string secret = firstFile(aes, Format::SevenZip);
    ASSERT_FALSE(secret.empty());
    EXPECT_EQ(nanoarc::readEntry(aes, Format::SevenZip, secret, kMiB, kMiB).err, Err::Encrypted);

    // A solid block over the caller's cap, or over what the free memory allows whatever the caller says,
    // is refused before anything is decoded.
    nanoarc::testMemAvailableKb() = 1 << 20;
    const std::string huge = nanotest::fixture("archive/huge.7z");
    const std::string big = firstFile(huge, Format::SevenZip);
    ASSERT_FALSE(big.empty());
    EXPECT_EQ(nanoarc::readEntry(huge, Format::SevenZip, big, UINT64_MAX, kMiB).err, Err::BlockTooBig);
    EXPECT_EQ(nanoarc::readEntry(huge, Format::SevenZip, big, UINT64_MAX, UINT64_MAX).err, Err::BlockTooBig);
}

void putNumber(std::string& s, uint32_t v) {   // a 7z number
    if (v < 0x80) { s.push_back((char)v); return; }
    s.push_back((char)0xF0);
    put32(s, v);
}

// A 7z of two pages in one solid block of blockSize bytes, stored (method Copy): p1.jpg holds `page`, and
// p2.jpg is the zeros after it, a hole in the file on the drive.
bool writeSolidComic(const std::string& path, const std::string& page, uint32_t blockSize) {
    const std::string zeros(1 << 20, '\0');
    uLong rest = crc32(0, nullptr, 0);
    for (uint32_t left = blockSize - (uint32_t)page.size(); left > 0;) {
        const uint32_t n = std::min<uint32_t>(left, (uint32_t)zeros.size());
        rest = crc32(rest, (const Bytef*)zeros.data(), n);
        left -= n;
    }
    std::string h("\x01\x04\x06\x00\x01\x09", 6);   // Header, MainStreamsInfo, PackInfo: one stream at 0
    putNumber(h, blockSize);
    h += std::string("\x00\x07\x0b\x01\x00\x01\x01\x00\x0c", 9);   // UnpackInfo: one folder, one coder, Copy
    putNumber(h, blockSize);
    h += std::string("\x00\x08\x0d\x02\x09", 5);   // SubStreamsInfo: two files; the first one's size
    putNumber(h, (uint32_t)page.size());
    h += std::string("\x0a\x01", 2);   // both checksums
    put32(h, (uint32_t)crc32(0, (const Bytef*)page.data(), (uInt)page.size()));
    put32(h, (uint32_t)rest);
    h += std::string("\x00\x00\x05\x02\x11\x1d\x00", 7);   // FilesInfo: two names, 29 bytes
    for (const char* n : {"p1.jpg", "p2.jpg"}) {
        for (const char* c = n; *c; c++) put16(h, (uint16_t)*c);
        put16(h, 0);
    }
    h += std::string("\x00\x00", 2);

    std::string start;   // where the header is
    put32(start, blockSize);
    put32(start, 0);
    put32(start, (uint32_t)h.size());
    put32(start, 0);
    put32(start, (uint32_t)crc32(0, (const Bytef*)h.data(), (uInt)h.size()));
    std::string head("7z\xBC\xAF\x27\x1C\x00\x04", 8);
    put32(head, (uint32_t)crc32(0, (const Bytef*)start.data(), (uInt)start.size()));
    head += start + page;

    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(head.data(), 1, head.size(), f) == head.size() &&
                    fseek(f, 32 + (long)blockSize, SEEK_SET) == 0 && fwrite(h.data(), 1, h.size(), f) == h.size();
    return fclose(f) == 0 && ok;
}

// A 7z need not give its files names. The SDK has no list of them then, and the reader ended Nano there.
TEST_F(ArchiveTest, SevenZipWithoutNamesHasNothingToShow) {
    const std::string body = "hello";
    std::string h("\x01\x04\x06\x00\x01\x09\x05\x00", 8);                 // Header, one stream of 5 bytes at 0
    h += std::string("\x07\x0b\x01\x00\x01\x01\x00\x0c\x05\x00\x00", 11);   // one block, method Copy
    h += std::string("\x05\x01\x00\x00", 4);                             // FilesInfo: one file, and nothing about it
    std::string start;
    put32(start, (uint32_t)body.size());
    put32(start, 0);
    put32(start, (uint32_t)h.size());
    put32(start, 0);
    put32(start, (uint32_t)crc32(0, (const Bytef*)h.data(), (uInt)h.size()));
    std::string file("7z\xBC\xAF\x27\x1C\x00\x04", 8);
    put32(file, (uint32_t)crc32(0, (const Bytef*)start.data(), (uInt)start.size()));
    const std::string a = tmp + "/nameless.7z";
    writeFile(a, file + start + body + h);
    const Index idx = nanoarc::readIndex(a);
    EXPECT_EQ(idx.err, Err::None);
    EXPECT_TRUE(idx.entries.empty());
    EXPECT_EQ(extractAll(a, tmp + "/out").err, Err::Nothing);
    EXPECT_FALSE(exists(tmp + "/out"));
}

// A .cb7 manual whose pages share a 100 MiB block, by the memory free when it is opened.
TEST_F(ArchiveTest, SolidComicWithLittleMemoryFree) {
    const std::string cb7 = tmp + "/Game.cb7", page = "the first page";
    ASSERT_TRUE(writeSolidComic(cb7, page, 100u << 20));
    auto read = [&](long freeMiB, uint64_t maxBlock) {
        nanoarc::testMemAvailableKb() = freeMiB << 10;
        return nanoarc::readEntry(cb7, Format::SevenZip, "p1.jpg", nanomanual::kMaxPageBytes, maxBlock);
    };
    EntryData d = read(450, nanomanual::kMaxBlockBytes);   // a game behind the menu on a 1 GB device
    ASSERT_EQ(d.err, Err::None);
    EXPECT_EQ(bytes(d), page);
    EXPECT_FALSE(d.lowMemory);

    d = read(190, nanomanual::kMaxBlockBytes);   // refused, and the reason is the memory
    EXPECT_EQ(d.err, Err::BlockTooBig);
    EXPECT_TRUE(d.lowMemory);
    EXPECT_TRUE(d.data.empty());

    d = read(450, 64 * kMiB);   // over the caller's own limit: closing games would not help
    EXPECT_EQ(d.err, Err::BlockTooBig);
    EXPECT_FALSE(d.lowMemory);
}

// Refused as an unsupported format without a RAR reader; read, and found to hold nothing, with one.
TEST_F(ArchiveTest, ComicRarStub) {
    const std::string cbr = tmp + "/Game.cbr";
    writeFile(cbr, std::string("Rar!\x1a\x07\x00", 7));
    ASSERT_EQ(nanomanual::comicFormat(cbr), Format::Rar);
    const Index idx = nanoarc::readIndex(cbr, nanomanual::comicFormat(cbr));
    expectRarStub(idx);
    EXPECT_TRUE(nanomanual::comicPages(idx.entries).empty());
    expectRarStubEntry(nanoarc::readEntry(cbr, Format::Rar, "p1.jpg", kMiB, kMiB));
}

TEST_F(ArchiveTest, FormatFromContent) {
    EXPECT_EQ(nanoarc::formatFromContent(zip("Game.cbr", {{"p1.jpg", "1"}})), Format::Zip);
    EXPECT_EQ(nanoarc::formatFromContent(zip("empty.cbz", {})), Format::Zip);
    EXPECT_EQ(nanoarc::formatFromContent(nanotest::fixture("archive/good.7z")), Format::SevenZip);
    writeFile(tmp + "/rar4.cbz", std::string("Rar!\x1a\x07\x00", 7));
    EXPECT_EQ(nanoarc::formatFromContent(tmp + "/rar4.cbz"), Format::Rar);
    writeFile(tmp + "/rar5.cbz", std::string("Rar!\x1a\x07\x01\x00", 8));
    EXPECT_EQ(nanoarc::formatFromContent(tmp + "/rar5.cbz"), Format::Rar);
    writeFile(tmp + "/short.cbz", "PK");
    EXPECT_EQ(nanoarc::formatFromContent(tmp + "/short.cbz"), Format::None);
    writeFile(tmp + "/text.cbz", "not an archive at all");
    EXPECT_EQ(nanoarc::formatFromContent(tmp + "/text.cbz"), Format::None);
    EXPECT_EQ(nanoarc::formatFromContent(tmp + "/missing.cbz"), Format::None);
    EXPECT_EQ(nanoarc::formatFromContent(tmp), Format::None);   // a folder
}

TEST_F(ArchiveTest, OpenArchiveReadsEntriesWithoutReopening) {
    const std::string a = zip("Game.cbz", {
        {"p1.jpg", "one"},
        {"p2.jpg", std::string(5000, 'b')},
        {"dir/", "", false, -1, 0x0800, 040755},
    });
    Index idx;
    const nanoarc::ArchivePtr arc(nanoarc::openArchive(a, Format::Zip, &idx));
    ASSERT_TRUE(arc);
    ASSERT_EQ(idx.err, Err::None);
    EXPECT_TRUE(hasEntry(idx, "p1.jpg"));
    EXPECT_TRUE(hasEntry(idx, "p2.jpg"));
    // The same archive answers every read, in any order and more than once.
    for (int round = 0; round < 2; round++) {
        EntryData d = nanoarc::readEntry(arc.get(), "p2.jpg", kMiB, kMiB);
        ASSERT_EQ(d.err, Err::None);
        EXPECT_EQ(bytes(d), std::string(5000, 'b'));
        d = nanoarc::readEntry(arc.get(), "p1.jpg", kMiB, kMiB);
        ASSERT_EQ(d.err, Err::None);
        EXPECT_EQ(bytes(d), "one");
    }
    // The rules hold as for a one-off read: the cap, missing files, folders.
    EXPECT_EQ(nanoarc::readEntry(arc.get(), "p2.jpg", 4999, kMiB).err, Err::TooBig);
    EXPECT_EQ(nanoarc::readEntry(arc.get(), "missing.jpg", kMiB, kMiB).err, Err::Open);
    EXPECT_EQ(nanoarc::readEntry(arc.get(), "dir", kMiB, kMiB).err, Err::Open);
    // A failed read leaves the archive usable.
    EXPECT_EQ(bytes(nanoarc::readEntry(arc.get(), "p1.jpg", kMiB, kMiB)), "one");
    // No archive: nothing to read.
    EXPECT_EQ(nanoarc::readEntry(nullptr, "p1.jpg", kMiB, kMiB).err, Err::Open);
    nanoarc::closeArchive(nullptr);
}

TEST_F(ArchiveTest, OpenArchiveFailures) {
    Index idx;
    idx.entries.push_back(nanoarc::Entry());   // cleared by every open
    EXPECT_EQ(nanoarc::openArchive(tmp + "/missing.cbz", Format::Zip, &idx), nullptr);
    EXPECT_EQ(idx.err, Err::Open);
    EXPECT_TRUE(idx.entries.empty());
    const std::string cbr = tmp + "/Game.cbr";
    writeFile(cbr, std::string("Rar!\x1a\x07\x00", 7));
    {
        // With a RAR reader the stub may open as an empty archive (as libarchive reads it): no entries.
        const nanoarc::ArchivePtr stub(nanoarc::openArchive(cbr, Format::Rar, &idx));
#ifndef NANO_FEATURE_ARCHIVE_RAR
        EXPECT_FALSE(stub);
#endif
        expectRarStub(idx);
    }
    writeFile(tmp + "/junk.cbz", "not an archive at all");
    EXPECT_EQ(nanoarc::openArchive(tmp + "/junk.cbz", Format::Zip, &idx), nullptr);
    EXPECT_EQ(idx.err, Err::Corrupt);
    EXPECT_EQ(nanoarc::openArchive(tmp + "/junk.cbz", Format::None, &idx), nullptr);
    EXPECT_EQ(idx.err, Err::Open);
}

TEST_F(ArchiveTest, OpenSevenZipKeepsItsBlockBetweenReads) {
    const std::string a = nanotest::fixture("archive/good.7z");
    Index idx;
    const nanoarc::ArchivePtr arc(nanoarc::openArchive(a, Format::SevenZip, &idx));
    ASSERT_TRUE(arc);
    std::string readme;
    for (int i = 0; i < 50; i++) readme += "seven zip\n";
    // Back and forth, as page turns go: each read is whole and right whether or not its block is
    // the one already decoded.
    for (int round = 0; round < 2; round++) {
        EntryData d = nanoarc::readEntry(arc.get(), "readme.txt", kMiB, kMiB);
        ASSERT_EQ(d.err, Err::None);
        EXPECT_EQ(bytes(d), readme);
        d = nanoarc::readEntry(arc.get(), "folder/inner.bin", kMiB, kMiB);
        ASSERT_EQ(d.err, Err::None);
        EXPECT_EQ(d.data.size(), 3000u);
        d = nanoarc::readEntry(arc.get(), "empty.txt", kMiB, kMiB);
        EXPECT_EQ(d.err, Err::None);
        EXPECT_TRUE(d.data.empty());
    }
}

// A manual closed while its solid block is decoded: the work ends, and what it held is given back.
TEST_F(ArchiveTest, OpenSevenZipStops) {
    const std::string a = nanotest::fixture("archive/good.7z");
    std::atomic<bool> stop{true};
    Index idx;
    EXPECT_EQ(nanoarc::openArchive(a, Format::SevenZip, &idx, &stop), nullptr);
    EXPECT_EQ(idx.err, Err::Cancelled);
    stop = false;
    const nanoarc::ArchivePtr arc(nanoarc::openArchive(a, Format::SevenZip, &idx, &stop));
    ASSERT_TRUE(arc);
    stop = true;
    const EntryData d = nanoarc::readEntry(arc.get(), "readme.txt", kMiB, kMiB);
    EXPECT_EQ(d.err, Err::Cancelled);
    EXPECT_TRUE(d.data.empty());
    EXPECT_FALSE(d.lowMemory);
}

// A comic book manual's format as the viewer picks it: the content first, then the extension.
Format comicFormatOf(const std::string& path) {
    return nanomanual::comicFormat(path, nanoarc::formatFromContent(path));
}

TEST_F(ArchiveTest, ComicCbrThatIsReallyAZipOpens) {
    const std::string a = zip("Game.cbr", {{"p2.jpg", "2"}, {"p1.jpg", "1"}});
    ASSERT_EQ(nanomanual::comicFormat(a), Format::Rar);   // its name says RAR
    const Format fmt = comicFormatOf(a);
    ASSERT_EQ(fmt, Format::Zip);
    Index idx;
    const nanoarc::ArchivePtr arc(nanoarc::openArchive(a, fmt, &idx));
    ASSERT_TRUE(arc);
    const std::vector<std::string> pages = nanomanual::comicPages(idx.entries);
    ASSERT_EQ(pages, (std::vector<std::string>{"p1.jpg", "p2.jpg"}));
    EXPECT_EQ(bytes(nanoarc::readEntry(arc.get(), pages[0], kMiB, kMiB)), "1");
}

// A .cbz whose content is a RAR is read as a RAR: refused as an unsupported format without a RAR
// reader (UNSUPPORTED MANUAL FORMAT); with one, this stub (a RAR 5 signature alone) has no pages.
TEST_F(ArchiveTest, ComicCbzThatIsReallyARar) {
    const std::string cbz = tmp + "/Game.cbz";
    writeFile(cbz, std::string("Rar!\x1a\x07\x01\x00", 8));
    const Format fmt = comicFormatOf(cbz);
    ASSERT_EQ(fmt, Format::Rar);
    Index idx;
    {
        const nanoarc::ArchivePtr stub(nanoarc::openArchive(cbz, fmt, &idx));
#ifdef NANO_FEATURE_ARCHIVE_RAR
        EXPECT_TRUE(nanoarc::canRead(fmt));
#else
        EXPECT_FALSE(nanoarc::canRead(fmt));
        EXPECT_FALSE(stub);
#endif
        expectRarStub(idx);
        EXPECT_TRUE(nanomanual::comicPages(idx.entries).empty());
    }
    // Damaged content that announces nothing is still read by its extension, and says so.
    writeFile(cbz, "not an archive at all");
    ASSERT_EQ(comicFormatOf(cbz), Format::Zip);
    EXPECT_EQ(nanoarc::openArchive(cbz, Format::Zip, &idx), nullptr);
    EXPECT_FALSE(nanomanual::unsupportedFormat(idx.err));   // THIS MANUAL CAN'T BE OPENED
}

TEST_F(ArchiveTest, ComicManualPagesThroughNanoarc) {
    const std::string a = zip("Game.cbz", {
        {"Game/p10.jpg", "10"},
        {"Game/p2.jpg", "2"},
        {"Game/P1.jpg", "1"},
        {"Game/ComicInfo.xml", "<ComicInfo/>"},
        {"__MACOSX/Game/._P1.jpg", "fork"},
        {"../p0.jpg", "evil"},
        {"Game/link.jpg", "/etc/passwd", false, -1, 0x0800, 0120777},
    });
    const Format fmt = comicFormatOf(a);
    ASSERT_EQ(fmt, Format::Zip);
    Index idx;
    const nanoarc::ArchivePtr arc(nanoarc::openArchive(a, fmt, &idx));
    ASSERT_TRUE(arc);
    ASSERT_EQ(idx.err, Err::None);
    const std::vector<std::string> pages = nanomanual::comicPages(idx.entries);
    ASSERT_EQ(pages, (std::vector<std::string>{"Game/P1.jpg", "Game/p2.jpg", "Game/p10.jpg"}));
    const char* const want[] = {"1", "2", "10"};
    for (size_t i = 0; i < pages.size(); i++) {
        const EntryData d =
            nanoarc::readEntry(arc.get(), pages[i], nanomanual::kMaxPageBytes, nanomanual::kMaxBlockBytes);
        ASSERT_EQ(d.err, Err::None) << pages[i];
        EXPECT_EQ(bytes(d), want[i]);
    }
}

TEST_F(ArchiveTest, ComicManualPagesFromSevenZip) {
    // good.7z holds no images: a comic manual made like it has no pages.
    const std::string a = nanotest::fixture("archive/good.7z");
    const Index idx = nanoarc::readIndex(a, Format::SevenZip);
    ASSERT_EQ(idx.err, Err::None);
    EXPECT_TRUE(nanomanual::comicPages(idx.entries).empty());
}

// The comic manual fixtures (CU-PDF; nano/test/archive/make_comic_fixtures.py): the same five entries
// in comic.cbz (a stored zip) and comic.cbr (a stored RAR 5): p10.png, p2.png, p1.png (PNGs 4, 3 and
// 2 pixels wide), notes.txt and __MACOSX/._p1.png.
uint32_t pngWidth(const std::vector<uint8_t>& d) {
    static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (d.size() < 24 || memcmp(d.data(), kSig, 8) != 0) return 0;
    return (uint32_t)d[16] << 24 | (uint32_t)d[17] << 16 | (uint32_t)d[18] << 8 | d[19];
}

TEST_F(ArchiveTest, ComicFixtureCbz) {
    const std::string a = nanotest::fixture("archive/comic.cbz");
    ASSERT_EQ(nanomanual::kindOf(a), nanomanual::Kind::Comic);
    const Format fmt = comicFormatOf(a);
    ASSERT_EQ(fmt, Format::Zip);
    Index idx;
    const nanoarc::ArchivePtr arc(nanoarc::openArchive(a, fmt, &idx));
    ASSERT_TRUE(arc);
    const std::vector<std::string> pages = nanomanual::comicPages(idx.entries);
    ASSERT_EQ(pages, (std::vector<std::string>{"p1.png", "p2.png", "p10.png"}));
    const uint32_t widths[] = {2, 3, 4};
    for (size_t i = 0; i < pages.size(); i++) {
        const EntryData d =
            nanoarc::readEntry(arc.get(), pages[i], nanomanual::kMaxPageBytes, nanomanual::kMaxBlockBytes);
        ASSERT_EQ(d.err, Err::None) << pages[i];
        EXPECT_EQ(pngWidth(d.data), widths[i]) << pages[i];
    }
}

// The same pages from the RAR, where this build has a RAR reader (Linux's image, NANO_FEATURE_ARCHIVE_RAR;
// archive.mk's check-archive-rar); refused as an unsupported format where it has none (Android, and
// archive.mk's check-archive), exactly as the viewer says it.
TEST_F(ArchiveTest, ComicFixtureCbr) {
    const std::string a = nanotest::fixture("archive/comic.cbr");
    const Format fmt = comicFormatOf(a);
    ASSERT_EQ(fmt, Format::Rar);
    // RAR is never extracted, with or without a reader (the File Explorer's refusal, OA-42): the same
    // archive named .rar, as the explorer would hand it over.
    const std::string rarCopy = tmp + "/Game.rar";
    writeFile(rarCopy, readFile(a));
    Progress prog;
    const ExtractResult x = nanoarc::extract(rarCopy, "", tmp + "/out", true, prog);
    EXPECT_EQ(x.err, Err::Rar);
    EXPECT_TRUE(x.dest.empty());
    Index idx;
    const nanoarc::ArchivePtr arc(nanoarc::openArchive(a, fmt, &idx));
#ifndef NANO_FEATURE_ARCHIVE_RAR
    EXPECT_FALSE(arc);
    EXPECT_EQ(idx.err, Err::Rar);
    EXPECT_TRUE(nanomanual::unsupportedFormat(idx.err));
#else
    ASSERT_TRUE(arc);
    ASSERT_EQ(idx.err, Err::None);
    const std::vector<std::string> pages = nanomanual::comicPages(idx.entries);
    ASSERT_EQ(pages, (std::vector<std::string>{"p1.png", "p2.png", "p10.png"}));
    const uint32_t widths[] = {2, 3, 4};
    for (size_t i = 0; i < pages.size(); i++) {
        const EntryData d =
            nanoarc::readEntry(arc.get(), pages[i], nanomanual::kMaxPageBytes, nanomanual::kMaxBlockBytes);
        ASSERT_EQ(d.err, Err::None) << pages[i];
        EXPECT_EQ(pngWidth(d.data), widths[i]) << pages[i];
    }
    // Back to the first page after the last: the reader reopens its stream (ArchiveRar.cpp's load).
    const EntryData first =
        nanoarc::readEntry(arc.get(), pages[0], nanomanual::kMaxPageBytes, nanomanual::kMaxBlockBytes);
    ASSERT_EQ(first.err, Err::None);
    EXPECT_EQ(pngWidth(first.data), widths[0]);
#endif
}

// ---- what is said when nothing came out, lists made to use up the memory, files that change ------

// Runs `gStepDo` once, from the worker's own progress call, when gStepAt bytes are done.
Progress* gStepProg = nullptr;
uint64_t gStepAt = 0;
std::function<void()> gStepDo;
void stepOnProgress() {
    if (!gStepDo || gStepProg->done.load() < gStepAt) return;
    const std::function<void()> run = std::move(gStepDo);
    gStepDo = nullptr;
    run();
}
void stepAt(Progress& p, uint64_t bytesDone, std::function<void()> run) {
    gStepProg = &p;
    gStepAt = bytesDone;
    gStepDo = std::move(run);
    p.notify = stepOnProgress;
}

// Compress refuses to write into a tmpfs folder.
bool onTmpfs(const std::string& dir) {
    struct statfs fs;
    return statfs(dir.c_str(), &fs) == 0 && fs.f_type == TMPFS_MAGIC;
}

TEST_F(ArchiveTest, NothingExtractedIsNotADone) {
    // Only names and links that are never extracted: no empty folder is left either.
    const std::string bad = zip("bad.zip", {{"../up.txt", "u"}, {"lnk", "/etc/passwd", false, -1, 0x0800, 0120777}});
    ExtractResult r = extractAll(bad, tmp + "/out");
    EXPECT_EQ(r.err, Err::Nothing);
    EXPECT_EQ(r.unsafe, 1);
    EXPECT_EQ(r.links, 1);
    EXPECT_FALSE(exists(tmp + "/out"));

    // A selection the archive no longer has (it was replaced since it was listed).
    const std::string a = zip("a.zip", {{"sub/x.txt", "x"}});
    const std::string dest = tmp + "/dest";
    mkdir(dest.c_str(), 0755);
    Progress p;
    EXPECT_EQ(nanoarc::extract(a, "gone", dest, false, p).err, Err::Nothing);
    EXPECT_EQ(countEntries(dest), 0);

    // Its only file would go through a link in the destination.
    mkdir((tmp + "/outside").c_str(), 0755);
    ASSERT_EQ(symlink((tmp + "/outside").c_str(), (dest + "/sub").c_str()), 0);
    r = extractAll(a, dest, false);
    EXPECT_EQ(r.err, Err::Nothing);
    EXPECT_EQ(r.unsafe, 1);
    EXPECT_EQ(countEntries(tmp + "/outside"), 0);

    // Everything there already is no failure.
    mkdir((tmp + "/have").c_str(), 0755);
    ASSERT_EQ(extractAll(a, tmp + "/have", false).err, Err::None);
    r = extractAll(a, tmp + "/have", false);
    EXPECT_EQ(r.err, Err::None);
    EXPECT_EQ(r.existing, 1);
}

std::string deepName(int folders) {
    std::string s;
    for (int i = 0; i < folders; i++) s += "a/";
    return s;
}

TEST_F(ArchiveTest, APathTooLongToDeleteAgainIsSkipped) {
    const std::string a = zip("deep.zip", {{deepName(30000) + "f.txt", "f"}, {"ok.txt", "ok"}});
    ExtractResult r = extractAll(a, tmp + "/out");
    ASSERT_EQ(r.err, Err::None);
    EXPECT_EQ(r.extracted, 1);
    EXPECT_EQ(r.badNames, 1);
    EXPECT_EQ(countEntries(r.dest), 1);
}

TEST_F(ArchiveTest, DeepFoldersAreTakenBack) {
    const std::string a = zip("deep.zip", {{deepName(300) + "f.txt", std::string(1000, 'f')}, {"g.txt", std::string(1000, 'g')}});
    Progress p;
    stepAt(p, 1001, [&] { p.cancel = true; });   // in the second file, whichever that is
    const ExtractResult r = nanoarc::extract(a, "", tmp + "/out", true, p);
    EXPECT_EQ(r.err, Err::Cancelled);
    EXPECT_TRUE(r.rolledBack);
    EXPECT_FALSE(exists(tmp + "/out"));
}

TEST_F(ArchiveTest, ListsMadeToUseUpTheMemoryAreRefused) {
    // Each name alone fits a path; the folders of all of them together, spelled out, are over 64 MB.
    std::vector<ZEntry> deep;
    for (int i = 0; i < 24; i++) deep.push_back({std::to_string(i) + "/" + deepName(1850) + "f", "f"});
    ExtractResult r = extractAll(zip("folders.zip", deep), tmp + "/out");
    EXPECT_EQ(r.err, Err::TooBig);
    EXPECT_FALSE(exists(tmp + "/out"));

    // Over 32 MB of names.
    std::vector<ZEntry> names;
    for (int i = 0; i < 520; i++) names.push_back({std::to_string(1000 + i) + std::string(65500, 'n'), "", false});
    const std::string big = zip("names.zip", names);
    const Index idx = nanoarc::readIndex(big);
    EXPECT_EQ(idx.err, Err::TooBig);
    EXPECT_TRUE(idx.entries.empty());
    EXPECT_EQ(extractAll(big, tmp + "/out").err, Err::TooBig);
    EXPECT_FALSE(exists(tmp + "/out"));
}

TEST_F(ArchiveTest, TakingBackNeverFollowsALink) {
    const std::string a = zip("a.zip", {{"d/f0.txt", std::string(1000, '0')}, {"d/f1.txt", std::string(1000, '1')}});
    const std::string outside = tmp + "/outside", out = tmp + "/out";
    mkdir(outside.c_str(), 0755);
    writeFile(outside + "/f0.txt", "mine");
    writeFile(outside + "/f1.txt", "mine");
    Progress p;
    // While the second file is written, the folder is swapped for a link and Cancel is pressed.
    stepAt(p, 1001, [&] {
        EXPECT_EQ(rename((out + "/d").c_str(), (out + "/e").c_str()), 0);
        EXPECT_EQ(symlink(outside.c_str(), (out + "/d").c_str()), 0);
        p.cancel = true;
    });
    const ExtractResult r = nanoarc::extract(a, "", out, true, p);
    EXPECT_EQ(r.err, Err::Cancelled);
    EXPECT_FALSE(r.rolledBack);
    EXPECT_EQ(readFile(outside + "/f0.txt"), "mine");   // both: libziparchive gives entries in its own order
    EXPECT_EQ(readFile(outside + "/f1.txt"), "mine");
}

TEST_F(ArchiveTest, AFolderSwappedForALinkIsNotFollowed) {
    const std::string arc = zip("a.zip", {{"game.bin", "x"}});
    for (const bool newFolder : {false, true}) {
        const std::string dest = tmp + (newFolder ? "/b" : "/a"), other = dest + "-other";
        ASSERT_EQ(mkdir(dest.c_str(), 0755), 0);
        ASSERT_EQ(mkdir(other.c_str(), 0755), 0);
        Progress p;
        stepAt(p, 0, [&] {   // after the folder was checked, before anything is made in it
            EXPECT_EQ(rename(dest.c_str(), (dest + ".old").c_str()), 0);
            EXPECT_EQ(symlink(other.c_str(), dest.c_str()), 0);
        });
        const ExtractResult r = nanoarc::extract(arc, "", newFolder ? dest + "/game" : dest, newFolder, p);
        EXPECT_EQ(r.err, Err::None) << r.detail;
        EXPECT_EQ(countEntries(other), 0);
        EXPECT_TRUE(exists(dest + ".old" + (newFolder ? "/game/game.bin" : "/game.bin")));
    }
}

TEST_F(ArchiveTest, CompressFailsWhenAFileChangesItsSize) {
    if (onTmpfs(tmp)) GTEST_SKIP() << "temp dir is tmpfs";
    const std::string f = tmp + "/save.bin";
    writeFile(f, std::string(200000, 's'));
    Progress grows;
    stepAt(grows, 1, [&] { std::ofstream(f, std::ios::binary | std::ios::app) << "more"; });
    nanoarc::CompressResult c = nanoarc::compressToZip(f, grows);
    EXPECT_EQ(c.err, Err::Read);
    EXPECT_EQ(c.detail, f);
    EXPECT_FALSE(exists(f + ".zip"));

    writeFile(f, std::string(200000, 's'));
    Progress shrinks;
    stepAt(shrinks, 1, [&] { EXPECT_EQ(truncate(f.c_str(), 70000), 0); });
    EXPECT_EQ(nanoarc::compressToZip(f, shrinks).err, Err::Read);
    EXPECT_FALSE(exists(f + ".zip"));
}

TEST_F(ArchiveTest, CompressStaysInItsFolder) {
    if (onTmpfs(tmp)) GTEST_SKIP() << "temp dir is tmpfs";
    const std::string src = tmp + "/src", outside = tmp + "/outside";
    mkdir(src.c_str(), 0755);
    mkdir((src + "/sub").c_str(), 0755);
    mkdir(outside.c_str(), 0755);
    writeFile(src + "/a.txt", "first");
    writeFile(src + "/sub/key", "game");
    writeFile(outside + "/key", "mine");
    // The tree was walked; now a folder in it becomes a link to one elsewhere.
    Progress p;
    stepAt(p, 1, [&] {
        EXPECT_EQ(rename((src + "/sub").c_str(), (tmp + "/moved").c_str()), 0);
        EXPECT_EQ(symlink(outside.c_str(), (src + "/sub").c_str()), 0);
    });
    nanoarc::CompressResult c = nanoarc::compressToZip(src, p);
    EXPECT_EQ(c.err, Err::Read);
    EXPECT_EQ(c.detail, src + "/sub/key");
    EXPECT_FALSE(exists(src + ".zip"));

    // Or a file becomes a FIFO, which must not hold the worker for ever.
    ASSERT_EQ(unlink((src + "/sub").c_str()), 0);
    writeFile(src + "/z.txt", "last");
    Progress q;
    stepAt(q, 1, [&] {
        EXPECT_EQ(unlink((src + "/z.txt").c_str()), 0);
        EXPECT_EQ(mkfifo((src + "/z.txt").c_str(), 0644), 0);
    });
    EXPECT_EQ(nanoarc::compressToZip(src, q).err, Err::Read);
    EXPECT_FALSE(exists(src + ".zip"));
}

TEST_F(ArchiveTest, CompressRefusesFoldersWithoutEnd) {
    if (onTmpfs(tmp)) GTEST_SKIP() << "temp dir is tmpfs";
    const std::string src = tmp + "/src";
    mkdir(src.c_str(), 0755);
    std::string dir = src;
    for (int i = 0; i < 300; i++) {
        dir += "/a";
        ASSERT_EQ(mkdir(dir.c_str(), 0755), 0);
    }
    Progress p;
    EXPECT_EQ(nanoarc::compressToZip(src, p).err, Err::Read);
    EXPECT_FALSE(exists(src + ".zip"));
}

// ---- what a damaged, odd or oversized archive does to the player's files ------------------------------

TEST_F(ArchiveTest, TheListIsExact) {
    const std::string a = zip("list.zip", {
        {"b/a.txt", "12345"},
        {"b/", "", false, -1, 0x0800, 040755},
        {"lnk", "/etc/passwd", false, -1, 0x0800, 0120777},
        {"../up.txt", "u"},
        {"/abs.txt", "a"},
        {"./w\\c.txt", "123", false},
    });
    const Index idx = nanoarc::readIndex(a);
    ASSERT_EQ(idx.err, Err::None);
    std::vector<std::string> got;
    for (const auto& e : idx.entries)
        got.push_back(e.path + (e.isDir ? " folder " : e.isLink ? " link " : " file ") + std::to_string(e.size));
    std::sort(got.begin(), got.end());   // libziparchive gives entries in its own order
    EXPECT_EQ(got, (std::vector<std::string>{"b folder 0", "b/a.txt file 5", "lnk link 11", "w/c.txt file 3"}));
}

TEST_F(ArchiveTest, ZipDamagedContentIsNotADone) {
    // Stored, so neither its length nor the unpacking tells: only its checksum does.
    const ZEntry game{"game.bin", std::string(3000, 'g'), false};
    std::string z = buildZip({game});
    z[z.find("gggg")] = 'h';
    const std::string a = tmp + "/a.zip";
    writeFile(a, z);
    ExtractResult r = extractAll(a, tmp + "/out");
    EXPECT_EQ(r.err, Err::Corrupt);
    EXPECT_TRUE(r.rolledBack);
    EXPECT_FALSE(exists(tmp + "/out"));

    // Into a folder that was there: nothing half right is left, and what was in it stays.
    const std::string dest = tmp + "/dest";
    mkdir(dest.c_str(), 0755);
    writeFile(dest + "/mine.txt", "mine");
    r = extractAll(a, dest, /*newFolder=*/false);
    EXPECT_EQ(r.err, Err::Corrupt);
    EXPECT_FALSE(r.rolledBack);
    EXPECT_EQ(countEntries(dest), 1);
    EXPECT_EQ(readFile(dest + "/mine.txt"), "mine");
}

TEST_F(ArchiveTest, TwoEntriesOfOneNameNeverOverwrite) {
    // The same file by two spellings, and a file with the name of another's folder.
    const std::string a = zip("twice.zip", {{"d/x.txt", "1"}, {"d\\x.txt", "2"}, {"n", "3"}, {"n/y.txt", "4"}});
    ExtractResult r = extractAll(a, tmp + "/out");
    ASSERT_EQ(r.err, Err::None);
    EXPECT_EQ(r.extracted, 2);
    EXPECT_EQ(r.existing, 2);
    const std::string x = readFile(r.dest + "/d/x.txt");
    EXPECT_TRUE(x == "1" || x == "2") << x;   // whichever came first

    // A file of the player's where the archive has a folder.
    const std::string have = tmp + "/have";
    mkdir(have.c_str(), 0755);
    writeFile(have + "/n", "mine");
    r = extractAll(a, have, /*newFolder=*/false);
    ASSERT_EQ(r.err, Err::None);
    EXPECT_EQ(r.extracted, 1);
    EXPECT_EQ(r.existing, 3);
    EXPECT_EQ(readFile(have + "/n"), "mine");
}

TEST_F(ArchiveTest, AMethodThatIsNotReadIsSaid) {
    ZEntry odd{"big.bin", "packed another way", false};
    odd.method = 9;   // Deflate64: Windows' own zips use it for files over 2 GB
    const std::string a = zip("odd.zip", {odd});
    ExtractResult r = extractAll(a, tmp + "/out");
    EXPECT_EQ(r.err, Err::Method);
    EXPECT_EQ(r.unsupported, 1);
    EXPECT_FALSE(exists(tmp + "/out"));
    EXPECT_EQ(nanoarc::readEntry(a, Format::Zip, "big.bin", kMiB, kMiB).err, Err::Method);

    r = extractAll(zip("mix.zip", {odd, {"plain.txt", "p"}}), tmp + "/mix");
    EXPECT_EQ(r.err, Err::None);
    EXPECT_EQ(r.extracted, 1);
    EXPECT_EQ(r.unsupported, 1);
    EXPECT_EQ(countEntries(r.dest), 1);
}

TEST_F(ArchiveTest, TooLittleSpaceIsSaidBeforeAnythingIsWritten) {
    struct statvfs v;
    ASSERT_EQ(statvfs(tmp.c_str(), &v), 0);
    constexpr uint64_t kDeclared = 0xFFFFFFF0u;   // about the most an entry can declare without zip64
    const uint64_t n = (uint64_t)v.f_bavail * (uint64_t)v.f_frsize / kDeclared + 2;
    if (n > 60000) GTEST_SKIP() << "the drive has more free than a plain zip can declare";
    std::vector<ZEntry> many;
    for (uint64_t i = 0; i < n; i++) many.push_back({"f" + std::to_string(i), "f", true, (int64_t)kDeclared});
    const ExtractResult r = extractAll(zip("full.zip", many), tmp + "/out");
    EXPECT_EQ(r.err, Err::NoSpaceCheck);
    EXPECT_GT(r.needBytes, r.freeBytes);
    EXPECT_FALSE(exists(tmp + "/out"));
}

TEST_F(ArchiveTest, SevenZipCancelRollsBack) {
    const std::string a = nanotest::fixture("archive/good.7z");
    Progress before;
    before.cancel = true;
    EXPECT_EQ(nanoarc::extract(a, "", tmp + "/out", true, before).err, Err::Cancelled);
    EXPECT_FALSE(exists(tmp + "/out"));

    Progress during;
    stepAt(during, 1, [&] { during.cancel = true; });
    const ExtractResult r = nanoarc::extract(a, "", tmp + "/out", true, during);
    EXPECT_EQ(r.err, Err::Cancelled);
    EXPECT_TRUE(r.rolledBack);
    EXPECT_EQ(r.extracted, 0);
    EXPECT_FALSE(exists(tmp + "/out"));
}

TEST_F(ArchiveTest, CompressStoppedLeavesNoZip) {
    if (onTmpfs(tmp)) GTEST_SKIP() << "temp dir is tmpfs";
    const std::string src = tmp + "/src";
    mkdir(src.c_str(), 0755);
    writeFile(src + "/a.txt", "first");
    writeFile(src + "/b.txt", "second");
    Progress p;
    stepAt(p, 1, [&] { p.cancel = true; });
    EXPECT_EQ(nanoarc::compressToZip(src, p).err, Err::Cancelled);
    EXPECT_FALSE(exists(src + ".zip"));
    EXPECT_EQ(countEntries(src), 2);

    // A name that is not UTF-8 is named, not left out of the zip.
    writeFile(src + "/caf\x82.txt", "x");
    Progress q;
    const nanoarc::CompressResult c = nanoarc::compressToZip(src, q);
    EXPECT_EQ(c.err, Err::BadName);
    EXPECT_EQ(c.detail, "src/caf\x82.txt");
    EXPECT_FALSE(exists(src + ".zip"));
}

// A zip of one file whose list of files is said to have listBytes bytes at listAt (-1: as it is), in a
// zip64 end record if asked.
std::string oneFileZip(int64_t listBytes, int64_t listAt, bool zip64) {
    std::string z = buildZip({{"a.txt", "hello"}});
    std::string end = z.substr(z.size() - 22);
    z.resize(z.size() - 22);
    uint32_t bytes, at;
    memcpy(&bytes, &end[12], 4);
    memcpy(&at, &end[16], 4);
    if (listBytes >= 0) bytes = (uint32_t)listBytes;
    if (listAt >= 0) at = (uint32_t)listAt;
    if (zip64) {
        const uint32_t end64At = (uint32_t)z.size();
        put32(z, 0x06064b50); put32(z, 44); put32(z, 0); put16(z, 45); put16(z, 45); put32(z, 0); put32(z, 0);
        put32(z, 1); put32(z, 0); put32(z, 1); put32(z, 0);   // files on this disk, files
        put32(z, bytes); put32(z, 0); put32(z, at); put32(z, 0);
        put32(z, 0x07064b50); put32(z, 0); put32(z, end64At); put32(z, 0); put32(z, 1);
        bytes = at = 0xFFFFFFFF;
    }
    end.resize(12);
    put32(end, bytes); put32(end, at); put16(end, 0);
    return z + end;
}

// A list of no bytes ended Nano inside libziparchive (NanoZipCheck.h).
TEST_F(ArchiveTest, AZipWithFilesAndNoListIsDamaged) {
    const std::string p = tmp + "/a.zip";
    for (const bool zip64 : {false, true}) {
        SCOPED_TRACE(zip64);
        writeFile(p, oneFileZip(0, 0, zip64));
        EXPECT_EQ(nanoarc::readIndex(p).err, Err::Corrupt);
        EXPECT_EQ(extractAll(p, tmp + "/out").err, Err::Corrupt);
        EXPECT_FALSE(exists(tmp + "/out"));
        writeFile(p, oneFileZip(45, -1, zip64));   // a byte less than one file needs
        EXPECT_EQ(nanoarc::readIndex(p).err, Err::Corrupt);

        writeFile(p, oneFileZip(-1, -1, zip64));   // the same zip undamaged opens
        const Index idx = nanoarc::readIndex(p);
        EXPECT_EQ(idx.err, Err::None);
        EXPECT_TRUE(hasEntry(idx, "a.txt"));
    }
}

TEST_F(ArchiveTest, AZipWithACommentOpens) {
    std::string z = buildZip({{"a.txt", "hello"}});
    const std::string comment = "Dumped by hand";
    z.resize(z.size() - 2);
    put16(z, (uint16_t)comment.size());
    writeFile(tmp + "/a.zip", z + comment);
    const Index idx = nanoarc::readIndex(tmp + "/a.zip");
    EXPECT_EQ(idx.err, Err::None);
    EXPECT_TRUE(hasEntry(idx, "a.txt"));
}

}  // namespace
