// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Chords.h"

#include "NanoBackHold.h"
#include "NanoTwoFingerTap.h"
#include "NanoDeviceKeysRules.h"

// One name for the switch: the shared rule's and the padd contract's (the key padd watches).
static_assert(thimsy::padd::detail::sameKey(android::twofinger::kProp, thimsy::padd::kTwoFingerTapKey),
              "two_finger_quickmenu: NanoTwoFingerTap.h and padd_settings.d/chords.inc differ");

namespace padd {

namespace backhold = android::backhold;

namespace devkeys = android::devkeys;
namespace hkcombo = android::hkcombo;
namespace bmap = android::bmap;
namespace pp = thimsy::padd;

std::string shaderToggled(const std::string& enable) { return hkcombo::boolValue(enable, false) ? "0" : "1"; }

bool overlayReaches(const std::string& path) {
    const std::string first = path.substr(0, path.find_first_of(" :,;\t"));
    return !first.empty() && first != "none";
}

ChordConfig chordConfigFrom(const std::function<std::string(const std::string&)>& prop, int hotkey,
                            bool stickClicks, int back, bool backFallback) {
    ChordConfig c;
    c.hotkey = hotkey;
    c.hotkeysEnabled = hkcombo::boolValue(prop(pp::kHotkeysEnableKey), true);
    auto button = [&](const char* key, Phys def) {
        const std::string v = prop(key);
        return v.empty() ? def : bmap::standardSettingButton(v);
    };
    c.save = button(pp::kHotkeySaveKey, Phys::R1);
    c.load = button(pp::kHotkeyLoadKey, Phys::L1);
    c.fastForward = button(pp::kHotkeyFastForwardKey, Phys::R2);
    c.rewind = button(pp::kHotkeyRewindKey, Phys::L2);
    c.quitButton = button(pp::kHotkeyQuitKey, Phys::kCount);
    c.quitHold = hkcombo::boolValue(prop(pp::kHotkeyQuitHoldKey), true);
    c.buttonMap = button(pp::kHotkeyButtonMapKey, Phys::South);
    c.disc = button(pp::kHotkeyDiscKey, Phys::West);
    c.combo = hkcombo::resolve(prop(pp::kHotkeyComboKey), prop(pp::kHotkeyStartSelectKey), stickClicks);
    c.bindings = hkcombo::boolValue(prop(pp::kBindingsKey), true);
    c.swap = hkcombo::boolValue(prop(pp::kSwapKey), false);
    c.holdHome = hotkey >= 0 && devkeys::functionIsHome(false, back >= 0);
    c.functionHoldMs = devkeys::functionHoldMs(!c.holdHome);
    // The switch's default is on, as Nano's row and PhoneWindowManager read it.
    c.fnToSystem = functionToSystem(c.holdHome, hkcombo::boolValue(prop(pp::kFunctionToSystemKey), true));
    c.back = back;
    c.backFallback = backFallback && back >= 0;
    c.gameWithoutStage = !prop(pp::kGamePidKey).empty();
    c.overlay = overlayReaches(prop(pp::kOverlayPathKey));
    c.fnUsed = prop(pp::kFnUsedKey);
    c.twoFingerTap = android::twofinger::enabled(prop(pp::kTwoFingerTapKey));
    return c;
}

void Chords::setConfig(const ChordConfig& config) {
    const bool fnUsedChanged = config.fnUsed != cfg_.fnUsed;
    if (config.combo != cfg_.combo) hkcombo::reset(menuCombo_);
    // The combo was off, or is now: a button held across that is no tap.
    if (cfg_.hotkeysEnabled != config.hotkeysEnabled || cfg_.bindings != config.bindings) spendCombo();
    // Universal Hotkeys turned off: a button still held runs nothing when it is let go.
    if (cfg_.hotkeysEnabled && !config.hotkeysEnabled) dropWaits();
    cfg_ = config;
    // A chord made with another combo is dropped: hkcombo::step does it on the first key after the
    // change; a key that is no combo button's, let go, does nothing else, so this does it now and
    // the old combo's hold cannot fire meanwhile.
    hkcombo::ChordKey none;
    if (hkcombo::step(combo_, cfg_.combo, none) & hkcombo::kStopHold) comboHoldAt_ = -1;
    // A hold to quit ends with Universal Hotkeys, which gives it: Android reads the setting again when the
    // hold's time is up. The function button's hold goes on to the 10 s emergency, as one pressed now. Its
    // hold Home (holdHome) does not hang on that setting.
    if (!cfg_.hotkeysEnabled) {
        if (holdAt_ >= 0 && !cfg_.holdHome) {
            emergencyAt_ = fnDownAt_ + devkeys::kRecoveryHoldMs * kMs;
            holdAt_ = -1;
        }
        comboHoldAt_ = -1;
    }
    // The session used a Volume press as brightness while the function button was held (C-9b): a
    // chord, as Anbernic + Volume is on Android, so the release opens nothing and the hold ends.
    if (fnUsedChanged && physFunctionHeld()) {
        if (armed_ && functionHeld()) {
            chordUsed_ = true;
            holdAt_ = -1;
        }
        // Another key for Back too (it may be that button): no long press, no 3 s hold, no Back sent.
        backUsed_ = true;
        longBackAt_ = goHomeAt_ = -1;
    }
    updateGame();
}

void Chords::setControllerCodes(int controller, bmap::PadCodes codes) {
    if (codes == bmap::PadCodes::Standard) codes_.erase(controller);
    else codes_[controller] = codes;
}

void Chords::setPadWithoutSticks(bool on) {
    if (on == padWithoutSticks_) return;
    const bool was = startSelectToo();
    padWithoutSticks_ = on;
    if (was == startSelectToo()) return;
    if (menuCombo_.armed) comboHoldAt_ = -1;
    hkcombo::reset(menuCombo_);
}

void Chords::spendCombo() {
    hkcombo::spend(combo_);
    hkcombo::spend(menuCombo_);
}

uint16_t Chords::standardCode(int controller, uint16_t code) const {
    auto it = codes_.find(controller);
    if (it == codes_.end()) return code;
    return static_cast<uint16_t>(bmap::toStandard(it->second, code, /*alts=*/true));
}

void Chords::dropWaits() {
    // Only what the releases would run: the caller goes on keeping those keys from the game until they are
    // let go, so none is left pressed in it.
    fnWaits_.clear();
    combo_.waits.clear();
    menuCombo_.waits.clear();
    quitButtonAt_ = -1;
}

void Chords::forget() {
    fnWaits_.clear();
    armed_ = false;
    fnOverGame_ = false;
    chordUsed_ = false;
    fnBeforeMenu_ = false;
    holdAt_ = emergencyAt_ = quitButtonAt_ = comboHoldAt_ = -1;
    hkcombo::reset(combo_);
    hkcombo::reset(menuCombo_);
    // A Back held across the change sends nothing when let go (Android's nanoChordReset).
    backTaken_ = false;
    backUsed_ = true;
    longBackAt_ = backEmergencyAt_ = -1;
    goHomeAt_ = -1;
    backQuitSent_ = false;
}

void Chords::updateGame() {
    const bool on = stage_ || cfg_.gameWithoutStage;
    if (on == game_) return;
    game_ = on;
    forget();
}

void Chords::setGame(const std::string& stage) {
    // Another game's stage with nothing between seen here: the last game's keys are not this one's.
    if (!stage.empty() && !stageId_.empty() && stage != stageId_) setGameRunning(false);
    stageId_ = stage;
    setGameRunning(!stage.empty());
}

void Chords::setGameRunning(bool on) {
    stage_ = on;
    updateGame();
}

void Chords::setMenuShown(bool shown) {
    if (shown == shown_) return;
    shown_ = shown;
    holdAt_ = quitButtonAt_ = comboHoldAt_ = -1;
    // A hotkey's button held as the menu came or went runs nothing when it is let go, and a combo button is
    // no tap.
    dropWaits();
    spendCombo();
    // A menu opening under a function-button hold (the CPU menu at 2 s, CU-W40-D13-4, or a summon
    // from elsewhere) also ends a shared Back's go-home guarantee: keeping the button down under
    // the menu must not quit the game at 4.5 s. A plain Back's guarantee stands (its menu is the
    // guarantee's own end, and a press made with the menu shown arms it again in backPress).
    if (shown && armed_ && functionHeld()) goHomeAt_ = -1;
    // A function button held across the switch made the switch: its release opens nothing.
    if (functionHeld()) chordUsed_ = true;
    // A Back held across it sends nothing either.
    if (backDown_) {
        backUsed_ = true;
        longBackAt_ = -1;
    }
}

void Chords::anotherMenuShown() {
    if (functionHeld()) fnBeforeMenu_ = true;
}

bool Chords::isBack(int controller, uint16_t code) const {
    return controller == kBuiltIn && cfg_.back >= 0 && code == cfg_.back;
}

bool Chords::physFunction(int controller, uint16_t code) const {
    if (code == BTN_MODE) return true;
    if (controller != kBuiltIn) return false;
    return (cfg_.hotkey >= 0 && code == cfg_.hotkey) || (cfg_.backFallback && isBack(controller, code));
}

bool Chords::isFunction(int controller, uint16_t code) const {
    return physFunction(controller, code) && !(backDown_ && isBack(controller, code));
}

bool Chords::functionHeld() const {
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (isFunction(c.first, k)) return true;
        }
    }
    return false;
}

