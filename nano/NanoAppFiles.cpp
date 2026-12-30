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

// The layer over rust/crates/nano-core/src/app_files.rs, app_files/settings.rs and shared_prefs.rs.

#include "NanoAppFiles.h"

#include <optional>
#include <tuple>
#include <utility>

#include "NanoFfiCall.h"

namespace android {

using nanoffi::call;
using Text = std::string;

Text sdCanon(const Text& p) { return call<Text>(nano_ffi_app_canon, p); }

bool sdUnder(const Text& a, const Text& b) { return a == b || call<bool>(nano_ffi_bios_is_inside, a, b); }

bool sdOnShare(const Text& p, const std::vector<Text>& shareNames) {
    return call<bool>(nano_ffi_app_on_share, p, shareNames);
}

Text sdLexical(const Text& p, const std::vector<Text>& shareNames) {
    return call<Text>(nano_ffi_app_lexical, p, shareNames);
}

bool sdTooBroad(const Text& src, bool esdeItself) { return call<bool>(nano_ffi_app_too_broad, src, esdeItself); }

Text sdSourceRoot(const Text& src, const Text& pkg, const Text& root) {
    return call<Text>(nano_ffi_app_source_root, src, pkg, root);
}

Text sdVolumeOf(const Text& path, const Text& root) { return call<Text>(nano_ffi_app_volume_of, path, root); }

bool sdSameVolume(const Text& a, const Text& b, const Text& root) {
    return call<bool>(nano_ffi_app_same_volume, a, b, root);
}

SdPlace sdCardPlace(const Text& from, const Text& sd, const Text& root) {
    return call<SdPlace>(nano_ffi_app_card_place, from, sd, root);
}

bool sdIsAppPrivateFolder(const Text& path, const Text& sd, const Text& pkg, const Text& root) {
    return call<bool>(nano_ffi_app_is_private_folder, path, sd, pkg, root);
}

std::vector<std::pair<Text, Text>> azaharMoveParts(const Text& from, const Text& to) {
    return call<std::vector<std::pair<Text, Text>>>(nano_ffi_app_azahar_move_parts, from, to);
}

std::vector<Text> sdGameExts(const Text& emulator) {
    return call<std::vector<Text>>(nano_ffi_app_game_extensions, emulator, false);
}

std::vector<Text> sdTopGameExts(const Text& emulator) {
    return call<std::vector<Text>>(nano_ffi_app_game_extensions, emulator, true);
}

// ---- settings text ----

Text sdPrefsGet(const Text& prefs, const Text& name) { return call<Text>(nano_ffi_prefs_string, prefs, name); }

bool sdPrefsSet(Text* prefs, const Text& name, const Text& value) {
    bool done;
    std::tie(done, *prefs) = call<std::pair<bool, Text>>(nano_ffi_prefs_set_string, *prefs, name, value);
    return done;
}

void sdPrefsRemove(Text* prefs, const Text& name) { *prefs = call<Text>(nano_ffi_prefs_remove_string, *prefs, name); }

int sdPrefsGetInt(const Text& prefs, const Text& name, int def) { return call<int>(nano_ffi_prefs_int, prefs, name, def); }

bool sdPrefsSetInt(Text* prefs, const Text& name, int value) {
    bool done;
    std::tie(done, *prefs) = call<std::pair<bool, Text>>(nano_ffi_prefs_set_int, *prefs, name, value);
    return done;
}

Text sdFileUri(const Text& path) { return call<Text>(nano_ffi_app_file_uri, path); }
Text sdUriDecode(const Text& s) { return call<Text>(nano_ffi_app_uri_decode, s); }
Text sdTrimDir(Text d) { return call<Text>(nano_ffi_app_trim_dir, d); }

bool sdIniKey(const Text& line, const char* key, Text* value) {
    auto found = call<std::optional<Text>>(nano_ffi_app_ini_key, line, key);
    if (found) *value = std::move(*found);
    return found.has_value();
}

Text flycastHomeFrom(const Text& prefs) { return call<Text>(nano_ffi_app_flycast_home, prefs); }

Text mupenDataDirFrom(const Text& prefs, bool* internal) {
    const auto dir = call<std::optional<Text>>(nano_ffi_app_mupen_data_dir, prefs);
    *internal = !dir;
    return dir.value_or(Text());
}

Text armsx2SystemDirFrom(const Text& prefs, bool* chosen) {
    Text dir;
    std::tie(dir, *chosen) = call<std::pair<Text, bool>>(nano_ffi_app_armsx2_system_dir, prefs);
    return dir;
}

Text ppssppMemstickFrom(const Text& text, bool* set) {
    const auto dir = call<std::optional<Text>>(nano_ffi_app_ppsspp_memstick, text);
    *set = dir.has_value();
    return dir.value_or(Text());
}

Text vita3kPrefPath(const Text& cfg) { return call<Text>(nano_ffi_app_vita3k_pref_path, cfg); }

Text vita3kSetPrefPath(const Text& cfg, const Text& dir) {
    return call<Text>(nano_ffi_app_vita3k_set_pref_path, cfg, dir);
}

Text scummvmSavePath(const Text& ini) { return call<Text>(nano_ffi_app_scummvm_save_path, ini); }

Text scummvmSetSavePath(const Text& ini, const Text& from, const Text& dir) {
    return call<Text>(nano_ffi_app_scummvm_set_save_path, ini, from, dir);
}

Text azaharDir(const Text& prefs, Text* uri) {
    Text dir;
    std::tie(dir, *uri) = call<std::pair<Text, Text>>(nano_ffi_app_azahar_dir, prefs);
    return dir;
}

Text azaharTreeUri(const Text& volume, const Text& rel) { return call<Text>(nano_ffi_app_tree_uri, volume, rel); }

Text seedlessSaveDir(const Text& prefs, int* location, Text* uri) {
    Text dir;
    std::tie(dir, *location, *uri) = call<std::tuple<Text, int, Text>>(nano_ffi_app_seedless_save_dir, prefs);
    return dir;
}

bool seedlessSavesOnly(const Text& dir) { return call<bool>(nano_ffi_app_seedless_saves_only, dir); }

Text flycastRewriteCfg(const Text& cfg, const std::vector<std::pair<Text, Text>>& map) {
    return call<Text>(nano_ffi_app_flycast_rewrite, cfg, map);
}

Text armsx2RewriteIni(const Text& ini, const Text& from, const Text& to, const Text& bios, bool resourcesFollow) {
    return call<Text>(nano_ffi_app_armsx2_rewrite_ini, ini, from, to, bios, resourcesFollow);
}

Text armsx2RewriteJson(const Text& json, const Text& from, const Text& to) {
    return call<Text>(nano_ffi_app_armsx2_rewrite_json, json, from, to);
}

Text ppssppMemstickAt(const Text& root) { return call<Text>(nano_ffi_app_ppsspp_memstick_at, root); }

Text flycastHomeAt(const Text& root, Text* prefs) {
    auto [home, text] = call<std::pair<Text, std::optional<Text>>>(nano_ffi_app_flycast_home_at, root);
    if (text) *prefs = std::move(*text);
    return home;
}

}  // namespace android
