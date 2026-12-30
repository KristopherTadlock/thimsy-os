/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The programs on the games drive, Nano's side (Programs.h, ProgramsMenu.h; linux/docs/programs.md 7): the list
// and the session's look, what counts as installed, why a launch is refused, Settings > Programs' rows and
// texts, the update file they come back from, and the requests against a stand-in session.

#include "ProgramsMenu.h"

#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <cutils/properties.h>
#include <nanocompat/nanocompat.h>

#include "ControlKeys.h"
#include "NanoEmuDefs.h"
#include "NanoI18n.h"
#include "compat_test_util.h"

using namespace nanolinux::programs;
namespace emudefs = android::nanoemudefs;
namespace seam = nanoseam::programs;

namespace {

const char kList[] = R"({"format": 1, "new": true, "programs": [
 {"id": "retroarch", "kind": "program", "group": "retroarch", "name": "RetroArch", "version": "1.21", "size": 100,
  "provides": ["/usr/bin/retroarch"]},
 {"id": "core-snes9x", "kind": "core", "group": "retroarch", "name": "Snes9x", "version": "", "size": 20,
  "provides": ["/usr/lib/libretro/snes9x_libretro.so"], "with": ["retroarch"]},
 {"id": "ppsspp", "kind": "program", "group": "ppsspp", "name": "PPSSPP", "version": "1.18", "size": 24000000,
  "provides": ["/usr/bin/ppsspp"], "later": 3},
 {"id": "cog", "kind": "program", "group": "cog", "name": "cog", "version": "0.18", "size": 5,
  "provides": ["/usr/bin/cog"]}
]})";

std::string look(const std::string& state, const std::string& programs = "") {
    return "{\"format\": 1, \"state\": \"" + state + "\", \"drive\": \"/storage/AAAA-0001\", \"programs\": {" + programs + "}}";
}

const Program* find(const Snapshot& s, const char* id) { return s.byId(id); }

Snapshot snap(const std::string& lookText) {
    Snapshot s;
    std::string why;
    EXPECT_TRUE(parseList(kList, &s.list, &why)) << why;
    s.look = parseLook(lookText);
    return s;
}

class ProgramsTest : public compat_test::StoreTest {
   protected:
    void SetUp() override {
        StoreTest::SetUp();
        list = dir_ / "programs-list.json";
        lookFile = dir_ / "programs-look.json";
        package = dir_ / "update";
        storage = dir_ / "storage";
        mkdir(storage.c_str(), 0755);
        mkdir((storage + "/AAAA-0001").c_str(), 0755);
        usePlacesForTest(package, storage, 300);
        property_set("ro.thimsy.device.id", "anbernic-rg-arc-d");
        property_set("ro.thimsy.build.version", "0.2.0");
    }
    void TearDown() override {
        setChangeHandler(nullptr);
        useFilesForTest("", "");
        StoreTest::TearDown();
    }
    void write(const std::string& path, const std::string& text) {
        FILE* f = fopen(path.c_str(), "wb");
        ASSERT_TRUE(f != nullptr) << path;
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
    }
    // An update file: its manifest is all that is read here.
    std::string updateFile(const std::string& name, const std::string& manifest, long mtime) {
        unsigned char h[512] = {};
        snprintf((char*)h, 100, "manifest");
        snprintf((char*)h + 100, 8, "%07o", 0644);
        snprintf((char*)h + 108, 8, "%07o", 0);
        snprintf((char*)h + 116, 8, "%07o", 0);
        snprintf((char*)h + 124, 12, "%011o", (unsigned)manifest.size());
        snprintf((char*)h + 136, 12, "%011o", 0);
        memset(h + 148, ' ', 8);
        h[156] = '0';
        memcpy(h + 257, "ustar\0" "00", 8);
        unsigned sum = 0;
        for (unsigned char b : h) sum += b;
        snprintf((char*)h + 148, 8, "%06o", sum);
        h[155] = ' ';
        std::string out((const char*)h, sizeof h);
        out += manifest;
        out.resize((out.size() + 511) / 512 * 512 + 1024, '\0');
        const std::string path = storage + "/AAAA-0001/" + name;
        write(path, out);
        struct utimbuf t = {mtime, mtime};
        utime(path.c_str(), &t);
        return path;
    }
    static std::string manifest(const std::string& kind, const std::string& version, const std::string& more,
                                const std::string& device = "anbernic-rg-arc-d") {
        return "format=2\nkind=" + kind + "\ndevice=" + device + "\nversion=" + version + "\n" + more;
    }

