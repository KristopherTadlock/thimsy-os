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

// Nano mode's pop-ups (nano_systemui_plan.md 5.2): Android's debugging confirmations, which SystemUI
// shows in Android mode, are shown by Nano here. system_server (ThimsyPromptService) publishes a
// request; the Nano that owns sys.gammaos.prompt.ready shows it over whatever is in front (its home,
// its menus, or an app, raising the overlay layer for the pop-up alone) and replies which button was
// pressed. system_server carries out an allow. The rules (fresh press, arming, Deny focus) and the
// layout are in NanoPrompt.cpp.

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoMenuAccent.h"    // menuaccent::darkTextOn
#include "NanoMenuShaders.h"   // FONT_CHAR_H
#include "NanoMenuPS3.h"       // ps3::gFontScale
#include "NanoI18n.h"
#include "NanoAbxy.h"
#include "NanoDeviceKeys.h"     // the device's sticks (dpadAxisPoll)
#include "NanoPadTransform.h"   // padxform::kDpadToAnalogKey
#include "NanoTriggerKeys.h"
#include "NanoPlatform.h"      // ExternalPads (waitingPadsPoll)

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/system_properties.h>   // prop_info, __system_property_find
#include <unistd.h>
// Exported by libc but declared only in the internal <sys/_system_properties.h>, as in
// NanoMenuInput.cpp: the request is read only when its serial changes.
extern "C" uint32_t __system_property_serial(const prop_info* __pi);

#include <android-base/properties.h>
#include <cutils/properties.h>
#include <log/log.h>
#include <utils/SystemClock.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "NanoOverlayRaise.h"   // kSummonQuickMenu, for a pop-up that yields to the Quick Menu
#include "NanoOverlayPause.h"   // which raises hold the game (overlaypause::raiseHolds)
#include "platform/seams/OverlayLayer.h"   // whether the overlay has its layer (CU-OVERLAY-SEAM, CU-W40-D3-4)
#include "platform/seams/Programs.h"   // launch_failed for a program on the games drive

namespace android {

using nanoprompt::Dialog;
using nanoprompt::Key;
using nanoprompt::Target;

namespace {

// The request file (or the banner's), at most 8 KiB.
bool readRequestFile(std::string* out, const char* path = nanoprompt::kRequestFile) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    out->clear();
    char buf[1024];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        out->append(buf, (size_t)n);
        if (out->size() > 8192) break;
    }
    close(fd);
    return n >= 0 && out->size() <= 8192;
}

// Whether pid is a live gammaos-nano, as system_server checks it (ThimsyPromptService.isNano): a pid
// another process took after a Nano died names no Nano, so this one takes the pop-ups over.
bool pidIsNano(int pid) {
    if (pid <= 0) return false;
    char path[32];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[256];
    const ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    return n > 0 && nanoprompt::nanoCmdline(std::string(buf, (size_t)n));
}

const char* typeName(nanoprompt::Type t) {
    switch (t) {
        case nanoprompt::Type::AdbWifi: return "adb_wifi";
        case nanoprompt::Type::AdbUsb: return "adb_usb";
        case nanoprompt::Type::UsbPermission: return "usb_permission";
        case nanoprompt::Type::BatterySaver: return "battery_saver";
        case nanoprompt::Type::Brightness: return "brightness";
        default: return "none";
    }
}

}  // namespace

void NanoMenu::promptReply(const std::string& v) {
    property_set(nanoprompt::kReplyProp, v.c_str());
}

// The Quick Menu as the user sees it over an app. quickMenuOpen() only reads the menu's place (its
// category or level), which a parked overlay keeps from its last raise (every raise over an app lands
// there), and which a layer raised for a pop-up alone has not set up yet (mOverlayXmbDeferred). At
// the home (the cold-boot home, or the overlay as the home) the Quick Menu is the XMB's first
// column, where the home may simply rest: pop-ups and banners don't wait for it there.
bool NanoMenu::quickMenuShowing() const {
    if (!quickMenuOpen()) return false;
    return mOverlayMode && mOverlayShown && !mOverlayWallpaper && !mPromptStandalone && !mOverlayXmbDeferred;
}

// What a pop-up is never up with: a new one waits, and one that is up is set aside (promptPoll), or
// presses made in the dark, or meant for the other screen, could answer it with an allow.
const char* NanoMenu::promptCoveredReason() {
    if (mBootScreenActive) return "boot screen";
    if (mSetupWizardActive) return "first setup";
    if (mOtaFlowActive) return "system update";
    char ss[PROPERTY_VALUE_MAX] = {};
    property_get("sys.screen.state", ss, "on");
    if (strcmp(ss, "off") == 0) return "screen off";
    return nullptr;
}

// Reasons a new pop-up waits: system_server asks again every second, within its timeout, and Nano
// looks again itself (kBusyAgainMs).
const char* NanoMenu::promptBusyReason() {
    if (const char* covered = promptCoveredReason()) return covered;
    // The CPU Quick Menu is up (nano-rescue, its own top layer and the controller): the overlay leaves
    // the raise to it, so a pop-up would only flip show_overlay under it once a second. One already up
    // stays until nano-rescue takes the layer down, and takes no answer meanwhile (promptKey).
    if (property_get_bool("sys.gammaos.nano.rescue_active", false)) return "CPU Quick Menu";
    if (mOskActive || mOskOverApp) return "keyboard";
    // A touch-only menu over a game (Dual Screen: Applications, the power-hold menu; the Quick Menu waits
    // below): pop-ups wait for it as for the Quick Menu, so the game's own one is not drawn on the second
    // screen without the pad.
    if (mOverlayMode && mOverlayShown && mDualTouchOnly && !mPromptUp) return "touch-only menu";
    if (mOverlayMode) {
        if (mOverlayLaunchPending) return "app launching";
        if (property_get_bool("sys.gammaos.nano.killing", false)) return "app closing";
        // The overlay layer seam's own word (CU-W40-D3-4): Linux's plane-hook layer has no
        // SurfaceControl, and a pop-up over a game raises it like Android's.
        if (!mOverlayShown && !nanoseam::overlaylayer::ready()) return "no layer";
    } else if (mExitRequested || mWaitForRelease || mLaunchFadeStart > 0) {
        return "app launching";
    }
    // The Quick Menu stays above every pop-up: one waits while it is open (promptYield).
    if (quickMenuShowing()) return "Quick Menu";
    // One overlay at a time over a game (single53): a pop-up waits for Applications, another of Nano's
    // categories or the button map too, never drawn on top of one.
    if (const char* up = nanogate::popUpWaitsFor(nanogate::current(overlayGateState()))) return up;
    return nullptr;
}