bool Chords::triggerChord() const {
    if (!game_ || shown_ || !cfg_.hotkeysEnabled) return false;
    if (cfg_.fnToSystem && fnOverGame_ && functionHeld()) return true;
    // Until both of the combo's buttons are let go, as step keeps the keys. menuCombo_ is armed only where
    // Start + Select is a hotkey combo too.
    return cfg_.bindings && (combo_.armed || (startSelectToo() && menuCombo_.armed));
}

bool Chords::physFunctionHeld() const {
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (physFunction(c.first, k)) return true;
        }
    }
    return false;
}

bool Chords::heldOn(int controller, int code) const {
    auto it = held_.find(controller);
    return code >= 0 && it != held_.end() && it->second.count(static_cast<uint16_t>(code)) > 0;
}

bool Chords::otherHeld(int controller, uint16_t code) const {
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (c.first == controller && k == code) continue;
            return true;
        }
    }
    return false;
}

bool Chords::comboOtherButton(const hkcombo::Combo& combo, int controller, uint16_t code) const {
    if (isFunction(controller, code) || combo.slotOfLinux(code) >= 0) return false;
    switch (code) {
        case BTN_DPAD_UP:
        case BTN_DPAD_DOWN:
        case BTN_DPAD_LEFT:
        case BTN_DPAD_RIGHT:
            return true;  // KEYCODE_DPAD_* (a hat is axes: Android's policy sees no key for it either)
        default:
            break;
    }
    const Phys p = bmap::standardPhysOf(code);
    return p != Phys::kCount && p != Phys::Home;
}