    std::string list, lookFile, package, storage;
};

emudefs::Definition ppsspp() {
    emudefs::Definition d;
    d.id = "ppsspp";
    d.launch.resize(1);
    d.launch[0].argv = {"/usr/bin/ppsspp", "{rom}"};
    return d;
}

TEST_F(ProgramsTest, TheListIsReadAndANewerFormatRefusedAsAWhole) {
    const Snapshot s = snap(look("ready"));
    ASSERT_EQ(4u, s.list.size());
    EXPECT_EQ("RetroArch", s.list[0].name);
    EXPECT_EQ("retroarch", s.list[1].group);
    EXPECT_EQ(24000000, s.list[2].size);
    ASSERT_TRUE(s.providing("/usr/lib/libretro/snes9x_libretro.so"));
    EXPECT_EQ("core-snes9x", s.providing("/usr/lib/libretro/snes9x_libretro.so")->id);
    EXPECT_FALSE(s.providing("/usr/bin/other"));

    std::vector<Program> out;
    std::string why;
    for (const char* bad : {"", "[]", R"({"format": 2, "programs": []})", R"({"format": 1})",
                            R"({"format": 1, "programs": [{"id": "a"}]})",
                            R"({"format": 1, "programs": [{"id": "a", "group": "a", "name": "A", "size": 1, "provides": ["bin/a"]}]})"}) {
        why.clear();
        EXPECT_FALSE(parseList(bad, &out, &why)) << bad;
        EXPECT_FALSE(why.empty()) << bad;
        EXPECT_TRUE(out.empty()) << bad;
    }
}

TEST_F(ProgramsTest, TheLookIsReadAndABrokenOneKnowsNothing) {
    EXPECT_EQ(Drive::Preparing, parseLook(look("preparing")).drive);
    EXPECT_EQ(Drive::NoDrive, parseLook(look("nodrive")).drive);
    EXPECT_EQ(Drive::None, parseLook(look("none")).drive);
    const Look ready = parseLook(look("ready", R"("ppsspp": "missing", "cog": "damaged", "retroarch": "other", "x": "ok")"));
    EXPECT_EQ(Drive::Ready, ready.drive);
    EXPECT_EQ(Condition::Missing, ready.programs.at("ppsspp"));
    EXPECT_EQ(Condition::Damaged, ready.programs.at("cog"));
    EXPECT_EQ(Condition::Other, ready.programs.at("retroarch"));
    EXPECT_EQ(Condition::Ok, ready.programs.at("x"));
    for (const char* bad : {"", "{", R"({"format": 2, "state": "ready"})", R"({"format": 1, "state": "later"})"})
        EXPECT_EQ(Drive::Unknown, parseLook(bad).drive) << bad;
}