void NanoMenu::promptBusy(int64_t id, int64_t seq) {
    mPromptBusyId = id;
    mPromptBusyMs = uptimeMillis();
    promptReply(nanoprompt::replyState(id, seq, "busy", 0));
}

// Takes the pop-up down unanswered and says busy: it is shown again, armed anew, once nothing is in
// its way, within its time.
void NanoMenu::promptSetAside(const char* why) {
    if (!mPromptUp) return;
    const Dialog& d = mPromptDlg;
    ALOGI("prompt: %lld waits (%s)", (long long)d.req.id, why);
    promptBusy(d.req.id, d.seq);
    promptClose();
}

// The Quick Menu opened while a pop-up was up (the Anbernic button reaches the menus): the pop-up
// goes, unanswered, and says busy, so system_server shows it again once the Quick Menu closes,
// within its time. On a layer raised for the pop-up alone, the menu keeps the layer up, as a summon
// on a layer already up does (overlayPoll).
void NanoMenu::promptYield(const char* why) {
    if (!mPromptUp) return;
    if (mPromptStandalone) {
        mPromptStandalone = false;
        if (mOverlayXmbDeferred) overlayPrepareXmb(0);
        // The menu holds the game as a raise for it does (GamePause, W34-1/W35-1: nano-144's suspend,
        // by the setting: overlaypause::raiseHolds); in Dual Screen over a game the Quick Menu is
        // touch-only instead. Both in overlayMenuRaised.
        if (!mOverlayWallpaper) overlayMenuRaised(overlaypause::raiseKindForSummon(overlayraise::kSummonQuickMenu));
    }
    promptSetAside(why);
}

void NanoMenu::promptPoll() {
    const int64_t now = uptimeMillis();
    // One Nano shows pop-ups: the one sys.gammaos.prompt.ready names. A Nano takes it over when it
    // is empty, handed off, or its process is gone; the home hands it off when it exits for an app.
    if (mPromptReadyCheckMs == 0 || now - mPromptReadyCheckMs >= 1000) {
        mPromptReadyCheckMs = now;
        char rv[PROPERTY_VALUE_MAX] = {};
        property_get(nanoprompt::kReadyProp, rv, "");
        bool handoff = false;
        const int pid = nanoprompt::readyPid(rv, &handoff);
        const int me = (int)getpid();
        const bool was = mPromptOwner;
        if (pid == me && handoff && !mPromptHandedOff && !mOverlayMode) {
            // The home handed them off while parked behind an app (promptPark) and nobody took them:
            // it is in front again, so it shows them.
            property_set(nanoprompt::kReadyProp, nanoprompt::readyValue(me, "home").c_str());
            mPromptOwner = true;
            ALOGI("prompt: this Nano (%d, home) shows pop-ups again", me);
        } else if (pid == me) {
            mPromptOwner = !handoff;
        } else if (!mPromptHandedOff && (pid == 0 || handoff || !pidIsNano(pid))) {
            property_set(nanoprompt::kReadyProp, nanoprompt::readyValue(me, mOverlayMode ? "overlay" : "home").c_str());
            mPromptOwner = true;
            ALOGI("prompt: this Nano (%d, %s) shows pop-ups", me, mOverlayMode ? "overlay" : "home");
        } else {
            mPromptOwner = false;
        }
        if (mPromptOwner && !was) {
            mPromptReqSerial = 0;              // read the request now
            mBannerSerial = 0xffffffffu;       // but a banner from before this Nano took over is old
        }
    }
    if (!mPromptOwner) {
        if (mPromptUp) promptClose();
        if (mBanner.up || mBanner.hasPending) mBanner = nanoprompt::BannerSlot();
        return;
    }
    // A request that was told busy and not published again since: read it once more.
    if (mPromptBusyMs != 0 && now - mPromptBusyMs >= nanoprompt::kBusyAgainMs) {
        mPromptBusyMs = 0;
        mPromptReqSerial = 0;
    }
    const prop_info* pi = __system_property_find(nanoprompt::kReqProp);
    if (pi) {
        const uint32_t serial = __system_property_serial(pi);
        if (serial != mPromptReqSerial) {
            mPromptReqSerial = serial;
            char v[PROPERTY_VALUE_MAX] = {};
            property_get(nanoprompt::kReqProp, v, "");
            const nanoprompt::ReqValue r = nanoprompt::parseReq(v);
            if (r.kind == nanoprompt::ReqValue::CancelAll) {
                if (mPromptUp) ALOGI("prompt: %lld closed (all cancelled)", (long long)mPromptDlg.req.id);
                promptClose();
            } else if (r.kind == nanoprompt::ReqValue::Cancel) {
                if (mPromptUp && r.id == mPromptDlg.req.id) {
                    ALOGI("prompt: %lld closed by system_server", (long long)r.id);
                    promptClose();
                }
            } else if (r.kind == nanoprompt::ReqValue::Show) {
                promptShow(r.id, r.seq);
            }
        }
    }
    // The Quick Menu stays above every pop-up: opened over one, the pop-up waits until it closes.
    if (mPromptUp && quickMenuShowing()) promptYield("Quick Menu");
    // Nor does one stay up, taking keys, where the player no longer sees it.
    if (mPromptUp) {
        if (const char* covered = promptCoveredReason()) promptSetAside(covered);
    }
    // Nano's own expiry: a pop-up is never left up past its time, whatever happened to system_server.
    if (mPromptUp && mPromptDlg.expired(now)) {
        ALOGI("prompt: %lld expired", (long long)mPromptDlg.req.id);
        mPromptDlg.answer(false, now);
        promptFinish();
    }
    bannerPoll(now);
    waitingPadsPoll(now);
    dpadAxisPoll(now);
}

void NanoMenu::promptShow(int64_t id, int64_t seq) {
    mPromptBusyMs = 0;
    if (mPromptUp && id == mPromptDlg.req.id) {
        mPromptDlg.seq = seq;   // published again: the reply goes to the new seq
        if (mPromptDlg.shownMs > 0)
            promptReply(nanoprompt::replyState(id, seq, "shown", mPromptDlg.shownMs));
        return;
    }
    if (id == mPromptLast.req.id && mPromptLast.answered) {
        // Answered, then published again before system_server read the answer: the same answer.
        const Dialog& d = mPromptLast;
        promptReply(nanoprompt::replyAnswer(id, seq, d.req.nonce, d.shownMs, d.allowed, d.pressMs, d.checked));
        return;
    }
    if (mPromptUp) {
        ALOGI("prompt: %lld replaced by %lld", (long long)mPromptDlg.req.id, (long long)id);
        promptClose();
    }
    if (const char* busy = promptBusyReason()) {
        if (mPromptBusyId != id) ALOGI("prompt: %lld waits (%s)", (long long)id, busy);
        promptBusy(id, seq);
        return;
    }
    std::string text;
    nanoprompt::Request req;
    if (!readRequestFile(&text)) {
        ALOGW("prompt: can't read the request for %lld: %s", (long long)id, strerror(errno));
        promptReply(nanoprompt::replyState(id, seq, "error", 0));
        return;
    }
    const nanoprompt::ParseResult pr = nanoprompt::parseRequest(text, id, &req);
    if (pr != nanoprompt::ParseResult::Ok) {
        ALOGW("prompt: request %lld refused (%d)", (long long)id, (int)pr);
        promptReply(nanoprompt::replyState(id, seq, pr == nanoprompt::ParseResult::Unsupported ? "unsupported" : "error", 0));
        return;
    }
    promptOpen(req, seq);
}

