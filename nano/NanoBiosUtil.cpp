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

// The layer over rust/crates/nano-core/src/bios_util.rs, its folder, and shared_prefs.rs. Here: the log, and the
// program that the caller gives (restorecon).

#define LOG_TAG "NanoMenu"

#include "NanoBiosUtil.h"

#include <fcntl.h>
#include <log/log.h>
#include <private/android_filesystem_config.h>   // AID_EXT_DATA_RW

#include <optional>
#include <tuple>
#include <utility>

#include "NanoFfiCall.h"

namespace android {
namespace nanobios {

using nanoffi::call;
using Text = std::string;

static_assert(AID_EXT_DATA_RW == 1078, "bios_util/owner.rs has it too");

namespace {

// What the Rust asks (rust/crates/nano-ffi/src/bios_util.rs).
enum : uint32_t { kWarn = 1, kRestoreLabel = 2 };

nanoffi::Host asked(const std::atomic<bool>* stopped, const RunFn* run = nullptr) {
    return nanoffi::Host([run](uint32_t which, nanoffi::In& in, nanoffi::Out& out) {
        const Text about = in.take<Text>();
        if (which == kWarn) ALOGW("%s", about.c_str());
        if (which == kRestoreLabel) out(!run || !*run || (*run)({"/system/bin/restorecon", about}, nullptr, 60000) == 0);
    }, stopped);
}

std::optional<uint32_t> userOf(const Packages& pk, const Text& pkg) {
    const auto it = pk.uid.find(pkg);
    return it == pk.uid.end() ? std::nullopt : std::optional<uint32_t>(it->second);
}

// The number of a call that may have made folders; the topmost one goes to *top.
int made(std::pair<int, Text> answer, Text* top) {
    if (top) *top = std::move(answer.second);
    return answer.first;
}
using Made = std::pair<int, Text>;

bool changed(std::pair<bool, Text> answer, Text* text) {
    *text = std::move(answer.second);
    return answer.first;
}

}  // namespace

Text lowerStr(Text s) { return call<Text>(nano_ffi_bios_lower, s); }
Text baseName(const Text& p) { return call<Text>(nano_ffi_bios_base_name, p); }
Text dirName(const Text& p) { return call<Text>(nano_ffi_bios_dir_name, p); }
bool pathExists(const Text& p) { return call<bool>(nano_ffi_bios_exists, p); }
bool isDir(const Text& p) { return call<bool>(nano_ffi_bios_is_dir, p); }
Text appView(const Text& p) { return call<Text>(nano_ffi_bios_app_view, p); }
Text rawView(const Text& p) { return call<Text>(nano_ffi_bios_raw_view, p); }
Text canonical(const Text& p) { return call<Text>(nano_ffi_bios_canonical, p); }
bool under(const Text& a, const Text& b) { return call<bool>(nano_ffi_bios_is_inside, a, b); }
bool safePath(const Text& p) { return call<bool>(nano_ffi_bios_is_safe, p); }
bool inSystemFs(const Text& c) { return call<bool>(nano_ffi_bios_is_in_system, c); }
Text pkgAfter(const Text& c, const Text& prefix) { return call<Text>(nano_ffi_bios_part_after, c, prefix); }
uint64_t roundUp(uint64_t n, uint64_t b) { return call<uint64_t>(nano_ffi_bios_round_up, n, b); }

bool admit(uint64_t* admitted, uint64_t n, uint64_t spare, uint64_t avail) {
    const auto now = call<std::optional<uint64_t>>(nano_ffi_bios_admit, *admitted, n, spare, avail);
    if (now) *admitted = *now;
    return now.has_value();
}

Owner ownerFor(const Text& c, const Text& pkg, const Text& root) {
    Owner o;
    o.kind = call<int>(nano_ffi_bios_owner_for, c, pkg, root);
    o.pkg = pkg;
    return o;
}

void setPlainRoots(const std::vector<Text>& roots) { call<void>(nano_ffi_bios_set_plain_roots, roots); }

void Packages::load(const Text& path) {
    const auto list = call<std::optional<std::vector<std::pair<Text, uint32_t>>>>(nano_ffi_bios_packages, path);
    if (!list) return;
    readable = true;
    for (const auto& one : *list) uid[one.first] = one.second;
}

int openDir(const Text& dir, int* out, const Packages* pk, const Text& pkg, Text* top, const Text& root) {
    const int fd = pk ? made(call<Made>(nano_ffi_bios_make_dir, asked(nullptr), dir, pkg, userOf(*pk, pkg), root,
                                        top ? *top : Text()), top)
                      : call<int>(nano_ffi_bios_open_dir, dir);
    *out = fd < 0 ? -1 : fd;
    return fd < 0 ? -fd : 0;
}

void removeAt(const Text& path, int flags) { call<void>(nano_ffi_bios_remove, path, flags == AT_REMOVEDIR); }

int copyNew(const Text& src, const Text& dst, const Text& pkg, const Packages& pk, const std::atomic<bool>* cancel,
            Text* top, const Text& root) {
    return made(call<Made>(nano_ffi_bios_copy_new, asked(cancel), src, dst, pkg, userOf(pk, pkg), root,
                           top ? *top : Text()), top);
}

int writeNew(const Text& data, const Text& dst, const Text& pkg, const Packages& pk, const std::atomic<bool>* cancel,
             Text* top, const Text& root) {
    return made(call<Made>(nano_ffi_bios_write_new, asked(cancel), data, dst, pkg, userOf(pk, pkg), root,
                           top ? *top : Text()), top);
}

bool isCardMoveFolder(const Text& p) { return call<bool>(nano_ffi_bios_is_card_move_folder, p); }

Text throughMoveLinks(const Text& path, const Text& root) {
    return call<Text>(nano_ffi_bios_through_move_links, path, root);
}

// ---- settings text ----

bool prefsSetBool(Text* prefs, const Text& name, bool v) {
    return changed(call<std::pair<bool, Text>>(nano_ffi_prefs_set_bool, *prefs, name, v), prefs);
}

int prefsGetBool(const Text& prefs, const Text& name) {
    const auto v = call<std::optional<bool>>(nano_ffi_prefs_bool, prefs, name);
    return v ? *v : -1;
}

void prefsRemoveBool(Text* prefs, const Text& name) { *prefs = call<Text>(nano_ffi_prefs_remove_bool, *prefs, name); }

Text iniMainGet(const Text& ini, const char* key) { return call<Text>(nano_ffi_ini_main_get, ini, key); }

Text iniMainSet(const Text& ini, const char* key, const Text& value) {
    return call<Text>(nano_ffi_ini_main_set, ini, key, value);
}

Text iniPlainGet(const Text& ini, const char* key) { return call<Text>(nano_ffi_ini_plain_get, ini, key); }

Text iniPlainSet(const Text& ini, const char* key, const Text& value) {
    return call<Text>(nano_ffi_ini_plain_set, ini, key, value);
}

// ---- an app's settings files, as root ----

int appOwnerUid(const Text& path, const Text& root) {
    const auto app = call<std::optional<std::pair<bool, uint32_t>>>(nano_ffi_app_file_owner, path, root);
    if (!app) return -1;
    return app->first ? (int)app->second : -2;
}

static bool read(NanoFfiFunction how, const Text& path, Text* out, const Text& root) {
    auto text = call<std::optional<Text>>(how, path, root);
    if (text) *out = std::move(*text);
    return text.has_value();
}

bool appFileRead(const Text& path, Text* out, const Text& root) { return read(nano_ffi_app_file_read, path, out, root); }

bool prefsBackupThere(const Text& path) { return call<bool>(nano_ffi_app_file_is_backup_there, path); }

bool appPrefsRead(const Text& path, Text* out, const Text& root) {
    return read(nano_ffi_app_file_read_prefs, path, out, root);
}

bool moveIntoPlaceIfFree(int dfd, const Text& from, const Text& to) {
    return nanoffi::done(call<int>(nano_ffi_app_file_move_if_free, dfd, from, to));
}

bool appFileWrite(const Text& path, const Text& text, const RunFn& run, const Text& root) {
    return call<bool>(nano_ffi_app_file_write, asked(nullptr, &run), path, text, root, false);
}

bool appFileCreate(const Text& path, const Text& text, const RunFn& run, const Text& root) {
    return call<bool>(nano_ffi_app_file_write, asked(nullptr, &run), path, text, root, true);
}

}  // namespace nanobios
}  // namespace android
