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

// What a raise of the overlay prepares (NanoMenuOverlay.cpp). PhoneWindowManager asks for the
// raise on the chord's press (sys.gammaos.nano.qs_summon); the button map shows alone over the
// game, so its raise skips the XMB's lists and GPU working set and the map draws at once.
#pragma once

#include <initializer_list>
#include <string>

namespace android {
namespace overlayraise {

// sys.gammaos.nano.qs_summon
constexpr int kSummonNone = 0;
constexpr int kSummonQuickMenu = 1;     // the function button let go on its own
constexpr int kSummonApplications = 2;  // function button + Start
constexpr int kSummonButtonMap = 3;     // function button + the Button Map Button

// The raise is for the button map alone over a running app: the XMB waits.
inline bool mapOnly(int summon, bool wallpaper) { return summon == kSummonButtonMap && !wallpaper; }

// A raise that left the XMB waiting catches up once the overlay is up and the map alone is not
// what it shows (the map closed into the menu, or another summon opened it).
inline bool catchUp(bool deferred, bool shown, bool mapAloneUp) { return deferred && shown && !mapAloneUp; }

// The offscreen wave behind the scrim (overlay.wave, or the music player's Waves visualizer) feeds
// the XMB's glass icons. The map alone draws none, and a deferred raise left the wave shut down with
// the parked GPU working set: drawing it would reload it, unfrozen, on the map's first frame.
inline bool scrimWave(bool waveOn, bool musicWaves, bool mapAloneUp) { return (waveOn || musicWaves) && !mapAloneUp; }

// How long the menu's fade-in is. Over an app the menu is wanted at once (the owner, 2026-12-28: "Keep the
// fade in short"); as the home, with the wallpaper behind it, it keeps its slow entrance. setMs:
// persist.gammaos.nano.overlay.fade_ms, for over an app (kFadeHomeMs gives the look before that back, 0 none).
constexpr int kFadeOverAppMs = 150;
constexpr int kFadeHomeMs = 520;
constexpr int kFadeMostMs = 2000;
inline int fadeMs(bool overApp, int setMs) {
    return !overApp ? kFadeHomeMs : setMs < 0 ? kFadeOverAppMs : setMs > kFadeMostMs ? kFadeMostMs : setMs;
}

// What a raise over an app reads after its picture is up (NanoMenu::overlayListsStep): the lists of games.
// The Quick Menu shows none of them, and looking the game folders up again took 58 to 94 ms before the first
// frame of each raise that came over a minute after the last look (RG ARC-D, 2026-12-28). One step in each
// pass of the loop, once the fade-in is over; all of the rest at once where the lists are about to be used.
// Recently Played and the app in front are read before the picture, as they were: Close Game needs them.
class LateLists {
 public:
    enum class Step { Edits, Folders, Store, ThemeSet, Collections, Flags, Done };
    enum class Do { Nothing, Step, All };

    void arm() { step_ = Step::Edits; }   // a raise; also one after a menu closed before they were read
    bool pending() const { return step_ != Step::Done; }
    Step step() const { return step_; }
    // The step ran. more: it has another part.
    void ran(bool more) {
        if (pending() && !more) step_ = static_cast<Step>(static_cast<int>(step_) + 1);
    }

    // What this pass does. framesUp: frames of this raise that are out. fading: the fade-in runs.
    // needed: something other than the Quick Menu itself shows, or is about to.
    Do now(bool shown, int framesUp, bool fading, bool needed) const {
        if (!pending() || !shown) return Do::Nothing;
        if (needed) return Do::All;
        return framesUp > 0 && !fading ? Do::Step : Do::Nothing;
    }

 private:
    Step step_ = Step::Done;
};

// The Quick Menu drawn once where nobody sees it, behind the app (NanoMenu::overlayRehearse): its first
// picture took 28 to 63 ms, a later one about 5. Drawn in parts, for the app's sake and so that a summon
// never waits for a whole picture: every part goes through the same drawing code, and draws only its share
// of what is drawn: each text, text measured, icon and rounded ring is a Share. What was drawn or measured
// in the parts before is in a cache by then, so a part goes the same way up to where the last one stopped.
class Rehearsal {
 public:
    using Clock = long long (*)();           // milliseconds
    static constexpr int kMostParts = 200;   // a menu whose drawing never ends the same way twice

    bool on() const { return on_; }

    // Part `part`, from 0. budgetMs: new things are begun until it is used up, from this part's first one on
    // (getting there costs a layout each time, which must not eat the whole part).
    void begin(int part, Clock clock, int budgetMs) {
        if (part == 0) next_ = 0;
        part_ = part;
        at_ = inside_ = 0;
        first_ = next_;
        clock_ = clock;
        budgetMs_ = budgetMs;
        full_ = false;
        on_ = true;
    }