void NanoMenu::promptOpen(const nanoprompt::Request& req, int64_t seq) {
    // Input from before the pop-up never answers it: queued events are dropped, and keys held now
    // count only once released and pressed again (Dialog::key).
    {
        struct input_event ev;
        for (int fd : mInputFds) {
            if (fd < 0) continue;
            while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) nanotrig::observe(fd, ev);   // discarded
            nanoabxy::forget(fd);
        }
        touchResync(-1, true);
    }
    navRelease(NavDir::None);
    pairHeldReset();
    // The Anbernic button's release goes to the pop-up (or the drain above): held now, it would
    // otherwise stay armed and swallow the first key after the pop-up as an Anbernic chord.
    mAnbernicArmed = mAnbernicHeld = false;
    mAnbernicHomeDownMs = 0;
    mBackHeld = false;
    mKeyReplay.clear();
    mPromptSwallowUp.clear();
    mPromptDlg.open(req, seq);
    mPromptDlg.openedMs = uptimeMillis();
    mPromptFrames = 0;
    mPromptLayoutValid = false;
    mPromptOtherScreen = false;
    mPromptToSecond = promptToSecond(req);
    mPromptUp = true;
    // Over an app with the overlay parked: raise the layer for the pop-up alone, as the keyboard over
    // an app does (no XMB behind it). drop_input keeps the app from the controller meanwhile.
    if (mOverlayMode && !mOverlayShown) {
        mPromptRaise = true;
        property_set("sys.gammaos.nano.show_overlay", "1");
        overlayShow();
        mPromptRaise = false;
        if (!mOverlayShown) {
            ALOGW("prompt: the layer can't be raised for %lld", (long long)req.id);
            mPromptUp = false;
            mPromptToSecond = false;
            property_set("sys.gammaos.nano.show_overlay", "0");
            promptBusy(req.id, seq);
            return;
        }
        mPromptStandalone = !mOverlayWallpaper;
    }
    if (mNdsTheme) ndsSfxPlay(NDS_SFX_SET_ENTER);
    else if (mMinimaTheme) minimaSfx(MIN_SFX_DRILL);
    else ps3Sfx(PS3_SFX_OPTION);
    mDisplayDirty = true;
    ALOGI("prompt: showing %lld.%lld (%s)", (long long)req.id, (long long)seq, typeName(req.type));
}

// Closes the pop-up without a reply (system_server withdrew it, or the reply was sent).
void NanoMenu::promptClose() {
    if (!mPromptUp) return;
    mPromptUp = false;
    mPromptToSecond = false;
    mPromptLayoutValid = false;
    mDisplayDirty = true;
    if (mPromptStandalone) {
        mPromptStandalone = false;
        // The layer was up for the pop-up alone: the app takes its input back (the drop fence keeps
        // the key that closed the pop-up from it). The parked overlay reads no release of the key
        // that closed it, so none is waited for: a later Quick Menu takes its first press whole.
        mPromptSwallowUp.clear();
        if (mOverlayMode && mOverlayShown && !mOverlayWallpaper) overlayResume();
    }
}

void NanoMenu::promptFinish() {
    const Dialog& d = mPromptDlg;
    promptReply(nanoprompt::replyAnswer(d.req.id, d.seq, d.req.nonce, d.shownMs, d.allowed, d.pressMs, d.checked));
    ALOGI("prompt: %lld answered %s%s", (long long)d.req.id, d.allowed ? "allow" : "deny",
          d.allowed && d.checked ? " (always)" : "");
    mPromptLast = d;
    if (mNdsTheme) ndsSfxPlay(d.allowed ? NDS_SFX_SET_ENTER : NDS_SFX_SET_BACK);
    else if (mMinimaTheme) minimaSfx(d.allowed ? MIN_SFX_OK : MIN_SFX_BACK);
    else ps3Sfx(d.allowed ? PS3_SFX_OK : PS3_SFX_BACK);
    promptClose();
}

// The layer is going down with a pop-up on it (an emergency hold, a power hold, a kill): a deny,
// sent first.
void NanoMenu::promptOnOverlayHidden() {
    if (!mPromptUp) return;
    mPromptStandalone = false;
    ALOGI("prompt: %lld denied, the layer went down", (long long)mPromptDlg.req.id);
    mPromptDlg.answer(false, uptimeMillis());
    const Dialog& d = mPromptDlg;
    promptReply(nanoprompt::replyAnswer(d.req.id, d.seq, d.req.nonce, d.shownMs, false, d.pressMs, false));
    mPromptLast = d;
    mPromptUp = false;
    mPromptToSecond = false;
    mPromptLayoutValid = false;
}

// The home exits for an app: the overlay that comes next shows pop-ups.
void NanoMenu::promptHandoff() {
    if (mPromptUp) {
        mPromptDlg.answer(false, uptimeMillis());
        promptFinish();
    }
    if (mPromptOwner) property_set(nanoprompt::kReadyProp, nanoprompt::readyValue((int)getpid(), "handoff").c_str());
    mPromptOwner = false;
    mPromptHandedOff = true;
}

// The home is parked behind an app (it runs, but draws nothing and reads no input or requests): it
// hands the pop-ups to the overlay as it does on exit, which takes them over at its next look. Unlike
// the exit, the home takes them back once in front again if no live Nano took them (promptPoll); a
// live overlay that did keeps them, and shows them over the home as it does after an app. Called on
// every parked frame: it does something only while this home holds them, which it does until the write
// went through (else the property would go on naming a live home that shows nothing).
void NanoMenu::promptPark() {
    if (mOverlayMode) return;
    if (mPromptUp) {
        // Not answered: system_server sees the handoff and publishes it again to the Nano that takes
        // the pop-ups over (ThimsyPromptPolicy.lost).
        ALOGI("prompt: %lld closed, the home was parked behind an app", (long long)mPromptDlg.req.id);
        promptClose();
    }
    if (mPromptOwner) {
        if (property_set(nanoprompt::kReadyProp, nanoprompt::readyValue((int)getpid(), "handoff").c_str()) != 0) return;
        ALOGI("prompt: the home is parked behind an app: the overlay shows pop-ups");
    }
    mPromptOwner = false;
    mPromptReadyCheckMs = 0;   // look again on the first frame in front
}