// 7.1: missing from a drive that is ready is the one way not to be installed.
TEST_F(ProgramsTest, OnlyAProgramMissingFromAReadyDriveDoesNotCount) {
    const struct {
        const char* state;
        const char* condition;
        bool counts;
        const char* why;   // of a launch, "" when it goes on
    } rows[] = {
        {"preparing", "", true, "preparing"},
        {"nodrive", "", true, "nodrive"},
        {"none", "", true, "missing"},
        {"ready", "ok", true, ""},
        {"ready", "missing", false, "missing"},
        {"ready", "other", true, "other"},
        {"ready", "damaged", true, "damaged"},
        {"ready", "", true, ""},          // not named: nothing is held against it
        {"something", "ok", true, ""},    // no look yet
    };
    for (const auto& row : rows) {
        const std::string programs = *row.condition ? "\"ppsspp\": \"" + std::string(row.condition) + "\"" : "";
        const Snapshot s = snap(look(row.state, programs));
        EXPECT_EQ(row.counts, s.counts(*find(s, "ppsspp"))) << row.state << " " << row.condition;
        std::string why, id;
        EXPECT_EQ(*row.why != 0, s.refuses({"/usr/bin/ppsspp", "/storage/x.iso"}, &why, &id)) << row.state << " " << row.condition;
        EXPECT_EQ(row.why, why) << row.state << " " << row.condition;
        EXPECT_EQ(*row.why ? "ppsspp" : "", id);
        EXPECT_FALSE(s.refuses({"/usr/bin/other", "", "ppsspp"}, &why, &id));   // no program of the list
    }
    // The first word that cannot is named: RetroArch is there, its core is not.
    const Snapshot s = snap(look("ready", R"("retroarch": "ok", "core-snes9x": "missing")"));
    std::string why, id;
    EXPECT_TRUE(s.refuses({"/usr/bin/retroarch", "/usr/lib/libretro/snes9x_libretro.so"}, &why, &id));
    EXPECT_EQ("core-snes9x", id);
}

TEST_F(ProgramsTest, InstalledAsksTheListFirstAndTheFileSystemForTheRest) {
    const emudefs::Definition def = ppsspp();
    // A system without a list: the files alone.
    useFilesForTest("", "");
    EXPECT_FALSE(nanolinux::programs::installed(def, dir_.path()));
    const std::string bin = dir_ / "usr";
    mkdir(bin.c_str(), 0755);
    mkdir((bin + "/bin").c_str(), 0755);
    write(bin + "/bin/ppsspp", "x");
    chmod((bin + "/bin/ppsspp").c_str(), 0755);
    EXPECT_TRUE(nanolinux::programs::installed(def, dir_.path()));
    write(bin + "/own_libretro.so", "x");
    write(bin + "/empty_libretro.so", "");
    EXPECT_TRUE(coreThere("/usr/own_libretro.so", dir_.path()));
    EXPECT_FALSE(coreThere("/usr/empty_libretro.so", dir_.path()));

    write(list, kList);
    write(lookFile, look("ready", R"("ppsspp": "missing", "core-snes9x": "ok")"));
    useFilesForTest(list, lookFile);
    EXPECT_FALSE(nanolinux::programs::installed(def, dir_.path())) << "missing, whatever the system has at that path";
    EXPECT_TRUE(coreThere("/usr/lib/libretro/snes9x_libretro.so"));
    EXPECT_TRUE(coreThere("/usr/own_libretro.so", dir_.path())) << "a file no program provides";
    // Another format: as on a system without a list.
    write(list, R"({"format": 9, "programs": []})");
    useFilesForTest(list, lookFile);
    EXPECT_TRUE(current()->list.empty());
    EXPECT_TRUE(nanolinux::programs::installed(def, dir_.path()));
}

TEST_F(ProgramsTest, ANewLookIsReadWhenItsNumberIsRaised) {
    write(list, kList);
    write(lookFile, look("nodrive"));
    useFilesForTest(list, lookFile);
    int called = 0;
    setChangeHandler([&called]() { called++; });
    const unsigned changesWere = changes(), installsWere = installs();
    // The drive comes up with everything on it: a new look, the same programs.
    write(lookFile, look("ready", R"("ppsspp": "ok")"));
    property_set(kRevKey, "1");
    EXPECT_EQ(Drive::Ready, current()->look.drive);
    EXPECT_EQ(changesWere + 1, changes());
    EXPECT_EQ(installsWere, installs());
    EXPECT_EQ(0, called);
    // One is removed.
    const auto before = current();
    write(lookFile, look("ready", R"("ppsspp": "missing")"));
    property_set(kRevKey, "2");
    EXPECT_FALSE(nanolinux::programs::installed(ppsspp()));
    EXPECT_EQ(installsWere + 1, installs());
    EXPECT_EQ(1, called);
    EXPECT_TRUE(before->counts(*before->byId("ppsspp"))) << "a snapshot does not change";
    // The file is gone: nothing is known, so nothing is taken away.
    unlink(lookFile.c_str());
    property_set(kRevKey, "3");
    EXPECT_EQ(Drive::Unknown, current()->look.drive);
    EXPECT_TRUE(nanolinux::programs::installed(ppsspp()));
}

