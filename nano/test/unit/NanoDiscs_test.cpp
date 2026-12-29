// NanoDiscs: an .m3u playlist's discs, RetroArch's disc index file (.ldci) and Nano's own record of
// the disc each playlist last started on.

#include <gtest/gtest.h>

#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <zlib.h>

#include <algorithm>
#include <string>
#include <vector>

#include "NanoDiscs.h"
#include "NanoJson.h"
#include "nano_test_fs.h"

using namespace android;

namespace {

bool writeFile(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return fclose(f) == 0 && ok;
}

std::string readFile(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

// A state as RetroArch writes it (RZIP): the header and the content in zlib chunks of chunkSize bytes.
std::string rzip(const std::string& content, size_t chunkSize = 131072) {
    auto le = [](std::string* s, unsigned long long v, int bytes) {
        for (int i = 0; i < bytes; i++) s->push_back((char)((v >> (8 * i)) & 0xff));
    };
    std::string out("#RZIPv\x01#", 8);
    le(&out, chunkSize, 4);
    le(&out, content.size(), 8);
    for (size_t pos = 0; pos < content.size(); pos += chunkSize) {
        const size_t n = std::min(chunkSize, content.size() - pos);
        std::string z(compressBound((uLong)n), '\0');
        uLongf zl = (uLongf)z.size();
        compress2((Bytef*)&z[0], &zl, (const Bytef*)content.data() + pos, (uLong)n, 6);
        le(&out, zl, 4);
        out.append(z.data(), zl);
    }
    return out;
}

// A core's state in miniature: a header, the path strings given (NUL ended, as a core stores them) at
// the offsets given, and padding that does not compress to nothing.
std::string fakeState(const std::vector<std::pair<size_t, std::string>>& strings, size_t size = 600000) {
    std::string s(size, '\0');
    unsigned x = 12345;
    for (size_t i = 0; i < size; i++) { x = x * 1103515245u + 12345u; if ((x >> 16) % 7 == 0) s[i] = (char)(x >> 20); }
    for (const auto& p : strings) {
        for (size_t i = 0; i < p.second.size(); i++) s[p.first + i] = p.second[i];
        s[p.first + p.second.size()] = '\0';
        if (p.first > 0) s[p.first - 1] = '\0';
    }
    return s;
}

const char* kFolder = "/storage/0000-0001/Roms/Sony Playstation/FF7/";
std::vector<nanodiscs::Disc> ff7() {
    return nanodiscs::parsePlaylist("FF7 (Disc 1).chd\nFF7 (Disc 2).chd\nFF7 (Disc 3).chd\n",
                                    "/sdcard/Roms/Sony Playstation/FF7/FF7.m3u");
}
std::string discFile(int n) { return std::string(kFolder) + "FF7 (Disc " + std::to_string(n) + ").chd"; }

std::vector<std::string> paths(const std::vector<nanodiscs::Disc>& discs) {
    std::vector<std::string> out;
    for (const auto& d : discs) out.push_back(d.path);
    return out;
}

}  // namespace

TEST(Discs, PlaylistByExtension) {
    EXPECT_TRUE(nanodiscs::isPlaylist("/sdcard/ROMs/psx/FF7.m3u"));
    EXPECT_TRUE(nanodiscs::isPlaylist("/sdcard/ROMs/psx/FF7.M3U8"));
    EXPECT_FALSE(nanodiscs::isPlaylist("/sdcard/ROMs/psx/FF7.cue"));
    EXPECT_FALSE(nanodiscs::isPlaylist("/sdcard/ROMs/m3u.d/FF7"));
    EXPECT_FALSE(nanodiscs::isPlaylist(""));
}

TEST(Discs, ExtensionListsAcceptTheFile) {
    EXPECT_TRUE(nanodiscs::extsAccept(".cue,.chd,.m3u", "/x/Game.m3u"));
    EXPECT_TRUE(nanodiscs::extsAccept("cue, M3U ,chd", "/x/Game.m3u"));
    EXPECT_FALSE(nanodiscs::extsAccept(".cue,.chd,.m3u", "/x/Game.m3u8"));   // m3u8 is its own extension
    EXPECT_FALSE(nanodiscs::extsAccept(".bin,.ccd,.chd,.cue,.iso", "/x/Game.m3u"));   // the Opera core
    EXPECT_FALSE(nanodiscs::extsAccept("", "/x/Game.m3u"));
    EXPECT_FALSE(nanodiscs::extsAccept(".m3u", "/x/m3u"));
}

TEST(Discs, ParsesEveryKindOfLine) {
    const std::string text =
        "\xEF\xBB\xBF" "Final Fantasy VII (Disc 1).chd\r\n"
        "\r\n"
        "#EXTM3U\r\n"
        "# a comment\r\n"
        "  ./Final Fantasy VII (Disc 2).chd  \r\n"
        "discs\\Final Fantasy VII (Disc 3).cue\r\n"
        "../shared/Bonus Disc.iso\r\n"
        "/storage/1234-ABCD/psx/Absolute.chd";
    const auto discs = nanodiscs::parsePlaylist(text, "/sdcard/ROMs/psx/Final Fantasy VII.m3u");
    ASSERT_EQ(discs.size(), 5u);
    EXPECT_EQ(paths(discs), (std::vector<std::string>{
                                "/sdcard/ROMs/psx/Final Fantasy VII (Disc 1).chd",
                                "/sdcard/ROMs/psx/Final Fantasy VII (Disc 2).chd",
                                "/sdcard/ROMs/psx/discs/Final Fantasy VII (Disc 3).cue",
                                "/sdcard/ROMs/shared/Bonus Disc.iso",
                                "/storage/1234-ABCD/psx/Absolute.chd",
                            }));
    EXPECT_EQ(discs[0].label, "Final Fantasy VII (Disc 1)");
    EXPECT_EQ(discs[2].label, "Final Fantasy VII (Disc 3)");
    EXPECT_EQ(discs[3].label, "Bonus Disc");
    // RetroArch's cores join the line to the playlist's folder as it is ('\\' turned: no file has such a path).
    EXPECT_EQ(discs[0].corePath, "/sdcard/ROMs/psx/Final Fantasy VII (Disc 1).chd");
    EXPECT_EQ(discs[1].corePath, "/sdcard/ROMs/psx/./Final Fantasy VII (Disc 2).chd");
    EXPECT_EQ(discs[2].corePath, "/sdcard/ROMs/psx/discs/Final Fantasy VII (Disc 3).cue");
    EXPECT_EQ(discs[4].corePath, "/storage/1234-ABCD/psx/Absolute.chd");
}

TEST(Discs, KeepsThePlaylistsPrefix) {
    for (const char* m3u : {"/sdcard/ROMs/psx/G.m3u", "/data/media/0/ROMs/psx/G.m3u",
                            "/storage/1234-ABCD/ROMs/psx/G.m3u", "/mnt/media_rw/1234-ABCD/ROMs/psx/G.m3u"}) {
        SCOPED_TRACE(m3u);
        const std::string folder = std::string(m3u).substr(0, std::string(m3u).rfind('/'));
        const auto discs = nanodiscs::parsePlaylist("G (Disc 1).chd\nG (Disc 2).chd\n", m3u);
        ASSERT_EQ(discs.size(), 2u);
        EXPECT_EQ(discs[1].path, folder + "/G (Disc 2).chd");
    }
}

TEST(Discs, AnEmptyOrOneDiscPlaylist) {
    EXPECT_TRUE(nanodiscs::parsePlaylist("", "/a/G.m3u").empty());
    EXPECT_TRUE(nanodiscs::parsePlaylist("\xEF\xBB\xBF\r\n# only comments\r\n\r\n", "/a/G.m3u").empty());
    EXPECT_EQ(nanodiscs::parsePlaylist("G.chd", "/a/G.m3u").size(), 1u);   // no line end
}

TEST(Discs, ReadsThePlaylistFile) {
    nanotest::TempDir dir("discs");
    ASSERT_FALSE(dir.path().empty());
    ASSERT_TRUE(writeFile(dir / "G.m3u", "G (Disc 1).cue\nG (Disc 2).cue\n"));
    const auto discs = nanodiscs::readPlaylist(dir / "G.m3u");
    ASSERT_EQ(discs.size(), 2u);
    EXPECT_EQ(discs[0].path, dir / "G (Disc 1).cue");
    // Read where Nano reaches it, resolved as the emulator is handed it.
    const auto asApp = nanodiscs::readPlaylist(dir / "G.m3u", "/sdcard/ROMs/psx/G.m3u");
    ASSERT_EQ(asApp.size(), 2u);
    EXPECT_EQ(asApp[1].path, "/sdcard/ROMs/psx/G (Disc 2).cue");
    EXPECT_EQ(asApp[1].corePath, "/sdcard/ROMs/psx/G (Disc 2).cue");
    EXPECT_TRUE(nanodiscs::readPlaylist(dir / "missing.m3u").empty());
    ASSERT_TRUE(writeFile(dir / "G.cue", "G (Disc 1).cue\nG (Disc 2).cue\n"));
    EXPECT_TRUE(nanodiscs::readPlaylist(dir / "G.cue").empty());   // not a playlist
    ASSERT_EQ(mkdir((dir / "Dir.m3u").c_str(), 0700), 0);
    EXPECT_TRUE(nanodiscs::readPlaylist(dir / "Dir.m3u").empty());
}

TEST(Discs, SaveFolderAsRetroArchRedirectsIt) {
    nanodiscs::SaveDir shipped;
    shipped.defaultDir = "/storage/emulated/0/RetroArch/saves";
    nanodiscs::readSaveSettings(
        "savefile_directory = \"/storage/emulated/0/RetroArch/saves\"\n"
        "savefiles_in_content_dir = \"true\"\n"
        "sort_savefiles_enable = \"false\"\n"
        "sort_savefiles_by_content_enable = \"false\"\n",
        &shipped);
    const std::string m3u = "/sdcard/ROMs/psx/Final Fantasy VII.m3u";
    // The shipped retroarch.cfg: the playlist's own folder.
    EXPECT_EQ(nanodiscs::saveFolder(shipped, m3u), "/sdcard/ROMs/psx");
    EXPECT_EQ(nanodiscs::ldciPath(nanodiscs::saveFolder(shipped, m3u), m3u),
              "/sdcard/ROMs/psx/Final Fantasy VII.ldci");

    nanodiscs::SaveDir sorted;
    sorted.defaultDir = "/storage/emulated/0/RetroArch/saves";
    sorted.library = "Beetle PSX HW";
    nanodiscs::readSaveSettings("savefile_directory = \"default\"\nsort_savefiles_by_content_enable = \"true\"\n",
                                &sorted);
    EXPECT_EQ(nanodiscs::saveFolder(sorted, m3u), "/storage/emulated/0/RetroArch/saves/psx/Beetle PSX HW");
    sorted.library.clear();   // sorting by core with no library name: not known
    EXPECT_EQ(nanodiscs::saveFolder(sorted, m3u), "");
    EXPECT_EQ(nanodiscs::ldciPath("", m3u), "");

    nanodiscs::SaveDir plain;
    plain.sortByCore = false;
    plain.savefileDirectory = "/storage/1234-ABCD/RetroArch/saves/";
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "/storage/1234-ABCD/RetroArch/saves");
    plain.savefileDirectory = "";   // empty: the content's folder
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "/sdcard/ROMs/psx");
    plain.savefileDirectory = ":/saves";   // relative to RetroArch itself: not known
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "");
    plain.inContentDir = true;   // saving in the content's folder: whatever the directory says
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "/sdcard/ROMs/psx");
    // Sorted below it: the disc index file was written beside the game, where RetroArch does not read it.
    plain.sortByCore = true;
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "");   // no library name: not known, but beside the game
    EXPECT_TRUE(nanodiscs::besideContent(plain));
    plain.library = "SwanStation";
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "/sdcard/ROMs/psx/SwanStation");
    plain.sortByContent = true;
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "/sdcard/ROMs/psx/psx/SwanStation");
    plain.inContentDir = false;
    plain.savefileDirectory = "";   // empty: the content's folder too
    plain.sortByCore = false;
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "/sdcard/ROMs/psx/psx");
    plain.savefileDirectory = "/saves";
    EXPECT_FALSE(nanodiscs::besideContent(plain));
}