// Every key while a pop-up is up, power and volume aside; and, once it closed, the releases of the
// keys it took the press of. True when taken.
bool NanoMenu::promptKey(int type, int code, int value) {
    if (!mPromptUp) {
        if (type == EV_KEY && value == 0 && mPromptSwallowUp.erase(code)) return true;
        if (type == EV_KEY && value == 2 && mPromptSwallowUp.count(code)) return true;
        return false;
    }
    if (type == EV_SYN || type == EV_MSC) return false;
    if (type == EV_KEY && (code == KEY_POWER || code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN)) return false;
    // The Anbernic button still opens the Quick Menu, which over an app stays above a pop-up
    // (promptYield): a lone press and release only. At the home the Quick Menu is the XMB's first
    // column, and the pop-up stays above it until answered (quickMenuShowing). Its press arms it as anywhere (NanoMenuInput.cpp); its hold never goes
    // Home here (functionHomeTick), and a key pressed with it makes a chord that opens nothing (below).
    if (type == EV_KEY && code == KEY_F10) {
        if (value == 0 && mAnbernicArmed) {
            mAnbernicHomeDownMs = 0;   // the release opens the Quick Menu, never Home
            if (mPromptStandalone) {
                // A layer raised for the pop-up alone has no menu set up, and the parked one's
                // place can still read as the Quick Menu: open it here. The pop-up waits (busy)
                // and comes back once the Quick Menu closes.
                mAnbernicArmed = false;
                promptYield("Quick Menu");
                if (!quickMenuOpen()) toggleQuickMenu();
                mDisplayDirty = true;
            }
        }
        return false;
    }
    if (type == EV_KEY && code == BTN_LEFT) return false;   // the mouse: a tap at the cursor
    if (type == EV_REL) return code == REL_WHEEL;             // the pointer still moves
    if (mKeyReplaying) return true;                           // only real presses answer
    // A key pressed with the Anbernic button held is a chord (Disc Swap, Anbernic + a direction): the
    // pop-up takes the key, and the Anbernic button's release opens nothing. Not another player's key.
    if (mAnbernicArmed && ((type == EV_KEY && value == 1) ||
                           (type == EV_ABS && (code == ABS_HAT0X || code == ABS_HAT0Y) && value != 0))
        && fdHotkeys(mCurrentInputFd)) {
        mAnbernicArmed = false;
        mAnbernicHomeDownMs = 0;
    }
    const int64_t now = uptimeMillis();
    Key k = Key::None;
    int v = value;
    if (type == EV_KEY) {
        switch (code) {
            case KEY_UP: k = Key::Up; break;
            case KEY_DOWN: k = Key::Down; break;
            case KEY_LEFT: k = Key::Left; break;
            case KEY_RIGHT: k = Key::Right; break;
            case BTN_SOUTH: case KEY_ENTER: case KEY_KPENTER: k = Key::Confirm; break;
            case BTN_EAST: case KEY_BACK: case KEY_ESC: case BTN_RIGHT: k = Key::Cancel; break;
            default: break;
        }
        if (value == 1) mPromptSwallowUp.insert(code);
        else if (value == 0) mPromptSwallowUp.erase(code);
    } else if (type == EV_ABS && (code == ABS_HAT0X || code == ABS_HAT0Y)) {
        if (value == 0) return true;
        k = code == ABS_HAT0X ? (value < 0 ? Key::Left : Key::Right) : (value < 0 ? Key::Up : Key::Down);
        v = 1;
    } else {
        return true;   // sticks and the rest: nothing
    }
    // The CPU Quick Menu is above the pop-up (an overlay that hung and came back) and reads the same
    // pads: its Right and Cross must not allow what the player can't see.
    if (property_get_bool("sys.gammaos.nano.rescue_active", false)) return true;
    const nanoprompt::Focus before = mPromptDlg.focus;
    if (mPromptDlg.key(k, code, v, now)) {
        promptFinish();
    } else if (mPromptDlg.adjust != 0) {
        // The brightness bar: each Left or Right is one of the brightness keys' steps.
        const int steps = mPromptDlg.adjust;
        mPromptDlg.adjust = 0;
        for (int i = 0; i < (steps < 0 ? -steps : steps); i++) adjustBrightness(steps < 0 ? -1 : 1);
        mShowBrightnessBar = false;   // the pop-up's own bar shows it
        if (mNdsTheme) ndsSfxPlay(NDS_SFX_SET_NAV);
        else if (mMinimaTheme) minimaSfx(MIN_SFX_CURSOR);
        else ps3Sfx(PS3_SFX_CURSOR);
    } else if (mPromptDlg.focus != before) {
        if (mNdsTheme) ndsSfxPlay(NDS_SFX_SET_NAV);
        else if (mMinimaTheme) minimaSfx(MIN_SFX_CURSOR);
        else ps3Sfx(PS3_SFX_CURSOR);
    }
    mDisplayDirty = true;
    return true;
}

void NanoMenu::promptTouchFrame() {
    // Two panels: touch from either lands in one space, and the other panel shows only the card (or
    // an app), so a tap there could hit a button it does not show. Only the buttons answer there.
    if (mPromptOtherScreen || hasSecondaryDisplay()) { mTouchWasDown = mTouchDown; return; }
    float px, py;
    if (!touchMapRaw(mTouchRawX, mTouchRawY, px, py)) { mTouchWasDown = mTouchDown; return; }
    const bool downEdge = mTouchDown && !mTouchWasDown, upEdge = !mTouchDown && mTouchWasDown;
    mTouchWasDown = mTouchDown;
    // The brightness bar: a touch that begins on it sets the level where it is, and follows a drag
    // until it lifts (nothing to grant, no arming). Applied only when the level changes (5 % steps).
    if (mPromptDlg.req.type == nanoprompt::Type::Brightness && mPromptLayoutValid && mPromptDlg.shownMs > 0) {
        if (downEdge && nanoprompt::barHit(mPromptLayout.bar, px, py)) mPromptDlg.barDrag = true;
        if (mPromptDlg.barDrag) {
            if (mTouchDown) {
                const int level = nanoprompt::barLevel(mPromptLayout.bar, px);
                if (level != mBrightness) {
                    mBrightness = level;
                    applyBrightness();
                    mShowBrightnessBar = false;   // the pop-up's own bar shows it
                    mDisplayDirty = true;
                }
            } else {
                mPromptDlg.barDrag = false;
            }
            mLastInputMs = uptimeMillis();
            return;
        }
    }
    if ((!downEdge && !upEdge) || !mPromptLayoutValid) return;
    if (property_get_bool("sys.gammaos.nano.rescue_active", false)) return;   // as in promptKey
    Target t = Target::None;
    if (mPromptLayout.allow.contains(px, py)) t = Target::Allow;
    else if (mPromptLayout.deny.contains(px, py)) t = Target::Deny;
    else if (mPromptDlg.hasCheckbox() && mPromptLayout.checkRow.contains(px, py)) t = Target::Checkbox;
    const int64_t now = uptimeMillis();
    if (downEdge) mPromptDlg.touchDown(t, now);
    else if (mPromptDlg.touchUp(t, now)) promptFinish();
    mLastInputMs = now;
    mDisplayDirty = true;
}

