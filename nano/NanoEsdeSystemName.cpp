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

// NanoEsdeSystemName.h's functions, which are Rust: rust/crates/nano-core/src/esde_system.rs.
#include "NanoEsdeSystemName.h"

#include <optional>
#include <tuple>

namespace android {
namespace esdesys {

using nanoffi::call;

template <class W> void wire(W& w, EsdeCommand& c) { w(c.label, c.command, c.keys); }

bool esdeKnownSystem(const std::string& n) { return call<bool>(nano_ffi_esde_system_known, n); }

std::string esdeSystemFullName(const std::string& esdeName) {
    return call<std::string>(nano_ffi_esde_system_full_name, esdeName);
}

std::string esdeCanonSystemName(const std::string& romDir, const std::string& shortname) {
    return call<std::string>(nano_ffi_esde_system_canonical, romDir, shortname);
}

std::string esdePlatformSystemName(const std::string& romDir, const std::string& shortname) {
    return call<std::string>(nano_ffi_esde_system_platform, romDir, shortname);
}

std::string esdePlayedSystemName(const std::string& romDir, const std::string& shortname) {
    return call<std::string>(nano_ffi_esde_system_played, romDir, shortname);
}

std::string emuCatalogAlias(const std::string& name) {
    return call<std::string>(nano_ffi_esde_system_catalog_alias, name);
}

bool emuCatalogPlatformOf(const std::string& name, const std::string& uid) {
    return call<bool>(nano_ffi_esde_system_is_catalog_platform, name, uid);
}

std::string esdeThemeSystemName(const std::string& romDir, const std::string& shortname) {
    return call<std::string>(nano_ffi_esde_system_in_theme, romDir, shortname);
}

std::string esdeArtSystemName(const std::string& romDir, const std::string& shortname) {
    return call<std::string>(nano_ffi_esde_system_art, romDir, shortname);
}

std::vector<EsdeCommand> esdeSystemCommands(const std::string& esdeName) {
    return call<std::vector<EsdeCommand>>(nano_ffi_esde_system_commands, esdeName);
}

bool esdeSystemDef(const std::string& esdeName, std::string* extension, std::string* platform, std::string* theme) {
    auto def = call<std::optional<std::tuple<std::string, std::string, std::string>>>(
        nano_ffi_esde_system_definition, esdeName);
    if (!def) return false;
    if (extension) *extension = std::get<0>(*def);
    if (platform) *platform = std::get<1>(*def);
    if (theme) *theme = std::get<2>(*def);
    return true;
}

std::string esdeEmulatorKey(bool libretro, const std::string& coreSo, const std::string& package) {
    return call<std::string>(nano_ffi_esde_system_emulator_key, libretro, coreSo, package);
}

std::string esdeLabelForKey(const std::string& esdeName, const std::string& key) {
    return call<std::string>(nano_ffi_esde_system_label_for_key, esdeName, key);
}

std::string esdeDefaultLabel(const std::string& esdeName) {
    return call<std::string>(nano_ffi_esde_system_default_label, esdeName);
}

std::vector<std::string> esdeKeysForLabel(const std::string& esdeName, const std::string& label) {
    return call<std::vector<std::string>>(nano_ffi_esde_system_keys_for_label, esdeName, label);
}

std::vector<std::string> gamelistsInReadOrder(const std::vector<std::string>& esdeGamelists,
                                              const std::string& platformGamelist) {
    return call<std::vector<std::string>>(nano_ffi_esde_gamelists_in_order, esdeGamelists, platformGamelist);
}

std::string gamelistRelPath(const std::string& gamelistPath, const std::string& rom) {
    return call<std::string>(nano_ffi_esde_path_in_gamelist, gamelistPath, rom);
}

}  // namespace esdesys
}  // namespace android