bool Chords::comboOtherHeld(const hkcombo::Combo& combo, int controller, uint16_t code) const {
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (c.first == controller && k == code) continue;
            if (comboOtherButton(combo, c.first, k)) return true;
        }
    }
    return false;
}

Phys Chords::seenAs(uint16_t code) const {
    const Phys p = bmap::standardPhysOf(code);
    return cfg_.swap ? bmap::swappedPhys(p) : p;
}

bool Chords::isDiscButton(uint16_t code) const {
    const Phys p = bmap::standardPhysOf(code);  // before the swap: ABXY Swap never moves it
    return p != Phys::kCount && p == cfg_.disc;
}

void Chords::action(ChordAction::Kind kind, int controller, std::vector<ChordAction>* out) {
    ChordAction a;
    a.kind = kind;
    a.controller = controller;
    out->push_back(a);
}

void Chords::summon(int which, int controller, std::vector<ChordAction>* out) {
    if (!shown_ && !cfg_.overlay) {
        // No Nano menu over this game (overlay.md 4.5): the tap asks for the game's own menu, and
        // Applications and the button map have nothing to open them. The chord stays withheld.
        if (which == 1) action(ChordAction::Kind::Menu, controller, out);
        return;
    }
    ChordAction a;
    a.kind = ChordAction::Kind::Summon;
    a.summon = which;
    a.controller = controller;
    out->push_back(a);
}

int Chords::hotkeyOf(uint16_t code) const {
    if (dpadKeys_ && android::dpadaxis::isBtnDpad(code)) return android::dpadaxis::hotkeyOfDirection(code);
    // The Disc Swap Button first, by position before the swap, as nano-144's nanoHotkey checks it
    // ahead of the hotkey buttons (HOTKEYS.md, Disc swap).
    if (isDiscButton(code)) return hkcombo::kDiscNext;
    // By the position games see (after ABXY Swap), as Android matches the keycode gammapad gives.
    const Phys game = seenAs(code);
    if (game == Phys::kCount) return hkcombo::kNoHotkey;
    const struct {
        Phys button;
        int hotkey;
    } hot[] = {{cfg_.quitButton, hkcombo::kQuitGame},   // first, as in PhoneWindowManager's nanoHotkeyOf
               {cfg_.save, hkcombo::kSaveState},
               {cfg_.load, hkcombo::kLoadState},
               {cfg_.fastForward, hkcombo::kFastForward},
               {cfg_.rewind, hkcombo::kRewind}};
    for (const auto& h : hot) {
        if (h.button == game) return h.hotkey;
    }
    return hkcombo::kNoHotkey;
}

void Chords::waitFor(int controller, uint16_t code, int hotkey) {
    fnWaits_.add({code, controller, hotkey, -1});
}

void Chords::startQuitHold(int controller, uint16_t code, int hotkey, int64_t now) {
    if (hotkey != hkcombo::kQuitGame || !cfg_.quitHold) return;
    quitButtonAt_ = now + kQuitButtonNs;
    quitButtonController_ = controller;
    quitButtonCode_ = code;
}

void Chords::runHotkey(int hotkey, int controller, std::vector<ChordAction>* out) {
    const char* name = nullptr;
    switch (hotkey) {
        case hkcombo::kApplications: summon(2, controller, out); return;
        case hkcombo::kButtonMap: summon(3, controller, out); return;
        case hkcombo::kShader: action(ChordAction::Kind::Shader, controller, out); return;
        case hkcombo::kQuitGame:
            // With Hold to Quit on its 1 s hold is what quits (tick); let go before that it does nothing.
            if (!cfg_.quitHold) action(ChordAction::Kind::Quit, controller, out);
            return;
        case hkcombo::kDpadAxisLeft:
        case hkcombo::kDpadAxisDown:
        case hkcombo::kDpadAxisRight:
        case hkcombo::kDpadAxisUp: {
            android::dpadaxis::Mode mode;
            if (!dpadAxis_ || !android::dpadaxis::modeOfHotkey(hotkey, &mode)) return;
            action(ChordAction::Kind::DpadAxis, controller, out);
            out->back().key = static_cast<int>(mode);
            return;
        }
        case hkcombo::kSaveState: name = "save_state"; break;
        case hkcombo::kLoadState: name = "load_state"; break;
        case hkcombo::kFastForward: name = "fast_forward"; break;
        case hkcombo::kRewind: name = "rewind"; break;
        case hkcombo::kDiscNext: name = "disc_next"; break;
        case hkcombo::kMenu: name = "menu"; break;
        default: return;
    }
    ChordAction a;
    a.kind = ChordAction::Kind::Hotkey;
    a.controller = controller;
    a.hotkey = name;
    out->push_back(a);
}

