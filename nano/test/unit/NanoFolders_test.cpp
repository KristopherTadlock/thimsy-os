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

// platform/seams/Folders.h: the folder names of each platform. The header is read three times, once as
// each platform's build reads it.
#include <gtest/gtest.h>

#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <thread>
#include <vector>

#define EVERY_NAME                                                                                      \
    {NANO_STATE_DIR, NANO_STATE("nano_systems.json"), NANO_STATE("nano_xmb/%s/%s"), NANO_STATE(""),     \
     NANO_CACHE("nano_xmb_cache"), NANO_SCRATCH("nano_shot.ppm"), NANO_ASSET("nano_xmb/icons/%s"),      \
     NANO_INTERNAL_RAW, NANO_INTERNAL_RAW "/ROMs/", NANO_VOLUMES_RAW, NANO_VOLUMES_RAW "/"}

#include "platform/seams/StorageNames.h"

#undef NANO_FEATURES_ANDROID
#undef NANO_FEATURES_LINUX
#include "platform/seams/Folders.h"
// constexpr: put together by the compiler, so nothing is made or looked up when Nano runs.
static constexpr const char* kFirmware[] = EVERY_NAME;
static_assert(NANO_VOLUMES_APART, "the firmware lists /mnt/media_rw too");

#undef NANO_SEAM_FOLDERS_H
#undef NANO_STATE_DIR
#undef NANO_STATE
#undef NANO_CACHE
#undef NANO_SCRATCH
#undef NANO_ASSET
#undef NANO_INTERNAL_RAW
#undef NANO_VOLUMES_RAW
#undef NANO_VOLUMES_APART
#define NANO_FEATURES_LINUX
#include "platform/seams/Folders.h"
static constexpr const char* kLinux[] = EVERY_NAME;
static_assert(NANO_VOLUMES_APART, "Linux lists /mnt/media_rw too");

#undef NANO_SEAM_FOLDERS_H
#undef NANO_STATE_DIR
#undef NANO_STATE
#undef NANO_CACHE
#undef NANO_SCRATCH
#undef NANO_ASSET
#undef NANO_INTERNAL_RAW
#undef NANO_VOLUMES_RAW
#undef NANO_VOLUMES_APART
#undef NANO_FEATURES_LINUX
#define NANO_FEATURES_ANDROID
#include "platform/seams/Folders.h"
static_assert(!NANO_VOLUMES_APART, "the app lists /storage once");

namespace {

const char kFiles[] = "/data/user/0/org.thimsy.launcher/files";
const char kCacheFolder[] = "/data/user/0/org.thimsy.launcher/cache";

// As the app does it: before any name is made.
std::vector<std::string> appNames() {
    setenv("NANO_FILES_DIR", kFiles, 1);
    setenv("NANO_CACHE_DIR", kCacheFolder, 1);
    return EVERY_NAME;
}

const std::vector<std::string> kToday = {
    "/data/system", "/data/system/nano_systems.json", "/data/system/nano_xmb/%s/%s", "/data/system/",
    "/data/system/nano_xmb_cache", "/data/local/tmp/nano_shot.ppm", "/system/etc/nano_xmb/icons/%s",
    "/data/media/0", "/data/media/0/ROMs/", "/mnt/media_rw", "/mnt/media_rw/"};

std::vector<std::string> strings(const char* const* names, size_t n) { return {names, names + n}; }

}  // namespace

TEST(NanoFolders, theFirmwaresNamesAreTheOldOnes) {
    EXPECT_EQ(strings(kFirmware, sizeof(kFirmware) / sizeof(kFirmware[0])), kToday);
}

TEST(NanoFolders, linuxsNamesAreTheOldOnes) {
    EXPECT_EQ(strings(kLinux, sizeof(kLinux) / sizeof(kLinux[0])), kToday);
}

TEST(NanoFolders, theAppsNamesAreInItsOwnFolders) {
    const std::string files = kFiles, cache = kCacheFolder;
    EXPECT_EQ(appNames(), (std::vector<std::string>{
        files, files + "/nano_systems.json", files + "/nano_xmb/%s/%s", files + "/", cache + "/nano_xmb_cache",
        cache + "/nano_shot.ppm", files + "/assets/nano_xmb/icons/%s", "/storage/emulated/0",
        "/storage/emulated/0/ROMs/", "/storage", "/storage/"}));
}