TEST_F(ProgramsTest, OneRowPerGroupWithItsState) {
    auto rowOf = [](const std::string& lookText, const std::string& group) {
        for (const seam::Row& r : rowsOf(snap(lookText)))
            if (r.group == group) return r;
        ADD_FAILURE() << group;
        return seam::Row();
    };
    const std::vector<seam::Row> rows = rowsOf(snap(look("ready")));
    ASSERT_EQ(3u, rows.size());
    EXPECT_EQ("cog", rows[0].name) << "by name, whatever its case";
    EXPECT_EQ("PPSSPP", rows[1].name);
    EXPECT_EQ("RetroArch", rows[2].name);
    EXPECT_EQ("1.21", rows[2].version);
    EXPECT_EQ(120, rows[2].bytes);
    EXPECT_EQ(seam::State::Installed, rows[2].state);
    EXPECT_EQ(seam::State::Partly, rowOf(look("ready", R"("core-snes9x": "missing")"), "retroarch").state);
    EXPECT_EQ(seam::State::Missing,
              rowOf(look("ready", R"("core-snes9x": "missing", "retroarch": "missing")"), "retroarch").state);
    EXPECT_EQ(seam::State::Other, rowOf(look("ready", R"("core-snes9x": "missing", "retroarch": "other")"), "retroarch").state);
    EXPECT_EQ(seam::State::Damaged,
              rowOf(look("ready", R"("core-snes9x": "damaged", "retroarch": "other")"), "retroarch").state);
    EXPECT_EQ(seam::State::Missing, rowOf(look("none"), "ppsspp").state);
    EXPECT_EQ(seam::State::Unknown, rowOf(look("nodrive"), "ppsspp").state);
}

TEST_F(ProgramsTest, TheTextsNameTheProgram) {
    write(list, kList);
    write(lookFile, look("none"));
    useFilesForTest(list, lookFile);
    EXPECT_EQ("PPSSPP is not on this card. You can get it back in Settings > Programs.",
              seam::troubleText("program:missing:ppsspp"));
    EXPECT_EQ("PPSSPP on this card belongs to another version of Thimsy. You can get the right one in Settings > Programs.",
              seam::troubleText("program:other:ppsspp"));
    EXPECT_EQ("The file of Snes9x is damaged. You can get it back in Settings > Programs.",
              seam::troubleText("program:damaged:core-snes9x"));
    EXPECT_EQ("PPSSPP is on the games drive, which is not ready.", seam::troubleText("program:nodrive:ppsspp"));
    EXPECT_EQ("The games drive is still being prepared. Try again in a few minutes.",
              seam::troubleText("program:preparing:ppsspp"));
    EXPECT_EQ("The game did not start", seam::troubleText("program:failed:ppsspp"));
    EXPECT_EQ("later is not on this card. You can get it back in Settings > Programs.",
              seam::troubleText("program:missing:later")) << "an id this list does not have";
    for (const char* other : {"", "game", "app", "ports_file", "busy"}) EXPECT_EQ("", seam::troubleText(other)) << other;

    EXPECT_EQ("Copy the file thimsy-linux-0.2.0-full-anbernic-rg-arc-d.update.tar to the card, then try again.",
              failedText("nofile"));
    EXPECT_EQ("This update file does not have the programs of the version you are using.", failedText("version"));
    EXPECT_EQ("Programs or an update are being copied. Try again when that is done.", failedText("busy"));
    EXPECT_EQ("This update file is for another device.", failedText("device"));
    EXPECT_EQ("The update file is damaged or incomplete. Copy it again.", failedText("damaged"));
    EXPECT_EQ("The update file could not be read.", failedText("format"));
    EXPECT_EQ("Writing to the card failed.", failedText("io"));
    EXPECT_NE(std::string::npos, failedText("space:700:120").find("700 MB")) << failedText("space:700:120");
    EXPECT_EQ("The programs could not be copied. Restart the system and try again.", failedText("timeout"));
}

