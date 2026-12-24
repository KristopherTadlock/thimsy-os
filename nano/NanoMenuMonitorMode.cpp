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

// Settings > Display Settings > External Display (and the Quick Menu > Display copy): the monitor's
// Output Resolution (one list of modes, each a size at one rate) and Forget Monitor Resolutions.
// system_server holds the monitor's mode (DisplayManagerService.gammaos*MonitorMode); Nano asks it
// through `cmd display gammaos-monitor-mode`, off the render thread, and reads what it holds from
// sys.gammaos.display.monitor_mode. On Linux the home Nano holds it itself, with the same answers
// (the MonitorModes seam, platform/seams/MonitorModes.h).
//
// A mode chosen in Output Resolution runs as a trial (`try`): system_server reverts it after 15 s
// unless Nano sends `keep`, so a monitor that shows nothing at the new mode comes back by itself,
// even if Nano dies. Meanwhile Nano asks Keep This Resolution?, the cursor on Revert, and takes no
// answer for its first kGuardMs, so the press that chose the mode can't keep it. B, closing the
// dialog and the countdown all revert. Auto (`auto`) and Forget Monitor Resolutions (`forget`) go
// back to the mode system_server picks, so they run at once.
//
// Over a running game the rows are dimmed and do nothing: a new size can restart an emulator, and
// any change blanks the monitor for a second or more.
//
// In Dual Screen with a monitor in, also Main Screen (dual_screen_43_plan.md
// section 5). Main Screen asks system_server (`cmd display gammaos-main`) to make the built-in
// screen display 0: the game, the home and the controller move there, and the monitor becomes the
// second screen. That runs as a trial, held in system_server like a resolution's: Keep This Main
// Screen? on the new main screen (the cursor on Keep: the prompt is always visible, and a second press
// of A must not undo the swap), and the monitor is main again after 15 s unless kept. The monitor
// is the default, so going back to it needs no trial. There is no Controller Focus: the controller
// never has focus on the second screen (owner rule 2026-12-10).

#define LOG_TAG "NanoMenu"

#include "NanoMenu.h"
#include "NanoI18n.h"
#include "NanoLaunch.h"
#include "NanoMonitorMode.h"
#include "NanoPlatform.h"     // GamePause::waitSent before the screens swap
#include "NanoScreenChoice.h"
#include "platform/seams/MonitorModes.h"

#include <cutils/properties.h>
#include <log/log.h>
#include <stdio.h>
#include <utils/SystemClock.h>

#include <algorithm>
#include <thread>

namespace android {

namespace {

constexpr const char* kMonitorModeProp = "sys.gammaos.display.monitor_mode";   // "WxH@HZ;auto|user|trial"
constexpr long kGuardMs = 750;      // Keep This Resolution? takes no answer this long after it opens
constexpr int kTrialSecs = 15;      // GammaosScreenArrangement.TRIAL_MS
constexpr int kIcon = 16;           // the display icon, as the External Display rows have
constexpr int kRowResolution = 0, kRowForget = 1;   // the rows' it.b
constexpr int kKeyResolution = 68, kKeyTrial = 70;  // the theme keys
constexpr int kRevert = 1;          // Keep This Resolution?'s options: 0 Keep, 1 Revert
constexpr int kKeyMain = 71, kKeyMainTrial = 72;   // Main Screen's chooser and Keep This Main Screen?
constexpr const char* kMainNowProp = "sys.gammaos.display.main_now";   // monitor, panel or ""

// "60 Hz"
std::string rateWords(const monmode::Mode& m) {
    char buf[64];
    snprintf(buf, sizeof(buf), trDyn("%s Hz"), m.rate.c_str());
    return buf;
}

// "2560 x 1440 at 60 Hz"
std::string modeWords(const monmode::Mode& m) {
    char buf[160];
    snprintf(buf, sizeof(buf), trDyn("%s at %s"), monmode::sizeText(m).c_str(), rateWords(m).c_str());
    return buf;
}

// An Output Resolution entry's label ("1080p 120Hz", "1920 x 1080"), else "1920 x 1080 at 50 Hz" for
// a mode that is no entry's (one Auto picked, or one kept from an earlier build). The rows, the
// list and Keep This Resolution? all name a mode this way.
std::string modeLabel(const monmode::Mode& m) {
    const std::string label = monmode::entryLabel(m);
    return label.empty() ? modeWords(m) : label;
}

// "Auto (1920 x 1080)"
std::string autoWords(const std::string& what) {
    char buf[160];
    snprintf(buf, sizeof(buf), trDyn("Auto (%s)"), what.c_str());
    return buf;
}

// "2560 x 1440 (native)": the entry at the monitor's own resolution (monmode::nativeIndex).
std::string nativeWords(const std::string& what) {
    char buf[160];
    snprintf(buf, sizeof(buf), trDyn("%s (native)"), what.c_str());
    return buf;
}

}  // namespace

// A game runs: its monitor's mode is not changed under it.
bool NanoMenu::monitorModeLocked() const {
    return gameOnMonitor();
}

std::string NanoMenu::monitorModeSig() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kMonitorModeProp, v, "");
    return std::string(v) + (monitorModeLocked() ? "|game" : "");
}

