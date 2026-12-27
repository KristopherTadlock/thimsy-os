#include <gtest/gtest.h>

#include <dirent.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include "NanoNdsBanner.h"
#include "nano_test_fs.h"
#include "nano_test_zip.h"

using nanotest::TempDir;
using nanotest::ZipMember;

namespace {

uint16_t crc16(const uint8_t* p, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int b = 0; b < 8; b++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0xA001) : (uint16_t)(c >> 1);
  }
  return c;
}
void w16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void w32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

// A DS ROM with valid header and banner checksums. titles[l] for language l (0 Japanese,
// 1 English, ...); nullptr leaves that language empty.
std::vector<uint8_t> makeRom(uint32_t bannerOff, const char16_t* en, size_t romSize = 0x8000,
                             const char16_t* ja = u"Other", uint16_t version = 1) {
  std::vector<uint8_t> r(romSize, 0);
  uint8_t* h = r.data();
  memcpy(h, "TESTGAME", 8);
  w32(h + 0x68, bannerOff);
  w16(h + 0x15C, 0xCF56);
  w16(h + 0x15E, crc16(h, 0x15E));
  if ((uint64_t)bannerOff + 0x840 <= romSize) {
    uint8_t* b = h + bannerOff;
    w16(b, version);
    for (int i = 0; i < 512; i++) b[0x20 + i] = (uint8_t)(i * 7);
    for (int i = 0; i < 16; i++) w16(b + 0x220 + i * 2, (uint16_t)(i * 0x0421));
    for (int l = 0; l < 6; l++) {
      const char16_t* t = l == 1 ? en : l == 0 ? ja : u"Other";
      for (int i = 0; t && t[i] && i < 127; i++) w16(b + 0x240 + l * 0x100 + i * 2, t[i]);
    }
    w16(b + 2, crc16(b + 0x20, 0x820));
  }
  return r;
}

std::vector<uint8_t> zipOf(const std::vector<uint8_t>& rom, int method, const char* name = "game.nds") {
  ZipMember m;
  m.name = name; m.data = rom; m.method = method;
  return nanotest::makeZip({m});
}

class NdsBanner : public ::testing::Test {
protected:
  TempDir dir{"nds"};
  int n = 0;
  NdsBannerInfo info;
  std::string put(const std::vector<uint8_t>& d, const char* suffix) {
    const std::string p = dir / ("f" + std::to_string(n++) + suffix);
    EXPECT_TRUE(nanotest::writeFile(p, d));
    return p;
  }
  bool read(const std::vector<uint8_t>& d, const char* suffix) { return ndsReadBanner(put(d, suffix), info); }
};

const std::vector<uint8_t> kRom = makeRom(0x1000, u"Mario Kart DS\nNintendo");

}  // namespace

TEST_F(NdsBanner, RawRom) {
  ASSERT_TRUE(read(kRom, ".nds"));
  EXPECT_EQ(info.title, "Mario Kart DS");
  ASSERT_EQ(info.rgba.size(), 32u * 32 * 4);
  EXPECT_EQ(info.rgba[3], 0);                    // palette index 0 is transparent
  const uint8_t* px = &info.rgba[2 * 4];         // tile 0 byte 1 = 7: palette entry 7 = grey 7/31
  EXPECT_EQ(px[0], 7 * 255 / 31); EXPECT_EQ(px[1], px[0]); EXPECT_EQ(px[2], px[0]); EXPECT_EQ(px[3], 255);
  EXPECT_TRUE(read(kRom, ".NDS"));               // extension in any case
}

TEST_F(NdsBanner, StoredAndDeflatedZip) {
  ASSERT_TRUE(read(zipOf(kRom, 0), ".zip"));
  EXPECT_EQ(info.title, "Mario Kart DS");
  ASSERT_TRUE(read(zipOf(kRom, 8), ".ZIP"));
  EXPECT_EQ(info.title, "Mario Kart DS");
  EXPECT_EQ(info.rgba.size(), 32u * 32 * 4);
}