TEST_F(ProgramsTest, TheEmptyDriveIsSaidOnceAStart) {
    write(list, kList);
    write(lookFile, look("none"));
    useFilesForTest(list, lookFile);
    EXPECT_EQ("There are no programs on this card yet. Copy the file thimsy-linux-0.2.0-full-anbernic-rg-arc-d.update.tar "
              "to the card, then choose Settings > Programs > Get All Back.", seam::emptyNotice());
    seam::emptyNoticeShown();
    EXPECT_EQ("", seam::emptyNotice());
    unlink((package + "/" + kNoticedFile).c_str());   // the next start's /run
    EXPECT_NE("", seam::emptyNotice());
    write(lookFile, look("nodrive"));
    useFilesForTest(list, lookFile);
    EXPECT_EQ("", seam::emptyNotice());
}

TEST_F(ProgramsTest, TheWholeFileOfThisVersionIsTakenFirst) {
    const std::vector<std::string> dirs = {storage + "/AAAA-0001", storage + "/not-there"};
    EXPECT_EQ("", pickSource(dirs, "anbernic-rg-arc-d", "0.2.0"));
    const std::string needs = "needs=programs\n";
    updateFile("old.update.tar", manifest("whole", "0.2.0", ""), 9000);               // its programs are in the system
    updateFile("other.update.tar", manifest("whole", "0.2.0", needs, "powkiddy-x"), 9000);
    write(storage + "/AAAA-0001/broken.update.tar", "nothing");
    EXPECT_EQ("", pickSource(dirs, "anbernic-rg-arc-d", "0.2.0"));
    const std::string later = updateFile("later.update.tar", manifest("whole", "0.3.0", needs), 5000);
    updateFile("earlier.update.tar", manifest("whole", "0.1.0", needs), 1000);
    EXPECT_EQ(later, pickSource(dirs, "anbernic-rg-arc-d", "0.2.0")) << "the newest: its programs may be the same";
    updateFile("changes.update.tar", manifest("changes", "0.2.0", needs), 4000);
    EXPECT_EQ(later, pickSource(dirs, "anbernic-rg-arc-d", "0.2.0"));
    const std::string own = updateFile("own.update.tar", manifest("whole", "0.2.0", needs), 2000);
    EXPECT_EQ(own, pickSource(dirs, "anbernic-rg-arc-d", "0.2.0"));
}

// The requests, answered as thimsy-session does.
class ProgramsRequestTest : public ProgramsTest {
   protected:
    void SetUp() override {
        ProgramsTest::SetUp();
        nanolinux::controlkeys::Handlers handlers;
        handlers.launch = [](const nanolinux::controlkeys::LaunchRequest&) {};
        handlers.runHook = [](const std::string&) {};
        nanolinux::controlkeys::install(handlers);
        write(list, kList);
        write(lookFile, look("ready"));
        useFilesForTest(list, lookFile);
        observer = nanocompat::addPropertyObserver(
            "sys.thimsy.session.request", [this](std::string_view, std::string_view value) {
                std::string request(value);
                const size_t nl = request.rfind('\n');
                if (nl != std::string::npos) request.erase(0, nl + 1);
                const size_t colon = request.find(':');
                if (colon == std::string::npos) return;
                verbs.push_back(request.substr(colon + 1));
                if (before) before();
                property_set("sys.thimsy.session.done", (request.substr(0, colon) + ":" + answer).c_str());
                if (after) after();
            });
    }
    void TearDown() override {
        nanocompat::removePropertyObserver(observer);
        nanolinux::controlkeys::uninstall();
        std::string group, error;
        seam::takeResult(&group, &error);
        ProgramsTest::TearDown();
    }
    int observer = -1;
    std::string answer = "ok";
    std::function<void()> before, after;   // the answer
    std::vector<std::string> verbs;
};