    // One thing to draw, for as long as it is being drawn; false: not in this part. Outside a rehearsal
    // always true. What it draws itself with other Shares counts as it.
    class Share {
     public:
        explicit Share(Rehearsal& r) : r_(r), counted_(r.on_), mine_(!r.on_ || r.inside_ > 0 || r.take()) {
            if (counted_ && mine_) r_.inside_++;
        }
        ~Share() {
            if (counted_ && mine_) r_.inside_--;
        }
        Share(const Share&) = delete;
        Share& operator=(const Share&) = delete;
        explicit operator bool() const { return mine_; }

     private:
        Rehearsal& r_;
        const bool counted_;
        const bool mine_;
    };

    // The part is over; true: something is left for another.
    bool end() {
        on_ = false;
        return full_ && part_ + 1 < kMostParts;
    }

    int drawn() const { return next_; }

 private:
    // Whether this part draws the next thing: at least one, so every part gets further.
    bool take() {
        const int i = at_++;
        if (i < next_ || full_) return false;
        if (i == first_) {
            endMs_ = clock_() + budgetMs_;
        } else if (clock_() >= endMs_) {
            full_ = true;
            return false;
        }
        next_ = i + 1;
        return true;
    }

    bool on_ = false;
    bool full_ = false;
    int part_ = 0;
    int at_ = 0;           // the thing asked about next, in this part
    int next_ = 0;         // the first one not drawn yet
    int first_ = 0;        // next_ when the part began
    int inside_ = 0;       // Shares being drawn
    Clock clock_ = nullptr;
    int budgetMs_ = 0;
    long long endMs_ = 0;
};

// A park with the menu built and kept: whether it is rehearsed again. lookSeen: the look it was last drawn in
// in full ("" never), lookNow: the one the next raise draws (theme, language, size, turn).
inline bool rehearseAgain(bool built, bool kept, const std::string& lookSeen, const std::string& lookNow) {
    return built && kept && lookSeen != lookNow;
}

// The Quick Menu built ahead, behind a running app, where the platform asks for it (the overlay layer
// seam's appBehind; Linux). There the overlay is a new process at every launch, so every game's first
// raise was the one that builds the menu: 1.6 to 1.9 s on the RG ARC-D, then 0.4 to 0.7 s until the GPU
// was through with it (2.25 s from the summon to the picture, 2026-12-26). The parked overlay builds it
// in small parts instead, once the app is up and has settled, each part followed by a rest at least as
// long, at a low priority; the raise then finds it built, and a raise that comes early builds only what
// is left. Kept while the app runs as long as the device has the memory (free RAM, not the device's
// size: the set is about 60 to 100 MB), and given back when it runs short.
//
// The small set comes first and always stays (persist.gammaos.nano.raise.small_set; CU-QUICK-RAISE-4): what the
// Quick Menu's own first picture needs, a few MB beside the wave. It is built with less RAM free than the rest
// (the other rows' icons, the wave's keyframes, the submenus' text), and only the rest is given back.
//
// A running game pays for none of it but that first picture (CU-QUICK-RAISE-8): the small set is begun while
// the app still loads (early), and the rest, which took a fifth of the GPU for ten seconds and more of every
// game, waits until the menu is open and stands still (kHomePace, as at the home).
//
// Nano's home on an ES-DE theme builds the same menu the same way (kHomePace): it draws none of it, and
// on Linux it is a new process after every game, so its first Quick Menu took over a second (RG ARC-D,
// 2026-12-28). There the "app" is the home standing still, and only until the menu is built.
class Ahead {
 public:
    static constexpr int kSettleMs = 2000;       // after the app's picture is up (its own loading is over)
    static constexpr int kSliceMs = 8;           // parts are run until this is used up, then a rest
    static constexpr int kRestMs = 16;           // the shortest rest
    static constexpr int kExtraRest = 4;         // what no raise waits for rests this many times its work
    static constexpr int kRamCheckMs = 1000;     // free RAM is looked at this often while building
    static constexpr int kRamCheckKeptMs = 5000; // and this often once built
    static constexpr long kBuildMb = 300;        // free RAM to start building
    static constexpr long kKeepMb = 200;         // free RAM at a park to keep what is built
    static constexpr long kDropMb = 120;         // below this the set is given back
    static constexpr long kSmallMb = 150;        // free RAM to start the small set, which is finished then