bool Chords::comboKey(int controller, uint16_t code, bool down, int64_t now, std::vector<ChordAction>* out) {
    // Start + Select is not the combo (L3 + R3, or none): with L1 + R1 it still opens the emulator's menu, and
    // for a controller without stick clicks it is a combo too (startSelectToo).
    const hkcombo::Combo startSelect = hkcombo::startSelect();
    if (cfg_.combo == startSelect) return stepCombo(&combo_, startSelect, controller, code, down, now, out);
    // A button pressed while one of the two is made is that one's third button, and nothing of the other's.
    // (The other one still follows its own two buttons: hkcombo::beside.)
    if (down && menuCombo_.armed) {
        const bool keep = stepCombo(&menuCombo_, startSelect, controller, code, down, now, out);
        if (keep) hkcombo::beside(combo_, cfg_.combo, chordKey(combo_, cfg_.combo, controller, code, down, now));
        return keep;
    }
    bool keep = stepCombo(&combo_, cfg_.combo, controller, code, down, now, out);
    if (down && combo_.armed) {
        if (keep) hkcombo::beside(menuCombo_, startSelect, chordKey(menuCombo_, startSelect, controller, code, down, now));
        return keep;
    }
    keep |= stepCombo(&menuCombo_, startSelect, controller, code, down, now, out);
    return keep;
}

hkcombo::ChordKey Chords::chordKey(const hkcombo::ChordState& s, const hkcombo::Combo& combo, int controller,
                                  uint16_t code, bool down, int64_t now) const {
    const bool hotkeys = &s == &combo_ || startSelectToo();  // else the other one has only the menu
    // padd's (controller, code, held) state as hkcombo's key. padd hears every edge of every pad, so
    // a press is always fresh and "held" is what the pads really hold; a release counts only from
    // the controller its press came from (several pads at once).
    hkcombo::ChordKey k;
    k.slot = combo.slotOfLinux(code);
    if (!down && k.slot >= 0 && s.downDev[k.slot] != controller) k.slot = -1;
    k.own = hotkeys;
    k.down = down;
    k.fresh = down;
    k.t = static_cast<long>(now / kMs);
    k.dev = controller;
    k.canArm = game_ && !shown_ && cfg_.hotkeysEnabled && cfg_.bindings;
    // Only the pad buttons Android's comboOtherButtons lists stop its hold to quit; a capture button or a
    // paddle held does not, as on Android.
    k.otherHeld = comboOtherHeld(combo, controller, code);
    for (int i = 0; i < 2; ++i) {
        k.held[i] = i == k.slot ? down : heldOn(s.downDev[i], combo.linuxCode(i));
    }
    k.key = code;
    k.hotkey = hotkeys && k.canArm ? hotkeyOf(code) : hkcombo::kNoHotkey;
    k.menu = k.canArm && ownMenu_;
    k.menuSlot = combo.slotOfLinux(ownMenuButton_);
    // L1 and R1 by position (ABXY Swap moves neither).
    const Phys p = bmap::standardPhysOf(code);
    k.shoulder = p == Phys::L1 ? 0 : p == Phys::R1 ? 1 : -1;
    k.shoulderHeld[0] = heldOn(controller, BTN_TL);
    k.shoulderHeld[1] = heldOn(controller, BTN_TR);
    return k;
}

bool Chords::stepCombo(hkcombo::ChordState* s, const hkcombo::Combo& combo, int controller, uint16_t code,
                       bool down, int64_t now, std::vector<ChordAction>* out) {
    const bool hotkeys = s == &combo_ || startSelectToo();
    const hkcombo::ChordKey k = chordKey(*s, combo, controller, code, down, now);
    const bool wasNoop = s->noop;
    const unsigned act = hkcombo::step(*s, combo, k);
    // L1 and R1 are both down on Start + Select: whatever else was held for a hotkey runs nothing (step
    // dropped the chord's own), the Quit Game Button's 1 s hold included, whichever button that is.
    if (s->noop && !wasNoop) {
        fnWaits_.clear();
        (hotkeys ? menuCombo_ : combo_).waits.clear();
        quitButtonAt_ = -1;
        menuButtons_ = game_ && !shown_;
    }
    // A shoulder button's hotkey went as the other one was pressed: with it the Quit Game Button's hold.
    if (quitButtonAt_ >= 0 && !fnWaits_.has(quitButtonController_, quitButtonCode_) &&
        !combo_.waits.has(quitButtonController_, quitButtonCode_) &&
        !menuCombo_.waits.has(quitButtonController_, quitButtonCode_)) {
        quitButtonAt_ = -1;
    }
    if (hotkeys && (act & hkcombo::kStopHold)) comboHoldAt_ = -1;
    if (hotkeys && (act & hkcombo::kStartHold)) comboHoldAt_ = now + hkcombo::kHoldMs * kMs;
    if (act & hkcombo::kGiveBack) {
        // L1, R1, Start and Select: the game's, all four (RetroArch's menu combo).
        for (uint16_t c : {BTN_START, BTN_SELECT, BTN_TL, BTN_TR}) {
            if (c != code && kept_.count({controller, c})) given_.insert({controller, c});
        }
    }
    if (act & hkcombo::kTap) {
        auto kept = kept_.find({controller, code});  // not one Browser Mode had
        if (kept != kept_.end()) {
            ChordAction a;
            a.kind = ChordAction::Kind::Tap;
            a.controller = controller;
            a.key = kept->second;
            out->push_back(a);
        }
    }
    if (act & hkcombo::kHotkey) runHotkey(s->run, controller, out);
    if (!(act & hkcombo::kWait)) return false;
    if (browser_ && k.slot >= 0) return false;  // Browser Mode's, which keeps it from the page
    if (shown_ && k.slot < 0) return false;     // the menu's, the combo still held from before it
    if (!s->noop) {
        if (s->waits.has(controller, code)) startQuitHold(controller, code, k.hotkey, now);
        return true;
    }
    // The last of the four, over a program with a menu: the game lets go of the others it has.
    for (uint16_t c : {BTN_START, BTN_SELECT, BTN_TL, BTN_TR}) {
        if (c != code && heldOn(controller, c) && !kept_.count({controller, c})) letGo_[controller].insert(c);
    }
    return true;
}