// Drawn last, over everything, on the panel Nano's UI is on.
void NanoMenu::renderPrompt() {
    if (!mPromptUp) return;
    const int64_t now = uptimeMillis();
    // The first fully visible frame: a few frames into the layer being on screen (the DRM home
    // presents two frames behind, the overlay shows its layer after its first frame).
    const bool visible = !mOverlayMode || (mOverlayShown && !mOverlayPendingShow);
    if (visible && mPromptFrames < 1000) mPromptFrames++;
    if (mPromptDlg.shownMs == 0 && mPromptFrames >= 3) {
        mPromptDlg.shownMs = now;
        promptReply(nanoprompt::replyState(mPromptDlg.req.id, mPromptDlg.seq, "shown", now));
        ALOGI("prompt: %lld shown", (long long)mPromptDlg.req.id);
    }
    const nanoprompt::Request& r = mPromptDlg.req;
    nanoprompt::Texts t;
    if (r.type == nanoprompt::Type::AdbWifi) {
        t.title = trDyn("Allow wireless debugging on this network?");
        t.rows = {{trDyn("Network name (SSID)"), false}, {r.ssid, true},
                  {trDyn("Wi-Fi address (BSSID)"), false}, {r.bssid, true}};
        t.check = trDyn("Always allow on this network");
    } else if (r.type == nanoprompt::Type::AdbUsb) {
        t.title = trDyn("Allow USB debugging?");
        t.rows = {{trDyn("The computer's RSA key fingerprint is:"), false},
                  {r.fingerprint.substr(0, 23), true}, {r.fingerprint.size() > 24 ? r.fingerprint.substr(24) : "", true}};
        t.check = trDyn("Always allow from this computer");
    } else if (r.type == nanoprompt::Type::UsbPermission) {
        // The app's name and its package (a renamed app can't pass as another), then the device.
        t.title = r.accessory ? trDyn("Allow an app to use a USB accessory?") : trDyn("Allow an app to use a USB device?");
        t.rows = {{trDyn("App"), false}, {r.appLabel, true}, {r.appPkg, true},
                  {r.accessory ? trDyn("USB accessory") : trDyn("USB device"), false}, {r.device, true}};
        if (r.audioWarning) t.rows.push_back({trDyn("It could record audio through this device."), false});
    } else if (r.type == nanoprompt::Type::BatterySaver) {
        t.title = r.saverLevel > 0 ? trDyn("Turn on the Battery Saver schedule?") : trDyn("Turn on Battery Saver?");
        t.rows = {{trDyn("Battery Saver limits background activity and some visual effects so the battery lasts longer."),
                   false}};
        if (r.saverLevel > 0) {   // Settings' "Based on percentage", the first time
            char lvl[160];
            snprintf(lvl, sizeof(lvl), trDyn("It turns on by itself when the battery is at %d%%."), r.saverLevel);
            t.rows.push_back({lvl, false});
        }
    } else {
        t.title = trDyn("Brightness");
        t.bar = (float)mBrightness / 255.0f;
    }
    if (!r.checkbox) t.check.clear();
    if (r.type == nanoprompt::Type::BatterySaver) {
        t.deny = trDyn("Cancel");
        t.allow = trDyn("Turn on");
    } else if (r.type == nanoprompt::Type::Brightness) {
        t.deny = trDyn("Done");   // one button: Left and Right change the level
    } else {
        t.deny = trDyn("Deny");
        t.allow = trDyn("Allow");
    }
    if (r.type == nanoprompt::Type::Brightness) {
        t.footer = trDyn("Left and Right change it");
    } else {
        char foot[96];
        snprintf(foot, sizeof(foot), trDyn("%d s left"), mPromptDlg.secondsLeft(now));
        t.footer = foot;
    }
    const float fontScale = ps3::gFontScale > 0.0f ? ps3::gFontScale : 1.0f;
    const float unit = (float)FONT_CHAR_H * fontScale;   // the pop-up keeps its size whatever Font Size is
    auto measure = [this, unit](const std::string& s, float em) { return measureText(s.c_str(), em / unit); };
    mPromptLayout = nanoprompt::layout(t, (float)mWidth, (float)mHeight, measure);
    mPromptLayoutValid = mRenderingPanel == 0;
    const nanoprompt::Layout& L = mPromptLayout;
    const float s = L.scale * fminf((float)mWidth / 640.0f, (float)mHeight / 480.0f);
    const int prevOutline = mTextOutlineMode;
    setUiBlend();
    drawQuad(0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 0.0f, 0.0f, 0.6f);   // the scrim

    // Theme colours: XMB (also ES-DE), DSi (white card), Minima (black panel, accent pills).
    float ar = 0.35f, ag = 0.55f, ab = 0.95f;
    if (mMinimaTheme) minimaAccent(ar, ag, ab);
    const bool light = mNdsTheme;
    const float rad = (mMinimaTheme ? 12.0f : mNdsTheme ? 8.0f : 6.0f) * s;
    if (mNdsTheme) {
        drawRoundedRect(L.panel.x - 2.0f * s, L.panel.y - 2.0f * s, L.panel.w + 4.0f * s, L.panel.h + 4.0f * s, rad,
                        0.55f, 0.62f, 0.72f, 1.0f);
        drawRoundedRect(L.panel.x, L.panel.y, L.panel.w, L.panel.h, rad, 0.97f, 0.97f, 0.98f, 1.0f);
    } else if (mMinimaTheme) {
        drawRoundedRect(L.panel.x, L.panel.y + 4.0f * s, L.panel.w, L.panel.h, rad, 0.0f, 0.0f, 0.0f, 0.5f);
        drawRoundedRect(L.panel.x, L.panel.y, L.panel.w, L.panel.h, rad, 0.07f, 0.07f, 0.08f, 1.0f);
        drawRoundedRect(L.panel.x, L.panel.y, L.panel.w, fmaxf(2.0f, 4.0f * s), 2.0f * s, ar, ag, ab, 1.0f);
    } else {
        drawRoundedRect(L.panel.x, L.panel.y, L.panel.w, L.panel.h, rad, 0.06f, 0.07f, 0.10f, 0.96f);
        drawQuad(L.panel.x, L.panel.y, L.panel.w, fmaxf(1.0f, 1.5f * s), 1.0f, 1.0f, 1.0f, 0.35f);
        drawQuad(L.panel.x, L.panel.y + L.panel.h - fmaxf(1.0f, 1.5f * s), L.panel.w, fmaxf(1.0f, 1.5f * s),
                 1.0f, 1.0f, 1.0f, 0.35f);
    }
    // The box row's focus.
    if (mPromptDlg.hasCheckbox() && mPromptDlg.focus == nanoprompt::Focus::Checkbox) {
        const float m = 4.0f * s;
        drawRoundedRect(L.checkRow.x - m, L.checkRow.y - m, L.checkRow.w + 2 * m, L.checkRow.h + 2 * m, 4.0f * s,
                        light ? 0.2f : 1.0f, light ? 0.4f : 1.0f, light ? 0.8f : 1.0f, light ? 0.18f : 0.14f);
    }
    if (mPromptDlg.hasCheckbox()) {
        const float bw = fmaxf(1.5f, 2.0f * s);
        drawRoundedRect(L.box.x, L.box.y, L.box.w, L.box.h, 3.0f * s, light ? 0.35f : 0.85f, light ? 0.4f : 0.85f,
                        light ? 0.5f : 0.9f, 1.0f);
        drawRoundedRect(L.box.x + bw, L.box.y + bw, L.box.w - 2 * bw, L.box.h - 2 * bw, 2.0f * s,
                        light ? 1.0f : 0.06f, light ? 1.0f : 0.07f, light ? 1.0f : 0.10f, 1.0f);
        if (mPromptDlg.checked) {
            const float in = L.box.w * 0.25f;
            drawRoundedRect(L.box.x + in, L.box.y + in, L.box.w - 2 * in, L.box.h - 2 * in, 2.0f * s, ar, ag, ab, 1.0f);
        }
    }
    // The brightness bar: the level, in the theme's accent.
    if (t.bar >= 0.0f && L.bar.w > 0.0f) {
        const float f = fminf(1.0f, fmaxf(0.0f, t.bar));
        const float rr = L.bar.h * 0.5f;
        drawRoundedRect(L.bar.x, L.bar.y, L.bar.w, L.bar.h, rr, light ? 0.80f : 0.20f, light ? 0.82f : 0.22f,
                        light ? 0.86f : 0.28f, 1.0f);
        drawRoundedRect(L.bar.x, L.bar.y, fmaxf(L.bar.h, L.bar.w * f), L.bar.h, rr, ar, ag, ab, 1.0f);
    }
    mTextOutlineMode = light ? 2 : prevOutline;
    for (const auto& ln : L.lines) {
        float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
        if (light) {
            cr = cg = 0.15f; cb = 0.22f;
            if (ln.role == nanoprompt::kLabel || ln.role == nanoprompt::kFooter) { cr = cg = 0.35f; cb = 0.42f; }
        } else if (ln.role == nanoprompt::kTitle && mMinimaTheme) {
            cr = ar; cg = ag; cb = ab;
        } else if (ln.role == nanoprompt::kLabel) {
            cr = 0.72f; cg = 0.75f; cb = 0.82f;
        } else if (ln.role == nanoprompt::kFooter) {
            cr = 0.6f; cg = 0.64f; cb = 0.7f;
        }
        drawText(ln.text.c_str(), ln.x, ln.y, ln.em / unit, cr, cg, cb, ca);
    }
    // The buttons. Allow shows its arming as a fill along its foot.
    auto button = [&](const nanoprompt::Rect& b, const std::string& label, bool focused, bool isAllow) {
        if (mNdsTheme) {
            drawNdsGlossyBtn(b.x, b.y, b.w, b.h, 5.0f * s, focused);
        } else if (mMinimaTheme) {
            if (focused) drawRoundedRect(b.x, b.y, b.w, b.h, b.h * 0.5f, ar, ag, ab, 1.0f);
            else drawRoundedRect(b.x, b.y, b.w, b.h, b.h * 0.5f, 0.16f, 0.16f, 0.18f, 1.0f);
        } else {
            if (focused) {
                const float o = fmaxf(1.5f, 2.0f * s);
                drawRoundedRect(b.x - o, b.y - o, b.w + 2 * o, b.h + 2 * o, rad + o, 1.0f, 1.0f, 1.0f, 0.9f);
                drawRoundedRect(b.x, b.y, b.w, b.h, rad, 0.22f, 0.40f, 0.75f, 1.0f);
            } else {
                drawRoundedRect(b.x, b.y, b.w, b.h, rad, 0.17f, 0.19f, 0.25f, 1.0f);
            }
        }
        if (isAllow && !mPromptDlg.armed(now)) {
            const float fh = fmaxf(2.0f, 3.0f * s);
            drawQuad(b.x + b.h * 0.25f, b.y + b.h - fh * 2.0f, (b.w - b.h * 0.5f) * mPromptDlg.armFraction(now), fh,
                     light ? 0.2f : 1.0f, light ? 0.4f : 1.0f, light ? 0.8f : 1.0f, 0.8f);
        }
        const float em = L.buttonEm;
        const float tw = measure(label, em);
        float cr = 1.0f, cg = 1.0f, cb = 1.0f;
        if (mNdsTheme) { cr = cg = 0.12f; cb = 0.18f; }
        else if (mMinimaTheme && focused && menuaccent::darkTextOn(ar, ag, ab)) { cr = cg = cb = 0.05f; }
        const float alpha = (isAllow && !mPromptDlg.mayAllow(now)) ? 0.55f : 1.0f;
        drawText(label.c_str(), b.x + (b.w - tw) * 0.5f, b.y + (b.h - em) * 0.5f, em / unit, cr, cg, cb, alpha);
    };
    button(L.deny, t.deny, mPromptDlg.focus == nanoprompt::Focus::Deny, false);
    if (!t.allow.empty()) button(L.allow, t.allow, mPromptDlg.focus == nanoprompt::Focus::Allow, true);
    mTextOutlineMode = prevOutline;
    mDisplayDirty = true;   // the countdown and the arming fill move
}

