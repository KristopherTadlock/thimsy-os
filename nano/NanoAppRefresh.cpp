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

#include "NanoAppRefresh.h"

namespace android {
namespace nanoapprefresh {

namespace {

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

}  // namespace

const std::vector<std::string>& apps() {
    static const std::vector<std::string> kApps = {"org.devmiyax.yabasanshioro2"};
    return kApps;
}

std::string imageApk(const std::string& appsList, const std::string& pkg) {
    size_t from = 0;
    while (from < appsList.size()) {
        size_t nl = appsList.find('\n', from);
        if (nl == std::string::npos) nl = appsList.size();
        const std::string line = trim(appsList.substr(from, nl - from));
        from = nl + 1;
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> f;
        size_t a = 0;
        for (;;) {
            const size_t bar = line.find('|', a);
            f.push_back(trim(line.substr(a, bar == std::string::npos ? std::string::npos : bar - a)));
            if (bar == std::string::npos) break;
            a = bar + 1;
        }
        if (f.size() < 3 || f[1] != pkg) continue;
        // Only an APK in the image (setup installs from there): a plain path of letters, digits and ._-/, no
        // '..' (it is put in pm's command line, below).
        const std::string& src = f[2];
        if (src.rfind("/system/", 0) != 0 || src.size() < 13 || src.compare(src.size() - 4, 4, ".apk") != 0 ||
            src.find("..") != std::string::npos ||
            src.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-/") != std::string::npos)
            return "";
        return src;
    }
    return "";
}

std::string baseApk(const std::string& pmPathOut) {
    size_t from = 0;
    while (from < pmPathOut.size()) {
        size_t nl = pmPathOut.find('\n', from);
        if (nl == std::string::npos) nl = pmPathOut.size();
        const std::string line = trim(pmPathOut.substr(from, nl - from));
        from = nl + 1;
        if (line.rfind("package:", 0) != 0) continue;
        const std::string path = line.substr(8);
        if (path.size() >= 9 && path.compare(path.size() - 9, 9, "/base.apk") == 0) return path;
    }
    return "";
}

Report refresh(const Env& env, const std::string& appsListPath) {
    Report r;
    std::string list;
    if (!env.readFile(appsListPath, &list)) return r;
    bool done = false, waiting = false, failed = false;
    for (const auto& pkg : apps()) {
        const std::string src = imageApk(list, pkg);
        if (src.empty() || !env.exists(src)) continue;
        std::string out;
        const int pathStatus = env.run({"/system/bin/pm", "path", pkg}, &out, 30000);
        if (pathStatus == 1) continue;   // not installed: setup's
        if (pathStatus != 0) {           // the package service not answering, a timeout: later
            waiting = true;
            continue;
        }
        const std::string base = baseApk(out);
        if (base.empty() || env.sameBytes(base, src)) continue;
        if (env.stop()) {
            waiting = true;
            break;
        }
        if (env.running(pkg)) {
            r.notes.push_back(pkg + ": running; brought to the image's build at a later home");
            waiting = true;
            continue;
        }
        out.clear();
        if (env.installing) env.installing(pkg);
        // pm says why an install failed on stderr: merged into the answer (src is a checked plain path).
        const int status = env.run({"/system/bin/sh", "-c", "exec /system/bin/pm install -r " + src + " 2>&1"}, &out, 180000);
        if (status == 0 && has(out, "Success")) {
            r.notes.push_back(pkg + ": brought to the image's build (" + src + ")");
            done = true;
        } else if (has(out, "INSTALL_FAILED_VERSION_DOWNGRADE") || has(out, "INSTALL_FAILED_UPDATE_INCOMPATIBLE")) {
            // A newer version, or one signed with another key (its data would go with an uninstall): the user's.
            r.notes.push_back(pkg + ": left as it is (" + trim(out) + ")");
        } else {
            r.notes.push_back(pkg + ": install failed (" + trim(out) + ")");
            failed = true;
        }
        if (env.installing) env.installing("");
    }
    r.outcome = failed ? Outcome::kFailed : waiting ? Outcome::kWaiting : done ? Outcome::kDone : Outcome::kNothing;
    return r;
}

}  // namespace nanoapprefresh
}  // namespace android
