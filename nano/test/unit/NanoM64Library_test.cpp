// M64Plus FZ's game library written by Nano (NanoM64Library, romseed53-3 option (b)): the ROM header and MD5
// as the app computes them in each byte order, zipped ROMs, Nano's cache, romInfoCache.cfg as the app reads
// it (fixtures from the owner's own file, build 52), the merge rules and the whole run on a scratch folder.

#include <gtest/gtest.h>

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoM64Library.h"
#include "nano_test_fs.h"
#include "nano_test_zip.h"

using namespace android;
using namespace android::nanom64;
using android::nanoromseed::Folder;
using android::nanoromseed::Outcome;

namespace {

// The owner's files/romInfoCache.cfg (M64Plus FZ 3.0.335 on the Cube, pulled 2026-12-16): two homebrew
// games its own scan found in primary:ROMs/n64, both played. No headerName or zipPathUri: written by an
// older version.
const char kOwnerCfg[] =
    "[03AF8F67EE32C964EEEAFE75647A85D2]\n"
    "goodName=Telocation Gemini\n"
    "baseName=Telocation Gemini\n"
    "romPathUri=content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fn64/document/primary%3AROMs%2Fn64%2FTelocation%20Gemini.n64\n"
    "artPath=/data/user/0/org.mupen64plusae.v3.fzurita/files/CoverArt/dummy\n"
    "crc=E4928616 B520CB65\n"
    "countryCode=0\n"
    "lastPlayed=1733585389\n"
    "[EB0B4D1541E40103C48C05F7BAA78C41]\n"
    "goodName=The Swoop 64\n"
    "baseName=The Swoop 64\n"
    "romPathUri=content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fn64/document/primary%3AROMs%2Fn64%2FThe%20Swoop%2064.n64\n"
    "artPath=/data/user/0/org.mupen64plusae.v3.fzurita/files/CoverArt/dummy\n"
    "crc=83455ED5 961B8D79\n"
    "countryCode=0\n"
    "lastPlayed=1733585333\n";

// A cartridge in big-endian (.z64) order: the header the app checks, a name, a country, and filler.
std::string z64Rom(const std::string& name, uint8_t country, size_t size, uint32_t crc1 = 0x12345678,
                   uint32_t crc2 = 0x9ABCDEF0) {
    std::string r(size, '\0');
    const uint8_t head[4] = {0x80, 0x37, 0x12, 0x40};
    memcpy(&r[0], head, 4);
    for (int i = 0; i < 4; i++) {
        r[0x10 + i] = (char)(crc1 >> (24 - 8 * i));
        r[0x14 + i] = (char)(crc2 >> (24 - 8 * i));
    }
    for (size_t i = 0; i < 20; i++) r[0x20 + i] = i < name.size() ? name[i] : ' ';
    r[0x3E] = (char)country;
    for (size_t i = 0x1000; i < size; i++) r[i] = (char)((i * 2654435761u) >> 13);
    return r;
}
std::string toV64(std::string r) {
    for (size_t i = 0; i + 1 < r.size(); i += 2) std::swap(r[i], r[i + 1]);
    return r;
}
std::string toN64(std::string r) {
    for (size_t i = 0; i + 3 < r.size(); i += 4) { std::swap(r[i], r[i + 3]); std::swap(r[i + 1], r[i + 2]); }
    return r;
}
std::string upper(std::string s) {
    for (auto& c : s) c = (char)toupper((unsigned char)c);
    return s;
}
std::string md5Of(const std::string& z64) { return upper(RomMd5::plain(z64)); }

bool put(const std::string& path, const std::string& bytes) { return nanotest::writeFile(path, bytes.data(), bytes.size()); }
std::string get(const std::string& path) {
    std::string s;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return s;
    char b[65536];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) s.append(b, n);
    fclose(f);
    return s;
}
std::string zipOf(const std::vector<nanotest::ZipMember>& m) {
    const std::vector<uint8_t> z = nanotest::makeZip(m);
    return std::string(z.begin(), z.end());
}
nanotest::ZipMember member(const std::string& name, const std::string& data, int method) {
    nanotest::ZipMember m;
    m.name = name;
    m.data.assign(data.begin(), data.end());
    m.method = method;
    return m;
}
Scan scanOf(const std::string& path) {
    Scan s;
    EXPECT_TRUE(scanFile(path, nullptr, &s)) << path;
    return s;
}

}  // namespace

// ---- the header and the MD5 ----

TEST(M64Header, TheSameGameInEveryByteOrder) {
    const std::string z = z64Rom("SUPER MARIO 64", 0x45, 3 * (1u << 20) + 4096);
    for (const std::string& bytes : {z, toV64(z), toN64(z)}) {
        const Header h = parseHeader((const uint8_t*)bytes.data(), bytes.size());
        EXPECT_TRUE(h.valid);
        EXPECT_FALSE(h.ndd);
        EXPECT_EQ("12345678 9ABCDEF0", h.crc);
        EXPECT_EQ("SUPER MARIO 64", h.name);   // the spaces after it trimmed
        EXPECT_EQ(69, h.country);              // 'E' USA, Byte.toString
        // The MD5 the app keys the game by: of the .z64 bytes whatever the file's order, upper-case.
        RomMd5 m;
        m.update((const uint8_t*)bytes.data(), bytes.size());
        EXPECT_EQ(md5Of(z), m.finish());
    }
    // Fed in any pieces: the same.
    RomMd5 m;
    const std::string v = toV64(z);
    for (size_t at = 0; at < v.size(); at += 777777) m.update((const uint8_t*)v.data() + at, std::min<size_t>(777777, v.size() - at));
    EXPECT_EQ(md5Of(z), m.finish());
    EXPECT_EQ("d41d8cd98f00b204e9800998ecf8427e", RomMd5::plain(""));
    EXPECT_EQ("900150983cd24fb0d6963f7d28e17f72", RomMd5::plain("abc"));
}

// MD5s worked out apart from RomMd5: FileUtil.computeMd5's loop (1 MiB reads into one reused array, swapped
// in place) re-done in Python with hashlib (scratchpad m64fx/md5ref.py, review53 m64seed53). A .v64 of odd
// length and an .n64 not a whole number of words: the app's swap takes a byte left in its array from the
// read before (or a 0 on the first), so the MD5 is not the .z64's.
TEST(M64Header, Md5sAnIndependentReferenceWorkedOut) {
    auto fileMd5 = [](const std::string& bytes) {
        nanotest::TempDir t("m64md5");
        const std::string p = t / "rom";
        EXPECT_TRUE(put(p, bytes));
        Scan s;
        EXPECT_TRUE(scanFile(p, nullptr, &s));
        return s.items.size() == 1 ? s.items[0].md5 : std::string();
    };
    const std::string even = z64Rom("SUPER MARIO 64", 0x45, 3 * (1u << 20) + 4096);
    for (const std::string& b : {even, toV64(even), toN64(even)}) EXPECT_EQ("CA4BB9852C473864C2E1AAAE5D758F42", fileMd5(b));
    const std::string odd = z64Rom("ODD V64", 0x45, 2 * (1u << 20) + 0x1000 + 3);
    EXPECT_EQ("D41002F7AA8C4230D3F22139817F84E7", fileMd5(toV64(odd)));
    EXPECT_EQ("316BF32FA5520C82F1D614357E2FEBBF", fileMd5(odd));
    const std::string n2 = z64Rom("SHORT N64", 0x50, (1u << 20) + 0x1000 + 2);
    EXPECT_EQ("F938B272B966C996B08FE5836109691B", fileMd5(toN64(n2)));
    EXPECT_EQ("9D3B6FE071957EFBCD35C112B5BDEF3B", fileMd5(n2));
    EXPECT_EQ("B2F4BEF28D3C809947A958EF6D686D3C", fileMd5(toV64(z64Rom("SMALL V64", 0x4a, 0x2001))));
}

TEST(M64Header, CountryCodesAsTheAppWritesThem) {
    struct { uint8_t b; int code; } cases[] = {{0x45, 69}, {0x4a, 74}, {0x50, 80}, {0x58, 88}, {0x00, 0}, {0x07, 7},
                                               {0xFF, -1}, {0x70, 112}, {0x37, -1}, {0x99, -1}, {0x55, 85}};
    for (const auto& c : cases) {
        const std::string z = z64Rom("X", c.b, 0x1000);
        EXPECT_EQ(c.code, parseHeader((const uint8_t*)z.data(), z.size()).country) << (int)c.b;
    }
}

TEST(M64Header, NamesAsJavaReadsThem) {
    // ASCII: the spaces and NULs at the ends go, inside they stay.
    const uint8_t a[20] = {' ', 'Z', 'E', 'L', 'D', 'A', ' ', ' ', 'M', 'A', 'J', 'O', 'R', 'A', 0, 0, 0, 0, 0, 0};
    EXPECT_EQ("ZELDA  MAJORA", javaString(a, 20));
    // Shift-JIS half-width katakana (a Japanese cartridge): each byte one U+FFFD.
    const uint8_t sj[6] = {0xC4, 0xDE, 0xD7, 'A', 0xB4, 0x20};
    EXPECT_EQ("\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD" "A\xEF\xBF\xBD", javaString(sj, 6));
    // Valid UTF-8 stays; a sequence cut short is one U+FFFD; an overlong form is two.
    const uint8_t u[] = {0xC3, 0xA9, 'x', 0xE3, 0x81, 'y', 0xC0, 0xAF};
    EXPECT_EQ("\xC3\xA9x\xEF\xBF\xBDy\xEF\xBF\xBD\xEF\xBF\xBD", javaString(u, sizeof(u)));
    EXPECT_EQ("", javaString((const uint8_t*)"\0\0  ", 4));
}

TEST(M64Header, DisksShortFilesAndOthers) {
    // A 64DD disk (Japan): no name, country from its first bytes.
    std::string d(0x1000, '\0');
    const uint8_t id[4] = {0xe8, 0x48, 0xd3, 0x16};
    memcpy(&d[0], id, 4);
    d[4] = 0x10;
    for (int i : {0x18, 0x19, 0x1a, 0x1b, 0xe6, 0xe7}) d[i] = (char)0xff;
    const Header h = parseHeader((const uint8_t*)d.data(), d.size());
    EXPECT_TRUE(h.ndd);
    EXPECT_FALSE(h.valid);
    EXPECT_EQ(74, h.country);
    EXPECT_EQ("", h.name);
    // The disk pattern with an ID the app does not know: no disk, region unknown, and no name either
    // (RomHeader sets tempName = "" for the pattern whatever the ID; review53 m64seed53).
    std::string u = d;
    for (int i = 0; i < 4; i++) u[i] = (char)(0x11 * (i + 1));
    for (size_t i = 0; i < 20; i++) u[0x20 + i] = 'N';
    const Header hu = parseHeader((const uint8_t*)u.data(), u.size());
    EXPECT_FALSE(hu.ndd);
    EXPECT_EQ(-1, hu.country);
    EXPECT_EQ("", hu.name);
    // Shorter than the header the app reads: no ROM.
    const std::string z = z64Rom("TINY", 0x45, 0x1000);
    EXPECT_FALSE(parseHeader((const uint8_t*)z.data(), kHeaderSize - 1).valid);
    const std::string junk(0x1000, 'x');
    EXPECT_FALSE(parseHeader((const uint8_t*)junk.data(), junk.size()).valid);
}

// ---- files ----

