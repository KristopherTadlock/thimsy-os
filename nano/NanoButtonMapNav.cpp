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

#include "NanoButtonMapNav.h"

#include <algorithm>
#include <cmath>

namespace android {
namespace bmap {

namespace {
// NanoTouch's values, so a flick here feels like one in Nano's lists.
constexpr float kFlingMinVel = 0.3f;       // px per ms at the lift
constexpr int64_t kFlingStaleMs = 80;      // the finger held still this long before the lift: no flick
constexpr float kFlingStopVel = 0.05f;
constexpr float kFriction = 325.0f;        // velocity *= exp(-dt / kFriction)
constexpr float kSettleFriction = 120.0f;  // the short way to an item after a drag
// A slow frame hands over several moves at once, a moment apart: they are one sample of the speed.
constexpr int64_t kVelSampleMs = 8;
// A held stick changes between up-down and across only this far past the diagonal (about 52 degrees): a
// thumb holding it at 45 would else change at every wobble, each a new push.
constexpr float kStickTurn = 1.3f;
}  // namespace

void Nav::setModel(const NavModel& m) {
    const bool other = m.itemY != mModel.itemY || m.itemH != mModel.itemH || m.viewH != mModel.viewH;
    const bool was = moving();
    stop();   // a drag or a flick was the old layout's
    mModel = m;
    clamp();
    if (other || was) mScroll = restNear(mScroll, 0);
}

// The place nearest to at where the view may rest: an item's top, or anywhere inside an item taller than
// the body. Between two the top item would be hidden (bmart::render), and that can be the whole drawing.
// dir: only below (1) or above (-1) the view as it is, 0 either.
float Nav::restNear(float at, int dir) const {
    const float mx = maxScroll();
    float best = dir > 0 ? mx : 0.0f;
    for (size_t i = 0; i < mModel.itemY.size() && i < mModel.itemH.size(); i++) {
        const float top = (float)mModel.itemY[i];
        const float last = std::max(top, top + (float)(mModel.itemH[i] - mModel.viewH));
        const float c = std::min(std::clamp(at, top, last), mx);
        if ((dir > 0 && c <= mScroll + 0.5f) || (dir < 0 && c >= mScroll - 0.5f)) continue;
        if (fabsf(c - at) < fabsf(best - at)) best = c;
    }
    return best;
}

float Nav::stop() {
    mDown = mFling = mSettle = false;
    return mScroll;
}

void Nav::settle(float to, int64_t ms) {
    if (fabsf(to - mScroll) < 0.5f) {
        mScroll = to;
        return;
    }
    mSettle = true;
    mGlideTo = to;
    mGlideTau = kSettleFriction;
    mGlideVel = (to - mScroll) / kSettleFriction;
    mGlideMs = ms;
}

// The finger is off: on to the nearest item, or back to where the view rested as it landed when that is
// nearer. Edit mode's view rests between two items while the selected row stands at the body's bottom edge:
// a touch that scrolls nothing, or a few pixels, would else hide that row.
void Nav::letGo(int64_t ms) {
    const float item = restNear(mScroll, 0);
    const bool back = !mCaught && fabsf(mScroll0 - mScroll) <= fabsf(item - mScroll);
    settle(back ? mScroll0 : item, ms);
}

// Pages from the top: each starts at the first item that doesn't wholly fit on the one before.
std::vector<float> Nav::pageStarts() const {
    std::vector<float> starts{0};
    float start = 0;
    for (size_t i = 0; i < mModel.itemY.size() && i < mModel.itemH.size(); i++) {
        const float bottom = (float)(mModel.itemY[i] + mModel.itemH[i]);
        if (bottom - start > mModel.viewH + 0.5f && mModel.itemY[i] > start + 0.5f) {
            start = (float)mModel.itemY[i];
            starts.push_back(start);
        }
    }
    return starts;
}

// The last page starts at an item, so the scroll goes that far (with room below on that page)
// rather than stopping where the content's end meets the body's. A last item taller than the body goes on
// to its own end.
float Nav::maxScroll() const {
    const float last = pageStarts().back();
    if (mModel.itemY.empty() || mModel.itemH.size() != mModel.itemY.size()) return last;
    const float end = (float)(mModel.itemY.back() + mModel.itemH.back() - mModel.viewH);
    return end > last + 0.5f ? end : last;
}

void Nav::clamp() { mScroll = std::clamp(mScroll, 0.0f, maxScroll()); }

std::vector<float> Nav::snaps() const {
    std::vector<float> s;
    const float mx = maxScroll();
    for (int y : mModel.itemY) s.push_back(std::min((float)y, mx));
    s.push_back(mx);
    s.push_back(0);
    std::sort(s.begin(), s.end());
    s.erase(std::unique(s.begin(), s.end(), [](float a, float b) { return fabsf(a - b) < 0.5f; }), s.end());
    return s;
}

int Nav::topItem() const {
    for (size_t i = 0; i < mModel.itemY.size(); i++)
        if (mModel.itemY[i] + mModel.itemH[i] > mScroll + 0.5f) return (int)i;
    return mModel.itemY.empty() ? 0 : (int)mModel.itemY.size() - 1;
}

int Nav::pageCount() const { return (int)pageStarts().size(); }

int Nav::page() const {
    const std::vector<float> starts = pageStarts();
    int p = 1;
    for (size_t i = 1; i < starts.size(); i++)
        if (starts[i] <= mScroll + 0.5f) p = (int)i + 1;
    return p;
}

int Nav::section() const {
    const int top = topItem();
    int s = 0;
    for (size_t i = 0; i < mModel.sections.size(); i++)
        if (mModel.sections[i] <= top) s = (int)i;
    return s;
}

void Nav::scrollTo(float px) {
    stop();
    mScroll = px;
    clamp();
}

bool Nav::lineDown() {
    const float was = stop();
    for (float s : snaps())
        if (s > mScroll + 0.5f) { mScroll = s; break; }
    clamp();
    return fabsf(mScroll - was) > 0.25f;
}

bool Nav::lineUp() {
    const float was = stop();
    const std::vector<float> s = snaps();
    for (auto it = s.rbegin(); it != s.rend(); ++it)
        if (*it < mScroll - 0.5f) { mScroll = *it; break; }
    clamp();
    return fabsf(mScroll - was) > 0.25f;
}

bool Nav::pageDown() {
    const float was = stop();
    float target = -1;
    // The first item not wholly on screen goes to the top.
    for (size_t i = 0; i < mModel.itemY.size(); i++)
        if (mModel.itemY[i] + mModel.itemH[i] > mScroll + mModel.viewH + 0.5f) { target = (float)mModel.itemY[i]; break; }
    if (target < 0) target = maxScroll();
    if (target <= mScroll + 0.5f) target = mScroll + mModel.viewH;   // one item taller than the view
    mScroll = target;
    clamp();
    return fabsf(mScroll - was) > 0.25f;
}

bool Nav::pageUp() {
    const float was = stop();
    // The view that ends where this one starts.
    float target = 0;
    for (float s : snaps())
        if (s >= mScroll - mModel.viewH - 0.5f) { target = s; break; }
    if (target >= mScroll - 0.5f) {
        const std::vector<float> s = snaps();
        target = 0;
        for (auto it = s.rbegin(); it != s.rend(); ++it)
            if (*it < mScroll - 0.5f) { target = *it; break; }
    }
    mScroll = target;
    clamp();
    return fabsf(mScroll - was) > 0.25f;
}

bool Nav::nextSection() {
    const bool going = moving();
    const float was = stop();
    if (going) mScroll = restNear(was, 0);   // none further on: not left where it was stopped
    for (int s : mModel.sections)
        if (s >= 0 && s < (int)mModel.itemY.size() && mModel.itemY[s] > was + 0.5f) {
            mScroll = (float)mModel.itemY[s];
            break;
        }
    clamp();
    return fabsf(mScroll - was) > 0.25f;
}

bool Nav::prevSection() {
    const float was = stop();
    float target = 0;
    for (int s : mModel.sections)
        if (s >= 0 && s < (int)mModel.itemY.size() && mModel.itemY[s] < mScroll - 0.5f) target = (float)mModel.itemY[s];
    mScroll = target;
    clamp();
    return fabsf(mScroll - was) > 0.25f;
}

bool Nav::apply(NavAction a) {
    switch (a) {
        case NavAction::kLineUp: return lineUp();
        case NavAction::kLineDown: return lineDown();
        case NavAction::kPageUp: return pageUp();
        case NavAction::kPageDown: return pageDown();
        case NavAction::kPrevSection: return prevSection();
        case NavAction::kNextSection: return nextSection();
        default: return false;
    }
}

// ---- touch ----

void Nav::setTouchSpace(float touchW, float touchH, float layoutW, float layoutH) {
    mSx = touchW > 0 ? layoutW / touchW : 1;
    mSy = touchH > 0 ? layoutH / touchH : 1;
}

void Nav::pointers(int count) {
    if (count >= 2) {
        mMulti = true;
        touchCancel();
    } else if (count == 0) {
        mMulti = false;
    }
}

void Nav::touchDown(float x, float y, int64_t ms) {
    if (mMulti) return;
    x *= mSx; y *= mSy;
    mStoppedFling = mFling;   // a finger landing on a fling stops it and taps nothing
    mCaught = mFling || mSettle;
    mFling = mSettle = false;
    mDown = true;
    mMoved = false;
    mAxis = 0;
    mX0 = mX = x;
    mY0 = mY = y;
    mScroll0 = mScroll;
    mVel = 0;
    mLastPos = y;
    mLastMs = mMoveMs = ms;
}

// The finger's speed up and down, from where it was at the last sample.
void Nav::sampleVel(float y, int64_t ms) {
    mMoveMs = ms;
    if (ms - mLastMs < kVelSampleMs) return;
    const float v = (y - mLastPos) / (float)(ms - mLastMs);
    mVel = mVel == 0 || ms - mLastMs > 60 ? v : mVel * 0.4f + v * 0.6f;
    mLastPos = y;
    mLastMs = ms;
}

void Nav::touchMove(float x, float y, int64_t ms) {
    if (!mDown || mMulti) return;
    x *= mSx; y *= mSy;
    if (x == mX && y == mY) return;
    mX = x; mY = y;
    const float dx = x - mX0, dy = y - mY0;
    if (!mMoved) {
        if (dx * dx + dy * dy < mModel.slop * mModel.slop) return;
        mMoved = true;
        mAxis = fabsf(dx) > fabsf(dy) ? 1 : 2;
        // The drag starts from where the finger crossed the slop, so the content doesn't jump. The way
        // there counts for the speed: a quick flick is few reports long.
        mY0 = y;
        mScroll0 = mScroll;
        sampleVel(y, ms);
        return;
    }
    sampleVel(y, ms);
    if (mAxis != 2) {
        // Begun sideways, then mostly up or down: a drag after all (a swipe acts only at the lift).
        if (fabsf(dy) <= fabsf(dx)) return;
        mAxis = 2;
        mY0 = y;
        mScroll0 = mScroll;
        return;
    }
    mScroll = mScroll0 - (y - mY0);
    clamp();
}

NavAction Nav::touchUp(int64_t ms) {
    mTapped = false;
    if (!mDown || mMulti) {
        mDown = false;
        return NavAction::kNone;
    }
    mDown = false;
    if (!mMoved) {
        if (mCaught) letGo(ms);
        if (mStoppedFling) return NavAction::kNone;
        mTapped = mModel.panel.contains(mX0, mY0);
        mTapX = mX0;
        mTapY = mY0;
        return mModel.panel.contains(mX0, mY0) ? NavAction::kNone : NavAction::kClose;
    }
    if (mAxis == 1) {
        const float dx = mX - mX0;
        if (fabsf(dx) < mModel.swipeMin) {
            letGo(ms);
            return NavAction::kNone;
        }
        const NavAction a = dx < 0 ? NavAction::kNextSection : NavAction::kPrevSection;
        if (!apply(a)) letGo(ms);
        return a;
    }
    const float v = -mVel;   // the content moves against the finger
    if (fabsf(v) > kFlingMinVel && ms - mMoveMs < kFlingStaleMs && (v > 0 ? canDown() : canUp())) {
        // It coasts to the item nearest to where this speed would end, so it never stops between two. Past
        // an end it keeps its speed, and the end stops it.
        const float end = mScroll + v * kFriction;
        mFling = true;
        mGlideTo = restNear(end, v > 0 ? 1 : -1);
        mGlideTau = kFriction;
        mGlideVel = end < 0 || end > maxScroll() ? v : (mGlideTo - mScroll) / kFriction;
        mGlideMs = ms;
        return NavAction::kNone;
    }
    letGo(ms);
    return NavAction::kNone;
}

void Nav::touchCancel() {
    const bool down = mDown, gliding = mFling || mSettle;
    stop();
    if (gliding) settle(restNear(mScroll, 0), -1);
    else if (down) letGo(-1);
}

bool Nav::tick(int64_t ms) {
    if (mDown || (!mFling && !mSettle)) return false;
    if (mGlideMs < 0) mGlideMs = ms;   // cancelled with no time given: from here
    const float dt = std::clamp((float)(ms - mGlideMs), 0.0f, 100.0f);
    mGlideMs = ms;
    const float left = fabsf(mGlideTo - mScroll), k = expf(-dt / mGlideTau);
    const float step = std::max(fabsf(mGlideVel) * mGlideTau * (1.0f - k), kFlingStopVel * dt);
    mGlideVel *= k;
    if (step >= left) {
        mScroll = mGlideTo;
        mFling = mSettle = false;
    } else {
        mScroll += mGlideTo > mScroll ? step : -step;
    }
    return true;
}

// ---- buttons and the stick ----

NavConfig navConfigFor(const PadModel& pad) {
    NavConfig c;
    const std::vector<Phys> back = pad.physFor(Input::evKey(305));    // BTN_EAST: Back in Nano
    const std::vector<Phys> toggle = pad.physFor(Input::evKey(308));  // BTN_WEST
    if (!back.empty()) c.back = back[0];
    if (!toggle.empty()) c.toggle = toggle[0];
    const std::vector<Phys> ok = pad.physFor(Input::evKey(304));     // BTN_SOUTH: OK in Nano
    const std::vector<Phys> edit = pad.physFor(Input::evKey(307));   // BTN_NORTH
    if (!ok.empty()) c.ok = ok[0];
    if (!edit.empty()) c.edit = edit[0];
    return c;
}

NavConfig navNamesFor(const PadModel& pad) {
    NavConfig c = navConfigFor(pad);
    if (pad.readByPrint) std::swap(c.back, c.ok);
    return c;
}

void NavInput::hold(NavAction a, int64_t ms) {
    mHeld = a;
    mNext = ms + mCfg.repeatDelayMs;
}

NavAction NavInput::button(Phys p, bool down, int64_t ms) {
    if (!down) {
        if (p == mHeldPhys && !mHeldByStick) { mHeld = NavAction::kNone; mHeldPhys = Phys::kCount; }
        return NavAction::kNone;
    }
    if (p == mCfg.back || p == Phys::Start) return NavAction::kClose;
    if (p == mCfg.toggle) return NavAction::kToggleView;
    NavAction a = NavAction::kNone;
    switch (p) {
        case Phys::DUp: a = NavAction::kLineUp; break;
        case Phys::DDown: a = NavAction::kLineDown; break;
        case Phys::DLeft: a = NavAction::kPrevSection; break;
        case Phys::DRight: a = NavAction::kNextSection; break;
        case Phys::L1: a = NavAction::kPageUp; break;
        case Phys::R1: a = NavAction::kPageDown; break;
        default: return NavAction::kNone;
    }
    mHeldPhys = p;
    mHeldByStick = false;
    hold(a, ms);
    return a;
}

NavAction NavInput::stick(float x, float y, int64_t ms) {
    const float ax = fabsf(x), ay = fabsf(y);
    mStickOut = std::max(ax, ay) >= mCfg.release;
    if (mStickWait) {
        if (mStickOut) return NavAction::kNone;
        mStickWait = false;
    }
    NavAction want = NavAction::kNone;
    const float need = mHeldByStick && mHeld != NavAction::kNone ? mCfg.release : mCfg.deadzone;
    if (std::max(ax, ay) >= need) {
        const bool across = mHeld == NavAction::kPrevSection || mHeld == NavAction::kNextSection;
        const bool upDown = !mHeldByStick || mHeld == NavAction::kNone ? ay >= ax
                            : across ? ay > ax * kStickTurn : ay * kStickTurn >= ax;
        if (upDown) want = y < 0 ? NavAction::kLineUp : NavAction::kLineDown;
        else want = x < 0 ? NavAction::kPrevSection : NavAction::kNextSection;
    }
    if (mHeldByStick && want == mHeld) return NavAction::kNone;   // still held: tick repeats it
    if (want == NavAction::kNone) {
        if (mHeldByStick) { mHeld = NavAction::kNone; mHeldByStick = false; }
        return NavAction::kNone;
    }
    // A new direction past the dead zone: the edge acts now.
    if (mHeldByStick && std::max(ax, ay) < mCfg.deadzone) {
        mHeld = NavAction::kNone;   // turned off the held direction without crossing the dead zone
        mHeldByStick = false;
        return NavAction::kNone;
    }
    mHeldByStick = true;
    mHeldPhys = Phys::kCount;
    hold(want, ms);
    return want;
}

void NavInput::drop() {
    mHeld = NavAction::kNone;
    mHeldPhys = Phys::kCount;
    mHeldByStick = false;
    mStickWait = mStickOut;
}

NavAction NavInput::tick(int64_t ms) {
    if (mHeld == NavAction::kNone || ms < mNext) return NavAction::kNone;
    mNext += mCfg.repeatMs;
    if (mNext <= ms) mNext = ms + mCfg.repeatMs;   // a late tick doesn't burst
    return mHeld;
}

}  // namespace bmap
}  // namespace android