TEST(Discs, DiscIndexFileRoundTrip) {
    const std::string text = nanodiscs::ldciText(1, "/sdcard/ROMs/psx/\"Q\" (Disc 2).chd");
    njson::Value v;
    ASSERT_TRUE(njson::parse(text, &v));
    EXPECT_EQ(v.getInt("image_index", -1), 1);
    EXPECT_EQ(v.getString("image_path"), "/sdcard/ROMs/psx/\"Q\" (Disc 2).chd");
    EXPECT_NE(text.find("\"image_index\": 1,"), std::string::npos);   // an integer, as RetroArch writes it
    EXPECT_EQ(nanodiscs::ldciIndex(text), 1);
    // As RetroArch writes it after a game.
    EXPECT_EQ(nanodiscs::ldciIndex("{\n  \"image_index\": 2,\n  \"image_path\": \"/a/b.cue\"\n}\n"), 2);
    EXPECT_EQ(nanodiscs::ldciIndex("{\"image_path\": \"/a/b.cue\"}"), -1);
    EXPECT_EQ(nanodiscs::ldciIndex("{\"image_index\": -3}"), -1);
    EXPECT_EQ(nanodiscs::ldciIndex("{\"image_index\": \"2\"}"), -1);
    EXPECT_EQ(nanodiscs::ldciIndex("not json"), -1);

    nanotest::TempDir dir("discs");
    ASSERT_TRUE(writeFile(dir / "G.ldci", text));
    EXPECT_EQ(nanodiscs::readLdci(dir / "G.ldci"), 1);
    EXPECT_EQ(nanodiscs::readLdci(dir / "none.ldci"), -1);
    EXPECT_EQ(nanodiscs::readLdci(""), -1);
    // When it was written, for the chooser's first disc.
    long long when = 0;
    struct stat st;
    ASSERT_EQ(stat((dir / "G.ldci").c_str(), &st), 0);
    EXPECT_EQ(nanodiscs::readLdci(dir / "G.ldci", &when), 1);
    EXPECT_EQ(when, (long long)st.st_mtime);
    EXPECT_EQ(nanodiscs::readLdci(dir / "none.ldci", &when), -1);
    EXPECT_EQ(when, -1);
}

TEST(Discs, DiscIndexPathFollowsRetroArchsSpelling) {
    const auto discs = nanodiscs::parsePlaylist("G (Disc 1).chd\nsub/G (Disc 2).chd\n/abs/G (Disc 3).chd\n",
                                                "/sdcard/ROMs/psx/G.m3u");
    ASSERT_EQ(discs.size(), 3u);
    EXPECT_EQ(discs[1].line, "sub/G (Disc 2).chd");
    // No file yet, or one in the same spelling: the path as the core joins it.
    EXPECT_EQ(nanodiscs::ldciImagePath("", discs, 1), "/sdcard/ROMs/psx/sub/G (Disc 2).chd");
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/sdcard/ROMs/psx/G (Disc 1).chd"), discs, 1),
              "/sdcard/ROMs/psx/sub/G (Disc 2).chd");
    // RetroArch named the folder another way after a game: that way.
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/storage/emulated/0/ROMs/psx/G (Disc 1).chd"), discs, 1),
              "/storage/emulated/0/ROMs/psx/sub/G (Disc 2).chd");
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(1, "/storage/emulated/0/ROMs/psx/sub/G (Disc 2).chd"), discs, 0),
              "/storage/emulated/0/ROMs/psx/G (Disc 1).chd");
    // An absolute line is as written; a file naming no disc of these, or no file, changes nothing.
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/storage/emulated/0/ROMs/psx/G (Disc 1).chd"), discs, 2),
              "/abs/G (Disc 3).chd");
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/elsewhere/Other.chd"), discs, 0),
              "/sdcard/ROMs/psx/G (Disc 1).chd");
    EXPECT_EQ(nanodiscs::ldciImagePath("junk", discs, 0), "/sdcard/ROMs/psx/G (Disc 1).chd");
    EXPECT_EQ(nanodiscs::ldciImagePath("", discs, 3), "");
}

TEST(Discs, RecordKeysAreOneForEverySpelling) {
    const std::string k = nanodiscs::recordKey("/data/media/0/ROMs/psx/G.m3u");
    EXPECT_EQ(nanodiscs::recordKey("/sdcard/ROMs/psx/G.m3u"), k);
    EXPECT_EQ(nanodiscs::recordKey("/storage/emulated/0/ROMs/psx/G.m3u"), k);
    EXPECT_EQ(nanodiscs::recordKey("/mnt/media_rw/1234-ABCD/psx/G.m3u"), "/storage/1234-ABCD/psx/G.m3u");
    EXPECT_NE(nanodiscs::recordKey("/storage/1234-ABCD/psx/G.m3u"), k);
}

TEST(Discs, RecordKeepsEachPlaylistsDisc) {
    std::string rec = nanodiscs::withDisc("", "/sdcard/ROMs/psx/A.m3u", 2);
    rec = nanodiscs::withDisc(rec, "/sdcard/ROMs/psx/B.m3u", 1);
    EXPECT_EQ(nanodiscs::recordedDisc(rec, "/data/media/0/ROMs/psx/A.m3u"), 2);
    EXPECT_EQ(nanodiscs::recordedDisc(rec, "/sdcard/ROMs/psx/B.m3u"), 1);
    EXPECT_EQ(nanodiscs::recordedDisc(rec, "/sdcard/ROMs/psx/C.m3u"), -1);
    rec = nanodiscs::withDisc(rec, "/sdcard/ROMs/psx/A.m3u", 0);   // replaced, not added
    EXPECT_EQ(nanodiscs::recordedDisc(rec, "/sdcard/ROMs/psx/A.m3u"), 0);
    njson::Value v;
    ASSERT_TRUE(njson::parse(rec, &v));
    ASSERT_TRUE(v.find("discs") && v.find("discs")->isArray());
    EXPECT_EQ(v.find("discs")->arr.size(), 2u);
    EXPECT_EQ(v.find("discs")->arr.back().getString("m3u"), "/data/media/0/ROMs/psx/A.m3u");   // most recent last
    // A damaged record starts again.
    EXPECT_EQ(nanodiscs::recordedDisc("{not json", "/a/A.m3u"), -1);
    EXPECT_EQ(nanodiscs::recordedDisc(nanodiscs::withDisc("{not json", "/a/A.m3u", 3), "/a/A.m3u"), 3);
}

TEST(Discs, RecordIsCapped) {
    std::string rec;
    for (size_t i = 0; i < nanodiscs::kMaxRecords + 5; i++)
        rec = nanodiscs::withDisc(rec, "/a/G" + std::to_string(i) + ".m3u", 1);
    njson::Value v;
    ASSERT_TRUE(njson::parse(rec, &v));
    EXPECT_EQ(v.find("discs")->arr.size(), nanodiscs::kMaxRecords);
    EXPECT_EQ(nanodiscs::recordedDisc(rec, "/a/G0.m3u"), -1);   // the oldest went first
    EXPECT_EQ(nanodiscs::recordedDisc(rec, "/a/G504.m3u"), 1);
}