TEST_F(NdsBanner, ZipUsesFirstNdsEntry) {
  ZipMember readme; readme.name = "readme.txt"; readme.data = {'h', 'i'};
  ZipMember rom; rom.name = "dir/Game.NDS"; rom.data = kRom; rom.method = 8;
  ASSERT_TRUE(read(nanotest::makeZip({readme, rom}), ".zip"));
  EXPECT_EQ(info.title, "Mario Kart DS");
  EXPECT_FALSE(read(nanotest::makeZip({readme}), ".zip"));
}

TEST_F(NdsBanner, TitleLines) {
  ASSERT_TRUE(read(makeRom(0x1000, u"Zelda\nPhantom Hourglass\nNintendo"), ".nds"));
  EXPECT_EQ(info.title, "Zelda Phantom Hourglass");   // publisher line dropped
  ASSERT_TRUE(read(makeRom(0x1000, u"  Tetris DS  "), ".nds"));
  EXPECT_EQ(info.title, "Tetris DS");                 // a single line is kept, trimmed
  ASSERT_TRUE(read(makeRom(0x1000, nullptr, 0x8000, u"Nihon\nPub"), ".nds"));
  EXPECT_EQ(info.title, "Nihon");                     // no English: the next language
}

TEST_F(NdsBanner, SurrogatesInTitle) {
  ASSERT_TRUE(read(makeRom(0x1000, u"A\U0001F600B\xD800"), ".nds"));
  EXPECT_EQ(info.title, "A\xF0\x9F\x98\x80" "B");     // the pair decoded, the lone half dropped
}

// A long Japanese title is cut at 120 bytes, never inside a character.
TEST_F(NdsBanner, LongTitleCutBetweenCharacters) {
  std::u16string t = u"a";
  t.append(60, u'\u3042');   // three bytes each
  ASSERT_TRUE(read(makeRom(0x1000, t.c_str()), ".nds"));
  std::string want = "a";
  for (int i = 0; i < 39; i++) want += "\xE3\x81\x82";
  EXPECT_EQ(info.title, want);
}

TEST_F(NdsBanner, RejectsBadChecksumsAndOffsets) {
  auto bad = kRom; bad[0] ^= 1;
  EXPECT_FALSE(read(bad, ".nds"));
  EXPECT_TRUE(info.rgba.empty());
  bad = kRom; bad[0x15C] ^= 1;                                          // logo checksum
  EXPECT_FALSE(read(bad, ".nds"));
  bad = kRom; bad[0x1000 + 0x30] ^= 1;                                  // banner CRC
  EXPECT_FALSE(read(bad, ".nds"));
  EXPECT_FALSE(read(makeRom(0x1000, u"x", 0x8000, u"y", 0), ".nds"));   // banner version 0
  EXPECT_FALSE(read(makeRom(0x100, u"x"), ".nds"));                     // inside the header
  EXPECT_FALSE(read(makeRom(0x7FFF, u"x"), ".nds"));                    // runs off the end
  EXPECT_FALSE(read(makeRom(0xFFFFFFFFu, u"x"), ".nds"));
}

TEST_F(NdsBanner, RejectsOtherFiles) {
  EXPECT_FALSE(read(std::vector<uint8_t>(10, 0), ".nds"));
  EXPECT_FALSE(read(kRom, ".gba"));
  EXPECT_FALSE(ndsReadBanner(dir / "missing.nds", info));
  const std::string sub = dir / "sub.nds";
  ASSERT_EQ(mkdir(sub.c_str(), 0700), 0);
  EXPECT_FALSE(ndsReadBanner(sub, info));
}

TEST_F(NdsBanner, RejectsUnsupportedZips) {
  auto z = zipOf(kRom, 8);
  auto m = z;   // method 12 (bzip2) in the central directory
  const size_t cd = z.size() - 22 - (46 + 8);
  m[cd + 10] = 12;
  EXPECT_FALSE(read(m, ".zip"));
  auto z64 = z;   // zip64 marker sizes
  nanotest::put32(z64, cd + 20, 0xFFFFFFFFu);
  EXPECT_FALSE(read(z64, ".zip"));
  auto noLocal = z;   // the local header the directory points at is missing
  nanotest::put32(noLocal, 0, 0);
  EXPECT_FALSE(read(noLocal, ".zip"));
}

