// The ES-DE menu's theme downloader (NanoEsdeThemeDownload.h; catch-up ESDE-THEMES,
// docs/linux/DECISIONS.md CU-ESDE-THEMES): the zip URLs, the list's parsing, where a set is found
// in an unpacked zip, and the install's and the list's steps in their order, with fake Ops (the
// seams: Http, FileOps, nanoarc) and a scratch folder. The steps are the same on Android and Linux;
// only the Ops differ. The real seams are not run together anywhere yet: the host scenario for them,
// esde_theme_download.jsonl, waits in pending.json until nano-headless is built with nanoarc.

#include <gtest/gtest.h>

#include <errno.h>
#include <ftw.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#include "NanoEsdeThemeDownload.h"
#include "nano_test_fs.h"

using namespace android::nanoesdedl;

namespace {

bool writeFile(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return fclose(f) == 0 && ok;
}

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

// Ops that record each call as one line and answer from the test's script. The paths are only
// strings: nothing touches the disk unless a test says so.
struct FakeOps {
    std::vector<std::string> calls;
    std::map<std::string, int64_t> sizeAfterDownload;  // url -> the size the zip has afterwards
    int downloadCode = 0;
    bool extractOk = true;
    bool moveOk = true;
    bool makeDirsOk = true;
    std::string notRemoved;   // removeTree fails for this path
    std::string themeDir = "/r/.dl_stage/tree/mini-es-de-master";
    std::string listText;
    std::vector<int> progress;
    int64_t zipSize = -1;

    Ops ops() {
        Ops o;
        o.download = [this](const std::string& url, const std::string& path) {
            calls.push_back("download " + url + " -> " + path);
            auto it = sizeAfterDownload.find(url);
            if (it != sizeAfterDownload.end()) zipSize = it->second;
            return downloadCode;
        };
        o.extract = [this](const std::string& zip, const std::string& dir) {
            calls.push_back("extract " + zip + " -> " + dir);
            return extractOk;
        };
        o.makeDirs = [this](const std::string& d) {
            calls.push_back("makeDirs " + d);
            return makeDirsOk;
        };
        o.removeTree = [this](const std::string& p) {
            calls.push_back("removeTree " + p);
            return p != notRemoved;
        };
        o.moveTo = [this](const std::string& a, const std::string& b) {
            calls.push_back("moveTo " + a + " -> " + b);
            return moveOk;
        };
        o.fixOwnership = [this](const std::string& p) {
            calls.push_back("fixOwnership " + p);
            return true;
        };
        o.removeFile = [this](const std::string& p) {
            calls.push_back("removeFile " + p);
            return true;
        };
        o.fileSize = [this](const std::string&) { return zipSize; };
        o.readFile = [this](const std::string& p, std::string* text) {
            calls.push_back("readFile " + p);
            *text = listText;
            return !listText.empty();
        };
        o.findThemeDir = [this](const std::string& base) {
            calls.push_back("findThemeDir " + base);
            return themeDir;
        };
        o.progress = [this](int p) { progress.push_back(p); };
        return o;
    }
};

const char* const kGit = "https://github.com/someone/mini-es-de.git";
const char* const kMaster = "https://github.com/someone/mini-es-de/archive/refs/heads/master.zip";
const char* const kMain = "https://github.com/someone/mini-es-de/archive/refs/heads/main.zip";

}  // namespace

// --- the shared rules ---------------------------------------------------------------------------------

TEST(EsdeThemeDownload, ZipUrlsTryMasterThenMain) {
    EXPECT_EQ(zipUrls(kGit), (std::vector<std::string>{kMaster, kMain}));
    // Without ".git" the same.
    EXPECT_EQ(zipUrls("https://github.com/someone/mini-es-de"), (std::vector<std::string>{kMaster, kMain}));
    // GitLab names the archive after the repository and the branch.
    EXPECT_EQ(zipUrls("https://gitlab.com/es-de/themes/slate-es-de.git"),
              (std::vector<std::string>{"https://gitlab.com/es-de/themes/slate-es-de/-/archive/master/slate-es-de-master.zip",
                                        "https://gitlab.com/es-de/themes/slate-es-de/-/archive/main/slate-es-de-main.zip"}));
}

