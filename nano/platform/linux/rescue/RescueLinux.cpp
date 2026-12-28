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

// thimsy-rescue's Env, Actions and Clock (RescueLinux.h).

#define LOG_TAG "ThimsyRescue"

#include "rescue/RescueLinux.h"

#include <errno.h>
#include <signal.h>
#include <time.h>

#include <fstream>
#include <iterator>
#include <utility>

#include <cutils/properties.h>
#include <log/log.h>

#include "ControlKeys.h"
#include "GamePause.h"
#include "NanoJson.h"

namespace nanolinux {
namespace rescue {

namespace nfocus = android::nanofocus;
namespace nshm = android::nanorescue;

LaunchFacts parseLaunch(const std::string& json) {
    LaunchFacts f;
    android::njson::Value v;
    if (!android::njson::parse(json, &v) || !v.isObject()) return f;
    f.rom = v.getString("rom");
    f.definition = v.getString("definition");
    return f;
}

bool screenOnFrom(const std::string& powerState) { return powerState != "sleeping"; }

int pidFrom(const std::string& value) {
    if (value.empty() || value.size() > 9 || value.find_first_not_of("0123456789") != std::string::npos) return 0;
    const int pid = std::stoi(value);
    return pid > 0 ? pid : 0;
}

namespace {

int64_t monoMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

}  // namespace

int64_t functionHeldMsFrom(const std::string& value, int64_t nowMs) {
    long long since = 0;
    if (!thimsy::padd::parseFnHold(value, &since)) return -1;
    const int64_t held = nowMs - (int64_t)since;
    if (held < 0 || held > thimsy::padd::kFnHoldFreshMs) return -1;
    return held;
}

bool systemStuckFrom(const nshm::Snapshot& hb, bool hbOk, bool overlayAlive, int64_t nowMs) {
    if (!hbOk) return false;
    if (!overlayAlive) return true;
    if (hb.state == nshm::OverlayState::GpuUnavailable) return true;
    if (hb.gpuOpStartNs == 0) return false;
    const int64_t startMs = (int64_t)(hb.gpuOpStartNs / 1000000ull);
    // A display change is a pause, not a stall (NanoGpuStall.h): the section gets its cap.
    const int64_t markMs = hb.displayChangeNs != 0 ? (int64_t)(hb.displayChangeNs / 1000000ull) : 0;
    const bool changing = markMs != 0 && markMs + android::nanostall::kDisplayChangeWindowMs >= startMs;
    const int64_t cap = changing ? android::nanostall::kDisplayChangeCapMs : android::nanostall::kGpuOpMs;
    return nowMs - startMs > cap;
}

Options withDefaults(Options o) {
    if (!o.prop) {
        o.prop = [](const std::string& key) {
            char v[PROPERTY_VALUE_MAX] = {0};
            property_get(key.c_str(), v, "");
            return std::string(v);
        };
    }
    if (!o.setProp) o.setProp = [](const std::string& k, const std::string& v) { property_set(k.c_str(), v.c_str()); };
    if (!o.readFile) {
        o.readFile = [](const std::string& path, std::string* out) {
            std::ifstream in(path, std::ios::binary);
            if (!in) return false;
            out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            return true;
        };
    }
    if (!o.alive) o.alive = [](int pid) { return pid > 1 && (kill(pid, 0) == 0 || errno == EPERM); };
    if (!o.stageVerb) {
        o.stageVerb = [](const std::string& verb) {
            return gamepause::sendStageVerb(gamepause::stagePath(""), verb.c_str());
        };
    }
    if (!o.sessionRequest) {
        o.sessionRequest = [](const std::string& verb) {
            controlkeys::sessionRequest(verb);
            return true;
        };
    }
    if (!o.dropInput) o.dropInput = [](bool) {};
    if (!o.nowMs) o.nowMs = [] { return monoMs(); };
    if (o.heartbeatPath.empty()) o.heartbeatPath = nshm::kHeartbeatPath;
    if (!o.log) o.log = [](const std::string& line) { ALOGI("%s", line.c_str()); };
    return o;
}

// ---- Env ------------------------------------------------------------------------------------------

nrc::Inputs LinuxEnv::read() {
    nrc::Inputs in;
    in.showOverlay = mOpt.prop(kShowOverlayKey) == "1";
    in.qsSummon = pidFrom(mOpt.prop(kQsSummonKey));
    // The stage's game is a native process, paused and closed by the stage: nanofocus's NativeGame,
    // whose pid is the session's sys.thimsy.game.pid (overlay.md 8.1).
    const int game = pidFrom(mOpt.prop(kGamePidKey));
    if (game > 1 && mOpt.alive(game)) {
        in.focus.nativeSession = true;
        in.nativePid = game;
        std::string text;
        if (mOpt.readFile(mOpt.launchJson, &text)) {
            const LaunchFacts f = parseLaunch(text);
            in.romPath = f.rom;
            // A game with no ROM (a port) is named by its definition, not nanoclose's "Game".
            if (f.rom.empty()) in.gameName = f.definition;
        }
    }
    in.appLaunched = in.nativePid != 0;
    in.fgPublished = true;
    in.screenOn = screenOnFrom(mOpt.prop(kPowerStateKey));
    in.forced = mOpt.prop(kForcedKey) == "1";
    // The overlay is alive while the heartbeat's writer runs. With no heartbeat yet it is starting, and
    // only the setting is acted on (as Android's DeviceEnv); one that has none after kFirstHeartbeatMs
    // never came up, and counts as dead.
    const int64_t now = mOpt.nowMs();
    if (mFirstReadMs < 0) mFirstReadMs = now;
    const nshm::Snapshot hb = heartbeat();
    const bool hbOk = hb.version == nshm::kVersion && hb.pid != 0;
    const bool neverUp = !hbOk && now - mFirstReadMs >= kFirstHeartbeatMs;
    in.overlayAlive = hbOk ? overlayRunning(hb) : !neverUp;
    if (!hbOk && !neverUp && !in.forced) in.showOverlay = false;
    // The function button's clean hold (PLAN D5, CU-W40-D13-4): padd publishes its start, this
    // times it for NanoGpuStall's kHoldMs, and the heartbeat says whether a summon could be
    // answered at all. showOverlay as read above (a summon while the overlay starts is not one).
    const int64_t held = functionHeldMsFrom(mOpt.prop(kFnHoldKey), now);
    mHoldWatch.update(held >= 0, in.showOverlay);
    in.functionHeldMs = held > 0 ? held : 0;
    in.summonDuringHold = mHoldWatch.summonDuringHold();
    in.systemStuck = neverUp || systemStuckFrom(hb, hbOk, in.overlayAlive, now);
    return in;
}

nshm::Snapshot LinuxEnv::heartbeat() {
    if (mHb == nullptr) mHb = nshm::map(mOpt.heartbeatPath.c_str(), false);
    return mHb ? nshm::read(*mHb) : nshm::Snapshot();
}

bool LinuxEnv::targetAlive(const nfocus::Focus& f, int nativePid) {
    if (f.kind != nfocus::FocusKind::NativeGame) return false;
    return nativePid > 1 && mOpt.alive(nativePid);
}

bool LinuxEnv::overlayRunning(const nshm::Snapshot& hb) { return hb.pid > 1 && mOpt.alive((int)hb.pid); }

// ---- Actions --------------------------------------------------------------------------------------

nrc::CallResult LinuxActions::verb(const char* v) {
    // The stage answers every verb at once; a verb that could not be sent had no answer.
    if (mOpt.stageVerb(v)) return nrc::CallResult::Ok;
    log(std::string("thimsy-rescue: the stage did not take `") + v + "`");
    return nrc::CallResult::TimedOut;
}

// The hold is the rescue's own reason: the overlay's exit or reset (the stage drops menu and clock
// then) leaves the game held under this menu, and the stage drops it if this process dies.
nrc::CallResult LinuxActions::suspend(const nfocus::Focus&, int) { return verb("pause rescue"); }
nrc::CallResult LinuxActions::resume(const nfocus::Focus&, int) { return verb("resume rescue"); }
nrc::CallResult LinuxActions::terminate(const nfocus::Focus&, int) { return verb("close now"); }

bool LinuxActions::killDirect(const nfocus::Focus&, int) {
    // The stage did not answer: the session's own close ladder, which ends in cgroup.kill.
    return mOpt.sessionRequest("quit-game");
}

void LinuxActions::thawDirect(const nfocus::Focus&, int) { mOpt.stageVerb("resume rescue"); }
void LinuxActions::power(bool reboot) { mOpt.sessionRequest(reboot ? "reboot" : "poweroff"); }
void LinuxActions::restartOverlay() { mOpt.stageVerb("overlay-reset"); }
void LinuxActions::setDropInput(bool on) { mOpt.dropInput(on); }
void LinuxActions::setRescueActive(bool on) {
    mOpt.setProp(kRescueActiveKey, on ? "1" : "0");
    // The stage holds the overlay's restart while it is 1 (D13c); Linux has no property watch to tell
    // it, so it is told on stage.sock too. A stage that cannot be reached has nothing to restart.
    mOpt.stageVerb(on ? "rescue-active 1" : "rescue-active 0");
}
void LinuxActions::clearSummon(bool) {
    // padd's summon keys stay set until someone clears them (the store keeps the last value). The
    // overlay clears them at its own show and hide, which a raise left to this menu never runs. Both,
    // always: no overlay is Nano's home here, for which Android keeps show_overlay (RescueLinux.h).
    mOpt.setProp(kQsSummonKey, "0");
    mOpt.setProp(kShowOverlayKey, "0");
}
void LinuxActions::log(const std::string& line) { mOpt.log(line); }

int64_t MonoClock::nowMs() { return monoMs(); }

}  // namespace rescue
}  // namespace nanolinux
