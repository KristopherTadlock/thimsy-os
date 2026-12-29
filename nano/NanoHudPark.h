// The volume and brightness bar over a game, drawn by the parked overlay (parity-08,
// docs/linux/design/parity-08-hud-over-game.md, platform/seams/Hud.h): when it draws, when the bar
// goes, and how long the parked loop may sleep. Header only and plain C++, so its cases run on
// every host (test/unit/NanoHudPark_test.cpp); NanoMenu's hudParkedTick does what it answers.
//
// One frame per step (the bar is still between steps), at most 30 draws a second over a running game
// (overlay.md 7.3), the bar up for 1500 ms after the last step (Nano's own 90 frames at 60 fps). A
// parked banner on the layer is drawn into the bar's frame, so neither hides the other; one that
// comes, changes or goes while the bar is up draws the frame again. When the bar's time is over, a
// banner still up is drawn again alone, else the layer hides. The firmware never steps (its Hud
// seam's take() is always false), so none of this runs on Android.
#pragma once

#include <algorithm>
#include <cstdint>

namespace android {
namespace hudpark {

inline constexpr int64_t kShowMs = 1500;    // the bar's time after the last step
inline constexpr int64_t kDrawGapMs = 33;   // 30 draws a second at most
inline constexpr int64_t kRepollMs = 250;   // the parked loop's own re-poll

// Whether the platform's steps (Hud.h) own the volume bar of the raised overlay: over a game the platform
// steps the level itself and reports each step with it, and the volume key reaches Nano as well (its device
// is read without a grab). The bar then takes the level from the step alone: moved by the key too, it showed
// two steps for one press whenever the step's report came first. At the home, and on the firmware (no steps),
// Nano's key moves it.
inline constexpr bool stepsOwnBar(bool overlayMode, bool overlayShown, bool platformSteps) {
    return overlayMode && overlayShown && platformSteps;
}

// Whether a volume key's event moves Nano's own bar: its press, and where the platform steps the level at
// every repeat of a held key too (thimsy-session), each repeat. The bar took the press alone there: held
// down from 60 it stopped at 65 while the volume went to 100. The firmware's bar is as it was.
inline constexpr bool keyStepsBar(int value, bool platformSteps) {
    return value == 1 || (value == 2 && platformSteps);
}

enum class Action {
    None,                // nothing now
    Draw,                // draw the bar's frame (the banner too when it is up), shown; then drawn()
    Expire,              // the bar's time is over and no frame of it is on the layer: clear its flags
    Hide,                // the bar's time is over: hide the layer, clear its flags
    RedrawBannerAlone,   // the bar's time is over, a banner still up: draw it alone, clear the flags
};

class Park {
public:
    // One parked tick at nowMs. stepped: the session stepped a level since the last tick.
    // bannerUp, bannerGen: a parked banner is on the layer now, and its generation. Draw means
    // "draw when you can": a caller that cannot draw now (the focus ring has the layer, the screens
    // are off, no surface) leaves it pending and asks again at the next tick.
    Action tick(int64_t nowMs, bool stepped, bool bannerUp, int64_t bannerGen) {
        if (stepped) {
            untilMs_ = nowMs + kShowMs;
            pending_ = true;
        }
        if (untilMs_ == 0) return Action::None;
        if (nowMs >= untilMs_) {
            const bool shown = layerShown_;
            reset();
            if (!shown) return Action::Expire;
            return bannerUp ? Action::RedrawBannerAlone : Action::Hide;
        }
        // A banner that came, changed or went since the bar's frame: that frame is drawn again.
        if (layerShown_ && (bannerUp != frameBanner_ || (bannerUp && bannerGen != frameGen_))) pending_ = true;
        if (!pending_) return Action::None;
        if (capHolds(nowMs)) return Action::None;
        return Action::Draw;
    }