TEST(M64Scan, RomFilesZipsAndTheRest) {
    nanotest::TempDir t("m64scan");
    const std::string z = z64Rom("ROM ONE", 0x45, 2 * (1u << 20));
    ASSERT_TRUE(put(t / "a.z64", z));
    ASSERT_TRUE(put(t / "b.v64", toV64(z)));
    ASSERT_TRUE(put(t / "c.n64", toN64(z)));
    for (const char* n : {"a.z64", "b.v64", "c.n64"}) {
        const Scan s = scanOf(t / n);
        EXPECT_EQ('R', s.kind) << n;
        ASSERT_EQ(1u, s.items.size());
        EXPECT_EQ(md5Of(z), s.items[0].md5) << n;
        EXPECT_EQ("", s.items[0].entry);
    }
    ASSERT_TRUE(put(t / "readme.txt", std::string(500, 'r')));
    EXPECT_EQ('N', scanOf(t / "readme.txt").kind);
    ASSERT_TRUE(put(t / "short.z64", z.substr(0, 100)));
    EXPECT_EQ('N', scanOf(t / "short.z64").kind);
    std::string sevenZ(300, '\0');
    const uint8_t m7[4] = {0x7a, 0x37, 0xaf, 0xbc};
    memcpy(&sevenZ[0], m7, 4);
    ASSERT_TRUE(put(t / "game.7z", sevenZ));
    EXPECT_EQ('U', scanOf(t / "game.7z").kind);   // left to the app's own scan
    // A link is not followed.
    ASSERT_EQ(0, symlink((t / "a.z64").c_str(), (t / "link.z64").c_str()));
    Scan s;
    EXPECT_FALSE(scanFile(t / "link.z64", nullptr, &s));
}

TEST(M64Scan, ZippedRoms) {
    nanotest::TempDir t("m64zip");
    const std::string one = z64Rom("ZIPPED ONE", 0x50, (1u << 20) + 8);
    const std::string two = z64Rom("ZIPPED TWO", 0x4a, 300000);
    // Stored and deflated, a v64 inside, a folder in the name, a text file first.
    ASSERT_TRUE(put(t / "set.zip", zipOf({member("readme.txt", "hello", 8), member("roms/One (Europe).z64", one, 8),
                                          member("Two (Japan).v64", toV64(two), 0)})));
    const Scan s = scanOf(t / "set.zip");
    EXPECT_EQ('Z', s.kind);
    ASSERT_EQ(2u, s.items.size());
    EXPECT_EQ("One (Europe).z64", s.items[0].entry);   // the entry's file name, as new File(name).getName()
    EXPECT_EQ(md5Of(one), s.items[0].md5);
    EXPECT_EQ(80, s.items[0].header.country);
    EXPECT_EQ("Two (Japan).v64", s.items[1].entry);
    EXPECT_EQ(md5Of(two), s.items[1].md5);
    EXPECT_EQ("ZIPPED TWO", s.items[1].header.name);
    // Ten entries in a row that are no ROM end the look (cacheZipFast's chances).
    std::vector<nanotest::ZipMember> many;
    for (int i = 0; i < 10; i++) many.push_back(member("note" + std::to_string(i) + ".txt", "x", 0));
    many.push_back(member("late.z64", one, 0));
    ASSERT_TRUE(put(t / "late.zip", zipOf(many)));
    const Scan late = scanOf(t / "late.zip");
    EXPECT_EQ('Z', late.kind);
    EXPECT_TRUE(late.items.empty());
    many.erase(many.begin());   // nine: found
    ASSERT_TRUE(put(t / "nine.zip", zipOf(many)));
    EXPECT_EQ(1u, scanOf(t / "nine.zip").items.size());
    // An encrypted entry: the app's reader gives up; Nano leaves the zip to it.
    std::string enc = zipOf({member("a.z64", one, 0)});
    const size_t eocd = enc.size() - 22;
    const uint32_t cdOff = (uint8_t)enc[eocd + 16] | (uint8_t)enc[eocd + 17] << 8 | (uint8_t)enc[eocd + 18] << 16 |
                           (uint32_t)(uint8_t)enc[eocd + 19] << 24;
    enc[cdOff + 8] |= 1;
    ASSERT_TRUE(put(t / "enc.zip", enc));
    EXPECT_EQ('U', scanOf(t / "enc.zip").kind);
    // Not a zip after all (a cut file): left to the app.
    const std::string cut = zipOf({member("a.z64", one, 0)});
    ASSERT_TRUE(put(t / "cut.zip", cut.substr(0, cut.size() - 30)));
    EXPECT_EQ('U', scanOf(t / "cut.zip").kind);
}

TEST(M64Scan, StopsWhenAGameComesToTheFront) {
    nanotest::TempDir t("m64stop");
    ASSERT_TRUE(put(t / "big.z64", z64Rom("BIG", 0x45, 4u << 20)));
    int calls = 0;
    Scan s;
    EXPECT_FALSE(scanFile(t / "big.z64", [&] { return ++calls > 2; }, &s));
    EXPECT_TRUE(s.items.empty());
}

TEST(M64Cache, ReadBackAsWritten) {
    Cache c;
    CacheEntry rom;
    rom.size = 8388608;
    rom.mtime = 1765900000123456789ll;
    rom.scan.kind = 'R';
    Item it;
    it.md5 = "03AF8F67EE32C964EEEAFE75647A85D2";
    it.header.crc = "E4928616 B520CB65";
    it.header.country = -1;
    it.header.valid = true;
    it.header.name = "TELOCATION\tGEMINI \xEF\xBF\xBD";
    rom.scan.items.push_back(it);
    c["/storage/emulated/0/ROMs/n64/Telocation Gemini.n64"] = rom;
    CacheEntry zip = rom;
    zip.scan.kind = 'Z';
    zip.scan.items[0].entry = "Game (USA).z64";
    zip.scan.items.push_back(zip.scan.items[0]);
    zip.scan.items[1].header.ndd = true;
    zip.scan.items[1].header.valid = false;
    c["/storage/1A2B-3C4D/ROMs/n64/Set.zip"] = zip;
    CacheEntry none;
    none.size = 3;
    c["/storage/emulated/0/ROMs/n64/notes.txt"] = none;
    const Cache back = parseCache(cacheText(c));
    ASSERT_EQ(3u, back.size());
    EXPECT_EQ(cacheText(c), cacheText(back));
    const auto& b = back.at("/storage/1A2B-3C4D/ROMs/n64/Set.zip");
    EXPECT_EQ(rom.mtime, b.mtime);
    EXPECT_EQ("Game (USA).z64", b.scan.items[1].entry);
    EXPECT_TRUE(b.scan.items[1].header.ndd);
    EXPECT_EQ(it.header.name, b.scan.items[0].header.name);
    // A damaged line is dropped, the rest kept.
    EXPECT_EQ(3u, parseCache(cacheText(c) + "garbage\tline\n").size());
}

// ---- romInfoCache.cfg ----

TEST(M64Cfg, TheOwnersFileAsTheAppReadsIt) {
    std::vector<Section> s;
    std::string why;
    ASSERT_TRUE(parseCfg(kOwnerCfg, &s, &why)) << why;
    ASSERT_EQ(3u, s.size());   // the part before the first section, then two games
    EXPECT_EQ("03AF8F67EE32C964EEEAFE75647A85D2", s[1].name);
    EXPECT_EQ("Telocation Gemini", cfgValue(s[1], "goodName"));
    EXPECT_EQ("1733585389", cfgValue(s[1], "lastPlayed"));
    EXPECT_EQ("0", cfgValue(s[2], "countryCode"));
    EXPECT_EQ("", cfgValue(s[2], "headerName"));
    EXPECT_EQ(kOwnerCfg, cfgText(s));
    // The URI the app wrote is the one Nano writes for the same file.
    EXPECT_EQ(cfgValue(s[1], "romPathUri"), documentUri(Folder{"primary", "ROMs/n64"}, "Telocation Gemini.n64"));
    Folder f;
    ASSERT_TRUE(documentOf(cfgValue(s[2], "romPathUri"), &f));
    EXPECT_EQ("primary", f.volume);
    EXPECT_EQ("ROMs/n64/The Swoop 64.n64", f.rel);
    EXPECT_EQ(gameKey("/storage/emulated/0/ROMs/n64/The Swoop 64.n64"), gameKey(f));
    EXPECT_EQ(gameKey("/sdcard/roms/N64/the swoop 64.n64"), gameKey(f));
}

// One game, whichever of storage's names its path is under (platform/seams/StorageNames.h).
TEST(M64GameKey, EveryNameOfAFolderIsOneKey) {
    const std::string internal = gameKey("/storage/emulated/0/ROMs/n64/A.z64");
    EXPECT_EQ("primary:roms/n64/a.z64", internal);
    for (const char* p : {"/data/media/0/ROMs/n64/A.z64", "/sdcard/ROMs/n64/A.z64",
                          "/storage/self/primary/ROMs/n64/A.z64"})
        EXPECT_EQ(internal, gameKey(p)) << p;
    const std::string card = gameKey("/storage/1A2B-3C4D/ROMs/n64/A.z64");
    EXPECT_EQ("1a2b-3c4d:roms/n64/a.z64", card);
    EXPECT_EQ(card, gameKey("/mnt/media_rw/1A2B-3C4D/ROMs/n64/A.z64"));
    EXPECT_EQ("", gameKey("/mnt/media_rw/1A2B-3C4D"));   // a volume's root is no game
    EXPECT_EQ("", gameKey("/sdcard"));
}

TEST(M64Cfg, ValuesAndLinesTheReaderStopsAt) {
    std::vector<Section> s;
    std::string why;
    // The last of a key counts; spaces around are trimmed; an empty value is none; comments are kept.
    ASSERT_TRUE(parseCfg("# made by hand\n[A]\n crc = 1 \ncrc=2\nbaseName=\n; x\n\n[ B ]\nk=v=w\n", &s, &why)) << why;
    ASSERT_EQ(3u, s.size());
    EXPECT_EQ("2", cfgValue(s[1], "crc"));
    EXPECT_EQ("", cfgValue(s[1], "baseName"));
    EXPECT_EQ("B", s[2].name);
    EXPECT_EQ("v=w", cfgValue(s[2], "k"));
    for (const char* bad : {"[A]\ngoodName\n", "[A]\n=v\n", "[A]\n [\n", "[]\n", "[ ]\n", "[A\n", "[A]\nx\rcrc=1\n"}) {
        EXPECT_FALSE(parseCfg(bad, &s, &why)) << bad;
        EXPECT_FALSE(why.empty());
    }
    // CRLF line ends are read as the app's reader does.
    ASSERT_TRUE(parseCfg("[A]\r\ncrc=1\r\n", &s, &why));
    EXPECT_EQ("1", cfgValue(s[1], "crc"));
}

TEST(M64Names, FromEsdeOrTheFileName) {
    std::string g, b;
    namesFor("Super Mario 64", "Super Mario 64 (USA).z64", &g, &b);
    EXPECT_EQ("Super Mario 64", g);
    EXPECT_EQ("Super Mario 64", b);
    namesFor("", "Legend of Zelda, The - Ocarina of Time (USA) (Rev 2) [!].z64", &g, &b);
    EXPECT_EQ("Legend of Zelda, The - Ocarina of Time (USA) (Rev 2)", g);
    EXPECT_EQ("Legend of Zelda, The - Ocarina of Time", b);
    namesFor("Wave Race 64 (Shindou Edition)", "x.z64", &g, &b);
    EXPECT_EQ("Wave Race 64 (Shindou Edition)", g);
    EXPECT_EQ("Wave Race 64", b);
    namesFor(" Line\none ", "x.z64", &g, &b);
    EXPECT_EQ("Line one", g);   // one line, trimmed
    namesFor("", "(Proto).n64", &g, &b);
    EXPECT_EQ("(Proto)", g);
    EXPECT_EQ("(Proto)", b);
    namesFor("", "noext", &g, &b);
    EXPECT_EQ("noext", g);
}

