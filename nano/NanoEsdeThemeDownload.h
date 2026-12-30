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
// The steps are Rust (rust/crates/nano-core/src/esde_theme_download.rs), without Android code or a platform
// call, so the unit test (test/unit/esde_theme_download_test.cpp) runs the real ones against fake Ops and a scratch
// folder. Everything blocks: call it from the
// downloader's worker thread, never per frame.
#pragma once

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "NanoFfiCall.h"

namespace android {
namespace nanoesdedl {

// Where the list is kept and a downloaded set goes, unless the platform keeps sets in the ES-DE folder's
// themes (nanoseam::themesOnStore). On Linux the same path: the image links /data to the data partition
// (/storage/.config/thimsy/data, S00base's first-boot tree; tools/nano-tree/path-roots.json).
constexpr const char* kThemeRoot = "/data/system/nano_esde_themes";
// The bundled sets (read only; Linux: /usr/share/thimsy/system/etc through the /system/etc link).
constexpr const char* kSystemThemeRoot = "/system/etc/nano_esde_themes";
// The list's address (no row writes it; prefs.json class P).
constexpr const char* kListUrlProp = "persist.gammaos.nano.esde.themes_url";
constexpr const char* kDefaultListUrl = "https://gitlab.com/es-de/themes/themes-list/-/raw/master/themes.json";
// The helpers' output and one line per failed step, for a failing install (as esdeRunProc's log).
constexpr const char* kDiagLog = "/data/local/tmp/esde_dl.log";
// A download counts when the file is bigger than this, whatever the helper's exit status (an error
// page is smaller; gammaos-net's status was not reliable under Nano's process context). The Rust has the
// same number and those below (tests/unit/test_rust.py).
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
template <class W> void wire(W& w, ListTheme& t) {
    w(t.name, t.reponame, t.url, t.author, t.variants, t.colorSchemes, t.aspectRatios, t.fontSizes);
}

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
    return nanoffi::call<std::vector<std::string>>(nano_ffi_esde_download_zip_urls, git);
}

// The folder inside `base` that holds a theme set (has capabilities.xml), `base` itself or one level
// down (a repository zip wraps everything in <repo>-<branch>/). Folders starting with a dot are
// skipped. "" when there is none.
inline std::string findThemeDir(const std::string& base) {
    return nanoffi::call<std::string>(nano_ffi_esde_download_find_theme, base);
}

// themes.json's sets. A set without a name, or whose reponame is not a plain folder name, is left
// out: the reponame becomes a folder the installer removes and replaces. false when the text is not
// a JSON object with a "themes" array (themes stays empty).
inline bool parseList(const std::string& text, std::vector<ListTheme>* themes) {
    auto listed = nanoffi::call<std::optional<std::vector<ListTheme>>>(nano_ffi_esde_download_read_list, text);
    *themes = listed ? std::move(*listed) : std::vector<ListTheme>();
    return listed.has_value();
}

// Whether a set named reponame is installed under any of the roots (its capabilities.xml is there).
inline bool installedIn(const std::string& reponame, const std::vector<std::string>& roots) {
    return nanoffi::call<bool>(nano_ffi_esde_download_installed, reponame, roots);
}

// The working folder an install uses under root, and the list's file. One folder for the home and the
// overlay: they never run at once (but for a developer's switch), and what one left the next one removes.
inline std::string stagingDir(const std::string& root) {
    return nanoffi::call<std::string>(nano_ffi_esde_download_staging, root);
}
inline std::string listFile(const std::string& root) {
    return nanoffi::call<std::string>(nano_ffi_esde_download_list_file, root);
}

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

// The Ops as the Rust asks for them (its Ops has the same numbers). What they use outlives the call.
inline nanoffi::Ask answers(const Ops& o) {
    return [&o](uint32_t which, nanoffi::In& in, nanoffi::Out& out) {
        const std::string path = which == 10 ? std::string() : in.take<std::string>();
        switch (which) {
            case 0: out(o.download(path, in.take<std::string>())); break;
            case 1: out(o.extract(path, in.take<std::string>())); break;
            case 2: out(o.makeDirs(path)); break;
            case 3: out(o.removeTree(path)); break;
            case 4: out(o.moveTo(path, in.take<std::string>())); break;
            case 5: out(o.fixOwnership(path)); break;
            case 6: out(o.removeFile(path)); break;
            case 7: out(o.fileSize(path)); break;
            case 8: {
                std::string text;
                o.readFile(path, &text);
                out(text);
                break;
            }
            case 9: out(o.findThemeDir(path)); break;
            case 10: {
                const int percent = in.take<int>();
                if (o.progress) o.progress(percent);
                break;
            }
        }
    };
}

// --- the list ---------------------------------------------------------------------------------------

struct ListFetch {
    std::vector<ListTheme> themes;
    int transportCode = -1;  // the download's code, for the error line
    size_t bytes = 0;        // the list file's size as read
};
template <class W> void wire(W& w, ListFetch& f) { w(f.themes, f.transportCode, f.bytes); }

// Fetches the list into root/.themes.json and parses it. The root is made first: on a fresh
// install nothing had made it, and gammaos-net's FileOutputStream(dest.part) failed with ENOENT
// (rc 5), so the list came back empty with Wi-Fi connected. An old list is removed first, so a failed
// fetch never shows it. The file is trusted when it parses, whatever the download's code.
// What an install left in the working folder when Nano ended under it (a game started) goes first: it
// can be hundreds of MB, and only another install removed it.
inline ListFetch fetchList(const std::string& url, const std::string& root, const Ops& o) {
    const nanoffi::Host host(answers(o));
    return nanoffi::call<ListFetch>(nano_ffi_esde_download_fetch, host, url, root);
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
    const nanoffi::Host host(answers(o));
    return nanoffi::call<Failure>(nano_ffi_esde_download_install, host, reponame, gitUrl, root);
}

}  // namespace nanoesdedl
}  // namespace android