// What an earlier dialog can leave behind when the overlay or a menu reset closed it without an answer, cleared
// before one of this file's dialogs opens: a shader parameter's slider or a Dual-Screen App prompt left open
// would take this dialog's answer, and an information page would be drawn in its place.
void NanoMenu::screenDialogClear() {
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgBinding = nullptr; mShaderParamEdit = -1;
    mPs3DlgIllust = 0; mPs3DlgNotice.clear(); mPs3DlgBody.clear();
    mPs3DlgRomInfo = false; mPs3DlgAppInfo = false; mPs3DlgGameInfo = false; mPs3DlgHelp = false;
    mPs3DlgDualScreen = false; mPs3DlgDualScreenPkg.clear();
}

void NanoMenu::monitorModeRows(Ps3Level& out, int qa, bool forget) {
    const bool locked = monitorModeLocked();
    auto row = [&](const char* label, const char* desc, int b, const std::string& value) {
        Ps3Item it;
        it.label = trDyn(label);
        it.desc = trDyn(desc);
        it.value = value;
        it.kind = PS3_QUICK; it.a = qa; it.b = b;
        it.iconTex = iconTexForIcon(kIcon); it.nmapTex = nmapForIcon(kIcon);
        it.iconR = it.iconG = it.iconB = locked ? 0.45f : 1.0f;   // dimmed over a game
        out.items.push_back(it);
    };
    if (forget) {
        row("Forget Monitor Resolutions",
            "Every monitor goes back to Auto. If a monitor shows no picture at the resolution it was given, "
            "unplug it, choose this, then plug it in again.",
            kRowForget, std::string());
        return;
    }
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kMonitorModeProp, v, "");
    monmode::Mode held;
    std::string why;
    if (!monmode::parseProp(v, &held, &why)) return;   // no monitor
    const bool autoMode = why == "auto";
    row("Output Resolution",
        "Auto uses the monitor's own resolution at 60 Hz, or 1920 x 1080 on a 4K screen. A new mode shows for "
        "15 s; choose Keep to keep it.",
        kRowResolution, autoMode ? autoWords(modeLabel(held)) : modeLabel(held));
}

void NanoMenu::monitorModeOpen(int row) {
    if (monitorModeLocked()) {
        showXmbMessage(trDyn("Close the game to change the resolution"));
        return;
    }
    // While the main screen changes or is on trial, nothing else changes the screens: a dialog opened now
    // would also stand in Keep This Main Screen?'s place, and the trial would be given back unasked.
    if (mainScreenChanging()) {
        showXmbMessage(trDyn("Wait a moment, then try again"));
        return;
    }
    // With the built-in screen as the main screen the monitor may show nothing at all, so a new
    // resolution could not be judged there.
    if (row == kRowResolution && mainScreenNow() == "panel") {
        showXmbMessage(trDyn("Make the monitor the main screen first"));
        return;
    }
    if (mMonModeCall != MMC_NONE || mMonTrialOpen) return;   // one change at a time
    if (row == kRowForget) {
        monitorModeCall(MMC_FORGET, "forget");
    } else if (row == kRowResolution) {
        monitorModeCall(MMC_LIST, "list");
    }
}

bool NanoMenu::monitorModeCall(int call, const std::string& args) {
    if (mMonModeCall != MMC_NONE) return false;
    mMonModeCall = call;
    // A new output mode retrains the monitor's DisplayPort link (about 1.5 s with no frames, test
    // 47): nano-rescue is told the display is changing, as for a dock, so a frame waiting on it isn't
    // taken for a GPU lock-up. The list and Keep change nothing.
    if (call != MMC_LIST && call != MMC_KEEP) displaySettle(15000);
    {
        std::lock_guard<std::mutex> lk(mMonModeMutex);
        mMonModeDone = false;
        mMonModeOut.clear();
    }
    ALOGI("monitor mode: %s", args.c_str());
    std::thread([this, call, args] {
        nanoThreadNormalPriority();
        std::string out;
        const bool ok = nanoseam::monitormodes::displayCommand("gammaos-monitor-mode", args, &out);
        const long doneMs = (long)android::uptimeMillis();
        // No answer to a try, or none Nano can read: the mode may be running with nobody asked to keep it. It
        // is taken back here, where the overlay need not be up, before Nano says it could not switch.
        monmode::Trial trial;
        if (call == MMC_TRY && !(ok ? monmode::parseTrial(out, &trial) : nanoscreen::displayCallAnswered(ok, out))) {
            ALOGW("monitor mode: no usable answer to %s, reverting", args.c_str());
            std::string back;
            nanoseam::monitormodes::displayCommand("gammaos-monitor-mode", "revert", &back);
        }
        {
            std::lock_guard<std::mutex> lk(mMonModeMutex);
            mMonModeOut = out;
            mMonModeOk = ok;
            mMonModeDoneMs = doneMs;
            mMonModeDone = true;
        }
        FrameFlag::wake();   // monitorModeTick takes it on the next frame
    }).detach();
    return true;
}

void NanoMenu::monitorModeTick() {
    if (mMonModeCall != MMC_NONE) {
        bool done = false, ok = false;
        long doneMs = 0;
        std::string out;
        {
            std::lock_guard<std::mutex> lk(mMonModeMutex);
            if (mMonModeDone) {
                done = true;
                ok = mMonModeOk;
                doneMs = mMonModeDoneMs;
                out.swap(mMonModeOut);
                mMonModeDone = false;
            }
        }
        if (done) {
            const int call = mMonModeCall;
            mMonModeCall = MMC_NONE;
            monitorModeResult(call, ok, out, doneMs);
        }
    }
    if (mMonModeRevertDue && mMonModeCall == MMC_NONE) {
        mMonModeRevertDue = false;
        monitorModeCall(MMC_REVERT, "revert");
    }
    if (!mMonTrialOpen) return;
    if (!mPs3DlgActive || mPs3DlgThemeKey != kKeyTrial) {   // another dialog took its place: not kept
        mMonTrialOpen = false;
        monitorModeRevert();
        return;
    }
    const long now = (long)android::uptimeMillis();
    if (now - mMonTrialShownMs < kGuardMs) mPs3DlgSel = kRevert;
    if (now >= mMonTrialEndMs) {
        closePs3Dialog(false);   // not kept in time: Revert
        return;
    }
    monitorModeBody(now);
}