// ---- the merge ----

namespace {

Want want(const std::string& z64, const std::string& file, const std::string& title = std::string()) {
    Want w;
    w.md5 = md5Of(z64);
    namesFor(title, file, &w.goodName, &w.baseName);
    w.romPathUri = documentUri(Folder{"primary", "ROMs/n64"}, file);
    const Header h = parseHeader((const uint8_t*)z64.data(), z64.size());
    w.crc = h.crc;
    w.headerName = h.name;
    w.countryCode = std::to_string(h.country);
    w.artName = "thimsy_" + w.md5 + ".png";
    return w;
}

const std::string kArt = kAppArtDir;

Section section(const std::string& text, const std::string& md5) {
    std::vector<Section> s;
    std::string why;
    EXPECT_TRUE(parseCfg(text, &s, &why)) << why;
    for (const auto& x : s)
        if (x.name == md5) return x;
    return Section();
}

}  // namespace

TEST(M64Merge, NewGamesJoinTheOwnersAndTheirsAreKept) {
    const std::string mario = z64Rom("SUPER MARIO 64", 0x45, 0x2000);
    const Want w = want(mario, "Super Mario 64 (USA).z64", "Super Mario 64");
    auto never = [](const Section&) { return false; };
    MergeOut m = merge(kOwnerCfg, false, {w}, Record(), never, kArt);
    EXPECT_EQ(1, m.added);
    // The owner's two games, byte for byte, then Nano's.
    ASSERT_EQ(0u, m.text.find(kOwnerCfg));
    const std::string added = m.text.substr(strlen(kOwnerCfg));
    EXPECT_EQ("[" + w.md5 + "]\n"
              "goodName=Super Mario 64\n"
              "baseName=Super Mario 64\n"
              "romPathUri=content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fn64/document/"
              "primary%3AROMs%2Fn64%2FSuper%20Mario%2064%20(USA).z64\n"
              "artPath=/data/user/0/org.mupen64plusae.v3.fzurita/files/CoverArt/thimsy_" + w.md5 + ".png\n"
              "crc=12345678 9ABCDEF0\n"
              "headerName=SUPER MARIO 64\n"
              "countryCode=69\n",
              added);
    ASSERT_EQ(1u, m.record.size());
    EXPECT_EQ('W', m.record.at(w.md5).state);
    // Again: nothing changes.
    MergeOut again = merge(m.text, false, {w}, m.record, never, kArt);
    EXPECT_EQ(m.text, again.text);
    EXPECT_EQ(0, again.added + again.updated + again.removed);
    // A game of the app's own (its MD5) is never written over, even when Nano knows a better name.
    Want theirs = w;
    theirs.md5 = "03AF8F67EE32C964EEEAFE75647A85D2";
    theirs.romPathUri = documentUri(Folder{"primary", "ROMs/n64"}, "Telocation Gemini.n64");
    theirs.goodName = "Better Name";
    MergeOut kept = merge(kOwnerCfg, false, {theirs}, Record(), never, kArt);
    EXPECT_EQ(kOwnerCfg, kept.text);
    ASSERT_EQ(1u, kept.record.size());
    EXPECT_EQ('A', kept.record.at(theirs.md5).state);   // noted as the app's, with nothing of Nano's
    EXPECT_EQ("", kept.record.at(theirs.md5).fp);
    // Nor added twice under another MD5 when the app lists the same file (a zipped .v64's MD5 may differ).
    theirs.md5 = "11111111111111111111111111111111";
    kept = merge(kOwnerCfg, false, {theirs}, Record(), never, kArt);
    EXPECT_EQ(kOwnerCfg, kept.text);
}

TEST(M64Merge, NanosSectionsFollowTheFileAndKeepWhatTheAppAdded) {
    const std::string mario = z64Rom("SUPER MARIO 64", 0x45, 0x2000);
    auto never = [](const Section&) { return false; };
    Want w = want(mario, "Super Mario 64 (USA).z64");
    MergeOut m = merge("", true, {w}, Record(), never, kArt);
    // The app plays it: lastPlayed added (its save rewrites the file in its own order).
    std::string played = m.text + "lastPlayed=1765900000\n";
    Record rec = m.record;
    // ES-DE's name arrives, and the file moved to a subfolder: Nano's section follows, lastPlayed stays.
    w.goodName = w.baseName = "Super Mario 64";
    w.romPathUri = documentUri(Folder{"primary", "ROMs/n64"}, "Nintendo/Super Mario 64 (USA).z64");
    MergeOut u = merge(played, false, {w}, rec, never, kArt);
    EXPECT_EQ(1, u.updated);
    const Section s = section(u.text, w.md5);
    EXPECT_EQ("Super Mario 64", cfgValue(s, "goodName"));
    EXPECT_EQ(w.romPathUri, cfgValue(s, "romPathUri"));
    EXPECT_EQ("1765900000", cfgValue(s, "lastPlayed"));
    EXPECT_EQ(fingerprint(s), u.record.at(w.md5).fp);
    // The user picks a cover in the app (artPath changed): the section is theirs from now on.
    std::string picked = u.text;
    const std::string art = "artPath=" + kArt + "/thimsy_" + w.md5 + ".png";
    picked.replace(picked.find(art), art.size(), "artPath=" + kArt + "/my cover.jpg");
    w.goodName = "Another Name";
    MergeOut mine = merge(picked, false, {w}, u.record, never, kArt);
    EXPECT_EQ(picked, mine.text);
    EXPECT_EQ('A', mine.record.at(w.md5).state);
    // And never removed by Nano, even when its file is gone.
    MergeOut gone = merge(picked, false, {}, mine.record, [](const Section&) { return true; }, kArt);
    EXPECT_EQ(picked, gone.text);
}

TEST(M64Merge, WhatTheAppRemovedStaysRemovedAndGoneFilesGo) {
    const std::string a = z64Rom("GAME A", 0x45, 0x2000), b = z64Rom("GAME B", 0x50, 0x2000, 1, 2);
    const Want wa = want(a, "A.z64"), wb = want(b, "B.z64");
    auto never = [](const Section&) { return false; };
    MergeOut m = merge(kOwnerCfg, false, {wa, wb}, Record(), never, kArt);
    ASSERT_EQ(2, m.added);
    m.record[wa.md5].artSig = "/sdcard/ES-DE/downloaded_media/n64/covers/A.png|1|2";   // Nano copied A's cover
    // "Remove from library" on A in the app.
    std::vector<Section> s;
    std::string why;
    ASSERT_TRUE(parseCfg(m.text, &s, &why));
    std::vector<Section> left;
    for (const auto& x : s)
        if (x.name != wa.md5) left.push_back(x);
    const std::string removed = cfgText(left);
    MergeOut r = merge(removed, false, {wa, wb}, m.record, never, kArt);
    EXPECT_EQ(removed, r.text);   // not added back
    EXPECT_EQ('X', r.record.at(wa.md5).state);
    EXPECT_EQ((std::vector<std::string>{wa.artName}), r.artGone);   // Nano's copy of its cover goes too
    MergeOut r2 = merge(removed, false, {wa, wb}, r.record, never, kArt);
    EXPECT_EQ(removed, r2.text);
    // B's file is gone: Nano's section goes; the owner's games stay whatever the check says.
    MergeOut g = merge(removed, false, {}, r2.record, [](const Section&) { return true; }, kArt);
    EXPECT_EQ(1, g.removed);
    EXPECT_EQ(std::string(kOwnerCfg), g.text);
    EXPECT_EQ(0u, g.record.count(wb.md5));
    // Not gone (a card that is out): kept.
    MergeOut k = merge(removed, false, {}, r2.record, never, kArt);
    EXPECT_EQ(removed, k.text);
    // The app's data cleared (no file): everything is added again, the record forgotten.
    MergeOut fresh = merge("", true, {wa, wb}, r2.record, never, kArt);
    EXPECT_EQ(2, fresh.added);
    EXPECT_EQ('W', fresh.record.at(wa.md5).state);
}

TEST(M64Merge, SeveralOfNanosGamesGoneAtOnceAreAddedAgain) {
    // Not the user's "Remove from library" (one game at a time): a stale save by the app, its "clear gallery",
    // its own scan without the grant, a save cut short. One gone stays gone; two or more come back.
    const std::string a = z64Rom("GAME A", 0x45, 0x2000), b = z64Rom("GAME B", 0x50, 0x2000, 1, 2),
                      c = z64Rom("GAME C", 0x4a, 0x2000, 3, 4);
    const Want wa = want(a, "A.z64"), wb = want(b, "B.z64"), wc = want(c, "C.z64");
    auto never = [](const Section&) { return false; };
    MergeOut m = merge(kOwnerCfg, false, {wa, wb, wc}, Record(), never, kArt);
    ASSERT_EQ(3, m.added);
    m.record[wb.md5].artSig = "/media/b.png|1|2";   // Nano copied B's cover
    // The file back to the owner's two games only (all three of Nano's gone).
    MergeOut r = merge(kOwnerCfg, false, {wa, wb, wc}, m.record, never, kArt);
    EXPECT_TRUE(r.reset);
    EXPECT_EQ(3, r.added);
    EXPECT_EQ(m.text, r.text);
    EXPECT_EQ('W', r.record.at(wa.md5).state);
    EXPECT_EQ("/media/b.png|1|2", r.record.at(wb.md5).artSig);   // its cover is still Nano's
    EXPECT_TRUE(r.artGone.empty());
    // Two of three gone: the same.
    std::vector<Section> s;
    std::string why;
    ASSERT_TRUE(parseCfg(m.text, &s, &why));
    std::vector<Section> onlyC;
    for (const auto& x : s)
        if (x.name != wa.md5 && x.name != wb.md5) onlyC.push_back(x);
    MergeOut r2 = merge(cfgText(onlyC), false, {wa, wb, wc}, m.record, never, kArt);
    EXPECT_TRUE(r2.reset);
    EXPECT_EQ(2, r2.added);
    // A game gone for good with no file now: forgotten, Nano's copy of its cover goes.
    MergeOut r3 = merge(kOwnerCfg, false, {wa, wc}, m.record, never, kArt);
    EXPECT_EQ(2, r3.added);
    EXPECT_EQ(0u, r3.record.count(wb.md5));
    EXPECT_EQ((std::vector<std::string>{wb.artName}), r3.artGone);
}

TEST(M64Merge, ASectionTheAppTookOverLetsNanosCoverGoOnlyWhenItNamesAnother) {
    const std::string a = z64Rom("GAME A", 0x45, 0x2000);
    Want w = want(a, "A.z64");
    auto never = [](const Section&) { return false; };
    MergeOut m = merge("", true, {w}, Record(), never, kArt);
    m.record[w.md5].artSig = "/media/a.png|1|2";
    // The app's single-file scan rewrote it with its own cover: Nano's copy is not used any more.
    std::string theirs = m.text;
    const std::string art = "artPath=" + kArt + "/thimsy_" + w.md5 + ".png";
    theirs.replace(theirs.find(art), art.size(), "artPath=" + kArt + "/Game A.png");
    MergeOut t = merge(theirs, false, {w}, m.record, never, kArt);
    EXPECT_EQ('A', t.record.at(w.md5).state);
    EXPECT_EQ((std::vector<std::string>{w.artName}), t.artGone);
    // Only the name changed by the user (the cover still Nano's file): the cover stays.
    std::string renamed = m.text;
    renamed.replace(renamed.find("goodName=A"), 10, "goodName=My A");
    MergeOut k = merge(renamed, false, {w}, m.record, never, kArt);
    EXPECT_EQ('A', k.record.at(w.md5).state);
    EXPECT_TRUE(k.artGone.empty());
}