TEST_F(NdsBanner, RawTruncationsRejected) {
  for (size_t cut : {(size_t)0x1FF, (size_t)0x200, (size_t)0x1000, (size_t)0x1000 + 0x83F}) {
    std::vector<uint8_t> t(kRom.begin(), kRom.begin() + cut);
    EXPECT_FALSE(read(t, ".nds")) << cut;
  }
}

TEST_F(NdsBanner, ZipPrefixesRejected) {
  const auto z = zipOf(kRom, 8);
  for (size_t cut = 0; cut < z.size(); cut += 97) {
    std::vector<uint8_t> t(z.begin(), z.begin() + cut);
    EXPECT_FALSE(read(t, ".zip")) << cut;
  }
}

// A deflated entry is inflated only up to 24 MB: a banner beyond that is not worth the time.
TEST_F(NdsBanner, DeflateCap) {
  const auto deep = makeRom(25u << 20, u"Deep", (25u << 20) + 0x1000);
  EXPECT_FALSE(read(zipOf(deep, 8), ".zip"));
  ASSERT_TRUE(read(zipOf(deep, 0), ".zip"));          // stored: read in place, no cap
  EXPECT_EQ(info.title, "Deep");
  const auto under = makeRom(23u << 20, u"Under", (23u << 20) + 0x1000);
  ASSERT_TRUE(read(zipOf(under, 8), ".zip"));
  EXPECT_EQ(info.title, "Under");
}

TEST_F(NdsBanner, ByteFlipsNeverCrash) {
  const auto z = zipOf(kRom, 8);
  unsigned seed = 1;
  for (int i = 0; i < 300; i++) {
    auto t = z;
    for (int k = 0; k < 4; k++) {
      seed = seed * 1103515245 + 12345;
      t[(seed >> 8) % t.size()] ^= (uint8_t)(seed >> 3);
    }
    if (read(t, ".zip")) EXPECT_EQ(info.rgba.size(), 32u * 32 * 4);
  }
}

// A file that cannot be read says nothing about the game; one that ends early or is damaged does.
TEST_F(NdsBanner, UnreadIsNoVerdict) {
  bool unread = false;
  EXPECT_FALSE(ndsReadBanner(dir / "missing.nds", info, &unread));
  EXPECT_TRUE(unread);
  const std::vector<uint8_t> cut(kRom.begin(), kRom.begin() + 0x1000);
  EXPECT_FALSE(ndsReadBanner(put(cut, ".nds"), info, &unread));
  EXPECT_FALSE(unread);
  auto z = zipOf(kRom, 0);   // the directory says more bytes than the file has
  nanotest::put32(z, z.size() - 22 - (46 + 8) + 24, 0x7FFFFFFF);
  auto far = kRom;
  w32(far.data() + 0x68, 0x100000);
  w16(far.data() + 0x15E, crc16(far.data(), 0x15E));
  std::copy(far.begin(), far.end(), z.begin() + 30 + 8);
  EXPECT_FALSE(ndsReadBanner(put(z, ".zip"), info, &unread));
  EXPECT_FALSE(unread);
  EXPECT_TRUE(ndsReadBanner(put(kRom, ".nds"), info, &unread));
  EXPECT_FALSE(unread);
}

namespace {

// ndsBannerLoad with its record folder, which does not exist at first.
class NdsRecords : public ::testing::Test {
protected:
  TempDir dir{"ndsrec"};
  const std::string recs = dir / "cache/banners";
  const std::string rom = dir / "game.nds";

  void put(const std::vector<uint8_t>& d, time_t mtime) {
    ASSERT_TRUE(nanotest::writeFile(rom, d));
    const struct timespec at[2] = {{mtime, 0}, {mtime, 0}};
    ASSERT_EQ(utimensat(AT_FDCWD, rom.c_str(), at, 0), 0);
  }
  NdsBannerLoaded load(bool known = false, uint64_t ident = 0, bool wantIcon = false) {
    NdsBannerJob job;
    job.rom = rom; job.known = known; job.ident = ident; job.wantIcon = wantIcon;
    return ndsBannerLoad(recs, job);
  }
  std::vector<std::string> files() const {
    std::vector<std::string> out;
    if (DIR* d = opendir(recs.c_str())) {
      while (struct dirent* e = readdir(d))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) out.push_back(e->d_name);
      closedir(d);
    }
    return out;
  }
};

