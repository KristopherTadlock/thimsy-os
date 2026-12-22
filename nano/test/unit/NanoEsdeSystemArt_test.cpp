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

// The themes' art for the systems of Nano's catalog, looked up in the theme zips under the names
// NanoEsdeSystemName_test.cpp tests. Apart from that file because it needs AOSP's libziparchive, which a
// Linux host has not: there this program alone is skipped, and the names are tested.

#include "NanoEsdeSystemName.h"

#include <stdlib.h>
#include <unistd.h>

#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <ziparchive/zip_archive.h>

#include "nano_test_catalog.h"

using namespace android::esdesys;
using nanotest::catalogPlatforms;
using nanotest::dataDir;
using nanotest::kNoEsdeSystem;

namespace {

// The member names of a zip, relative to the theme set (the folder holding capabilities.xml).
std::set<std::string> zipNames(const std::string& zip) {
    std::vector<std::string> all;
    ZipArchiveHandle za = nullptr;
    if (OpenArchive(zip.c_str(), &za) != 0) { CloseArchive(za); return {}; }
    void* cookie = nullptr;
    if (StartIteration(za, &cookie) == 0) {
        ZipEntry64 e;
        std::string name;
        while (Next(cookie, &e, &name) == 0) all.push_back(name);
        EndIteration(cookie);
    }
    CloseArchive(za);
    std::string top;
    for (const auto& n : all) {
        const size_t sl = n.find('/');
        if (n == "capabilities.xml") { top.clear(); break; }
        if (sl != std::string::npos && n.compare(sl, std::string::npos, "/capabilities.xml") == 0) top = n.substr(0, sl + 1);
    }
    std::set<std::string> names;
    for (const auto& n : all)
        if (n.size() > top.size() && n.compare(0, top.size(), top) == 0) names.insert(n.substr(top.size()));
    return names;
}

// The catalog platforms whose theme system has no art at pathOf(system) in the zip.
std::vector<std::string> platformsWithoutArt(const std::set<std::string>& names,
                                             std::string (*pathOf)(const std::string&)) {
    std::vector<std::string> missing;
    for (const auto& uid : catalogPlatforms()) {
        if (kNoEsdeSystem.count(uid)) continue;
        if (!names.count(pathOf(esdeThemeSystemName(uid, std::string())))) missing.push_back(uid);
    }
    return missing;
}

std::string slateLogo(const std::string& sys) { return sys + "/images/logo.svg"; }
std::string colorfulArt(const std::string& sys) { return "_inc/systems/images/" + sys + ".webp"; }

}  // namespace

TEST(EsdeSystemArt, BundledSlateHasALogoForEveryCatalogPlatform) {
    const std::set<std::string> names = zipNames(dataDir() + "/nano_esde_themes/slate-es-de.zip");
    ASSERT_TRUE(names.count("capabilities.xml")) << "slate-es-de.zip not found under " << dataDir();
    EXPECT_EQ(std::vector<std::string>(), platformsWithoutArt(names, slateLogo));
}

// Colorful ships in the thimsy build repo, not this tree: checked when the build cache is present
// (or NANO_TEST_COLORFUL_ZIP names the zip). The build leaves out quake.webp (id Software art).
TEST(EsdeSystemArt, ColorfulHasArtForEveryCatalogPlatform) {
    std::string zip;
    if (const char* env = getenv("NANO_TEST_COLORFUL_ZIP")) zip = env;
    else if (const char* home = getenv("HOME"))
        zip = std::string(home) +
              "/thimsy/work/cache/nano/colorful-simplified-es-de-669e7f6a2de57c5ab69fd865e70d1cd357dbabbb.zip";
    if (access(zip.c_str(), R_OK) != 0) GTEST_SKIP() << zip << " is not on this host";
    std::set<std::string> names = zipNames(zip);
    ASSERT_TRUE(names.count("capabilities.xml")) << zip;
    names.erase(colorfulArt("quake"));
    EXPECT_EQ(std::vector<std::string>({"quake"}), platformsWithoutArt(names, colorfulArt));
}