TEST(M64Merge, APendingRecordAfterAWriteThatDidOrDidNotHappen) {
    const std::string a = z64Rom("GAME A", 0x45, 0x2000), b = z64Rom("GAME B", 0x50, 0x2000, 1, 2);
    Want wa = want(a, "A.z64");
    const Want wb = want(b, "B.z64");
    auto never = [](const Section&) { return false; };
    MergeOut first = merge(kOwnerCfg, false, {wa}, Record(), never, kArt);
    // Next: B added and A renamed; the record saved pending, then the write lost (Nano stopped).
    wa.goodName = "Game A";
    MergeOut next = merge(first.text, false, {wa, wb}, first.record, never, kArt);
    ASSERT_EQ(1, next.added);
    ASSERT_EQ(1, next.updated);
    Record pending = parseRecord(recordText(next.record));
    for (auto& kv : pending) {
        kv.second.state = 'P';
        if (kv.first == wa.md5) kv.second.fp += "," + first.record.at(wa.md5).fp;
    }
    // Not written: A is still Nano's (its old fingerprint), B is not 'X' but added now.
    MergeOut lost = merge(first.text, false, {wa, wb}, pending, never, kArt);
    EXPECT_EQ(1, lost.added);
    EXPECT_EQ(1, lost.updated);
    EXPECT_EQ(next.text, lost.text);
    EXPECT_EQ('W', lost.record.at(wb.md5).state);
    // Written (the record's final save lost): both Nano's, nothing to do; B removed when its file goes.
    MergeOut done = merge(next.text, false, {wa, wb}, pending, never, kArt);
    EXPECT_EQ(next.text, done.text);
    EXPECT_EQ(0, done.added + done.updated);
    EXPECT_EQ(fingerprint(section(next.text, wa.md5)), done.record.at(wa.md5).fp);
    MergeOut g = merge(next.text, false, {wa}, pending, [](const Section&) { return true; }, kArt);
    EXPECT_EQ(1, g.removed);
}

// ---- one save folder from Nano's start and from the app's list ----

TEST(M64SaveFolder, TheSameFolderFromNanoAndFromTheAppsList) {
    // Nano's direct start: GameActivity reads no region (0, "(Demo)") and gets launchHeaderName. The list:
    // its section's countryCode and headerName (goodName when there is none).
    auto listFolder = [](const std::string& cfg, const std::string& md5) {
        const Section s = section(cfg, md5);
        const std::string h = cfgValue(s, "headerName");
        return gameDataName(h.empty() ? cfgValue(s, "goodName") : h, std::stoi(cfgValue(s, "countryCode")), md5);
    };
    struct Case { std::string name; std::string rom; };
    std::string sj = z64Rom("", 0x4a, 0x2000);
    const uint8_t kana[] = {0xC4, 0xDE, 0xD7, 0xB4, 0xD3, 0xDD};   // a Japanese cartridge's half-width katakana
    memcpy(&sj[0x20], kana, sizeof(kana));
    std::string blank = z64Rom("", 0x45, 0x2000);   // homebrew: no header name
    const Case cases[] = {{"USA", z64Rom("SUPER MARIO 64", 0x45, 0x2000)}, {"Japan", sj}, {"blank", blank},
                          {"slash", z64Rom("F/A-18: \"HORNET\"", 0x50, 0x2000)}};
    for (const auto& c : cases) {
        nanotest::TempDir t("m64folder");
        const std::string p = t / ("rom.z64");
        ASSERT_TRUE(put(p, toV64(c.rom)));
        const Scan s = scanOf(p);
        ASSERT_EQ(1u, s.items.size());
        const Item& it = s.items[0];
        EXPECT_EQ("0", listCountry(it)) << c.name;
        Want w;
        w.md5 = it.md5;
        namesFor("", c.name + " (World).z64", &w.goodName, &w.baseName);
        w.romPathUri = documentUri(Folder{"primary", "ROMs/n64"}, c.name + ".v64");
        w.crc = it.header.crc;
        w.headerName = it.header.name;
        w.countryCode = listCountry(it);
        const MergeOut m = merge(kOwnerCfg, false, {w}, Record(), [](const Section&) { return false; }, kArt);
        const std::string nano = gameDataName(launchHeaderName(m.text, it.md5, it.header.name), 0, it.md5);
        EXPECT_EQ(listFolder(m.text, it.md5), nano) << c.name;
        EXPECT_EQ(" (Demo) " + it.md5, nano.substr(nano.size() - 8 - it.md5.size())) << c.name;
    }
    // The blank header: the list uses the goodName, and so does Nano's start.
    // The owner's homebrew (the app's own sections, no headerName): Nano's start uses their goodName as the list.
    EXPECT_EQ("Telocation Gemini", launchHeaderName(kOwnerCfg, "03AF8F67EE32C964EEEAFE75647A85D2", "TELO"));
    EXPECT_EQ("Telocation Gemini (Demo) 03AF8F67EE32C964EEEAFE75647A85D2",
              gameDataName("Telocation Gemini", 0, "03AF8F67EE32C964EEEAFE75647A85D2"));
    // Not in the library: the header's own name.
    EXPECT_EQ("ZELDA", launchHeaderName(kOwnerCfg, "0123456789ABCDEF0123456789ABCDEF", "ZELDA"));
    EXPECT_EQ("FA-18 HORNET (E) X", gameDataName("F/A-18: \"HORNET\"", 0x50, "X"));
    EXPECT_EQ("A (Unknown) X", gameDataName("A", -1, "X"));
    // Zips and 64DD disks start through the app's list: their region as the header gives it.
    Item zipped;
    zipped.entry = "Game (Europe).z64";
    zipped.header.valid = true;
    zipped.header.country = 80;
    EXPECT_EQ("80", listCountry(zipped));
    Item disk;
    disk.header.ndd = true;
    disk.header.country = 74;
    EXPECT_EQ("74", listCountry(disk));
}

TEST(M64Merge, ZippedGamesAndRecords) {
    const std::string z = z64Rom("ZIPPED", 0x45, 0x2000);
    Want w = want(z, "x");
    w.romPathUri = "Zipped (USA).z64";
    w.zipPathUri = documentUri(Folder{"1A2B-3C4D", "ROMs/n64"}, "Zipped (USA).zip");
    MergeOut m = merge("", true, {w}, Record(), [](const Section&) { return false; }, kArt);
    const Section s = section(m.text, w.md5);
    EXPECT_EQ("Zipped (USA).z64", cfgValue(s, "romPathUri"));
    EXPECT_EQ(w.zipPathUri, cfgValue(s, "zipPathUri"));
    Record r = m.record;
    r["0123456789ABCDEF0123456789ABCDEF"] = Owned{'X', "", "", "", false};
    r[w.md5].artSig = "/a b/c.png|10|20";
    EXPECT_EQ(recordText(r), recordText(parseRecord(recordText(r))));
    EXPECT_EQ(2u, parseRecord(recordText(r) + "bad line\n").size());
}

// ---- the run ----

namespace {

struct Box {
    nanotest::TempDir t{"m64lib"};
    std::string data, art, cache, record;
    std::set<std::string> runningPkgs;
    bool stopNow = false, failWrite = false, failRead = false, dropFinalRecord = false;
    std::set<std::string> unreadable;   // files scan cannot read now
    int writes = 0, scans = 0;
    std::map<std::string, std::string> backups;
    std::set<std::string> mountedVols = {"primary", "1A2B-3C4D"};

    Box() {
        mkdir((t / "primary").c_str(), 0755);
        mkdir((t / "primary/ROMs").c_str(), 0755);
        mkdir((t / "primary/ROMs/n64").c_str(), 0755);
        mkdir((t / "card").c_str(), 0755);
        mkdir((t / "card/ROMs").c_str(), 0755);
        mkdir((t / "card/ROMs/n64").c_str(), 0755);
        mkdir((t / "app").c_str(), 0755);
        mkdir((t / "media").c_str(), 0755);
    }
    std::string n64() { return t / "primary/ROMs/n64"; }
    std::string cardN64() { return t / "card/ROMs/n64"; }
    std::string cfgPath() { return t / "app/files/romInfoCache.cfg"; }
    LibEnv env() {
        LibEnv e;
        e.pathOf = [this](const Folder& f) { return t / ((f.volume == "primary" ? "primary/" : "card/") + f.rel); };
        e.mounted = [this](const std::string& v) { return mountedVols.count(v) > 0; };
        e.stop = [this] { return stopNow; };
        e.running = [this](const std::string& p) { return runningPkgs.count(p) > 0; };
        e.readApp = [this](const std::string& p, std::string* out) {
            struct stat st;
            if (failRead || stat(p.c_str(), &st) != 0) return false;
            *out = get(p);
            return true;
        };
        e.writeApp = [this](const std::string& p, const std::string& original, const std::string& text) {
            if (failWrite || !stillAsRead(p, original, [this](const std::string& f, std::string* out) {
                    if (failRead) return false;
                    *out = get(f);
                    return true;
                }))
                return false;
            mkdir((t / "app/files").c_str(), 0755);
            writes++;
            return put(p, text);
        };
        e.writeArt = [this](const std::string& p, const std::string& bytes) {
            struct stat st;
            if (stat((t / "app/files").c_str(), &st) != 0) return false;   // the app's files/ comes with the library
            mkdir((t / "app/files/CoverArt").c_str(), 0755);
            return put(p, bytes);
        };
        e.removeArt = [](const std::string& p) { unlink(p.c_str()); };
        e.backup = [this](const std::string& pkg, const std::string&, const std::string& text) {
            if (!backups.count(pkg)) backups[pkg] = text;
            return true;
        };
        e.readCache = [this] { return cache; };
        e.writeCache = [this](const std::string& s) { cache = s; };
        e.readRecord = [this] { return record; };
        e.writeRecord = [this](const std::string& s) {
            // dropFinalRecord: Nano stops after the library's write, before the record's final save.
            if (dropFinalRecord && s.find("\tP\t") == std::string::npos) return;
            record = s;
        };
        e.scan = [this](const std::string& p, const std::function<bool()>& stop, Scan* out) {
            scans++;
            return !unreadable.count(p) && scanFile(p, stop, out);
        };
        e.cfgFile = cfgPath();
        e.artDir = t / "app/files/CoverArt";
        return e;
    }
    std::vector<Folder> folders() { return {Folder{"primary", "ROMs/n64"}, Folder{"1A2B-3C4D", "ROMs/n64"}}; }
};

std::string png(int seed) {
    std::string p = "\x89PNG\r\n\x1a\n";
    p += std::string(64, (char)seed);
    return p;
}

void touchLater(const std::string& path) {
    struct timeval tv[2];
    gettimeofday(&tv[0], nullptr);
    tv[0].tv_sec += 100;
    tv[1] = tv[0];
    utimes(path.c_str(), tv);
}

}  // namespace