void Chords::comboGone(hkcombo::ChordState* s, const hkcombo::Combo& combo, int controller,
                       const std::set<uint16_t>* codes) {
    if (codes) {
        for (uint16_t c : *codes) s->waits.drop(controller, c);
    } else {
        s->waits.dropDevice(controller);
    }
    for (int i = 0; i < 2; ++i) {
        if (s->downDev[i] != controller) continue;
        if (!codes || (combo.enabled && codes->count(static_cast<uint16_t>(combo.linuxCode(i))))) s->down[i] = false;
    }
    if (s->armed && !s->down[0] && !s->down[1]) {
        hkcombo::disarm(*s);
        if (s == &combo_) comboHoldAt_ = -1;
    }
}

bool Chords::backPress(int64_t now) {
    backDown_ = true;
    backDownAt_ = now;
    longBackAt_ = backEmergencyAt_ = -1;
    if (shown_) {
        // The menu's: Nano acts on its release (devkeys::backRelease there). Held 10 s it is the
        // recovery key, as Back is to Android's drop_input.
        backTaken_ = false;
        backUsed_ = false;
        backEmergencyAt_ = now + devkeys::kRecoveryHoldMs * kMs;
        if (armed_ && functionHeld()) {
            chordUsed_ = true;  // a key with the function button
        } else {
            // By the device, not by the path this press took: Android's nanoBackHoldKey is given
            // NanoKeys.sharedBack at every Back press, the menu shown or not.
            armGoHome(now, cfg_.backFallback);
        }
        return false;
    }
    // Over a game: kept until it is let go. Like any other key it ends a hold to quit. Pressed while
    // the function button is held it makes a chord: the button's release opens no Quick Menu and,
    // with Universal Hotkeys on, Back sends nothing.
    backTaken_ = true;
    bool chord = false;
    if (armed_ && functionHeld()) {
        chordUsed_ = true;
        chord = cfg_.hotkeysEnabled;
    }
    holdAt_ = -1;
    comboHoldAt_ = -1;
    backUsed_ = chord;
    if (!chord) {
        longBackAt_ = now + kLongBackMs * kMs;
        armGoHome(now, cfg_.backFallback);  // Toolbox's switch off: still the device's shared Back
    }
    return true;
}

void Chords::armGoHome(int64_t now, bool sharedBack) {
    goHomeAt_ = now + backhold::guaranteeDelayMs(sharedBack) * kMs;
    backQuitSent_ = false;
}

void Chords::backReleased(uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    backDown_ = false;
    longBackAt_ = backEmergencyAt_ = -1;
    if (backTaken_ && game_ && !shown_) {
        const long heldMs = static_cast<long>((now - backDownAt_) / kMs);
        if (backRelease(false, backUsed_, heldMs) == BackRelease::Back) {
            ChordAction a;
            a.kind = ChordAction::Kind::Back;
            a.controller = kBuiltIn;
            a.key = code;
            out->push_back(a);
        }
    }
    backTaken_ = false;
    backUsed_ = false;
}