void NanoMenu::monitorModeResult(int call, bool ok, const std::string& out, long doneMs) {
    mExtDisplaySig.clear();   // the rows show what the monitor runs at now
    mDisplayDirty = true;
    if (!ok) ALOGW("monitor mode: call %d failed: %s", call, out.c_str());
    switch (call) {
        case MMC_LIST: {
            monmode::List list;
            if (!ok || !monmode::parseList(out, &list)) {
                showXmbMessage(trDyn("No monitor is connected"));
                return;
            }
            // Only over the list it was opened from, with nothing else up.
            if (mPs3DlgActive || mPs3Stack.empty() || mPs3Stack.back().screenKind != EXT_DISPLAY) return;
            if (mainScreenChanging()) return;   // picked meanwhile: its prompt needs the place
            monitorModeChooser(list);
            return;
        }
        case MMC_TRY: {
            monmode::Trial trial;
            if (ok && monmode::parseTrial(out, &trial)) {
                // Counted from when system_server answered, as Keep This Main Screen? is: the result waits
                // while the overlay is closed, and the trial may be over by the time this runs.
                const long end = nanoscreen::swapPromptEndMs(trial.seconds, doneMs, kTrialSecs);
                // Something else is up, or too little time is left to answer: the trial is not kept.
                if (mPs3DlgActive || end - (long)android::uptimeMillis() <= kGuardMs) {
                    monitorModeRevert();
                    return;
                }
                monitorModeAsk(trial, end);
                return;
            }
            char buf[256];
            snprintf(buf, sizeof(buf), trDyn("The monitor could not switch to %s"), modeLabel(mMonModeTried).c_str());
            showXmbMessage(buf, std::string(), 300);
            return;
        }
        case MMC_KEEP:
            if (!ok) showXmbMessage(trDyn("The resolution could not be changed"), std::string(), 300);
            else if (out.find("until unplugged") != std::string::npos)   // a monitor without product info
                photoShowBanner(trDyn("Kept until the monitor is unplugged"));
            else photoShowBanner(trDyn("Setting changed"));
            return;
        case MMC_AUTO:
            if (ok) photoShowBanner(trDyn("Setting changed"));
            else showXmbMessage(trDyn("The resolution could not be changed"), std::string(), 300);
            return;
        case MMC_FORGET:
            if (ok) photoShowBanner(trDyn("Monitor resolutions forgotten"));
            else showXmbMessage(trDyn("The resolution could not be changed"), std::string(), 300);
            return;
        default:   // MMC_REVERT: system_server reverts at the end of the trial anyway
            return;
    }
}

// Output Resolution (theme key 68): Auto, then each entry the monitor offers, highest first (4K60
// (4:2:0), 4K30, 2560 x 1440, 1080p 120Hz, 1920 x 1080, 1280 x 720; monmode::entryChoices). A kept
// mode that is no entry's (1080p at 50 Hz, kept with an earlier build's Refresh Rate) is a choice of
// its own in its place, so X on the mode the monitor runs at changes nothing. So is the monitor's own
// mode while Auto skips it after a crash (monmode::skippedNative). Auto's row names what
// Auto runs the monitor at, and the entry at the monitor's own resolution (from its EDID, as
// system_server's list reports it) says "(native)". A mode is listed once: the entry Auto runs at is
// left out, as Auto's row names it (monmode::withoutAuto; on a 1440p monitor "Auto (2560 x 1440)",
// no "2560 x 1440 (native)" below it). The cursor starts on
// what the monitor runs at (on Auto when that is Auto, or a kept mode that is Auto's); moving it
// changes nothing (a switch blanks the monitor for a second or more).
void NanoMenu::monitorModeChooser(const monmode::List& list) {
    const std::vector<monmode::Mode> modes = monmode::offered(list.modes, externalDisplayMode() == "dual");
    const monmode::Mode cur = list.held.valid() ? list.held : list.active;
    const std::vector<monmode::Mode> all = monmode::entryChoices(modes, list.why != "auto" ? cur : monmode::Mode(),
                                                                 monmode::skippedNative(modes, list));
    int native = -1;
    mMonModeChoices = monmode::withoutAuto(all, list.autoMode,
                                           monmode::nativeIndex(all, list.nativeWidth, list.nativeHeight), &native);
    screenDialogClear();
    mPs3DlgKind = 1; mPs3DlgType = 0; mPs3DlgThemeKey = kKeyResolution;
    mPs3DlgTitle = "Output Resolution";
    if (list.autoMode.valid())
        mPs3DlgOptions.push_back(autoWords(modeLabel(list.autoMode)));
    else
        mPs3DlgOptions.push_back("Auto");
    mPs3DlgSwatch.push_back(-1);
    for (size_t i = 0; i < mMonModeChoices.size(); i++) {
        const std::string label = modeLabel(mMonModeChoices[i]);
        mPs3DlgOptions.push_back((int)i == native ? nativeWords(label) : label);
        mPs3DlgSwatch.push_back(-1);
    }
    int sel = 0;
    if (list.why != "auto") {
        const int i = monmode::indexOf(mMonModeChoices, cur, false);
        if (i >= 0) sel = i + 1;
    }
    mPs3DlgSel = sel; mPs3DlgOrigSel = sel;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(kIcon);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgClosing = false; mPs3DlgBlurValid = false;
    mDisplayDirty = true;
}