const std::vector<uint8_t> kJunk(kRom.size(), 0x55);

}  // namespace

TEST_F(NdsRecords, ParsedOnce) {
  put(kRom, 1000);
  NdsBannerLoaded got = load();
  ASSERT_EQ(got.from, NdsBannerLoaded::File);
  EXPECT_EQ(got.info.title, "Mario Kart DS");
  ASSERT_EQ(got.info.rgba.size(), 32u * 32 * 4);
  const std::vector<uint8_t> icon = got.info.rgba;
  EXPECT_EQ(files().size(), 2u);        // the file's record and the path's, no temporary left
  put(kJunk, 1000);                     // same size and time: not opened again
  got = load();
  EXPECT_EQ(got.info.title, "Mario Kart DS");
  EXPECT_EQ(got.info.rgba, icon);
}

TEST_F(NdsRecords, RejectedGameIsRemembered) {
  put(kJunk, 1000);
  NdsBannerLoaded got = load();
  EXPECT_EQ(got.from, NdsBannerLoaded::File);
  EXPECT_TRUE(got.info.rgba.empty());
  put(kRom, 1000);
  EXPECT_TRUE(load().info.rgba.empty());   // from the record
  put(kRom, 1002);                         // another file now
  EXPECT_EQ(load().info.title, "Mario Kart DS");
}

TEST_F(NdsRecords, StorageAwayUsesThePathsRecord) {
  EXPECT_EQ(load().from, NdsBannerLoaded::Unread);   // never seen: ask again soon
  EXPECT_EQ(load().retryMs, 5000);
  EXPECT_TRUE(files().empty());
  put(kRom, 1000);
  const uint64_t ident = load().ident;
  EXPECT_NE(ident, 0u);
  ASSERT_EQ(unlink(rom.c_str()), 0);
  const NdsBannerLoaded got = load();
  EXPECT_EQ(got.from, NdsBannerLoaded::Copy);
  EXPECT_EQ(got.info.title, "Mario Kart DS");
  EXPECT_EQ(got.info.rgba.size(), 32u * 32 * 4);
  EXPECT_EQ(load(true, ident).from, NdsBannerLoaded::Same);
  EXPECT_EQ(load(true, ident, true).from, NdsBannerLoaded::Copy);   // its icon is on the screen
}

// Replaced with the same title but another icon while Nano was off: the path's record follows.
TEST_F(NdsRecords, ReplacedGameIsReadAgain) {
  put(kRom, 1000);
  const NdsBannerLoaded first = load();
  EXPECT_EQ(load(true, first.ident).from, NdsBannerLoaded::Same);
  auto other = kRom;
  other[0x1000 + 0x20] ^= 0x11;
  w16(&other[0x1000 + 2], crc16(&other[0x1000 + 0x20], 0x820));
  put(other, 1002);
  const NdsBannerLoaded second = load(true, first.ident);
  EXPECT_EQ(second.from, NdsBannerLoaded::File);
  EXPECT_EQ(second.info.title, first.info.title);
  EXPECT_NE(second.info.rgba, first.info.rgba);
  ASSERT_EQ(unlink(rom.c_str()), 0);
  EXPECT_EQ(load().info.rgba, second.info.rgba);
}

// A card with a read error, or pulled out between the look and the read: not recorded as a bad game.
TEST_F(NdsRecords, UnreadableFileIsTriedAgain) {
  if (geteuid() == 0) GTEST_SKIP() << "root reads every file";
  put(kRom, 1000);
  ASSERT_EQ(chmod(rom.c_str(), 0), 0);
  const NdsBannerLoaded got = load();
  EXPECT_EQ(got.from, NdsBannerLoaded::Unread);
  EXPECT_EQ(got.retryMs, 60000);
  EXPECT_TRUE(files().empty());
  ASSERT_EQ(chmod(rom.c_str(), 0600), 0);
  EXPECT_EQ(load().info.title, "Mario Kart DS");
}

TEST_F(NdsRecords, CutRecordIsNone) {
  put(kRom, 1000);
  load();
  for (const std::string& f : files()) ASSERT_EQ(truncate((recs + "/" + f).c_str(), 100), 0);
  const NdsBannerLoaded got = load();
  EXPECT_EQ(got.from, NdsBannerLoaded::File);
  EXPECT_EQ(got.info.title, "Mario Kart DS");
  EXPECT_EQ(got.info.rgba.size(), 32u * 32 * 4);
}