// Dual screen: the other panel says where the pop-up is (mWidth and mHeight are that panel's here).
void NanoMenu::renderPromptOtherScreen() {
    if (!mPromptUp) return;
    mPromptOtherScreen = true;   // touch no longer answers (promptTouchFrame)
    setUiBlend();
    const float s = fminf((float)mWidth / 640.0f, (float)mHeight / 480.0f);
    const float fontScale = ps3::gFontScale > 0.0f ? ps3::gFontScale : 1.0f;
    const float unit = (float)FONT_CHAR_H * fontScale;
    const char* text = trDyn("Answer on the other screen");
    float em = 20.0f * s;
    float tw = measureText(text, em / unit);
    const float maxW = (float)mWidth * 0.84f;
    if (tw > maxW && tw > 0.0f) { em *= maxW / tw; tw = measureText(text, em / unit); }
    const float w = tw + 40.0f * s, h = em * 2.4f;
    const float x = ((float)mWidth - w) * 0.5f, y = ((float)mHeight - h) * 0.5f;
    drawQuad(0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 0.0f, 0.0f, 0.5f);
    drawRoundedRect(x, y, w, h, 8.0f * s, 0.06f, 0.07f, 0.10f, 0.95f);
    drawText(text, x + (w - tw) * 0.5f, y + (h - em) * 0.5f, em / unit, 1.0f, 1.0f, 1.0f, 1.0f);
}