void NanoMenu::monitorModeChosen(int themeKey, int sel) {
    (void)themeKey;   // Output Resolution's (68): the choices hold the modes it offered
    if (sel < 0 || sel > (int)mMonModeChoices.size()) return;
    if (monitorModeLocked()) {
        showXmbMessage(trDyn("Close the game to change the resolution"));
        return;
    }
    // As it is now, not as it was when the list opened: another monitor may have been plugged in since.
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kMonitorModeProp, v, "");
    monmode::Mode held;
    std::string why;
    if (!monmode::parseProp(v, &held, &why)) {
        showXmbMessage(trDyn("No monitor is connected"));
        return;
    }
    if (mainScreenNow() == "panel") {   // as in monitorModeOpen
        showXmbMessage(trDyn("Make the monitor the main screen first"));
        return;
    }
    if (sel == 0) {   // Auto: what system_server picks, so no trial
        // A kept mode that is Auto's is listed only as Auto: this drops it from the store, and the
        // monitor stays at that mode.
        if (why != "auto") monitorModeCall(MMC_AUTO, "auto");
        return;
    }
    const monmode::Mode m = mMonModeChoices[sel - 1];
    if (monmode::sameMode(m, held)) return;   // what the monitor runs at already
    mMonModeTried = m;
    // parseMode let only digits and a dot into the rate.
    char args[64];
    snprintf(args, sizeof(args), "try %d %d %s", m.width, m.height, m.rate.c_str());
    monitorModeCall(MMC_TRY, args);
}

// Keep This Resolution? (theme key 70), once the mode is active, until endMs: before system_server's
// own revert (monitorModeResult), so Keep never comes too late.
void NanoMenu::monitorModeAsk(const monmode::Trial& trial, long endMs) {
    const long now = (long)android::uptimeMillis();
    screenDialogClear();
    mPs3DlgKind = 0; mPs3DlgType = 1; mPs3DlgThemeKey = kKeyTrial;
    mPs3DlgTitle = "Keep This Resolution?";
    mPs3DlgOptions.push_back("Keep");   mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Revert"); mPs3DlgSwatch.push_back(-1);
    mPs3DlgSel = kRevert; mPs3DlgOrigSel = kRevert;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(kIcon);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgClosing = false; mPs3DlgBlurValid = false;
    mMonTrialOpen = true;
    mMonTrialShownMs = now;
    mMonTrialEndMs = endMs;
    mMonTrialNow = modeLabel(trial.mode);
    mMonTrialBack = modeLabel(trial.revert);
    monitorModeBody(now);
    ALOGI("monitor mode: trial of %s, back to %s unless kept", trial.mode.text().c_str(), trial.revert.text().c_str());
}

void NanoMenu::monitorModeBody(long nowMs) {
    const long left = mMonTrialEndMs - nowMs;
    const int secs = left <= 0 ? 0 : (int)((left + 999) / 1000);
    char buf[512];
    snprintf(buf, sizeof(buf), trDyn("The monitor now shows %s. It goes back to %s in %d s."), mMonTrialNow.c_str(),
             mMonTrialBack.c_str(), secs);
    if (mPs3DlgBody != buf) {
        mPs3DlgBody = buf;
        mDisplayDirty = true;
    }
}

void NanoMenu::monitorModeAnswer(bool keep) {
    if (!mMonTrialOpen) return;
    mMonTrialOpen = false;
    if (keep && (long)android::uptimeMillis() < mMonTrialEndMs && monitorModeCall(MMC_KEEP, "keep")) return;
    monitorModeRevert();
}

void NanoMenu::monitorModeRevert() {
    if (!monitorModeCall(MMC_REVERT, "revert")) mMonModeRevertDue = true;   // sent once the running call ends
}

// While Keep This Resolution? is new, an answer is ignored and the cursor goes back to Revert: true
// then, for the caller to drop the input. Keep This Main Screen? too (mainScreenDlgGuard).
bool NanoMenu::monitorModeDlgGuard() {
    if (mainScreenDlgGuard()) return true;
    if (!mMonTrialOpen || !mPs3DlgActive || mPs3DlgThemeKey != kKeyTrial) return false;
    if ((long)android::uptimeMillis() - mMonTrialShownMs >= kGuardMs) return false;
    mPs3DlgSel = kRevert;
    return true;
}

// ---- Main Screen (Dual Screen with a monitor) ----

std::string NanoMenu::mainScreenNow() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kMainNowProp, v, "");
    return v;
}

bool NanoMenu::mainScreenRowsShown() {
    return nanoscreen::dualScreenRowsShown(externalDisplayMode(),
                                           property_get_int32("sys.gammaos.display.second", -1));
}

std::string NanoMenu::mainScreenSig() {
    return std::to_string(property_get_int32("sys.gammaos.display.second", -1)) + "|" + mainScreenNow();
}

