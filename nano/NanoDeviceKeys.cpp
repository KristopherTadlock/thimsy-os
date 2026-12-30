#define LOG_TAG "NanoDeviceKeys"

#include "NanoDeviceKeys.h"

#include <strings.h>

#include <algorithm>

#include <android-base/file.h>
#include <android-base/properties.h>
#include <log/log.h>

#include "NanoJson.h"
#include "NanoPadRemap.h"

namespace android {
namespace devkeys {

namespace {

bool hasCode(const std::vector<Key>& keys, int code) {
    return code >= 0 && std::any_of(keys.begin(), keys.end(), [code](const Key& k) { return k.linuxCode == code; });
}

std::vector<Key> builtinFunction() {
    return {{"Anbernic", 68, "F10", true}, {"Mode", 316, "BUTTON_MODE", false}};
}

std::vector<Key> builtinBack() { return {{"Back", 158, "BACK", false}}; }

std::vector<Key> parseKeys(const njson::Value& v) {
    std::vector<Key> out;
    if (!v.isArray()) return out;
    for (const auto& e : v.arr) {
        if (!e.isObject()) continue;
        Key k;
        k.label = e.getString("label");
        const njson::Value* code = e.find("linux");
        if (code && code->isNumber() && code->num >= 0 && code->num <= 0x2ff) k.linuxCode = code->asInt(-1);
        k.android = e.getString("android");
        k.gamepadOnly = e.getBool("gamepad_only", false);
        k.prompt = e.getString("prompt");
        if (k.linuxCode >= 0 || !k.android.empty()) out.push_back(k);
    }
    return out;
}

// A wanted value matches the property case-insensitively, or as a prefix when it ends in '*'.
bool valueMatches(const std::string& want, const std::string& have) {
    if (have.empty() || want.empty()) return false;
    if (want.back() == '*') {
        const size_t n = want.size() - 1;
        return n > 0 && have.size() >= n && strncasecmp(want.c_str(), have.c_str(), n) == 0;
    }
    return strcasecmp(want.c_str(), have.c_str()) == 0;
}

// Every property the alternative names matches one of its values.
bool alternativeMatches(const njson::Value& alt,
                        const std::function<std::string(const std::string&)>& prop) {
    if (!alt.isObject() || alt.obj.empty()) return false;
    for (const auto& [name, want] : alt.obj) {
        const std::string have = prop(name);
        bool any = false;
        if (want.isString()) {
            any = valueMatches(want.str, have);
        } else if (want.isArray()) {
            for (const auto& w : want.arr) any = any || (w.isString() && valueMatches(w.str, have));
        }
        if (!any) return false;
    }
    return true;
}

bool entryMatches(const njson::Value& entry,
                  const std::function<std::string(const std::string&)>& prop) {
    const njson::Value* match = entry.find("match");
    if (!match) return false;
    if (match->isObject()) return alternativeMatches(*match, prop);
    if (!match->isArray()) return false;
    for (const auto& alt : match->arr) {
        if (alternativeMatches(alt, prop)) return true;
    }
    return false;
}

}  // namespace

bool Map::isFunction(int linuxCode) const { return hasCode(function, linuxCode); }

bool Map::isBack(int linuxCode) const { return hasCode(back, linuxCode); }

std::vector<int> Map::modifierCodes() const {
    std::vector<int> out;
    for (const auto& k : function) {
        if (k.linuxCode >= 0) out.push_back(k.linuxCode);
    }
    if (sharedBack) {
        for (const auto& k : back) {
            if (k.linuxCode >= 0) out.push_back(k.linuxCode);
        }
    }
    return out;
}

bool Map::isHomeFunction(int linuxCode) const {
    return linuxCode >= 0 && std::any_of(function.begin(), function.end(), [this, linuxCode](const Key& k) {
        return k.linuxCode == linuxCode && functionIsHome(k.android == "HOME", !back.empty());
    });
}

bool Map::hasHomeFunction() const {
    return std::any_of(function.begin(), function.end(),
                       [this](const Key& k) { return functionIsHome(k.android == "HOME", !back.empty()); });
}

std::string Map::functionPrompt() const {
    for (const auto& k : sharedBack ? back : function) {
        if (!k.prompt.empty()) return k.prompt;
        if (!k.label.empty()) return k.label;
    }
    return sharedBack ? "Back" : "Anbernic";
}

Map builtin() {
    Map m;
    m.function = builtinFunction();
    m.back = builtinBack();
    return m;
}

Map fromDeviceProps(const std::function<std::string(const std::string&)>& prop) {
    Map m = builtin();
    const std::string label = prop("ro.thimsy.device.function_label");
    if (!label.empty()) {
        // First, so the prompts name it ("F + Start"). F10 stays for a keyboard.
        m.function.erase(std::remove_if(m.function.begin(), m.function.end(),
                                        [](const Key& k) { return k.linuxCode == 316; }),
                         m.function.end());
        m.function.insert(m.function.begin(), Key{label, 316, "BUTTON_MODE", false, ""});
    }
    if (prop("ro.thimsy.device.function_only") == "1") m.back.clear();
    m.stickClicks = prop("ro.thimsy.device.stick_clicks") != "0";
    return m;
}

Map resolve(const std::string& json, const std::function<std::string(const std::string&)>& prop) {
    njson::Value root;
    if (!njson::parse(json, &root) || !root.isObject()) return builtin();
    Map m;
    m.id = "default";
    m.function = builtinFunction();
    m.back = builtinBack();
    if (const njson::Value* def = root.find("default"); def && def->isObject()) {
        if (const njson::Value* f = def->find("function")) m.function = parseKeys(*f);
        if (const njson::Value* b = def->find("back")) m.back = parseKeys(*b);
        m.sharedBack = def->getString("fallback") == "back";
        m.stickClicks = def->getBool("stick_clicks", true);
    }
    if (const njson::Value* devices = root.find("devices"); devices && devices->isArray()) {
        for (const auto& entry : devices->arr) {
            if (!entry.isObject() || !entryMatches(entry, prop)) continue;
            m.id = entry.getString("id", "device");
            m.name = entry.getString("name");
            if (const njson::Value* f = entry.find("function")) m.function = parseKeys(*f);
            if (const njson::Value* b = entry.find("back")) m.back = parseKeys(*b);
            m.sharedBack = entry.getString("fallback") == "back";
            m.stickClicks = entry.getBool("stick_clicks", m.stickClicks);
            break;
        }
    }
    if (m.back.empty()) m.sharedBack = false;
    return m;
}

const Map& current() {
    static const Map map = [] {
        std::string json;
        if (!base::ReadFileToString(kTablePath, &json)) {
            Map m = fromDeviceProps([](const std::string& name) { return base::GetProperty(name, ""); });
            ALOGI("devkeys: no %s, function button %s%s", kTablePath, m.functionPrompt().c_str(),
                  m.back.empty() ? ", no Back button: held it goes Home" : "");
            return m;
        }
        Map m = resolve(json, [](const std::string& name) { return base::GetProperty(name, ""); });
        std::string fn;
        for (int c : m.modifierCodes()) fn += (fn.empty() ? "" : ",") + std::to_string(c);
        ALOGI("devkeys: %s, function/chord keys %s%s%s", m.id.c_str(), fn.c_str(),
              m.sharedBack ? " (Back doubles as the function button)" : "",
              m.stickClicks ? "" : ", no stick clicks");
        return m;
    }();
    return map;
}

hkcombo::Combo hotkeyCombo() {
    return hkcombo::resolve(base::GetProperty(hkcombo::kProp, ""), base::GetProperty(hkcombo::kLegacyProp, ""),
                            current().stickClicks);
}

bool storeHotkeyCombo() {
    const std::string combo = base::GetProperty(hkcombo::kProp, "");
    const std::string legacy = base::GetProperty(hkcombo::kLegacyProp, "");
    const bool mapped = padremap::mapsPair(base::GetProperty("persist.gammaos.gamepad.combo_map", ""), 317, 318);
    const std::string want = hkcombo::stored(combo, legacy, current().stickClicks, mapped);
    if (want.empty()) return false;
    base::SetProperty(hkcombo::kProp, want);
    ALOGI("devkeys: hotkey combo '%s' (Start + Select Hotkeys '%s') -> %s", combo.c_str(), legacy.c_str(), want.c_str());
    return true;
}

}  // namespace devkeys
}  // namespace android
