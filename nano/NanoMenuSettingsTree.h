/*
 * Copyright (C) 2026 GammaOS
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

#ifndef GAMMAOS_NANO_SETTINGS_TREE_H
#define GAMMAOS_NANO_SETTINGS_TREE_H

#include <string>
#include <vector>

namespace android {

enum class SettingNodeType {
    kCategory,
    kToggle,
    kText,
    kList,
    kAction,
    kScreen,
    kInfo,
    // Gamepad > External Controllers' rows (player_slots_plan.md section 10.1), made from the
    // controller list while that page is shown (NanoMenu::settingsExtPadsBuild), never by the builder:
    kExtPad,      // an attached controller: A opens its Player Number page, Left/Right step its number
    kExtPadSet,   // a Player Number row: A asks for that number (arg: the number, 0 = Automatic)
};

enum class SettingSource {
    kNone,
    kProp,
    kGlobal,
    kSecure,
    kSystem,
    // NOTE: there is deliberately no LineageSettings source here. That provider is only reachable
    // through the "content" tool, which needs app_process, and nano runs in the bootanim SELinux
    // domain where that does not work (verified on device: the write silently does nothing).
    // LiveDisplay-backed settings are therefore stored by nano as plain properties and mirrored
    // into LineageSettings by the framework (SystemServer.startNanoDisplayBridge).
};

struct SettingNode {
    std::string id;
    std::string label;
    SettingNodeType type;
    SettingSource source;
    std::string key;
    std::string defaultVal;
    std::string options;
    int selfIdx;
    int parentIdx;
    int screenId;
    // A row that carries what it shows (External Controllers' made rows): `value` is drawn in place
    // of a store's ("Player 2", the controller that has a number, or nothing); `arg` is what kExtPad
    // (the controller's id) and kExtPadSet (the number) act on; `lightId` is the row's light (a
    // controller's id, -2 for a Player Number row lit by the controllers that hold its number, -1 for
    // a row that is never lit).
    bool ownValue = false;
    std::string value;
    int arg = -1;
    int lightId = -1;
};

struct SettingListOption {
    std::string value;
    std::string label;
};

std::vector<SettingListOption> parseListOptions(const std::string& opts);

// Direct setting read/write primitives, through the platform's settings stores
// (nanoplat::Settings, NanoPlatform.h; W6-caps). Shared by the legacy tree and the PS3
// settings-binding path. A setting the platform does not support reads as `def`, and a
// write to it does nothing. The write returns false when nothing was stored; a menu's own write
// goes through NanoMenu::saveSetting, which tells the user.
std::string readSettingValue(SettingSource src, const std::string& key,
                             const std::string& def);
bool writeSettingValue(SettingSource src, const std::string& key,
                       const std::string& val);
// Whether the platform supports the setting: the menus hide a row bound to one it does not.
bool settingSupported(SettingSource src, const std::string& key);

// A list row's choices on this platform ("value:Label,..."): External Display > Mode without Dual
// Screen and Mirror where the platform does neither (settingrows::listOptionsShown, CU-W40-C8-3).
std::string settingsListOptions(const SettingNode& n);

// A declarative binding from a PS3-XMB settings leaf (matched by label) to a real
// backing setting. options uses the parseListOptions "value:Label,..." format; a
// toggle is just a two-entry list. Defined in NanoMenuPS3Menu.cpp.
struct Ps3SettingBinding {
    const char* label;       // matches Ps3DataItem.name / Ps3Item.label
    SettingSource source;    // kProp | kGlobal | kSecure | kSystem
    const char* key;
    const char* def;
    const char* options;     // "value:Label,value:Label,..." (toggle = two entries)
};
const Ps3SettingBinding* ps3BindingFor(const std::string& label);
const Ps3SettingBinding* ps3BindingForItem(const std::string& label, const std::string& path);
// True for no binding (nullptr) or one whose setting the platform supports (settingSupported).
bool ps3BindingSupported(const Ps3SettingBinding* b);

class SettingsTreeBuilder {
public:
    explicit SettingsTreeBuilder(std::vector<SettingNode>& nodes);

    void beginCategory(const char* id, const char* label);
    void endCategory();

    void toggle(const char* id, const char* label,
                SettingSource src, const char* key,
                const char* def = "false");

    void text(const char* id, const char* label,
              SettingSource src, const char* key,
              const char* def = "");

    void list(const char* id, const char* label,
              SettingSource src, const char* key,
              const char* def, const char* options);

    // With a source and a key the row also shows that setting's value, by its label in `options`.
    void action(const char* id, const char* label,
                SettingSource src = SettingSource::kNone, const char* key = "",
                const char* def = "", const char* options = "");

    void screen(const char* id, const char* label, int screenId);

    void info(const char* id, const char* label,
              SettingSource src, const char* key,
              const char* def = "");

private:
    std::vector<SettingNode>& mNodes;
    std::vector<int> mParentStack;
    int parent() const;
};

} // namespace android

#endif // GAMMAOS_NANO_SETTINGS_TREE_H