TEST(Discs, RecordFile) {
    nanotest::TempDir dir("discs");
    const std::string file = dir / "nano_discs.json";
    EXPECT_EQ(nanodiscs::readRecord(file, "/sdcard/ROMs/psx/A.m3u"), -1);
    ASSERT_TRUE(nanodiscs::writeRecord(file, "/sdcard/ROMs/psx/A.m3u", 3));
    ASSERT_TRUE(nanodiscs::writeRecord(file, "/sdcard/ROMs/psx/B.m3u", 1));
    EXPECT_EQ(nanodiscs::readRecord(file, "/storage/emulated/0/ROMs/psx/A.m3u"), 3);
    EXPECT_EQ(nanodiscs::readRecord(file, "/sdcard/ROMs/psx/B.m3u"), 1);
    struct stat st;
    EXPECT_NE(stat((file + ".tmp").c_str(), &st), 0);   // no temporary file left behind
    ASSERT_TRUE(writeFile(file, "garbage"));
    EXPECT_EQ(nanodiscs::readRecord(file, "/sdcard/ROMs/psx/A.m3u"), -1);
    ASSERT_TRUE(nanodiscs::writeRecord(file, "/sdcard/ROMs/psx/A.m3u", 2));
    EXPECT_EQ(nanodiscs::readRecord(file, "/sdcard/ROMs/psx/A.m3u"), 2);
    EXPECT_FALSE(readFile(file).empty());
    EXPECT_FALSE(nanodiscs::writeRecord(dir / "no/such/folder.json", "/a/A.m3u", 1));
}

TEST(Discs, PreselectTheNewerOfRetroArchAndNano) {
    const auto rec = [](int disc, long long time) {
        nanodiscs::Recorded r;
        r.disc = disc;
        r.time = time;
        return r;
    };
    // RetroArch's file written after Nano's record (a disc changed in RetroArch), or at the same time.
    EXPECT_EQ(nanodiscs::preselect(2, 2000, rec(1, 1000), 3), 2);
    EXPECT_EQ(nanodiscs::preselect(2, 1000, rec(1, 1000), 3), 2);
    // Nano's record is newer: a later launch handed the disc to a standalone emulator.
    EXPECT_EQ(nanodiscs::preselect(0, 1000, rec(2, 2000), 3), 2);
    // An entry with no time counts as older; no entry at all leaves RetroArch's.
    EXPECT_EQ(nanodiscs::preselect(2, 1000, rec(1, 0), 3), 2);
    EXPECT_EQ(nanodiscs::preselect(2, 1000, nanodiscs::Recorded(), 3), 2);
    EXPECT_EQ(nanodiscs::preselect(-1, -1, rec(1, 1000), 3), 1);
    // An index past the playlist counts as none.
    EXPECT_EQ(nanodiscs::preselect(5, 3000, rec(1, 1000), 3), 1);
    EXPECT_EQ(nanodiscs::preselect(1, 1000, rec(7, 3000), 3), 1);
    EXPECT_EQ(nanodiscs::preselect(-1, -1, rec(7, 1000), 3), 0);
    EXPECT_EQ(nanodiscs::preselect(-1, -1, nanodiscs::Recorded(), 2), 0);
}

TEST(Discs, RecordKeepsWhenEachDiscWasRecorded) {
    std::string rec = nanodiscs::withDisc("", "/sdcard/ROMs/psx/A.m3u", 2, 1700000000);
    rec = nanodiscs::withDisc(rec, "/sdcard/ROMs/psx/B.m3u", 1);   // no time
    nanodiscs::Recorded a = nanodiscs::recordedEntry(rec, "/data/media/0/ROMs/psx/A.m3u");
    EXPECT_EQ(a.disc, 2);
    EXPECT_EQ(a.time, 1700000000);
    nanodiscs::Recorded b = nanodiscs::recordedEntry(rec, "/sdcard/ROMs/psx/B.m3u");
    EXPECT_EQ(b.disc, 1);
    EXPECT_EQ(b.time, 0);
    EXPECT_EQ(nanodiscs::recordedEntry(rec, "/sdcard/ROMs/psx/C.m3u").disc, -1);
    // The file records the time now.
    nanotest::TempDir dir("discs_time");
    const std::string file = dir / "nano_discs.json";
    const long long before = (long long)time(nullptr);
    ASSERT_TRUE(nanodiscs::writeRecord(file, "/sdcard/ROMs/psx/A.m3u", 1));
    const nanodiscs::Recorded now = nanodiscs::readRecordEntry(file, "/sdcard/ROMs/psx/A.m3u");
    EXPECT_EQ(now.disc, 1);
    EXPECT_GE(now.time, before);
    EXPECT_LE(now.time, (long long)time(nullptr));
    ASSERT_TRUE(nanodiscs::writeRecord(file, "/sdcard/ROMs/psx/A.m3u", 0, 1234));
    EXPECT_EQ(nanodiscs::readRecordEntry(file, "/sdcard/ROMs/psx/A.m3u").time, 1234);
}

// ---- The resume point (auto save state) against the disc chosen ----

TEST(Discs, StateFolderAndPaths) {
    nanodiscs::SaveDir dir;
    dir.defaultDir = "/storage/emulated/0/RetroArch/states";
    dir.sortByCore = false;
    const std::string content = "/sdcard/ROMs/psx/FF7.m3u";
    // The cfg's own values for the state keys; the save keys are not read.
    nanodiscs::readStateSettings("savefile_directory = \"/x\"\nsavestates_in_content_dir = \"true\"\n", &dir);
    EXPECT_TRUE(dir.inContentDir);
    EXPECT_EQ(dir.savefileDirectory, "default");
    EXPECT_EQ(nanodiscs::statePath(nanodiscs::saveFolder(dir, content), content), "/sdcard/ROMs/psx/FF7.state.auto");
    dir = nanodiscs::SaveDir();
    dir.defaultDir = "/storage/emulated/0/RetroArch/states";
    dir.sortByCore = false;
    nanodiscs::readStateSettings("savestate_directory = \"/sdcard/st\"\nsort_savestates_by_content_enable = \"true\"\n", &dir);
    EXPECT_EQ(nanodiscs::statePath(nanodiscs::saveFolder(dir, content), content), "/sdcard/st/psx/FF7.state.auto");
    nanodiscs::readStateSettings("sort_savestates_enable = \"true\"\n", &dir);
    EXPECT_EQ(nanodiscs::saveFolder(dir, content), "");   // sorting by core with no library name: not known
    dir.library = "SwanStation";
    EXPECT_EQ(nanodiscs::statePath(nanodiscs::saveFolder(dir, content), content), "/sdcard/st/psx/SwanStation/FF7.state.auto");
    EXPECT_EQ(nanodiscs::statePath("", content), "");
}

TEST(Discs, StashNamesKeepAutoLast) {
    EXPECT_EQ(nanodiscs::stashPath("/r/FF7.state.auto", 0), "/r/FF7.nano-disc1.state.auto");
    EXPECT_EQ(nanodiscs::stashPath("/r/FF7.state.auto", 2), "/r/FF7.nano-disc3.state.auto");
    EXPECT_EQ(nanodiscs::stashPath("/r/FF7.state.auto", -1), "/r/FF7.nano-prev.state.auto");
    EXPECT_EQ(nanodiscs::stashPath("/r/FF7.state1", 0), "");
}

TEST(Discs, StateDiscFromRecordAndDiscIndexFile) {
    nanodiscs::Recorded r;
    // An entry with no recorded state disc is unknown, whatever the files' times: the owner's FF7 disc 1
    // session was taken for disc 2's by a state newer than the disc index file (the SwanStation core
    // does not keep that file on the disc it runs, so the age proves nothing).
    EXPECT_EQ(nanodiscs::stateDiscOf(r, 1, 5000), -1);
    EXPECT_EQ(nanodiscs::stateDiscOf(r, 0, 5000), -1);
    EXPECT_EQ(nanodiscs::stateDiscOf(r, -1, 5000), -1);
    r.stateDisc = 0;
    r.ldciTime = 1000;
    EXPECT_EQ(nanodiscs::stateDiscOf(r, 1, 1000), 0);    // the file as Nano wrote it (disc 2 launch): the state stands
    EXPECT_EQ(nanodiscs::stateDiscOf(r, 1, 900), 0);
    EXPECT_EQ(nanodiscs::stateDiscOf(r, 2, 1001), 2);    // RetroArch rewrote it: the game ended on disc 3
    EXPECT_EQ(nanodiscs::stateDiscOf(r, -1, 5000), 0);   // unreadable file
    r.ldciTime = 0;                                       // no time noted: nothing to tell a rewrite by
    EXPECT_EQ(nanodiscs::stateDiscOf(r, 2, 5000), 0);
}

TEST(Discs, StateContentOfRzipAndOfOtherFiles) {
    const std::string content = fakeState({{232, "hello"}}, 400000);
    EXPECT_EQ(nanodiscs::stateContent(rzip(content)), content);
    EXPECT_EQ(nanodiscs::stateContent(rzip(content, 4096)), content);   // many small chunks
    EXPECT_EQ(nanodiscs::stateContent(content), content);               // not RZIP: the bytes as they are
    EXPECT_EQ(nanodiscs::stateContent("#RZIPv"), "#RZIPv");             // short: as it is
    EXPECT_EQ(nanodiscs::stateContent(""), "");
    // Corrupt: a chunk that is no zlib stream ends it, with what was good before it.
    std::string bad = rzip(content, 100000);
    bad[24] ^= 0x55; bad[25] ^= 0x55;                                   // the first chunk's stream
    EXPECT_TRUE(nanodiscs::stateContent(bad).size() < content.size());
    // Cut in the middle of a chunk: what inflated so far, and no crash.
    const std::string whole = rzip(content, 100000);
    EXPECT_TRUE(nanodiscs::stateContent(whole.substr(0, whole.size() / 2)).size() <= content.size());
}