TEST(EsdeThemeDownload, TheListKeepsOnlySetsWithANameAndAPlainFolderName) {
    const std::string text = R"({"themes": [
        {"name": "Mini", "reponame": "mini-es-de", "url": "https://github.com/someone/mini-es-de.git",
         "author": "someone", "variants": ["a", "b"], "colorSchemes": ["dark"], "aspectRatios": [],
         "fontSizes": ["medium", "large", "small"]},
        {"name": "", "reponame": "no-name"},
        {"name": "Climber", "reponame": "../etc"},
        {"name": "Hidden", "reponame": ".hidden"},
        {"name": "Slash", "reponame": "a/b"},
        "not an object",
        {"name": "Plain", "reponame": "plain_1.0"}
    ]})";
    std::vector<ListTheme> themes;
    ASSERT_TRUE(parseList(text, &themes));
    ASSERT_EQ(themes.size(), 2u);
    EXPECT_EQ(themes[0].name, "Mini");
    EXPECT_EQ(themes[0].reponame, "mini-es-de");
    EXPECT_EQ(themes[0].url, "https://github.com/someone/mini-es-de.git");
    EXPECT_EQ(themes[0].author, "someone");
    EXPECT_EQ(themes[0].variants, 2);
    EXPECT_EQ(themes[0].colorSchemes, 1);
    EXPECT_EQ(themes[0].aspectRatios, 0);
    EXPECT_EQ(themes[0].fontSizes, 3);
    EXPECT_EQ(themes[1].reponame, "plain_1.0");
}

TEST(EsdeThemeDownload, ABrokenListIsEmpty) {
    std::vector<ListTheme> themes{ListTheme()};
    EXPECT_FALSE(parseList("", &themes));
    EXPECT_TRUE(themes.empty());
    EXPECT_FALSE(parseList("<html>404</html>", &themes));
    EXPECT_FALSE(parseList(R"({"sets": []})", &themes));
    EXPECT_FALSE(parseList(R"({"themes": {}})", &themes));
    EXPECT_FALSE(parseList(R"([{"name": "x", "reponame": "x"}])", &themes));
    EXPECT_TRUE(parseList(R"({"themes": []})", &themes));
    EXPECT_TRUE(themes.empty());
}