// ---- Passive banners: app toasts and Nano notices (nano_systemui_plan.md 5.2.10, phase 3) ----
// system_server writes toast.json and bumps sys.gammaos.prompt.toast. Nothing is answered: a banner
// never takes the controller, never sets show_overlay or drop_input, and is drawn on Nano's own layer
// (over an app: the parked layer shown for it alone, bannerParkedTick in NanoMenuRender.cpp).

// The banner property is looked at every 100 ms at most (a serial compare); toast.json is read only
// when it changed. Only the Nano that shows pop-ups shows banners (promptPoll calls this then).
void NanoMenu::bannerPoll(int64_t now) {
    if (mBannerCheckMs == 0 || now - mBannerCheckMs >= 100) {
        mBannerCheckMs = now;
        const prop_info* pi = __system_property_find(nanoprompt::kToastProp);
        if (pi) {
            const uint32_t serial = __system_property_serial(pi);
            if (serial != mBannerSerial) {
                // What was there when this Nano started is from before: not shown, but for a notice
                // that this home's start is about (shownAtStart).
                const bool first = mBannerSerial == 0xffffffffu;
                mBannerSerial = serial;
                char v[PROPERTY_VALUE_MAX] = {};
                property_get(nanoprompt::kToastProp, v, "");
                int64_t gen = 0;
                bool hide = false;
                if (nanoprompt::parseToastProp(v, &gen, &hide) && !(first && (hide || mOverlayMode))) {
                    if (hide) {
                        if (mBanner.hide(gen, now)) mDisplayDirty = true;
                    } else {
                        std::string text;
                        nanoprompt::Banner b;
                        if (!readRequestFile(&text, nanoprompt::kToastFile)) {
                            ALOGW("banner: can't read %lld: %s", (long long)gen, strerror(errno));
                        } else if (nanoprompt::parseToast(text, gen, &b) != nanoprompt::ParseResult::Ok) {
                            ALOGW("banner: %lld refused", (long long)gen);
                        } else if (!first || nanoprompt::shownAtStart(
                                                 b, mOverlayMode,
                                                 android::base::GetProperty(nanoprompt::kToastStartProp, ""))) {
                            if (nanoprompt::startNotice(b))
                                property_set(nanoprompt::kToastStartProp, std::to_string((long long)gen).c_str());
                            b.text = bannerText(b);
                            if (b.text.empty()) ALOGW("banner: unknown notice %s", b.key.c_str());
                            else if (mBanner.offer(b, now)) mDisplayDirty = true;
                        }
                    }
                }
            }
        } else if (mBannerSerial == 0xffffffffu) {
            mBannerSerial = 0;   // not set yet: the first one set is new
        }
    }
    if (mBanner.tick(now)) mDisplayDirty = true;
}

// A controller that starts waiting for a free player (a 17th, or one more than the players taken):
// the notice is Nano's, so it is in the language of Nano's catalogues (plan section 10.3, section 12; the
// slots file's `pad` line with player 0 is the signal, extpads::WaitingAnnouncer says when it is new).
// The slots file is read only when slots_gen moved (and once at start, to take what already waits as
// announced), looked for at most every 250 ms, so a steady state costs a serial compare. The banner is the
// passive one (over Nano's screens, or parked over a game): it takes no controller and no focus.
void NanoMenu::waitingPadsPoll(int64_t now) {
    if (mWaitingCheckMs != 0 && now - mWaitingCheckMs < 250) return;
    mWaitingCheckMs = now;
    const bool moved = propEdge(mWaitingEdge);
    if (!moved && mWaitingAnnouncer.primed()) return;
    std::vector<extpads::Pad> pads;
    nanoplat::get().pads->read(&pads);   // not there (gammapad off): no pads, nothing waits
    if (!mWaitingAnnouncer.update(pads)) return;
    nanoprompt::Banner b;
    b.gen = --mWaitingBannerGen;
    b.notice = true;
    b.key = "players_taken";
    b.text = trDyn("All 16 players are taken. This controller waits for a free player.");
    b.durationMs = 4000;
    if (mBanner.offer(b, now)) mDisplayDirty = true;
}

// The player changed what the built-in D-pad is, on Android (CU-DPAD-AXIS): gammapad's word, a serial compare at
// most every 250 ms, and only on a device that has the choice.
void NanoMenu::dpadAxisPoll(int64_t now) {
    if (!dpadaxis::offered(devkeys::current().sticks) || !nanoplat::get().pads->needsControllerEnable()) return;
    if (mDpadAxisCheckMs != 0 && now - mDpadAxisCheckMs < 250) return;
    mDpadAxisCheckMs = now;
    if (propEdge(mBrowserHintEdge)) {
        nanoprompt::Banner b;
        b.gen = --mWaitingBannerGen;
        b.notice = true;
        b.key = browserpad::kHintNotice;
        b.arg = android::base::GetProperty(browserpad::kHintSaidKey, "");
        b.text = bannerText(b);
        b.durationMs = browserpad::kHintMs;
        if (!b.text.empty() && mBanner.offer(b, now)) {
            property_set(browserpad::kHintShownKey, "1");   // never again on this device; until then gammapad asks
            mDisplayDirty = true;
        }
    }
    if (!propEdge(mDpadAxisEdge)) return;
    dpadaxis::Mode mode;
    if (!dpadaxis::parseSaid(android::base::GetProperty(dpadaxis::kSaidKey, ""), &mode)) return;
    nanoprompt::Banner b;
    b.gen = --mWaitingBannerGen;
    b.notice = true;
    b.key = dpadaxis::kNotice;
    b.arg = dpadaxis::name(mode);
    b.text = bannerText(b);
    b.durationMs = 2000;
    if (mBanner.offer(b, now)) mDisplayDirty = true;
}

