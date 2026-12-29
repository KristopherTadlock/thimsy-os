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

// The ES-DE menu's THEME DOWNLOADER (NanoMenuEsdeMenu.cpp): the theme list (ES-DE's themes.json)
// and the one-step install of a theme set from its git host's zip. The steps, their order and their
// checks are here, the same on every build; the work itself is done through Ops, which
// NanoMenuEsdeMenu.cpp fills with the platform seams (catch-up ESDE-THEMES, docs/linux/DECISIONS.md
// CU-ESDE-THEMES):
//
//   download      nanoseam::http::download with Request::systemNetwork (Android: gammaos-net
//                 download, as before; Linux: libcurl)
//   extract       nanoarc::extract (libziparchive on both builds; Android's unzip is ziptool on the
//                 same library)
//   makeDirs, removeTree, moveTo, fixOwnership
//                 nanoseam::fileops (Android: mkdir -p, rm -rf, mv, chown -R system:system and
//                 restorecon -R, as before; Linux: system calls, no owner change)
//
// No Android code and no platform call here, so the unit test (test/unit/esde_theme_download_test.cpp)
// runs the real steps against fake Ops and a scratch folder. Everything blocks: call it from the
// downloader's worker thread, never per frame.
#pragma once

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include <string>
#include <vector>

#include "NanoJson.h"
#include "NanoLaunch.h"   // nanolaunch::isValidRepoName