TEST(Discs, StateContentIsBounded) {
    // A state far past the scan limit (many chunks of zeros inflate to a lot): never more than the limit.
    const std::string big(3 * nanodiscs::kStateScanBytes, '\0');
    const std::string z = rzip(big, 1u << 20);
    EXPECT_EQ(nanodiscs::stateContent(z).size(), nanodiscs::kStateScanBytes);
    EXPECT_EQ(nanodiscs::stateContent(big).size(), nanodiscs::kStateScanBytes);
    // A chunk claiming a size past the file is read as far as it goes.
    std::string cut = rzip(fakeState({}, 300000), 300000);
    cut[20] = (char)0xff; cut[21] = (char)0xff; cut[22] = (char)0xff; cut[23] = 0x7f;
    EXPECT_TRUE(nanodiscs::stateContent(cut).size() <= nanodiscs::kStateScanBytes);
}

TEST(Discs, StateNamesItsDiscByTheDiscFilePath) {
    const auto discs = ff7();
    // The disc 1 session: the media path and the core's own copy both name disc 1 (the owner's states).
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, discFile(1)}, {4000, discFile(1)}}), discs), 0);
    // The playlist's session: its path first, the disc really run later (the core's own copy).
    const std::string m3u = std::string(kFolder) + "FF7.m3u";
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, m3u}, {5000, discFile(3)}}), discs), 2);
    // The record says disc 2, the state says disc 1: disc 1 (put aside for a pick of 2, fresh start).
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, discFile(1)}}), discs), 0);
    // Another spelling of the folder: the file name settles it.
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{300, "/sdcard/Roms/Sony Playstation/FF7/FF7 (Disc 2).chd"}}), discs), 1);
    // Unknown: the playlist's path alone, nothing path-like, another game's discs, a bare name with no folder.
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, m3u}}), discs), -1);
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({}), discs), -1);
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, "/storage/x/Other Game (Disc 1).chd"}}), discs), -1);
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, "FF7 (Disc 1).chd"}}), discs), -1);
    EXPECT_EQ(nanodiscs::stateContentDisc("", discs), -1);
    // Two discs named: cannot tell.
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, discFile(1)}, {4000, discFile(2)}}), discs), -1);
    // A text that merely ends with a disc's name is no match (the whole name after the last '/').
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, std::string(kFolder) + "old FF7 (Disc 1).chd"}}), discs), -1);
    // Two discs of one file name (the same file twice in a playlist): never a guess.
    const auto twice = nanodiscs::parsePlaylist("a/X.chd\nb/X.chd\n", "/sdcard/g.m3u");
    EXPECT_EQ(nanodiscs::stateContentDisc(fakeState({{232, "/storage/v/a/X.chd"}}), twice), -1);
}

TEST(Discs, StateFileDiscReadsTheFile) {
    nanotest::TempDir dir("discs");
    const auto discs = ff7();
    const std::string f = dir / "FF7.state.auto";
    ASSERT_TRUE(writeFile(f, rzip(fakeState({{232, discFile(2)}}))));
    EXPECT_EQ(nanodiscs::stateFileDisc(f, discs), 1);
    ASSERT_TRUE(writeFile(f, "not a state at all"));                 // short, not RZIP
    EXPECT_EQ(nanodiscs::stateFileDisc(f, discs), -1);
    ASSERT_TRUE(writeFile(f, ""));
    EXPECT_EQ(nanodiscs::stateFileDisc(f, discs), -1);
    EXPECT_EQ(nanodiscs::stateFileDisc(dir / "none.state.auto", discs), -1);
    EXPECT_EQ(nanodiscs::stateFileDisc(f, {}), -1);
    EXPECT_EQ(nanodiscs::stateFileDisc(dir.path(), discs), -1);       // a folder
}

TEST(Discs, StatePlanTable) {
    using S = nanodiscs::StateStep;
    // No resume point: nothing changes (a put aside one of the chosen disc comes back).
    EXPECT_EQ(nanodiscs::planState(false, -1, 1, false), S::None);
    EXPECT_EQ(nanodiscs::planState(false, -1, 1, true), S::RestoreOwn);
    // The same disc resumes; an unknown disc never counts as the same.
    EXPECT_EQ(nanodiscs::planState(true, 1, 1, false), S::Resume);
    EXPECT_EQ(nanodiscs::planState(true, 1, 1, true), S::Resume);
    EXPECT_EQ(nanodiscs::planState(true, -1, 1, false), S::StashThenFresh);
    // Another disc: aside, fresh; or the chosen disc's own comes back.
    EXPECT_EQ(nanodiscs::planState(true, 0, 1, false), S::StashThenFresh);
    EXPECT_EQ(nanodiscs::planState(true, 0, 1, true), S::StashThenRestore);
    EXPECT_EQ(nanodiscs::planState(true, -1, 1, true), S::StashThenRestore);
}

TEST(Discs, SwapStateRenamesAndNeverDeletes) {
    nanotest::TempDir dir("discs");
    const std::string a = dir / "FF7.state.auto";
    const auto exists = [](const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; };
    // The owner's case: disc 1's resume point, disc 2 picked.
    ASSERT_TRUE(writeFile(a, "disc1 state"));
    ASSERT_TRUE(writeFile(a + ".png", "disc1 thumb"));
    nanodiscs::StateSwap s = nanodiscs::swapState(a, 0, 1);
    EXPECT_TRUE(s.ok);
    EXPECT_EQ(s.step, nanodiscs::StateStep::StashThenFresh);
    EXPECT_EQ(s.stashedAs, 0);
    EXPECT_FALSE(exists(a));
    EXPECT_FALSE(exists(a + ".png"));
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto"), "disc1 state");
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto.png"), "disc1 thumb");
    // RetroArch closes and saves disc 2's. Picking disc 2 again resumes it, nothing moves.
    ASSERT_TRUE(writeFile(a, "disc2 state"));
    s = nanodiscs::swapState(a, 1, 1);
    EXPECT_EQ(s.step, nanodiscs::StateStep::Resume);
    EXPECT_EQ(readFile(a), "disc2 state");
    // Picking disc 1 again: disc 2's goes aside, disc 1's comes back.
    s = nanodiscs::swapState(a, 1, 0);
    EXPECT_TRUE(s.ok);
    EXPECT_TRUE(s.restored);
    EXPECT_EQ(readFile(a), "disc1 state");
    EXPECT_EQ(readFile(a + ".png"), "disc1 thumb");
    EXPECT_EQ(readFile(dir / "FF7.nano-disc2.state.auto"), "disc2 state");
    EXPECT_FALSE(exists(dir / "FF7.nano-disc1.state.auto"));
    // An unknown disc: aside as "prev" (an older prev is replaced), never put back.
    s = nanodiscs::swapState(a, -1, 2);
    EXPECT_EQ(s.stashedAs, -1);
    EXPECT_EQ(readFile(dir / "FF7.nano-prev.state.auto"), "disc1 state");
    EXPECT_FALSE(exists(a));
    // No state and none put aside for the chosen disc: nothing happens.
    s = nanodiscs::swapState(a, 2, 2);
    EXPECT_EQ(s.step, nanodiscs::StateStep::None);
    EXPECT_TRUE(s.ok);
    EXPECT_FALSE(exists(a));
    // A put aside state comes back with no current one.
    s = nanodiscs::swapState(a, 2, 1);
    EXPECT_EQ(s.step, nanodiscs::StateStep::RestoreOwn);
    EXPECT_EQ(readFile(a), "disc2 state");
    // A path that is no auto state is left alone.
    EXPECT_EQ(nanodiscs::swapState(dir / "x.state1", 0, 1).step, nanodiscs::StateStep::None);
}

TEST(Discs, SwapStateTrustsWhatTheStateHolds) {
    nanotest::TempDir dir("discs");
    const auto discs = ff7();
    const std::string a = dir / "FF7.state.auto";
    const auto exists = [](const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; };
    const std::string s1 = rzip(fakeState({{232, discFile(1)}}));
    const std::string s2 = rzip(fakeState({{232, discFile(2)}}));
    const std::string s3 = rzip(fakeState({{232, discFile(3)}}));
    // The owner's case: the record says disc 2 (a guess), the state holds disc 1. Disc 2 is picked: the
    // state is disc 1's, put aside under disc 1, and disc 2 starts fresh (it is not resumed).
    ASSERT_TRUE(writeFile(a, s1));
    nanodiscs::StateSwap s = nanodiscs::swapState(a, 1, 1, &discs);
    EXPECT_EQ(s.realDisc, 0);
    EXPECT_EQ(s.stateUsed, 0);
    EXPECT_EQ(s.step, nanodiscs::StateStep::StashThenFresh);
    EXPECT_EQ(s.stashedAs, 0);
    EXPECT_FALSE(exists(a));
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto"), s1);
    // A state that names nothing recognizable and no recorded disc: unknown, put aside as prev, never
    // resumed.
    ASSERT_TRUE(writeFile(a, rzip(fakeState({}))));
    s = nanodiscs::swapState(a, -1, 1, &discs);
    EXPECT_EQ(s.realDisc, -1);
    EXPECT_EQ(s.step, nanodiscs::StateStep::StashThenFresh);
    EXPECT_EQ(s.stashedAs, -1);
    EXPECT_TRUE(exists(dir / "FF7.nano-prev.state.auto"));
    // The playlist's own path in the state: not recognizable, the record's disc stands (a resume).
    ASSERT_TRUE(writeFile(a, rzip(fakeState({{232, std::string(kFolder) + "FF7.m3u"}}))));
    s = nanodiscs::swapState(a, 1, 1, &discs);
    EXPECT_EQ(s.step, nanodiscs::StateStep::Resume);
    EXPECT_EQ(s.stateUsed, 1);
    // A state that is corrupt or too short is unknown too: the record's disc stands, as before.
    ASSERT_TRUE(writeFile(a, "#RZIPv"));
    s = nanodiscs::swapState(a, 1, 1, &discs);
    EXPECT_EQ(s.realDisc, -1);
    EXPECT_EQ(s.step, nanodiscs::StateStep::Resume);
    // The state is right: the same disc resumes.
    ASSERT_TRUE(writeFile(a, s2));
    s = nanodiscs::swapState(a, 1, 1, &discs);
    EXPECT_EQ(s.step, nanodiscs::StateStep::Resume);
    EXPECT_EQ(s.realDisc, 1);
    // Picks round trip, every disc resuming its own (disc 2 -> disc 3 -> disc 2).
    s = nanodiscs::swapState(a, 1, 2, &discs);
    EXPECT_EQ(s.stashedAs, 1);
    ASSERT_TRUE(writeFile(a, s3));
    s = nanodiscs::swapState(a, 2, 1, &discs);
    EXPECT_TRUE(s.restored);
    EXPECT_EQ(readFile(a), s2);
    EXPECT_EQ(readFile(dir / "FF7.nano-disc3.state.auto"), s3);
}