TEST(EsdeThemeDownload, TheSetIsFoundAtTheTopOrOneLevelDown) {
    nanotest::TempDir tmp("esdedl_find");
    ASSERT_FALSE(tmp.path().empty());
    // Nothing there.
    EXPECT_EQ(findThemeDir(tmp.path()), "");
    EXPECT_EQ(findThemeDir(tmp / "missing"), "");
    // A repository zip: everything under <repo>-<branch>/; a folder starting with a dot is skipped.
    ASSERT_EQ(mkdir((tmp / ".git").c_str(), 0755), 0);
    ASSERT_TRUE(writeFile(tmp / ".git/capabilities.xml", "<x/>"));
    EXPECT_EQ(findThemeDir(tmp.path()), "");
    ASSERT_EQ(mkdir((tmp / "mini-es-de-main").c_str(), 0755), 0);
    ASSERT_TRUE(writeFile(tmp / "mini-es-de-main/capabilities.xml", "<themeCapabilities/>"));
    EXPECT_EQ(findThemeDir(tmp.path()), tmp / "mini-es-de-main");
    // Two levels down is not looked at.
    nanotest::TempDir deep("esdedl_deep");
    ASSERT_EQ(mkdir((deep / "a").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((deep / "a/b").c_str(), 0755), 0);
    ASSERT_TRUE(writeFile(deep / "a/b/capabilities.xml", "<x/>"));
    EXPECT_EQ(findThemeDir(deep.path()), "");
    // At the top it is the folder itself.
    ASSERT_TRUE(writeFile(tmp / "capabilities.xml", "<x/>"));
    EXPECT_EQ(findThemeDir(tmp.path()), tmp.path());
}

TEST(EsdeThemeDownload, InstalledMeansACapabilitiesFileUnderAnyRoot) {
    nanotest::TempDir a("esdedl_rootA"), b("esdedl_rootB");
    ASSERT_EQ(mkdir((b / "mini-es-de").c_str(), 0755), 0);
    EXPECT_FALSE(installedIn("mini-es-de", {a.path(), b.path()}));   // a folder alone is not a set
    ASSERT_TRUE(writeFile(b / "mini-es-de/capabilities.xml", "<x/>"));
    EXPECT_TRUE(installedIn("mini-es-de", {a.path(), b.path()}));
    EXPECT_FALSE(installedIn("mini-es-de", {a.path()}));
    EXPECT_FALSE(installedIn("other", {a.path(), b.path()}));
}

TEST(EsdeThemeDownload, TheRootsAreAndroidsPaths) {
    // Linux reaches the same paths through the image's /data and /system/etc links (path-roots.json).
    // The folder's name is not spelt out here: a test that names an asset folder in a literal waits
    // for the assets (G1c-6). The host scenario esde_theme_download.jsonl has the whole path, but is not
    // played yet (pending.json).
    const std::string data(kThemeRoot), bundled(kSystemThemeRoot);
    EXPECT_EQ(data.compare(0, 13, "/data/system/"), 0) << data;
    EXPECT_EQ(bundled.compare(0, 12, "/system/etc/"), 0) << bundled;
    EXPECT_EQ(data.substr(13), bundled.substr(12));   // the same folder name in both
    EXPECT_EQ(stagingDir(kThemeRoot), data + "/.dl_stage");
    EXPECT_EQ(listFile(kThemeRoot), data + "/.themes.json");
    EXPECT_STREQ(kDefaultListUrl, "https://gitlab.com/es-de/themes/themes-list/-/raw/master/themes.json");
}

// --- the list -------------------------------------------------------------------------------------

TEST(EsdeThemeDownload, TheListMakesTheRootThenReplacesTheOldList) {
    FakeOps f;
    f.listText = R"({"themes": [{"name": "Mini", "reponame": "mini-es-de", "url": "u"}]})";
    f.downloadCode = 0;
    const ListFetch r = fetchList("https://h/themes.json", "/r", f.ops());
    EXPECT_EQ(f.calls, (std::vector<std::string>{
                           "removeTree /r/.dl_stage",   // what an install left when Nano ended under it
                           "makeDirs /r",   // before the download: gammaos-net could not write into a missing root
                           "removeFile /r/.themes.json",
                           "download https://h/themes.json -> /r/.themes.json",
                           "readFile /r/.themes.json",
                       }));
    ASSERT_EQ(r.themes.size(), 1u);
    EXPECT_EQ(r.themes[0].reponame, "mini-es-de");
    EXPECT_EQ(r.transportCode, 0);
    EXPECT_EQ(r.bytes, f.listText.size());
}

TEST(EsdeThemeDownload, AListThatParsesIsTrustedWhateverTheCode) {
    FakeOps f;
    f.listText = R"({"themes": [{"name": "Mini", "reponame": "mini-es-de"}]})";
    f.downloadCode = 5;
    const ListFetch r = fetchList("https://h/themes.json", "/r", f.ops());
    EXPECT_EQ(r.themes.size(), 1u);
    EXPECT_EQ(r.transportCode, 5);
}

TEST(EsdeThemeDownload, AFailedListIsEmptyWithItsCode) {
    FakeOps f;
    f.downloadCode = 6;   // could not resolve the host
    const ListFetch r = fetchList("https://h/themes.json", "/r", f.ops());
    EXPECT_TRUE(r.themes.empty());
    EXPECT_EQ(r.transportCode, 6);
    EXPECT_EQ(r.bytes, 0u);
}

// --- the install ----------------------------------------------------------------------------------

TEST(EsdeThemeDownload, InstallRunsTheStepsInOrder) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = 120;      // an error page: too small, so main is tried
    f.sizeAfterDownload[kMain] = 250000;
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::None);
    EXPECT_EQ(f.calls, (std::vector<std::string>{
                           "removeTree /r/.dl_stage",
                           "makeDirs /r/.dl_stage/tree",
                           std::string("download ") + kMaster + " -> /r/.dl_stage/theme.zip",
                           std::string("download ") + kMain + " -> /r/.dl_stage/theme.zip",
                           "extract /r/.dl_stage/theme.zip -> /r/.dl_stage/tree",
                           "findThemeDir /r/.dl_stage/tree",
                           "removeTree /r/mini-es-de",
                           "moveTo /r/.dl_stage/tree/mini-es-de-master -> /r/mini-es-de",
                           "removeTree /r/.dl_stage",
                           "fixOwnership /r/mini-es-de",
                       }));
    EXPECT_EQ(f.progress, (std::vector<int>{kProgressStart, kProgressDownloaded, kProgressExtracted, kProgressDone}));
}

