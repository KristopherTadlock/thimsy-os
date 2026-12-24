// The ownership sidecar's file records (NanoOwnedFiles, arcade_controls_plan.md §6.2): what Nano
// wrote whole, with its keys and SHA-256, so it changes or deletes a file only while it is still the
// text it wrote; and the self-contained SHA-256 that check uses.

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "NanoOwnedFiles.h"
#include "nano_test_fs.h"

using namespace android;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

nanoowned::FileRecord rec(const std::string& file, const std::string& text) {
    nanoowned::FileRecord r;
    r.file = file;
    r.owner = "arcade-remap";
    r.keys = {"input_libretro_device_p1"};
    r.sha256 = nanoowned::sha256Hex(text);
    return r;
}

}  // namespace

// FIPS 180-4's examples, and the lengths at the padding's edges (55, 56 and 64 bytes).
TEST(OwnedFiles, Sha256) {
    EXPECT_EQ("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", nanoowned::sha256Hex(""));
    EXPECT_EQ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", nanoowned::sha256Hex("abc"));
    EXPECT_EQ("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
              nanoowned::sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"));
    EXPECT_EQ("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
              nanoowned::sha256Hex(std::string(1000000, 'a')));
    EXPECT_EQ("9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318", nanoowned::sha256Hex(std::string(55, 'a')));
    EXPECT_EQ("b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a", nanoowned::sha256Hex(std::string(56, 'a')));
    EXPECT_EQ("ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb", nanoowned::sha256Hex(std::string(64, 'a')));
}

TEST(OwnedFiles, RecordReadForget) {
    nanotest::TempDir t("owned");
    const std::string side = t / "owned.json";
    const std::string f = "/storage/emulated/0/RetroArch/config/remaps/FinalBurn Neo/kof98.rmp";
    const std::string text = "input_libretro_device_p1 = \"517\"\n";
    nanoowned::FileRecord r;
    EXPECT_FALSE(nanoowned::fileRecord(side, f, &r));   // no sidecar yet
    EXPECT_FALSE(nanoowned::ownsText(side, f, text));
    ASSERT_TRUE(nanoowned::recordFile(side, rec(f, text)));
    ASSERT_TRUE(nanoowned::fileRecord(side, f, &r));
    EXPECT_EQ("arcade-remap", r.owner);
    EXPECT_EQ(std::vector<std::string>{"input_libretro_device_p1"}, r.keys);
    EXPECT_EQ(nanoowned::sha256Hex(text), r.sha256);
    EXPECT_TRUE(nanoowned::ownsText(side, f, text));
    // The player saved over it (RetroArch writes its own remap): the file is theirs.
    EXPECT_FALSE(nanoowned::ownsText(side, f, text + "input_player1_btn_b = \"8\"\n"));
    EXPECT_FALSE(nanoowned::ownsText(side, f + ".other", text));
    // Replaced, listed by owner, forgotten.
    ASSERT_TRUE(nanoowned::recordFile(side, rec(f, "x")));
    EXPECT_TRUE(nanoowned::ownsText(side, f, "x"));
    nanoowned::FileRecord other = rec("/b.rmp", "y");
    other.owner = "merge";
    ASSERT_TRUE(nanoowned::recordFile(side, other));
    EXPECT_EQ(2u, nanoowned::fileRecords(side).size());
    ASSERT_EQ(1u, nanoowned::fileRecords(side, "arcade-remap").size());
    EXPECT_EQ(f, nanoowned::fileRecords(side, "arcade-remap")[0].file);
    ASSERT_TRUE(nanoowned::forgetFile(side, f));
    EXPECT_FALSE(nanoowned::fileRecord(side, f, &r));
    EXPECT_TRUE(nanoowned::forgetFile(side, f));   // nothing to do
    EXPECT_EQ(1u, nanoowned::fileRecords(side).size());
    struct stat st;
    ASSERT_EQ(0, stat(side.c_str(), &st));
    EXPECT_EQ(0600u, st.st_mode & 0777);
}

// The migrations and the members the sidecar does not know stay; a record without a valid hash is
// no record; a sidecar that does not parse holds none.
TEST(OwnedFiles, KeepsWhatItDoesNotKnow) {
    nanotest::TempDir t("owned");
    const std::string side = t / "owned.json";
    std::ofstream(side, std::ios::binary)
        << "{\"version\": 1, \"pads\": {\"x\": 1}, \"files\": {\"/bad.rmp\": {\"sha256\": \"12\"}}}";
    ASSERT_TRUE(nanoowned::recordMigration(side, nanoowned::kMameProfilesD1, {"/a/MAME.opt"}));
    ASSERT_TRUE(nanoowned::recordFile(side, rec("/x.rmp", "x")));
    const std::string text = slurp(side);
    EXPECT_NE(std::string::npos, text.find("\"pads\""));
    EXPECT_TRUE(nanoowned::migrationDone(side, nanoowned::kMameProfilesD1));
    nanoowned::FileRecord r;
    EXPECT_FALSE(nanoowned::fileRecord(side, "/bad.rmp", &r));
    EXPECT_EQ(1u, nanoowned::fileRecords(side).size());
    std::ofstream(side, std::ios::binary) << "not json";
    EXPECT_FALSE(nanoowned::ownsText(side, "/x.rmp", "x"));
    EXPECT_FALSE(nanoowned::recordFile(side, nanoowned::FileRecord()));   // no file, no hash
}

// The values a record keeps (what each key was set to), for the remaps' check by meaning.
TEST(OwnedFiles, RecordKeepsValues) {
    nanotest::TempDir t("owned");
    const std::string side = t / "owned.json";
    nanoowned::FileRecord r = rec("/k.rmp", "x");
    r.keys = {"input_player1_btn_b", "input_player1_btn_y"};
    r.values = {{"input_player1_btn_b", "8"}, {"input_player1_btn_y", "0"}};
    ASSERT_TRUE(nanoowned::recordFile(side, r));
    nanoowned::FileRecord back;
    ASSERT_TRUE(nanoowned::fileRecord(side, "/k.rmp", &back));
    EXPECT_EQ(r.values, back.values);
    ASSERT_TRUE(nanoowned::recordFile(side, rec("/old.rmp", "y")));   // a record without values
    ASSERT_TRUE(nanoowned::fileRecord(side, "/old.rmp", &back));
    EXPECT_TRUE(back.values.empty());
}

// Many records in one write: all of them, beside what was there, or none.
TEST(OwnedFiles, ManyRecordsAtOnce) {
    nanotest::TempDir t("owned");
    const std::string side = t / "owned.json";
    ASSERT_TRUE(nanoowned::recordFile(side, rec("/old.rmp", "o")));
    ASSERT_TRUE(nanoowned::recordFiles(side, {rec("/a.rmp", "a"), rec("/b.rmp", "b"), rec("/old.rmp", "new")}));
    EXPECT_EQ(3u, nanoowned::fileRecords(side).size());
    EXPECT_TRUE(nanoowned::ownsText(side, "/b.rmp", "b"));
    EXPECT_TRUE(nanoowned::ownsText(side, "/old.rmp", "new"));
    const std::string before = slurp(side);
    EXPECT_FALSE(nanoowned::recordFiles(side, {rec("/c.rmp", "c"), nanoowned::FileRecord()}));   // one is no record
    EXPECT_EQ(before, slurp(side));
    // None: true, and no sidecar is made.
    EXPECT_TRUE(nanoowned::recordFiles(t / "none.json", {}));
    struct stat st;
    EXPECT_NE(0, stat((t / "none.json").c_str(), &st));
}

// A sidecar that is there but cannot be used (does not parse, too large, not a file) is never
// replaced: no record or migration is lost to a bad read, and none is added. Nor does a write make
// it larger than a read takes.
TEST(OwnedFiles, BadOrFullSidecarIsNeverReplaced) {
    nanotest::TempDir t("owned");
    const std::string side = t / "owned.json";
    std::ofstream(side, std::ios::binary) << "{\"migrations\": {\"" << nanoowned::kMameProfilesD1 << "\": {}}, ";
    EXPECT_FALSE(nanoowned::recordFile(side, rec("/x.rmp", "x")));
    EXPECT_FALSE(nanoowned::forgetFile(side, "/x.rmp"));
    EXPECT_FALSE(nanoowned::recordMigration(side, "m2", {}));
    EXPECT_TRUE(nanoowned::migrationDone(side, nanoowned::kMameProfilesD1));   // not run again on a guess
    EXPECT_EQ(std::string("{\"migrations\": {\"") + nanoowned::kMameProfilesD1 + "\": {}}, ", slurp(side));
    // Larger than kMaxSidecar: unread, unreplaced.
    const std::string big = "{\"migrations\": {\"" + std::string(nanoowned::kMameProfilesD1) + "\": {}}, \"pad\": \"" +
                            std::string(nanoowned::kMaxSidecar, 'p') + "\"}";
    std::ofstream(side, std::ios::binary | std::ios::trunc) << big;
    EXPECT_FALSE(nanoowned::recordFile(side, rec("/x.rmp", "x")));
    EXPECT_TRUE(nanoowned::migrationDone(side, nanoowned::kMameProfilesD1));
    EXPECT_EQ(big.size(), slurp(side).size());
    // Just under the cap: read, but a record that would take it past the cap is refused, and the
    // migrations it holds stay.
    const std::string near = "{\"migrations\": {\"" + std::string(nanoowned::kMameProfilesD1) + "\": {}}, \"pad\": \"" +
                             std::string(nanoowned::kMaxSidecar - 120, 'p') + "\"}";
    std::ofstream(side, std::ios::binary | std::ios::trunc) << near;
    EXPECT_FALSE(nanoowned::recordFile(side, rec("/x.rmp", "x")));
    EXPECT_EQ(near, slurp(side));
    EXPECT_TRUE(nanoowned::migrationDone(side, nanoowned::kMameProfilesD1));
    EXPECT_FALSE(nanoowned::migrationDone(side, "m2"));
    // A folder where the sidecar should be.
    const std::string dir = t / "dir.json";
    mkdir(dir.c_str(), 0755);
    EXPECT_FALSE(nanoowned::recordFile(dir, rec("/x.rmp", "x")));
    EXPECT_TRUE(nanoowned::migrationDone(dir, "m1"));
}

// prov2: migrationFiles fails closed. An empty list used to be the answer for a sidecar that cannot be
// read, which a caller (the multitap writer) takes as "nothing was written before".
TEST(OwnedFiles, MigrationFilesReadsTheRecordedListsByPrefix) {
    nanotest::TempDir t("owned");
    const std::string side = t / "owned.json";
    std::vector<std::string> out = {"stale"};
    EXPECT_TRUE(nanoowned::migrationFiles(side, "ra-multitap-", &out));   // no sidecar yet: nothing, not an error
    EXPECT_TRUE(out.empty());
    ASSERT_TRUE(nanoowned::recordMigration(side, "ra-multitap-a", {"remap/C/A.rmp", "cfg/C/A.opt"}));
    ASSERT_TRUE(nanoowned::recordMigration(side, "ra-multitap-b", {"remap/C/B.rmp"}));
    ASSERT_TRUE(nanoowned::recordMigration(side, nanoowned::kMameProfilesD1, {"/other"}));
    ASSERT_TRUE(nanoowned::migrationFiles(side, "ra-multitap-", &out));
    EXPECT_EQ(3u, out.size());
    ASSERT_TRUE(nanoowned::migrationFiles(side, "nothing-", &out));
    EXPECT_TRUE(out.empty());
    // Only the prefix's records matter: a damaged record of another id does not make this one fail.
    std::ofstream(side, std::ios::binary | std::ios::trunc)
        << "{\"migrations\": {\"ra-multitap-a\": {\"files\": [\"x\"]}, \"other\": 5}}";
    ASSERT_TRUE(nanoowned::migrationFiles(side, "ra-multitap-", &out));
    EXPECT_EQ(1u, out.size());
}

TEST(OwnedFiles, MigrationFilesFailsClosedOnASidecarItCannotRead) {
    nanotest::TempDir t("owned");
    const std::string side = t / "owned.json";
    const char* bad[] = {
        "{\"migrations\": {\"ra-multitap-a\": {\"files\": [\"x\"]}}, ",                  // cut off
        "[]",                                                                          // not an object
        "{\"migrations\": 7}",                                                         // wrong type
        "{\"migrations\": {\"ra-multitap-a\": {}}}",                                   // no list
        "{\"migrations\": {\"ra-multitap-a\": {\"files\": \"x\"}}}",                   // not an array
        "{\"migrations\": {\"ra-multitap-a\": {\"files\": [\"x\", 2]}}}",              // a non-string
    };
    for (const char* text : bad) {
        std::ofstream(side, std::ios::binary | std::ios::trunc) << text;
        std::vector<std::string> out = {"stale"};
        EXPECT_FALSE(nanoowned::migrationFiles(side, "ra-multitap-", &out)) << text;
        EXPECT_TRUE(out.empty()) << text;   // nothing half-read is left in it
        EXPECT_EQ(std::string(text), slurp(side)) << text;
    }
    // A folder or a link where the sidecar should be.
    const std::string dir = t / "dir.json";
    mkdir(dir.c_str(), 0755);
    std::vector<std::string> out;
    EXPECT_FALSE(nanoowned::migrationFiles(dir, "ra-multitap-", &out));
    ASSERT_TRUE(nanoowned::recordMigration(side + ".real", "ra-multitap-a", {"x"}));
    ASSERT_EQ(0, symlink((side + ".real").c_str(), (t / "link.json").c_str()));
    EXPECT_FALSE(nanoowned::migrationFiles(t / "link.json", "ra-multitap-", &out));
}

TEST(OwnedFiles, MigrationDoneSaysWhetherItCouldRead) {
    nanotest::TempDir t("owned");
    const std::string side = t / "owned.json";
    bool usable = false;
    EXPECT_FALSE(nanoowned::migrationDone(side, "m1", &usable));   // no sidecar: not done, readable
    EXPECT_TRUE(usable);
    ASSERT_TRUE(nanoowned::recordMigration(side, "m1", {}));
    EXPECT_TRUE(nanoowned::migrationDone(side, "m1", &usable));
    EXPECT_TRUE(usable);
    EXPECT_FALSE(nanoowned::migrationDone(side, "m2", &usable));
    EXPECT_TRUE(usable);
    for (const char* text : {"garbage", "{\"migrations\": 7}", "{\"migrations\": [\"m1\"]}"}) {
        std::ofstream(side, std::ios::binary | std::ios::trunc) << text;
        usable = true;
        EXPECT_TRUE(nanoowned::migrationDone(side, "m1", &usable)) << text;   // on a guess: done
        EXPECT_FALSE(usable) << text;
        EXPECT_TRUE(nanoowned::migrationDone(side, "m1")) << text;
        EXPECT_FALSE(nanoowned::recordMigration(side, "m2", {"a"})) << text;
        EXPECT_EQ(std::string(text), slurp(side)) << text;
    }
}