bool Chords::press(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    // Back takes its own path (it acts on release) unless it doubles as the function button over a
    // game. Decided at the press, so its release follows the same path.
    const bool back = isBack(controller, code) && !(sharedBack() && !shown_);
    const bool fn = !back && isFunction(controller, code);
    const bool firstFunction = fn && !functionHeld();
    const bool others = otherHeld(controller, code);
    held_[controller].insert(code);
    // The home: Nano's own chords, nothing withheld. With the menu shown and no game (intercept
    // left on after the stage ended, an overlay crash) the function button still arms, so its 10 s
    // hold turns intercept off, as Android's recovery hold does whenever drop_input is set.
    if (!acting()) return false;

    // Any other key while Back is held: no 3 s hold (it is a chord, or Back is being used).
    if (goHomeAt_ >= 0 && !isBack(controller, code)) goHomeAt_ = -1;
    if (back) return backPress(now);
    // Another key while Back is held over a game: Back will send nothing (HOTKEYS.md).
    if (backDown_ && backTaken_) {
        backUsed_ = true;
        longBackAt_ = -1;
    }

    if (fn) {
        // Toolbox's switch off: over a game the button is the game's, and arms nothing. With the
        // menu shown it still never reaches the menu, and its 10 s hold still gives the pad back.
        if (!shown_ && !cfg_.fnToSystem) return false;
        if (game_ && !shown_) fnOverGame_ = true;
        if (firstFunction) {
            armed_ = true;
            chordUsed_ = false;
            fnBeforeMenu_ = false;
            fnSystem_ = cfg_.fnToSystem;
            // A key already held: not the clean hold thimsy-rescue times.
            fnHoldClean_ = !others;
            fnDownAt_ = now;
            fnController_ = controller;
            // Held on its own: devkeys::functionHold. Home is always reachable; the hold to quit needs the
            // menu hidden. Without a quit the recovery hold gives the pad back, after a Home that nothing
            // answered too. A key already held does not stop the quit (R2 on the gas), as on Android: only
            // one pressed during the hold does. Home wants the button on its own.
            const devkeys::FunctionHold hold = devkeys::functionHold(cfg_.holdHome, cfg_.hotkeysEnabled);
            const bool quit = !shown_ && hold == devkeys::FunctionHold::Quit;
            const bool canHold = quit || (hold == devkeys::FunctionHold::Home && !others);
            holdAt_ = canHold ? now + cfg_.functionHoldMs * kMs : -1;
            emergencyAt_ = quit ? -1 : now + devkeys::kRecoveryHoldMs * kMs;
            comboHoldAt_ = -1;
            // A Back that doubles as the function button, over a game: its 3 s guarantee runs after
            // the function button's own hold (backhold::guaranteeDelayMs).
            if (!shown_ && isBack(controller, code)) armGoHome(now, true);
        } else {
            chordUsed_ = true;  // a second function button: a chord of nothing
            holdAt_ = -1;
        }
        return true;  // never reaches the game, nor the menu
    }

    // Function + Select: the global shader (C-9a, global-shaders.md 8), as Select is let go, with the
    // menu shown or not and the function button given to games or not: Android reads the button's
    // physical state for this one. Select is kept from the game and from the menu.
    if (bmap::standardPhysOf(code) == Phys::Select && physFunctionHeld()) {
        if (armed_) {
            chordUsed_ = true;
            holdAt_ = -1;
        }
        waitFor(controller, code, hkcombo::kShader);
        return true;
    }

    if (armed_ && functionHeld()) {
        chordUsed_ = true;
        holdAt_ = -1;  // any other key cancels the hold until the function button is let go
        const Phys p = bmap::standardPhysOf(code);  // before the swap
        // A hold that began under the menu, which has closed since: its press was the menu's, so over the
        // game it makes no chord, as Android's PhoneWindowManager, which never saw that press, reads none.
        // Start and the Button Map Button open nothing and stay from the game (they would act in it as
        // the menu's leftovers); any other key is the game's, below.
        const bool menusHold = !shown_ && !fnOverGame_;
        // With the menu shown, Start and the Button Map Button make the same two chords, which Nano
        // reads as nano-144's evdev path reads the function button held with them: Applications and
        // the button map open or close (CU-W40-D3-2). Any other key goes to the menu as a normal
        // press, and no hotkey runs: nano-144's PhoneWindowManager reads no chord while the overlay
        // is up.
        if (p == Phys::Start) {
            if (!menusHold) waitFor(controller, code, hkcombo::kApplications);
            return true;
        }
        if (p != Phys::kCount && p == cfg_.buttonMap) {
            if (!menusHold) waitFor(controller, code, hkcombo::kButtonMap);
            return true;
        }
        if (shown_) return false;  // the menu gets it as a normal press
        // With Universal Hotkeys off the key is the game's, as Android's armedPress has it.
        if (!menusHold && cfg_.hotkeysEnabled) {
            const int hotkey = hotkeyOf(code);
            if (hotkey != hkcombo::kNoHotkey) waitFor(controller, code, hotkey);
            startQuitHold(controller, code, hotkey, now);
            return true;  // the game never sees half a chord, nor the menu half of one
        }
    }

    // The hotkey combo, over a game with the menu hidden.
    return comboKey(controller, code, true, now, out);
}

void Chords::release(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    const bool backKey = backDown_ && isBack(controller, code);
    const bool wasFunction = !backKey && isFunction(controller, code);
    auto it = held_.find(controller);
    if (it != held_.end()) {
        it->second.erase(code);
        if (it->second.empty()) held_.erase(it);
    }
    if (quitButtonAt_ >= 0 && controller == quitButtonController_ && code == quitButtonCode_) quitButtonAt_ = -1;
    if (isBack(controller, code)) goHomeAt_ = -1;
    // A key pressed with the function button held: what it was pressed for runs now, the function button
    // still held or let go before it (its own release opened nothing: chordUsed_).
    const int waited = fnWaits_.letGo(controller, code);
    if (waited != hkcombo::kNoHotkey && acting()) runHotkey(waited, controller, out);
    comboKey(controller, code, false, now, out);
    if (backKey) {
        backReleased(code, now, out);
        return;
    }
    if (!wasFunction || functionHeld()) return;
    // The last function button let go: devkeys::functionRelease decides.
    if (acting() && armed_ && fnSystem_) {
        const long heldMs = static_cast<long>((now - fnDownAt_) / kMs);
        if (devkeys::functionRelease(cfg_.holdHome, cfg_.hotkeysEnabled, chordUsed_ || fnBeforeMenu_, heldMs,
                                     cfg_.functionHoldMs) == devkeys::FunctionRelease::QuickMenu) {
            if (!shown_ && isBack(controller, code) && backRelease(true, false, heldMs) == BackRelease::Back) {
                // A Back that doubles as the function button, tapped on its own: Back, as the game
                // would have had it.
                ChordAction a;
                a.kind = ChordAction::Kind::Back;
                a.controller = kBuiltIn;
                a.key = code;
                out->push_back(a);
            } else {
                summon(1, fnController_, out);
            }
        }
    }
    armed_ = false;
    fnOverGame_ = false;
    chordUsed_ = false;
    fnBeforeMenu_ = false;
    holdAt_ = emergencyAt_ = -1;
}