TEST(M64Run, AFreshInstallGetsEveryGameNamedWithItsCover) {
    Box b;
    const std::string mario = z64Rom("SUPER MARIO 64", 0x45, 0x30000), zelda = z64Rom("ZELDA", 0x4a, 0x20000, 7, 8),
                      kart = z64Rom("MARIOKART64", 0x50, 0x10000, 9, 10);
    ASSERT_TRUE(put(b.n64() + "/Super Mario 64 (USA).z64", mario));
    ASSERT_TRUE(put(b.n64() + "/Zelda (Japan).v64", toV64(zelda)));
    ASSERT_TRUE(put(b.n64() + "/notes.txt", "hello"));
    ASSERT_TRUE(put(b.n64() + "/.hidden.z64", mario));
    mkdir((b.cardN64() + "/Europe").c_str(), 0755);
    ASSERT_TRUE(put(b.cardN64() + "/Europe/Mario Kart 64 (Europe).zip", zipOf({member("Mario Kart 64 (Europe).n64", toN64(kart), 8)})));
    ASSERT_TRUE(put(b.t / "media/mario.png", png(1)));
    ASSERT_TRUE(put(b.t / "media/kart.jpg", std::string("\xFF\xD8\xFF\xE0", 4) + std::string(40, 'j')));
    ASSERT_TRUE(put(b.t / "media/not-an-image.png", std::string(40, 'n')));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/Super Mario 64 (USA).z64")] =
        Game{"Super Mario 64", {b.t / "media/missing.png", b.t / "media/mario.png"}};
    games[gameKey("/storage/1A2B-3C4D/ROMs/n64/Europe/Mario Kart 64 (Europe).zip")] =
        Game{"", {b.t / "media/not-an-image.png", b.t / "media/kart.jpg"}};
    auto r = syncLibrary(b.env(), b.folders(), games);
    ASSERT_EQ((int)Outcome::kSeeded, (int)r.outcome) << r.note;
    EXPECT_EQ("3 added, 0 updated, 0 removed", r.note);
    const std::string cfg = get(b.cfgPath());
    const Section m = section(cfg, md5Of(mario)), z = section(cfg, md5Of(zelda)), k = section(cfg, md5Of(kart));
    EXPECT_EQ("Super Mario 64", cfgValue(m, "goodName"));
    EXPECT_EQ("Zelda (Japan)", cfgValue(z, "goodName"));   // no ES-DE name: the file's
    EXPECT_EQ("Zelda", cfgValue(z, "baseName"));
    EXPECT_EQ("ZELDA", cfgValue(z, "headerName"));
    EXPECT_EQ("0", cfgValue(z, "countryCode"));    // Nano starts it directly: the app reads 0 (one save folder)
    EXPECT_EQ("80", cfgValue(k, "countryCode"));   // zipped: started through the app's list, the header's region
    EXPECT_EQ("Mario Kart 64 (Europe).n64", cfgValue(k, "romPathUri"));
    EXPECT_EQ(documentUri(Folder{"1A2B-3C4D", "ROMs/n64"}, "Europe/Mario Kart 64 (Europe).zip"), cfgValue(k, "zipPathUri"));
    EXPECT_EQ(std::string(kAppArtDir) + "/thimsy_" + md5Of(mario) + ".png", cfgValue(m, "artPath"));
    EXPECT_EQ(std::string(kAppArtDir) + "/thimsy_" + md5Of(kart) + ".jpg", cfgValue(k, "artPath"));
    EXPECT_EQ(png(1), get(b.t / ("app/files/CoverArt/thimsy_" + md5Of(mario) + ".png")));
    EXPECT_EQ("", get(b.t / ("app/files/CoverArt/thimsy_" + md5Of(zelda) + ".png")));   // none on the device: never downloaded
    EXPECT_TRUE(b.backups.empty());   // there was no file to keep
    // Again: nothing is read or written.
    const int writes = b.writes;
    EXPECT_EQ(4, b.scans);   // three games and the notes, each once
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r.outcome) << r.note;
    EXPECT_EQ(writes, b.writes);
    EXPECT_EQ(4, b.scans);   // all from Nano's cache
}

TEST(M64Run, AGameStartedAmongTheCoversLeavesTheRestForLater) {
    // Review54: no work during a game, the covers included. Stopped after the first cover: the library
    // and the record are written, the run says "later" (so it runs again at the home), and that run
    // copies the cover left.
    Box b;
    const std::string mario = z64Rom("SUPER MARIO 64", 0x45, 0x30000), kart = z64Rom("MARIOKART64", 0x50, 0x10000, 9, 10);
    ASSERT_TRUE(put(b.n64() + "/Super Mario 64 (USA).z64", mario));
    ASSERT_TRUE(put(b.n64() + "/Mario Kart 64 (USA).z64", kart));
    ASSERT_TRUE(put(b.t / "media/mario.png", png(1)));
    ASSERT_TRUE(put(b.t / "media/kart.png", png(2)));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/Super Mario 64 (USA).z64")] = Game{"Super Mario 64", {b.t / "media/mario.png"}};
    games[gameKey("/storage/emulated/0/ROMs/n64/Mario Kart 64 (USA).z64")] = Game{"Mario Kart 64", {b.t / "media/kart.png"}};
    int covers = 0;
    LibEnv e = b.env();
    const auto writeArt = e.writeArt;
    e.writeArt = [&](const std::string& p, const std::string& bytes) {
        const bool ok = writeArt(p, bytes);
        if (ok) covers++;
        return ok;
    };
    e.stop = [&] { return covers > 0; };   // a game comes to the front once a cover is copied
    auto r = syncLibrary(e, b.folders(), games);
    EXPECT_EQ((int)Outcome::kLater, (int)r.outcome) << r.note;
    EXPECT_EQ(1, covers);
    const std::string cfg = get(b.cfgPath());
    EXPECT_EQ("Super Mario 64", cfgValue(section(cfg, md5Of(mario)), "goodName"));
    EXPECT_EQ("Mario Kart 64", cfgValue(section(cfg, md5Of(kart)), "goodName"));
    // At the home again: the cover left is copied, the library stays as it is.
    e.stop = [] { return false; };
    r = syncLibrary(e, b.folders(), games);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r.outcome) << r.note;
    EXPECT_EQ(2, covers);
    EXPECT_EQ(png(1), get(b.t / ("app/files/CoverArt/thimsy_" + md5Of(mario) + ".png")));
    EXPECT_EQ(png(2), get(b.t / ("app/files/CoverArt/thimsy_" + md5Of(kart) + ".png")));
}

TEST(M64Run, TheOwnersLibraryKeepsItsGamesAndANewRomJoins) {
    Box b;
    mkdir((b.t / "app/files").c_str(), 0755);
    ASSERT_TRUE(put(b.cfgPath(), kOwnerCfg));
    const std::string mario = z64Rom("SUPER MARIO 64", 0x45, 0x30000);
    ASSERT_TRUE(put(b.n64() + "/Super Mario 64 (USA).z64", mario));
    auto r = syncLibrary(b.env(), b.folders(), {});
    ASSERT_EQ((int)Outcome::kSeeded, (int)r.outcome) << r.note;
    std::string cfg = get(b.cfgPath());
    EXPECT_EQ(0u, cfg.find(kOwnerCfg));   // their games and lastPlayed as they were
    EXPECT_EQ(kOwnerCfg, b.backups.at(kPkg));   // the file kept once before the first edit
    // A new ROM copied in: it joins at the next run; the first one's cached MD5 is used.
    const std::string kart = z64Rom("MARIOKART64", 0x45, 0x10000, 3, 4);
    ASSERT_TRUE(put(b.n64() + "/Mario Kart 64 (USA).z64", kart));
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ("1 added, 0 updated, 0 removed", r.note);
    cfg = get(b.cfgPath());
    EXPECT_NE(std::string::npos, cfg.find("[" + md5Of(kart) + "]"));
    // Played in the app (lastPlayed in Nano's section): kept when Nano's name changes.
    cfg += "lastPlayed=1765900001\n";
    ASSERT_TRUE(put(b.cfgPath(), cfg));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/Mario Kart 64 (USA).z64")] = Game{"Mario Kart 64", {}};
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ("0 added, 1 updated, 0 removed", r.note);
    const Section k = section(get(b.cfgPath()), md5Of(kart));
    EXPECT_EQ("Mario Kart 64", cfgValue(k, "goodName"));
    EXPECT_EQ("1765900001", cfgValue(k, "lastPlayed"));
    // The ROM deleted: Nano's section goes, the owner's stay (their files are not here, and not Nano's).
    unlink((b.n64() + "/Mario Kart 64 (USA).z64").c_str());
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ("0 added, 0 updated, 1 removed", r.note);
    cfg = get(b.cfgPath());
    EXPECT_EQ(std::string::npos, cfg.find(md5Of(kart)));
    EXPECT_EQ(0u, cfg.find(kOwnerCfg));
    // A ROM changed in place (another dump under the same name): read again, the old section replaced.
    const std::string mario2 = z64Rom("SUPER MARIO 64", 0x50, 0x30000);
    ASSERT_TRUE(put(b.n64() + "/Super Mario 64 (USA).z64", mario2));
    touchLater(b.n64() + "/Super Mario 64 (USA).z64");
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ("1 added, 0 updated, 1 removed", r.note);
}

TEST(M64Run, NotWhileTheAppRunsOrAGameIsInFront) {
    Box b;
    ASSERT_TRUE(put(b.n64() + "/A.z64", z64Rom("A", 0x45, 0x10000)));
    ASSERT_TRUE(put(b.n64() + "/B.z64", z64Rom("B", 0x45, 0x10000, 5, 6)));
    b.runningPkgs = {kPkg};
    auto r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ((int)Outcome::kLater, (int)r.outcome);
    EXPECT_EQ("running", r.note);
    EXPECT_EQ("", get(b.cfgPath()));
    b.runningPkgs.clear();
    b.stopNow = true;
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ((int)Outcome::kLater, (int)r.outcome);
    EXPECT_EQ(kStopped, r.note);
    EXPECT_EQ("", get(b.cfgPath()));
    b.stopNow = false;
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ("2 added, 0 updated, 0 removed", r.note);
    // A write that fails: tried again later, nothing recorded as written.
    ASSERT_TRUE(put(b.n64() + "/C.z64", z64Rom("C", 0x45, 0x10000, 7, 8)));
    b.failWrite = true;
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ((int)Outcome::kLater, (int)r.outcome);
    EXPECT_EQ("write failed", r.note);
    // The record was saved pending: C is not taken as removed by the app, it is added at the next run.
    b.failWrite = false;
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ("1 added, 0 updated, 0 removed", r.note);
    EXPECT_EQ('W', parseRecord(b.record).at(md5Of(z64Rom("C", 0x45, 0x10000, 7, 8))).state);
}

TEST(M64Run, ALibraryThatIsThereButCannotBeReadIsNeverWrittenOver) {
    Box b;
    mkdir((b.t / "app/files").c_str(), 0755);
    ASSERT_TRUE(put(b.cfgPath(), kOwnerCfg));
    ASSERT_TRUE(put(b.n64() + "/A.z64", z64Rom("A", 0x45, 0x10000)));
    b.failRead = true;   // EIO, a short read through FUSE, a file too big for the reader
    auto r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ((int)Outcome::kLater, (int)r.outcome);
    EXPECT_EQ("romInfoCache.cfg cannot be read", r.note);
    EXPECT_EQ(kOwnerCfg, get(b.cfgPath()));
    EXPECT_EQ(0, b.writes);
    EXPECT_TRUE(b.backups.empty());
    b.failRead = false;
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ("1 added, 0 updated, 0 removed", r.note);
    EXPECT_EQ(0u, get(b.cfgPath()).find(kOwnerCfg));
    EXPECT_EQ(kOwnerCfg, b.backups.at(kPkg));
}