// Main Screen (what is display 0 now), after the three modes.
void NanoMenu::mainScreenRows(Ps3Level& out, int qa) {
    Ps3Item it;
    it.label = trDyn("Main Screen");
    it.desc = trDyn("The screen for games, the home and the controller in Dual Screen. The built-in screen "
                    "shows for 15 s; choose Keep to keep it.");
    it.value = trDyn(mainScreenNow() == "panel" ? "Built-in Screen" : "Monitor");
    it.kind = PS3_QUICK; it.a = qa;
    it.iconTex = iconTexForIcon(kIcon); it.nmapTex = nmapForIcon(kIcon); it.iconR = it.iconG = it.iconB = 1.0f;
    out.items.push_back(it);
}

// Main Screen (theme key 71): Monitor or Built-in Screen, the cursor on the one that is main now.
void NanoMenu::mainScreenOpen() {
    if (mainScreenChanging()) return;   // one change at a time
    if (monitorModeChanging()) {   // the monitor's resolution, whose prompt needs the place this chooser takes
        showXmbMessage(trDyn("Wait a moment, then try again"));
        return;
    }
    screenDialogClear();
    mPs3DlgKind = 1; mPs3DlgType = 0; mPs3DlgThemeKey = kKeyMain;
    mPs3DlgTitle = "Main Screen";
    mPs3DlgOptions.push_back("Monitor");         mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Built-in Screen"); mPs3DlgSwatch.push_back(-1);
    const int sel = mainScreenNow() == "panel" ? 1 : 0;
    mPs3DlgSel = sel; mPs3DlgOrigSel = sel;
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(kIcon);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgClosing = false; mPs3DlgBlurValid = false;
    mDisplayDirty = true;
}

// A pick: nothing for the screen that is main already. The app with focus on the main screen is held
// still through the swap; a game Nano started is also named, for system_server to refuse one the new
// screen would restart: an emulator's, or an app Android Games lists. A ROM game Nano
// can't name is refused here.
void NanoMenu::mainScreenChosen(int sel) {
    if (sel < 0 || sel > 1 || !mainScreenRowsShown()) return;
    const bool panel = sel == 1;
    if (panel == (mainScreenNow() == "panel")) return;
    const bool romGame = gameOnMonitor();
    const bool named = nanolaunch::isValidPackageName(mOverlayPausedPkg);
    if (romGame && !named) {
        showXmbMessage(trDyn("Close the game to change the main screen"));
        return;
    }
    // An Android game: an app Nano started that Android Games lists, shown or hidden.
    const bool appGame = !romGame && named && mOverlayMode &&
                         property_get_bool("sys.gammaos.nano.app_launched", false) &&
                         !androidGameFile(mOverlayPausedPkg, nullptr).empty();
    const std::string game = romGame || appGame ? mOverlayPausedPkg : std::string();
    // A running game does not see its display change: the app with focus on the main screen is
    // suspended first and stays so until the screens have settled (dualcrash52;
    // nanoscreen::swapHoldAfterAnswer). That is any app, also an emulator opened from Applications
    // running a game picked in its own list, which Nano cannot name to system_server; swapFreezeGame
    // does nothing at the home, with no focus, or over the wallpaper.
    // The settle wait is read here, once for this swap (not per frame): the holds set where the answer arrives
    // and after it all take this value (persist.gammaos.nano.swap_settle_ms, clamped, 3000 when unset).
    {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(nanoscreen::kSwapSettleProp, v, "");
        mSwapSettleMs.store(nanoscreen::swapSettleMs(v));
        mSwapAskedMs.store((long)android::uptimeMillis());
        mSwapTryDoneMs.store(0);   // a previous swap's answer and size change must not show in this swap's timing
        mDisplaySizeChangedMs.store(0);
        ALOGI("main screen: settle wait %ld ms for this swap (%s=\"%s\")", mSwapSettleMs.load(), nanoscreen::kSwapSettleProp,
              v);
    }
    swapFreezeGame();
    if (!mainScreenCall(MSC_TRY, nanoscreen::mainTryArgs(panel, game))) swapRefused();
}