    // What differs at the home. It has settled already when it may build (homeReadyMs).
    struct Pace {
        int settleMs;
        int sliceMs;
        int extraRest;
        long buildMb;
    };
    static constexpr Pace kGamePace{kSettleMs, kSliceMs, kExtraRest, kBuildMb};
    static constexpr Pace kHomePace{0, 4, 1, 220};

    enum class Do { Nothing, Part, Drop };

    Ahead() = default;
    explicit Ahead(const Pace& pace) : pace_(pace) {}

    // A park: whether the set stays (freeMb -1: not known, so no).
    static bool keep(long freeMb) { return freeMb >= kKeepMb; }

    // Whether all of the menu stays at a park, or only its small set. roomy: a device with 3 GB or more.
    // launching: the app has no picture yet, and this overlay was the home before it (Android): RAM that is free
    // now is what the app is about to take, and the home's pictures are the overlay's too (CU-MENU-MEMORY-6).
    static bool keepAll(bool roomy, long freeMb, bool launching) { return roomy || (!launching && keep(freeMb)); }

    // Whether the overlay's own pages go to compressed memory at such a park: only when RAM is short now. Else the
    // first raise in each game would wait for them to come back, and the kernel takes them itself if it must.
    static bool pageOut(bool keepsAll, long freeMb) { return !keepsAll && !keep(freeMb); }

    // The overlay parked (again): the app settles anew, and a set given back may be built again.
    void parked() { *this = Ahead(pace_); }

    // The menu is opened: what is left of it is finished with less RAM free than a start needs, down to
    // kDropMb, and after a Drop too. The next pass looks at the RAM first.
    void opened() {
        begun_ = true;
        gone_ = false;
        ramMs_ = 0;
    }

    // What the parked loop does now. appUp: the app's picture is up. left: something is still to be
    // built. freeMb() is asked only when a look is due. small: what is to be built next is of the small set;
    // a Drop is then never meant for it (the caller keeps it). early: and it may be built while the app loads,
    // when no picture of the app's waits for the GPU.
    template <typename FreeMb>
    Do next(long long nowMs, bool appUp, bool left, FreeMb freeMb, bool small = false, bool early = false) {
        if (gone_ && !small) return Do::Nothing;
        if (!appUp) {
            readyMs_ = -1;
            if (!small || !early) return Do::Nothing;
            early_ = true;
            // The app is still taking its memory: another look every second, and a stop when it runs short.
            if (smallBegun_ && nowMs >= ramMs_) {
                smallBegun_ = freeMb() >= kSmallMb;
                ramMs_ = nowMs + (smallBegun_ ? kRamCheckMs : kRamCheckKeptMs);
            }
            return smallPart(nowMs, freeMb);
        }
        if (readyMs_ < 0) {
            readyMs_ = nowMs + pace_.settleMs;
            if (early_) {   // what the app left free is known now
                early_ = smallBegun_ = false;
                ramMs_ = 0;
            }
        }
        if (nowMs < readyMs_) return Do::Nothing;
        if (small) return smallPart(nowMs, freeMb);
        if (nowMs >= ramMs_) {
            const long mb = freeMb();
            ramMs_ = nowMs + (left && begun_ ? kRamCheckMs : kRamCheckKeptMs);
            if (mb < kDropMb) {
                gone_ = true;
                return Do::Drop;
            }
            if (left && !begun_) {
                if (mb < pace_.buildMb) return Do::Nothing;   // looked at again later
                begun_ = true;
                ramMs_ = nowMs + kRamCheckMs;
            }
        }
        return left && begun_ && nowMs >= partMs_ ? Do::Part : Do::Nothing;
    }

    // A slice of parts ran from startMs to endMs: as long a rest, so the build has half of one core at most.
    // extra: the slice was of the text pre-warm, which a raise does without and which is the GPU's biggest
    // share (a job for each glyph): the game keeps four fifths of the time.
    void ran(long long startMs, long long endMs, bool extra = false) {
        const long long took = (endMs > startMs ? endMs - startMs : 0) * (extra ? pace_.extraRest : 1);
        partMs_ = endMs + (took > kRestMs ? took : kRestMs);
    }

    int sliceMs() const { return pace_.sliceMs; }

    // Something is being built, or is about to be: the RAM was not looked at for the rest yet (small: what is
    // next is of the small set).
    bool busy(bool left, bool small) const { return left && (small || (!gone_ && (begun_ || ramMs_ == 0))); }

    // The app is up and leaves too little RAM for the small set, so it is not begun: nothing is on its way, though
    // busy() says that something is left.
    bool refused(bool small) const { return small && readyMs_ >= 0 && ramMs_ != 0 && !smallBegun_; }