TEST(EsdeThemeDownload, TheFirstGoodZipIsKept) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = 5000;
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::None);
    for (const std::string& c : f.calls) EXPECT_EQ(c.find(kMain), std::string::npos) << c;
}

TEST(EsdeThemeDownload, ExactlyTheMinimumIsNotAZip) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = kMinZipBytes;
    f.sizeAfterDownload[kMain] = kMinZipBytes;
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::Download);
}

TEST(EsdeThemeDownload, NoZipRemovesTheStagingAndTouchesNoSet) {
    FakeOps f;   // no file after either download
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::Download);
    EXPECT_EQ(f.calls.back(), "removeTree /r/.dl_stage");
    for (const std::string& c : f.calls) {
        EXPECT_EQ(c.find("extract"), std::string::npos) << c;
        EXPECT_EQ(c.find("/r/mini-es-de"), std::string::npos) << c;
    }
    EXPECT_EQ(f.progress, (std::vector<int>{kProgressStart}));
}

TEST(EsdeThemeDownload, AZipThatDoesNotUnpackLeavesTheOldSet) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = 5000;
    f.extractOk = false;
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::Extract);
    EXPECT_EQ(f.calls.back(), "removeTree /r/.dl_stage");
    for (const std::string& c : f.calls) EXPECT_EQ(c.find("/r/mini-es-de"), std::string::npos) << c;
}

TEST(EsdeThemeDownload, AZipWithoutASetLeavesTheOldSet) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = 5000;
    f.themeDir.clear();
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::NoTheme);
    EXPECT_EQ(f.calls.back(), "removeTree /r/.dl_stage");
    for (const std::string& c : f.calls) EXPECT_EQ(c.find("/r/mini-es-de"), std::string::npos) << c;
}

TEST(EsdeThemeDownload, AFailedMoveIsReported) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = 5000;
    f.moveOk = false;
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::Move);
    EXPECT_EQ(f.calls.back(), "removeTree /r/.dl_stage");
    for (const std::string& c : f.calls) EXPECT_EQ(c.find("fixOwnership"), std::string::npos) << c;
}

TEST(EsdeThemeDownload, ABadNameTouchesNothing) {
    for (const char* name : {"", "../x", ".dl_stage", "a/b", "a b"}) {
        FakeOps f;
        EXPECT_EQ(install(name, kGit, "/r", f.ops()), Failure::BadName) << name;
        EXPECT_TRUE(f.calls.empty()) << name;
    }
}