namespace {

using Icon = NdsBannerBook::Icon;

NdsBannerLoaded fileOf(const std::string& title, uint8_t shade, uint64_t ident = 1) {
  NdsBannerLoaded l;
  l.from = NdsBannerLoaded::File;
  l.info.title = title;
  l.info.rgba.assign(32 * 32 * 4, shade);
  l.ident = ident;
  return l;
}

struct Book : NdsBannerBook {
  std::vector<uint8_t> px;
  bool asked = false;
  Icon draw(const std::string& rom, int64_t now = 0) { px.clear(); return icon(rom, now, &px, &asked); }
  NdsBannerJob take() { NdsBannerJob j; EXPECT_TRUE(next(&j)); return j; }
};

}  // namespace

// The player scrolls past more games than there is room for: an icon that made room comes back.
TEST(NdsBannerBook, DroppedIconIsReadAgain) {
  Book b;
  ASSERT_TRUE(b.look("a", 0));
  EXPECT_FALSE(b.take().wantIcon);
  b.land("a", fileOf("A", 7), 0);
  ASSERT_EQ(b.draw("a"), Icon::Pixels);
  EXPECT_EQ(b.px.size(), 32u * 32 * 4);
  EXPECT_EQ(b.iconsHeld(), 0u);
  // Its texture is gone, and it is drawn again.
  EXPECT_EQ(b.draw("a"), Icon::Later);
  EXPECT_TRUE(b.asked);
  EXPECT_EQ(b.draw("a"), Icon::Later);
  EXPECT_FALSE(b.asked);               // asked for once
  const NdsBannerJob j = b.take();
  EXPECT_TRUE(j.known && j.wantIcon);
  const auto news = b.land("a", fileOf("A", 7), 0);
  EXPECT_TRUE(news.repaint);
  EXPECT_FALSE(news.names || news.stale);
  EXPECT_EQ(b.draw("a"), Icon::Pixels);
}

TEST(NdsBannerBook, HoldsOnlySoManyIcons) {
  Book b;
  const size_t n = NdsBannerBook::kIconsHeld + 1;   // the 513th
  for (size_t i = 0; i < n; i++) {
    const std::string rom = std::to_string(i);
    b.look(rom, 0);
    b.take();
    b.land(rom, fileOf("T" + rom, 7), 0);
  }
  EXPECT_EQ(b.iconsHeld(), NdsBannerBook::kIconsHeld);
  const std::string last = std::to_string(n - 1);
  EXPECT_EQ(b.title(last), "T" + last);
  EXPECT_EQ(b.draw("0"), Icon::Pixels);
  EXPECT_EQ(b.draw(last), Icon::Later);
  EXPECT_TRUE(b.take().wantIcon);
  b.land(last, fileOf("T" + last, 7), 0);
  EXPECT_EQ(b.draw(last), Icon::Pixels);
}

TEST(NdsBannerBook, GameWithoutABannerIsNotAskedForAgain) {
  Book b;
  b.look("bad", 0);
  b.take();
  NdsBannerLoaded none = fileOf("", 0);
  none.info.rgba.clear();
  EXPECT_FALSE(b.land("bad", none, 0).any());
  EXPECT_EQ(b.draw("bad"), Icon::None);
  EXPECT_FALSE(b.queued());
}

// The library is looked at again every 30 s: nothing is re-sorted or repainted for it.
TEST(NdsBannerBook, UnchangedGamesAreNoNews) {
  Book b;
  b.look("a", 0);
  EXPECT_FALSE(b.look("a", 0));         // in the queue once
  b.take();
  EXPECT_TRUE(b.land("a", fileOf("A", 7), 0).names);
  ASSERT_TRUE(b.look("a", 0));
  const NdsBannerJob j = b.take();
  EXPECT_TRUE(j.known);
  EXPECT_EQ(j.ident, 1u);
  EXPECT_FALSE(j.wantIcon);
  EXPECT_FALSE(b.land("a", NdsBannerLoaded{}, 0).any());
  EXPECT_EQ(b.title("a"), "A");
}

