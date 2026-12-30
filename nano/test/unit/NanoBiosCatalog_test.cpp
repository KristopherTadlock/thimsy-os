#include <gtest/gtest.h>

#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>

#include "NanoBiosCatalog.h"
#include "nano_test_fs.h"
#include "nano_test_zip.h"

using namespace android::nanobios;
using nanotest::TempDir;

namespace {

bool isHex(const char* s, size_t n) {
  if (strlen(s) != n) return false;
  for (; *s; s++)
    if (!strchr("0123456789abcdef", *s)) return false;
  return true;
}

std::vector<uint8_t> bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

}  // namespace

// ---- the catalogue

TEST(BiosCatalog, RowsAreUniqueAndComplete) {
  std::set<std::string> ids;
  for (const auto& r : rows()) {
    EXPECT_TRUE(ids.insert(r.id).second) << "duplicate row " << r.id;
    EXPECT_GE(r.section, SEC_REQUIRED); EXPECT_LE(r.section, SEC_OPTIONAL);
    EXPECT_TRUE(r.system && *r.system) << r.id;
    EXPECT_TRUE(r.emulators && r.qualifier && r.note) << r.id;
    EXPECT_EQ(findRow(r.id), &r);
  }
  EXPECT_EQ(findRow("no-such-row"), nullptr);
}

TEST(BiosCatalog, FilesAreConsistent) {
  for (const auto& f : files()) {
    SCOPED_TRACE(f.name);
    EXPECT_NE(findRow(f.row), nullptr) << f.row;
    EXPECT_TRUE(!*f.sha1 || isHex(f.sha1, 40)) << f.sha1;
    EXPECT_TRUE(!*f.md5 || isHex(f.md5, 32)) << f.md5;
    if (f.match == MATCH_SHA1) EXPECT_TRUE(*f.sha1);
    if (f.match == MATCH_MD5) EXPECT_TRUE(*f.md5);
    if (f.match == MATCH_ZIPSET) EXPECT_NE(findZipSet(f.name), nullptr);
    if (f.sizeMax) EXPECT_GE(f.sizeMax, f.size);
    EXPECT_FALSE(sizeText(f).empty());
    for (const auto& s : f.slots) {
      EXPECT_GE(s.kind, 0); EXPECT_LT(s.kind, SLOT_KIND_COUNT);
      ASSERT_NE(s.path, nullptr);
      EXPECT_EQ(strstr(s.path, ".."), nullptr) << s.path;   // a slot never writes outside its base
      EXPECT_NE(s.path[0], '/') << s.path;
    }
  }
}

TEST(BiosCatalog, ZipSetsAreConsistent) {
  for (const auto& z : zipSets()) {
    SCOPED_TRACE(z.name);
    EXPECT_EQ(findZipSet(z.name), &z);
    for (const auto& m : z.members) {
      for (const char* p = m.name; *p; p++) EXPECT_FALSE(*p >= 'A' && *p <= 'Z') << m.name;   // compared lower-case
      EXPECT_TRUE(!*m.sha1 || isHex(m.sha1, 40)) << m.name;
    }
    for (const auto& group : z.need)
      for (const char* n : group) {
        const size_t len = strlen(n);
        if (len && n[len - 1] == '*') continue;
        bool member = false;
        for (const auto& m : z.members) member |= !strcmp(m.name, n);
        EXPECT_TRUE(member) << n;
      }
  }
  EXPECT_EQ(findZipSet("nope.zip"), nullptr);
}

// A zip holding exactly a set's members (a non-merged set) is taken for that set and no earlier one:
// a parent's set comes before its clone's and needs a ROM the clone's zip lacks.
TEST(BiosCatalog, EachZipSetRecognisesItsOwnZip) {
  for (const auto& z : zipSets()) {
    SCOPED_TRACE(z.name);
    auto inZip = [&z](const ZipMember& m) {
      for (const auto& o : z.members)
        if (!strcmp(o.name, m.name) && o.size == m.size && o.crc == m.crc) return true;
      return false;
    };
    const ZipSet* first = nullptr;
    for (const auto& t : zipSets()) {
      bool usable = !t.need.empty();
      for (const auto& group : t.need) {
        bool any = false;
        for (const char* n : group) {
          const size_t len = strlen(n);
          for (const auto& m : (len && n[len - 1] == '*') ? z.members : t.members) {
            if (len && n[len - 1] == '*') any |= !strncmp(m.name, n, len - 1);
            else any |= !strcmp(m.name, n) && inZip(m);
          }
        }
        usable &= any;
      }
      if (usable) { first = &t; break; }
    }
    EXPECT_EQ(first, &z) << (first ? first->name : "none");
  }
}

// MAME4droid 2024 (not shipped): MAME's own zips, installed whole into its roms folder, which the launch
// commands put in -rompath.
TEST(BiosCatalog, Mame4droidSets) {
  EXPECT_STREQ(slotPackage(SLOT_MAME4DROID), "com.seleuco.mame4d2024");
  EXPECT_STREQ(slotAppName(SLOT_MAME4DROID), "MAME4droid 2024");
  std::set<std::string> zips;
  for (const auto& r : rows()) {
    if (strncmp(r.id, "m4d_", 4)) continue;
    SCOPED_TRACE(r.id);
    EXPECT_STREQ(r.emulators, "MAME4droid 2024");
    EXPECT_EQ(r.section, SEC_REQUIRED);
    int n = 0;
    for (const auto& f : files()) {
      if (strcmp(f.row, r.id)) continue;
      n++;
      SCOPED_TRACE(f.name);
      EXPECT_EQ(f.match, MATCH_ZIPSET);
      ASSERT_FALSE(f.slots.empty());
      for (const auto& s : f.slots) EXPECT_EQ(s.kind, SLOT_MAME4DROID);
      const ZipSet* z = findZipSet(f.name);
      ASSERT_NE(z, nullptr);
      EXPECT_FALSE(z->need.empty());
      for (const auto& m : z->members) EXPECT_TRUE(isHex(m.sha1, 40)) << m.name;   // every MAME ROM has one
      zips.insert(f.name);
    }
    EXPECT_GT(n, 0);
  }
  // The machines Nano's MAME4droid players start, and the default devices among them that load ROMs.
  for (const char* z : {"apple2gs.zip", "ti99_4a.zip", "ti99_speech.zip", "coco.zip", "coco3.zip", "coco_fdc.zip",
                        "dragon32.zip", "dragon64.zip", "dragon_fdc.zip", "fmtownsux.zip", "fmtmarty.zip", "adam.zip",
                        "adam_kb.zip", "adam_prn.zip", "adam_ddp.zip", "adam_fdc.zip", "aa310.zip", "aa3000.zip",
                        "electron64.zip", "electron_plus3.zip", "fm7.zip", "fm77av.zip", "oric1.zip", "orica.zip",
                        "samcoupe.zip", "trs80l2.zip", "atom.zip", "atom_discpack.zip", "astrocde.zip", "gamate.zip",
                        "gamecom.zip", "vsmile.zip", "supracan.zip", "gmaster.zip", "studio2.zip", "advision.zip",
                        "apfm1000.zip"})
    EXPECT_TRUE(zips.count(z)) << z;
  // The A440/1 has the A3000's ROMs.
  bool a4401 = false;
  for (const auto& f : files())
    if (!strcmp(f.name, "aa3000.zip"))
      for (const auto& s : f.slots) a4401 |= !strcmp(s.path, "aa4401.zip");
  EXPECT_TRUE(a4401);
}

