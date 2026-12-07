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
#include "NanoMenuShaders.h"   // FONT_CHAR_H
#include "NanoMenuPS3.h"       // ps3::gFontScale
#include "NanoI18n.h"
#include "NanoAbxy.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/system_properties.h>   // prop_info, __system_property_find
#include <unistd.h>
// Exported by libc but declared only in the internal <sys/_system_properties.h>, as in
// NanoMenuInput.cpp: the request is read only when its serial changes.
extern "C" uint32_t __system_property_serial(const prop_info* __pi);

#include <cutils/properties.h>
#include <log/log.h>
#include <utils/SystemClock.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace android {

using nanoprompt::Dialog;
using nanoprompt::Key;
using nanoprompt::Target;

namespace {

// The request file, at most 8 KiB.
bool readRequestFile(std::string* out) {
    const int fd = open(nanoprompt::kRequestFile, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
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

}  // namespace

void NanoMenu::promptReply(const std::string& v) {
    property_set(nanoprompt::kReplyProp, v.c_str());
}

// Reasons a pop-up waits: system_server asks again every second, within its timeout.
const char* NanoMenu::promptBusyReason() {
    if (mBootScreenActive) return "boot screen";
    if (mSetupWizardActive) return "first setup";
    if (mOskActive || mOskOverApp) return "keyboard";
    if (mOtaFlowActive) return "system update";
    if (property_get_bool("sys.gammaos.drastic_nano.session", false)) return "drastic-nano";
    char ss[PROPERTY_VALUE_MAX] = {};
    property_get("sys.screen.state", ss, "on");
    if (strcmp(ss, "off") == 0) return "screen off";
    if (mOverlayMode) {
        if (mOverlayLaunchPending) return "app launching";
        if (property_get_bool("sys.gammaos.nano.killing", false)) return "app closing";
        if (!mOverlayShown && mFlingerSurfaceControl == nullptr) return "no layer";
    } else if (mExitRequested || mWaitForRelease || mLaunchFadeStart > 0) {
        return "app launching";
    }
    return nullptr;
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
        if (mPromptOwner && !was) mPromptReqSerial = 0;   // read the request now
    }
    if (!mPromptOwner) {
        if (mPromptUp) promptClose();
        return;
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
    // Nano's own expiry: a pop-up is never left up past its time, whatever happened to system_server.
    if (mPromptUp && mPromptDlg.expired(now)) {
        ALOGI("prompt: %lld expired", (long long)mPromptDlg.req.id);
        mPromptDlg.answer(false, now);
        promptFinish();
    }
}

void NanoMenu::promptShow(int64_t id, int64_t seq) {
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
        mPromptBusyId = id;
        promptReply(nanoprompt::replyState(id, seq, "busy", 0));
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
            while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) { /* discard */ }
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
    mPromptFrames = 0;
    mPromptLayoutValid = false;
    mPromptOtherScreen = false;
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
            property_set("sys.gammaos.nano.show_overlay", "0");
            promptReply(nanoprompt::replyState(req.id, seq, "busy", 0));
            return;
        }
        mPromptStandalone = !mOverlayWallpaper;
    }
    if (mNdsTheme) ndsSfxPlay(NDS_SFX_SET_ENTER);
    else if (mMinimaTheme) minimaSfx(MIN_SFX_DRILL);
    else ps3Sfx(PS3_SFX_OPTION);
    mDisplayDirty = true;
    ALOGI("prompt: showing %lld.%lld (%s)", (long long)req.id, (long long)seq,
          req.type == nanoprompt::Type::AdbWifi ? "adb_wifi" : "adb_usb");
}

// Closes the pop-up without a reply (system_server withdrew it, or the reply was sent).
void NanoMenu::promptClose() {
    if (!mPromptUp) return;
    mPromptUp = false;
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
// every parked frame: it does something only while this home holds them.
void NanoMenu::promptPark() {
    if (mOverlayMode) return;
    if (mPromptUp) {
        // Not answered: system_server sees the handoff and publishes it again to the Nano that takes
        // the pop-ups over (ThimsyPromptPolicy.lost).
        ALOGI("prompt: %lld closed, the home was parked behind an app", (long long)mPromptDlg.req.id);
        promptClose();
    }
    if (mPromptOwner) {
        property_set(nanoprompt::kReadyProp, nanoprompt::readyValue((int)getpid(), "handoff").c_str());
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
    if (type == EV_KEY && code == BTN_LEFT) return false;   // the mouse: a tap at the cursor
    if (type == EV_REL) return code == REL_WHEEL;             // the pointer still moves
    if (mKeyReplaying) return true;                           // only real presses answer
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
    const nanoprompt::Focus before = mPromptDlg.focus;
    if (mPromptDlg.key(k, code, v, now)) {
        promptFinish();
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
    if ((!downEdge && !upEdge) || !mPromptLayoutValid) return;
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
    } else {
        t.title = trDyn("Allow USB debugging?");
        t.rows = {{trDyn("The computer's RSA key fingerprint is:"), false},
                  {r.fingerprint.substr(0, 23), true}, {r.fingerprint.size() > 24 ? r.fingerprint.substr(24) : "", true}};
        t.check = trDyn("Always allow from this computer");
    }
    if (!r.checkbox) t.check.clear();
    t.deny = trDyn("Deny");
    t.allow = trDyn("Allow");
    char foot[96];
    snprintf(foot, sizeof(foot), trDyn("%d s left"), mPromptDlg.secondsLeft(now));
    t.footer = foot;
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
        else if (mMinimaTheme && focused) { cr = cg = cb = 0.05f; }
        const float alpha = (isAllow && !mPromptDlg.armed(now)) ? 0.55f : 1.0f;
        drawText(label.c_str(), b.x + (b.w - tw) * 0.5f, b.y + (b.h - em) * 0.5f, em / unit, cr, cg, cb, alpha);
    };
    button(L.deny, t.deny, mPromptDlg.focus == nanoprompt::Focus::Deny, false);
    button(L.allow, t.allow, mPromptDlg.focus == nanoprompt::Focus::Allow, true);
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

}  // namespace android