bool NanoMenu::mainScreenCall(int call, const std::string& args) {
    if (mMainCall != MSC_NONE) return false;
    mMainCall = call;
    // The screens blank while their modes are applied: no GPU lock-up for nano-rescue, as in monitorModeCall.
    if (call != MSC_KEEP) displaySettle(15000);
    {
        std::lock_guard<std::mutex> lk(mMainMutex);
        mMainDone = false;
        mMainOut.clear();
    }
    ALOGI("main screen: %s", args.c_str());
    std::thread([this, call, args] {
        nanoThreadNormalPriority();
        // A swap and a revert change the screens under the game: they wait until the suspend that was just
        // asked for (swapFreezeGame, swapRefreeze) has been carried out, its retries too when the game was too
        // busy to be frozen at once, so the game is frozen before its display changes.
        if (call == MSC_TRY || call == MSC_REVERT)
            nanoplat::get().pause->waitSent(nanoscreen::kSwapFreezeWaitMs);
        std::string out;
        const bool ok = nanoseam::monitormodes::displayCommand("gammaos-main", args, &out);
        // No answer: the screens may have been swapped all the same, or be swapped now, with nobody asked to keep
        // it. The trial is ended here, where the overlay need not be up; the game stays held meanwhile.
        const bool answered = nanoscreen::displayCallAnswered(ok, out);
        if (call == MSC_TRY && !answered) {
            ALOGW("main screen: no answer to %s, reverting", args.c_str());
            std::string back;
            nanoseam::monitormodes::displayCommand("gammaos-main", "revert", &back);
        }
        const long doneMs = (long)android::uptimeMillis();
        // A game held for the swap is let go on the answer's own time: mainScreenTick runs only while the
        // overlay draws, and a Quick Menu closed at once would leave it held to the longest hold. It is
        // held only while the swap settles; it is held still again before the prompt ends (the timer) and
        // when Nano reverts, so it is not held over the countdown (hold52). Stored before the answer is
        // published (mMainDone): the render thread takes the answer as soon as it is, and a revert it makes
        // (no room for the prompt) must find the holds in place, not have them written over after it.
        if (call == MSC_TRY && mSwapHoldUntilMs.load() > 0) {
            const int secs = ok ? nanoscreen::mainTrialSeconds(out) : -1;
            mSwapTryDoneMs = doneMs;
            const long settleMs = mSwapSettleMs.load();
            ALOGI("main screen: system_server answered the swap %ld ms after it was asked (ok %d), settle wait %ld ms",
                  doneMs - mSwapAskedMs.load(), ok ? 1 : 0, settleMs);
            if (answered)
                mSwapHoldUntilMs.store((int64_t)nanoscreen::swapHoldAtTryResult(ok, secs, doneMs, kTrialSecs, settleMs));
            else   // the screens may still swap back, as after any revert
                mSwapHoldUntilMs.store((int64_t)(doneMs + nanoscreen::kSwapAfterRevertMs));
            mSwapRevertHoldMs.store((int64_t)nanoscreen::swapRevertHoldAtTryResult(ok, secs, doneMs, kTrialSecs));
            swapArmRefreeze(nanoscreen::swapRefreezeAtTryResult(ok, secs, doneMs, kTrialSecs, settleMs));
        }
        {
            std::lock_guard<std::mutex> lk(mMainMutex);
            mMainOut = out;
            mMainOk = ok;
            mMainDoneMs = doneMs;
            mMainDone = true;
        }
        // Kept: nothing swaps back, so the game is not held again; a game held again meanwhile (the timer
        // fired before this answer) runs once the swap has settled. Done here, where the answer arrives, so
        // a Quick Menu closed after the Keep does not leave the timer armed.
        if (call == MSC_KEEP && ok) {
            swapDisarmRefreeze();
            if (swapHoldInForce())
                mSwapHoldUntilMs.store((int64_t)nanoscreen::swapHoldAfterAnswer((long)android::uptimeMillis(), true,
                                                                                mSwapTryDoneMs, mSwapSettleMs.load()));
        }
        FrameFlag::wake();   // mainScreenTick takes it on the next frame
    }).detach();
    return true;
}

void NanoMenu::mainScreenTick() {
    // The hold on a game ended with the Quick Menu still up (the overlay lowering resumes it through
    // swapResumeLater instead): it runs again if that menu leaves it running; a menu that pauses a game
    // keeps the pause (dualcrash52). The hold ends at the swap's settling, so also while the Keep This Main
    // Screen? prompt is open: the game runs through the countdown (hold52).
    // Not while a touch-only menu waits for the second screen over the swap (review52b): the game would run
    // blind under a menu that is nowhere, and be paused again if the wait ends touch-only. The end is decided
    // and the flag cleared under the mutex swapRefreeze (the timer's thread) moves the hold under.
    bool holdEnded = false;
    if (mSwapFroze && mMainCall == MSC_NONE && !touchOnlySecondPending()) {
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        if (mSwapFroze && (long)android::uptimeMillis() >= (long)mSwapHoldUntilMs.load()) {
            mSwapFroze = false;
            holdEnded = true;
        }
    }
    if (holdEnded) {
        // The settle-limit test's timing (TODO.md check 17) here too: the prompt answered in place keeps the
        // overlay up, so the hold ends here, not in the waiting resume.
        if (mOverlayShown && nanoscreen::resumeWhenHoldEnds(true, mDualTouchOnly)) {
            swapLogSettleTiming(mRaiseFocus.pkg, true);   // "main screen: %s runs again, N ms after the answer"
            overlayPauseApp(false);
        } else if (mOverlayShown) {
            swapLogSettleTiming(mRaiseFocus.pkg, false);   // the pausing menu keeps it paused
        }
    }
    if (mMainCall != MSC_NONE) {
        bool done = false, ok = false;
        long doneMs = 0;
        std::string out;
        {
            std::lock_guard<std::mutex> lk(mMainMutex);
            if (mMainDone) {
                done = true;
                ok = mMainOk;
                doneMs = mMainDoneMs;
                out.swap(mMainOut);
                mMainDone = false;
            }
        }
        if (done) {
            const int call = mMainCall;
            mMainCall = MSC_NONE;
            mainScreenResult(call, ok, out, doneMs);
        }
    }
    if (mMainRevertDue && mMainCall == MSC_NONE) {
        mMainRevertDue = false;
        mainScreenCall(MSC_REVERT, "revert");
    }
    const long now = (long)android::uptimeMillis();
    // A trial left open while the overlay was down (this tick runs only while it draws): system_server's
    // own trial has ended long since, so it is closed, not answered, and not taken for one that "ended
    // elsewhere" (the game is not held for a swap back that already happened).
    if (mMainTrialOpen && nanoscreen::mainTrialOver(now, mMainTrialEndMs)) {
        ALOGI("main screen: the trial ended while the overlay was down, closed");
        mMainTrialOpen = false;
        swapDisarmRefreeze();
        if (mPs3DlgActive && mPs3DlgThemeKey == kKeyMainTrial) closePs3Dialog(false);
        return;
    }
    if (now - mMainCheckMs >= 500 && !mLaunchPending) {   // a message would cancel a waiting launch
        mMainCheckMs = now;
        const std::string main = mainScreenNow();
        // The home says why the monitor shows nothing when it comes in as the second screen (the
        // built-in screen kept as main, at a plug-in or a boot), not for the trial Nano runs.
        if (!mOverlayMode && main == "panel" && mMainNowSeen != "panel" && mMainCall == MSC_NONE &&
            !mMainTrialOpen)
            showXmbMessage(trDyn("The built-in screen is the main screen"));
        mMainNowSeen = main;
        // The trial ended elsewhere (unplugged, out of Dual Screen): nothing left to keep. The screens
        // are changing: the game is held while they do, as for a revert.
        if (mMainTrialOpen && main != "panel") {
            mMainTrialOpen = false;
            swapDisarmRefreeze();
            swapRefreeze(nanoscreen::swapHoldAfterAnswer(now, false, mSwapTryDoneMs, mSwapSettleMs.load()), "the trial ended elsewhere");
            if (mPs3DlgActive && mPs3DlgThemeKey == kKeyMainTrial) closePs3Dialog(false);
            return;
        }
    }
    if (!mMainTrialOpen) return;
    if (!mPs3DlgActive || mPs3DlgThemeKey != kKeyMainTrial) {
        // Gone with no answer (the overlay or a menu reset closed it): asked again, so the trial stays
        // up for its whole countdown. Another dialog in its place: not kept. Not while the Quick Menu (or
        // a menu from it) is open: the dialog would cover it, so it waits until that menu closes.
        if (nanoscreen::mainTrialDeferAsk(mPs3DlgActive, quickMenuOpen() || !mPs3Stack.empty(),
                                          mMainTrialEndMs - now))
            return;
        if (nanoscreen::mainTrialAskAgain(mPs3DlgActive, mMainTrialReasks, mMainTrialEndMs - now, kGuardMs)) {
            mMainTrialReasks++;
            ALOGI("main screen: the dialog went without an answer, asked again (%d)", mMainTrialReasks);
            mainScreenAsk(mMainTrialEndMs);
            return;
        }
        ALOGI("main screen: answer revert via dialog-gone (dialog active %d, key %d, %ld ms left)",
              mPs3DlgActive ? 1 : 0, mPs3DlgThemeKey, mMainTrialEndMs - now);
        mMainTrialOpen = false;
        mainScreenRevert();
        return;
    }
    if (now - mMainTrialShownMs < kGuardMs) mPs3DlgSel = nanoscreen::mainTrialDefaultSel();
    if (now >= mMainTrialEndMs) {
        mMainAnswerWhy = "timeout";
        closePs3Dialog(false);   // not kept in time: Revert
        mMainAnswerWhy = nullptr;
        return;
    }
    mainScreenBody(now);
}