// The steps on a real folder: the plain-file helpers, findThemeDir and rename stand in for the seams
// (FileOps' Linux side is rename and nftw too); "extract" writes what a GitHub zip holds.
static Ops realOps() {
    Ops o;
    o.download = [](const std::string& url, const std::string& path) {
        if (url != kMain) return 22;   // master: 404, no file (Linux keeps no part file)
        return writeFile(path, std::string(4096, 'z')) ? 0 : 23;
    };
    o.extract = [](const std::string& zip, const std::string& dir) {
        if (!exists(zip)) return false;
        const std::string top = dir + "/mini-es-de-main";
        return mkdir(top.c_str(), 0755) == 0 && writeFile(top + "/capabilities.xml", "<themeCapabilities/>") &&
               writeFile(top + "/theme.xml", "<theme/>");
    };
    o.makeDirs = [](const std::string& d) {
        // mkdir -p for the two levels the install makes.
        mkdir(d.substr(0, d.find_last_of('/')).c_str(), 0755);
        return mkdir(d.c_str(), 0755) == 0 || errno == EEXIST;
    };
    o.removeTree = [](const std::string& p) {
        if (!exists(p)) return true;
        nftw(p.c_str(), [](const char* q, const struct stat*, int, struct FTW*) { return remove(q); }, 16,
             FTW_DEPTH | FTW_PHYS);
        return !exists(p);
    };
    o.moveTo = [](const std::string& a, const std::string& b) { return rename(a.c_str(), b.c_str()) == 0; };
    o.fixOwnership = [](const std::string& p) { return exists(p); };
    o.removeFile = removeFileIfThere;
    o.fileSize = fileSizeOf;
    o.readFile = readWhole;
    o.findThemeDir = findThemeDir;
    return o;
}

// What Nano leaves when it ends while it unpacks "mini-es-de", beside a set that is installed.
static void leaveAnInterruptedInstall(const std::string& root) {
    for (const char* d : {"", "/other-es-de", "/.dl_stage", "/.dl_stage/tree", "/.dl_stage/tree/mini-es-de-main"}) {
        ASSERT_EQ(mkdir((root + d).c_str(), 0755), 0) << d;
    }
    ASSERT_TRUE(writeFile(root + "/other-es-de/capabilities.xml", "<themeCapabilities/>"));
    ASSERT_TRUE(writeFile(root + "/.dl_stage/theme.zip", std::string(4096, 'z')));
    ASSERT_TRUE(writeFile(root + "/.dl_stage/tree/mini-es-de-main/half.xml", "half"));
}

TEST(EsdeThemeDownload, InstallOnARealFolderReplacesTheSet) {
    nanotest::TempDir tmp("esdedl_real");
    const std::string root = tmp / "themes";
    ASSERT_EQ(mkdir(root.c_str(), 0755), 0);
    // An old copy of the set, which the install replaces.
    ASSERT_EQ(mkdir((root + "/mini-es-de").c_str(), 0755), 0);
    ASSERT_TRUE(writeFile(root + "/mini-es-de/old.xml", "old"));

    ASSERT_EQ(install("mini-es-de", kGit, root, realOps()), Failure::None);
    EXPECT_TRUE(exists(root + "/mini-es-de/capabilities.xml"));
    EXPECT_TRUE(exists(root + "/mini-es-de/theme.xml"));
    EXPECT_FALSE(exists(root + "/mini-es-de/old.xml"));
    EXPECT_FALSE(exists(root + "/mini-es-de/theme.zip"));   // the zip never travels with the set
    EXPECT_FALSE(exists(stagingDir(root)));
    EXPECT_TRUE(installedIn("mini-es-de", {root}));
}

// --- what a device can meet ---------------------------------------------------------------------------

TEST(EsdeThemeDownload, ASlashAtTheEndOfTheAddressIsNoPartOfTheName) {
    for (const char* git : {"https://github.com/someone/mini-es-de/", "https://github.com/someone/mini-es-de.git/",
                            "https://github.com/someone/mini-es-de//"}) {
        EXPECT_EQ(zipUrls(git), (std::vector<std::string>{kMaster, kMain})) << git;
    }
    // GitLab's address repeats the name, which was empty.
    EXPECT_EQ(zipUrls("https://gitlab.com/es-de/themes/slate-es-de/"),
              zipUrls("https://gitlab.com/es-de/themes/slate-es-de.git"));
    EXPECT_EQ(zipUrls("").size(), 2u);   // no address: two that fail, no crash
}