TEST(BiosCatalog, SlotKindsHaveNames) {
  for (int k = 0; k < SLOT_KIND_COUNT; k++) {
    EXPECT_NE(slotPackage(k), nullptr) << k;
    EXPECT_NE(slotAppName(k), nullptr) << k;
    EXPECT_TRUE(slotWhere(k) && *slotWhere(k)) << k;
    EXPECT_NE(slotWhereMoved(k), nullptr) << k;
  }
}

TEST(BiosCatalog, AllGroupsCoverEveryRowSorted) {
  const auto groups = allGroups();
  size_t nRows = 0;
  for (size_t i = 0; i < groups.size(); i++) {
    nRows += groups[i].rows.size();
    if (i) EXPECT_LE(strcasecmp(groups[i - 1].system.c_str(), groups[i].system.c_str()), 0);
  }
  EXPECT_EQ(nRows, rows().size());
  EXPECT_TRUE(*allFilesIntro());
  EXPECT_TRUE(*needNothingLine());
}

// hakuX reads console/mcpx.bin, bios.bin and eeprom.bin; dumps usually keep xemu's names.
TEST(BiosCatalog, XboxMcpxIsMatchedByMd5UnderAnyName) {
  int n = 0;
  for (const auto& f : files()) {
    if (strcmp(f.row, "xbox")) continue;
    EXPECT_FALSE(nameMatches(f, "mcpx.bin", 512)) << f.name;
    EXPECT_FALSE(nameMatches(f, "mcpx_1.0.bin", 512)) << f.name;
    if (f.match != MATCH_MD5) continue;
    n++;
    EXPECT_STREQ("d49c52a4102f6df7bcf8d0617ac475ed", f.md5);
    EXPECT_STREQ("", f.sha1);
    EXPECT_EQ(512u, f.size);
    EXPECT_STREQ("mcpx_1.0.bin", f.name);
    ASSERT_EQ(1u, f.slots.size());
    EXPECT_EQ(SLOT_HAKUX, f.slots[0].kind);
    EXPECT_STREQ("mcpx.bin", f.slots[0].path);
    EXPECT_TRUE(f.slots[0].flags & SLOTF_IF_ABSENT);
  }
  EXPECT_EQ(1, n);
}

TEST(BiosCatalog, XboxBiosIsRecognisedByItsUsualNames) {
  auto target = [](const std::string& name, uint64_t size) -> std::string {
    for (const auto& f : files())
      if (nameMatches(f, name, size)) {
        if (strcmp(f.row, "xbox") || f.slots.size() != 1 || f.slots[0].kind != SLOT_HAKUX) return "<other>";
        return f.slots[0].path;
      }
    return "";
  };
  for (const char* name : {"Complex_4627.bin", "complex_4627.BIN", "bios.bin", "BIOS.BIN", "flash.bin"}) {
    SCOPED_TRACE(name);
    EXPECT_EQ("bios.bin", target(name, 262144));
    EXPECT_EQ("bios.bin", target(name, 1048576));
    EXPECT_EQ("", target(name, 524288));
    EXPECT_EQ("", target(name, 262143));
  }
  EXPECT_EQ("eeprom.bin", target("eeprom.bin", 256));
  EXPECT_EQ("", target("Complex_4627.rom", 262144));
}

TEST(BiosCatalog, NameMatches) {
  File f{};
  f.match = MATCH_NAME; f.name = "movable.sed"; f.size = 288; f.sizeMax = 320;
  EXPECT_TRUE(nameMatches(f, "MOVABLE.sed", 300));
  EXPECT_FALSE(nameMatches(f, "movable.sed", 321));
  EXPECT_FALSE(nameMatches(f, "movable.sed2", 300));
  f.size = 0; f.sizeMax = 0;
  EXPECT_TRUE(nameMatches(f, "movable.sed", 12345));
  f.match = MATCH_SHA1;
  EXPECT_FALSE(nameMatches(f, "movable.sed", 12345));
}

TEST(BiosCatalog, SizeText) {
  File f{};
  f.match = MATCH_NAME; f.size = 512 * 1024;
  EXPECT_EQ(sizeText(f), "512 KB");
  f.size = 933636;
  EXPECT_EQ(sizeText(f), "933636 bytes");
  f.size = 256 * 1024; f.sizeMax = 4u << 20;
  EXPECT_EQ(sizeText(f), "256 KB to 4 MB");
  f.size = 0; f.sizeMax = 0;
  EXPECT_EQ(sizeText(f), "any size");
  f.match = MATCH_ZIPSET;
  EXPECT_EQ(sizeText(f), "zip");
}

TEST(BiosCatalog, RegionForLocale) {
  EXPECT_EQ(regionForLocale("en", "US"), REGION_USA);
  EXPECT_EQ(regionForLocale("en", "GB"), REGION_EUR);
  EXPECT_EQ(regionForLocale("en", ""), REGION_USA);
  EXPECT_EQ(regionForLocale("en", "jp"), REGION_JPN);   // region in any case
  EXPECT_EQ(regionForLocale("ja", ""), REGION_JPN);
  EXPECT_EQ(regionForLocale("de", ""), REGION_EUR);
  EXPECT_EQ(regionForLocale("FR", ""), REGION_EUR);
  EXPECT_EQ(regionForLocale("fr", "CA"), REGION_USA);   // the region wins over the language
  EXPECT_EQ(regionForLocale("pt", "BR"), REGION_USA);
  EXPECT_EQ(regionForLocale("es", "419"), REGION_USA);
  EXPECT_EQ(regionForLocale("en", "AU"), REGION_EUR);
  EXPECT_EQ(regionForLocale("zh", "TW"), REGION_USA);
  EXPECT_EQ(regionForLocale("", ""), REGION_USA);
}

// The region of the system's locale, as the BIOS dialog and the installer take it.
TEST(BiosCatalog, RegionForLocaleTag) {
  EXPECT_EQ(regionForLocaleTag("en-GB"), REGION_EUR);
  EXPECT_EQ(regionForLocaleTag("zh-Hant-TW"), REGION_USA);
  EXPECT_EQ(regionForLocaleTag("zh-Hans-CN"), REGION_USA);
  EXPECT_EQ(regionForLocaleTag("es-419"), REGION_USA);
  EXPECT_EQ(regionForLocaleTag("sr-Latn-RS"), REGION_EUR);
  EXPECT_EQ(regionForLocaleTag("de"), REGION_EUR);
  EXPECT_EQ(regionForLocaleTag(""), REGION_USA);
}