void NanoMenu::mainScreenResult(int call, bool ok, const std::string& out, long doneMs) {
    mExtDisplaySig.clear();   // the rows show what is main now
    mDisplayDirty = true;
    if (!ok) ALOGW("main screen: call %d failed: %s", call, out.c_str());
    // The screens changed then: a touch-only menu waits for the second screen until they settle (review52b,
    // nanoscreen::screensSwapping in overlayTouchOnlyReconcile).
    if (ok && call != MSC_KEEP) {
        mScreensSwapDoneMs = doneMs;
        mScreensSwapWasRevert = call == MSC_REVERT;   // its swap back may be put off (nanoscreen::swapScreensChangeMs)
    }
    const bool answered = nanoscreen::displayCallAnswered(ok, out);
    if (call == MSC_TRY && !answered) {   // mainScreenCall reverted it
        mScreensSwapDoneMs = doneMs;
        mScreensSwapWasRevert = true;
    }
    switch (call) {
        case MSC_TRY: {
            const int secs = ok ? nanoscreen::mainTrialSeconds(out) : -1;
            if (ok) mSwapTryDoneMs = doneMs;   // the swap was made when system_server answered
            if (secs > 0) {
                // Counted from when system_server answered, not from now: the result of a call
                // made from the Quick Menu waits while the overlay is closed.
                const long end = nanoscreen::swapPromptEndMs(secs, doneMs, kTrialSecs);
                // Something else is up, or too little time is left to answer: the trial is not kept.
                if (mPs3DlgActive || end - (long)android::uptimeMillis() <= kGuardMs) {
                    ALOGI("main screen: answer revert via no-room (dialog active %d, %ld ms left)",
                          mPs3DlgActive ? 1 : 0, end - (long)android::uptimeMillis());
                    mainScreenRevert();
                    return;
                }
                mMainTrialReasks = 0;
                mainScreenAsk(end);
                return;
            }
            if (ok) {
                // The monitor is main again (or was, no trial): the game waits for the screens to settle.
                if (mSwapFroze) mSwapHoldUntilMs.store((int64_t)(doneMs + mSwapSettleMs.load()));
                photoShowBanner(trDyn("Setting changed"));
            } else {
                // With no answer the game waits out the hold mainScreenCall set: the screens may be changing.
                if (answered) swapRefused();   // refused: nothing changed, the game runs again
                showXmbMessage(trDyn(nanoscreen::mainRefusalMessage(out)), std::string(), 300);
            }
            return;
        }
        case MSC_KEEP:
            if (ok) photoShowBanner(trDyn("Setting changed"));
            else {
                // Not kept: system_server's trial ends and swaps back, so the game is held again before
                // that. The timer was taken back at the press (mainScreenAnswer), so it is now, until the
                // swap back has settled (the hold runs to the end of the trial, mSwapRevertHoldMs).
                if (mSwapRefreezeAtMs.load() == 0) {
                    const long now = (long)android::uptimeMillis();
                    swapRefreeze(std::max((long)mSwapRevertHoldMs.load(),
                                          nanoscreen::swapHoldAfterAnswer(now, false, mSwapTryDoneMs, mSwapSettleMs.load())),
                                 "the Keep failed");
                }
                showXmbMessage(trDyn("The main screen could not be changed"), std::string(), 300);
            }
            return;
        default:   // MSC_REVERT: system_server reverts at the end of the trial anyway
            return;
    }
}