// extract keeps the files that are there: over a working folder that was not emptied, the files of the
// set in it would end up in this one.
TEST(EsdeThemeDownload, AWorkingFolderThatCannotBeEmptiedStopsTheInstall) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = 5000;
    f.notRemoved = "/r/.dl_stage";
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::Download);
    for (const std::string& c : f.calls) {
        EXPECT_EQ(c.find("download"), std::string::npos) << c;
        EXPECT_EQ(c.find("extract"), std::string::npos) << c;
        EXPECT_EQ(c.find("/r/mini-es-de"), std::string::npos) << c;
    }
}

TEST(EsdeThemeDownload, AWorkingFolderThatCannotBeMadeStopsTheInstall) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = 5000;
    f.makeDirsOk = false;   // no room left
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::Download);
    EXPECT_EQ(f.calls, (std::vector<std::string>{
                           "removeTree /r/.dl_stage",
                           "makeDirs /r/.dl_stage/tree",
                           "removeTree /r/.dl_stage",
                       }));
}

// Android's mv moves a folder into one that is there, and reports success.
TEST(EsdeThemeDownload, AnOldSetThatCannotBeRemovedGetsNoSetInsideIt) {
    FakeOps f;
    f.sizeAfterDownload[kMaster] = 5000;
    f.notRemoved = "/r/mini-es-de";
    EXPECT_EQ(install("mini-es-de", kGit, "/r", f.ops()), Failure::Move);
    EXPECT_EQ(f.calls.back(), "removeTree /r/.dl_stage");
    for (const std::string& c : f.calls) EXPECT_EQ(c.find("moveTo"), std::string::npos) << c;
}

// On Linux's data partition a theme's zip and files leave no room for the settings.
TEST(EsdeThemeDownload, ASmallDataPartitionPutsSetsInTheEsdeFolderOnTheDrive) {
    const uint64_t mb = 1024 * 1024;
    const std::string drive = "/storage/games-external/ES-DE/themes";
    EXPECT_EQ(installRoot(114 * mb, drive), drive);
    EXPECT_EQ(installRoot(114 * mb, ""), kThemeRoot);   // no ES-DE folder, or its card is out
    EXPECT_EQ(installRoot(114 * mb, "/storage/emulated/0/ES-DE/themes"), kThemeRoot);   // the same partition
    EXPECT_EQ(installRoot(100000 * mb, drive), kThemeRoot);   // Android
    EXPECT_EQ(installRoot(0, drive), kThemeRoot);
}

// The home and the overlay never run at once: what one left when a game started (or ended) under its
// install is the other's to remove, with the list even when there is no Wi-Fi.
TEST(EsdeThemeDownload, WhatAnInterruptedInstallLeftGoesWithTheListFetch) {
    nanotest::TempDir tmp("esdedl_left");
    const std::string root = tmp / "themes";
    leaveAnInterruptedInstall(root);
    const ListFetch r = fetchList("https://h/themes.json", root, realOps());
    EXPECT_NE(r.transportCode, 0);   // realOps' download has no such address
    EXPECT_FALSE(exists(root + "/.dl_stage"));
    EXPECT_TRUE(exists(root + "/other-es-de/capabilities.xml"));   // an installed set stays
}

TEST(EsdeThemeDownload, WhatAnInterruptedInstallLeftIsNotInTheNextSet) {
    nanotest::TempDir tmp("esdedl_next");
    const std::string root = tmp / "themes";
    leaveAnInterruptedInstall(root);
    ASSERT_EQ(install("mini-es-de", kGit, root, realOps()), Failure::None);
    EXPECT_TRUE(exists(root + "/mini-es-de/theme.xml"));
    EXPECT_FALSE(exists(root + "/mini-es-de/half.xml"));
    EXPECT_FALSE(exists(root + "/.dl_stage"));
}