// Shown from the path's record while the card was away, and the card has another game there: its
// title and its icon both show, also when only one of them differs.
TEST(NdsBannerBook, StorageBackWithAnotherGame) {
  Book b;
  b.look("a", 0);
  b.take();
  NdsBannerLoaded copy = fileOf("A", 7, 0);
  copy.from = NdsBannerLoaded::Copy;
  b.land("a", copy, 0);
  ASSERT_EQ(b.draw("a"), Icon::Pixels);
  b.look("a", 0);
  EXPECT_EQ(b.take().ident, 0u);
  auto news = b.land("a", fileOf("A", 9), 0);
  EXPECT_TRUE(news.stale);
  EXPECT_FALSE(news.names);
  EXPECT_EQ(b.takeStale(), std::vector<std::string>{"a"});
  EXPECT_TRUE(b.takeStale().empty());
  ASSERT_EQ(b.draw("a"), Icon::Pixels);
  EXPECT_EQ(b.px[0], 9);
  b.look("a", 0);
  b.take();
  news = b.land("a", fileOf("B", 9, 2), 0);
  EXPECT_TRUE(news.names);
  EXPECT_FALSE(news.stale);
  EXPECT_EQ(b.title("a"), "B");
}

TEST(NdsBannerBook, UnreadGameWaitsBeforeTheNextTry) {
  Book b;
  EXPECT_EQ(b.draw("a", 100), Icon::Later);
  b.take();
  NdsBannerLoaded unread;
  unread.from = NdsBannerLoaded::Unread;
  unread.retryMs = 5000;
  EXPECT_FALSE(b.land("a", unread, 100).any());
  EXPECT_FALSE(b.look("a", 5099));
  EXPECT_EQ(b.draw("a", 5099), Icon::Later);
  EXPECT_FALSE(b.asked);
  EXPECT_EQ(b.draw("a", 5100), Icon::Later);
  EXPECT_TRUE(b.asked);
}

// Drawn while the worker was only looking whether the file is the same: the icon is still brought.
TEST(NdsBannerBook, DrawnDuringALook) {
  Book b;
  b.look("a", 0);
  b.take();
  b.land("a", fileOf("A", 7), 0);
  b.draw("a");
  b.look("a", 0);
  EXPECT_FALSE(b.take().wantIcon);
  EXPECT_EQ(b.draw("a"), Icon::Later);
  b.land("a", NdsBannerLoaded{}, 0);
  EXPECT_TRUE(b.take().wantIcon);
}

// A scan has queued the whole library, and the player looks at a game at its end.
TEST(NdsBannerBook, DrawnGameGoesBeforeTheQueue) {
  Book b;
  for (const char* rom : {"a", "b", "c", "d"}) b.look(rom, 0);
  EXPECT_EQ(b.draw("c"), Icon::Later);
  EXPECT_FALSE(b.asked);               // it was in the queue already
  EXPECT_EQ(b.draw("d"), Icon::Later);
  EXPECT_EQ(b.draw("c"), Icon::Later);   // moved once, not at every frame
  for (const char* rom : {"d", "c", "a", "b"}) EXPECT_EQ(b.take().rom, rom);
  EXPECT_FALSE(b.queued());            // each of them once
}

// The same for one that could not be read, was drawn before its next try and is then queued by a scan.
TEST(NdsBannerBook, DrawnUnreadGameGoesBeforeTheQueue) {
  Book b;
  b.look("b", 0);
  b.take();
  NdsBannerLoaded unread;
  unread.from = NdsBannerLoaded::Unread;
  unread.retryMs = 5000;
  b.land("b", unread, 0);
  EXPECT_EQ(b.draw("b", 100), Icon::Later);
  EXPECT_FALSE(b.queued());
  b.look("a", 5000);
  ASSERT_TRUE(b.look("b", 5000));
  EXPECT_EQ(b.take().rom, "b");
  EXPECT_EQ(b.take().rom, "a");
}

TEST(NdsBannerBook, LeastUsedMakesRoom) {
  struct Tex { uint64_t used; };
  std::unordered_map<std::string, Tex> m{{"a", {5}}, {"b", {2}}, {"c", {9}}};
  EXPECT_EQ(ndsLeastUsed(m)->first, "b");
}
