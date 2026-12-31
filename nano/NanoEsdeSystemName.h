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

// The ES-DE system a Nano system is, for the ES-DE theme engine (NanoThemeEngine.cpp). No Android or
// NanoMenu dependencies, so host tests can use it.
#pragma once

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace android {
namespace esdesys {

// True when n is an ES-DE system name (es_systems.xml <name>).
bool esdeKnownSystem(const std::string& n);

// The ES-DE full name of an ES-DE system name, "" when unknown.
std::string esdeSystemFullName(const std::string& esdeName);

// The first system's name in the name nano_makeUniqueSystem gives a second system of a platform that is
// listed already ("psx_2", up to "psx_9": "psx"); "" for any other name. The number alone says little: ask
// for it only when the whole name is no system. "ps_2" is a PlayStation 2 folder; Nano calls none that.
inline std::string secondSystemOf(const std::string& name) {
    const size_t n = name.size();
    if (n < 3 || name[n - 2] != '_' || name[n - 1] < '2' || name[n - 1] > '9') return std::string();
    const std::string first = name.substr(0, n - 2);
    return first == "ps" || first == "PS" ? std::string() : first;
}

// The ES-DE system name of a ROM folder (or, without one, a short name): the name when ES-DE knows
// it, else its lowercase, else the ES-DE system a MinUI-style folder name means (PS, MD, GG), else
// the name as it is. Names the gamelists/ and downloaded_media/ folders.
std::string esdeCanonSystemName(const std::string& romDir, const std::string& shortname);

// The ES-DE system a Nano system is: esdeCanonSystemName, or, when that is not an ES-DE system, the
// ES-DE system of Nano's emulator-catalog platform id. A system created from the catalog keeps the
// platform id as its folder ("coleco", "3ds", "tgcd").
std::string esdePlatformSystemName(const std::string& romDir, const std::string& shortname);

// The ES-DE system whose games and commands a Nano system has: esdePlatformSystemName, or for a second
// system of a platform ("psx_2") the first's. Never for its folders under gamelists/ and
// downloaded_media/, nor to tell two systems apart (nanosys::sameSystem).
std::string esdePlayedSystemName(const std::string& romDir, const std::string& shortname);

// The emulator catalog's platform id (ps3xmb uniqueId) for a system name the catalog calls
// otherwise: "wonderswan" -> "ws", "mastersystem" and "sms" -> "master", "pcengine" -> "tg16", ...
// Case is ignored; "" when the name has no such alias (it may still be a platform id itself).
std::string emuCatalogAlias(const std::string& name);

// Whether a system name (a ROM folder or short name, as the image's emulator defaults are keyed)
// plays the catalog platform uid: the same name, case aside, or its emuCatalogAlias.
bool emuCatalogPlatformOf(const std::string& name, const std::string& uid);

// A Nano system's own name in the theme engine: esdePlatformSystemName, or, for a catalog platform of
// games for another console (WiiWare, MSU-MD), that console's. A second system of a platform keeps its
// own ("psx_2"): its games' media is looked up under it, and it shows its own name.
std::string esdeThemeSystemName(const std::string& romDir, const std::string& shortname);

// The system a theme draws a Nano system as (${system.theme}): esdeThemeSystemName, or for a second
// system of a platform the first's, so "psx_2" has PlayStation's logo and art.
std::string esdeArtSystemName(const std::string& romDir, const std::string& shortname);

// The year a system was released (NanoEsdeSystemYears.inc), 0 when it has none (arcade, ports). esdeName: an
// ES-DE system name (esdeArtSystemName's).
int esdeSystemReleaseYear(const std::string& esdeName);

// One of ES-DE's commands for a system (es_systems.xml <command>).
struct EsdeCommand {
    std::string label;               // "" for a system with one unlabelled command
    std::string command;             // its text, as es_systems.xml has it
    std::vector<std::string> keys;   // core:<name> (RetroArch core), pkg:<package> (each app it starts)
};

// A system's commands in es_systems.xml order (the first is ES-DE's default); empty when unknown.
std::vector<EsdeCommand> esdeSystemCommands(const std::string& esdeName);

// es_systems.xml's <extension>, <platform> and <theme> of a system; false when unknown.
bool esdeSystemDef(const std::string& esdeName, std::string* extension, std::string* platform, std::string* theme);

// The key an emulator is matched by: core:<name> for a RetroArch core (<name>_libretro_android.so),
// else pkg:<package>; "" when it has neither.
std::string esdeEmulatorKey(bool libretro, const std::string& coreSo, const std::string& package);

// The label of the system's command that runs key: of the commands starting it, the one that names
// it first (an app several commands can start goes to the one made for it); "" when none does, or
// when several do alike (one app with a command per media type).
std::string esdeLabelForKey(const std::string& esdeName, const std::string& key);

// The label of ES-DE's default command for the system (its first).
std::string esdeDefaultLabel(const std::string& esdeName);

// The keys of the system's command with that label; empty when it has none.
std::vector<std::string> esdeKeysForLabel(const std::string& esdeName, const std::string& label);

// W40-D10: the gamelist.xml files read for one system, in reading order: the platform's own
// (platformGamelist: Linux's PortMaster ports, each port's gameinfo.xml merged in; "" for none, always
// on Android) first, so ES-DE's, read after it, win for a game both list (but keepPlatformTexts); then
// ES-DE's, each once.
std::vector<std::string> gamelistsInReadOrder(const std::vector<std::string>& esdeGamelists,
                                              const std::string& platformGamelist);

// W40-D10: a game's <path> in a gamelist that keeps its paths relative to its own folder (the
// platform's): the part of rom below gamelistPath's folder, "" when rom is not below it.
std::string gamelistRelPath(const std::string& gamelistPath, const std::string& rom);

// W40-D10: games as read, in reading order ({rom, entry}), the first platformGames of them from the
// platform's own gamelist. ES-DE's entry for a game both list can be no more than a play count (Nano
// writes one at the first launch) or a favourite: the texts it lacks are the platform's. Flags and
// play data are ES-DE's alone. platformGames 0 (always on Android) changes nothing.
template <class Entry>
void keepPlatformTexts(std::vector<std::pair<std::string, Entry>>* games, size_t platformGames) {
    if (platformGames == 0) return;
    std::unordered_map<std::string, size_t> own;
    for (size_t i = 0; i < games->size(); i++) {
        if (i < platformGames) {
            own[(*games)[i].first] = i;
            continue;
        }
        const auto it = own.find((*games)[i].first);
        if (it == own.end()) continue;
        const Entry& from = (*games)[it->second].second;
        Entry& to = (*games)[i].second;
        for (std::string Entry::*text : {&Entry::title, &Entry::synopsis, &Entry::genre, &Entry::players, &Entry::rating,
                                         &Entry::releaseDate, &Entry::developer, &Entry::publisher})
            if ((to.*text).empty()) to.*text = from.*text;
    }
}

}  // namespace esdesys
}  // namespace android
