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

// System Information's System Software lines (Settings > System Settings > System Information, also
// opened from Quick Menu > Device): the Thimsy release, the Thimsy commit the build was made from and
// the LineageOS version under it. The values come from the build's properties (mods/05-version.sh
// sets ro.thimsy.*); the caller reads them and passes the translated "Commit %s". No Android code, so
// the Android and Linux builds share it and the host tests run it.
#pragma once

#include <cctype>
#include <string>

namespace android {
namespace nanosysinfo {

// The properties the lines are made from ("" when a property is not set).
struct VersionProps {
    std::string thimsyVersion;        // ro.thimsy.version ("1.0a")
    std::string thimsyRelease;        // ro.thimsy.release ("test 45"), only when the build was given one
    std::string thimsyCommit;         // ro.thimsy.commit ("4bf96ed", "4bf96ed-dirty")
    std::string gammaosVersion;       // ro.gammaos.build.version, for a system without ro.thimsy.version
    std::string gammaosVariant;       // ro.gammaos.variant
    std::string lineageBuildVersion;  // ro.lineage.build.version ("21.0")
    std::string lineageVersion;       // ro.lineage.version ("21.0-20261002-UNOFFICIAL-arm64_bgN")
};

// The release this device runs: "Thimsy " + ro.thimsy.version, then ro.thimsy.release when there is
// one ("Thimsy 1.0a test 45"). A system without ro.thimsy.version shows the GammaOS base version and
// its variant ("Thimsy 1.4.4 (Full)"). "" when neither is set.
inline std::string releaseName(const VersionProps& p) {
    if (!p.thimsyVersion.empty()) {
        std::string name = "Thimsy " + p.thimsyVersion;
        if (!p.thimsyRelease.empty()) name += " " + p.thimsyRelease;
        return name;
    }
    if (p.gammaosVersion.empty()) return std::string();
    std::string name = "Thimsy " + p.gammaosVersion;
    if (!p.gammaosVariant.empty()) name += " (" + p.gammaosVariant + ")";
    return name;
}

// The LineageOS version the system is built on ("LineageOS 21.0"): ro.lineage.build.version, else the
// leading version of a stock ro.lineage.version. GammaOS and Thimsy rename ro.lineage.version, so that
// one counts only when it starts with a digit. "" when neither gives a version.
inline std::string lineageName(const VersionProps& p) {
    std::string ver = p.lineageBuildVersion;
    if (ver.empty() && !p.lineageVersion.empty() && isdigit((unsigned char)p.lineageVersion[0]))
        ver = p.lineageVersion.substr(0, p.lineageVersion.find('-'));
    return ver.empty() ? std::string() : "LineageOS " + ver;
}

// The commit line: commitFmt (trDyn("Commit %s"), translated in ps3xmb/i18n) with its %s replaced
// by the commit; a translation that lost its %s still names the commit after it. "" without a
// commit.
inline std::string commitLine(const std::string& commit, const std::string& commitFmt) {
    if (commit.empty()) return std::string();
    std::string line = commitFmt;
    const size_t at = line.find("%s");
    if (at == std::string::npos) return line + " " + commit;
    return line.replace(at, 2, commit);
}

// System Software's lines, in order: the release, the commit, the LineageOS version, one per line
// with no newline after the last. Lines with no value are left out; "" when none has one (the page
// then leaves System Software out).
inline std::string systemSoftwareLines(const VersionProps& p, const std::string& commitFmt) {
    std::string out;
    for (const std::string& line : {releaseName(p), commitLine(p.thimsyCommit, commitFmt), lineageName(p)}) {
        if (line.empty()) continue;
        if (!out.empty()) out += "\n";
        out += line;
    }
    return out;
}

}  // namespace nanosysinfo
}  // namespace android