TEST(Discs, SwapStateDoesNotRestoreAStashHoldingAnotherDisc) {
    nanotest::TempDir dir("discs");
    const auto discs = ff7();
    const std::string a = dir / "FF7.state.auto";
    const auto exists = [](const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; };
    const std::string s1 = rzip(fakeState({{232, discFile(1)}}));
    const std::string s3 = rzip(fakeState({{232, discFile(3)}}));
    // The owner's legacy stash: named for disc 2, holds disc 1. Picking disc 2 with no current state
    // must not bring it back: it goes under disc 1's name, and disc 2 starts fresh.
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc2.state.auto", s1));
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc2.state.auto.png", "thumb"));
    nanodiscs::StateSwap s = nanodiscs::swapState(a, -1, 1, &discs);
    EXPECT_TRUE(s.ok);
    EXPECT_EQ(s.relabelledTo, 0);
    EXPECT_FALSE(s.restored);
    EXPECT_EQ(s.step, nanodiscs::StateStep::None);
    EXPECT_FALSE(exists(a));
    EXPECT_FALSE(exists(dir / "FF7.nano-disc2.state.auto"));
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto"), s1);
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto.png"), "thumb");
    // With disc 1's place taken, the mislabelled one is kept as the unknown one instead (nothing deleted
    // but an older unknown one, as always), and the chosen disc's other state is untouched.
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc2.state.auto", s3));   // holds disc 3
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc3.state.auto", s3));   // disc 3's place is taken
    s = nanodiscs::swapState(a, -1, 1, &discs);
    EXPECT_EQ(s.relabelledTo, -1);
    EXPECT_EQ(readFile(dir / "FF7.nano-prev.state.auto"), s3);
    EXPECT_FALSE(exists(dir / "FF7.nano-disc2.state.auto"));
    // A stash that holds its own disc is restored as before; one that names nothing keeps its label.
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc2.state.auto", rzip(fakeState({{232, discFile(2)}}))));
    s = nanodiscs::swapState(a, -1, 1, &discs);
    EXPECT_TRUE(s.restored);
    EXPECT_EQ(s.relabelledTo, -2);
    ASSERT_TRUE(writeFile(a, rzip(fakeState({}))));
    s = nanodiscs::swapState(a, -1, 0, &discs);   // unknown current one: aside, disc 1's comes back
    EXPECT_TRUE(s.restored);
    EXPECT_EQ(s.stashedAs, -1);
    // Without discs given nothing is read: the labels are taken as they are.
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc2.state.auto", s1));
    std::remove(a.c_str());
    s = nanodiscs::swapState(a, -1, 1);
    EXPECT_TRUE(s.restored);
    EXPECT_EQ(s.relabelledTo, -2);
}

TEST(Discs, SwapStateNeverOverwritesARelabelledOrAPutAsideState) {
    nanotest::TempDir dir("discs");
    const auto discs = ff7();
    const std::string a = dir / "FF7.state.auto";
    const auto exists = [](const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; };
    const std::string s1 = rzip(fakeState({{232, discFile(1)}}));
    const std::string s1b = rzip(fakeState({{232, discFile(1)}, {900, "other"}}));
    const std::string s3 = rzip(fakeState({{232, discFile(3)}}));
    // The state holds disc 1 and the stash named for disc 2 also holds disc 1: the stash must not take
    // disc 1's place (the state is about to), so it goes to the unknown place; both survive.
    ASSERT_TRUE(writeFile(a, s1));
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc2.state.auto", s1b));
    nanodiscs::StateSwap s = nanodiscs::swapState(a, -1, 1, &discs);
    EXPECT_TRUE(s.ok);
    EXPECT_EQ(s.relabelledTo, -1);
    EXPECT_EQ(readFile(dir / "FF7.nano-prev.state.auto"), s1b);
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto"), s1);
    // An unknown state in the way and the unknown place taken as well: the stash stays where it is and
    // is not restored; nothing is overwritten except what the unknown state itself replaces.
    std::remove((dir / "FF7.nano-disc1.state.auto").c_str());
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc2.state.auto", s3));
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc3.state.auto", s3));
    ASSERT_TRUE(writeFile(a, rzip(fakeState({}))));   // names nothing: unknown
    s = nanodiscs::swapState(a, -1, 1, &discs);
    EXPECT_TRUE(s.ok);
    EXPECT_FALSE(s.restored);
    EXPECT_EQ(s.relabelledTo, -2);
    EXPECT_TRUE(exists(dir / "FF7.nano-disc2.state.auto"));
    EXPECT_EQ(readFile(dir / "FF7.nano-disc2.state.auto"), s3);
    // review50: the unknown state goes to the unknown place, which held the disc 1 state relabelled
    // above: that one moves to disc 1's own place (free again), never replaced.
    EXPECT_EQ(s.stashedAs, -1);
    EXPECT_EQ(readFile(dir / "FF7.nano-prev.state.auto"), rzip(fakeState({})));
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto"), s1b);
}

TEST(Discs, SwapStateMovesAStateOfAnotherDiscOutOfThePlaceItTakes) {
    nanotest::TempDir dir("discs");
    const auto discs = ff7();
    const std::string a = dir / "FF7.state.auto";
    const std::string s1 = rzip(fakeState({{232, discFile(1)}}));
    const std::string s1old = rzip(fakeState({{232, discFile(1)}, {700, "older"}}));
    const std::string s2 = rzip(fakeState({{232, discFile(2)}}));
    const std::string s3 = rzip(fakeState({{232, discFile(3)}}));
    // The state is disc 1's; disc 1's place holds a state of disc 2 (wrongly named), and disc 2's place
    // is taken: it goes to a numbered unknown place, the state to disc 1's place, disc 3 starts fresh.
    ASSERT_TRUE(writeFile(a, s1));
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc1.state.auto", s2));
    ASSERT_TRUE(writeFile(dir / "FF7.nano-disc2.state.auto", s2 + "x"));
    ASSERT_TRUE(writeFile(dir / "FF7.nano-prev.state.auto", s3));
    nanodiscs::StateSwap s = nanodiscs::swapState(a, -1, 2, &discs);
    EXPECT_TRUE(s.ok);
    EXPECT_EQ(s.stashedAs, 0);
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto"), s1);
    EXPECT_EQ(readFile(dir / "FF7.nano-prev2.state.auto"), s2);
    EXPECT_EQ(readFile(dir / "FF7.nano-prev.state.auto"), s3);
    EXPECT_EQ(readFile(dir / "FF7.nano-disc2.state.auto"), s2 + "x");
    // The place taken holds a state of the chosen disc, whose own place is free: it goes there and is
    // put back, so the chosen disc resumes.
    {
        nanotest::TempDir d2("discs");
        const std::string a2 = d2 / "FF7.state.auto";
        ASSERT_TRUE(writeFile(a2, s1));
        ASSERT_TRUE(writeFile(d2 / "FF7.nano-disc1.state.auto", s3));
        nanodiscs::StateSwap t = nanodiscs::swapState(a2, -1, 2, &discs);
        EXPECT_TRUE(t.ok);
        EXPECT_TRUE(t.restored);
        EXPECT_EQ(t.step, nanodiscs::StateStep::StashThenRestore);
        EXPECT_EQ(readFile(a2), s3);
        EXPECT_EQ(readFile(d2 / "FF7.nano-disc1.state.auto"), s1);
    }
    // An older state of the same disc is still replaced (one resume point per disc).
    ASSERT_TRUE(writeFile(a, s1old));
    s = nanodiscs::swapState(a, -1, 2, &discs);
    EXPECT_TRUE(s.ok);
    EXPECT_EQ(readFile(dir / "FF7.nano-disc1.state.auto"), s1old);
}