TEST_F(ProgramsRequestTest, RemoveIsAskedOfTheSession) {
    EXPECT_EQ("", seam::remove("ppsspp"));
    EXPECT_EQ(std::vector<std::string>{"programs:remove:ppsspp"}, verbs);
    answer = "error:busy";
    EXPECT_EQ("A program on this card is running. Close it and try again.", seam::remove("ppsspp"));
    answer = "error:io";
    EXPECT_EQ("PPSSPP could not be removed.", seam::remove("ppsspp"));
}

TEST_F(ProgramsRequestTest, GetNamesTheFileAndItsEndIsTakenOnce) {
    std::string group, error;
    EXPECT_NE(std::string::npos, seam::get("ppsspp").find("Copy the file thimsy-linux-0.2.0-full-"));
    EXPECT_TRUE(verbs.empty()) << "no file: nothing is asked";

    const std::string file = updateFile("own.update.tar", manifest("whole", "0.2.0", "needs=programs\n"), 2000);
    after = []() { property_set(kStateKey, "copying:0"); };
    EXPECT_EQ("", seam::get("ppsspp"));
    EXPECT_EQ(std::vector<std::string>{"programs:get:ppsspp"}, verbs);
    struct stat st;
    ASSERT_EQ(0, stat(file.c_str(), &st));
    EXPECT_EQ(file + "\n" + std::to_string((long long)st.st_size) + " 2000\n",
              compat_test::readFile(package + "/" + kSourceFile));
    property_set(kStateKey, "copying:41");
    EXPECT_EQ(41, seam::view().copying);
    EXPECT_EQ("ppsspp", seam::view().group);
    EXPECT_FALSE(seam::takeResult(&group, &error));
    EXPECT_EQ(failedText("busy"), seam::get("cog")) << "one at a time";
    property_set(kStateKey, "done");
    EXPECT_EQ(-1, seam::view().copying);
    ASSERT_TRUE(seam::takeResult(&group, &error));
    EXPECT_EQ("ppsspp", group);
    EXPECT_EQ("", error);
    EXPECT_FALSE(seam::takeResult(&group, &error));

    // The next one fails; the "done" of the last is not its answer.
    EXPECT_EQ("", seam::get("*"));
    EXPECT_FALSE(seam::takeResult(&group, &error));
    property_set(kStateKey, "failed:version");
    ASSERT_TRUE(seam::takeResult(&group, &error));
    EXPECT_EQ("*", group);
    EXPECT_EQ(failedText("version"), error);
}

TEST_F(ProgramsRequestTest, ARefusedOrSilentGetEnds) {
    std::string group, error;
    updateFile("own.update.tar", manifest("whole", "0.2.0", "needs=programs\n"), 2000);
    answer = "error:busy";
    EXPECT_EQ(failedText("busy"), seam::get("ppsspp"));
    EXPECT_EQ(-1, seam::view().copying);
    before = []() { property_set(kStateKey, "failed:busy"); };   // as the session does while an update is written
    EXPECT_EQ(failedText("busy"), seam::get("ppsspp"));
    EXPECT_FALSE(seam::takeResult(&group, &error)) << "said already";
    before = nullptr;
    answer = "ok";   // and then not a word
    EXPECT_EQ(failedText("timeout"), seam::get("ppsspp"));
    EXPECT_EQ(-1, seam::view().copying);
    EXPECT_FALSE(seam::takeResult(&group, &error));
    // Copying that another Nano asked for is shown, and its end is nobody's.
    property_set(kStateKey, "copying:7");
    EXPECT_EQ(7, seam::view().copying);
    EXPECT_EQ("", seam::view().group);
    property_set(kStateKey, "failed:io");
    ASSERT_TRUE(seam::takeResult(&group, &error));
    EXPECT_EQ("", group);
    EXPECT_EQ(failedText("io"), error);
}

}  // namespace
