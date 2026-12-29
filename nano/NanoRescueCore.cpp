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

// nano-rescue's logic (NanoRescueCore.h).

#include "NanoRescueCore.h"

#include <algorithm>

#include "NanoCloseLabel.h"
#include "NanoOverlayPause.h"

namespace android {
namespace nanorescuecore {

using nanorescuemenu::Outcome;
using nanostall::Verdict;

std::string format1(const std::string& fmt, const std::string& arg) {
    size_t p = fmt.find("%1$s");
    size_t len = 4;
    if (p == std::string::npos) {
        p = fmt.find("%s");
        len = 2;
    }
    if (p == std::string::npos) return fmt;
    return fmt.substr(0, p) + arg + fmt.substr(p + len);
}

std::vector<std::string> dialogBody(nanoraster::TextRasterizer& text, const std::string& fmt,
                                    const std::string& name, int maxW, int pxHeight) {
    std::string shown;
    for (const int most : {kDialogBodyLines, kDialogBodyLinesMost}) {
        shown = name;
        for (int quarters = 4; quarters >= 0; quarters--) {
            const std::vector<std::string> lines = nanoraster::wrap(text, format1(fmt, shown), maxW, pxHeight, 0);
            if (lines.size() <= (size_t)most) return lines;
            if (quarters == 0) break;
            // The name cut to one line, then to three, two and one quarters of it.
            const std::vector<std::string> cut = nanoraster::wrap(text, name, maxW * quarters / 4, pxHeight, 1);
            if (!cut.empty()) shown = cut.front();
        }
    }
    return nanoraster::wrap(text, format1(fmt, shown), maxW, pxHeight, kDialogBodyLinesMost);
}

static const char* verdictName(Verdict v) {
    switch (v) {
        case Verdict::None: return "none";
        case Verdict::Forced: return "forced";
        case Verdict::Stall: return "stall";
        case Verdict::GpuUnavailable: return "gpu-unavailable";
        case Verdict::OverlayDead: return "overlay-dead";
        case Verdict::HoldNoSummon: return "hold-no-summon";
    }
    return "?";
}

Core::Core(Clock& clock, Surface& surface, Env& env, Actions& actions, nanoraster::TextRasterizer& text,
           Translate tr)
    : mClock(clock), mSurface(surface), mEnv(env), mActions(actions), mText(text), mTr(std::move(tr)) {}

static nanostall::Env stallEnv(const Inputs& in) {
    nanostall::Env e;
    e.screenOn = in.screenOn;
    e.setupActive = in.setupActive;
    e.forced = in.forced;
    e.overlayAlive = in.overlayAlive;
    e.showOverlay = in.showOverlay;
    e.functionHeldMs = in.functionHeldMs;
    e.summonDuringHold = in.summonDuringHold;
    e.systemStuck = in.systemStuck;
    return e;
}

bool Core::wantsTick() const {
    return mShown || mRecoverUntilMs != 0 || mLastShow;
}

// The display changes nano-rescue knows of: the overlay's mark in the heartbeat, the displays its
// surface saw change, the screen coming on. While the menu is up, a change lays it out and paints it
// again: the layer may have moved to another screen (a monitor that took the main screen).
void Core::followDisplays(int64_t now, const Inputs& in, const nanorescue::Snapshot& hb) {
    int64_t mark = hb.displayChangeNs != 0 ? (int64_t)(hb.displayChangeNs / 1000000ull) : 0;
    const uint64_t changes = mSurface.displayChanges();
    const bool surfaceSaw = changes != mDisplayChangesSeen;
    mDisplayChangesSeen = changes;
    const uint64_t moves = mSurface.layerMoves();
    const bool layerMoved = moves != mLayerMovesSeen;
    mLayerMovesSeen = moves;
    if (surfaceSaw) mark = std::max(mark, now);
    if (mScreenKnown && in.screenOn && !mLastScreenOn) mark = std::max(mark, now);
    mScreenKnown = true;
    mLastScreenOn = in.screenOn;
    if (mark > mDisplayChangeMs) {
        // Once for each change (the overlay marks it before every frame while it lasts).
        const bool fresh = now - mark <= nanostall::kDisplayChangeWindowMs;
        if (fresh && (mDisplayChangeMs == 0 || mark - mDisplayChangeMs > nanostall::kDisplayChangeWindowMs))
            mActions.log("nano-rescue: the display is changing: a frame may take up to " +
                         std::to_string(nanostall::kDisplayChangeCapMs / 1000) + " s");
        mDisplayChangeMs = mark;
    }
    if ((surfaceSaw || layerMoved) && mShown) {
        layoutAndTexts();
        paint(true, -1);
        if (mMenu.confirmOpen()) paintDialog();
    }
}

void Core::tick() {
    const int64_t now = mClock.nowMs();
    Inputs in = mEnv.read();
    const nanorescue::Snapshot hb = mEnv.heartbeat();
    // The overlay up as Nano's home: Nano's menus have focus, whatever fg_pkg still names.
    if (upAsHome(in, hb)) in.focus.nanoShownAsHome = true;
    followDisplays(now, in, hb);
    nanostall::Env se = stallEnv(in);
    se.displayChangeMs = mDisplayChangeMs;

    // After a Close: the overlay must come back (draw, or at least run its loop, or be a new process).
    // One that cannot draw at all runs its loop too: only a new process helps it. Once restarted, only
    // the new process counts.
    if (mRecoverUntilMs != 0) {
        const bool back = hb.pid != mRecoverPid ||
                          (!mRestartSent &&
                           (hb.frameSeq != mRecoverFrame ||
                            (hb.gpuOpStartNs == 0 && hb.state != nanorescue::OverlayState::GpuUnavailable &&
                             hb.progressSeq != mRecoverProgress)));
        if (back) {
            mActions.log("nano-rescue: overlay recovered after the close");
            mRecoverUntilMs = 0;
        } else if (now >= mRecoverUntilMs && !mRestartSent) {
            mActions.log("nano-rescue: overlay still stuck 5 s after the close: restarting it");
            if (!mShown) mActions.setDropInput(false);
            mActions.restartOverlay();
            mRestartSent = true;
            mRecoverUntilMs = now + kRestartMs;
        } else if (now >= mRecoverUntilMs) {
            mActions.log("nano-rescue: the restarted overlay did not come up");
            mRecoverUntilMs = 0;
        }
        if (mRecoverUntilMs == 0) mLetComeBack = false;
    }

    if (mShown) {
        followOverlay(now, in, hb);
        // The menu's first frame never reached the screen: SurfaceFlinger is stuck too. Keep taking
        // input with the same layout (A, Right, A still closes the app).
        if (!mBlind && mPostedMs != 0 && mSurface.presentedFrames() == mPresentedAtPost &&
            now - mPostedMs > kPresentMs) {
            mBlind = true;
            mActions.log("nano-rescue: blind (no frame presented)");
        }
        // The app the Close dialog is for exited by itself.
        const nanofocus::Focus& f = mMenu.context().focus;
        if (f.any() && !mEnv.targetAlive(f, mNativePid)) {
            mGone = f;   // Resume does not go back to it (close)
            mMenu.cancelConfirm(nanoconfirm::Cancel::TargetGone);
            nanorescuemenu::Context c = mMenu.context();
            c.focus = nanofocus::Focus();
            mMenu.open(c);
            mSuspended = false;
            layoutAndTexts();
            paint(true, -1);
        } else if (f.any() && mSuspendAgainMs != 0 && now >= mSuspendAgainMs) {
            suspendApp();
        }
        mLastShow = in.showOverlay;
        return;
    }

    // Summon edges.
    Verdict v = Verdict::None;
    if (in.showOverlay && !mLastShow) {
        if (in.qsSummon != 0) mLetComeBack = false;   // the user asks for a menu: judged as ever
        v = mDetector.onSummon(now, in.qsSummon, hb, se);
    } else if (!in.showOverlay && mLastShow) {
        mDetector.onSummonCleared();
    }
    mLastShow = in.showOverlay;
    // Not while the overlay is given its time after a Close: show_overlay is still up and the GPU call
    // the game blocked is still old, so the menu just closed would open again at once.
    if (v == Verdict::None && !mLetComeBack) v = mDetector.tick(now, hb, se);
    if (v != Verdict::None) open(v, in);
}

void Core::open(Verdict why, const Inputs& in) {
    nanorescuemenu::Context c;
    c.focus = nanofocus::resolve(in.focus);
    mGone = nanofocus::Focus();
    // An app that is not running is not the app in front: nothing to suspend, nothing to close.
    if (c.focus.any() && !mEnv.targetAlive(c.focus, in.nativePid)) {
        mActions.log("nano-rescue: " + (c.focus.pkg.empty() ? std::string("native game") : c.focus.pkg) +
                     " is not running: no app has focus");
        mGone = c.focus;
        c.focus = nanofocus::Focus();
    }
    mOverHome = in.focus.nanoShownAsHome;
    c.reason = why;
    c.mapRequested = mDetector.summonCode() == nanostall::kSummonButtonMap && why != Verdict::HoldNoSummon;
    c.targetName = nanoclose::displayName(c.focus, in.gameName, in.romPath, in.appLabel);
    mNativePid = c.focus.kind == nanofocus::FocusKind::NativeGame ? in.nativePid : 0;
    mMenu.open(c);
    mActions.log(std::string("nano-rescue: opening the CPU Quick Menu (") + verdictName(why) + ")" +
                 (c.focus.any() ? ", focus " + (c.focus.pkg.empty() ? std::string("native game") : c.focus.pkg) : ""));
    mActions.setRescueActive(true);
    mActions.setDropInput(true);
    mSuspended = false;
    mSuspendTry = 0;
    mSuspendAgainMs = 0;
    if (c.focus.any()) suspendApp();
    mShown = true;
    mBlind = false;
    mOpenedMs = mClock.nowMs();
    // An overlay that has just died may not have been noticed by system_server yet (followOverlay).
    mOverlayPid = in.overlayAlive ? mEnv.heartbeat().pid : 0;
    if (!in.overlayAlive && mSuspended) mSuspendAgainMs = mOpenedMs + kOverlayGoneMs;
    layoutAndTexts();
    // The frame first: the layer comes up with the last one it was given, which is the menu before this
    // one (often its Close dialog, for another game). Shown even when nothing could be painted.
    paint(true, -1);
    mSurface.show(true);
}

// Freezes the app the menu is for. One that froze nothing is asked again while the menu is up, on the
// overlay's own delays: the game would run on unseen under the menu, with no controller.
void Core::suspendApp() {
    const CallResult r = mActions.suspend(mMenu.context().focus, mNativePid);
    // No answer: the call may still land (a binder call cannot be cancelled), so the app counts as
    // frozen and Resume is still sent; system_server drops the suspend if the resume came first.
    mSuspended = (r == CallResult::Ok || r == CallResult::TimedOut);
    if (r == CallResult::TimedOut) mActions.log("nano-rescue: suspend had no answer (it may still land)");
    else if (r != CallResult::Ok) mActions.log("nano-rescue: suspend did not take effect");
    const int64_t delay = r == CallResult::Failed ? overlaypause::suspendRetryDelayMs(mSuspendTry++) : -1;
    mSuspendAgainMs = delay < 0 ? 0 : mClock.nowMs() + delay;
}

// The overlay may have suspended the same app before it got stuck, and system_server resumes what a
// process suspended when that process dies, whoever else suspended it (NanoAppSuspendPolicy.Registry):
// the game would play on unseen under this menu. So once the overlay's process has ended, the suspend is
// sent again, late enough for that resume to have been carried out. On an app still frozen it changes
// nothing.
void Core::followOverlay(int64_t now, const Inputs& in, const nanorescue::Snapshot& hb) {
    const uint32_t pid = in.overlayAlive ? hb.pid : 0;
    if (pid == mOverlayPid) return;
    const bool ended = mOverlayPid != 0;
    mOverlayPid = pid;
    if (ended && mSuspended) mSuspendAgainMs = now + kOverlayGoneMs;
}

void Core::layoutAndTexts() {
    int lw = 0, lh = 0;
    mSurface.logicalSize(&lw, &lh);
    const nanorescuemenu::Context& c = mMenu.context();
    const int rowCount = (int)mMenu.rowList().size();
    // Header lines: the status line, then the controller-view line, each wrapped to two lines at most,
    // at the scale the menu gets (a smaller one when many lines do not fit: wrap again then).
    std::vector<std::string> header;
    nanoraster::Layout probe = nanoraster::layoutMenu(lw, lh, 1, rowCount);
    for (int pass = 0; pass < 2; pass++) {
        header = nanoraster::wrap(mText, t(nanorescuemenu::statusLine(c)), probe.textMaxW, probe.textH, 2);
        const std::string second = nanorescuemenu::secondLine(c);
        if (!second.empty()) {
            std::vector<std::string> more = nanoraster::wrap(mText, t(second.c_str()), probe.textMaxW, probe.textH, 2);
            header.insert(header.end(), more.begin(), more.end());
        }
        const nanoraster::Layout l = nanoraster::layoutMenu(lw, lh, (int)header.size(), rowCount);
        if (l.s == probe.s) break;
        probe = l;
    }
    mLayout = nanoraster::layoutMenu(lw, lh, (int)header.size(), (int)mMenu.rowList().size());
    mTexts = nanoraster::MenuTexts();
    mTexts.title = mText.render(t(nanorescuemenu::kTitle), mLayout.textH);
    for (const std::string& line : header) mTexts.header.push_back(mText.render(line, mLayout.textH));
    for (nanorescuemenu::Row r : mMenu.rowList())
        mTexts.rows.push_back(mText.render(t(nanorescuemenu::rowLabel(r, c.focus)), mLayout.textH));
}

void Core::paint(bool full, int prevSel) {
    std::vector<nanoraster::Rect> dirty;
    if (full) dirty.push_back(mLayout.screen);
    else if (prevSel >= 0 && prevSel < (int)mLayout.rows.size()) {
        dirty.push_back(mLayout.rows[prevSel]);
        dirty.push_back(mLayout.rows[mMenu.selection()]);
    }
    nanoraster::Canvas cv;
    const bool painted = mSurface.lock(&cv, dirty);
    // Before the post: a frame presented as fast as it is posted still counts as presented.
    const uint64_t presentedBefore = mSurface.presentedFrames();
    if (painted) {
        nanoraster::paintMenu(cv, mLayout, mTexts, mMenu.selection(), full ? -1 : prevSel);
        mSurface.post();
    }
    // The blind timer starts with the first paint even when nothing could be painted: no frame will
    // reach the screen then either.
    if (mPostedMs == 0 || (full && painted)) {
        mPostedMs = mClock.nowMs();
        mPresentedAtPost = presentedBefore;
    }
}

void Core::paintDialog() {
    const std::string title = mMenu.confirmTitle();
    std::string name = nanoclose::translatedName(mMenu.context().targetName, [this](const char* k) { return t(k); });
    // A name in a script the menu's fonts lack (a Japanese ROM name in an English menu) would be a row of
    // boxes, and no other font may be loaded now: the generic name, or an app's package.
    if (!mText.covers(name)) {
        const nanofocus::Focus& f = mMenu.context().focus;
        name = f.game() || f.pkg.empty() ? t(nanoclose::kNativeGame) : f.pkg;
    }
    const int bodyMaxW = std::max(mLayout.panel.w - 2 * mLayout.margin, 16 * 8 * mLayout.s) - 2 * mLayout.margin;
    const std::vector<std::string> lines =
            dialogBody(mText, t(mMenu.confirmBodyFormat()), name, bodyMaxW, mLayout.textH);
    mDialog = nanoraster::layoutDialog(mLayout, (int)lines.size());
    mDialogTexts = nanoraster::DialogTexts();
    mDialogTexts.title = mText.render(t(title.c_str()), mLayout.textH);
    for (const std::string& l : lines) mDialogTexts.body.push_back(mText.render(l, mLayout.textH));
    mDialogTexts.no = mText.render(t(nanorescuemenu::kNo), mLayout.textH);
    mDialogTexts.yes = mText.render(t(nanorescuemenu::kYes), mLayout.textH);
    nanoraster::Canvas cv;
    std::vector<nanoraster::Rect> dirty{mDialog.box};
    if (!mSurface.lock(&cv, dirty)) return;
    nanoraster::paintDialog(cv, mDialog, mDialogTexts, mMenu.confirm().selection() == nanoconfirm::Choice::Yes ? 1 : 0);
    mSurface.post();
}

void Core::key(nanoconfirm::Key k) {
    if (!mShown) return;
    const int prev = mMenu.selection();
    const Outcome o = mMenu.key(k);
    switch (o) {
        case Outcome::None: return;
        case Outcome::Moved: paint(false, prev); return;
        case Outcome::ConfirmOpen: paintDialog(); return;
        case Outcome::ConfirmNo: paint(true, -1); return;
        case Outcome::Resume: close(true); return;
        case Outcome::Close: doClose(); return;
        case Outcome::Restart:
            mActions.log("nano-rescue: restart");
            mActions.power(true);
            return;
        case Outcome::PowerOff:
            mActions.log("nano-rescue: power off");
            mActions.power(false);
            return;
    }
}

void Core::doClose() {
    const nanofocus::Focus f = mMenu.context().focus;
    if (!f.any()) {
        close(false);
        return;
    }
    // The overlay's heartbeat before the kill: freeing the app's GPU context can let the overlay
    // draw again at once, even before terminate() returns, and a frame counted into the snapshot
    // would never read as its recovery (the overlay restarted 5 s later for nothing).
    const nanorescue::Snapshot hb = mEnv.heartbeat();
    const CallResult r = mActions.terminate(f, mNativePid);
    if (r == CallResult::Refused) {
        // An explicit no is final: nothing is killed another way. Back to the menu (Resume, Restart).
        mActions.log("nano-rescue: the close was refused: nothing killed");
        paint(true, -1);
        return;
    }
    if (r != CallResult::Ok) {
        mActions.log(r == CallResult::TimedOut ? "nano-rescue: system_server did not answer the close: killing directly"
                                               : "nano-rescue: the close failed: killing directly");
        if (!mActions.killDirect(f, mNativePid) && mEnv.targetAlive(f, mNativePid)) {
            // Nothing of it could be found to kill (a uid not in packages.list, a process named
            // otherwise on a shared uid) and it still runs: it was not closed. Back to the menu, still
            // suspended, so Resume (or Restart) still works.
            mActions.log("nano-rescue: no process of it could be killed: not closed");
            paint(true, -1);
            return;
        }
    }
    mSuspended = false;
    // Watch the overlay come back, from the heartbeat before the kill: killing the app frees its GPU
    // context.
    mRecoverFrame = hb.frameSeq;
    mRecoverProgress = hb.progressSeq;
    mRecoverPid = hb.pid;
    mRecoverUntilMs = mClock.nowMs() + kRecoverMs;
    mRestartSent = false;
    mLetComeBack = true;
    mShown = false;
    mSurface.show(false);
    // The framework raises Nano's home when the app dies (RootWindowContainer): leave show_overlay to it.
    // A system_server that did not answer raises nothing, so with the overlay down (the menu came from
    // the function button's hold) the home is raised here, or the screen would stay black.
    const Inputs in = mEnv.read();
    if (r != CallResult::Ok && in.overlayHome && !in.focus.coldBootHome && !in.showOverlay) {
        mActions.log("nano-rescue: system_server is stuck: raising Nano's home");
        mActions.raiseHome();
    } else {
        // This menu answered the summon. Left set with the CPU Quick Menu setting on, the overlay would
        // take the home's raise for a Quick Menu summon and leave it to this menu (overlayShow).
        mActions.clearSummon(false);
    }
    mActions.setRescueActive(false);
    mDetector.release();
    mPostedMs = 0;
}

void Core::close(bool resumeApp) {
    const nanofocus::Focus f = mMenu.context().focus;
    if (resumeApp && f.any() && mSuspended) {
        if (mActions.resume(f, mNativePid) != CallResult::Ok) {
            mActions.log("nano-rescue: resume did not answer: thawing directly");
            mActions.thawDirect(f, mNativePid);
        }
    }
    mSuspended = false;
    mMenu.cancelConfirm(nanoconfirm::Cancel::OverlayDismissed);
    mShown = false;
    mSurface.show(false);
    // Over Nano's home the overlay stays up (show_overlay=1 is what it is up for): Resume returns to
    // the home, never to an app that is not there. With no app left to go back to (it exited under the
    // menu, or before it opened) and the overlay as Nano's home, the overlay rises as the home: lowered,
    // nothing would be in front (test 47's black screen).
    const Inputs in = mEnv.read();
    const nanorescue::Snapshot hb = mEnv.heartbeat();
    const bool home = mOverHome || upAsHome(in, hb);
    const bool raise = !home && in.overlayHome && !in.focus.coldBootHome && !appToReturnTo(in);
    if (raise) {
        mActions.log("nano-rescue: no app to go back to: raising Nano's home");
        mActions.raiseHome();
    } else {
        mActions.clearSummon(!home);
    }
    // The home's own drop_input stays: it reads the pads itself, and they must not reach an app.
    if (!home && !raise) mActions.setDropInput(false);
    mActions.setRescueActive(false);
    mDetector.release();
    mPostedMs = 0;
    mLastShow = home || raise;   // a show_overlay left up is no new summon
    // The overlay crashed as the home and init is starting it again. Until the new process writes the
    // heartbeat, that is the dead one's, often with the GPU section it died in still open: judged by it,
    // the menu just closed would open again at once. The new one gets the time a restarted one gets.
    if (mLastShow && !mEnv.overlayRunning(hb)) {
        mRecoverPid = hb.pid;
        mRecoverUntilMs = mClock.nowMs() + kRestartMs;
        mRestartSent = true;
        mLetComeBack = true;
    }
    mOverHome = false;
    mGone = nanofocus::Focus();
}

// The overlay up as Nano's home (NanoRescueShm.h shownAsHome) and still running: one that ended
// without a hide (a hand-off, a stop) left that state in the heartbeat. A live native session is
// in front of the home, whatever the heartbeat says.
bool Core::upAsHome(const Inputs& in, const nanorescue::Snapshot& hb) {
    if (!nanorescue::shownAsHome(hb) || !mEnv.overlayRunning(hb)) return false;
    return !(in.focus.nativeSession && in.nativePid > 0);
}

// Whether hiding the menu shows an app or game that is still there (nanofocus::appToReturnTo, the
// overlay's own rule): the one the menu was for, or another that came up. One found not running is
// not in front, whatever fg_pkg still names.
bool Core::appToReturnTo(const Inputs& in) const {
    nanofocus::ReturnInputs r;
    r.appLaunched = in.appLaunched;
    r.nativeSession = in.focus.nativeSession && mGone.kind != nanofocus::FocusKind::NativeGame;
    // Nano's pause activity is in front only with a game under it (the PSP clock).
    r.pspClockStandalone = in.focus.fgPkg == nanofocus::kNanoPausePkg;
    r.raisePkg = mMenu.context().focus.pkg;
    r.fgPkg = in.focus.fgPkg;
    r.fgPublished = in.fgPublished;
    r.fgGone = in.focus.fgGone;
    r.leftPkg = in.focus.leftPkg;
    if (!mGone.pkg.empty() && r.fgPkg == mGone.pkg) {
        r.fgPkg.clear();
        r.fgPublished = true;
    }
    return nanofocus::appToReturnTo(r);
}

}  // namespace nanorescuecore
}  // namespace android