TEST(Discs, RecordKeepsTheStateDiscAcrossDiscWrites) {
    std::string rec = nanodiscs::withDisc("", "/sdcard/ROMs/psx/A.m3u", 1, 100, 0, 5000);
    nanodiscs::Recorded r = nanodiscs::recordedEntry(rec, "/sdcard/ROMs/psx/A.m3u");
    EXPECT_EQ(r.stateDisc, 0);
    EXPECT_EQ(r.ldciTime, 5000);
    // The disc written alone (a launch not yet settled) keeps both.
    rec = nanodiscs::withDisc(rec, "/sdcard/ROMs/psx/A.m3u", 2, 200);
    r = nanodiscs::recordedEntry(rec, "/sdcard/ROMs/psx/A.m3u");
    EXPECT_EQ(r.disc, 2);
    EXPECT_EQ(r.stateDisc, 0);
    EXPECT_EQ(r.ldciTime, 5000);
    // Set again.
    rec = nanodiscs::withDisc(rec, "/sdcard/ROMs/psx/A.m3u", 2, 300, 2, 6000);
    r = nanodiscs::recordedEntry(rec, "/sdcard/ROMs/psx/A.m3u");
    EXPECT_EQ(r.stateDisc, 2);
    EXPECT_EQ(r.ldciTime, 6000);
    // An entry written before these existed has none.
    EXPECT_EQ(nanodiscs::recordedEntry(nanodiscs::withDisc("", "/a/B.m3u", 1, 5, -1, 0), "/a/B.m3u").stateDisc, -1);
}

// ---- The picker as a touch list ----

TEST(Discs, PickerRowsAreAFingertipTall) {
    // The Cube's 720 x 720 panel: 90 px, about 9 mm; the shorter side counts, never the longer.
    EXPECT_EQ(nanodiscs::pickerRowPitch(720, 720), 90.0f);
    EXPECT_EQ(nanodiscs::pickerRowPitch(1280, 720), 90.0f);
    EXPECT_EQ(nanodiscs::pickerRowPitch(720, 1280), 90.0f);
    // A small screen keeps at least 44 px, a big external display stops at 112 px.
    EXPECT_EQ(nanodiscs::pickerRowPitch(320, 240), 44.0f);
    EXPECT_EQ(nanodiscs::pickerRowPitch(640, 480), 60.0f);
    EXPECT_EQ(nanodiscs::pickerRowPitch(1920, 1080), 112.0f);
    EXPECT_EQ(nanodiscs::pickerRowPitch(3840, 2160), 112.0f);
}

TEST(Discs, PickerWindowFollowsTheSelection) {
    EXPECT_EQ(nanodiscs::pickerVisibleRows(450.0f, 90.0f), 5);
    EXPECT_EQ(nanodiscs::pickerVisibleRows(100.0f, 90.0f, 2), 2);   // never fewer than asked
    EXPECT_EQ(nanodiscs::pickerVisibleRows(100.0f, 0.0f, 3), 3);
    // Everything fits: no scrolling.
    EXPECT_EQ(nanodiscs::pickerFirstRow(3, 2, 4), 0);
    // Six discs, four rows: the selection in the middle, the window held inside the list.
    EXPECT_EQ(nanodiscs::pickerFirstRow(6, 0, 4), 0);
    EXPECT_EQ(nanodiscs::pickerFirstRow(6, 1, 4), 0);
    EXPECT_EQ(nanodiscs::pickerFirstRow(6, 3, 4), 1);
    EXPECT_EQ(nanodiscs::pickerFirstRow(6, 5, 4), 2);
    // Every disc is reachable from the first to the last: the selection is always in the window.
    for (int n = 1; n <= 9; n++)
        for (int vis = 1; vis <= 6; vis++)
            for (int sel = 0; sel < n; sel++) {
                const int f = nanodiscs::pickerFirstRow(n, sel, vis);
                EXPECT_GE(f, 0);
                EXPECT_LE(f + std::min(n, vis), n);
                EXPECT_TRUE(sel >= f && sel < f + std::min(n, vis)) << n << " " << vis << " " << sel;
            }
}

// ---- Cases from the review of this file (PR 160) ----

// The disc index file lies beside the playlist (the shipped retroarch.cfg), so it comes along when the player
// moves the game's folder to another storage, and still names the old place.
TEST(Discs, AMovedGamesDiscIndexFileNamesItsNewPlace) {
    const std::string lines = "G (Disc 1).chd\nG (Disc 2).chd\n";
    const auto card = nanodiscs::parsePlaylist(lines, "/storage/1234-ABCD/ROMs/psx/G.m3u");
    // From internal storage to the card, and from another card.
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/storage/emulated/0/ROMs/psx/G (Disc 1).chd"), card, 1),
              "/storage/1234-ABCD/ROMs/psx/G (Disc 2).chd");
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(1, "/storage/5678-EF01/ROMs/psx/G (Disc 2).chd"), card, 1),
              "/storage/1234-ABCD/ROMs/psx/G (Disc 2).chd");
    // To another folder of the same storage.
    const auto internal = nanodiscs::parsePlaylist(lines, "/sdcard/ROMs/psx/G/G.m3u");
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/sdcard/ROMs/psx/G (Disc 1).chd"), internal, 1),
              "/sdcard/ROMs/psx/G/G (Disc 2).chd");
    // The same card under its other name is no move: that name stays.
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/mnt/media_rw/1234-ABCD/ROMs/psx/G (Disc 1).chd"), card, 1),
              "/mnt/media_rw/1234-ABCD/ROMs/psx/G (Disc 2).chd");
}

// RetroArch saves a state with no thumbnail once Savestate Thumbnails is off: the thumbnail of the older state
// it replaces, or of one that is gone, must not be shown for it.
TEST(Discs, AReplacedStatesThumbnailGoesWithIt) {
    nanotest::TempDir dir("discs");
    ASSERT_FALSE(dir.path().empty());
    const std::string a = dir / "G.state.auto", stash = dir / "G.nano-disc1.state.auto";
    const auto exists = [](const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; };
    ASSERT_TRUE(writeFile(stash, "old state"));
    ASSERT_TRUE(writeFile(stash + ".png", "old picture"));
    ASSERT_TRUE(writeFile(a, "new state"));
    EXPECT_TRUE(nanodiscs::swapState(a, 0, 1).ok);   // on disc 1, disc 2 picked
    EXPECT_EQ(readFile(stash), "new state");
    EXPECT_FALSE(exists(stash + ".png"));
    // Put back beside a thumbnail left without its state.
    ASSERT_TRUE(writeFile(a + ".png", "left over"));
    EXPECT_TRUE(nanodiscs::swapState(a, -1, 0).restored);
    EXPECT_EQ(readFile(a), "new state");
    EXPECT_FALSE(exists(a + ".png"));
}

// Two discs of one file name, one of them in a folder below the playlist's: each keeps its own path when the
// disc index file spells their storage another way.
TEST(Discs, ADiscInAFolderBelowKeepsItsPath) {
    const auto discs = nanodiscs::parsePlaylist("G.chd\nsub/G.chd\n", "/sdcard/ROMs/psx/G.m3u");
    const std::string seen = nanodiscs::ldciText(1, "/storage/emulated/0/ROMs/psx/sub/G.chd");
    EXPECT_EQ(nanodiscs::ldciImagePath(seen, discs, 0), "/storage/emulated/0/ROMs/psx/G.chd");
    EXPECT_EQ(nanodiscs::ldciImagePath(seen, discs, 1), "/storage/emulated/0/ROMs/psx/sub/G.chd");
}

// Only a line that is a file's name says that its disc is missing: a label or an archive's member is the core's.
TEST(Discs, ALineWithALabelIsForTheCore) {
    const auto discs = nanodiscs::parsePlaylist("G (Disk 1).adf\nG (Disk 2).adf|Save disk\nG.zip#disk3.adf\n"
                                                "discs/G (Disc 4).chd\n", "/sdcard/ROMs/amiga/G.m3u");
    ASSERT_EQ(discs.size(), 4u);
    EXPECT_TRUE(nanodiscs::namesAFile(discs[0]));
    EXPECT_FALSE(nanodiscs::namesAFile(discs[1]));
    EXPECT_FALSE(nanodiscs::namesAFile(discs[2]));
    EXPECT_TRUE(nanodiscs::namesAFile(discs[3]));
}

// A # is part of a file's name unless an archive's extension stands right before it: such a disc can be missing.
TEST(Discs, AHashInADiscsNameIsNotAnArchivesMember) {
    const auto discs = nanodiscs::parsePlaylist("Game #2.chd\nGame.zip #2.chd\nGame #1.ZIP#disk #2.adf\nGame.7z#a.adf\n",
                                                "/sdcard/ROMs/psx/G.m3u");
    ASSERT_EQ(discs.size(), 4u);
    EXPECT_TRUE(nanodiscs::namesAFile(discs[0]));
    EXPECT_TRUE(nanodiscs::namesAFile(discs[1]));
    EXPECT_FALSE(nanodiscs::namesAFile(discs[2]));
    EXPECT_FALSE(nanodiscs::namesAFile(discs[3]));
}

// A playlist made on Windows with a folder for each disc: RetroArch's disc index file named the disc by a path
// that no file has, so the disc picked did not start.
TEST(Discs, AWindowsPlaylistsDiscsAreNamedByPathsThatExist) {
    const auto discs = nanodiscs::parsePlaylist("Disc 1\\g.cue\r\nDisc 2\\g.cue\r\n", "/sdcard/ROMs/psx/G.m3u");
    ASSERT_EQ(discs.size(), 2u);
    EXPECT_EQ(nanodiscs::ldciImagePath("", discs, 1), "/sdcard/ROMs/psx/Disc 2/g.cue");
    // The file an older Nano wrote, and RetroArch's own with its spelling of the storage.
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/sdcard/ROMs/psx/Disc 1\\g.cue"), discs, 1),
              "/sdcard/ROMs/psx/Disc 2/g.cue");
    EXPECT_EQ(nanodiscs::ldciImagePath(nanodiscs::ldciText(0, "/storage/emulated/0/ROMs/psx/Disc 1\\g.cue"), discs, 1),
              "/storage/emulated/0/ROMs/psx/Disc 2/g.cue");
}

