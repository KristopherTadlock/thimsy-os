// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The shared C11 pixel-grid detector (nano/shade/PixelGrid.c) held to Android's C++ reference
// (ThimsyPixelGrid.cpp), as OA-79 Q16 asks until Android moves to the shared copy (SA1): the same
// synthetic frames go through both, and after every frame the profiles (with the raw lines), each
// axis's estimate (with and without the fine grids' turn), the locks, the counters, the requests for
// the raw lines and the trackers' whole state must be the same, bit for bit. Then the planning
// functions (planResample, planNative, nativeTaps, sharpCoordinate, layerRegion, uprightOf,
// formatState), the exact fit and Pass B's tap tables (exactTaps, exactTapCount, axisTaps, tapCount,
// packTaps, floatToHalf) on the same inputs. nano-144 3ba12d96 (grids from 1.1 to 1.5 texels per
// pixel) brought the fine cases; builds 49 and 50 the sharp grids, fractions, grids inside a wider
// union, overlays and snap-back, and the verified lock (its overlay and suspect flags are compared
// after every frame too); test 58 the grid of 4/3 that looks like one of 2, and the lock made under a
// menu or on a dark scene.
//
// Two copies that agree may both be wrong. Android's own tests of the reference
// (ThimsyPixelGrid_test.cpp) run on GitHub in tests/unit/test_thimsy_pixel_grid.py; where a case here
// pushes the same frames as one of them, what that test expects is expected of the port too
// (expectGrid), so a change made to both copies cannot leave both without a lock here unseen. The
// other cases whose locks are the picture's own grid are held to that grid and to the frame they
// locked on when this was written (expectPicture). A case that reaches no lock, or a wrong one, says
// so in a comment and only prints what it reached ("[ reached  ]", as every case does): a wrong
// result is not an expectation.
//
// The Makefile (make check) extracts ThimsyPixelGrid.h, ThimsyPixelGrid.cpp and
// ThimsyPixelGrid_test.cpp from the Thimsy patch series (patches/thimsy/series), turns the Android
// tests into unused functions (pixel_grid_body.cpp, as tests/unit/test_thimsy_pixel_grid.py does for its reference
// dump) so only their frame generator is used, and links this file with the C++ reference and the C
// object PixelGrid.c compiled as C11. Both are built with the same flags and -ffp-contract=off, and
// every index into a fixed array is checked (-fsanitize=bounds).

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The reference's trackers keep most of their state private, and the patch is not this test's to
// change: its header is read with `private` opened, after the standard headers it includes. The
// classes' layout is the same either way.
#define private public
#include "ThimsyPixelGrid.h"
#undef private

#include "pixel_grid_body.cpp"

#include <cstdlib>
#include <memory>

#include "PixelGrid.h"
#include "pixel_grid_convert.h"

namespace android::renderengine::skia::pixelgrid {
namespace {
namespace paritytest {

using parity::describe;
using parity::same;
using parity::toC;
using parity::typeName;

// --- What pixel_grid_convert.h does not compare ---------------------------------------------------

bool same(const Span& a, const pg_span& b) {
    return a.start == b.start && a.end == b.end;
}

bool same(const Tuning& a, const pg_tuning& b) {
    return a.sampleLines == b.sample_lines && a.deadZone2 == b.dead_zone2 && a.deadZone1 == b.dead_zone1 &&
           a.blackLevel == b.black_level && a.uniformLevel == b.uniform_level && a.minEvents == b.min_events &&
           a.minEnergy == b.min_energy && a.windows == b.windows && a.windowMinShare == b.window_min_share &&
           a.minWindows == b.min_windows && a.sMin == b.s_min && a.sMax == b.s_max && a.exactBelow == b.exact_below &&
           a.exactRmsMax == b.exact_rms_max && a.exactContrastMin == b.exact_contrast_min &&
           a.exactSpacingContrastMin == b.exact_spacing_contrast_min && a.exactRmsAgainst == b.exact_rms_against &&
           a.rhoAcquire == b.rho_acquire && a.rhoHold == b.rho_hold && a.rhoDecisive == b.rho_decisive &&
           a.rhoAgainst == b.rho_against && a.originTolerance == b.origin_tolerance &&
           a.holdPhaseTolerance == b.hold_phase_tolerance && a.fitRmsMax == b.fit_rms_max &&
           a.fitRmsDecisive == b.fit_rms_decisive && a.offGridMax == b.off_grid_max &&
           a.duplicateShare == b.duplicate_share && a.duplicateLevel == b.duplicate_level &&
           a.lockFrames == b.lock_frames && a.lockFramesDoubtful == b.lock_frames_doubtful &&
           a.refineFrames == b.refine_frames && a.spanChangeFrames == b.span_change_frames &&
           a.bobPairs == b.bob_pairs && a.bobTolerance == b.bob_tolerance && a.bobHoldNs == b.bob_hold_ns &&
           a.snapBackNs == b.snap_back_ns && a.verifyFrames == b.verify_frames;
}

// The first part of one axis's private state that differs, or nullptr: a difference is named on the
// frame it appears, not on the later one where it moves a lock.
const char* stateDiff(const AxisTracker& a, const pg_axis_tracker& b) {
    if (a.mVertical != (b.vertical != 0)) return "vertical";
    if (a.mHavePrev != (b.have_prev != 0) || a.mPrevScored != (b.prev_scored != 0)) return "have_prev, prev_scored";
    if (!same(a.mPrev, b.prev)) return "prev";
    if (!same(a.mUnion, b.uni)) return "uni";
    if (a.mSpanChanges != b.span_changes) return "span_changes";
    if (a.mMovedFits != (b.moved_fits != 0) || !same(a.mMovedGrid, b.moved_grid)) return "moved_fits, moved_grid";
    if (!same(a.mCandidate, b.candidate)) return "candidate";
    if (a.mCandidateFrames != b.candidate_frames) return "candidate_frames";
    if (a.mCandidateDoubtful != (b.candidate_doubtful != 0)) return "candidate_doubtful";
    if (a.mCandidateDecisive != (b.candidate_decisive != 0)) return "candidate_decisive";
    if (a.mCandidateDark != (b.candidate_dark != 0)) return "candidate_dark";
    if (a.mCandidatePastFlat != (b.candidate_past_flat != 0)) return "candidate_past_flat";
    if (a.mDuplicateUsed != (b.duplicate_used != 0)) return "duplicate_used";
    for (int i = 0; i < 3; i++)
        if (a.mHold[i].good != (b.hold[i].good != 0) || a.mHold[i].against != (b.hold[i].against != 0)) return "hold";
    if (a.mHoldCount != b.hold_count) return "hold_count";
    if (a.mLastAgainst != (b.last_against != 0)) return "last_against";
    if (a.mRefineFactor != b.refine_factor || a.mRefineFrames != b.refine_frames) return "refine_factor, refine_frames";
    if (!same(a.mRefineGrid, b.refine_grid)) return "refine_grid";
    if (a.mPhases.size() != static_cast<size_t>(b.phase_count)) return "phase_count";
    for (size_t i = 0; i < a.mPhases.size(); i++)
        if (!same(a.mPhases[i], b.phases[i])) return "phases";
    if (a.mBobUntil != b.bob_until) return "bob_until";
    if (a.mShrinkSince != b.shrink_since) return "shrink_since";
    if (!same(a.mMeasured, b.measured)) return "measured";
    if (!same(a.mLockSpan, b.lock_span)) return "lock_span";
    if (a.mVerify != b.verify || a.mVerifyFrames != b.verify_frames) return "verify, verify_frames";
    if (!same(a.mVerifyGrid, b.verify_grid)) return "verify_grid";
    if (a.mLockRho != b.lock_rho || a.mPairChecks != b.pair_checks) return "lock_rho, pair_checks";
    for (int i = 0; i < 2; i++)
        if (a.mFineTries[i] != b.fine_tries[i] || a.mFineWait[i] != b.fine_wait[i]) return "fine_tries, fine_wait";
    if (a.mFineAgain != b.fine_again) return "fine_again";
    if (a.mLockPastFlat != (b.lock_past_flat != 0)) return "lock_past_flat";
    if (a.mFineRecent != (b.fine_recent != 0)) return "fine_recent";
    return nullptr;
}

// --- Both trackers side by side ------------------------------------------------------------------

struct FreeDeleter {
    void operator()(void* p) const { std::free(p); }
};

template <class T>
using CBuffer = std::unique_ptr<T, FreeDeleter>;

// Memory as the Linux hook's worker gets it (grid_worker.c: malloc, then pg_tracker_init), filled with
// bytes that make a huge float, double or count: what the port reads before it has set it shows.
template <class T>
T* cAllocN(size_t n) {
    void* p = std::malloc(n * sizeof(T));
    if (p != nullptr) std::memset(p, 0x7f, n * sizeof(T));
    return static_cast<T*>(p);
}

template <class T>
T* cAlloc() {
    return cAllocN<T>(1);
}

// The profiles as Pass A's readback brings them (unpackProfiles): RGBA halves, 4 rows and then `lines`
// raw lines per axis, each row `rowTexels` long.
std::vector<uint16_t> passAImage(const Profiles& p, int lines, size_t rowTexels) {
    std::vector<uint16_t> image((4 + 2 * static_cast<size_t>(lines)) * rowTexels * 4, floatToHalf(1.f));
    const auto put = [&](int row, int j, float r, float g, float b) {
        uint16_t* const t = &image[(static_cast<size_t>(row) * rowTexels + j) * 4];
        t[0] = floatToHalf(r);
        t[1] = floatToHalf(g);
        t[2] = floatToHalf(b);
    };
    for (int axis = 0; axis < 2; axis++) {
        const AxisProfile& a = axis == 0 ? p.x : p.y;
        const int n = a.size();
        for (int j = 0; j < n; j++) {
            put(2 * axis, j, a.e[j], a.f[j], a.range[j]);
            put(2 * axis + 1, j, a.maxR[j], a.maxG[j], a.maxB[j]);
            for (int l = 0; l < lines; l++)
                put(4 + axis * lines + l, j, a.lines[l * 3 * n + j], a.lines[(l * 3 + 1) * n + j],
                    a.lines[(l * 3 + 2) * n + j]);
        }
    }
    return image;
}

struct Pair {
    PixelGridTracker cpp;
    CBuffer<pg_tracker> c{cAlloc<pg_tracker>()};
    CBuffer<pg_profile> px{cAlloc<pg_profile>()};
    CBuffer<pg_profile> py{cAlloc<pg_profile>()};
    CBuffer<float> lx{cAllocN<float>(PG_LINES_LEN)};
    CBuffer<float> ly{cAllocN<float>(PG_LINES_LEN)};
    CBuffer<pg_workspace> ws{cAlloc<pg_workspace>()};
    int frames = 0;
    // What the frames reached (on the C++ side, which the C side then matched): a sharp lock, a
    // notification left out of a span (overlay), a suspect lock.
    int sharpFrames = 0, overlayFrames = 0, suspectFrames = 0;
    // Pass A reads the raw lines only when the tracker asked for them, two frames before (Pass A of
    // a frame is drawn before the worker has the frame before it), as Android's pushAsked models.
    bool onlyAsked = false;
    int asked = kAskedAll, askedBefore = kAskedAll;
    // Each copy unpacks its own profiles from Pass A's halves, as every frame on a device goes.
    bool readback = false;
    // The port's: the first frame both axes were locked on (0: none) and their locks then, and how often
    // an axis went from locked to unlocked.
    int lockedAt = 0, drops = 0;
    pg_axis_lock firstX, firstY;
    bool lockedX = false, lockedY = false;
    // A check failed: later frames would only repeat it.
    bool diverged = false;
    std::string last;

    Pair() {
        pg_tracker_init(c.get(), nullptr);
        px->lines = lx.get();
        py->lines = ly.get();
        pg_axis_lock_init(&firstX);
        pg_axis_lock_init(&firstY);
    }
    ~Pair() {
        if (frames == 0) return;
        std::printf("[ reached  ] %s: %d frames, both locked on %d, %d drops, %d sharp, %d overlay, %d suspect; "
                    "x %s; y %s\n",
                    last.c_str(), frames, lockedAt, drops, sharpFrames, overlayFrames, suspectFrames,
                    describe(c->x.lock).c_str(), describe(c->y.lock).c_str());
    }
    Pair(const Pair&) = delete;
    Pair& operator=(const Pair&) = delete;

    void turned(bool t) {
        cpp.setTurned(t);
        pg_tracker_set_turned(c.get(), t ? 1 : 0);
    }

    void reset() {
        cpp.reset();
        pg_tracker_reset(c.get());
    }