namespace android {
namespace nanoesdedl {

// Where a downloaded set goes. On Linux the same path: the image links /data to the data partition
// (/storage/.config/thimsy/data, S00base's first-boot tree; tools/nano-tree/path-roots.json), so the
// sets land in /storage/.config/thimsy/data/system/nano_esde_themes, beside Nano's other state.
// Device-local on both builds; the card's ES-DE/themes (OA-51, G14) is per_device_config_plan's
// phase 4, built on neither.
constexpr const char* kThemeRoot = "/data/system/nano_esde_themes";

// Where a set is installed: kThemeRoot, or the ES-DE folder's own themes (storeThemes; "" when that folder
// cannot be used now) when /data is small and that folder is on a drive. The Linux system's data partition
// has 128 MiB (CU-ONE-COPY) and is for what users must not reach (CU-DATA-ROOM-9): one theme's zip and its
// files could fill it, and no setting would be saved. No Android device's /data (dataBytes; 0 when not
// known) is under 1 GiB, so nothing changes there.
inline std::string installRoot(uint64_t dataBytes, const std::string& storeThemes) {
    const bool small = dataBytes != 0 && dataBytes < (1ull << 30);
    const bool drive = storeThemes.compare(0, 9, "/storage/") == 0 &&
                       storeThemes.compare(0, 18, "/storage/emulated/") != 0;
    return small && drive ? storeThemes : kThemeRoot;
}
// The bundled sets (read only; Linux: /usr/share/thimsy/system/etc through the /system/etc link).
constexpr const char* kSystemThemeRoot = "/system/etc/nano_esde_themes";
// The list's address (no row writes it; prefs.json class P).
constexpr const char* kListUrlProp = "persist.gammaos.nano.esde.themes_url";
constexpr const char* kDefaultListUrl = "https://gitlab.com/es-de/themes/themes-list/-/raw/master/themes.json";
// The helpers' output and one line per failed step, for a failing install (as esdeRunProc's log).
constexpr const char* kDiagLog = "/data/local/tmp/esde_dl.log";
// A download counts when the file is bigger than this, whatever the helper's exit status (an error
// page is smaller; gammaos-net's status was not reliable under Nano's process context).
constexpr int64_t kMinZipBytes = 1000;

// The progress the menu's bar shows at each step (0..100), as before the seams.
constexpr int kProgressStart = 5;
constexpr int kProgressDownloaded = 50;
constexpr int kProgressExtracted = 80;
constexpr int kProgressDone = 100;

// One theme set of themes.json.
struct ListTheme {
    std::string name, reponame, url, author;
    int variants = 0, colorSchemes = 0, aspectRatios = 0, fontSizes = 0;
};

// The work the steps need. NanoMenuEsdeMenu.cpp fills every member from the seams; a test fakes them.
struct Ops {
    // Fetches url into path and returns the transport's code (Http::Response::transportCode: the
    // helper's exit status on Android, the CURLcode on Linux). The file decides, not the code.
    std::function<int(const std::string& url, const std::string& path)> download;
    // Unpacks the zip into the existing folder dir. false: the archive could not be unpacked.
    std::function<bool(const std::string& zip, const std::string& dir)> extract;
    std::function<bool(const std::string& dir)> makeDirs;                       // mkdir -p
    std::function<bool(const std::string& path)> removeTree;                    // rm -rf
    std::function<bool(const std::string& from, const std::string& to)> moveTo;
    std::function<bool(const std::string& path)> fixOwnership;                  // the bundled sets' owner and label
    std::function<bool(const std::string& path)> removeFile;                    // unlink, a missing file is fine
    std::function<int64_t(const std::string& path)> fileSize;                   // -1: none
    std::function<bool(const std::string& path, std::string* text)> readFile;   // false: none
    std::function<std::string(const std::string& base)> findThemeDir;          // findThemeDir below
    std::function<void(int percent)> progress;                                  // may be empty
};

// --- the shared rules ------------------------------------------------------------------------------

// Candidate zip URLs for a theme's git repository (Nano has no git; GitHub and GitLab serve a
// branch as a zip): master, then main, since the default branch varies. A slash at the end of the
// repository's address is no part of its name.
inline std::vector<std::string> zipUrls(const std::string& git) {
    std::string u = git;
    while (!u.empty() && u.back() == '/') u.pop_back();
    if (u.size() > 4 && u.compare(u.size() - 4, 4, ".git") == 0) u = u.substr(0, u.size() - 4);
    const size_t slash = u.find_last_of('/');
    const std::string repo = (slash == std::string::npos) ? u : u.substr(slash + 1);
    std::vector<std::string> out;
    if (u.find("gitlab.com") != std::string::npos) {
        out.push_back(u + "/-/archive/master/" + repo + "-master.zip");
        out.push_back(u + "/-/archive/main/" + repo + "-main.zip");
    } else {  // GitHub and GitHub-compatible hosts
        out.push_back(u + "/archive/refs/heads/master.zip");
        out.push_back(u + "/archive/refs/heads/main.zip");
    }
    return out;
}

// The folder inside `base` that holds a theme set (has capabilities.xml), `base` itself or one level
// down (a repository zip wraps everything in <repo>-<branch>/). Folders starting with a dot are
// skipped. "" when there is none.
inline std::string findThemeDir(const std::string& base) {
    if (access((base + "/capabilities.xml").c_str(), F_OK) == 0) return base;
    DIR* d = opendir(base.c_str());
    if (!d) return std::string();
    std::string found;
    for (dirent* e = readdir(d); e; e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const std::string sub = base + "/" + e->d_name;
        if (access((sub + "/capabilities.xml").c_str(), F_OK) == 0) {
            found = sub;
            break;
        }
    }
    closedir(d);
    return found;
}

// themes.json's sets. A set without a name, or whose reponame is not a plain folder name, is left
// out: the reponame becomes a folder the installer removes and replaces. false when the text is not
// a JSON object with a "themes" array (themes stays empty).
inline bool parseList(const std::string& text, std::vector<ListTheme>* themes) {
    themes->clear();
    njson::Value root;
    if (!njson::parse(text, &root) || !root.isObject()) return false;
    const njson::Value* th = root.find("themes");
    if (!th || !th->isArray()) return false;
    for (const njson::Value& t : th->arr) {
        if (!t.isObject()) continue;
        auto str = [&](const char* k) {
            const njson::Value* v = t.find(k);
            return v ? v->asString() : std::string();
        };
        auto count = [&](const char* k) {
            const njson::Value* v = t.find(k);
            return (v && v->isArray()) ? static_cast<int>(v->arr.size()) : 0;
        };
        ListTheme e;
        e.name = str("name");
        e.reponame = str("reponame");
        e.url = str("url");
        e.author = str("author");
        e.variants = count("variants");
        e.colorSchemes = count("colorSchemes");
        e.aspectRatios = count("aspectRatios");
        e.fontSizes = count("fontSizes");
        if (e.name.empty() || !nanolaunch::isValidRepoName(e.reponame)) continue;
        themes->push_back(std::move(e));
    }
    return true;
}

// Whether a set named reponame is installed under any of the roots (its capabilities.xml is there).
inline bool installedIn(const std::string& reponame, const std::vector<std::string>& roots) {
    for (const std::string& r : roots) {
        if (access((r + "/" + reponame + "/capabilities.xml").c_str(), F_OK) == 0) return true;
    }
    return false;
}

// The working folder an install uses under root, and the list's file. One folder for the home and the
// overlay: they never run at once (but for a developer's switch), and what one left the next one removes.
inline std::string stagingDir(const std::string& root) { return root + "/.dl_stage"; }
inline std::string listFile(const std::string& root) { return root + "/.themes.json"; }

// The plain-file helpers NanoMenuEsdeMenu.cpp gives Ops (no platform difference).
inline int64_t fileSizeOf(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? static_cast<int64_t>(st.st_size) : -1;
}

inline bool readWhole(const std::string& path, std::string* text) {
    text->clear();
    FILE* f = fopen(path.c_str(), "rbe");
    if (!f) return false;
    char b[8192];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) text->append(b, n);
    fclose(f);
    return true;
}

inline bool removeFileIfThere(const std::string& path) { return unlink(path.c_str()) == 0 || errno == ENOENT; }

// --- the list ---------------------------------------------------------------------------------------

struct ListFetch {
    std::vector<ListTheme> themes;
    int transportCode = -1;  // the download's code, for the error line
    size_t bytes = 0;        // the list file's size as read
};

// Fetches the list into root/.themes.json and parses it. The root is made first: on a fresh
// install nothing had made it, and gammaos-net's FileOutputStream(dest.part) failed with ENOENT
// (rc 5), so the list came back empty with Wi-Fi connected. An old list is removed first, so a failed
// fetch never shows it. The file is trusted when it parses, whatever the download's code.
// What an install left in the working folder when Nano ended under it (a game started) goes first: it
// can be hundreds of MB, and only another install removed it.
inline ListFetch fetchList(const std::string& url, const std::string& root, const Ops& o) {
    ListFetch r;
    o.removeTree(stagingDir(root));
    o.makeDirs(root);
    const std::string tmp = listFile(root);
    o.removeFile(tmp);
    r.transportCode = o.download(url, tmp);
    std::string text;
    o.readFile(tmp, &text);
    r.bytes = text.size();
    parseList(text, &r.themes);
    return r;
}

// --- the install ------------------------------------------------------------------------------------

enum class Failure {
    None,
    BadName,   // the reponame is not a plain folder name: nothing was touched
    Download,  // no empty working folder, or neither zip URL gave a file over kMinZipBytes
    Extract,   // the zip could not be unpacked
    NoTheme,   // no capabilities.xml at the top or one level down
    Move,      // the old set could not be removed, or the new one not moved into place
};

// Installs the set `reponame` from its repository `gitUrl` into root/<reponame>:
//   1. root/.dl_stage is removed and root/.dl_stage/tree made. When either fails nothing is downloaded:
//      extract keeps files that are there, so an old set's files would mix with the new one's;
//   2. each zip URL in turn is downloaded to .dl_stage/theme.zip until one is over kMinZipBytes;
//   3. the zip is unpacked into .dl_stage/tree (beside the zip, never into the folder that holds it,
//      so a set with capabilities.xml at the zip's top does not carry the zip along);
//   4. the set's folder is found, the old root/<reponame> removed and the set moved there. Not when the
//      old one could not be removed: Android's mv would put the new set inside it and report success;
//   5. .dl_stage is removed and the set given the bundled sets' owner and label.
// Any failure removes .dl_stage and leaves an installed set as it was, except Failure::Move (step 4),
// which has removed it, or part of it, already, as before the seams.
inline Failure install(const std::string& reponame, const std::string& gitUrl, const std::string& root,
                       const Ops& o) {
    if (!nanolaunch::isValidRepoName(reponame)) return Failure::BadName;
    auto report = [&](int p) {
        if (o.progress) o.progress(p);
    };
    const std::string staging = stagingDir(root);
    const std::string zip = staging + "/theme.zip";
    const std::string tree = staging + "/tree";
    if (!o.removeTree(staging) || !o.makeDirs(tree)) {
        o.removeTree(staging);
        return Failure::Download;
    }
    report(kProgressStart);
    bool got = false;
    for (const std::string& url : zipUrls(gitUrl)) {
        o.download(url, zip);
        if (o.fileSize(zip) > kMinZipBytes) {
            got = true;
            break;
        }
    }
    if (!got) {
        o.removeTree(staging);
        return Failure::Download;
    }
    report(kProgressDownloaded);
    if (!o.extract(zip, tree)) {
        o.removeTree(staging);
        return Failure::Extract;
    }
    report(kProgressExtracted);
    const std::string themeDir = o.findThemeDir(tree);
    if (themeDir.empty()) {
        o.removeTree(staging);
        return Failure::NoTheme;
    }
    const std::string target = root + "/" + reponame;
    if (!o.removeTree(target) || !o.moveTo(themeDir, target)) {
        o.removeTree(staging);
        return Failure::Move;
    }
    o.removeTree(staging);
    o.fixOwnership(target);
    report(kProgressDone);
    return Failure::None;
}

}  // namespace nanoesdedl
}  // namespace android