// ---- Saves or states that RetroArch sorts into folders ----

namespace {

// A game of two discs with its files beside it, or sorted below by core: picked in Nano as
// NanoMenu::discLaunchFile and discSettle do it from the home, and played. Every step is 100 s later.
struct SortedGame {
    nanotest::TempDir dir{"discs"};
    const std::string psx = dir / "psx", m3u = psx + "/G.m3u", record = dir / "nano_discs.json";
    const std::vector<nanodiscs::Disc> discs = nanodiscs::parsePlaylist("G1.chd\nG2.chd\n", m3u);
    std::string cfg;
    long long now = 1700000000;

    SortedGame(bool saves, bool states) {
        sort(saves, states);
        for (const char* d : {"", "/A", "/B"}) EXPECT_EQ(mkdir((psx + d).c_str(), 0700), 0);
    }
    void sort(bool saves, bool states) {
        const auto flag = [](bool on) { return on ? " = \"true\"\n" : " = \"false\"\n"; };
        cfg = std::string("savefiles_in_content_dir = \"true\"\nsavestates_in_content_dir = \"true\"\n") +
              "sort_savefiles_enable" + flag(saves) + "sort_savestates_enable" + flag(states);
    }
    nanodiscs::LdciWrite files(const std::string& core) const {
        nanodiscs::SaveDir saves, states;
        nanodiscs::readSaveSettings(cfg, &saves);
        nanodiscs::readStateSettings(cfg, &states);
        saves.library = states.library = core;
        nanodiscs::LdciWrite w;
        w.m3u = m3u;
        w.path = nanodiscs::ldciPath(nanodiscs::saveFolder(saves, m3u), m3u);
        w.statePath = nanodiscs::statePath(nanodiscs::saveFolder(states, m3u), m3u);
        w.sortedFolders = saves.sortByCore ? 1 : 0;
        w.sorted = saves.sortByCore || states.sortByCore;
        w.lastLaunch = nanodiscs::readRecordEntry(record, m3u).time;
        w.olderKnewState = !nanodiscs::besideContent(states) || !states.sortByCore;
        return w;
    }
    void put(const std::string& path, const std::string& text) const {
        EXPECT_TRUE(writeFile(path, text)) << path;
        struct timespec t[2] = {};
        t[0].tv_sec = t[1].tv_sec = (time_t)now;
        EXPECT_EQ(utimensat(AT_FDCWD, path.c_str(), t, 0), 0) << path;
    }
    nanodiscs::StateSwap pick(const std::string& core, int disc) {
        now += 100;
        nanodiscs::LdciWrite w = files(core);
        const int before = nanodiscs::stateDiscNow(record, &w);
        const int known = nanodiscs::settledStateDisc(w, before, w.ldciTime);
        const std::string ldci = nanodiscs::ldciText(disc, discs[(size_t)disc].corePath);
        if (readFile(w.path) != ldci) put(w.path, ldci);   // as nanora::raReplaceFile
        nanodiscs::readLdci(w.path, &w.writtenTime);
        const nanodiscs::StateSwap s = nanodiscs::swapState(w.statePath, known, disc, &discs, w.keepUnknown);
        EXPECT_TRUE(s.ok);
        EXPECT_TRUE(nanodiscs::writeRecord(record, m3u, disc, now, disc, w.writtenTime, &w));
        return s;
    }
    // The same from the overlay: the game under it closes (`close`) between Nano's two writes.
    template <typename Close>
    nanodiscs::StateSwap pickOver(const std::string& core, int disc, Close close) {
        now += 100;
        nanodiscs::LdciWrite w = files(core);
        w.stateDisc = nanodiscs::stateDiscNow(record, &w);
        const std::string ldci = nanodiscs::ldciText(disc, discs[(size_t)disc].corePath);
        if (readFile(w.path) != ldci) put(w.path, ldci);
        nanodiscs::readLdci(w.path, &w.writtenTime);
        EXPECT_TRUE(nanodiscs::writeRecord(record, m3u, disc, now, -1, w.writtenTime, &w));
        close();
        now += 1;
        long long t = -1;
        const int idx = nanodiscs::readLdci(w.path, &t);
        if (idx != disc || t > w.writtenTime) {
            w.stateDisc = w.ldciIndex = idx;
            w.ldciTime = t;
        }
        const int known = nanodiscs::settledStateDisc(w, w.stateDisc, w.ldciTime);
        if (readFile(w.path) != ldci) put(w.path, ldci);
        nanodiscs::readLdci(w.path, &w.writtenTime);
        const nanodiscs::StateSwap s = nanodiscs::swapState(w.statePath, known, disc, &discs, w.keepUnknown);
        EXPECT_TRUE(s.ok);
        EXPECT_TRUE(nanodiscs::writeRecord(record, m3u, disc, now, disc, w.writtenTime, &w));
        return s;
    }
    // The game closes on the disc it started on: RetroArch leaves its disc index file as it is.
    void save(const std::string& core, const std::string& state) {
        now += 100;
        put(files(core).statePath, state);
    }
    // The game closes on `disc`; state "": without saving its place.
    void play(const std::string& core, int disc, const std::string& state) {
        now += 100;
        put(files(core).path, nanodiscs::ldciText(disc, discs[(size_t)disc].corePath));
        if (!state.empty()) put(files(core).statePath, state);
    }
    std::string text(const std::string& name) const { return readFile(psx + "/" + name); }
};

using Step = nanodiscs::StateStep;

}  // namespace

// The shipped retroarch.cfg sorts nothing: the record is written and read as before the sorted entries.
TEST(Discs, AsShippedTheStateIsInThePlaylistsEntry) {
    SortedGame g(false, false);
    nanodiscs::LdciWrite w = g.files("A");
    EXPECT_EQ(w.path, g.psx + "/G.ldci");
    const std::string old = nanodiscs::withDisc(nanodiscs::withDisc("", "/a/B.m3u", 1, 4, 1, 3), g.m3u, 1, 5, 0, 4000);
    EXPECT_EQ(nanodiscs::withDisc(old, g.m3u, 0, 6, 1, 5000, &w), nanodiscs::withDisc(old, g.m3u, 0, 6, 1, 5000));
    g.pick("A", 1);
    g.play("A", 0, "disc 1's");
    const nanodiscs::StateSwap s = g.pick("A", 1);
    EXPECT_EQ(s.stateUsed, 0);
    EXPECT_EQ(g.text("G.nano-disc1.state.auto"), "disc 1's");
    // RetroArch's file tells the disc, whenever the state was saved, and an unknown state has the one place.
    g.play("A", 1, "disc 2's");
    g.play("A", 0, "");
    EXPECT_EQ(nanodiscs::stateDiscNow(g.record, &w), 0);
    EXPECT_EQ(nanodiscs::settledStateDisc(w, 0, g.now), 0);
}

TEST(Discs, SortedByCoreEachCoreResumesItsOwnDisc) {
    SortedGame g(true, true);
    EXPECT_EQ(g.files("A").path, g.psx + "/A/G.ldci");
    g.pick("A", 1);
    g.play("A", 1, "A on 2");
    g.pick("B", 0);
    g.play("B", 0, "B on 1");
    EXPECT_EQ(g.pick("A", 1).step, Step::Resume);
    EXPECT_EQ(g.pick("B", 0).step, Step::Resume);
    // The disc is changed in the game: that disc's resume point, put back when it is picked.
    g.play("A", 0, "A on 1");
    EXPECT_EQ(g.pick("A", 1).stashedAs, 0);
    EXPECT_EQ(g.text("A/G.nano-disc1.state.auto"), "A on 1");
    EXPECT_TRUE(g.pick("A", 0).restored);
    EXPECT_EQ(g.text("A/G.state.auto"), "A on 1");
    EXPECT_EQ(g.text("B/G.state.auto"), "B on 1");
    // A session that changed the disc but saved no state leaves the state on its disc.
    g.play("A", 1, "");
    EXPECT_EQ(g.pick("A", 0).step, Step::Resume);
}

// One state for every core, a disc index file for each: the other core's file says nothing about the state.
TEST(Discs, WithSavesSortedAloneAnotherCoresStateIsKeptAside) {
    SortedGame g(true, false);
    EXPECT_EQ(g.files("A").statePath, g.psx + "/G.state.auto");
    g.pick("A", 1);
    g.play("A", 0, "A on 1");
    EXPECT_EQ(g.pick("A", 0).step, Step::Resume);
    g.play("A", 1, "A on 2");
    EXPECT_EQ(g.pick("B", 0).stashedAs, -1);
    g.play("B", 0, "B on 1");
    EXPECT_EQ(g.pick("A", 1).stashedAs, -1);
    // Neither replaced the other.
    EXPECT_EQ(g.text("G.nano-prev2.state.auto"), "A on 2");
    EXPECT_EQ(g.text("G.nano-prev3.state.auto"), "B on 1");
}

// A state for each core, one disc index file: what is written there can be about the other core's state.
TEST(Discs, WithStatesSortedAloneTheOtherCoresSessionTellsNothing) {
    SortedGame g(false, true);
    g.pick("A", 1);
    g.play("A", 0, "A on 1");
    EXPECT_EQ(g.pick("A", 0).step, Step::Resume);   // the disc was changed in the game
    // The other core runs from RetroArch's own menu: this core's state was not saved since the pick.
    g.play("B", 1, "B on 2");
    EXPECT_EQ(g.pick("A", 0).step, Step::Resume);
    // Saved since, and then the other core wrote the file.
    g.play("A", 0, "A on 1 again");
    g.play("B", 1, "");
    EXPECT_EQ(g.pick("A", 1).stashedAs, -1);
    EXPECT_EQ(g.text("A/G.nano-prev2.state.auto"), "A on 1 again");
    // The other core is picked: Nano's own write of the file is about that core's state, and this one's keeps the
    // disc the file told until then.
    g.play("A", 0, "A on 1 at last");
    g.pick("B", 1);
    EXPECT_EQ(g.pick("A", 1).stashedAs, 0);
    EXPECT_EQ(g.text("A/G.nano-disc1.state.auto"), "A on 1 at last");
    // But not for a state it saves after that.
    g.pick("B", 1);
    g.save("A", "A on 2");
    EXPECT_EQ(g.pick("A", 0).stashedAs, -1);
}