// Keep This Main Screen? (theme key 72), on the built-in screen, which is the main screen now.
// system_server gives the trial's seconds left after the swap, rounded down, and the prompt ends a
// second before that, counted from its answer (mainScreenResult), so Keep never comes too late.
void NanoMenu::mainScreenAsk(long endMs) {
    const long now = (long)android::uptimeMillis();
    screenDialogClear();
    mPs3DlgKind = 0; mPs3DlgType = 1; mPs3DlgThemeKey = kKeyMainTrial;
    mPs3DlgTitle = "Keep This Main Screen?";
    mPs3DlgOptions.push_back("Keep");   mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Revert"); mPs3DlgSwatch.push_back(-1);
    // On Keep, not Revert: the next ordinary press of A or tap must not undo the swap (see
    // nanoscreen::mainTrialDefaultSel). B and the countdown still revert.
    mPs3DlgSel = nanoscreen::mainTrialDefaultSel(); mPs3DlgOrigSel = nanoscreen::mainTrialDefaultSel();
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(kIcon);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgClosing = false; mPs3DlgBlurValid = false;
    mMainTrialOpen = true;
    mMainTrialShownMs = now;
    mMainTrialEndMs = endMs;
    // The game is not held for the countdown: it runs once the swap has settled (the hold set where the
    // swap was answered), is held still again just before the countdown's end, and before a revert Nano
    // sends sooner (mainScreenRevert) (hold52, owner decision 2026-12-14). Over the main screen the Quick
    // Menu pauses it anyway.
    mainScreenBody(now);
    ALOGI("main screen: trial of the built-in screen, back to the monitor unless kept");
}

void NanoMenu::mainScreenBody(long nowMs) {
    const long left = mMainTrialEndMs - nowMs;
    const int secs = left <= 0 ? 0 : (int)((left + 999) / 1000);
    char buf[512];
    snprintf(buf, sizeof(buf), trDyn("The built-in screen is now the main screen. The monitor is main again in %d s."),
             secs);
    if (mPs3DlgBody != buf) {
        mPs3DlgBody = buf;
        mDisplayDirty = true;
    }
}

void NanoMenu::mainScreenAnswer(bool keep) {
    if (!mMainTrialOpen) return;
    mMainTrialOpen = false;
    // Who answered, for the next device run: how long after the dialog opened, and whether a finger
    // was on the screen (a tap) or not (a pad press, Back).
    const long nowMs = (long)android::uptimeMillis();
    ALOGI("main screen: answer %s via %s (sel %d, %ld ms after it opened, %ld ms left, last touch %ld ms ago)",
          keep ? "keep" : "revert", mMainAnswerWhy ? mMainAnswerWhy : "pad-touch-or-back", mPs3DlgSel,
          nowMs - mMainTrialShownMs, mMainTrialEndMs - nowMs, nowMs - (long)mTouchLastEvMs);
    if (keep && nowMs < mMainTrialEndMs) {
        // Kept: nothing more changes, the game waits only for the swap's own settling. The refreeze timer is
        // taken back at the press, not when the call returns (up to 3.5 s later): a timer that fires in
        // between would hold the running game for a swap that is not going to happen.
        swapDisarmRefreeze();
        if (swapHoldInForce())
            mSwapHoldUntilMs.store((int64_t)nanoscreen::swapHoldAfterAnswer(nowMs, true, mSwapTryDoneMs, mSwapSettleMs.load()));
        if (mainScreenCall(MSC_KEEP, "keep")) return;
    }
    mainScreenRevert();
}

void NanoMenu::mainScreenRevert() {
    // The game is held still again before the screens swap back under it (it has been running since the
    // swap settled), and the swap back may be put off by system_server's gap and then applied by its mode
    // watch, and the screens blank meanwhile: it stays held through all of it, kSwapAfterRevertMs from now.
    // A game held already (its first hold, or a resume waiting since the Quick Menu closed) only has the
    // hold moved, as for Keep. The call itself waits for the suspend to be carried out (mainScreenCall).
    swapDisarmRefreeze();
    swapRefreeze(nanoscreen::swapHoldAfterAnswer((long)android::uptimeMillis(), false, mSwapTryDoneMs, mSwapSettleMs.load()),
                 "the screens are about to change back");
    if (!mainScreenCall(MSC_REVERT, "revert")) mMainRevertDue = true;   // sent once the running call ends
}

bool NanoMenu::mainScreenDlgGuard() {
    if (!mMainTrialOpen || !mPs3DlgActive || mPs3DlgThemeKey != kKeyMainTrial) return false;
    if ((long)android::uptimeMillis() - mMainTrialShownMs >= kGuardMs) return false;
    mPs3DlgSel = nanoscreen::mainTrialDefaultSel();   // an early press is dropped, the cursor stays on Keep
    return true;
}

}  // namespace android