// A temperature unit or first day of the week set in Android's Regional preferences.
TEST(BiosCatalog, RegionalPreferencesKeepTheRegion) {
  EXPECT_EQ(regionForLocaleTag("en-GB-u-mu-celsius"), REGION_EUR);
  EXPECT_EQ(regionForLocaleTag("en-IE-u-mu-celsius"), REGION_EUR);
  EXPECT_EQ(regionForLocaleTag("en-AU-u-fw-mon"), REGION_EUR);
  EXPECT_EQ(regionForLocaleTag("en-US-u-fw-mon-mu-celsius"), REGION_USA);
  EXPECT_EQ(regionForLocaleTag("es-MX-u-mu-celsius"), REGION_USA);
  EXPECT_EQ(regionForLocaleTag("pt-BR-u-mu-celsius"), REGION_USA);
  EXPECT_EQ(regionForLocaleTag("en-JP-u-mu-celsius"), REGION_JPN);
  EXPECT_EQ(regionForLocaleTag("ja-JP-u-fw-mon"), REGION_JPN);
}

// What System Language stores (NanoMenuStrings.cpp kLocaleInfo).
TEST(BiosCatalog, RegionOfEachSystemLanguage) {
  EXPECT_EQ(regionForLocaleTag("ja-JP"), REGION_JPN);
  for (const char* l : {"en-US", "pt-BR", "ko-KR", "zh-CN", "zh-TW", "ar-SA", "th-TH"})
    EXPECT_EQ(regionForLocaleTag(l), REGION_USA) << l;
  for (const char* l : {"es-ES", "fr-FR", "de-DE", "it-IT", "nl-NL", "ru-RU", "tr-TR", "pl-PL", "el-GR", "he-IL",
                        "da-DK", "fi-FI", "sv-SE", "nb-NO"})
    EXPECT_EQ(regionForLocaleTag(l), REGION_EUR) << l;
}

TEST(BiosCatalog, Ps2RomverLabel) {
  int region = 99;
  EXPECT_EQ(ps2RomverLabel("0230AC20080220", &region), "USA v2.30");
  EXPECT_EQ(region, REGION_USA);
  EXPECT_EQ(ps2RomverLabel("0160EC20010704", &region), "Europe v1.60");
  EXPECT_EQ(region, REGION_EUR);
  EXPECT_EQ(ps2RomverLabel("0100JC20000117", &region), "Japan v1.00");
  EXPECT_EQ(region, REGION_JPN);
  EXPECT_EQ(ps2RomverLabel("0250HC20100408", &region), "Asia v2.50");
  EXPECT_EQ(region, -1);
  EXPECT_EQ(ps2RomverLabel("", &region), "");
  EXPECT_EQ(ps2RomverLabel("0230A", nullptr), "");
}

// ---- matchers