// Two cores in turn, each picked over the other's running game, which saves its state only as it closes.
TEST(Discs, WithStatesSortedAloneTwoCoresInTurnEachResume) {
    SortedGame g(false, true);
    g.pick("A", 0);
    g.pickOver("B", 1, [&] { g.play("A", 1, "A on 2"); });
    EXPECT_EQ(g.pickOver("A", 1, [&] { g.save("B", "B on 2"); }).step, Step::Resume);
    EXPECT_EQ(g.pickOver("B", 1, [&] { g.save("A", "A on 2 again"); }).step, Step::Resume);
    // Something else wrote the record while the game closed: that is kept, and the closed game's disc is not known.
    g.pickOver("A", 1, [&] {
        g.save("B", "B on 2 again");
        EXPECT_TRUE(nanodiscs::writeRecord(g.record, "/a/Other.m3u", 1));
    });
    EXPECT_EQ(nanodiscs::readRecord(g.record, "/a/Other.m3u"), 1);
    EXPECT_EQ(g.pick("B", 1).stashedAs, -1);
}

// Core A names its disc in its states, core B does not. The disc A's state names, read before B saved its own
// over it, was taken for B's.
TEST(Discs, AStateSavedAsTheGameClosesIsNotOnTheDiscOfTheOneBefore) {
    SortedGame g(true, false);
    g.pick("A", 1);
    EXPECT_EQ(g.pickOver("B", 1, [&] { g.save("A", "x/G2.chd"); }).step, Step::Resume);
    EXPECT_EQ(g.pickOver("A", 0, [&] { g.play("B", 0, "B on 1"); }).stashedAs, -1);
    EXPECT_EQ(g.text("G.nano-disc2.state.auto"), "");
    EXPECT_EQ(g.text("G.nano-prev2.state.auto"), "B on 1");
    EXPECT_FALSE(g.pick("B", 1).restored);
}

// What the file times say of a sorted state, for a launch over a game too: it closes with a state of its own or
// with none, and the disc index file can have been written hours before, as the disc was changed.
TEST(Discs, ASortedStatesDiscByWhenItWasSaved) {
    SortedGame g(true, true);
    nanodiscs::LdciWrite w = g.files("A");
    g.put(w.statePath, "a state");
    w.savedDisc = 1;
    w.savedTime = g.now;
    EXPECT_EQ(nanodiscs::settledStateDisc(w, 0, g.now + 500), 1);    // not saved since
    w.savedTime = g.now - 100;
    EXPECT_EQ(nanodiscs::settledStateDisc(w, 0, g.now - 50), 0);     // the disc changed, then the state saved
    EXPECT_EQ(nanodiscs::settledStateDisc(w, 0, g.now + 3), 0);      // both as the game closed
    EXPECT_EQ(nanodiscs::settledStateDisc(w, 0, g.now + 500), -1);   // a later session that saved no state
    w.sorted = false;
    EXPECT_EQ(nanodiscs::settledStateDisc(w, 0, g.now + 500), 0);    // as shipped: the file's disc
}

// An older Nano wrote and looked beside the game: its entry is about no sorted state, though what RetroArch wrote
// since tells the disc. It keeps the new entries.
TEST(Discs, AnOlderEntrySaysNothingAboutASortedState) {
    SortedGame g(true, true);
    g.play("A", 0, "A on 1");
    ASSERT_TRUE(nanodiscs::writeRecord(g.record, g.m3u, 1, g.now, 1, g.now));
    EXPECT_EQ(g.pick("A", 1).stashedAs, -1);
    EXPECT_EQ(g.text("A/G.nano-prev2.state.auto"), "A on 1");
    const nanodiscs::Recorded entry = nanodiscs::readRecordEntry(g.record, g.m3u);
    EXPECT_EQ(entry.disc, 1);
    EXPECT_EQ(entry.stateDisc, -1);
    const std::string later = nanodiscs::withDisc(readFile(g.record), g.m3u, 0, g.now, 0, g.now);
    const nanodiscs::Recorded state = nanodiscs::recordedEntry(later, g.files("A").statePath);
    EXPECT_EQ(state.disc, 1);
    EXPECT_EQ(state.ldci, nanodiscs::recordKey(g.files("A").path));

    SortedGame since(true, true);
    ASSERT_TRUE(nanodiscs::writeRecord(since.record, since.m3u, 1, since.now, 1, since.now));
    since.play("A", 0, "A on 1");
    EXPECT_EQ(since.pick("A", 0).step, Step::Resume);

    // Saved well after this core's file: another core that uses the same state can have saved it.
    SortedGame apart(true, true);
    ASSERT_TRUE(nanodiscs::writeRecord(apart.record, apart.m3u, 1, apart.now, 1, apart.now));
    apart.play("A", 0, "");
    apart.save("A", "a state");
    EXPECT_EQ(apart.pick("A", 0).stashedAs, -1);
}

// In RetroArch's own folders the older Nano knew both files: the first pick after an update resumed, and still does.
TEST(Discs, AnOlderEntryHoldsInRetroArchsOwnFolders) {
    for (const bool saves : {true, false}) {
        SortedGame g(saves, true);
        // The later line of a key counts.
        g.cfg += "savefiles_in_content_dir = \"false\"\nsavestates_in_content_dir = \"false\"\n"
                 "savefile_directory = \"" + g.psx + "\"\nsavestate_directory = \"" + g.psx + "\"\n";
        g.put(g.files("A").path, nanodiscs::ldciText(0, g.discs[0].corePath));
        ASSERT_TRUE(nanodiscs::writeRecord(g.record, g.m3u, 0, g.now, 0, g.now));
        g.save("A", "A on 1");
        EXPECT_EQ(g.pick("A", 0).step, Step::Resume);
        // A state older than the entry: from before the sorting was last changed.
        SortedGame old(saves, true);
        old.cfg = g.cfg;
        for (size_t at; (at = old.cfg.find(g.psx)) != std::string::npos;) old.cfg.replace(at, g.psx.size(), old.psx);
        old.save("A", "A on 2");
        old.now += 100;
        old.put(old.files("A").path, nanodiscs::ldciText(0, old.discs[0].corePath));
        ASSERT_TRUE(nanodiscs::writeRecord(old.record, old.m3u, 0, old.now, 0, old.now));
        EXPECT_EQ(old.pick("A", 0).stashedAs, -1);
        // A launch that was given up: the file names its disc, the entry the disc of the game before it.
        SortedGame up(saves, true);
        up.cfg = g.cfg;
        for (size_t at; (at = up.cfg.find(g.psx)) != std::string::npos;) up.cfg.replace(at, g.psx.size(), up.psx);
        up.put(up.files("A").path, nanodiscs::ldciText(1, up.discs[1].corePath));
        ASSERT_TRUE(nanodiscs::writeRecord(up.record, up.m3u, 1, up.now, 0, up.now));
        up.save("A", "A on 1 or 2");
        EXPECT_EQ(up.pick("A", 1).stashedAs, -1);
    }
}

// A launch with sorting on takes the state's disc out of the playlist's entry. With sorting off again the state is
// on no known disc, and must not replace the one an earlier pick put aside.
TEST(Discs, SortingTriedOnceKeepsTheStateSetAsideBefore) {
    SortedGame g(false, false);
    g.play("A", 0, "on 1");
    EXPECT_EQ(g.pick("A", 1).stashedAs, -1);   // not started by Nano: unknown, the shipped place
    g.play("A", 1, "on 2");
    g.sort(false, true);
    g.pick("A", 1);
    EXPECT_TRUE(nanodiscs::readRecordEntry(g.record, g.m3u).wasSorted);
    g.sort(false, false);
    ASSERT_TRUE(nanodiscs::writeRecord(g.record, g.m3u, 1, g.now));   // the choice itself, as discChosen records it
    EXPECT_EQ(g.pick("A", 1).stashedAs, -1);
    EXPECT_EQ(g.text("G.nano-prev.state.auto"), "on 1");
    EXPECT_EQ(g.text("G.nano-prev2.state.auto"), "on 2");
    EXPECT_FALSE(nanodiscs::readRecordEntry(g.record, g.m3u).wasSorted);
    // From then on as shipped.
    g.play("A", 1, "on 2 again");
    EXPECT_EQ(g.pick("A", 1).step, Step::Resume);
}

// The state beside the game is the same file with Sort Saves on and off: what one setting recorded for it does
// not hold after a session with the other.
TEST(Discs, SortingSwitchedOffAndOnAgainForgetsTheStatesDisc) {
    SortedGame g(true, false);
    g.pick("A", 1);
    g.play("A", 1, "on 2");
    g.sort(false, false);
    EXPECT_EQ(g.pick("A", 0).stashedAs, -1);
    g.play("A", 0, "on 1");
    g.sort(true, false);
    EXPECT_EQ(g.pick("A", 1).stashedAs, -1);
    // Both in free places, as nothing is known of either.
    EXPECT_EQ(g.text("G.nano-prev2.state.auto"), "on 2");
    EXPECT_EQ(g.text("G.nano-prev3.state.auto"), "on 1");
}