    // One frame through both. Returns false (with the failure reported) at the first difference, and
    // from then on.
    bool push(const Frame& f, int64_t now, const std::string& where) {
        if (diverged) return false;
        const int failuresBefore = ::testing::failures();
        last = where;
        Profiles p = profilesOf(f);
        // Pass A's CPU copy: the same profiles and raw lines from the same pixels.
        pg_tuning tun;
        pg_tuning_default(&tun);
        EXPECT_TRUE(pg_compute_profiles(f.rgba.data(), static_cast<size_t>(f.w) * 4, 0, 0, f.w, f.h, &tun,
                                        px.get(), py.get(), PG_EXACT_LINES))
                << where;
        EXPECT_TRUE(same(p.x, *px)) << where << ": horizontal profile differs";
        EXPECT_TRUE(same(p.y, *py)) << where << ": vertical profile differs";
        const bool withLines = !onlyAsked || askedBefore != 0;
        if (readback) {
            const int lines = withLines ? kExactLines : 0;
            const size_t rowTexels = static_cast<size_t>(std::max(f.w, f.h)) + 3;
            const size_t rowBytes = rowTexels * 4 * sizeof(uint16_t);
            const std::vector<uint16_t> image = passAImage(p, lines, rowTexels);
            EXPECT_TRUE(unpackProfiles(image.data(), rowBytes, f.w, f.h, &p.x, &p.y, lines)) << where;
            EXPECT_TRUE(pg_unpack_profiles(image.data(), rowBytes, f.w, f.h, px.get(), py.get(), lines)) << where;
            EXPECT_TRUE(same(p.x, *px) && same(p.y, *py)) << where << ": unpacked profiles differ";
        } else {
            if (!withLines) {
                p.x.lines.clear();
                p.y.lines.clear();
            }
            toC(p.x, px.get());
            toC(p.y, py.get());
        }
        // The estimator alone, on each axis's measured span.
        const Tuning t;
        for (int axis = 0; axis < 2; axis++) {
            const AxisProfile& a = axis == 0 ? p.x : p.y;
            const pg_profile* b = axis == 0 ? px.get() : py.get();
            const Span s = findSpan(a, t);
            const pg_span cs = pg_find_span(b, &tun);
            EXPECT_TRUE(same(s, cs)) << where << ": span differs on axis " << axis;
            EXPECT_TRUE(same(mirrorSpan(s, a.size()), pg_mirror_span(cs, b->n)))
                    << where << ": mirrored span differs on axis " << axis;
            EXPECT_EQ(hasEvidence(a, s, t), pg_has_evidence(b, cs, &tun) != 0)
                    << where << ": evidence differs on axis " << axis;
            for (bool fine : {true, false}) {
                const AxisFrame e = estimate(a, s, t, fine);
                pg_axis_frame ce;
                pg_estimate(b, cs, &tun, fine ? 1 : 0, ws.get(), &ce);
                EXPECT_TRUE(same(e, ce)) << where << ": estimate differs on axis " << axis << " fine " << fine
                                         << " (C++ " << static_cast<int>(e.evidence) << " s=" << e.grid.s
                                         << ", C " << static_cast<int>(ce.evidence) << " s=" << ce.grid.s << ")";
            }
        }
        if (onlyAsked) p.x.asked = p.y.asked = px->asked = py->asked = askedBefore;
        const bool changed = cpp.push(p.x, p.y, now);
        const bool cchanged = pg_tracker_push(c.get(), px.get(), py.get(), now) != 0;
        frames++;
        bool ok = true;
        if (changed != cchanged) ok = false;
        if (!same(cpp.horizontal(), c->x.lock) || !same(cpp.vertical(), c->y.lock)) ok = false;
        if (!same(cpp.horizontalTracker().lastFrame(), c->x.frame) ||
            !same(cpp.verticalTracker().lastFrame(), c->y.frame))
            ok = false;
        if (cpp.horizontalTracker().distinctFrames() != c->x.distinct ||
            cpp.verticalTracker().distinctFrames() != c->y.distinct)
            ok = false;
        if (cpp.horizontalTracker().phaseHistory() != static_cast<size_t>(c->x.phase_count) ||
            cpp.verticalTracker().phaseHistory() != static_cast<size_t>(c->y.phase_count))
            ok = false;
        // nano-144 builds 49 and 50: the notification in a bar and the suspicion verifyLock follows.
        if (cpp.horizontalTracker().overlay() != (c->x.overlay != 0) ||
            cpp.verticalTracker().overlay() != (c->y.overlay != 0) ||
            cpp.horizontalTracker().suspect() != (c->x.suspect != 0) ||
            cpp.verticalTracker().suspect() != (c->y.suspect != 0))
            ok = false;
        for (const AxisLock* l : {&cpp.horizontal(), &cpp.vertical()})
            if (l->locked && l->grid.type == GridType::Sharp) {
                sharpFrames++;
                break;
            }
        overlayFrames += cpp.horizontalTracker().overlay() || cpp.verticalTracker().overlay();
        suspectFrames += (cpp.horizontal().locked && cpp.horizontalTracker().suspect()) ||
                         (cpp.vertical().locked && cpp.verticalTracker().suspect());
        if (cpp.horizontalTracker().wantsLines() != pg_axis_tracker_wants_lines(&c->x) ||
            cpp.verticalTracker().wantsLines() != pg_axis_tracker_wants_lines(&c->y) ||
            cpp.wantsLines() != pg_tracker_wants_lines(c.get()))
            ok = false;
        askedBefore = asked;
        asked = cpp.wantsLines();
        EXPECT_TRUE(ok) << where << ": trackers differ: C++ x " << describe(cpp.horizontal()) << " y "
                        << describe(cpp.vertical()) << "; C x " << describe(c->x.lock) << " y "
                        << describe(c->y.lock);
        const char* const dx = stateDiff(cpp.horizontalTracker(), c->x);
        const char* const dy = stateDiff(cpp.verticalTracker(), c->y);
        EXPECT_TRUE(dx == nullptr) << where << ": the horizontal trackers' state differs: " << dx;
        EXPECT_TRUE(dy == nullptr) << where << ": the vertical trackers' state differs: " << dy;
        const bool nowX = c->x.lock.locked != 0, nowY = c->y.lock.locked != 0;
        drops += (lockedX && !nowX) + (lockedY && !nowY);
        lockedX = nowX;
        lockedY = nowY;
        if (lockedAt == 0 && nowX && nowY) {
            lockedAt = frames;
            firstX = c->x.lock;
            firstY = c->y.lock;
        }
        diverged = ::testing::failures() != failuresBefore;
        return !diverged;
    }
};

// The port's lock is on this grid.
void expectGrid(const pg_axis_lock& l, int n, double s, double origin, const std::string& where,
                double originTolerance = 0.05) {
    EXPECT_TRUE(l.locked && l.grid.n == n && std::abs(l.grid.s - s) <= 1e-3 &&
                std::abs(l.grid.origin - origin) <= originTolerance)
            << where << ": expected " << n << " pixels of " << s << " from " << origin << ", got " << describe(l);
}

// Both axes locked by frame `frame`.
void expectLockedBy(const Pair& p, int frame) {
    EXPECT_TRUE(p.lockedAt > 0 && p.lockedAt <= frame)
            << p.last << ": both axes locked on frame " << p.lockedAt << " (0: never), expected by " << frame;
}

// Both of the port's locks are nw x nh pixels.
bool locksAre(const Pair& p, int nw, int nh) {
    return p.c->x.lock.locked && p.c->x.lock.grid.n == nw && p.c->y.lock.locked && p.c->y.lock.grid.n == nh;
}

// Both of the port's locks are on the grid of a picture of nw x nh pixels drawn at vx, vy, vw x vh, and
// were made by frame `by`.
void expectPicture(const Pair& p, int nw, int nh, double vx, double vy, double vw, double vh, int by,
                   double originTolerance = 0.05) {
    if (p.diverged) return;
    expectLockedBy(p, by);
    expectGrid(p.c->x.lock, nw, vw / nw, vx, p.last + " x", originTolerance);
    expectGrid(p.c->y.lock, nh, vh / nh, vy, p.last + " y", originTolerance);
}

// Pushes `count` frames of a game, each `repeat` times (30 and 20 fps games), from `seed`.
bool run(Pair& pair, const Game& g, uint32_t seed, int count, int repeat, int64_t* now, const std::string& name) {
    for (int i = 0; i < count; i++) {
        const Frame f = g.frame(seed + i);
        for (int r = 0; r < repeat; r++) {
            *now += kFrameNs;
            if (!pair.push(f, *now, name + " frame " + std::to_string(i) + "." + std::to_string(r))) return false;
        }
    }
    return true;
}

// --- The cases -----------------------------------------------------------------------------------

TEST(PixelGridParity, EveryScaleAndMethod) {
    struct Size2 {
        int w, h;
    };
    const Size2 sizes[] = {{320, 240}, {256, 224}, {320, 224}, {384, 224}, {160, 144},
                            {240, 160}, {90, 68},   {450, 338}, {640, 480}, {512, 448}};
    // The frame both axes were locked on the picture's grid by, size by size. kRows: only the rows
    // lock. kOpen: 90x68 prescaled locks neither axis, and three cases lock a wrong grid (WrongGrids).
    const int kRows = -1, kOpen = 0;
    struct Method {
        Scale scale;
        int by[10];
    };
    const Method methods[] = {
            {Scale::Bilinear, {2, 2, 2, 2, 2, 2, kRows, 2, 2, 3}},
            {Scale::Nearest, {2, 2, 2, 2, 2, 2, 2, 2, 2, 2}},
            {Scale::Sharp, {2, 2, 2, 5, 2, 2, 2, kRows, 3, 3}},
            {Scale::SharpSmooth, {2, 2, 2, kOpen, 2, 2, 2, 3, 2, 3}},
            {Scale::Prescale, {3, 3, 3, 3, kOpen, kOpen, kOpen, 3, 2, 2}},
    };
    for (const Method& method : methods) {
        const Scale m = method.scale;
        for (int k = 0; k < 10; k++) {
            const Size2& n = sizes[k];
            const int by = method.by[k];
            Pair pair;
            int64_t now = 0;
            const std::string label = std::string(name(m)) + " " + std::to_string(n.w) + "x" + std::to_string(n.h);
            if (!run(pair, game(n.w, n.h, m), 100 + n.w, 6, 1, &now, label)) continue;
            if (by > 0) expectPicture(pair, n.w, n.h, 0, 90, 720, 540, by);
            if (by == kRows) expectGrid(pair.c->y.lock, n.h, 540.0 / n.h, 90.0, label + " y");
        }
    }
}

TEST(PixelGridParity, ContentKinds) {
    for (Scale m : {Scale::Bilinear, Scale::Nearest}) {
        Game g = game(320, 240, m);
        g.art = textArt;
        Pair a;
        int64_t now = 0;
        run(a, g, 300, 5, 1, &now, "text");
        expectPicture(a, 320, 240, 0, 90, 720, 540, 2);
        g.art = gradientArt;
        Pair b;
        now = 0;
        run(b, g, 400, 5, 1, &now, "gradient");
        expectPicture(b, 320, 240, 0, 90, 720, 540, 2);
        Game blocky = game(320, 240, m);
        blocky.block = 2;
        Pair c;
        now = 0;
        run(c, blocky, 500, 5, 1, &now, "blocky");
        // Blocks of 2x2 pixels look like a picture of 160x120 (as in Android's
        // BlockyFramesReportTheirApparentGrid); bilinear ones reach no lock.
        if (m == Scale::Nearest) expectPicture(c, 160, 120, 0, 90, 720, 540, 2);
    }
}

TEST(PixelGridParity, RepeatedFrames) {
    for (int repeat : {2, 3}) {
        Pair pair;
        int64_t now = 0;
        run(pair, game(256, 224, Scale::Bilinear), 600, 6, repeat, &now, "repeat " + std::to_string(repeat));
        expectPicture(pair, 256, 224, 0, 90, 720, 540, 2);
    }
    // A static screen: one frame shown many times.
    Pair still;
    int64_t now = 0;
    run(still, game(320, 240, Scale::Nearest), 650, 1, 8, &now, "still");
    expectPicture(still, 320, 240, 0, 90, 720, 540, 2);
}

TEST(PixelGridParity, PicturesThatMoveOrChange) {
    Pair pair;
    int64_t now = 0;
    run(pair, game(320, 240, Scale::Bilinear), 700, 5, 1, &now, "4:3");
    expectPicture(pair, 320, 240, 0, 90, 720, 540, 2);
    run(pair, game(320, 240, Scale::Bilinear, 640, 480), 720, 5, 1, &now, "shrunk");
    expectPicture(pair, 320, 240, 40, 120, 640, 480, 2);
    run(pair, game(256, 224, Scale::Bilinear, 640, 560), 740, 5, 1, &now, "new spacing");
    expectPicture(pair, 256, 224, 40, 80, 640, 560, 2, 0.1);
    run(pair, game(640, 480, Scale::Bilinear), 760, 5, 1, &now, "high resolution");
    expectPicture(pair, 640, 480, 0, 90, 720, 540, 2);
    run(pair, game(320, 240, Scale::Nearest), 780, 5, 1, &now, "back to nearest");
    expectPicture(pair, 320, 240, 0, 90, 720, 540, 2);
    pair.reset();
    run(pair, game(320, 240, Scale::Sharp), 800, 4, 1, &now, "after reset");
    expectPicture(pair, 320, 240, 0, 90, 720, 540, 2);
}

TEST(PixelGridParity, NoGrid) {
    Pair pair;
    int64_t now = 0;
    for (int i = 0; i < 6; i++) {
        Frame f = blank(720, 720);
        drawPhoto(f, 900 + i, 0, 90, 720, 540);
        now += kFrameNs;
        if (!pair.push(f, now, "photo " + std::to_string(i))) break;
        // (Android's PhotosAndNoiseNeverLock, its seed 9.)
        EXPECT_FALSE(pair.c->x.lock.locked || pair.c->y.lock.locked) << "photo " << i;
    }
    for (int i = 0; i < 4; i++) {
        Frame f = blank(720, 720);
        drawNoise(f, 950 + i, 0, 90, 720, 540);
        now += kFrameNs;
        if (!pair.push(f, now, "noise " + std::to_string(i))) break;
    }
    for (int i = 0; i < 4; i++) {
        Frame f = blank(720, 720);
        drawMenu(f, 970 + i, 0, 0, 720, 720);
        now += kFrameNs;
        if (!pair.push(f, now, "menu " + std::to_string(i))) break;
    }
    // A small menu over a locked game, then an empty frame.
    const Game g = game(320, 240, Scale::Bilinear);
    for (int i = 0; i < 6; i++) {
        Frame f = g.frame(990 + i);
        if (i >= 3) drawMenu(f, 995 + i, 200, 300, 240, 96);
        now += kFrameNs;
        if (!pair.push(f, now, "overlay " + std::to_string(i))) break;
    }
    now += kFrameNs;
    pair.push(blank(720, 720), now, "empty");
    // The rows end on 299 of 1.8, not 240 of 2.25: MenuDuringTheLock has the case at length.
    if (!pair.diverged) expectGrid(pair.c->x.lock, 320, 2.25, 0.0, "empty x");
    // Noise and a full-screen menu from the first frame (PhotosAndNoiseNeverLock, FullScreenMenuDoesNotLock).
    for (bool menu : {false, true}) {
        Pair fresh;
        now = 0;
        for (int i = 0; i < 4; i++) {
            Frame f = blank(720, 720);
            if (menu)
                drawMenu(f, 900 + i, 0, 0, 720, 720);
            else
                drawNoise(f, 900 + i, 0, 90, 720, 540);
            now += kFrameNs;
            const std::string label = (menu ? "only a menu " : "only noise ") + std::to_string(i);
            if (!fresh.push(f, now, label)) break;
            EXPECT_FALSE(fresh.c->x.lock.locked || fresh.c->y.lock.locked) << label;
        }
    }
}

TEST(PixelGridParity, ColouredBarsAndSoftRows) {
    Pair pair;
    int64_t now = 0;
    for (int i = 0; i < 5; i++) {
        Frame f = blank(720, 720, Rgb{0.3f, 0.3f, 0.5f});
        draw(f, pixelArt(256, 224, 1000 + i), Scale::Bilinear, 40, 90, 640, 540);
        now += kFrameNs;
        if (!pair.push(f, now, "coloured bars " + std::to_string(i))) break;
    }
    expectPicture(pair, 256, 224, 40, 90, 640, 540, 2, 0.1);
    Pair soft;
    now = 0;
    const Game sonic = game(320, 224, Scale::Sharp);
    for (int i = 0; i < 6; i++) {
        now += kFrameNs;
        if (!soft.push(blurRows(sonic.frame(1100 + i), 0.04), now, "soft rows " + std::to_string(i))) break;
    }
    expectPicture(soft, 320, 224, 0, 90, 720, 540, 3);
    Pair softer;
    now = 0;
    const Game bil = game(256, 224, Scale::Bilinear);
    for (int i = 0; i < 6; i++) {
        now += kFrameNs;
        if (!softer.push(blurColumns(bil.frame(1200 + i), 0.08), now, "soft columns " + std::to_string(i))) break;
    }
    expectPicture(softer, 256, 224, 0, 90, 720, 540, 2);
}

// (Expected as in Android's BobNeverLocksVertically and BobOnATurnedBufferWatchesTexelX.)
TEST(PixelGridParity, BobAndTurnedBuffers) {
    Pair pair;
    int64_t now = 0;
    for (int i = 0; i < 16; i++) {
        now += kFrameNs;
        if (!pair.push(bobField(2000 + i, i & 1), now, "bob " + std::to_string(i))) break;
        EXPECT_FALSE(pair.c->y.lock.locked) << "bob " << i;
    }
    EXPECT_TRUE(pair.diverged || (pair.c->y.lock.bob && pair.c->x.lock.locked)) << "after 16 fields";
    const Game progressive = game(320, 240, Scale::Bilinear);
    for (int i = 0; i < 6; i++) {
        now += kFrameNs;
        if (!pair.push(progressive.frame(2100 + i), now, "progressive " + std::to_string(i))) break;
        EXPECT_FALSE(pair.c->y.lock.locked) << "progressive " << i;
    }
    // The hold ends on the nanosecond it was given, not before.
    const int64_t until = pair.c->y.bob_until;
    EXPECT_GT(until, now);
    if (pair.push(progressive.frame(2150), until - 1, "the hold's last nanosecond"))
        EXPECT_TRUE(pair.c->y.lock.bob) << "a nanosecond before the hold ends";
    if (pair.push(progressive.frame(2151), until, "the hold's end"))
        EXPECT_FALSE(pair.c->y.lock.bob) << "at the hold's end";
    now = until;
    run(pair, progressive, 2200, 4, 1, &now, "after the hold");
    expectPicture(pair, 320, 240, 0, 90, 720, 540, 24);

    Pair turned;
    turned.turned(true);
    now = 0;
    for (int i = 0; i < 16; i++) {
        now += kFrameNs;
        if (!turned.push(transposed(bobField(2000 + i, i & 1)), now, "turned bob " + std::to_string(i))) break;
        EXPECT_FALSE(turned.c->x.lock.locked) << "turned bob " << i;
    }
    EXPECT_TRUE(turned.diverged ||
                (turned.c->x.lock.bob && turned.c->y.lock.locked && turned.c->y.lock.grid.n == 320))
            << "after 16 turned fields";
    turned.turned(false);
    run(turned, progressive, 2400, 4, 1, &now, "turned back");
    expectPicture(turned, 320, 240, 0, 90, 720, 540, 18);
}

// --- Grids under 1.5 texels per pixel (nano-144 3ba12d96) ----------------------------------------

TEST(PixelGridParity, FineGrids) {
    struct Size2 {
        int w, h;
    };
    // PS2 and GameCube 640 and 512 wide, PS1 hi-res 576, 480-line pictures woven.
    const Size2 sizes[] = {{640, 480}, {576, 480}, {512, 448}, {512, 480}, {512, 224}};
    for (Scale m : {Scale::Bilinear, Scale::Nearest}) {
        for (const Size2& n : sizes) {
            Pair pair;
            int64_t now = 0;
            const std::string label = std::string("fine ") + name(m) + " " + std::to_string(n.w) + "x" +
                                      std::to_string(n.h);
            for (int i = 0; i < 6; i++) {
                Frame f = blank(720, 720);
                draw(f, pixelArt(n.w, n.h, 450 + n.w + i), m, 0, 90, 720, 540);
                now += kFrameNs;
                if (!pair.push(f, now, label + " frame " + std::to_string(i))) break;
            }
            if (n.h == 224) {  // (512x224 isn't among Android's cases)
                expectPicture(pair, 512, 224, 0, 90, 720, 540, m == Scale::Bilinear ? 3 : 2);
                continue;
            }
            if (pair.diverged) continue;
            // Android's FineGridsLock.
            expectLockedBy(pair, 3);
            expectGrid(pair.firstX, n.w, 720.0 / n.w, 0.0, label + " x");
            expectGrid(pair.firstY, n.h, 540.0 / n.h, 90.0, label + " y");
            EXPECT_EQ(pair.firstX.grid.type, toC(typeOf(m))) << label;
        }
    }
    // Past an overlay across one of the raw lines.
    Pair overlay;
    int64_t now = 0;
    for (int i = 0; i < 4; i++) {
        Frame f = blank(720, 720);
        draw(f, pixelArt(512, 448, 700 + i), Scale::Bilinear, 0, 90, 720, 540);
        drawMenu(f, 900 + i, 560, exactLine(1, kExactLines, 720) - 8, 140, 16);
        now += kFrameNs;
        if (!overlay.push(f, now, "fine overlay " + std::to_string(i))) break;
        // Android's FineGridLocksPastAnOverlay.
        if (i == 2)
            EXPECT_TRUE(overlay.c->x.lock.locked && overlay.c->x.lock.grid.n == 512) << describe(overlay.c->x.lock);
    }
}

TEST(PixelGridParity, SmoothContentAndFineHolds) {
    // Smooth content fits any fine grid: no lock, the tries spaced out (the raw lines only when asked).
    Pair smooth;
    smooth.onlyAsked = true;
    int64_t now = 0;
    for (int i = 0; i < 48; i++) {
        Frame f = blank(720, 720);
        drawPhoto(f, 7500 + i, 0, 90, 720, 540, 0.0);
        now += kFrameNs;
        if (!smooth.push(f, now, "smooth " + std::to_string(i))) break;
    }
    // A fine lock holds through smooth frames and drops for another grid (Android's FineLockHoldsAndDrops).
    Pair hold;
    now = 0;
    for (int i = 0; i < 3; i++) {
        Frame f = blank(720, 720);
        draw(f, pixelArt(512, 448, 800 + i), Scale::Bilinear, 0, 90, 720, 540);
        now += kFrameNs;
        if (!hold.push(f, now, "fine hold " + std::to_string(i))) return;
    }
    EXPECT_TRUE(hold.c->x.lock.locked) << "fine hold";
    for (int i = 0; i < 4; i++) {
        Frame f = blank(720, 720);
        drawPhoto(f, 810 + i, 0, 90, 720, 540, 0.0);
        now += kFrameNs;
        if (!hold.push(f, now, "fine hold smooth " + std::to_string(i))) return;
        EXPECT_TRUE(hold.c->x.lock.locked) << "fine hold smooth " << i;
    }
    for (int i = 0; i < 4; i++) {
        Frame f = blank(720, 720);
        draw(f, pixelArt(640, 448, 820 + i), Scale::Bilinear, 0, 90, 720, 540);
        now += kFrameNs;
        if (!hold.push(f, now, "fine change " + std::to_string(i))) return;
    }
    EXPECT_TRUE(hold.c->x.lock.locked && hold.c->x.lock.grid.n == 640) << describe(hold.c->x.lock);
    expectPicture(hold, 640, 448, 0, 90, 720, 540, 3);
    // A coarse game with the lines only when asked: it stops asking once locked (RawLinesOnlyWhenWanted).
    Pair coarse;
    coarse.onlyAsked = true;
    now = 0;
    const Game g = game(320, 224, Scale::Bilinear);
    if (!run(coarse, g, 7000, 6, 1, &now, "coarse asked")) return;
    EXPECT_TRUE(coarse.c->x.lock.locked && coarse.c->y.lock.locked) << "coarse asked";
    run(coarse, g, 7006, 6, 1, &now, "coarse asked, locked");
    expectPicture(coarse, 320, 224, 0, 90, 720, 540, 2);
}

// Pass A's readback is RGBA halves, which each copy unpacks itself: the only way profiles reach either
// tracker on a device.
TEST(PixelGridParity, ReadBackThroughHalves) {
    for (Scale m : {Scale::Bilinear, Scale::Nearest, Scale::Sharp}) {
        Pair pair;
        pair.readback = true;
        int64_t now = 0;
        const std::string label = std::string("halves ") + name(m);
        if (!run(pair, game(320, 224, m), 8320, 3, 1, &now, label)) continue;
        // Android's LocksThroughHalfPrecisionProfiles.
        EXPECT_TRUE(pair.c->x.lock.locked) << label;
        expectPicture(pair, 320, 224, 0, 90, 720, 540, 2);
    }
    // A fine grid, whose raw lines come through the halves too, and only when asked for.
    Pair fine;
    fine.readback = true;
    fine.onlyAsked = true;
    int64_t now = 0;
    run(fine, game(512, 448, Scale::Bilinear), 7200, 8, 1, &now, "halves, fine");
    expectPicture(fine, 512, 448, 0, 90, 720, 540, 3);
}

// Every kind of half, infinite, not a number and negative ones too, in every place of a small readback
// with padded rows, and what is refused.
TEST(PixelGridParity, UnpackProfilesEdges) {
    CBuffer<pg_profile> px{cAlloc<pg_profile>()};
    CBuffer<pg_profile> py{cAlloc<pg_profile>()};
    CBuffer<float> lx{cAllocN<float>(PG_LINES_LEN)};
    CBuffer<float> ly{cAllocN<float>(PG_LINES_LEN)};
    px->lines = lx.get();
    py->lines = ly.get();
    const uint16_t values[] = {0x0000, 0x8000, 0x0001, 0x03ff, 0x0400, 0x3555, 0x3c00,
                               0xbc00, 0x7bff, 0xfbff, 0x7c00, 0xfc00, 0x7e00, 0xfe00};
    const size_t kinds = sizeof(values) / sizeof(values[0]);
    struct Size2 {
        int w, h;
    };
    for (const Size2& n : {Size2{23, 9}, Size2{9, 23}, Size2{PG_MAX_LEN, 3}})
        for (int lines : {0, 2, kExactLines}) {
            const std::string label = std::to_string(n.w) + "x" + std::to_string(n.h) + " with " +
                                      std::to_string(lines) + " lines";
            const size_t rowTexels = static_cast<size_t>(std::max(n.w, n.h)) + 5;
            const size_t rowBytes = rowTexels * 4 * sizeof(uint16_t);
            std::vector<uint16_t> image((4 + 2 * static_cast<size_t>(lines)) * rowTexels * 4);
            for (size_t i = 0; i < image.size(); i++) image[i] = values[(i + i / kinds) % kinds];
            AxisProfile x, y;
            EXPECT_TRUE(unpackProfiles(image.data(), rowBytes, n.w, n.h, &x, &y, lines)) << label;
            EXPECT_TRUE(pg_unpack_profiles(image.data(), rowBytes, n.w, n.h, px.get(), py.get(), lines)) << label;
            EXPECT_TRUE(same(x, *px) && same(y, *py)) << label;
            for (int j = 0; j < px->n; j++)
                EXPECT_TRUE(std::isfinite(px->e[j]) && px->e[j] >= 0.f && std::isfinite(px->max_b[j]) &&
                            px->max_b[j] >= 0.f)
                        << label << " index " << j;
        }
    const std::vector<uint16_t> image((4 + 2 * 9) * 32 * 4, 0x3c00);
    const size_t rowBytes = 32 * 4 * sizeof(uint16_t);
    struct Refused {
        const char* what;
        const uint16_t* data;
        size_t rowBytes;
        int w, h, lines;
    };
    const Refused refused[] = {
            {"no image", nullptr, rowBytes, 16, 8, 0},
            {"rows too short for the width", image.data(), 15 * 4 * sizeof(uint16_t), 16, 8, 0},
            {"rows too short for the height", image.data(), 15 * 4 * sizeof(uint16_t), 8, 16, 0},
            {"no width", image.data(), rowBytes, 0, 8, 0},
            {"no height", image.data(), rowBytes, 16, 0, 0},
            {"fewer than no lines", image.data(), rowBytes, 16, 8, -1},
    };
    for (const Refused& r : refused) {
        AxisProfile x, y;
        EXPECT_FALSE(unpackProfiles(r.data, r.rowBytes, r.w, r.h, &x, &y, r.lines)) << r.what;
        EXPECT_FALSE(pg_unpack_profiles(r.data, r.rowBytes, r.w, r.h, px.get(), py.get(), r.lines)) << r.what;
    }
    // The port's own limits: its arrays are fixed.
    EXPECT_FALSE(pg_unpack_profiles(image.data(), rowBytes, 16, 8, px.get(), py.get(), PG_EXACT_LINES + 1));
    EXPECT_FALSE(pg_unpack_profiles(image.data(), static_cast<size_t>(PG_MAX_LEN + 1) * 8, PG_MAX_LEN + 1, 8, px.get(),
                                    py.get(), 0));
    py->lines = nullptr;
    EXPECT_FALSE(pg_unpack_profiles(image.data(), rowBytes, 16, 8, px.get(), py.get(), 2));
    EXPECT_TRUE(pg_unpack_profiles(image.data(), rowBytes, 16, 8, px.get(), py.get(), 0));
}

// A region of a wider image (its rows padded, its first texel not the image's), fewer raw lines than
// Pass A reads, and one axis alone.
TEST(PixelGridParity, ProfilesOfARegion) {
    CBuffer<pg_profile> px{cAlloc<pg_profile>()};
    CBuffer<pg_profile> py{cAlloc<pg_profile>()};
    CBuffer<float> lx{cAllocN<float>(PG_LINES_LEN)};
    CBuffer<float> ly{cAllocN<float>(PG_LINES_LEN)};
    px->lines = lx.get();
    py->lines = ly.get();
    pg_tuning tun;
    pg_tuning_default(&tun);
    Frame f = blank(96, 80);
    drawNoise(f, 1, 0, 0, 96, 80);
    const int left = 7, top = 5, w = 60, h = 50;
    Frame cut = blank(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            cut.set(x, y, Rgb{f.get(left + x, top + y, 0), f.get(left + x, top + y, 1), f.get(left + x, top + y, 2)});
    for (int lines : {0, 2, kExactLines}) {
        AxisProfile x, y;
        computeProfiles(f.rgba.data(), 96 * 4, left, top, w, h, Tuning(), &x, &y, lines);
        EXPECT_TRUE(pg_compute_profiles(f.rgba.data(), 96 * 4, left, top, w, h, &tun, px.get(), py.get(), lines));
        EXPECT_TRUE(same(x, *px) && same(y, *py)) << lines << " lines";
        // The region alone gives the same.
        EXPECT_TRUE(pg_compute_profiles(cut.rgba.data(), static_cast<size_t>(w) * 4, 0, 0, w, h, &tun, px.get(),
                                        py.get(), lines));
        EXPECT_TRUE(same(x, *px) && same(y, *py)) << lines << " lines, cut out";
        px->n = py->n = 0;
        EXPECT_TRUE(pg_compute_profiles(f.rgba.data(), 96 * 4, left, top, w, h, &tun, nullptr, py.get(), lines));
        EXPECT_TRUE(same(y, *py)) << lines << " lines, the vertical axis alone";
        EXPECT_TRUE(pg_compute_profiles(f.rgba.data(), 96 * 4, left, top, w, h, &tun, px.get(), nullptr, lines));
        EXPECT_TRUE(same(x, *px)) << lines << " lines, the horizontal axis alone";
    }
}

// Axes as long as wide screens' and up to the port's longest, in frames a few rows high: the spectrum,
// the events and the exact fits at the ends of its fixed arrays.
TEST(PixelGridParity, LongAxes) {
    struct Case {
        int fw, nw, nh;
    };
    for (const Case& c : {Case{PG_MAX_LEN, 1024, 16}, Case{PG_MAX_LEN, 3072, 48}, Case{2560, 1920, 48}}) {
        Pair pair;
        int64_t now = 0;
        const std::string label = "long axis " + std::to_string(c.nw) + " on " + std::to_string(c.fw);
        for (int i = 0; i < 3; i++) {
            Frame f = blank(c.fw, 64);
            draw(f, pixelArt(c.nw, c.nh, 9500 + i), Scale::Bilinear, 0, 0, c.fw, 64);
            now += kFrameNs;
            if (!pair.push(f, now, label + " frame " + std::to_string(i))) break;
        }
        // The two at 4/3 have too few rows to lock those; FourThirds has whole pictures.
        if (c.nw == 1024) expectPicture(pair, c.nw, c.nh, 0, 0, c.fw, 64, 2);
        else if (!pair.diverged) expectGrid(pair.c->x.lock, c.nw, 4.0 / 3, 0.0, label + " x");
    }
}

// --- nano-144 builds 49 and 50: sharp grids, fractions, the snap-back and verifyLock ---------------

// Pushes `count` frames made by `frame` (each made after the one before it was pushed, so it may read
// the trackers' state), from *now on, one frame time apart.
bool runFrames(Pair& pair, const std::function<Frame(int)>& frame, int count, int64_t* now, const std::string& name) {
    for (int i = 0; i < count; i++) {
        *now += kFrameNs;
        if (!pair.push(frame(i), *now, name + " frame " + std::to_string(i))) return false;
    }
    return true;
}

// Sharp bilinear under 2 texels per pixel, as area coverage, PPSSPP's smoothstep and PCSX2's prescale
// (Android's SharpBilinearLocks): the exact fit's sharp round.
TEST(PixelGridParity, SharpGrids) {
    struct Case {
        int nw, nh;
        double vw, vh;
    };
    int sharp = 0;
    for (const Case c : {Case{512, 448, 720, 540}, Case{480, 272, 720, 408}, Case{320, 240, 720, 540}}) {
        for (Scale m : {Scale::Sharp, Scale::SharpSmooth, Scale::Prescale}) {
            const std::string label = std::string("sharp grid ") + name(m) + " " + std::to_string(c.nw) + "x" +
                                      std::to_string(c.nh);
            const double vx = (720 - c.vw) / 2, vy = (720 - c.vh) / 2;
            Pair pair;
            int64_t now = 0;
            runFrames(pair, [&](int i) {
                Frame f = blank(720, 720);
                draw(f, pixelArt(c.nw, c.nh, 8400 + c.nw + i), m, vx, vy, c.vw, c.vh);
                return f;
            }, 5, &now, label);
            sharp += pair.sharpFrames;
            if (pair.diverged) continue;
            // Android's SharpBilinearLocks.
            expectLockedBy(pair, 4);
            expectGrid(pair.firstX, c.nw, c.vw / c.nw, vx, label + " x");
            expectGrid(pair.firstY, c.nh, c.vh / c.nh, vy, label + " y");
            EXPECT_TRUE(c.vw / c.nw >= 2.0 || pair.firstX.grid.type == PG_SHARP) << label << " x";
            EXPECT_TRUE(c.vh / c.nh >= 2.0 || pair.firstY.grid.type == PG_SHARP) << label << " y";
        }
    }
    EXPECT_GT(sharp, 0);
}

// Android's FineGridLocksPastAFlatPart, FineLockHoldsWithTextOnTwoLines and
// FineLockDropsWhenTheOtherLinesShowNothing, on the same frames.
TEST(PixelGridParity, FlatPartsAndSpoiledLines) {
    for (Scale m : {Scale::Bilinear, Scale::Sharp}) {
        for (auto [x0, x1] : {std::pair{380, 512}, std::pair{130, 260}}) {
            Pair flat;
            int64_t now = 0;
            const std::string label = std::string("flat part ") + name(m) + " from " + std::to_string(x0);
            const int from = x0, to = x1;
            if (!runFrames(flat, [&](int i) {
                Frame f = blank(720, 720);
                draw(f, flatColumns(pixelArt(512, 448, 8900 + i), from, to), m, 0, 90, 720, 540);
                return f;
            }, 5, &now, label)) continue;
            expectGrid(flat.c->x.lock, 512, 720.0 / 512, 0.0, label, 0.05);
        }
        Pair text;
        int64_t now = 0;
        for (int i = 0; i < 14; i++) {
            Frame f = blank(720, 720);
            draw(f, calmLeft(pixelArt(512, 448, 9000 + i)), m, 0, 90, 720, 540);
            if (i >= 4) drawMenu(f, 900 + i, 20, 300, 130, 12);
            now += kFrameNs;
            const std::string label = std::string("text on two lines ") + name(m) + " " + std::to_string(i);
            if (!text.push(f, now, label)) break;
            if (i >= 3)
                EXPECT_TRUE(text.c->y.lock.locked && text.c->y.lock.grid.n == 448) << label << " " << describe(text.c->y.lock);
        }
        Pair other;
        now = 0;
        const std::string label = std::string("another grid on two lines ") + name(m);
        const bool same = runFrames(other, [&](int i) {
            Frame f = blank(720, 720);
            if (i < 4) {
                draw(f, pixelArt(512, 448, 9100 + i), m, 0, 90, 720, 540);
            } else {
                draw(f, pixelArt(512, 480, 9150 + i), m, 0, 90, 720, 540);
                drawPhoto(f, 9180 + i, 180, 90, 540, 540, 0.0);
            }
            return f;
        }, 9, &now, label);
        if (same) EXPECT_FALSE(other.c->y.lock.locked && other.c->y.lock.grid.n == 448) << label << " " << describe(other.c->y.lock);
    }
}

// 4/3 texels per pixel: the PSP's 480x272 across a 640x480 screen, and 540 lines on 720. The detail falls
// the same way on every fourth texel, so it alternates between columns like a bilinear grid of 2 and was
// locked as one (320 columns of 2 for the PSP's 480) until pair_alias() refused it.
TEST(PixelGridParity, FourThirds) {
    struct Case {
        const char* label;
        int fw, fh, nw, nh;
        double vy, vw, vh;
        uint32_t seed;
        int prescaledBy; // prescaled pictures lock their second axis later
    };
    const double pspRows = 272 * 640.0 / 480;
    for (const Case& c : {Case{"PSP on 640x480", 640, 480, 480, 272, (480 - pspRows) / 2, 640, pspRows, 9600, 10},
                          Case{"540 lines on 720", 720, 720, 540, 540, 0, 720, 720, 9700, 8}}) {
        for (Scale m : {Scale::Bilinear, Scale::Nearest, Scale::Sharp, Scale::SharpSmooth, Scale::Prescale}) {
            Pair pair;
            int64_t now = 0;
            runFrames(pair, [&](int i) {
                Frame f = blank(c.fw, c.fh);
                draw(f, pixelArt(c.nw, c.nh, c.seed + i), m, 0, c.vy, c.vw, c.vh);
                return f;
            }, 12, &now, std::string("4/3 ") + name(m) + " " + c.label);
            expectPicture(pair, c.nw, c.nh, 0, c.vy, c.vw, c.vh, m == Scale::Prescale ? c.prescaledBy : 3);
        }
    }
}

// A true bilinear grid of 2 still locks on the second frame, with what blurs the pairs that find it too: a
// picture its own renderer softened, a frame counter in its corner.
TEST(PixelGridParity, TrueTwos) {
    const auto softened = [](const Native& n) {
        Native r = n;
        for (int y = 0; y < n.h; y++)
            for (int x = 0; x < n.w; x++) {
                Rgb sum{0.f, 0.f, 0.f};
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        const Rgb& p = n.at(std::clamp(x + dx, 0, n.w - 1), std::clamp(y + dy, 0, n.h - 1));
                        const float w = (dx == 0 ? 0.5f : 0.25f) * (dy == 0 ? 0.5f : 0.25f);
                        sum.r += w * p.r;
                        sum.g += w * p.g;
                        sum.b += w * p.b;
                    }
                r.at(x, y) = sum;
            }
        return r;
    };
    const char* const kinds[] = {"plain", "softened", "with a counter"};
    for (int kind = 0; kind < 3; kind++) {
        Pair pair;
        int64_t now = 0;
        runFrames(pair, [&](int i) {
            const Native n = pixelArt(320, 240, 500 + i);
            Frame f = blank(640, 480);
            draw(f, kind == 1 ? softened(n) : n, Scale::Bilinear, 0, 0, 640, 480);
            if (kind == 2) drawMenu(f, 100 + i, 550, 4, 80, 20);
            return f;
        }, 6, &now, std::string("true 2 ") + kinds[kind]);
        expectPicture(pair, 320, 240, 0, 0, 640, 480, 2);
    }
}

// Pictures both copies lock on a grid that isn't theirs, and keep it: 60 frames each (12 different ones,
// shown in turn), so the "[ reached  ]" lines show that the lock lasts. The labels give the picture's
// own grid; nothing is expected of the locks until the detector is put right in both copies. What it
// reached when this was written, and why:
//  - 384 across 720 with a smoothstep ramp locks 336 of 2.1429, the alias of its 1.875.
//  - 160x144 and 240x160 prescaled twice lock rows of 1.3636 and 1.4211, the aliases of 3.75 and 3.375.
TEST(PixelGridParity, WrongGrids) {
    struct Case {
        const char* label;
        int fw, fh, nw, nh;
        double vx, vy, vw, vh;
        uint32_t seed;
        std::vector<Scale> scales;
    };
    const std::vector<Case> cases{
            {"384 across 720, true grid 384x224 of 1.875 and 2.4107 at 0 and 90", 720, 720, 384, 224, 0, 90, 720,
             540, 9800, {Scale::SharpSmooth}},
            {"160x144, true grid of 4.5 and 3.75 at 0 and 90", 720, 720, 160, 144, 0, 90, 720, 540, 9820,
             {Scale::Prescale}},
            {"240x160, true grid of 3 and 3.375 at 0 and 90", 720, 720, 240, 160, 0, 90, 720, 540, 9840,
             {Scale::Prescale}},
    };
    const int kinds = 12;
    for (const Case& c : cases) {
        for (Scale m : c.scales) {
            std::vector<Frame> shown;
            for (int i = 0; i < kinds; i++) {
                shown.push_back(blank(c.fw, c.fh));
                draw(shown.back(), pixelArt(c.nw, c.nh, c.seed + i), m, c.vx, c.vy, c.vw, c.vh);
            }
            Pair pair;
            int64_t now = 0;
            runFrames(pair, [&](int i) { return shown[i % kinds]; }, 60, &now,
                      std::string("wrong grid? ") + name(m) + " " + c.label);
        }
    }
}

// A full-screen menu, then a 320x240 bilinear game with a small menu over it, then the game alone. The
// menu hides the game's 2.25, so its alias 1.8 locks; that lock is checked again when the menu closes, as
// its coherence jumps, and the second clear frame puts the game's own grid in its place. A game whose own
// grid is 1.8 keeps it.
TEST(PixelGridParity, MenuDuringTheLock) {
    for (int nw : {320, 400}) {
        const int nh = nw * 3 / 4;
        const Game g = game(nw, nh, Scale::Bilinear);
        Pair pair;
        int64_t now = 0;
        const std::string label = "menu during the lock, " + std::to_string(nw) + "x" + std::to_string(nh) + ", ";
        const auto menu = [](int i) {
            Frame f = blank(720, 720);
            drawMenu(f, 9860 + i, 0, 0, 720, 720);
            return f;
        };
        const auto under = [&](int i) {
            Frame f = g.frame(9870 + i);
            drawMenu(f, 9890 + i, 200, 300, 240, 96);
            return f;
        };
        if (!runFrames(pair, menu, 4, &now, label + "full screen")) continue;
        if (!runFrames(pair, under, 12, &now, label + "over the game")) continue;
        if (!runFrames(pair, [&](int i) { return g.frame(9920 + i); }, 3, &now, label + "closed")) continue;
        expectGrid(pair.c->x.lock, nw, 720.0 / nw, 0.0, label + "x");
        expectGrid(pair.c->y.lock, nh, 540.0 / nh, 90.0, label + "y");
    }
}

// A picture doubled with nearest, then bilinear (Android's DoubledThenBilinearLocksTheArtOrTheInternal
// Grid): the fractions of the coarse stage's phased grids, and the art-grid check.
TEST(PixelGridParity, DoubledPicturesAndFractions) {
    int sharp = 0;
    for (bool detail : {false, true}) {
        Pair pair;
        int64_t now = 0;
        runFrames(pair, [&](int i) {
            Native n = pixelArt(512, 480, 8300 + i, 2);
            if (detail) {
                const Native fine = pixelArt(512, 480, 8350 + i);
                for (int y = 200; y < 280; y++)
                    for (int x = 0; x < 512; x++) n.at(x, y) = fine.at(x, y);
            }
            Frame f = blank(720, 720);
            draw(f, n, Scale::Bilinear, 0, 90, 720, 540);
            return f;
        }, 6, &now, detail ? "doubled with detail" : "doubled");
        sharp += pair.sharpFrames;
        if (pair.diverged) continue;
        expectLockedBy(pair, 4);
        if (detail) {
            expectGrid(pair.firstX, 512, 720.0 / 512, 0.0, "doubled with detail x");
            EXPECT_EQ(pair.firstX.grid.type, PG_BILINEAR) << "doubled with detail";
        } else {
            expectGrid(pair.firstX, 256, 720.0 / 256, 0.0, "doubled x");
            EXPECT_TRUE(pair.firstX.grid.type == PG_SHARP && std::abs(pair.firstX.grid.ramp - 720.0 / 512) <= 0.01)
                    << "doubled: " << describe(pair.firstX);
            expectGrid(pair.firstY, 240, 2.25, 90.0, "doubled y");
        }
    }
    EXPECT_GT(sharp, 0);
    // Sharp frames softened by a tenth on each side (Android's SoftFramesNeverLockAWrongGrid): a
    // fraction of the coarse grid fits nearly as well, and is refused (kFractionContrast).
    for (int nw : {320, 256}) {
        const Game soft = game(nw, 224, Scale::Sharp);
        Pair pair;
        int64_t now = 0;
        runFrames(pair, [&](int i) { return blurColumns(blurRows(soft.frame(9100 + nw + i), 0.1), 0.1); }, 4, &now,
                  "soft sharp " + std::to_string(nw));
        // Neither axis locks at 320; at 256 the columns do.
        if (nw == 256 && !pair.diverged) expectGrid(pair.c->x.lock, 256, 720.0 / 256, 0.0, "soft sharp 256 x");
    }
}

// Grids found inside a span union wider than the picture (a full-screen menu first): a coarse grid
// takes the picture's bounds, the fine stage runs on the frame's own content (mainBlock), and a fine
// lock holds on the union.
TEST(PixelGridParity, GridsInsideAWiderUnion) {
    for (Scale m : {Scale::Bilinear, Scale::Nearest}) {
        Pair pair;
        pair.onlyAsked = true;
        int64_t now = 0;
        runFrames(pair, [&](int i) {
            Frame f = blank(720, 720);
            drawMenu(f, 8500 + i, 0, 40, 720, 640);
            return f;
        }, 12, &now, "menu");
        EXPECT_FALSE(pair.c->y.lock.locked) << "menu";
        const Game g = game(256, 200, m, 720, 450);
        // Android's CoarseGridInsideAWiderUnionTakesThePicturesBounds gives the game's first two frames
        // the raw lines; nearest goes on with what the menu's frames asked for.
        if (m == Scale::Bilinear) pair.asked = pair.askedBefore = kAskedAll;
        const std::string label = std::string("coarse in the union ") + name(m);
        if (!runFrames(pair, [&](int i) { return g.frame(8600 + i); }, 6, &now, label)) continue;
        if (m == Scale::Bilinear) expectGrid(pair.c->y.lock, 200, 2.25, 135.0, label, 0.1);
        expectPicture(pair, 256, 200, 0, 135, 720, 450, 15, 0.2);
    }
    for (double vy : {108.0, 112.5}) {
        Pair pair;
        pair.onlyAsked = true;
        int64_t now = 0;
        const std::string label = "fine in the union at " + std::to_string(vy);
        runFrames(pair, [&](int i) {
            Frame f = blank(720, 720);
            drawMenu(f, 8000 + i, 0, 40, 720, 640);
            return f;
        }, 12, &now, label + " menu");
        EXPECT_FALSE(pair.c->y.lock.locked) << label << " menu";
        // Android's FineGridLocksInsideAWiderUnion, as above; the other goes on with what was asked for.
        const bool asAndroid = vy == 108.0;
        if (asAndroid) pair.asked = pair.askedBefore = kAskedAll;
        const auto ps1 = [&](int i) {
            Frame f = blank(720, 720);
            draw(f, pixelArt(512, 448, 8200 + i), Scale::Bilinear, 0, vy, 720, 504);
            return f;
        };
        if (!runFrames(pair, ps1, 20, &now, label)) continue;
        if (asAndroid) {
            expectGrid(pair.c->y.lock, 448, 1.125, vy, label, 0.1);
            EXPECT_EQ(pair.c->y.lock.grid.type, PG_BILINEAR) << label;
        }
        runFrames(pair, [&](int i) { return ps1(20 + i); }, 4, &now, label + ", on");
        expectPicture(pair, 512, 448, 0, vy, 720, 504, asAndroid ? 21 : 22);
    }
    // An overlay icon outside the picture, above it (ARMSX2's pause icon): a detached island, left out
    // of the span off the centre (withoutOverlay); icons above and below keep the content centred, and
    // a fine lock's content is its main block.
    for (bool both : {false, true}) {
        Pair icon;
        int64_t now = 0;
        runFrames(icon, [&](int i) {
            Frame f = blank(720, 720);
            draw(f, pixelArt(512, 448, 8700 + i), Scale::Bilinear, 0, 108, 720, 504);
            if (i >= 6) drawMenu(f, 8750 + i, 640, 40, 40, 40);
            if (both && i >= 6) drawMenu(f, 8780 + i, 640, 640, 40, 40);
            return f;
        }, 12, &now, both ? "icons above and below" : "icon above");
        // (Each crosses one of the columns' lines, two together: the others keep the lock.)
        expectPicture(icon, 512, 448, 0, 108, 720, 504, 3);
        if (!icon.diverged) EXPECT_EQ(icon.drops, 0) << icon.last;
    }
    // Icons above and below from the first frame, so the span the fine lock was made on holds them;
    // once they go the content is inside that span at both ends, a move after snapBackNs (the clock
    // jumps past it). Under the icons a frame now and then shows the columns' grid: that must not move
    // the next spaced try past frame 11, nor may the frames whose lines the icons cross take the grid
    // back (from 30800 it's found on two of the first four, and the first try without icons locks it).
    struct { int seed, by; } const starts[] = {{8700, 13}, {25600, 13}, {30800, 11}};
    for (const auto& c : starts) {
        Pair icons;
        int64_t now = 0;
        const std::string label = "icons from the start" + (c.seed == 8700 ? "" : " " + std::to_string(c.seed));
        for (int i = 0; i < 14; i++) {
            Frame f = blank(720, 720);
            draw(f, pixelArt(512, 448, c.seed + i), Scale::Bilinear, 0, 108, 720, 504);
            if (i < 8) {
                drawMenu(f, c.seed + 50 + i, 640, 40, 40, 40);
                drawMenu(f, c.seed + 80 + i, 640, 640, 40, 40);
            }
            now += i == 10 ? 1100000000 : kFrameNs;
            if (!icons.push(f, now, label + " frame " + std::to_string(i))) break;
        }
        expectPicture(icons, 512, 448, 0, 108, 720, 504, c.by);
    }
}

// A menu over the picture for a few frames, then the picture again (Android's
// FineGridLocksAgainAfterAMenu): both axes lock by the third frame after it, whatever the finds before
// the menu did to the schedule of the tries, also with the lines two frames after they were asked for,
// as on a device.
TEST(PixelGridParity, AFineGridAgainAfterAMenu) {
    struct { int before, menu; bool onlyAsked; } const cases[] = {
        {4, 9, false}, {4, 10, false}, {1, 10, false}, {1, 11, true}, {1, 20, true}};
    for (const auto& c : cases) {
        Pair pair;
        int64_t now = 0;
        const std::string label = std::to_string(c.menu) + " frames of menu after " + std::to_string(c.before);
        pair.onlyAsked = c.onlyAsked;
        for (int i = 0; i < c.before + c.menu + 3; i++) {
            const int seed = 40000 + 100 * c.menu + i;
            Frame f = blank(720, 720);
            draw(f, pixelArt(512, 448, seed), Scale::Bilinear, 0, 108, 720, 504);
            if (i >= c.before && i < c.before + c.menu) drawMenu(f, seed + 7, 90, 150, 540, 420);
            now += kFrameNs;
            if (!pair.push(f, now, label + " frame " + std::to_string(i))) break;
            if (i == c.before + c.menu - 1) EXPECT_FALSE(pair.lockedX || pair.lockedY) << label;
        }
        if (pair.diverged) continue;
        expectGrid(pair.c->x.lock, 512, 1.40625, 0.0, label + " x");
        expectGrid(pair.c->y.lock, 448, 1.125, 108.0, label + " y");
    }
}

// A lock made past a flat part of the picture, then a menu, then detail everywhere (Android's
// ALockPastAFlatPartCostsNoLaterOne): the columns lock by the third frame, as without that lock. From
// 384 the flat part is a whole window with the picture's edge in it. The raw lines two frames after they
// were asked for.
TEST(PixelGridParity, ALockPastAFlatPartCostsNoLaterOne) {
    for (int from : {380, 384}) {
        Pair pair;
        int64_t now = 0;
        const std::string label = "past a flat part from " + std::to_string(from);
        pair.onlyAsked = true;
        for (int i = 0; i < 22; i++) {
            const int seed = 60000 + i;
            const Native n = pixelArt(512, 448, seed);
            Frame f = blank(720, 720);
            draw(f, i < 14 ? flatColumns(n, from, 512) : n, Scale::Bilinear, 0, 108, 720, 504);
            if (i >= 14 && i < 19) drawMenu(f, seed + 7, 160, 200, 400, 320);
            now += kFrameNs;
            if (!pair.push(f, now, label + ", frame " + std::to_string(i))) break;
            if (i == 13) EXPECT_TRUE(pair.lockedX) << label;
            if (i == 18) EXPECT_FALSE(pair.lockedX) << label;
        }
        if (!pair.diverged) expectGrid(pair.c->x.lock, 512, 1.40625, 0.0, label);
    }
}

// Text at the screen's resolution over the right side for eleven frames (Android's
// ALockHeldPastTextCostsTheOtherAxisNothing): the rows keep their lock past it, the columns lose theirs
// and lock again by the third frame after it. The raw lines two frames after they were asked for.
TEST(PixelGridParity, ALockHeldPastTextCostsTheOtherAxisNothing) {
    Pair pair;
    int64_t now = 0;
    pair.onlyAsked = true;
    for (int i = 0; i < 17; i++) {
        const int seed = 70000 + i;
        Frame f = blank(720, 720);
        draw(f, pixelArt(512, 448, seed), Scale::Bilinear, 0, 108, 720, 504);
        if (i >= 3 && i < 14) drawMenu(f, seed + 7, 520, 108, 200, 504);
        now += kFrameNs;
        if (!pair.push(f, now, "text over one side, frame " + std::to_string(i))) break;
        if (i >= 3) EXPECT_TRUE(pair.lockedY) << "frame " << i;
        if (i == 13) EXPECT_FALSE(pair.lockedX);
    }
    if (pair.diverged) return;
    expectGrid(pair.c->x.lock, 512, 1.40625, 0.0, "text over one side x");
    expectGrid(pair.c->y.lock, 448, 1.125, 108.0, "text over one side y");
}

// On-screen notifications (Android's toast tests): in the bar (withoutOverlay leaves it out), over the
// picture (the snap-back), from the first frame (verifyLock replaces the lock made on its text), over
// a full-screen picture (a suspect lock checked when the other axis locks); and dark scenery at one
// edge (the snap-back waits), and nearest at 2.5 (the hold's phase tolerance). The frames are
// Android's, and so is what is expected of them.
TEST(PixelGridParity, ToastsAndSnapBack) {
    struct Case {
        const char* label;
        Game g;
        int on, off, end;
        bool top;
    };
    const Case cases[] = {
            {"toast in the bar", game(160, 102, Scale::Nearest, 720, 459), 20, 80, 90, false},
            {"toast over the picture", game(160, 144, Scale::Nearest, 720, 648), 20, 80, 100, false},
            {"lock made on a toast", game(256, 224, Scale::Nearest, 720, 540), 0, 60, 80, false},
            {"toast over a full screen", game(240, 160, Scale::Sharp, 720, 720), 0, 60, 80, true},
    };
    int overlay = 0, suspect = 0;
    for (const Case& c : cases) {
        Pair pair;
        int64_t now = 0;
        const bool inTheBar = &c == &cases[0];
        runFrames(pair, [&](int i) {
            // (What the frame before it left: a toast in the bar never moves the locks.)
            if (inTheBar && i > c.on) EXPECT_TRUE(locksAre(pair, c.g.nw, c.g.nh)) << c.label << " frame " << i - 1;
            Frame f = c.g.frame(10 + i);
            if (i >= c.on && i < c.off) drawToast(f, 1000 + i / 30, c.top);
            return f;
        }, c.end, &now, c.label);
        EXPECT_TRUE(pair.diverged || locksAre(pair, c.g.nw, c.g.nh))
                << c.label << ": the game's grid isn't back: x " << describe(pair.c->x.lock) << " y "
                << describe(pair.c->y.lock);
        overlay += pair.overlayFrames;
        suspect += pair.suspectFrames;
    }
    EXPECT_GT(overlay, 0);
    EXPECT_GT(suspect, 0);

    Game dark = game(256, 224, Scale::Nearest, 720, 540);
    Pair edge;
    int64_t now = 0;
    run(edge, dark, 2100, 2, 1, &now, "dark edge locks");
    dark.art = [](int w, int h, uint32_t seed) {
        Native n = pixelArt(w, h, seed);
        for (int y = h - 40; y < h; y++)
            for (int x = 0; x < w; x++) n.at(x, y) = Rgb{};
        return n;
    };
    for (int i = 0; i < 30; i++) {
        now += kFrameNs;
        if (!edge.push(dark.frame(2110 + i), now, "dark edge " + std::to_string(i))) break;
        EXPECT_TRUE(locksAre(edge, 256, 224)) << "dark edge " << i;
    }
    // The snap-back waits for snap_back_ns to the nanosecond before the picture counts as moved.
    const int64_t since = edge.c->y.shrink_since;
    pg_tuning tun;
    pg_tuning_default(&tun);
    EXPECT_GE(since, 0);
    if (since >= 0) {
        if (edge.push(dark.frame(2140), since + tun.snap_back_ns - 1, "dark edge, a nanosecond early"))
            EXPECT_EQ(edge.c->y.span_changes, 0);
        if (edge.push(dark.frame(2141), since + tun.snap_back_ns, "dark edge, on time"))
            EXPECT_EQ(edge.c->y.span_changes, 1);
    }

    Game half = game(256, 224, Scale::Nearest, 640, 480);
    half.fw = 640;
    half.fh = 480;
    half.vx = 0;
    half.vy = 0;
    Pair two;
    now = 0;
    run(two, half, 2200, 2, 1, &now, "nearest at 2.5 locks");
    for (int i = 0; i < 30; i++) {
        now += kFrameNs;
        if (!two.push(half.frame(2210 + i), now, "nearest at 2.5 " + std::to_string(i))) break;
        EXPECT_TRUE(locksAre(two, 256, 224)) << "nearest at 2.5 " << i;
    }
}

// CU-REVIEW58-5 (Android's PspGridOf2FromADarkSceneIsCheckedOnDetail and GridOf2FromADarkSceneHolds): a
// game that opens on a scene with too little detail to tell 4/3 from 2. A PSP game's false lock at 2 is
// refused by the first detailed frames; a game that really is at 2 keeps its lock.
TEST(PixelGridParity, ALockFromADarkSceneIsCheckedOnDetail) {
    const double rows = 272 * 640.0 / 480;
    bool falseX = false, falseY = false;
    for (bool asked : {false, true}) {
        for (uint32_t seed : {169u, 258u, 103u, 195u}) {
            const std::string label = "PSP dark scene " + std::to_string(seed) + (asked ? " asked" : "");
            Pair pair;
            pair.onlyAsked = asked;
            int64_t now = 0;
            runFrames(pair, [&](int i) {
                falseX |= i <= 8 && pair.c->x.lock.locked && pair.c->x.lock.grid.n == 320;
                falseY |= i <= 8 && pair.c->y.lock.locked && pair.c->y.lock.grid.n == 181;
                Frame f = blank(640, 480);
                draw(f, i < 8 ? flatScene(480, 272, seed, 3 * i) : pixelArt(480, 272, 9950 + i), Scale::Bilinear, 0,
                     (480 - rows) / 2, 640, rows);
                return f;
            }, 28, &now, label);
            const pg_axis_lock& x = pair.c->x.lock;
            const pg_axis_lock& y = pair.c->y.lock;
            EXPECT_TRUE(x.locked && x.grid.n == 480) << label << ": x " << describe(x);
            EXPECT_TRUE(y.locked && y.grid.n == 272) << label << ": y " << describe(y);
        }
    }
    EXPECT_TRUE(falseX) << "no false grid of 320 columns ever locked, so nothing was checked";
    EXPECT_TRUE(falseY) << "no false grid of 181 rows ever locked, so nothing was checked";

    for (uint32_t seed : {2u, 4u, 5u}) {
        const std::string label = "320x240 dark scene " + std::to_string(seed);
        Pair pair;
        int64_t now = 0;
        runFrames(pair, [&](int i) {
            const pg_axis_lock& x = pair.c->x.lock;
            const pg_axis_lock& y = pair.c->y.lock;
            if (i >= 8) {
                EXPECT_TRUE(x.locked && x.grid.n == 320 && y.locked && y.grid.n == 240)
                        << label << " before frame " << i << ": x " << describe(x) << " y " << describe(y);
            }
            Frame f = blank(640, 480);
            draw(f, i < 8 ? flatScene(320, 240, seed, 3 * i) : pixelArt(320, 240, 9970 + i), Scale::Bilinear, 0, 0,
                 640, 480);
            return f;
        }, 24, &now, label);
    }
}

// CU-REVIEW58-5 (Android's MenuOverAPausedGameLeavesNoWrongGrid): over a paused game the first frame
// that differs from the one the alias locked on may be the first without the menu. The coherence the
// lock is compared with is that of its own frame.
TEST(PixelGridParity, AMenuOverAPausedGame) {
    for (int nw : {320, 400}) {
        const int nh = nw * 3 / 4;
        const std::string label = "menu over a paused " + std::to_string(nw);
        const Game g = game(nw, nh, Scale::Bilinear);
        Pair pair;
        int64_t now = 0;
        int closedAt = -1;
        bool locked = false;
        const auto frame = [&](int i) {
            locked |= closedAt < 0 && pair.c->x.lock.locked && std::abs(pair.c->x.lock.grid.s - 1.8) < 0.01;
            if (closedAt < 0 && (locked || i == 24)) closedAt = i;
            if (closedAt >= 0) return g.frame(9904 + i);
            Frame f = i < 4 ? blank(720, 720) : g.frame(9866 + i);
            if (i < 4)
                drawMenu(f, 9860 + i, 0, 0, 720, 720);
            else
                drawMenu(f, 9886 + i, 200, 300, 240, 96);
            return f;
        };
        for (int i = 0; closedAt < 0 || i < closedAt + 10; i++) {
            now += kFrameNs;
            if (!pair.push(frame(i), now, label + " frame " + std::to_string(i))) break;
        }
        EXPECT_TRUE(locked) << label << ": the grid of 1.8 never locked, so nothing was checked";
        const pg_axis_lock& x = pair.c->x.lock;
        const pg_axis_lock& y = pair.c->y.lock;
        EXPECT_TRUE(x.locked && x.grid.n == nw) << label << ": x " << describe(x);
        EXPECT_TRUE(y.locked && y.grid.n == nh) << label << ": y " << describe(y);
    }
}

// SYNC54 slice 8 (nano-144 96912f2c): a lock's reach past its ends is max(1, 0.5*s), except a plateau
// grid's, which stays one texel. The reference has the rule inside its tracker's push, so the port's
// two functions are pinned by hand first, and then both trackers meet content on each side of it.
TEST(PixelGridParity, LockReachPastTheEnds) {
    const pg_grid fine11{1.1, 0.0, 100, PG_BILINEAR, 0.0, 0};
    const pg_grid fine20{2.0, 0.0, 100, PG_BILINEAR, 0.0, 0};
    const pg_grid fine225{2.25, 0.0, 100, PG_BILINEAR, 0.0, 0};
    const pg_grid coarse45{4.5, 0.0, 100, PG_BILINEAR, 0.0, 0};
    EXPECT_EQ(1.0, pg_lock_reach(&fine11));
    EXPECT_EQ(1.0, pg_lock_reach(&fine20));
    EXPECT_EQ(1.125, pg_lock_reach(&fine225));
    EXPECT_EQ(2.25, pg_lock_reach(&coarse45));
    // A plateau lock keeps the one-texel reach however coarse it is.
    const pg_grid plateau{4.5, 10.0, 100, PG_PLATEAU, 0.0, 0};   // ends at 10 and 460
    EXPECT_EQ(1.0, pg_lock_reach(&plateau));
    EXPECT_FALSE(pg_content_outside_lock(&plateau, 9.0, 461.0));
    EXPECT_TRUE(pg_content_outside_lock(&plateau, 8.0, 460.0));
    EXPECT_TRUE(pg_content_outside_lock(&plateau, 10.0, 462.0));
    // A coarse lock (s = 4.5, origin 10, 100 native pixels: ends at 10 and 460): content
    // reaching 2 texels past either end is still the locked picture; 3 past is a move.
    const pg_grid coarse{4.5, 10.0, 100, PG_BILINEAR, 0.0, 0};
    EXPECT_FALSE(pg_content_outside_lock(&coarse, 8.0, 462.0));
    EXPECT_FALSE(pg_content_outside_lock(&coarse, 10.0 - 2.25, 460.0 + 2.25));
    EXPECT_TRUE(pg_content_outside_lock(&coarse, 7.0, 460.0));
    EXPECT_TRUE(pg_content_outside_lock(&coarse, 10.0, 463.0));
    // A fine lock keeps the one-texel reach it had.
    const pg_grid fine{1.25, 10.0, 100, PG_BILINEAR, 0.0, 0};   // ends at 10 and 135
    EXPECT_FALSE(pg_content_outside_lock(&fine, 9.0, 136.0));
    EXPECT_TRUE(pg_content_outside_lock(&fine, 8.5, 135.0));
    EXPECT_TRUE(pg_content_outside_lock(&fine, 10.0, 136.5));

    // A picture at 4.5 in rows 90 to 630, then its last row carried on for 2 texels, then for 3.
    const Game g = game(160, 120, Scale::Bilinear);
    Pair pair;
    int64_t now = 0;
    if (!run(pair, g, 1700, 3, 1, &now, "reach locks")) return;
    expectPicture(pair, 160, 120, 0, 90, 720, 540, 2);
    for (int past : {2, 3}) {
        Frame f = g.frame(1710 + past);
        for (int y = 630; y < 630 + past; y++)
            for (int x = 0; x < 720; x++) f.set(x, y, Rgb{f.get(x, 629, 0), f.get(x, 629, 1), f.get(x, 629, 2)});
        now += kFrameNs;
        if (!pair.push(f, now, "reach past by " + std::to_string(past))) return;
        EXPECT_EQ(pair.c->y.span_changes, past == 2 ? 0 : 1) << past << " texels past the end";
    }
}

TEST(PixelGridParity, DefaultTuning) {
    pg_tuning tun;
    pg_tuning_default(&tun);
    EXPECT_TRUE(same(Tuning(), tun));
    // What the trackers were given, NULL as grid_worker.c does.
    CBuffer<pg_tracker> c{cAlloc<pg_tracker>()};
    pg_tracker_init(c.get(), nullptr);
    EXPECT_TRUE(same(Tuning(), c->x.t) && same(Tuning(), c->y.t));
}

TEST(PixelGridParity, SameGrid) {
    const Tuning t;
    pg_tuning tun;
    pg_tuning_default(&tun);
    std::vector<Grid> grids;
    for (GridType type : {GridType::Bilinear, GridType::Plateau, GridType::Sharp})
        for (double s : {1.40625, 1.41, 2.8125})
            for (double origin : {0.0, 0.1, 0.5})
                for (double ramp : {0.0, 1.0, 1.015, 1.03, 1.40625})
                    for (bool smooth : {false, true}) grids.push_back(Grid{s, origin, 256, type, ramp, smooth});
    for (const Grid& a : grids)
        for (const Grid& b : grids) {
            const pg_grid ca = toC(a), cb = toC(b);
            EXPECT_EQ(sameGrid(a, b, t), pg_same_grid(&ca, &cb, &tun) != 0);
        }
    // Other counts (the larger one scales the spacing's tolerance), origins a pixel and half a pixel
    // apart, on each side of the tolerance, and no spacing at all.
    grids.clear();
    for (double s : {2.25, 2.2505, 2.26, 0.0})
        for (double origin : {90.0, 87.75, 92.25, 90.2, 90.4, 91.125})
            for (int n : {1, 240, 2000}) grids.push_back(Grid{s, origin, n, GridType::Bilinear});
    for (const Grid& a : grids)
        for (const Grid& b : grids) {
            const pg_grid ca = toC(a), cb = toC(b);
            EXPECT_EQ(sameGrid(a, b, t), pg_same_grid(&ca, &cb, &tun) != 0)
                    << "s " << a.s << " and " << b.s << ", origin " << a.origin << " and " << b.origin << ", n " << a.n
                    << " and " << b.n;
        }
}

bool same(const ExactFit& a, const pg_exact& b) {
    return a.ok == (b.ok != 0) && a.measured == (b.measured != 0) && a.rms == b.rms && a.contrast == b.contrast &&
           a.origin == b.origin && a.s == b.s && a.spacingContrast == b.spacing_contrast &&
           a.pastFlat == (b.past_flat != 0);
}

TEST(PixelGridParity, ExactFit) {
    CBuffer<pg_profile> px{cAlloc<pg_profile>()};
    CBuffer<pg_profile> py{cAlloc<pg_profile>()};
    CBuffer<float> lx{cAllocN<float>(PG_LINES_LEN)};
    CBuffer<float> ly{cAllocN<float>(PG_LINES_LEN)};
    CBuffer<pg_workspace> ws{cAlloc<pg_workspace>()};
    px->lines = lx.get();
    py->lines = ly.get();
    const Tuning t;
    pg_tuning tun;
    pg_tuning_default(&tun);
    for (Scale m : {Scale::Bilinear, Scale::Nearest, Scale::Sharp, Scale::Prescale}) {
        Frame f = blank(720, 720);
        draw(f, pixelArt(512, 448, 4242), m, 0, 90, 720, 540);
        const Profiles p = profilesOf(f);
        toC(p.x, px.get());
        toC(p.y, py.get());
        for (int axis = 0; axis < 2; axis++) {
            const AxisProfile& a = axis == 0 ? p.x : p.y;
            const pg_profile* b = axis == 0 ? px.get() : py.get();
            const Span s = findSpan(a, t);
            const pg_span cs{s.start, s.end};
            const double natural = axis == 0 ? 720.0 / 512 : 540.0 / 448;
            for (double sp : {natural, natural * 1.002, 1.25, 1.125})
                for (double origin : {0.0, 0.3, 90.0})
                    for (const Grid& model : {Grid{0, 0, 0, GridType::Bilinear}, Grid{0, 0, 0, GridType::Plateau},
                                              Grid{0, 0, 0, GridType::Sharp, 1.0, false},
                                              Grid{0, 0, 0, GridType::Sharp, 1.0, true},
                                              Grid{0, 0, 0, GridType::Sharp, 0.5 * sp, false}})
                        for (int search : {1, 0, -1}) {
                            const Grid g{sp, origin, 0, model.type, model.ramp, model.smooth};
                            const pg_grid cg = toC(g);
                            const ExactFit e = exactFit(a, s, g, t, search);
                            const pg_exact ce = pg_exact_fit(b, cs, &cg, &tun, search, ws.get());
                            EXPECT_TRUE(same(e, ce)) << "exact fit axis " << axis << " s=" << sp << " origin="
                                                     << origin << " search=" << search;
                        }
        }
    }
}

bool same(const ReconAxis& a, const pg_recon_axis& b);

// Every pixel's taps of one axis, their count and their packed table.
void compareAxisTaps(const ReconAxis& r, const pg_recon_axis& cr, pg_tap_cache* cache, const std::string& where) {
    std::vector<pg_tap_run> runs(PG_MAX_LEN);
    const std::vector<TapRun> taps = axisTaps(r);
    const int got = pg_axis_taps(&cr, runs.data(), PG_MAX_LEN, cache);
    ASSERT_EQ(got, r.size) << where;
    ASSERT_EQ(taps.size(), static_cast<size_t>(got)) << where;
    bool ok = true;
    for (int k = 0; ok && k < got; k++) {
        ok = taps[k].first == runs[k].first && static_cast<int>(taps[k].weight.size()) == runs[k].count;
        for (int i = 0; ok && i < runs[k].count; i++) ok = taps[k].weight[i] == runs[k].weight[i];
    }
    EXPECT_TRUE(ok) << "axis taps " << where;
    EXPECT_EQ(tapCount(taps), pg_tap_count(runs.data(), got)) << where;
    const std::vector<uint16_t> packed = packTaps(taps);
    std::vector<uint16_t> cpacked(static_cast<size_t>(got) * PG_TAP_ROWS * 4);
    pg_pack_taps(runs.data(), got, cpacked.data());
    EXPECT_TRUE(packed == cpacked) << "packed taps " << where;
}

TEST(PixelGridParity, TapTables) {
    CBuffer<pg_tap_cache> cache{cAlloc<pg_tap_cache>()};
    for (double s : {1.1, 1.125, 1.2, 1.25, 1.40625, 1.5, 2.25}) {
        for (double origin : {0.0, 0.5, 90.0}) {
            const int n = static_cast<int>(std::floor((720.0 - origin) / s));
            const Grid g{s, origin, n, GridType::Bilinear};
            const pg_grid cg = toC(g);
            EXPECT_EQ(exactTapCount(g, 0, 720), pg_exact_tap_count(&cg, 0, 720, cache.get())) << "s=" << s;
            for (int count = 2; count <= kMaxTaps; count++)
                for (int k = 0; k < n; k += 37) {
                    bool exact = false;
                    int cexact = 0;
                    const TapRun r = exactTaps(g, k, 0, 720, count, &exact);
                    const pg_tap_run cr = pg_exact_taps(&cg, k, 0, 720, count, &cexact);
                    bool ok = r.first == cr.first && static_cast<int>(r.weight.size()) == cr.count &&
                              exact == (cexact != 0);
                    for (int i = 0; ok && i < cr.count; i++) ok = r.weight[i] == cr.weight[i];
                    EXPECT_TRUE(ok) << "exact taps s=" << s << " k=" << k << " count=" << count;
                }
            for (int mode : {0, 1, 2, 3}) {
                ReconAxis r;
                r.mode = mode;
                r.s = s;
                r.origin = origin;
                r.lo = 0;
                r.hi = 720;
                r.size = mode == 0 ? 720 : n;
                pg_recon_axis cr{};
                cr.mode = mode;
                cr.s = s;
                cr.origin = origin;
                cr.lo = 0;
                cr.hi = 720;
                cr.size = r.size;
                compareAxisTaps(r, cr, cache.get(), "s=" + std::to_string(s) + " origin=" + std::to_string(origin) +
                                                            " mode=" + std::to_string(mode));
            }
        }
    }
    // reconAxis: bilinear under exactBelow reads the tables (mode 3), and a sharp grid without a flat
    // texel in every pixel.
    for (double s : {1.125, 1.40625, 1.5, 2.25, 2.8125})
        for (GridType type : {GridType::Bilinear, GridType::Plateau, GridType::Sharp})
            for (double ramp : {1.0, 0.5 * s}) {
                AxisLock l = locked(static_cast<int>(720 / s), s, 0, type);
                if (type == GridType::Sharp) {
                    l.grid.ramp = ramp;
                    l.grid.smooth = ramp == 1.0 && s < 2.0;
                }
                const pg_axis_lock cl = toC(l);
                const ReconAxis r = reconAxis(l, 0, 720);
                const pg_recon_axis cr = pg_recon_axis_of(&cl, 0, 720);
                EXPECT_TRUE(r.mode == cr.mode && r.s == cr.s && r.origin == cr.origin && r.size == cr.size &&
                            toC(r.type) == cr.type && r.ramp == cr.ramp && r.smooth == (cr.smooth != 0))
                        << "recon axis s=" << s;
            }
    // Sharp grids (Android's PassBRebuildsSharpGrids): exactTaps, exactTapCount and the axis's taps in
    // mode 3, as reconAxis gives them; mode 1 where every pixel has a flat texel.
    for (Scale m : {Scale::Sharp, Scale::SharpSmooth, Scale::Prescale})
        for (int nw : {512, 480, 400, 320, 256})
            for (double origin : {0.0, 0.5, 90.0}) {
                const double s = 720.0 / nw;
                const int n = static_cast<int>(std::floor((720.0 - origin) / s));
                const Grid g = sharpGrid(m, s, origin, n);
                const pg_grid cg = toC(g);
                EXPECT_EQ(exactTapCount(g, 0, 720), pg_exact_tap_count(&cg, 0, 720, cache.get()))
                        << "sharp s=" << s;
                for (int count = 2; count <= kMaxTaps; count++)
                    for (int k = 0; k < n; k += 29) {
                        bool exact = false;
                        int cexact = 0;
                        const TapRun r = exactTaps(g, k, 0, 720, count, &exact);
                        const pg_tap_run cr = pg_exact_taps(&cg, k, 0, 720, count, &cexact);
                        bool ok = r.first == cr.first && static_cast<int>(r.weight.size()) == cr.count &&
                                  exact == (cexact != 0);
                        for (int i = 0; ok && i < cr.count; i++) ok = r.weight[i] == cr.weight[i];
                        EXPECT_TRUE(ok) << "sharp exact taps s=" << s << " k=" << k << " count=" << count;
                    }
                AxisLock l;
                l.locked = true;
                l.grid = g;
                const pg_axis_lock cl = toC(l);
                const ReconAxis r = reconAxis(l, 0, 720);
                const pg_recon_axis cr = pg_recon_axis_of(&cl, 0, 720);
                EXPECT_TRUE(same(r, cr)) << "sharp recon axis s=" << s;
                compareAxisTaps(r, cr, cache.get(), std::string("sharp ") + name(m) + " s=" + std::to_string(s) +
                                                            " mode=" + std::to_string(r.mode));
            }
    // A border ring's grids leave the ring's texels out, so a pixel at the edge has fewer to be rebuilt
    // from: taps whose weights would add up to noise give way to the nearest texel, on both sides.
    int nearest = 0;
    for (double s : {1.0625, 1.125, 1.2, 1.25, 1.40625, 1.5, 2.25})
        for (double origin : {0.0, -0.4, 0.3, 0.9})
            for (int cut : {1, 2, 3}) {
                const int n = static_cast<int>(std::floor((720.0 - origin) / s));
                const Grid g{s, origin, n, GridType::Bilinear};
                const pg_grid cg = toC(g);
                for (int count = 2; count <= kMaxTaps; count++)
                    for (int k : {0, 1, 2, 3, n - 4, n - 3, n - 2, n - 1}) {
                        bool exact = false;
                        int cexact = 0;
                        const TapRun r = exactTaps(g, k, cut, 720 - cut, count, &exact);
                        const pg_tap_run cr = pg_exact_taps(&cg, k, cut, 720 - cut, count, &cexact);
                        bool ok = r.first == cr.first && static_cast<int>(r.weight.size()) == cr.count &&
                                  exact == (cexact != 0);
                        for (int i = 0; ok && i < cr.count; i++) ok = r.weight[i] == cr.weight[i];
                        EXPECT_TRUE(ok) << "cut taps s=" << s << " o=" << origin << " cut=" << cut << " k=" << k
                                        << " count=" << count;
                        nearest += cr.count == 1;
                    }
            }
    EXPECT_GT(nearest, 0);
    // A region that doesn't start at the image's first texel (a layer's crop), in every mode.
    for (double s : {1.125, 1.40625, 2.25})
        for (GridType type : {GridType::Bilinear, GridType::Plateau, GridType::Sharp})
            for (double origin : {0.0, 0.5}) {
                AxisLock l = locked(static_cast<int>(std::floor((640.0 - origin) / s)), s, origin, type);
                if (type == GridType::Sharp) l.grid.ramp = 1.0;
                const pg_axis_lock cl = toC(l);
                const ReconAxis r = reconAxis(l, 40, 680);
                const pg_recon_axis cr = pg_recon_axis_of(&cl, 40, 680);
                const std::string where = "region s=" + std::to_string(s) + " mode=" + std::to_string(r.mode);
                EXPECT_TRUE(same(r, cr)) << where;
                compareAxisTaps(r, cr, cache.get(), where);
            }
    // floatToHalf on every half's value, between them, outside the range and on what is no number.
    for (uint32_t h = 0; h <= 0xffff; h += 3) {
        const float v = halfToFloat(static_cast<uint16_t>(h));
        if (!std::isfinite(v)) continue;
        for (float x : {v, v * 1.0003f, -v * 0.9997f}) EXPECT_EQ(floatToHalf(x), pg_float_to_half(x)) << x;
    }
    const float inf = halfToFloat(0x7c00), nan = halfToFloat(0x7e00);
    for (float x : {65519.f, 65520.f, 1e9f, -1e9f, 1e-9f, 3.0e-5f, 0.f, -0.f, inf, -inf, nan, -nan})
        EXPECT_EQ(floatToHalf(x), pg_float_to_half(x)) << x;
}

// --- Planning ------------------------------------------------------------------------------------

bool same(const ResampleAxis& a, const pg_resample_axis& b) {
    return a.span0 == b.span0 && a.span1 == b.span1 && a.period == b.period && a.origin == b.origin &&
           a.sharpK == b.sharp_k && a.reconOffset == b.recon_offset && a.reconLo == b.recon_lo &&
           a.reconHi == b.recon_hi && a.locked == (b.locked != 0) && a.texel == (b.texel != 0);
}

bool same(const ReconAxis& a, const pg_recon_axis& b) {
    return a.mode == b.mode && a.s == b.s && a.origin == b.origin && a.lo == b.lo && a.hi == b.hi &&
           a.size == b.size && toC(a.type) == b.type && a.ramp == b.ramp && a.smooth == (b.smooth != 0);
}

bool same(const Affine& a, const pg_affine& b) {
    return a.sx == b.sx && a.kx == b.kx && a.tx == b.tx && a.ky == b.ky && a.sy == b.sy && a.ty == b.ty;
}

bool same(const Rect& a, const pg_rect& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

bool same(const ResamplePlan& a, const pg_resample_plan& b) {
    return same(a.displayToTexel, b.display_to_texel) && same(a.dst, b.dst) && same(a.srcClamp, b.src_clamp) &&
           a.region.left == b.region.left && a.region.top == b.region.top && a.region.right == b.region.right &&
           a.region.bottom == b.region.bottom && same(a.x, b.x) && same(a.y, b.y) && same(a.reconX, b.recon_x) &&
           same(a.reconY, b.recon_y) && a.reconstruct == (b.reconstruct != 0) && a.direct == (b.direct != 0) &&
           a.perPxX == b.per_px_x &&
           a.perPxY == b.per_px_y;
}

bool same(const NativeView& a, const pg_native_view& b) {
    return same(a.texel, b.texel) && a.nativeW == b.native_w && a.nativeH == b.native_h &&
           a.upright.swap == (b.upright.swap != 0) && a.upright.flipX == (b.upright.flip_x != 0) &&
           a.upright.flipY == (b.upright.flip_y != 0) && a.uprightW == b.upright_w && a.uprightH == b.upright_h &&
           a.outW == b.out_w && a.outH == b.out_h && same(a.uprightToNative, b.upright_to_native) &&
           same(a.texelToOutput, b.texel_to_output);
}

Affine affine(double sx, double kx, double tx, double ky, double sy, double ty) {
    Affine m;
    m.sx = sx;
    m.kx = kx;
    m.tx = tx;
    m.ky = ky;
    m.sy = sy;
    m.ty = ty;
    return m;
}

struct PlanCounts {
    int cases = 0, planned = 0, native = 0, direct = 0;
};

// One plan through both copies, and the native view of it.
void comparePlans(const Affine& lt, const Affine& ld, const Rect& b, const Rect& clip, double sx, double sy, int w,
                  int h, const AxisLock& x, const AxisLock& y, int flags, PlanCounts* n) {
    const bool analyse = flags & 1, sharpen = flags & 2;
    ResamplePlan p;
    pg_resample_plan cp;
    const pg_affine clt = toC(lt), cld = toC(ld);
    const pg_rect cb = toC(b), cclip = toC(clip);
    const pg_axis_lock cx = toC(x), cy = toC(y);
    const bool ok = planResample(lt, ld, b, clip, sx, sy, w, h, x, y, analyse, sharpen, &p);
    const bool cok = pg_plan_resample(&clt, &cld, &cb, &cclip, sx, sy, w, h, &cx, &cy, analyse, sharpen, &cp) != 0;
    n->cases++;
    EXPECT_EQ(ok, cok) << "plan " << n->cases;
    if (!ok || !cok) return;
    n->planned++;
    n->direct += p.direct;
    EXPECT_TRUE(same(p, cp)) << "plan " << n->cases << " differs";
    NativeView v;
    pg_native_view cv;
    const bool nok = planNative(p, lt, &v);
    const bool cnok = pg_plan_native(&cp, &clt, &cv) != 0;
    EXPECT_EQ(nok, cnok) << "native view " << n->cases;
    if (!nok || !cnok) return;
    n->native++;
    EXPECT_TRUE(same(v, cv)) << "native view " << n->cases << " differs";
}

TEST(PixelGridParity, Planning) {
    // Layer to texel maps: straight, scaled, the four quarter turns and flips, and a rotation that
    // is never planned.
    const Affine maps[] = {
            affine(1, 0, 0, 0, 1, 0),        affine(0.5, 0, 0, 0, 0.5, 0),     affine(0, 1, 0, -1, 0, 720),
            affine(0, -1, 720, 1, 0, 0),     affine(-1, 0, 720, 0, -1, 720),   affine(-1, 0, 720, 0, 1, 0),
            affine(1, 0, 0, 0, -1, 720),     affine(std::cos(0.5), -std::sin(0.5), 0, std::sin(0.5), std::cos(0.5), 0),
    };
    const Affine displays[] = {affine(1, 0, 0, 0, 1, 0), affine(1.5, 0, 0, 0, 1.5, -180), affine(1, 0, 40, 0, 1, 0)};
    AxisLock none;
    AxisLock lx = locked(320, 2.25, 0, GridType::Bilinear);
    AxisLock ly = locked(240, 2.25, 90, GridType::Plateau);
    AxisLock small = locked(160, 4.5, 0.5, GridType::Plateau);
    AxisLock sx;
    sx.locked = true;
    sx.grid = sharpGrid(Scale::Sharp, 720.0 / 512, 0, 512);
    AxisLock sy;
    sy.locked = true;
    sy.grid = sharpGrid(Scale::Prescale, 2.25, 90, 240);
    // Grids read from a border ring: the texels its own lines are on are left out. Both axes the
    // buffer's own pixels (nothing to rebuild), one, and a native grid.
    AxisLock dx = locked(718, 1.0, 1, GridType::Plateau), dy = locked(538, 1.0, 91, GridType::Plateau);
    dx.tapLo = 1;
    dx.tapHi = 719;
    dy.tapLo = 91;
    dy.tapHi = 629;
    AxisLock rx = lx;
    rx.tapLo = 1;
    rx.tapHi = 719;
    const struct {
        const AxisLock* x;
        const AxisLock* y;
    } locks[] = {{&lx, &ly}, {&none, &ly}, {&lx, &none}, {&none, &none}, {&small, &ly}, {&sx, &sy},
                 {&dx, &dy}, {&dx, &ly}, {&rx, &dy}, {&rx, &ly}};
    const double scales[][2] = {{1, 1}, {k43, k43}, {k43, 4.0 / 3.0}, {5.0 / 6.0, 1.0}};
    const Rect bounds[] = {Rect{0, 0, 720, 720}, Rect{0, 0, 320, 240}, Rect{10, 20, 700, 600}};
    PlanCounts n;
    for (const Affine& lt : maps)
        for (const Affine& ld : displays)
            for (const auto& lk : locks)
                for (const auto& sc : scales)
                    for (const Rect& b : bounds)
                        for (int flags = 0; flags < 4; flags++)
                            comparePlans(lt, ld, b, kPanel, sc[0], sc[1], 720, 720, *lk.x, *lk.y, flags, &n);
    // Every map but the rotation, each with its native view.
    EXPECT_EQ(n.planned, n.cases / 8 * 7);
    EXPECT_EQ(n.native, n.planned);
    EXPECT_GT(n.direct, 10);
    for (const AxisLock* l : {&none, &lx, &ly, &dx, &dy, &rx}) {
        const pg_axis_lock cl = toC(*l);
        EXPECT_EQ(screenPixels(*l), pg_screen_pixels(&cl) != 0) << describe(*l);
    }

    // Whole pictures on other screens, straight and with the rows from the bottom up (as GL has them).
    const struct {
        int w, h;
    } screens[] = {{640, 480}, {1280, 720}, {1920, 1080}, {1080, 1920}};
    PlanCounts whole;
    for (const auto& screen : screens) {
        const double w = screen.w, h = screen.h;
        const AxisLock x = locked(320, w / 320, 0, GridType::Bilinear);
        const AxisLock y = locked(240, h / 240, 0, GridType::Plateau);
        for (const Affine& lt : {affine(1, 0, 0, 0, 1, 0), affine(1, 0, 0, 0, -1, h)})
            for (const AxisLock* lx2 : {&x, static_cast<const AxisLock*>(&none)})
                for (double sc : {1.0, 4.0 / 3.0})
                    for (int flags = 0; flags < 4; flags++)
                        comparePlans(lt, affine(1, 0, 0, 0, 1, 0), Rect{0, 0, w, h}, Rect{0, 0, w, h}, sc, 1.0,
                                     screen.w, screen.h, *lx2, y, flags, &whole);
    }
    EXPECT_EQ(whole.native, whole.cases);

    for (const Affine& lt : maps) {
        const Upright u = uprightOf(lt);
        const pg_affine clt = toC(lt);
        const pg_upright cu = pg_upright_of(&clt);
        EXPECT_TRUE(u.swap == (cu.swap != 0) && u.flipX == (cu.flip_x != 0) && u.flipY == (cu.flip_y != 0));
        EXPECT_EQ(axisAligned(lt), pg_axis_aligned(&clt) != 0);
        for (const Rect& b : bounds) {
            const IRect r = layerRegion(lt, b, 720, 720);
            const pg_rect cb = toC(b);
            const pg_irect cr = pg_layer_region(&clt, &cb, 720, 720);
            EXPECT_TRUE(r.left == cr.left && r.top == cr.top && r.right == cr.right && r.bottom == cr.bottom);
        }
    }
}

TEST(PixelGridParity, TapsAndSharpCoordinates) {
    for (GridType type : {GridType::Bilinear, GridType::Plateau}) {
        for (double s : {1.5, 2.0, 2.25, 2.5, 3.0, 3.375, 4.5, 8.0}) {
            for (double origin : {0.0, 0.5, 13.25, 90.0}) {
                const Grid g{s, origin, 200, type};
                const pg_grid cg = toC(g);
                for (int k = 0; k < 200; k += 7) {
                    const Taps t = nativeTaps(g, k, 0, 720);
                    const pg_taps ct = pg_native_taps(&cg, k, 0, 720);
                    EXPECT_TRUE(t.index[0] == ct.index[0] && t.index[1] == ct.index[1] &&
                                t.weight[0] == ct.weight[0] && t.weight[1] == ct.weight[1])
                            << "taps s=" << s << " origin=" << origin << " k=" << k;
                }
            }
        }
    }
    for (double u = -2.0; u <= 8.0; u += 0.0625)
        for (double k : {1.0, 1.5, 2.25, 3.0, 4.5}) EXPECT_EQ(sharpCoordinate(u, k), pg_sharp_coordinate(u, k));
}

TEST(PixelGridParity, StateTextAndHalves) {
    const AxisLock a = locked(320, 2.25, 0, GridType::Bilinear);
    AxisLock bob;
    bob.bob = true;
    AxisLock none;
    AxisLock sharp;
    sharp.locked = true;
    sharp.grid = sharpGrid(Scale::SharpSmooth, 1.5, 0, 480);
    AxisLock prescale;
    prescale.locked = true;
    prescale.grid = sharpGrid(Scale::Prescale, 720.0 / 256, 0, 256);
    const AxisLock* all[] = {&a, &bob, &none, &sharp, &prescale};
    for (const AxisLock* x : all)
        for (const AxisLock* y : all)
            for (int texel = 0; texel < 4; texel++) {
                const pg_axis_lock cx = toC(*x), cy = toC(*y);
                char buf[160];
                pg_format_state(&cx, &cy, texel & 1, texel & 2, buf, sizeof(buf));
                EXPECT_EQ(formatState(*x, *y, texel & 1, texel & 2), std::string(buf));
            }
    for (uint32_t h = 0; h <= 0xffff; h++) {
        const float a1 = halfToFloat(static_cast<uint16_t>(h));
        const float b1 = pg_half_to_float(static_cast<uint16_t>(h));
        EXPECT_TRUE(std::memcmp(&a1, &b1, sizeof(float)) == 0) << "half " << h;
    }
    for (int across : {50, 224, 720, 1080})
        for (int r = 0; r < 96; r++) EXPECT_EQ(sampleLine(r, 96, across), pg_sample_line(r, 96, across));
    for (int across : {1, 8, 50, 224, 720, 1920, PG_MAX_LEN})
        for (int l = 0; l < kExactLines; l++)
            EXPECT_EQ(exactLine(l, kExactLines, across), pg_exact_line(l, PG_EXACT_LINES, across)) << across;
}

}  // namespace paritytest
}  // namespace
}  // namespace android::renderengine::skia::pixelgrid