TEST(M64Run, StillAsReadTellsAbsentFromUnreadable) {
    nanotest::TempDir t("m64still");
    const std::string p = t / "romInfoCache.cfg";
    auto reads = [](const std::string& f, std::string* out) { *out = get(f); return true; };
    auto fails = [](const std::string&, std::string*) { return false; };
    EXPECT_TRUE(stillAsRead(p, "", fails));    // absent: a new library may be made
    EXPECT_FALSE(stillAsRead(p, "x", reads));  // it was there when read
    ASSERT_TRUE(put(p, kOwnerCfg));
    EXPECT_FALSE(stillAsRead(p, "", fails));   // there and unreadable: never "absent"
    EXPECT_FALSE(stillAsRead(p, "", reads));   // made since it was read
    EXPECT_TRUE(stillAsRead(p, kOwnerCfg, reads));
    EXPECT_FALSE(stillAsRead(p, kOwnerCfg, fails));
    ASSERT_TRUE(put(p, ""));
    EXPECT_TRUE(stillAsRead(p, "", reads));    // there and empty
}

TEST(M64Run, AFileThatCannotBeReadNowKeepsItsGame) {
    Box b;
    const std::string a = z64Rom("A", 0x45, 0x10000);
    const std::string p = b.n64() + "/A.z64";
    ASSERT_TRUE(put(p, a));
    ASSERT_TRUE(put(b.t / "media/a.png", png(4)));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/A.z64")] = Game{"", {b.t / "media/a.png"}};
    auto r = syncLibrary(b.env(), b.folders(), games);
    ASSERT_EQ("1 added, 0 updated, 0 removed", r.note);
    const std::string cfg = get(b.cfgPath());
    // Changed (still being copied) and not readable for a moment: its game, lastPlayed and cover stay.
    touchLater(p);
    b.unreadable.insert(p);
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r.outcome) << r.note;
    EXPECT_EQ(cfg, get(b.cfgPath()));
    EXPECT_EQ(png(4), get(b.t / ("app/files/CoverArt/thimsy_" + md5Of(a) + ".png")));
    b.unreadable.clear();
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r.outcome) << r.note;
}

TEST(M64Run, NanoStoppedBetweenTheLibraryAndItsRecordLosesNothing) {
    Box b;
    const std::string a = z64Rom("A", 0x45, 0x10000);
    ASSERT_TRUE(put(b.n64() + "/A.z64", a));
    ASSERT_TRUE(put(b.t / "media/a.png", png(5)));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/A.z64")] = Game{"", {b.t / "media/a.png"}};
    mkdir((b.t / "app/files").c_str(), 0755);   // the cover is copied before the library is written
    b.dropFinalRecord = true;
    auto r = syncLibrary(b.env(), b.folders(), games);
    ASSERT_EQ("1 added, 0 updated, 0 removed", r.note);
    EXPECT_NE(std::string::npos, b.record.find("\tP\t"));   // only the pending record got saved
    b.dropFinalRecord = false;
    // Next run: the section and the cover are known as Nano's.
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r.outcome) << r.note;
    EXPECT_EQ('W', parseRecord(b.record).at(md5Of(a)).state);
    const std::string cover = b.t / ("app/files/CoverArt/thimsy_" + md5Of(a) + ".png");
    EXPECT_EQ(png(5), get(cover));
    // So when the ROM is deleted, its game and Nano's copy of the cover go.
    unlink((b.n64() + "/A.z64").c_str());
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ("0 added, 0 updated, 1 removed", r.note);
    struct stat st;
    EXPECT_NE(0, stat(cover.c_str(), &st));
}

TEST(M64Run, ACardThatIsOutKeepsItsGamesAndAFileTheAppCannotReadIsLeftAlone) {
    Box b;
    const std::string a = z64Rom("ON CARD", 0x45, 0x10000);
    ASSERT_TRUE(put(b.cardN64() + "/On Card.z64", a));
    auto r = syncLibrary(b.env(), b.folders(), {});
    ASSERT_EQ("1 added, 0 updated, 0 removed", r.note);
    const std::string cache = b.cache;
    b.mountedVols = {"primary"};
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r.outcome) << r.note;
    EXPECT_NE(std::string::npos, get(b.cfgPath()).find(md5Of(a)));
    EXPECT_EQ(cache, b.cache);   // its MD5 kept for when it is back
    // A library file the app would stop reading part way: left alone.
    ASSERT_TRUE(put(b.cfgPath(), std::string(kOwnerCfg) + "garbage line\n"));
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ((int)Outcome::kSkipped, (int)r.outcome);
    EXPECT_EQ(std::string(kOwnerCfg) + "garbage line\n", get(b.cfgPath()));
}

TEST(M64Run, CoversTheAppDownloadedAreKept) {
    Box b;
    const std::string a = z64Rom("A", 0x45, 0x10000);
    ASSERT_TRUE(put(b.n64() + "/A.z64", a));
    auto r = syncLibrary(b.env(), b.folders(), {});   // no cover on the device yet
    ASSERT_EQ((int)Outcome::kSeeded, (int)r.outcome);
    const std::string dest = b.t / ("app/files/CoverArt/thimsy_" + md5Of(a) + ".png");
    // The app's own art download (its scan with "download art") fills the place Nano named.
    mkdir((b.t / "app/files/CoverArt").c_str(), 0755);
    ASSERT_TRUE(put(dest, png(7)));
    ASSERT_TRUE(put(b.t / "media/a.png", png(2)));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/A.z64")] = Game{"", {b.t / "media/a.png"}};
    syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ(png(7), get(dest));
    // Nano's own copy is renewed when its source changes, and goes with its game.
    Box c;
    ASSERT_TRUE(put(c.n64() + "/A.z64", a));
    ASSERT_TRUE(put(c.t / "media/a.png", png(2)));
    games.clear();
    games[gameKey("/storage/emulated/0/ROMs/n64/A.z64")] = Game{"", {c.t / "media/a.png"}};
    syncLibrary(c.env(), c.folders(), games);
    const std::string cdest = c.t / ("app/files/CoverArt/thimsy_" + md5Of(a) + ".png");
    EXPECT_EQ(png(2), get(cdest));
    ASSERT_TRUE(put(c.t / "media/a.png", png(3) + "x"));
    touchLater(c.t / "media/a.png");
    syncLibrary(c.env(), c.folders(), games);
    EXPECT_EQ(png(3) + "x", get(cdest));
    unlink((c.n64() + "/A.z64").c_str());
    syncLibrary(c.env(), c.folders(), games);
    struct stat st;
    EXPECT_NE(0, stat(cdest.c_str(), &st));
}

// ---- the review of PR 160 (2026-12-23) ----

namespace {

// The library without these games, as the app saves it after its "Remove from library".
std::string without(const std::string& text, const std::set<std::string>& md5s) {
    std::vector<Section> s, left;
    std::string why;
    EXPECT_TRUE(parseCfg(text, &s, &why)) << why;
    for (const auto& x : s)
        if (!md5s.count(x.name)) left.push_back(x);
    return cfgText(left);
}

bool never(const Section&) { return false; }

}  // namespace

TEST(M64Scan, ADamagedRomInAZipIsLeftToTheApp) {
    nanotest::TempDir t("m64crc");
    const std::string one = z64Rom("ONE", 0x45, 0x3000), two = z64Rom("TWO", 0x45, 0x3000, 1, 2);
    nanotest::ZipMember bad = member("Two.z64", two, 8);
    bad.fakeCrc = true;
    bad.crc = 0x12345678;
    ASSERT_TRUE(put(t / "bad.zip", zipOf({bad})));
    EXPECT_EQ('U', scanOf(t / "bad.zip").kind);
    // The good one before it is listed.
    ASSERT_TRUE(put(t / "half.zip", zipOf({member("One.z64", one, 8), bad})));
    const Scan half = scanOf(t / "half.zip");
    EXPECT_EQ('z', half.kind);   // what the rest holds is not known
    ASSERT_EQ(1u, half.items.size());
    EXPECT_EQ(md5Of(one), half.items[0].md5);
    // Another size than the zip's directory gives.
    std::string size = zipOf({member("One.z64", one, 0)});
    const size_t eocd = size.size() - 22;
    const uint32_t cdOff = (uint8_t)size[eocd + 16] | (uint8_t)size[eocd + 17] << 8 | (uint8_t)size[eocd + 18] << 16 |
                           (uint32_t)(uint8_t)size[eocd + 19] << 24;
    size[cdOff + 24] ^= 1;
    ASSERT_TRUE(put(t / "size.zip", size));
    EXPECT_EQ('U', scanOf(t / "size.zip").kind);
}

TEST(M64Scan, AFileTooBigForAGameIsNotReadToItsEnd) {
    nanotest::TempDir t("m64big");
    ASSERT_TRUE(put(t / "huge.z64", z64Rom("HUGE", 0x45, 0x2000)));
    ASSERT_EQ(0, truncate((t / "huge.z64").c_str(), (128 << 20) + 1));   // a sparse file
    int calls = 0;   // asked before each read of a ROM
    Scan s;
    EXPECT_TRUE(scanFile(t / "huge.z64", [&] { calls++; return false; }, &s));
    EXPECT_EQ('U', s.kind);
    EXPECT_TRUE(s.items.empty());
    EXPECT_EQ(0, calls);
}

TEST(M64Scan, ZippedNamesTheAppWouldReadAsAnotherAreLeftToIt) {
    nanotest::TempDir t("m64names");
    const std::string one = z64Rom("ONE", 0x45, 0x3000);
    // The last one's line break would add lines to romInfoCache.cfg, and the app would lose what comes after.
    const nanotest::ZipMember space = member(" One.z64", one, 0), old = member("Pok\x82mon.z64", one, 0),
                              lines = member("Game\n[X].z64", one, 0);
    ASSERT_TRUE(put(t / "names.zip", zipOf({space, old, lines})));
    EXPECT_EQ('U', scanOf(t / "names.zip").kind);
    ASSERT_TRUE(put(t / "one.zip", zipOf({space, old, lines, member("Pok\xC3\xA9mon.z64", one, 0)})));
    const Scan s = scanOf(t / "one.zip");
    EXPECT_EQ('Z', s.kind);
    ASSERT_EQ(1u, s.items.size());
    EXPECT_EQ("Pok\xC3\xA9mon.z64", s.items[0].entry);
}

TEST(M64Cache, AnEntryNameWithALineBreakIsReadAgain) {
    // Written by a build before review54: the name would add lines to romInfoCache.cfg.
    CacheEntry zip;
    zip.size = 100;
    zip.mtime = 5;
    zip.scan.kind = 'Z';
    Item it;
    it.entry = "Game.z64";
    it.md5 = "03AF8F67EE32C964EEEAFE75647A85D2";
    it.header.crc = "E4928616 B520CB65";
    it.header.valid = true;
    zip.scan.items.push_back(it);
    Cache c;
    c["/a/good.zip"] = zip;
    zip.scan.items[0].entry = "Game\n[X].z64";
    c["/a/old.zip"] = zip;
    const Cache back = parseCache(cacheText(c));
    EXPECT_EQ(1u, back.size());
    EXPECT_EQ(1u, back.count("/a/good.zip"));
}