// What a banner says: an app's toast as it came (cleaned), a notice in Nano's language.
std::string NanoMenu::bannerText(const nanoprompt::Banner& b) {
    if (!b.notice) return b.text;
    if (b.key == "screen_capture") return trDyn("Screen capture isn't available in Nano mode");
    if (b.key == "not_available") return trDyn("Not available in Nano mode");
    if (b.key == "sensor_blocked") return trDyn("The microphone or camera is blocked. Unblock it in Android mode.");
    if (b.key == "log_access") return trDyn("An app can't read the system log in Nano mode");
    if (const char* ports = nanoprompt::portsFilesText(b)) return trDyn(ports);
    if (const char* files = nanoprompt::cardFilesText(b)) {
        char buf[512];
        snprintf(buf, sizeof(buf), trDyn(files), b.arg.c_str());
        return buf;
    }
    if (b.key == "launch_failed") {   // a program on the games drive says why (Linux)
        const std::string program = nanoseam::programs::troubleText(b.arg);
        if (!program.empty()) return program;
    }
    if (b.key == "launch_failed") return trDyn(b.arg == "app" ? "The app did not start" : "The game did not start");
    // Mouse Mode turned on or off over an app (thimsy-padd, once the menu is closed): "Mouse Mode: On".
    if (b.key == "mouse_mode") return std::string(trDyn("Mouse Mode")) + ": " + trDyn(b.arg == "on" ? "On" : "Off");
    // D-pad Acts As chosen over a game or app (CU-DPAD-AXIS): "D-pad: Left Stick".
    if (b.key == dpadaxis::kNotice) {
        dpadaxis::Mode mode;
        if (!dpadaxis::parse(b.arg, &mode)) return "";
        return trDyn(dpadaxis::sentence(mode, property_get_int32(padxform::kDpadToAnalogKey, 0) != 0));
    }
    if (b.key == browserpad::kHintNotice) return browserHint(b.arg);
    if (b.key == nanoprompt::kStorageVolatileKey) return trDyn("Internal storage failed. Changes made now are lost at restart.");
    // The first is Android's own low-storage notification, title and text.
    if (b.key == nanoprompt::kStorageLowKey) return trDyn("Storage space running out. Some system functions may not work.");
    if (b.key == nanoprompt::kStorageFullKey) return trDyn("Internal storage is full. Changes to settings may be lost.");
    if (b.key == nanoprompt::kDeepSleepFailedKey)
        return trDyn("The device did not wake up. It now uses a lighter sleep, which needs more battery.");
    if (b.key == nanoprompt::kWrongTableKey)
        return trDyn("Can't use this card or drive: wrong partition table. Copy its files to a computer, then repartition it.");
    if (b.key == nanoprompt::kDriveUncleanKey)
        return trDyn("This drive is read-only: it was not removed safely last time. Let a Windows computer check it, then eject it there.");
    if (b.key == nanoprompt::kDriveHibernatedKey)
        return trDyn("This drive is read-only: Windows on it is only asleep. Start that Windows and shut it down fully.");
    if (b.key == "battery_low") {
        char buf[160];
        snprintf(buf, sizeof(buf), trDyn("Battery low: %d%% left"), atoi(b.arg.c_str()));
        return buf;
    }
    return "";
}

// Over Nano's own screens (the home, the raised overlay, a pop-up). The Quick Menu stays above: no
// banner over it (its time runs on). Never on a hidden layer.
void NanoMenu::renderBanner() {
    if (!mBanner.up || quickMenuShowing()) return;
    if (mOverlayMode && (!mOverlayShown || mOverlayPendingShow)) return;
    (void)drawBanner();
}

// One banner near the foot of the screen, in the theme's style. Returns its box (with the border the
// DSi theme draws around it).
nanoprompt::Rect NanoMenu::drawBanner() {
    const float fontScale = ps3::gFontScale > 0.0f ? ps3::gFontScale : 1.0f;
    const float unit = (float)FONT_CHAR_H * fontScale;   // the banner keeps its size whatever Font Size is
    auto measure = [this, unit](const std::string& s, float em) { return measureText(s.c_str(), em / unit); };
    const nanoprompt::BannerLayout B = nanoprompt::bannerLayout(mBanner.cur.text, (float)mWidth, (float)mHeight, measure);
    const float s = fminf((float)mWidth / 640.0f, (float)mHeight / 480.0f);
    const nanoprompt::Rect& r = B.box;
    const int prevOutline = mTextOutlineMode;
    setUiBlend();
    float tr = 1.0f, tg = 1.0f, tb = 1.0f;
    if (mNdsTheme) {
        drawRoundedRect(r.x - 2.0f * s, r.y - 2.0f * s, r.w + 4.0f * s, r.h + 4.0f * s, 8.0f * s, 0.55f, 0.62f, 0.72f, 1.0f);
        drawRoundedRect(r.x, r.y, r.w, r.h, 8.0f * s, 0.97f, 0.97f, 0.98f, 1.0f);
        tr = tg = 0.15f; tb = 0.22f;
        mTextOutlineMode = 2;
    } else if (mMinimaTheme) {
        float ar = 0.35f, ag = 0.55f, ab = 0.95f;
        minimaAccent(ar, ag, ab);
        drawRoundedRect(r.x, r.y, r.w, r.h, r.h * 0.5f, 0.07f, 0.07f, 0.08f, 0.96f);
        drawRoundedRect(r.x + r.h * 0.3f, r.y + r.h - fmaxf(2.0f, 3.0f * s), r.w - r.h * 0.6f, fmaxf(2.0f, 3.0f * s),
                        1.5f * s, ar, ag, ab, 1.0f);
    } else {
        drawRoundedRect(r.x, r.y, r.w, r.h, 6.0f * s, 0.06f, 0.07f, 0.10f, 0.92f);
        drawQuad(r.x, r.y, r.w, fmaxf(1.0f, 1.5f * s), 1.0f, 1.0f, 1.0f, 0.35f);
    }
    for (const auto& ln : B.lines) drawText(ln.text.c_str(), ln.x, ln.y, ln.em / unit, tr, tg, tb, 1.0f);
    mTextOutlineMode = prevOutline;
    nanoprompt::Rect drawn = r;
    drawn.x -= 2.0f * s; drawn.y -= 2.0f * s; drawn.w += 4.0f * s; drawn.h += 4.0f * s;
    return drawn;
}

}  // namespace android
