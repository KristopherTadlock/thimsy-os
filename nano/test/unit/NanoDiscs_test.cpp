// NanoDiscs: an .m3u playlist's discs, RetroArch's disc index file (.ldci) and Nano's own record of
// the disc each playlist last started on.

#include <gtest/gtest.h>

#include <stdio.h>
#include <sys/stat.h>
#include <time.h>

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
    EXPECT_FALSE(nanodiscs::extsAccept(".bin,.ccd,.chd,.cue,.iso", "/x/Game.m3u"));   // YabaSanshiro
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
    // RetroArch's cores join the line to the playlist's folder as it is.
    EXPECT_EQ(discs[0].corePath, "/sdcard/ROMs/psx/Final Fantasy VII (Disc 1).chd");
    EXPECT_EQ(discs[1].corePath, "/sdcard/ROMs/psx/./Final Fantasy VII (Disc 2).chd");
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
    plain.inContentDir = true;   // saving in the content's folder wins over everything
    plain.sortByCore = true;
    EXPECT_EQ(nanodiscs::saveFolder(plain, m3u), "/sdcard/ROMs/psx");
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