TEST(BiosMatchers, HashFile) {
  TempDir d("bios");
  ASSERT_TRUE(nanotest::writeFile(d / "abc", "abc", 3));
  std::string sha1, md5;
  ASSERT_TRUE(hashFile(d / "abc", &sha1, &md5));
  EXPECT_EQ(sha1, "a9993e364706816aba3e25717850c26c9cd0d89d");
  EXPECT_EQ(md5, "900150983cd24fb0d6963f7d28e17f72");
  ASSERT_TRUE(nanotest::writeFile(d / "empty", "", 0));
  ASSERT_TRUE(hashFile(d / "empty", &sha1, nullptr));
  EXPECT_EQ(sha1, "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  EXPECT_EQ(sha1Hex("abc", 3), "a9993e364706816aba3e25717850c26c9cd0d89d");
  // Larger than the 64 KiB read buffer.
  std::vector<uint8_t> big(200000, 'a');
  ASSERT_TRUE(nanotest::writeFile(d / "big", big));
  ASSERT_TRUE(hashFile(d / "big", &sha1, nullptr));
  EXPECT_EQ(sha1, sha1Hex(big.data(), big.size()));
  EXPECT_FALSE(hashFile(d / "missing", &sha1, &md5));
  EXPECT_FALSE(hashFile(d.path(), &sha1, &md5));
  ASSERT_EQ(symlink((d / "abc").c_str(), (d / "link").c_str()), 0);
  EXPECT_TRUE(hashFile(d / "link", &sha1, nullptr));
  EXPECT_FALSE(hashFile(d / "link", &sha1, nullptr, /*noFollow=*/true));
}

TEST(BiosMatchers, OpenRegular) {
  TempDir d("bios");
  ASSERT_TRUE(nanotest::writeFile(d / "f", "x", 1));
  int fd = openRegular(d / "f", true);
  ASSERT_GE(fd, 0);
  EXPECT_EQ(fcntl(fd, F_GETFL) & O_NONBLOCK, 0);   // cleared once open
  close(fd);
  EXPECT_LT(openRegular(d.path(), false), 0);
  ASSERT_EQ(symlink((d / "f").c_str(), (d / "l").c_str()), 0);
  fd = openRegular(d / "l", false);
  EXPECT_GE(fd, 0);
  if (fd >= 0) close(fd);
  EXPECT_LT(openRegular(d / "l", true), 0);
  // A FIFO with no writer would block a plain open forever.
  ASSERT_EQ(mkfifo((d / "fifo").c_str(), 0600), 0);
  EXPECT_LT(openRegular(d / "fifo", false), 0);
  EXPECT_LT(openRegular(d / "missing", false), 0);
}

TEST(BiosMatchers, ZipDirectory) {
  TempDir d("bios");
  nanotest::ZipMember a; a.name = "a.bin"; a.data = bytes("hello hello hello hello");
  nanotest::ZipMember b; b.name = "sub/b.bin"; b.data = bytes("world"); b.method = 8;
  ASSERT_TRUE(nanotest::writeFile(d / "t.zip", nanotest::makeZip({a, b})));
  std::vector<ZipEntry> dir;
  ASSERT_TRUE(zipDirectory(d / "t.zip", &dir));
  ASSERT_EQ(dir.size(), 2u);
  EXPECT_EQ(dir[0].name, "a.bin");
  EXPECT_EQ(dir[0].method, 0);
  EXPECT_EQ(dir[0].usize, a.data.size());
  EXPECT_EQ(dir[0].crc, (uint32_t)crc32(0, a.data.data(), (uInt)a.data.size()));
  EXPECT_EQ(dir[1].name, "sub/b.bin");
  EXPECT_EQ(dir[1].method, 8);
  EXPECT_EQ(dir[1].usize, 5u);

  // A trailing comment between the directory and the end of the file.
  auto withComment = nanotest::makeZip({a});
  nanotest::put16(withComment, withComment.size() - 2, 5);
  for (char c : std::string("note!")) withComment.push_back((uint8_t)c);
  ASSERT_TRUE(nanotest::writeFile(d / "c.zip", withComment));
  EXPECT_TRUE(zipDirectory(d / "c.zip", &dir));
  EXPECT_EQ(dir.size(), 1u);

  ASSERT_TRUE(nanotest::writeFile(d / "empty.zip", nanotest::makeZip({})));
  EXPECT_TRUE(zipDirectory(d / "empty.zip", &dir));
  EXPECT_TRUE(dir.empty());

  ASSERT_TRUE(nanotest::writeFile(d / "not.zip", bytes(std::string(100, 'x'))));
  EXPECT_FALSE(zipDirectory(d / "not.zip", &dir));
  auto z = nanotest::makeZip({a, b});
  auto badCd = z;   // the directory offset points past the end
  nanotest::put32(badCd, badCd.size() - 6, 0x7fffffff);
  ASSERT_TRUE(nanotest::writeFile(d / "badcd.zip", badCd));
  EXPECT_FALSE(zipDirectory(d / "badcd.zip", &dir));
  auto badCount = z;   // claims more entries than the directory holds
  nanotest::put16(badCount, badCount.size() - 12, 3);
  ASSERT_TRUE(nanotest::writeFile(d / "badcount.zip", badCount));
  EXPECT_FALSE(zipDirectory(d / "badcount.zip", &dir));
  for (size_t cut = 0; cut < z.size(); cut += 7) {
    std::vector<uint8_t> t(z.begin(), z.begin() + cut);
    ASSERT_TRUE(nanotest::writeFile(d / "cut.zip", t));
    EXPECT_FALSE(zipDirectory(d / "cut.zip", &dir)) << cut;
  }
  ASSERT_EQ(symlink((d / "t.zip").c_str(), (d / "l.zip").c_str()), 0);
  EXPECT_FALSE(zipDirectory(d / "l.zip", &dir));   // the scan resolves links itself
}

TEST(BiosMatchers, ZipMemberSha1) {
  TempDir d("bios");
  std::vector<uint8_t> payload(100000);
  for (size_t i = 0; i < payload.size(); i++) payload[i] = (uint8_t)(i * 31 / 7);
  nanotest::ZipMember s; s.name = "stored.bin"; s.data = payload;
  nanotest::ZipMember f; f.name = "deflated.bin"; f.data = payload; f.method = 8;
  nanotest::ZipMember e; e.name = "empty.bin"; e.method = 8;
  ASSERT_TRUE(nanotest::writeFile(d / "t.zip", nanotest::makeZip({s, f, e})));
  std::vector<ZipEntry> dir;
  ASSERT_TRUE(zipDirectory(d / "t.zip", &dir));
  ASSERT_EQ(dir.size(), 3u);
  const std::string want = sha1Hex(payload.data(), payload.size());
  EXPECT_EQ(zipMemberSha1(d / "t.zip", dir[0]), want);
  EXPECT_EQ(zipMemberSha1(d / "t.zip", dir[1]), want);
  EXPECT_EQ(zipMemberSha1(d / "t.zip", dir[2]), sha1Hex("", 0));

  ZipEntry lie = dir[1];
  lie.usize += 1;                                    // inflates short of the size claimed
  EXPECT_EQ(zipMemberSha1(d / "t.zip", lie), "");
  lie = dir[0];
  lie.usize -= 1;                                    // stored with csize != usize
  EXPECT_EQ(zipMemberSha1(d / "t.zip", lie), "");
  lie = dir[0];
  lie.method = 12;
  EXPECT_EQ(zipMemberSha1(d / "t.zip", lie), "");
  lie = dir[0];
  lie.usize = lie.csize = 65u * 1024 * 1024;         // over the 64 MB member cap
  EXPECT_EQ(zipMemberSha1(d / "t.zip", lie), "");
  lie = dir[0];
  lie.localOffset = 1;                               // no local header there
  EXPECT_EQ(zipMemberSha1(d / "t.zip", lie), "");
  lie = dir[1];
  lie.csize = 1u << 30;                              // runs past the end of the file
  EXPECT_EQ(zipMemberSha1(d / "t.zip", lie), "");
}

// A zip whose directory names, sizes and CRCs match a known set is still not that set unless the
// members' contents hash right.
TEST(BiosMatchers, ZipMatchSetChecksContents) {
  TempDir d("bios");
  const ZipSet* q = findZipSet("qsound.zip");
  ASSERT_NE(q, nullptr);
  ASSERT_FALSE(q->members.empty());
  const ZipMember& m = q->members[0];
  nanotest::ZipMember fake;
  fake.name = m.name;
  fake.data.assign(m.size, 0);
  fake.fakeCrc = true;
  fake.crc = m.crc;
  ASSERT_TRUE(nanotest::writeFile(d / "q.zip", nanotest::makeZip({fake})));
  std::vector<std::string> found;
  EXPECT_EQ(zipMatchSet(d / "q.zip", &found), nullptr);
  EXPECT_TRUE(found.empty());
  EXPECT_EQ(zipMatchSet(d / "missing.zip", &found), nullptr);
}

namespace {

// A 4 MiB PS2 image: RESET (0x100 bytes), then the ROMDIR itself, EXTINFO and ROMVER.
std::vector<uint8_t> makePs2(const char* romver, size_t size = 4u << 20) {
  std::vector<uint8_t> rom(size, 0);
  auto entry = [&](size_t at, const char* name, uint32_t len) {
    memcpy(&rom[at], name, strlen(name));
    nanotest::put32(rom, at + 12, len);
  };
  entry(0x100, "RESET", 0x100);
  entry(0x110, "ROMDIR", 0x50);
  entry(0x120, "EXTINFO", 0x10);
  entry(0x130, "ROMVER", 0x10);
  // RESET at 0, ROMDIR at 0x100 (0x50 -> 0x150 aligned), EXTINFO at 0x150, ROMVER at 0x160.
  memcpy(&rom[0x160], romver, strlen(romver));
  return rom;
}

}  // namespace

TEST(BiosMatchers, Ps2Romver) {
  TempDir d("bios");
  ASSERT_TRUE(nanotest::writeFile(d / "ok.bin", makePs2("0230AC20080220\n")));
  EXPECT_EQ(ps2Romver(d / "ok.bin"), "0230AC20080220");
  ASSERT_TRUE(nanotest::writeFile(d / "bad.bin", makePs2("02X0AC20080220")));
  EXPECT_EQ(ps2Romver(d / "bad.bin"), "");
  ASSERT_TRUE(nanotest::writeFile(d / "nozone.bin", makePs2("02301C20080220")));
  EXPECT_EQ(ps2Romver(d / "nozone.bin"), "");
  ASSERT_TRUE(nanotest::writeFile(d / "short.bin", makePs2("0230AC20080220", (4u << 20) - 1)));
  EXPECT_EQ(ps2Romver(d / "short.bin"), "");         // not a 4 MiB image
  ASSERT_TRUE(nanotest::writeFile(d / "zero.bin", std::vector<uint8_t>(4u << 20, 0)));
  EXPECT_EQ(ps2Romver(d / "zero.bin"), "");          // no ROMDIR
  auto huge = makePs2("0230AC20080220");
  nanotest::put32(huge, 0x12C, 0xFFFFFFF0u);         // EXTINFO's size pushes ROMVER off the image
  ASSERT_TRUE(nanotest::writeFile(d / "huge.bin", huge));
  EXPECT_EQ(ps2Romver(d / "huge.bin"), "");
}

TEST(BiosMatchers, IsVitaPup) {
  TempDir d("bios");
  std::vector<uint8_t> h(0x40, 0);
  memcpy(h.data(), "SCEUF", 5);
  nanotest::put32(h, 0x10, 0x03650000);
  ASSERT_TRUE(nanotest::writeFile(d / "PSVUPDAT.PUP", h));
  uint32_t fw = 0;
  EXPECT_TRUE(isVitaPup(d / "PSVUPDAT.PUP", &fw));
  EXPECT_EQ(fw, 0x03650000u);
  EXPECT_TRUE(isVitaPup(d / "PSVUPDAT.PUP", nullptr));
  std::vector<uint8_t> shortH(h.begin(), h.begin() + 0x1F);
  ASSERT_TRUE(nanotest::writeFile(d / "short.pup", shortH));
  EXPECT_FALSE(isVitaPup(d / "short.pup", &fw));
  h[0] = 'X';
  ASSERT_TRUE(nanotest::writeFile(d / "bad.pup", h));
  EXPECT_FALSE(isVitaPup(d / "bad.pup", &fw));
  EXPECT_FALSE(isVitaPup(d.path(), &fw));
}

// ---- GameCube IPL and Xbox dashboard

namespace {

const char kIplNtsc[] = "(C) 1999-2001 Nintendo.  All rights reserved.(C) 1999 ArtX Inc.  All rights reserved.";

// A 2 MiB IPL of nobody's: the header (plain text, NUL-padded to 0x100), scrambled-looking bytes, and
// something at the two font offsets.
std::vector<uint8_t> makeIpl(const std::string& header, bool fonts = true, size_t size = kGcIplSize) {
  std::vector<uint8_t> rom(size, 0);
  memcpy(rom.data(), header.data(), std::min<size_t>(header.size(), 0x100));
  for (size_t i = 0x100; i < 0x1aff00 && i < size; i++) rom[i] = (uint8_t)(i * 13 + (i >> 9));
  if (fonts && size == kGcIplSize) {
    memcpy(&rom[0x1aff00], "Yay0", 4);
    memcpy(&rom[0x1fcf00], "Yay0", 4);
  }
  return rom;
}

}  // namespace

TEST(BiosMatchers, GcIplHeader) {
  bool pal = true;
  std::vector<uint8_t> h(0x100, 0);
  memcpy(h.data(), kIplNtsc, strlen(kIplNtsc));
  EXPECT_TRUE(gcIplHeaderOk(h.data(), h.size(), &pal));
  EXPECT_FALSE(pal);
  const std::string palHeader = std::string(kIplNtsc) + "PAL  Revision 1.2  ";
  memcpy(h.data(), palHeader.data(), palHeader.size());
  EXPECT_TRUE(gcIplHeaderOk(h.data(), h.size(), &pal));
  EXPECT_TRUE(pal);
  // Brazil's "MPAL Revision 1.1" (MAME's gcbr) is an NTSC one to Dolphin (Boot.cpp); "NTSC Revision 1.2" too.
  for (const char* rev : {"MPAL Revision 1.1  ", "NTSC Revision 1.2  "}) {
    std::vector<uint8_t> r(0x100, 0);
    const std::string t = std::string(kIplNtsc) + rev;
    memcpy(r.data(), t.data(), t.size());
    pal = true;
    EXPECT_TRUE(gcIplHeaderOk(r.data(), r.size(), &pal)) << rev;
    EXPECT_FALSE(pal) << rev;
  }
  EXPECT_FALSE(gcIplHeaderOk(h.data(), 0xff, &pal));   // shorter than the header
  std::vector<uint8_t> other(0x100, 0);
  memcpy(other.data(), "(C) 1999 Someone Else.", 22);
  EXPECT_FALSE(gcIplHeaderOk(other.data(), other.size(), &pal));
  std::vector<uint8_t> scrambled(0x100, 0x9c);   // no plain text at all
  EXPECT_FALSE(gcIplHeaderOk(scrambled.data(), scrambled.size(), &pal));
  std::vector<uint8_t> bin(h);
  bin[strlen(kIplNtsc) + 2] = 0x07;               // a control byte inside the text
  EXPECT_FALSE(gcIplHeaderOk(bin.data(), bin.size(), &pal));
}

TEST(BiosMatchers, GcIplCheck) {
  TempDir d("bios");
  bool pal = true;
  ASSERT_TRUE(nanotest::writeFile(d / "IPL.bin", makeIpl(kIplNtsc)));
  EXPECT_TRUE(gcIplCheck(d / "IPL.bin", &pal));
  EXPECT_FALSE(pal);
  ASSERT_TRUE(nanotest::writeFile(d / "pal.bin", makeIpl(std::string(kIplNtsc) + "PAL  Revision 1.0  ")));
  EXPECT_TRUE(gcIplCheck(d / "pal.bin", &pal));
  EXPECT_TRUE(pal);
  ASSERT_TRUE(nanotest::writeFile(d / "nofonts.bin", makeIpl(kIplNtsc, false)));
  EXPECT_FALSE(gcIplCheck(d / "nofonts.bin", &pal));   // cut short or padded: no fonts for Dolphin
  ASSERT_TRUE(nanotest::writeFile(d / "short.bin", makeIpl(kIplNtsc, true, kGcIplSize - 1)));
  EXPECT_FALSE(gcIplCheck(d / "short.bin", &pal));
  ASSERT_TRUE(nanotest::writeFile(d / "dc_boot.bin", makeIpl("SEGA ENTERPRISES")));
  EXPECT_FALSE(gcIplCheck(d / "dc_boot.bin", &pal));   // another 2 MiB BIOS
  EXPECT_FALSE(gcIplCheck(d / "missing.bin", &pal));
  ASSERT_EQ(0, symlink((d / "IPL.bin").c_str(), (d / "link.bin").c_str()));
  EXPECT_FALSE(gcIplCheck(d / "link.bin", &pal));      // the scan resolved links
}

// Brazil's MPAL IPL (CRC32 667D0B64) is an NTSC one to Dolphin (Boot.cpp): never in EUR/.
TEST(BiosCatalog, GameCubeIplsGoWhereDolphinTakesThem) {
  int gcipl = 0;
  bool mpal = false;
  for (const auto& f : files()) {
    if (strcmp(f.row, "gc")) continue;
    SCOPED_TRACE(f.desc);
    EXPECT_STREQ("IPL.bin", f.name);
    EXPECT_EQ(kGcIplSize, f.size);
    if (!strcmp(f.md5, "339848a0b7c2124cf155276c1e79cbd0")) {
      mpal = true;
      EXPECT_STREQ("Brazil (MPAL) v1.1", f.desc);
      ASSERT_EQ(2u, f.slots.size());
      EXPECT_STREQ("USA/IPL.bin", f.slots[0].path);
      EXPECT_STREQ("JAP/IPL.bin", f.slots[1].path);
    }
    if (f.match == MATCH_GCIPL) {
      gcipl++;
      ASSERT_EQ(3u, f.slots.size());
      for (const auto& s : f.slots) {
        EXPECT_EQ(SLOT_DOLPHIN_GC, s.kind);
        EXPECT_EQ(std::string(s.path) == "EUR/IPL.bin", (s.flags & SLOTF_PAL) != 0) << s.path;
        EXPECT_EQ(std::string(s.path) != "EUR/IPL.bin", (s.flags & SLOTF_NTSC) != 0) << s.path;
      }
    } else {
      EXPECT_EQ(MATCH_SHA1, f.match);
      EXPECT_EQ(0, gcipl) << "the content match comes after every hashed IPL";
    }
  }
  EXPECT_TRUE(mpal);
  EXPECT_EQ(1, gcipl);
}

TEST(BiosCatalog, XboxDashboardGoesToHakuXsCDrive) {
  int n = 0;
  for (const auto& f : files()) {
    if (f.match != MATCH_XBOXDASH) continue;
    n++;
    EXPECT_STREQ("xbox", f.row);
    ASSERT_EQ(1u, f.slots.size());
    EXPECT_EQ(SLOT_HAKUX_C, f.slots[0].kind);
    EXPECT_STREQ("com.rfandango.haku_x", slotPackage(SLOT_HAKUX_C));
    EXPECT_STREQ("", f.slots[0].path);
  }
  EXPECT_EQ(1, n);
}

TEST(BiosMatchers, ZipDashboard) {
  auto entries = [](std::vector<std::string> names) {
    std::vector<ZipEntry> out;
    for (auto& n : names) { ZipEntry e; e.name = n; out.push_back(e); }
    return out;
  };
  std::string prefix = "unset";
  EXPECT_TRUE(zipDashboard(entries({"xboxdash.xbe", "xboxdashdata.185ead00/default.xip", "xodash/xonlinedash.xbe"}), &prefix));
  EXPECT_EQ("", prefix);
  // The shallowest xboxdash.xbe wins; Windows' backslashes and any case are fine.
  EXPECT_TRUE(zipDashboard(entries({"5960/C/backup/xboxdash.xbe", "5960\\C\\XBOXDASH.XBE", "5960\\C\\XboxDashData.185ead00\\a.xip"}), &prefix));
  EXPECT_EQ("5960/C/", prefix);
  bool xbeOnly = true;
  EXPECT_TRUE(zipDashboard(entries({"xboxdash.xbe", "xboxdashdata.1/a.xip"}), &prefix, &xbeOnly));
  EXPECT_FALSE(xbeOnly);
  EXPECT_FALSE(zipDashboard(entries({"C/xboxdash.xbe", "C/xodash/xonlinedash.xbe"}), &prefix, &xbeOnly));   // no data folder
  EXPECT_TRUE(xbeOnly);   // said in the report, not dropped quietly
  EXPECT_FALSE(zipDashboard(entries({"C/xboxdash.xbe", "D/xboxdashdata.1/a.xip"}), &prefix, &xbeOnly));      // not beside it
  EXPECT_TRUE(xbeOnly);
  EXPECT_FALSE(zipDashboard(entries({"neo-epo1.zip", "sp-s2.sp1"}), &prefix, &xbeOnly));
  EXPECT_FALSE(xbeOnly);
  EXPECT_TRUE(isDashDataName("xboxdashdata.185ead00"));
  EXPECT_TRUE(isDashDataName("XBOXDASHDATA.1"));
  EXPECT_FALSE(isDashDataName("xboxdashdata"));
  EXPECT_FALSE(isDashDataName("xboxdashdata."));
  EXPECT_FALSE(isDashDataName("xboxdashdatax1"));
}

TEST(BiosMatchers, ZipMemberRead) {
  TempDir d("bios");
  std::vector<uint8_t> big(100000);
  for (size_t i = 0; i < big.size(); i++) big[i] = (uint8_t)(i * 7);
  nanotest::ZipMember stored{"a/stored.bin", bytes("plain"), 0};
  nanotest::ZipMember deflated{"a/deflated.bin", big, 8};
  nanotest::ZipMember badCrc{"a/bad.bin", bytes("lies"), 0, true, 0x12345678};
  ASSERT_TRUE(nanotest::writeFile(d / "t.zip", nanotest::makeZip({stored, deflated, badCrc})));
  std::vector<ZipEntry> dir;
  ASSERT_TRUE(zipDirectory(d / "t.zip", &dir));
  ASSERT_EQ(3u, dir.size());
  std::string out;
  EXPECT_TRUE(zipMemberRead(d / "t.zip", dir[0], &out));
  EXPECT_EQ("plain", out);
  EXPECT_TRUE(zipMemberRead(d / "t.zip", dir[1], &out));
  EXPECT_EQ(std::string(big.begin(), big.end()), out);
  EXPECT_FALSE(zipMemberRead(d / "t.zip", dir[2], &out));   // its contents are not what the directory says
  EXPECT_EQ("", out);
}

// YabaSanshiro 2 reads one Saturn BIOS from files/bios in its app folder: every Saturn file goes there as
// well as to RetroArch, and the three are told apart for its single setting (SLOTF_SELECT).
TEST(BiosCatalog, SaturnFilesAlsoGoToYabaSanshiro2) {
  EXPECT_STREQ(slotPackage(SLOT_YABA2), "org.devmiyax.yabasanshioro2");
  EXPECT_STREQ(slotAppName(SLOT_YABA2), "YabaSanshiro 2");
  int n = 0;
  for (const auto& f : files()) {
    if (strcmp(f.row, "saturn")) continue;
    SCOPED_TRACE(f.name);
    n++;
    bool ra = false, yaba = false;
    for (const auto& s : f.slots) {
      ra |= s.kind == SLOT_RA;
      if (s.kind != SLOT_YABA2) continue;
      yaba = true;
      EXPECT_STREQ(s.path, "");   // under its own name
      EXPECT_TRUE(s.flags & SLOTF_SELECT);
    }
    EXPECT_TRUE(ra);
    EXPECT_TRUE(yaba);
  }
  EXPECT_EQ(n, 3);
  for (const auto& r : rows())
    if (!strcmp(r.id, "saturn")) EXPECT_NE(nullptr, strstr(r.emulators, "YabaSanshiro 2"));
}

// Joey64 (CU-JOEY64-LINUX-6): the 64DD IPL also goes to its data folder's bios/ as IPL_JPN.n64, the name its
// own import gives it, only where a platform layout fixes that folder (SLOTF_LAYOUT_ONLY): Linux's definition.
TEST(BiosCatalog, The64ddIplAlsoGoesToJoey64WhereALayoutFixesItsFolder) {
  EXPECT_STREQ(slotPackage(SLOT_JOEY64), "com.joeysretro.joey64");
  EXPECT_STREQ(slotAppName(SLOT_JOEY64), "Joey64");
  EXPECT_STREQ(slotLayoutName(SLOT_JOEY64), "joey64");
  int n = 0;
  for (const auto& f : files()) {
    bool joey = false;
    for (const auto& s : f.slots) {
      if (s.kind != SLOT_JOEY64) continue;
      joey = true;
      EXPECT_STREQ(f.row, "64dd");
      EXPECT_STREQ(s.path, "IPL_JPN.n64");
      EXPECT_TRUE(s.flags & SLOTF_LAYOUT_ONLY);
    }
    if (joey) n++;
  }
  EXPECT_EQ(n, 1);
  for (const auto& r : rows())
    if (!strcmp(r.id, "64dd")) EXPECT_NE(nullptr, strstr(r.emulators, "Joey64"));
}

// The names a layout gives the slots are the definitions' bios slots (NanoEmuDefs and the schema's enum).
TEST(BiosCatalog, LayoutNamesAreTheDefinitionsSlots) {
  EXPECT_STREQ(slotLayoutName(SLOT_HAKUX), "hakux");
  EXPECT_STREQ(slotLayoutName(SLOT_HAKUX_C), "hakux_c");
  EXPECT_STREQ(slotLayoutName(SLOT_RA), "retroarch");
  EXPECT_STREQ(slotLayoutName(SLOT_RA_FOLDER), "retroarch");
  EXPECT_STREQ(slotLayoutName(SLOT_PPSSPP_FONT), "ppsspp_font");
  EXPECT_STREQ(slotLayoutName(SLOT_SCUMMVM), "scummvm");
  EXPECT_STREQ(slotLayoutName(SLOT_FLYCAST), "flycast");
  EXPECT_STREQ(slotLayoutName(SLOT_SEEDLESSDS), "seedlessds");
  EXPECT_STREQ(slotLayoutName(SLOT_YABA2), "yabasanshiro2");
  EXPECT_STREQ(slotLayoutName(SLOT_DOLPHIN_GC), "");
  // Only a slot a layout can name may be layout-only.
  for (const auto& f : files())
    for (const auto& s : f.slots)
      if (s.flags & SLOTF_LAYOUT_ONLY) EXPECT_STRNE(slotLayoutName(s.kind), "") << f.name;
}

// An entry whose hash an earlier one has is never matched: the installer keeps the first of each.
TEST(BiosCatalog, NoTwoFilesShareAHash) {
  std::set<std::string> seen;
  for (const auto& f : files())
    for (const char* h : {f.sha1, f.md5})
      if (*h) EXPECT_TRUE(seen.insert(h).second) << f.row << " " << f.name << " " << h;
}

// The installer (NanoBiosWorker.cpp) goes by these names and descriptions: another wording here would
// change what it does without a word.
TEST(BiosCatalog, WhatTheInstallerLooksForByNameIsThere) {
  int fonts = 0, system = 0, databases = 0, machines = 0, saturn = 0;
  for (const auto& f : files()) {
    SCOPED_TRACE(f.name);
    if (f.match == MATCH_PUP) {
      const bool font = !strcmp(f.desc, "Font package");
      (font ? fonts : system)++;
      EXPECT_STREQ(font ? "PSP2UPDAT.PUP" : "PSVUPDAT.PUP", f.name);
    }
    if (f.match == MATCH_FOLDERSET) {
      const bool db = strstr(f.name, "Databases") != nullptr;
      (db ? databases : machines)++;
      EXPECT_STREQ(db ? "Databases/msxromdb.xml" : "Machines/Shared Roms/MSX.rom", f.name);
    }
    // The Saturn's spare name is left out where one of these two is.
    if (!strcmp(f.name, "mpr-17933.bin") || !strcmp(f.name, "sega_101.bin")) saturn++;
    // Of several for an emulator's one BIOS setting, a known file's region is its description's first word.
    for (const auto& s : f.slots)
      if ((s.flags & SLOTF_SELECT) && f.match == MATCH_SHA1)
        EXPECT_TRUE(!strncmp(f.desc, "USA", 3) || !strncmp(f.desc, "Europe", 6) || !strncmp(f.desc, "Japan", 5)) << f.desc;
  }
  EXPECT_EQ(1, fonts);
  EXPECT_EQ(1, system);
  EXPECT_EQ(1, databases);
  EXPECT_EQ(1, machines);
  EXPECT_EQ(2, saturn);
}

TEST(BiosCatalog, AnEmptyFileMatchesNoName) {
  File f{};
  f.match = MATCH_NAME; f.name = "keys.txt";
  EXPECT_FALSE(nameMatches(f, "keys.txt", 0));
  EXPECT_TRUE(nameMatches(f, "keys.txt", 1));
}

// The bytes of an end record inside a zip's comment do not hide the zip's own directory.
TEST(BiosMatchers, ZipDirectoryPastARecordInTheComment) {
  TempDir d("bios");
  nanotest::ZipMember a; a.name = "a.bin"; a.data = bytes("hello");
  nanotest::ZipMember b; b.name = "b.bin"; b.data = bytes("world");
  std::vector<ZipEntry> dir;
  std::vector<uint8_t> fake(22, 0);
  nanotest::put32(fake, 0, 0x06054b50);
  for (const bool empty : {true, false}) {   // one of an empty zip; one whose directory is nowhere
    SCOPED_TRACE(empty);
    if (!empty) {
      nanotest::put16(fake, 10, 5);
      nanotest::put32(fake, 16, 0x7fffffff);
    }
    auto z = nanotest::makeZip({a, b});
    nanotest::put16(z, z.size() - 2, (uint16_t)fake.size());
    z.insert(z.end(), fake.begin(), fake.end());
    ASSERT_TRUE(nanotest::writeFile(d / "t.zip", z));
    ASSERT_TRUE(zipDirectory(d / "t.zip", &dir));
    ASSERT_EQ(2u, dir.size());
    EXPECT_EQ("a.bin", dir[0].name);
    EXPECT_EQ("b.bin", dir[1].name);
  }
}

// Only the last KiB is read at first: a longer comment, or bytes after the zip, are looked past.
TEST(BiosMatchers, ZipDirectoryBeforeALongComment) {
  TempDir d("bios");
  nanotest::ZipMember a; a.name = "a.bin"; a.data = bytes("hello");
  std::vector<ZipEntry> dir;
  for (const size_t n : {(size_t)1002, (size_t)1003, (size_t)65535}) {
    SCOPED_TRACE(n);
    auto z = nanotest::makeZip({a});
    nanotest::put16(z, z.size() - 2, (uint16_t)n);
    z.insert(z.end(), n, (uint8_t)'x');
    ASSERT_TRUE(nanotest::writeFile(d / "t.zip", z));
    EXPECT_TRUE(zipDirectory(d / "t.zip", &dir));
    EXPECT_EQ(1u, dir.size());
  }
  auto z = nanotest::makeZip({a});
  z.insert(z.end(), 3000, (uint8_t)0);   // padded, its record saying nothing of it
  ASSERT_TRUE(nanotest::writeFile(d / "padded.zip", z));
  EXPECT_TRUE(zipDirectory(d / "padded.zip", &dir));
  EXPECT_EQ(1u, dir.size());
}

// A set of the test's own: one ROM known by its hash, and any system ROM ("sp-*").
TEST(BiosMatchers, ZipMatchSetOnASetOfItsOwn) {
  TempDir d("bios");
  const std::vector<uint8_t> good = bytes("the right contents"), bad = bytes("not right contents");
  ASSERT_EQ(good.size(), bad.size());
  const std::string sha = sha1Hex(good.data(), good.size());
  const uint32_t size = (uint32_t)good.size(), crc = (uint32_t)crc32(0, good.data(), (uInt)good.size());
  ZipSet set;
  set.name = "own.zip";
  set.members.push_back({"a.rom", size, crc, sha.c_str()});
  set.need.push_back({"a.rom"});
  set.need.push_back({"sp-*"});
  const std::vector<ZipSet> sets(1, set);
  std::vector<std::string> found;
  auto matches = [&](const std::vector<nanotest::ZipMember>& members) {
    found.clear();
    std::vector<ZipEntry> dir;
    EXPECT_TRUE(nanotest::writeFile(d / "t.zip", nanotest::makeZip(members)));
    EXPECT_TRUE(zipDirectory(d / "t.zip", &dir));
    return zipMatchSet(d / "t.zip", dir, &found, sets) == &sets[0];
  };
  nanotest::ZipMember rom; rom.name = "a.rom"; rom.data = good; rom.method = 8;
  nanotest::ZipMember lie; lie.name = "a.rom"; lie.data = bad; lie.fakeCrc = true; lie.crc = crc;
  nanotest::ZipMember sp; sp.name = "sp-x.sp1"; sp.data.assign(131072, 7); sp.method = 8;
  EXPECT_TRUE(matches({rom, sp}));
  EXPECT_EQ(std::vector<std::string>(1, "a.rom"), found);
  EXPECT_TRUE(matches({lie, rom, sp}));    // the good one of two: the cores look it up by its CRC32
  EXPECT_FALSE(matches({lie, sp}));
  EXPECT_FALSE(matches({rom}));            // no system ROM
  nanotest::ZipMember folder = rom;        // in a folder, from Windows, in capitals
  folder.name = "Old\\A.ROM";
  EXPECT_TRUE(matches({folder, sp}));
  nanotest::ZipMember tiny = sp;           // a note or an empty file so named is no system ROM
  tiny.data = bytes("notes");
  EXPECT_FALSE(matches({rom, tiny}));
  nanotest::ZipMember damaged = sp;
  damaged.fakeCrc = true;
  damaged.crc = 1;
  EXPECT_FALSE(matches({rom, damaged}));
  EXPECT_TRUE(matches({rom, damaged, tiny, sp}));
}

// A Vita package whose table names a part past the end of the file is a download that broke off.
TEST(BiosMatchers, IsVitaPupSaysWhenItIsCutShort) {
  TempDir d("bios");
  std::vector<uint8_t> h(0x200, 0);
  memcpy(h.data(), "SCEUF", 5);
  nanotest::put32(h, 0x18, 2);                                          // two parts
  nanotest::put32(h, 0x88, 0xc0); nanotest::put32(h, 0x90, 0x40);       // 0xc0 to 0x100
  nanotest::put32(h, 0xa8, 0x100); nanotest::put32(h, 0xb0, 0x100);     // to 0x200, the file's end
  auto cut = [&](const std::vector<uint8_t>& data) {
    bool c = true;
    EXPECT_TRUE(nanotest::writeFile(d / "x.pup", data));
    EXPECT_TRUE(isVitaPup(d / "x.pup", nullptr, &c));
    return c;
  };
  EXPECT_FALSE(cut(h));
  EXPECT_TRUE(cut(std::vector<uint8_t>(h.begin(), h.end() - 1)));
  EXPECT_TRUE(cut(std::vector<uint8_t>(h.begin(), h.begin() + 0xa0)));  // within the table
  auto big = h;
  nanotest::put32(big, 0xb4, 0xffffffff);                               // a length of nearly 2^64
  EXPECT_TRUE(cut(big));
  auto odd = h;                                                         // no table as known: nothing is said
  nanotest::put32(odd, 0x18, 0x10000);
  EXPECT_FALSE(cut(odd));
  nanotest::put32(odd, 0x18, 0);
  EXPECT_FALSE(cut(odd));
}

// An xboxdash.xbe alone (a replacement kept beside a copy of the console's C: drive) does not hide the whole
// dashboard in another folder of the zip; unpacked, the same files are installed too.
TEST(BiosMatchers, ZipDashboardWhoseFirstXbeStandsAlone) {
  auto entries = [](std::vector<std::string> names) {
    std::vector<ZipEntry> out;
    for (auto& n : names) { ZipEntry e; e.name = n; out.push_back(e); }
    return out;
  };
  std::string prefix = "unset";
  bool xbeOnly = true;
  EXPECT_TRUE(zipDashboard(entries({"xboxdash.xbe", "readme.txt", "Backup/C/xboxdash.xbe",
                                    "Backup/C/xboxdashdata.185ead00/default.xip"}), &prefix, &xbeOnly));
  EXPECT_EQ("Backup/C/", prefix);
  EXPECT_FALSE(xbeOnly);
  // Two folders equally deep, the first with no data.
  EXPECT_TRUE(zipDashboard(entries({"new/xboxdash.xbe", "old/xboxdash.xbe", "old/xboxdashdata.185ead00/a.xip"}), &prefix));
  EXPECT_EQ("old/", prefix);
  // Of two whole ones the shallower, wherever it stands in the zip.
  EXPECT_TRUE(zipDashboard(entries({"a/b/xboxdash.xbe", "a/b/xboxdashdata.1/a.xip", "c/xboxdash.xbe",
                                    "c/xboxdashdata.2/a.xip"}), &prefix));
  EXPECT_EQ("c/", prefix);
  // Folders are counted, not letters: an older copy two folders down has the shorter path here.
  EXPECT_TRUE(zipDashboard(entries({"C/old/xboxdash.xbe", "C/old/xboxdashdata.1/a.xip", "C drive/xboxdash.xbe",
                                    "C drive/xboxdashdata.185ead00/a.xip"}), &prefix));
  EXPECT_EQ("C drive/", prefix);
  // Equally deep, the shorter name: a PC's copy of the folder stands before it in the zip.
  EXPECT_TRUE(zipDashboard(entries({"C - Copy/xboxdash.xbe", "C - Copy/xboxdashdata.1/a.xip", "C/xboxdash.xbe",
                                    "C/xboxdashdata.1/a.xip"}), &prefix));
  EXPECT_EQ("C/", prefix);
}

// A dump that broke off and was padded to 2 MiB can still hold the first of the two fonts.
TEST(BiosMatchers, GcIplCheckWantsBothFonts) {
  TempDir d("bios");
  bool pal = false;
  for (const uint8_t pad : {(uint8_t)0x00, (uint8_t)0xff}) {
    SCOPED_TRACE((int)pad);
    auto rom = makeIpl(kIplNtsc);
    std::fill(rom.begin() + 0x1c0000, rom.end(), pad);   // past the Shift JIS font, before the Windows-1252 one
    ASSERT_TRUE(nanotest::writeFile(d / "cut.bin", rom));
    EXPECT_FALSE(gcIplCheck(d / "cut.bin", &pal));
  }
}