bool Chords::dpadPress(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    if (!dpadAxis_ || !game_ || shown_ || !cfg_.hotkeysEnabled) return false;
    const bool fn = cfg_.fnToSystem && fnOverGame_ && functionHeld();
    // Both of a combo's buttons are held: the one chosen, or Start + Select beside it (startSelectToo). With one of
    // them left the direction is no hotkey, and the merger's chord keeps it from the game.
    const auto held = [](const hkcombo::ChordState& s) { return s.armed && !s.noop && s.down[0] && s.down[1]; };
    if (!fn && !(cfg_.bindings && (held(combo_) || (startSelectToo() && held(menuCombo_))))) return false;
    const bool first = dpadKept_.empty();
    dpadKept_.insert(code);
    if (fn) {
        chordUsed_ = true;
        holdAt_ = -1;
        goHomeAt_ = -1;  // a Back that doubles as the function button
        if (first) waitFor(controller, code, hotkeyOf(code));
    } else if (first) {
        comboKey(controller, code, true, now, out);  // its wait, and the end of the hold to quit
    }
    return true;
}

void Chords::dpadRelease(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    if (dpadKept_.erase(code) == 0) return;
    const int waited = fnWaits_.letGo(controller, code);
    if (waited != hkcombo::kNoHotkey && acting()) runHotkey(waited, controller, out);
    comboKey(controller, code, false, now, out);
}

void Chords::publishFunction(std::vector<ChordAction>* out) {
    const bool on = acting() && physFunctionHeld();
    if (on == fnShown_) return;
    fnShown_ = on;
    ChordAction a;
    a.kind = ChordAction::Kind::Function;
    a.down = on;
    a.controller = kBuiltIn;
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (on && physFunction(c.first, k)) a.controller = c.first;
        }
    }
    out->push_back(a);
}

void Chords::publishHold(int64_t nowNs, std::vector<ChordAction>* out) {
    // The clean hold (CU-W40-D13-4): armed on its own over a game, the menu hidden, a Nano menu
    // over the game for thimsy-rescue to draw the CPU menu through, and not used in a chord. Any
    // of those ending (a chord key, fn_used, the menu opening, the hold to quit, the emergency,
    // the game ending, the pad going) ends the published hold at the next keys() or tick(), as
    // publishFunction's state does.
    const bool on = fnHoldClean_ && armed_ && !chordUsed_ && fnSystem_ && game_ && !shown_ && cfg_.overlay &&
                    functionHeld();
    if (on == fnHoldShown_) return;
    fnHoldShown_ = on;
    ChordAction a;
    a.kind = ChordAction::Kind::FunctionHold;
    a.down = on;
    a.controller = fnController_;
    // Timed from when the hold became publishable, which is the press itself (keys() publishes in
    // the press's own call) unless a Nano menu over the game arrived under a hold already running:
    // thimsy-rescue then gets its whole 2 s from then, never a hold that is already old enough.
    a.holdSinceMs = on ? nowNs / kMs : 0;
    out->push_back(a);
}

std::set<uint16_t> Chords::keys(int controller, const std::vector<KeyEdge>& edges, int64_t nowNs,
                                std::vector<ChordAction>* out) {
    tick(nowNs, out);
    std::set<uint16_t> keep;
    // Every rule below reads gamepad.rst codes; what to keep is said in the device's own codes.
    for (const KeyEdge& e : edges) {
        if (e.down) continue;
        const uint16_t s = standardCode(controller, e.code);
        if (dpadKeys_ && android::dpadaxis::isBtnDpad(s)) {
            dpadRelease(controller, s, nowNs, out);
            continue;
        }
        release(controller, s, nowNs, out);
        kept_.erase({controller, s});
    }
    // Presses: function buttons first, so a chord pressed in one report still counts.
    std::vector<std::pair<uint16_t, uint16_t>> presses;  // (the device's code, its gamepad.rst code)
    for (const KeyEdge& e : edges) {
        const uint16_t s = standardCode(controller, e.code);
        if (e.down && isFunction(controller, s)) presses.push_back({e.code, s});
    }
    for (const KeyEdge& e : edges) {
        const uint16_t s = standardCode(controller, e.code);
        if (e.down && !isFunction(controller, s)) presses.push_back({e.code, s});
    }
    for (const auto& p : presses) {
        if (dpadKeys_ && android::dpadaxis::isBtnDpad(p.second)) {
            if (dpadPress(controller, p.second, nowNs, out)) keep.insert(p.first);
            continue;
        }
        if (press(controller, p.second, nowNs, out)) {
            keep.insert(p.first);
            kept_[{controller, p.second}] = p.first;
        }
    }
    // A press kept until now that the game gets after all, by the device's own code: this batch's is
    // simply not kept, an earlier one's goes to the caller (takeGiven).
    for (const auto& g : given_) {
        auto it = kept_.find(g);
        if (it == kept_.end()) continue;
        if (!keep.erase(it->second)) giveBack_[g.first].insert(it->second);
        kept_.erase(it);
    }
    given_.clear();
    publishFunction(out);
    publishHold(nowNs, out);
    return keep;
}

std::set<uint16_t> Chords::takeGiven(int controller) {
    auto it = giveBack_.find(controller);
    if (it == giveBack_.end()) return {};
    std::set<uint16_t> codes = std::move(it->second);
    giveBack_.erase(it);
    return codes;
}

std::set<uint16_t> Chords::takeLetGo(int controller) {
    auto it = letGo_.find(controller);
    if (it == letGo_.end()) return {};
    std::set<uint16_t> codes = std::move(it->second);
    letGo_.erase(it);
    return codes;
}

