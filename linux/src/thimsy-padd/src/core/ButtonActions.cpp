// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/ButtonActions.h"

#include <linux/input.h>

#include <utility>

#include "NanoPadTransform.h"
#include "core/HotkeyRouter.h"
#include "thimsy/padd_protocol.h"

namespace padd {

namespace pa = android::padactions;
namespace pp = thimsy::padd;
namespace bm = android::bmap;
namespace px = android::padxform;

namespace {
int64_t toMs(int64_t ns) { return ns / 1000000; }
}  // namespace

bm::PadCodes ButtonActions::codesOf(int controller) const {
    auto it = codes_.find(controller);
    return it == codes_.end() ? bm::PadCodes::Standard : it->second;
}

uint16_t ButtonActions::ruleCode(int controller, uint16_t code) const {
    if (code < BTN_MISC) return code;
    return static_cast<uint16_t>(px::ruleFromStandard(bm::toStandard(codesOf(controller), code, /*alts=*/true)));
}

uint16_t ButtonActions::deviceCode(int controller, uint16_t rule) const {
    if (rule < BTN_MISC) return rule;
    const int standard = px::standardFromRule(rule);
    const bm::Phys p = bm::standardPhysOf(standard);
    if (p == bm::Phys::kCount) return static_cast<uint16_t>(standard);
    return static_cast<uint16_t>(bm::evdevOf(codesOf(controller), p));
}

int ButtonActions::seenCode(int controller, uint16_t code) const {
    if (code < BTN_MISC) return code;
    int standard = bm::toStandard(codesOf(controller), code, /*alts=*/true);
    if (swap_) {
        const bm::Phys p = bm::standardPhysOf(standard);
        const bm::Phys to = p == bm::Phys::kCount ? p : bm::swappedPhys(p);
        if (to != p) standard = bm::standardEvdevOf(to);
    }
    const int rule = px::ruleFromStandard(standard);
    auto r = remap_.find(rule);
    return r == remap_.end() ? rule : r->second;
}

void ButtonActions::setRules(std::map<int, pa::Rule> rules) {
    rules_ = std::move(rules);
    for (auto& [controller, p] : presses_) {
        (void)controller;
        p.setRules(rules_);
    }
}

void ButtonActions::readRules(const Getter& get, const std::string& definition) {
    setRules(pa::effectiveRules(get, definition));
}

void ButtonActions::setIntercept(bool on) {
    if (on == intercept_) return;
    intercept_ = on;
    if (on) {
        for (auto& [controller, p] : presses_) {
            (void)controller;
            p.clear();
        }
        taken_.clear();
    }
}

namespace {
// Whether a button still down was taken as code.
bool stillTaken(const std::map<uint16_t, int>& taken, int code) {
    for (const auto& t : taken) {
        if (t.second == code) return true;
    }
    return false;
}
}  // namespace

std::set<uint16_t> ButtonActions::keys(int controller, const std::vector<KeyEdge>& edges, int64_t nowNs,
                                       std::vector<std::pair<int, Fired>>* fired, std::vector<KeyEdge>* rest) {
    std::set<uint16_t> withhold;
    auto found = presses_.find(controller);
    if (found == presses_.end()) {
        found = presses_.emplace(controller, pa::Presses()).first;
        found->second.setRules(rules_);
    }
    pa::Presses& presses = found->second;
    std::map<uint16_t, int>& taken = taken_[controller];
    const int64_t ms = toMs(nowNs);
    for (const KeyEdge& e : edges) {
        if (e.down) {
            // By the code the pad sends for it (seenCode): the one the editor stored the rule under.
            const int code = seenCode(controller, e.code);
            if (intercept_ || exempt_.count(e.code) || e.code == BTN_MODE || !presses.hasRule(code)) {
                rest->push_back(e);
                continue;
            }
            // (A second button that comes out as a code already held adds no press: Presses keeps one.)
            for (Fired& f : presses.press(code, ms)) fired->emplace_back(controller, std::move(f));
            taken[e.code] = code;
            withhold.insert(e.code);
            continue;
        }
        // A release is its press's: taken as the same code, or not at all.
        auto t = taken.find(e.code);
        if (t == taken.end()) {
            rest->push_back(e);
            continue;
        }
        const int code = t->second;
        taken.erase(t);
        if (stillTaken(taken, code)) continue;  // another button that comes out as it is still down
        for (Fired& f : presses.release(code, ms)) fired->emplace_back(controller, std::move(f));
    }
    return withhold;
}

void ButtonActions::keysGone(int controller, const std::set<uint16_t>& codes) {
    auto it = presses_.find(controller);
    if (it == presses_.end()) return;
    std::map<uint16_t, int>& taken = taken_[controller];
    for (uint16_t c : codes) {
        auto t = taken.find(c);
        if (t == taken.end()) continue;
        const int code = t->second;
        taken.erase(t);
        if (!stillTaken(taken, code)) it->second.forget(code);
    }
}

void ButtonActions::tick(int64_t nowNs, std::vector<std::pair<int, Fired>>* fired) {
    for (auto& [controller, p] : presses_) {
        for (Fired& f : p.tick(toMs(nowNs))) fired->emplace_back(controller, std::move(f));
    }
}

int64_t ButtonActions::nextDeadlineNs() const {
    int64_t next = -1;
    for (const auto& [controller, p] : presses_) {
        (void)controller;
        const int64_t at = p.nextDeadline();
        if (at >= 0 && (next < 0 || at < next)) next = at;
    }
    return next < 0 ? -1 : next * 1000000;
}

const std::set<uint16_t>& ButtonActions::actionKeys() {
    static const std::set<uint16_t> keys = [] {
        std::set<uint16_t> s;
        for (const pa::ActionKey& k : pa::kActionKeys) {
            if (k.code > 0 && k.code <= KEY_MAX) s.insert(static_cast<uint16_t>(k.code));
        }
        return s;
    }();
    return keys;
}

const std::set<uint16_t>& ButtonActions::tapKeys() {
    static const std::set<uint16_t> keys = [] {
        std::set<uint16_t> s = routerKeys();
        s.insert(actionKeys().begin(), actionKeys().end());
        return s;
    }();
    return keys;
}

bool ButtonActions::propAllowed(const std::string& key) {
    // Android's gammaos keys: the persist or sys namespace, then "gammaos" (CU-W40-D5-4). Checked by
    // name part, so no key prefix is spelled here (the settings inventory lists keys, not checks).
    const size_t dot = key.find('.');
    if (dot == std::string::npos) return false;
    const std::string ns = key.substr(0, dot);
    if (ns != "persist" && ns != "sys") return false;
    const size_t next = key.find('.', dot + 1);
    if (next == std::string::npos || key.compare(dot + 1, next - dot - 1, "gammaos") != 0) return false;
    if (next + 1 >= key.size()) return false;
    for (char c : key) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    return key.back() != '.';
}

std::vector<ActionStep> ButtonActions::plan(int controller, const std::string& spec, const Getter& get) {
    std::vector<ActionStep> out;
    const pa::Action a = pa::parseAction(spec);
    ActionStep s;
    s.controller = controller;
    switch (a.type) {
        case pa::Type::None:
            return out;
        case pa::Type::Key:
            if (a.key <= 0 || a.key > KEY_MAX) {
                s.value = "key action without a key: " + spec;
                break;
            }
            // A keyboard key: below BTN_MISC, or one of the editor's keys above the buttons (Voice
            // Command, Assistant).
            s.kind = a.key < BTN_MISC || actionKeys().count(static_cast<uint16_t>(a.key)) ? ActionStep::Kind::KeyTap
                                                                                         : ActionStep::Kind::PadTap;
            s.code = static_cast<uint16_t>(a.key);
            break;
        case pa::Type::DpadSwap: {
            // Nano's DPAD/Analog Swap tile writes both keys to one value; on is both on.
            const bool on = get(px::kAnalogToDpadKey) == "1" && get(px::kDpadToAnalogKey) == "1";
            const std::string v = on ? "0" : "1";
            out.push_back(ActionStep{ActionStep::Kind::Set, controller, 0, px::kAnalogToDpadKey, v});
            out.push_back(ActionStep{ActionStep::Kind::Set, controller, 0, px::kDpadToAnalogKey, v});
            return out;
        }
        case pa::Type::Prop:
            if (!propAllowed(a.name)) {
                s.value = "set property refused (not a gammaos key): " + a.name;
                break;
            }
            s.kind = ActionStep::Kind::Set;
            s.key = a.name;
            s.value = a.value;
            break;
        case pa::Type::App:
            // An emulator definition, by its id (Nano's picker lists them, CU-W40-D5-6).
            if (!thimsy::padd::isDefinitionId(a.arg)) {
                s.value = "launch app refused (not an emulator definition): " + a.arg;
                break;
            }
            s.kind = ActionStep::Kind::OpenApp;
            s.value = a.arg;
            break;
        case pa::Type::Shell:
            if (a.arg.empty() || a.arg.find('\0') != std::string::npos) {
                s.value = "shell action without a command";
                break;
            }
            s.kind = ActionStep::Kind::Shell;
            s.value = a.arg;
            break;
        case pa::Type::Activity:
            s.value = "Android's Launch Activity has no Linux form (CU-W40-D5-3): " + spec;
            break;
        case pa::Type::Unknown:
            s.value = "unknown action: " + spec;
            break;
    }
    out.push_back(s);
    return out;
}

}  // namespace padd