    // How long the parked loop may sleep (idleMs: what it sleeps by itself).
    long long waitMs(long long nowMs, bool left, long long idleMs, bool small = false, bool early = false) const {
        // No picture (the app loads, or the hook went): next() has nothing until it is there, so no waking up
        // for it, but for what is built meanwhile.
        if ((gone_ && !small) || !left || (readyMs_ < 0 && !(small && early))) return idleMs;
        // Not begun: up in time for the end of the settling, but not again and again while RAM is short.
        if (!(small ? smallBegun_ : begun_) && nowMs >= readyMs_) return idleMs;
        const long long w = (partMs_ > readyMs_ ? partMs_ : readyMs_) - nowMs;
        return w < 1 ? 1 : w < idleMs ? w : idleMs;
    }

 private:
    template <typename FreeMb>
    Do smallPart(long long nowMs, FreeMb freeMb) {
        if (!smallBegun_ && nowMs >= ramMs_) {
            smallBegun_ = freeMb() >= kSmallMb;
            ramMs_ = !smallBegun_ ? nowMs + kRamCheckKeptMs : early_ ? nowMs + kRamCheckMs : 0;   // 0: the rest looks for itself
        }
        return smallBegun_ && nowMs >= partMs_ ? Do::Part : Do::Nothing;
    }

    Pace pace_ = kGamePace;
    long long readyMs_ = -1;   // when the app has settled; -1: its picture is not up yet
    long long ramMs_ = 0;      // the next look at the free RAM
    long long partMs_ = 0;     // the next slice
    bool begun_ = false;       // there was RAM to build
    bool gone_ = false;        // given back: nothing more until the next park
    bool smallBegun_ = false;  // there was RAM for the small set
    bool early_ = false;        // the small set is being built while the app loads
};

// Whether the app behind a parked overlay has its picture up, where no one tells (Android): it has had focus,
// the same app all along, for kPictureMs. Focus comes before the first picture, by 1 to 3 s in a big game; the
// build ahead settles for another kSettleMs after this.
class FocusedFor {
 public:
    static constexpr int kPictureMs = 4000;
    // app: the package with focus, "" none. launch: what the launch that brought it is known by, another for
    // each: RetroArch with the next game is the same package, and loads anew (CU-MENU-MEMORY-8).
    bool up(long long nowMs, const std::string& app, const std::string& launch = std::string()) {
        if (app != app_ || launch != launch_) {
            app_ = app;
            launch_ = launch;
            sinceMs_ = nowMs;
        }
        return !app_.empty() && nowMs - sinceMs_ >= kPictureMs;
    }

 private:
    std::string app_, launch_;
    long long sinceMs_ = 0;
};

// The look draws the Quick Menu over an app without the wave: Minima leaves the picture under it alone and has
// no glass (an ES-DE home lends its Quick Menu to Minima). The DSi look is not asked about: it stays as it was.
inline bool lookHasNoWave(bool minima, bool esde, bool lent, bool dsi) { return (minima || esde || lent) && !dsi; }

// Whether something is left that may be built now. phase: the kind of part that is next, -1 when all is built;
// icons: the first kind that no first picture needs. behindApp: the overlay is parked, so an app draws; rest:
// persist.gammaos.nano.raise.rest_behind, the rest is built there too.
inline bool aheadLeft(int phase, int icons, bool behindApp, bool rest) {
    return phase >= 0 && (phase < icons || !behindApp || rest);
}

// When an ES-DE home has stood still long enough to build the menu: a second after its first frame, and
// 400 ms after the last key or touch, or 3 s where the theme moves by itself (pictures that slide in, a
// marquee: over by then, or there to stay).
constexpr int kHomeUpMs = 1000;
constexpr int kHomeStillMs = 400;
constexpr int kHomeMovingMs = 3000;
inline long long homeReadyMs(long long firstFrameMs, long long lastInputMs, bool moves) {
    const long long up = firstFrameMs + kHomeUpMs;
    const long long still = lastInputMs + (moves ? kHomeMovingMs : kHomeStillMs);
    return up > still ? up : still;
}

// How long ago an input event was stamped: evdev stamps in the real time, a feed of Nano's own in the
// monotonic one. 0 where the stamp is neither's (none at all, or the clock was set meanwhile).
inline long long eventAgeMs(long long stampMs, long long realNowMs, long long monoNowMs) {
    constexpr long long kMostMs = 5000;
    for (const long long now : {realNowMs, monoNowMs})
        if (now >= stampMs && now - stampMs <= kMostMs) return now - stampMs;
    return 0;
}

}  // namespace overlayraise
}  // namespace android