void Chords::controllerGone(int controller) {
    held_.erase(controller);
    dpadKept_.clear();
    // What its keys' releases would have run goes with them.
    fnWaits_.dropDevice(controller);
    comboGone(&combo_, cfg_.combo, controller, nullptr);
    comboGone(&menuCombo_, hkcombo::startSelect(), controller, nullptr);
    giveBack_.erase(controller);
    letGo_.erase(controller);
    for (auto it = kept_.begin(); it != kept_.end();) {
        if (it->first.first == controller) it = kept_.erase(it);
        else ++it;
    }
    codes_.erase(controller);
    if (quitButtonAt_ >= 0 && quitButtonController_ == controller) quitButtonAt_ = -1;
    if (!functionHeld()) {
        armed_ = fnOverGame_ = false;
        holdAt_ = emergencyAt_ = -1;
    }
}

void Chords::keysGone(int controller, const std::set<uint16_t>& codes) {
    if (codes.empty()) return;
    auto it = held_.find(controller);
    std::set<uint16_t> gone;  // as gamepad.rst's
    for (uint16_t c : codes) {
        const uint16_t s = standardCode(controller, c);
        gone.insert(s);
        dpadKept_.erase(s);
        if (backDown_ && isBack(controller, s)) {
            // Gone, not let go: it sends nothing.
            backDown_ = backTaken_ = false;
            longBackAt_ = backEmergencyAt_ = -1;
        }
        if (isBack(controller, s)) goHomeAt_ = -1;
        if (it != held_.end()) it->second.erase(s);
        fnWaits_.drop(controller, s);  // gone, not let go: it runs nothing
        kept_.erase({controller, s});
        if (quitButtonAt_ >= 0 && quitButtonController_ == controller && quitButtonCode_ == s) quitButtonAt_ = -1;
    }
    if (it != held_.end() && it->second.empty()) held_.erase(it);
    comboGone(&combo_, cfg_.combo, controller, &gone);
    comboGone(&menuCombo_, hkcombo::startSelect(), controller, &gone);
    if (!functionHeld()) {
        armed_ = fnOverGame_ = false;
        holdAt_ = emergencyAt_ = -1;
    }
}

void Chords::tick(int64_t nowNs, std::vector<ChordAction>* out) {
    auto due = [&](int64_t* at) {
        if (*at < 0 || nowNs < *at) return false;
        *at = -1;
        return true;
    };
    if (due(&holdAt_) && (game_ || (cfg_.holdHome && shown_)) && armed_ && !chordUsed_ && functionHeld()) {
        // With no Back button: Nano's menu in front, as Back's own 3 s below; the router quits the game.
        action(cfg_.holdHome ? ChordAction::Kind::GoHome : ChordAction::Kind::Quit, fnController_, out);
        chordUsed_ = true;
        if (goHomeAt_ >= 0) backQuitSent_ = true;  // a shared Back's own hold to quit
    }
    if (due(&emergencyAt_) && (game_ || shown_) && armed_ && functionHeld()) {
        action(ChordAction::Kind::Emergency, fnController_, out);
        chordUsed_ = true;
    }
    if (due(&quitButtonAt_) && game_ && heldOn(quitButtonController_, quitButtonCode_)) {
        action(ChordAction::Kind::Quit, quitButtonController_, out);
        chordUsed_ = true;
    }
    if (due(&comboHoldAt_) && game_) {
        const bool other = menuCombo_.armed && startSelectToo();
        const hkcombo::ChordState& s = other ? menuCombo_ : combo_;
        const hkcombo::Combo combo = other ? hkcombo::startSelect() : cfg_.combo;
        if (s.armed && heldOn(s.downDev[0], combo.linuxCode(0)) && heldOn(s.downDev[1], combo.linuxCode(1))) {
            action(ChordAction::Kind::Quit, s.downDev[0], out);
        }
    }
    // Back held to the long press over a game: the long-press exit; its release sends nothing.
    if (due(&longBackAt_) && game_ && !shown_ && backDown_ && backTaken_ && !backUsed_) {
        action(ChordAction::Kind::Quit, kBuiltIn, out);
        backUsed_ = true;
        if (goHomeAt_ >= 0) backQuitSent_ = true;
    }
    // Back held 3 s (4.5 s where it doubles as the function button): Nano's menu in front. Its
    // release then sends nothing, and opens no Quick Menu.
    if (due(&goHomeAt_) && acting() && cfg_.back >= 0 && heldOn(kBuiltIn, cfg_.back)) {
        ChordAction a;
        a.kind = ChordAction::Kind::GoHome;
        a.controller = kBuiltIn;
        a.quitSent = backQuitSent_;
        out->push_back(a);
        backUsed_ = true;
        longBackAt_ = -1;
        if (armed_) {
            chordUsed_ = true;
            holdAt_ = -1;
        }
    }
    // Back held 10 s with the menu shown: the recovery, as the function button's.
    if (due(&backEmergencyAt_) && shown_ && backDown_) {
        action(ChordAction::Kind::Emergency, kBuiltIn, out);
    }
    publishFunction(out);
    publishHold(nowNs, out);
}

int64_t Chords::nextDeadlineNs() const {
    int64_t next = -1;
    for (int64_t at : {holdAt_, emergencyAt_, quitButtonAt_, comboHoldAt_, longBackAt_, backEmergencyAt_, goHomeAt_}) {
        if (at >= 0 && (next < 0 || at < next)) next = at;
    }
    return next;
}

}  // namespace padd