    // The frame was drawn at nowMs and the layer shown, with the banner of bannerGen when withBanner.
    void drawn(int64_t nowMs, bool withBanner, int64_t bannerGen) {
        pending_ = false;
        hasDrawn_ = true;
        lastDrawMs_ = nowMs;
        layerShown_ = true;
        frameBanner_ = withBanner;
        frameGen_ = withBanner ? bannerGen : 0;
    }

    // Another owner drew over the layer or hid it (the focus ring, a release with the screens off):
    // no frame of the bar is on it now. A live bar is drawn again when it can be.
    void layerLost() {
        layerShown_ = false;
        frameBanner_ = false;
        frameGen_ = 0;
        if (untilMs_ != 0) pending_ = true;
    }

    // The bar's frame, still on the shown layer, holds something that is over (the touch dots): a
    // live bar is drawn again without it, and its deadline still hides the layer.
    void redraw() {
        if (untilMs_ != 0) pending_ = true;
    }

    // The overlay was raised (it owns the layer and draws its own bar): the parked bar ends.
    void raised() { reset(); }

    // How long the parked loop may sleep at nowMs: its own re-poll, cut to the bar's deadline, and
    // to the end of the cap's gap while a draw waits on the cap. Never under 1 ms; a draw that waits
    // on something else (the focus ring, the screens) waits for the deadline, the re-poll or a step.
    int64_t waitMs(int64_t nowMs) const {
        int64_t w = kRepollMs;
        if (untilMs_ != 0) {
            w = std::min(w, untilMs_ - nowMs);
            if (pending_ && capHolds(nowMs)) w = std::min(w, lastDrawMs_ + kDrawGapMs - nowMs);
        }
        return std::max<int64_t>(1, w);
    }

    // The bar is up at nowMs (its deadline not reached).
    bool liveAt(int64_t nowMs) const { return untilMs_ != 0 && nowMs < untilMs_; }
    bool layerShown() const { return layerShown_; }
    bool pending() const { return pending_; }
    int64_t untilMs() const { return untilMs_; }

private:
    // The 30/s cap holds a draw back at nowMs (a clock that went back does not).
    bool capHolds(int64_t nowMs) const {
        return hasDrawn_ && nowMs >= lastDrawMs_ && nowMs - lastDrawMs_ < kDrawGapMs;
    }
    void reset() {
        untilMs_ = 0;
        pending_ = false;
        layerShown_ = false;
        frameBanner_ = false;
        frameGen_ = 0;
    }

    int64_t untilMs_ = 0;      // the bar's deadline; 0: no bar
    int64_t lastDrawMs_ = 0;   // the last frame's time (the cap's), with hasDrawn_
    bool hasDrawn_ = false;
    bool pending_ = false;     // a frame to draw: a step, a banner's change, the layer lost
    bool layerShown_ = false;  // a frame of the bar is on the shown layer
    bool frameBanner_ = false; // that frame holds the banner too
    int64_t frameGen_ = 0;     // the banner generation that frame holds
};

// A parked frame that did not go out: OverlayLayer.h's present() answered false (Linux: the game has
// not set its screen up yet, so its hook takes no frame, or the hook holds every buffer). What the frame
// was for stays to be drawn, and is tried again at the parked loop's own re-poll: not at each of the
// loop's wakes, which any property brings, and without shortening its wait.
class Retry {
public:
    void failed(int64_t nowMs) { atMs_ = nowMs + kRepollMs; }
    void clear() { atMs_ = 0; }   // something new to show: tried at once
    // How long no frame is tried yet; 0: it may be (also after a clock that went back).
    int64_t leftMs(int64_t nowMs) const {
        const int64_t left = atMs_ == 0 ? 0 : atMs_ - nowMs;
        return left > 0 && left <= kRepollMs ? left : 0;
    }
    bool holds(int64_t nowMs) const { return leftMs(nowMs) > 0; }

private:
    int64_t atMs_ = 0;
};

}  // namespace hudpark
}  // namespace android