TEST(M64Merge, WhatAnEarlierBuildRecordedIsStillKnown) {
    // Nano's record as a build before this one wrote it. A changed format or fingerprint (its hash, the keys in
    // it) would make every one of Nano's games the app's for good and bring back the ones the user removed.
    const std::string nanos = "0123456789ABCDEF0123456789ABCDEF", removed = "FEDCBA9876543210FEDCBA9876543210";
    const std::string text = "[" + nanos + "]\n"
                             "goodName=Super Mario 64\n"
                             "baseName=Super Mario 64\n"
                             "romPathUri=content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fn64/document/"
                             "primary%3AROMs%2Fn64%2FSuper%20Mario%2064.z64\n"
                             "artPath=/data/user/0/org.mupen64plusae.v3.fzurita/files/CoverArt/thimsy_" + nanos + ".png\n"
                             "crc=12345678 9ABCDEF0\n"
                             "headerName=SUPER MARIO 64\n"
                             "countryCode=0\n"
                             "lastPlayed=1765900000\n";
    // The fingerprint worked out apart from the code, in Python.
    const std::string record = nanos + "\tW\tc7e7b213888bf6ee\tthimsy_" + nanos + ".png\t/media/a.png|1|2\n" +
                               removed + "\tX\t\t\t\n";
    EXPECT_EQ(record, recordText(parseRecord(record)));
    Want w = want(z64Rom("SUPER MARIO 64", 0x45, 0x2000), "Super Mario 64.z64", "Mario 64");
    w.md5 = nanos;
    w.artName = "thimsy_" + nanos + ".png";
    Want out = want(z64Rom("GAME B", 0x50, 0x2000, 1, 2), "B.z64");
    out.md5 = removed;
    const MergeOut m = merge(text, false, {w, out}, parseRecord(record), never, kArt);
    EXPECT_EQ(1, m.updated);   // still Nano's: its new title is taken
    EXPECT_EQ(0, m.added);     // still removed
    EXPECT_EQ("Mario 64", cfgValue(section(m.text, nanos), "goodName"));
    EXPECT_EQ("1765900000", cfgValue(section(m.text, nanos), "lastPlayed"));
}

TEST(M64Merge, AGameOfTheAppsOwnTheUserRemovedStaysOut) {
    Want w = want(z64Rom("TELO", 0x45, 0x2000), "Telocation Gemini.n64");
    w.md5 = "03AF8F67EE32C964EEEAFE75647A85D2";   // listed by the app's own scan
    const MergeOut m = merge(kOwnerCfg, false, {w}, Record(), never, kArt);
    ASSERT_EQ('A', m.record.at(w.md5).state);
    const Record saved = parseRecord(recordText(m.record));
    const std::string removed = without(kOwnerCfg, {w.md5});
    const MergeOut r = merge(removed, false, {w}, saved, never, kArt);
    EXPECT_EQ(removed, r.text);
    EXPECT_EQ(0, r.added);
    EXPECT_EQ('X', r.record.at(w.md5).state);
    // With its file gone too there is nothing to keep out.
    EXPECT_TRUE(merge(removed, false, {}, saved, never, kArt).record.empty());
}

TEST(M64Merge, SeveralGamesRemovedTwiceStayRemoved) {
    const Want wa = want(z64Rom("GAME A", 0x45, 0x2000), "A.z64"), wb = want(z64Rom("GAME B", 0x50, 0x2000, 1, 2), "B.z64"),
               wc = want(z64Rom("GAME C", 0x4a, 0x2000, 3, 4), "C.z64");
    const MergeOut m = merge(kOwnerCfg, false, {wa, wb, wc}, Record(), never, kArt);
    const MergeOut back = merge(without(m.text, {wa.md5, wb.md5}), false, {wa, wb, wc}, m.record, never, kArt);
    ASSERT_EQ(2, back.added);   // once: it may have been the app
    const Record saved = parseRecord(recordText(back.record));
    EXPECT_TRUE(saved.at(wa.md5).again);
    EXPECT_FALSE(saved.at(wc.md5).again);
    const std::string removed = without(back.text, {wa.md5, wb.md5});
    const MergeOut r = merge(removed, false, {wa, wb, wc}, saved, never, kArt);
    EXPECT_EQ(removed, r.text);
    EXPECT_FALSE(r.reset);
    EXPECT_EQ('X', r.record.at(wa.md5).state);
    EXPECT_EQ('X', r.record.at(wb.md5).state);
    // Every one gone (the app's "clear gallery"): added again, however often.
    const MergeOut all = merge(kOwnerCfg, false, {wa, wb, wc}, saved, never, kArt);
    EXPECT_EQ(3, all.added);
}

TEST(M64Merge, ACoverALaterSectionOfTheSameGameNamesStays) {
    const Want w = want(z64Rom("GAME A", 0x45, 0x2000), "A.z64");
    MergeOut m = merge("", true, {w}, Record(), never, kArt);
    m.record[w.md5].artSig = "/media/a.png|1|2";
    std::string first = m.text;
    const std::string art = "artPath=" + kArt + "/" + w.artName;
    first.replace(first.find(art), art.size(), "artPath=" + kArt + "/Game A.png");
    const std::string both = first + m.text;   // the game twice: the app reads the last, with Nano's cover
    const MergeOut r = merge(both, false, {w}, m.record, never, kArt);
    EXPECT_EQ(both, r.text);
    EXPECT_TRUE(r.artGone.empty());
}

TEST(M64Merge, TheSameFileUnderAnotherGrantIsNotAddedTwice) {
    // The app was given ROMs, Nano gives it ROMs/n64; a zipped .v64's MD5 differs between the two.
    Want w = want(z64Rom("GAME A", 0x45, 0x2000), "x");
    w.romPathUri = "Game A.v64";
    w.zipPathUri = documentUri(Folder{"primary", "ROMs/n64"}, "Game A.zip");
    const std::string theirs = "[11111111111111111111111111111111]\ngoodName=Game A\nromPathUri=Game A.v64\nzipPathUri=" +
                               documentUri(Folder{"primary", "ROMs"}, "n64/Game A.zip") + "\n";
    const MergeOut r = merge(theirs, false, {w}, Record(), never, kArt);
    EXPECT_EQ(theirs, r.text);
    w.romPathUri = "Game B.v64";   // another ROM of that zip
    EXPECT_EQ(1, merge(theirs, false, {w}, Record(), never, kArt).added);
}

TEST(M64Run, TheAppStartedWhileACoverIsCopiedKeepsItsLibrary) {
    Box b;
    const std::string a = z64Rom("A", 0x45, 0x10000);
    mkdir((b.t / "app/files").c_str(), 0755);
    ASSERT_TRUE(put(b.cfgPath(), kOwnerCfg));
    ASSERT_TRUE(put(b.n64() + "/A.z64", a));
    ASSERT_TRUE(put(b.t / "media/a.png", png(4)));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/A.z64")] = Game{"", {b.t / "media/a.png"}};
    LibEnv e = b.env();
    const auto writeArt = e.writeArt;
    e.writeArt = [&](const std::string& p, const std::string& bytes) {
        b.runningPkgs.insert(kPkg);
        return writeArt(p, bytes);
    };
    auto r = syncLibrary(e, b.folders(), games);
    EXPECT_EQ((int)Outcome::kLater, (int)r.outcome);
    EXPECT_EQ("running", r.note);
    EXPECT_EQ(0, b.writes);
    EXPECT_EQ(kOwnerCfg, get(b.cfgPath()));
    // Closed: the game joins, and the cover copied before is known as Nano's.
    b.runningPkgs.clear();
    r = syncLibrary(b.env(), b.folders(), games);
    EXPECT_EQ("1 added, 0 updated, 0 removed", r.note);
    EXPECT_FALSE(parseRecord(b.record).at(md5Of(a)).artSig.empty());
}

TEST(M64Run, AGameLostToTheAppStartingDuringTheWriteIsAddedAgain) {
    Box b;
    const std::string a = z64Rom("A", 0x45, 0x10000);
    mkdir((b.t / "app/files").c_str(), 0755);
    ASSERT_TRUE(put(b.cfgPath(), kOwnerCfg));
    ASSERT_TRUE(put(b.n64() + "/A.z64", a));
    LibEnv e = b.env();
    const auto writeApp = e.writeApp;
    e.writeApp = [&](const std::string& p, const std::string& original, const std::string& text) {
        b.runningPkgs.insert(kPkg);
        return writeApp(p, original, text);
    };
    auto r = syncLibrary(e, b.folders(), {});
    EXPECT_EQ((int)Outcome::kLater, (int)r.outcome);
    EXPECT_EQ(1, b.writes);
    ASSERT_TRUE(put(b.cfgPath(), kOwnerCfg));   // the app saves the list it had read before
    b.runningPkgs.clear();
    r = syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ("1 added, 0 updated, 0 removed", r.note);   // one game missing, but not removed by the user
}

TEST(M64Run, AGameRemovedAfterAnUpdateThatFailedStaysRemoved) {
    Box b;
    const std::string a = z64Rom("A", 0x45, 0x10000);
    mkdir((b.t / "app/files").c_str(), 0755);
    ASSERT_TRUE(put(b.cfgPath(), kOwnerCfg));
    ASSERT_TRUE(put(b.n64() + "/A.z64", a));
    ASSERT_EQ((int)Outcome::kSeeded, (int)syncLibrary(b.env(), b.folders(), {}).outcome);
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/A.z64")] = Game{"Game A", {}};
    b.failWrite = true;
    EXPECT_EQ("write failed", syncLibrary(b.env(), b.folders(), games).note);
    EXPECT_EQ('U', parseRecord(b.record).at(md5Of(a)).state);
    b.failWrite = false;
    ASSERT_TRUE(put(b.cfgPath(), kOwnerCfg));   // removed in the app
    EXPECT_EQ((int)Outcome::kUnchanged, (int)syncLibrary(b.env(), b.folders(), games).outcome);
    EXPECT_EQ(kOwnerCfg, get(b.cfgPath()));
    EXPECT_EQ('X', parseRecord(b.record).at(md5Of(a)).state);
}

TEST(M64Run, AGameWhoseRemovalFailedGoesAtTheNextRun) {
    Box b;
    const std::string a = z64Rom("A", 0x45, 0x10000);
    ASSERT_TRUE(put(b.n64() + "/A.z64", a));
    ASSERT_TRUE(put(b.t / "media/a.png", png(4)));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/A.z64")] = Game{"", {b.t / "media/a.png"}};
    ASSERT_EQ("1 added, 0 updated, 0 removed", syncLibrary(b.env(), b.folders(), games).note);
    const std::string cover = b.t / ("app/files/CoverArt/thimsy_" + md5Of(a) + ".png");
    ASSERT_EQ(png(4), get(cover));
    ASSERT_EQ(0, unlink((b.n64() + "/A.z64").c_str()));
    b.failWrite = true;
    EXPECT_EQ("write failed", syncLibrary(b.env(), b.folders(), games).note);
    EXPECT_EQ(png(4), get(cover));   // still listed, so still with its cover
    // The section is still known as Nano's: else the deleted game would stay in the app's list for good.
    b.failWrite = false;
    EXPECT_EQ("0 added, 0 updated, 1 removed", syncLibrary(b.env(), b.folders(), games).note);
    EXPECT_EQ("", get(b.cfgPath()));
    EXPECT_EQ("", get(cover));
}

TEST(M64Run, AFolderThatCannotBeOpenedKeepsItsGames) {
    Box b;
    ASSERT_TRUE(put(b.n64() + "/A.z64", z64Rom("A", 0x45, 0x10000)));
    ASSERT_EQ("1 added, 0 updated, 0 removed", syncLibrary(b.env(), b.folders(), {}).note);
    const std::string cfg = get(b.cfgPath()), cache = b.cache;
    // A link to itself: it is there and opens for nobody, root neither.
    ASSERT_EQ(0, rename(b.n64().c_str(), (b.t / "away").c_str()));
    ASSERT_EQ(0, symlink("n64", b.n64().c_str()));
    EXPECT_EQ((int)Outcome::kUnchanged, (int)syncLibrary(b.env(), b.folders(), {}).outcome);
    EXPECT_EQ(cfg, get(b.cfgPath()));
    EXPECT_EQ(cache, b.cache);   // what its files hold is not read again when it opens
    // Deleted: its game goes.
    ASSERT_EQ(0, unlink(b.n64().c_str()));
    EXPECT_EQ("0 added, 0 updated, 1 removed", syncLibrary(b.env(), b.folders(), {}).note);
}