TEST(NanoFolders, theAppMakesANameOnce) {
    appNames();
    auto one = [] { return NANO_STATE("nano_once.json"); };
    const char* first = one();
    setenv("NANO_FILES_DIR", "/elsewhere", 1);
    EXPECT_EQ(one(), first);   // the same pointer: nothing copied again
    EXPECT_EQ(std::string(NANO_STATE("nano_later.json")), std::string(kFiles) + "/nano_later.json");
    setenv("NANO_FILES_DIR", kFiles, 1);
}

TEST(NanoFolders, manyThreadsGetTheSameName) {
    appNames();
    std::vector<const char*> got(8);
    std::vector<std::thread> threads;
    for (auto& g : got) threads.emplace_back([&g] {
        for (int i = 0; i < 1000; i++) g = [] { return NANO_CACHE("nano_threads"); }();
    });
    for (auto& t : threads) t.join();
    for (const char* g : got) EXPECT_STREQ(g, "/data/user/0/org.thimsy.launcher/cache/nano_threads");
}

TEST(NanoFolders, onlyAPlainAbsoluteFolderIsUsable) {
    EXPECT_TRUE(nanoseam::folders::usable("/data/user/0/org.thimsy.launcher/files"));
    EXPECT_TRUE(nanoseam::folders::usable("/data/user/10/org.thimsy.launcher/files"));
    for (const char* bad : {"", "/", "files", "/a/", "/a//b", "/a b", "/a%s", "/a'b", "/a;b", "/a$b", "/a\nb"})
        EXPECT_FALSE(nanoseam::folders::usable(bad)) << bad;
    EXPECT_FALSE(nanoseam::folders::usable(nullptr));
}

TEST(NanoFolders, withoutItsFolderTheAppEndsAndSaysWhy) {
    int said[2];
    ASSERT_EQ(pipe(said), 0);
    const pid_t child = fork();
    ASSERT_TRUE(child >= 0);
    if (child == 0) {
        dup2(said[1], STDERR_FILENO);
        unsetenv("NANO_NO_SUCH_FOLDER");
        nanoseam::folders::fromEnvironment("NANO_NO_SUCH_FOLDER");
        _exit(0);
    }
    close(said[1]);
    char text[512] = {};
    const ssize_t n = read(said[0], text, sizeof(text) - 1);
    close(said[0]);
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    EXPECT_TRUE(!WIFEXITED(status) || WEXITSTATUS(status) != 0);
    EXPECT_TRUE(n > 0 && strstr(text, "must be set before the library") != nullptr);
}

TEST(NanoFolders, theFirmwaresStorageNamesAreTheOldOnes) {
    const nanoseam::storage::Names& n = nanoseam::storage::androidNames();
    EXPECT_EQ(std::string(n.internalRaw), "/data/media/0/");
    EXPECT_EQ(std::string(n.internalApp), "/sdcard/");
    EXPECT_EQ(std::string(n.internalStorage), "/storage/emulated/0/");
    EXPECT_EQ(std::string(n.volumes), "/storage/");
    EXPECT_EQ(std::string(n.volumesRaw), "/mnt/media_rw/");
}

TEST(NanoFolders, theAppsStorageNamesHaveNoRawFolder) {
    const nanoseam::storage::Names& n = nanoseam::storage::androidAppNames();
    EXPECT_EQ(std::string(n.internalRaw), std::string(NANO_INTERNAL_RAW) + "/");
    EXPECT_EQ(std::string(n.volumesRaw), std::string(NANO_VOLUMES_RAW) + "/");
    EXPECT_EQ(std::string(n.internalApp), "/sdcard/");
    EXPECT_EQ(std::string(n.internalStorage), "/storage/emulated/0/");
    EXPECT_EQ(std::string(n.volumes), "/storage/");
    // All of them are still known in a path that comes from a file.
    EXPECT_EQ(std::vector<std::string>(n.internal.begin(), n.internal.end()),
              (std::vector<std::string>{"/data/media/0/", "/sdcard/", "/storage/emulated/0/"}));
}