TEST(M64Run, ACardThatShowsNothingForAMomentKeepsItsGames) {
    // Its own mount is up (mounted says so), the folder apps see is empty, then not there at all.
    Box b;
    ASSERT_TRUE(put(b.cardN64() + "/On Card.z64", z64Rom("ON CARD", 0x45, 0x10000)));
    ASSERT_EQ("1 added, 0 updated, 0 removed", syncLibrary(b.env(), b.folders(), {}).note);
    const std::string cfg = get(b.cfgPath()), cache = b.cache;
    ASSERT_EQ(0, rename((b.t / "card").c_str(), (b.t / "out").c_str()));
    for (const bool empty : {true, false}) {
        ASSERT_EQ(0, empty ? mkdir((b.t / "card").c_str(), 0755) : rmdir((b.t / "card").c_str()));
        EXPECT_EQ((int)Outcome::kUnchanged, (int)syncLibrary(b.env(), b.folders(), {}).outcome) << empty;
        EXPECT_EQ(cfg, get(b.cfgPath())) << empty;
        EXPECT_EQ(cache, b.cache) << empty;
    }
    // The card shows its files, and the folder is not among them: deleted.
    ASSERT_EQ(0, mkdir((b.t / "card").c_str(), 0755));
    ASSERT_EQ(0, mkdir((b.t / "card/Music").c_str(), 0755));
    EXPECT_EQ("0 added, 0 updated, 1 removed", syncLibrary(b.env(), b.folders(), {}).note);
}

TEST(M64Run, AZipThatCannotBeReadAnyMoreKeepsItsGame) {
    Box b;
    const std::string zip = zipOf({member("A.z64", z64Rom("A", 0x45, 0x10000), 0)});
    ASSERT_TRUE(put(b.n64() + "/A.zip", zip));
    ASSERT_EQ("1 added, 0 updated, 0 removed", syncLibrary(b.env(), b.folders(), {}).note);
    const std::string cfg = get(b.cfgPath());
    ASSERT_TRUE(put(b.n64() + "/A.zip", zip.substr(0, zip.size() - 30)));   // cut short: still being copied
    EXPECT_EQ((int)Outcome::kUnchanged, (int)syncLibrary(b.env(), b.folders(), {}).outcome);
    EXPECT_EQ(cfg, get(b.cfgPath()));
}

TEST(M64Run, AZipWithADamagedRomKeepsTheGamesListedFromIt) {
    Box b;
    const std::string one = z64Rom("ONE", 0x45, 0x10000), two = z64Rom("TWO", 0x45, 0x10000, 1, 2);
    const std::string path = b.n64() + "/Set.zip";
    ASSERT_TRUE(put(path, zipOf({member("One (USA).z64", one, 0), member("Two (USA).z64", two, 0)})));
    ASSERT_EQ("2 added, 0 updated, 0 removed", syncLibrary(b.env(), b.folders(), {}).note);
    ASSERT_TRUE(put(b.cfgPath(), get(b.cfgPath()) + "lastPlayed=1765900000\n"));   // the last section's
    ASSERT_EQ("1765900000", cfgValue(section(get(b.cfgPath()), md5Of(two)), "lastPlayed"));
    // Copied again, and its second ROM came out damaged: the game stays in the list with what the app added.
    nanotest::ZipMember bad = member("Two (USA).z64", two, 0);
    bad.fakeCrc = true;
    bad.crc = 0x12345678;
    ASSERT_TRUE(put(path, zipOf({member("One (USA).z64", one, 0), bad})));
    touchLater(path);
    for (int run = 0; run < 2; run++) {   // read, then from Nano's cache
        syncLibrary(b.env(), b.folders(), {});
        const std::string cfg = get(b.cfgPath());
        EXPECT_EQ("1765900000", cfgValue(section(cfg, md5Of(two)), "lastPlayed")) << run;
        EXPECT_EQ(md5Of(one), section(cfg, md5Of(one)).name) << run;
    }
    // A whole zip without it: its game goes.
    ASSERT_TRUE(put(path, zipOf({member("One (USA).z64", one, 0)})));
    syncLibrary(b.env(), b.folders(), {});
    EXPECT_EQ("", section(get(b.cfgPath()), md5Of(two)).name);
}

TEST(M64Run, ACoverPutOverNanosCopyIsKept) {
    const std::string a = z64Rom("A", 0x45, 0x10000), mine = png(9) + "mine";
    for (const bool runBetween : {true, false}) {
        Box b;
        ASSERT_TRUE(put(b.n64() + "/A.z64", a));
        ASSERT_TRUE(put(b.t / "media/a.png", png(2)));
        std::map<std::string, Game> games;
        games[gameKey("/storage/emulated/0/ROMs/n64/A.z64")] = Game{"", {b.t / "media/a.png"}};
        syncLibrary(b.env(), b.folders(), games);
        const std::string dest = b.t / ("app/files/CoverArt/thimsy_" + md5Of(a) + ".png");
        ASSERT_EQ(png(2), get(dest));
        ASSERT_TRUE(put(dest, mine));   // the app's download, or the user's own picture
        if (runBetween) {
            ASSERT_TRUE(put(b.t / "media/a.png", png(3) + "x"));   // Nano's source is new: not copied over it
            touchLater(b.t / "media/a.png");
            syncLibrary(b.env(), b.folders(), games);
            EXPECT_EQ(mine, get(dest));
        }
        unlink((b.n64() + "/A.z64").c_str());   // the game goes, the picture stays
        EXPECT_EQ("0 added, 0 updated, 1 removed", syncLibrary(b.env(), b.folders(), games).note);
        EXPECT_EQ(mine, get(dest)) << runBetween;
    }
}

TEST(M64Run, ACopyOfAGameDoesNotMoveItsSaveFolder) {
    const std::string rom = z64Rom("TWICE", 0x45, 0x10000);
    const std::string zip = zipOf({member("Twice (USA).z64", rom, 8)});
    // Both new: the ROM file, which Nano starts directly (region 0), though the zip comes first by name.
    Box both;
    ASSERT_TRUE(put(both.n64() + "/A.zip", zip));
    ASSERT_TRUE(put(both.n64() + "/B.z64", rom));
    EXPECT_EQ("1 added, 0 updated, 0 removed", syncLibrary(both.env(), both.folders(), {}).note);
    Section s = section(get(both.cfgPath()), md5Of(rom));
    EXPECT_EQ("0", cfgValue(s, "countryCode"));
    EXPECT_EQ("", cfgValue(s, "zipPathUri"));
    EXPECT_EQ("B", cfgValue(s, "goodName"));
    // A copy added later, before or after it by name: the section stays as it is.
    Box romFirst;
    ASSERT_TRUE(put(romFirst.n64() + "/B.z64", rom));
    syncLibrary(romFirst.env(), romFirst.folders(), {});
    ASSERT_TRUE(put(romFirst.n64() + "/A.zip", zip));
    EXPECT_EQ((int)Outcome::kUnchanged, (int)syncLibrary(romFirst.env(), romFirst.folders(), {}).outcome);
    Box zipFirst;
    ASSERT_TRUE(put(zipFirst.n64() + "/C.zip", zip));
    syncLibrary(zipFirst.env(), zipFirst.folders(), {});
    ASSERT_TRUE(put(zipFirst.n64() + "/B.z64", rom));
    EXPECT_EQ((int)Outcome::kUnchanged, (int)syncLibrary(zipFirst.env(), zipFirst.folders(), {}).outcome);
    s = section(get(zipFirst.cfgPath()), md5Of(rom));
    EXPECT_EQ("69", cfgValue(s, "countryCode"));
}

TEST(M64Run, AGameWithNoHeaderNameKeepsItsSaveFolderWhenItsTitleChanges) {
    // The app names the folder by the section's headerName, or by its goodName when there is none.
    Box b;
    const std::string rom = z64Rom("", 0x45, 0x10000), md5 = md5Of(rom);
    auto folder = [&] { return gameDataName(launchHeaderName(get(b.cfgPath()), md5, ""), 0, md5); };
    ASSERT_TRUE(put(b.n64() + "/Homebrew (World).z64", rom));
    ASSERT_EQ("1 added, 0 updated, 0 removed", syncLibrary(b.env(), b.folders(), {}).note);
    EXPECT_EQ("Homebrew (World) (Demo) " + md5, folder());
    std::map<std::string, Game> games;
    Game& game = games[gameKey("/storage/emulated/0/ROMs/n64/Homebrew (World).z64")];
    game.title = "My Homebrew";   // scraped later
    ASSERT_EQ("0 added, 1 updated, 0 removed", syncLibrary(b.env(), b.folders(), games).note);
    EXPECT_EQ("My Homebrew", cfgValue(section(get(b.cfgPath()), md5), "goodName"));
    EXPECT_EQ("Homebrew (World) (Demo) " + md5, folder());
    // Listed by a build that wrote no headerName for it: the folder in use is the goodName's.
    std::string old = get(b.cfgPath());
    const std::string line = "headerName=Homebrew (World)\n";
    ASSERT_NE(std::string::npos, old.find(line));
    old.erase(old.find(line), line.size());
    ASSERT_TRUE(put(b.cfgPath(), old));
    Record rec = parseRecord(b.record);
    rec[md5].fp = fingerprint(section(old, md5));
    b.record = recordText(rec);
    EXPECT_EQ("My Homebrew (Demo) " + md5, folder());
    game.title = "Another Title";
    ASSERT_EQ("0 added, 1 updated, 0 removed", syncLibrary(b.env(), b.folders(), games).note);
    EXPECT_EQ("Another Title", cfgValue(section(get(b.cfgPath()), md5), "goodName"));
    EXPECT_EQ("My Homebrew (Demo) " + md5, folder());
}

TEST(M64Run, TheRomsOfOneZipAreNamedEachByItsOwnName) {
    Box b;
    const std::string one = z64Rom("ONE", 0x45, 0x10000), two = z64Rom("TWO", 0x45, 0x10000, 1, 2);
    ASSERT_TRUE(put(b.n64() + "/Set.zip", zipOf({member("One (USA).z64", one, 8), member("Two (USA).z64", two, 8)})));
    ASSERT_TRUE(put(b.n64() + "/Three.zip", zipOf({member("x.z64", z64Rom("THREE", 0x45, 0x10000, 3, 4), 8)})));
    std::map<std::string, Game> games;
    games[gameKey("/storage/emulated/0/ROMs/n64/Set.zip")] = Game{"The Set", {}};
    games[gameKey("/storage/emulated/0/ROMs/n64/Three.zip")] = Game{"Game Three", {}};
    EXPECT_EQ("3 added, 0 updated, 0 removed", syncLibrary(b.env(), b.folders(), games).note);
    const std::string cfg = get(b.cfgPath());
    EXPECT_EQ("One (USA)", cfgValue(section(cfg, md5Of(one)), "goodName"));
    EXPECT_EQ("Two (USA)", cfgValue(section(cfg, md5Of(two)), "goodName"));
    EXPECT_EQ("Game Three", cfgValue(section(cfg, md5Of(z64Rom("THREE", 0x45, 0x10000, 3, 4))), "goodName"));
}
