// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The shared C11 pixel-grid detector (nano/shade/PixelGrid.c) held to Android's C++ reference
// (ThimsyPixelGrid.cpp), as OA-79 Q16 asks until Android moves to the shared copy (SA1): the same
// synthetic frames go through both, and after every frame the profiles (with the raw lines), each
// axis's estimate (with and without the fine grids' turn), the locks, the counters and the requests
// for the raw lines must be the same, bit for bit. Then the planning functions (planResample,
// planNative, nativeTaps, sharpCoordinate, layerRegion, uprightOf, formatState), the exact fit and
// Pass B's tap tables (exactTaps, exactTapCount, axisTaps, tapCount, packTaps, floatToHalf) on the
// same inputs. nano-144 3ba12d96 (grids from 1.1 to 1.5 texels per pixel) brought the fine cases.
//
// The Makefile (make check) extracts ThimsyPixelGrid.h, ThimsyPixelGrid.cpp and
// ThimsyPixelGrid_test.cpp from patches/thimsy/0001-thimsy.patch, turns the Android tests into unused
// functions (pixel_grid_body.cpp, as tests/unit/test_thimsy_pixel_grid.py does for its reference
// dump) so only their frame generator is used, and links this file with the C++ reference and the C
// object PixelGrid.c compiled as C11. Both are built with the same flags and -ffp-contract=off.
//
// Written, not yet compiled (OA-36).

#include "pixel_grid_body.cpp"

#include <cstdlib>
#include <memory>

#include "PixelGrid.h"

namespace android::renderengine::skia::pixelgrid {
namespace {
namespace parity {

// --- Conversions ---------------------------------------------------------------------------------

void toC(const AxisProfile& a, pg_profile* p) {
    p->n = a.size();
    for (int j = 0; j < a.size(); j++) {
        p->e[j] = a.e[j];
        p->f[j] = a.f[j];
        p->max_r[j] = a.maxR[j];
        p->max_g[j] = a.maxG[j];
        p->max_b[j] = a.maxB[j];
        p->range[j] = a.range[j];
    }
    p->line_count = p->lines != nullptr ? a.lineCount() : 0;
    for (size_t i = 0; p->lines != nullptr && i < a.lines.size() && i < static_cast<size_t>(PG_LINES_LEN); i++)
        p->lines[i] = a.lines[i];
}

pg_axis_lock toC(const AxisLock& l) {
    pg_axis_lock c;
    pg_axis_lock_init(&c);
    c.locked = l.locked;
    c.bob = l.bob;
    c.grid.s = l.grid.s;
    c.grid.origin = l.grid.origin;
    c.grid.n = l.grid.n;
    c.grid.type = l.grid.type == GridType::Plateau ? PG_PLATEAU : PG_BILINEAR;
    return c;
}

pg_affine toC(const Affine& a) {
    pg_affine c;
    c.sx = a.sx;
    c.kx = a.kx;
    c.tx = a.tx;
    c.ky = a.ky;
    c.sy = a.sy;
    c.ty = a.ty;
    return c;
}

pg_rect toC(const Rect& r) {
    pg_rect c;
    c.left = r.left;
    c.top = r.top;
    c.right = r.right;
    c.bottom = r.bottom;
    return c;
}

bool same(const Grid& a, const pg_grid& b) {
    return a.s == b.s && a.origin == b.origin && a.n == b.n &&
           (a.type == GridType::Plateau) == (b.type == PG_PLATEAU);
}

bool same(const AxisLock& a, const pg_axis_lock& b) {
    if (a.locked != (b.locked != 0) || a.bob != (b.bob != 0)) return false;
    return !a.locked || same(a.grid, b.grid);
}

bool same(const AxisFrame& a, const pg_axis_frame& b) {
    return static_cast<int>(a.evidence) == static_cast<int>(b.evidence) && a.duplicate == (b.duplicate != 0) &&
           a.span.start == b.span.start && a.span.end == b.span.end && a.mirrored == (b.mirrored != 0) &&
           same(a.grid, b.grid) && a.rho == b.rho && a.fitRms == b.fit_rms && a.offGrid == b.off_grid &&
           static_cast<int>(a.confidence) == static_cast<int>(b.confidence) && a.edgeFar == (b.edge_far != 0) &&
           a.fineCandidates == (b.fine_candidates != 0);
}

bool same(const AxisProfile& a, const pg_profile& b) {
    if (a.size() != b.n) return false;
    for (int j = 0; j < b.n; j++) {
        if (a.e[j] != b.e[j] || a.f[j] != b.f[j] || a.maxR[j] != b.max_r[j] || a.maxG[j] != b.max_g[j] ||
            a.maxB[j] != b.max_b[j] || a.range[j] != b.range[j])
            return false;
    }
    if (a.lineCount() != b.line_count) return false;
    for (size_t i = 0; i < a.lines.size(); i++)
        if (b.lines == nullptr || a.lines[i] != b.lines[i]) return false;
    return true;
}

std::string describe(const AxisLock& l) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "locked=%d bob=%d s=%.17g o=%.17g n=%d %s", l.locked, l.bob, l.grid.s,
                  l.grid.origin, l.grid.n, l.grid.type == GridType::Plateau ? "plateau" : "bilinear");
    return buf;
}

std::string describe(const pg_axis_lock& l) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "locked=%d bob=%d s=%.17g o=%.17g n=%d %s", l.locked, l.bob, l.grid.s,
                  l.grid.origin, l.grid.n, l.grid.type == PG_PLATEAU ? "plateau" : "bilinear");
    return buf;
}

// --- Both trackers side by side ------------------------------------------------------------------

struct FreeDeleter {
    void operator()(void* p) const { std::free(p); }
};

template <class T>
using CBuffer = std::unique_ptr<T, FreeDeleter>;

template <class T>
T* cAlloc() {
    return static_cast<T*>(std::calloc(1, sizeof(T)));
}

template <class T>
T* cAllocN(size_t n) {
    return static_cast<T*>(std::calloc(n, sizeof(T)));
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
    // Pass A reads the raw lines only when the tracker asked for them, two frames before (Pass A of
    // a frame is drawn before the worker has the frame before it), as Android's pushAsked models.
    bool onlyAsked = false;
    bool asked = true, askedBefore = true;

    Pair() {
        pg_tracker_init(c.get(), nullptr);
        px->lines = lx.get();
        py->lines = ly.get();
    }
    ~Pair() = default;

    void turned(bool t) {
        cpp.setTurned(t);
        pg_tracker_set_turned(c.get(), t ? 1 : 0);
    }

    void reset() {
        cpp.reset();
        pg_tracker_reset(c.get());
    }

    // One frame through both. Returns false (with the failure reported) at the first difference.
    bool push(const Frame& f, int64_t now, const std::string& where) {
        Profiles p = profilesOf(f);
        // Pass A's CPU copy: the same profiles and raw lines from the same pixels.
        pg_tuning tun;
        pg_tuning_default(&tun);
        EXPECT_TRUE(pg_compute_profiles(f.rgba.data(), static_cast<size_t>(f.w) * 4, 0, 0, f.w, f.h, &tun,
                                        px.get(), py.get(), PG_EXACT_LINES))
                << where;
        EXPECT_TRUE(same(p.x, *px)) << where << ": horizontal profile differs";
        EXPECT_TRUE(same(p.y, *py)) << where << ": vertical profile differs";
        if (onlyAsked && !askedBefore) {
            p.x.lines.clear();
            p.y.lines.clear();
        }
        toC(p.x, px.get());
        toC(p.y, py.get());
        // The estimator alone, on each axis's measured span.
        const Tuning t;
        for (int axis = 0; axis < 2; axis++) {
            const AxisProfile& a = axis == 0 ? p.x : p.y;
            const pg_profile* b = axis == 0 ? px.get() : py.get();
            const Span s = findSpan(a, t);
            const pg_span cs = pg_find_span(b, &tun);
            EXPECT_TRUE(s.start == cs.start && s.end == cs.end) << where << ": span differs on axis " << axis;
            for (bool fine : {true, false}) {
                const AxisFrame e = estimate(a, s, t, fine);
                pg_axis_frame ce;
                pg_estimate(b, cs, &tun, fine ? 1 : 0, ws.get(), &ce);
                EXPECT_TRUE(same(e, ce)) << where << ": estimate differs on axis " << axis << " fine " << fine
                                         << " (C++ " << static_cast<int>(e.evidence) << " s=" << e.grid.s
                                         << ", C " << static_cast<int>(ce.evidence) << " s=" << ce.grid.s << ")";
            }
        }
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
        if (cpp.horizontalTracker().wantsLines() != (pg_axis_tracker_wants_lines(&c->x) != 0) ||
            cpp.verticalTracker().wantsLines() != (pg_axis_tracker_wants_lines(&c->y) != 0) ||
            cpp.wantsLines() != (pg_tracker_wants_lines(c.get()) != 0))
            ok = false;
        askedBefore = asked;
        asked = cpp.wantsLines();
        EXPECT_TRUE(ok) << where << ": trackers differ: C++ x " << describe(cpp.horizontal()) << " y "
                        << describe(cpp.vertical()) << "; C x " << describe(c->x.lock) << " y "
                        << describe(c->y.lock);
        return ok;
    }
};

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
    for (Scale m : {Scale::Bilinear, Scale::Nearest, Scale::Sharp}) {
        for (const Size2& n : sizes) {
            Pair pair;
            int64_t now = 0;
            const std::string label = std::string(name(m)) + " " + std::to_string(n.w) + "x" + std::to_string(n.h);
            run(pair, game(n.w, n.h, m), 100 + n.w, 6, 1, &now, label);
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
        g.art = gradientArt;
        Pair b;
        now = 0;
        run(b, g, 400, 5, 1, &now, "gradient");
        Game blocky = game(320, 240, m);
        blocky.block = 2;
        Pair c;
        now = 0;
        run(c, blocky, 500, 5, 1, &now, "blocky");
    }
}

TEST(PixelGridParity, RepeatedFrames) {
    for (int repeat : {2, 3}) {
        Pair pair;
        int64_t now = 0;
        run(pair, game(256, 224, Scale::Bilinear), 600, 6, repeat, &now, "repeat " + std::to_string(repeat));
    }
    // A static screen: one frame shown many times.
    Pair still;
    int64_t now = 0;
    run(still, game(320, 240, Scale::Nearest), 650, 1, 8, &now, "still");
}

TEST(PixelGridParity, PicturesThatMoveOrChange) {
    Pair pair;
    int64_t now = 0;
    run(pair, game(320, 240, Scale::Bilinear), 700, 5, 1, &now, "4:3");
    run(pair, game(320, 240, Scale::Bilinear, 640, 480), 720, 5, 1, &now, "shrunk");
    run(pair, game(256, 224, Scale::Bilinear, 640, 560), 740, 5, 1, &now, "new spacing");
    run(pair, game(640, 480, Scale::Bilinear), 760, 5, 1, &now, "high resolution");
    run(pair, game(320, 240, Scale::Nearest), 780, 5, 1, &now, "back to nearest");
    pair.reset();
    run(pair, game(320, 240, Scale::Sharp), 800, 4, 1, &now, "after reset");
}

TEST(PixelGridParity, NoGrid) {
    Pair pair;
    int64_t now = 0;
    for (int i = 0; i < 6; i++) {
        Frame f = blank(720, 720);
        drawPhoto(f, 900 + i, 0, 90, 720, 540);
        now += kFrameNs;
        if (!pair.push(f, now, "photo " + std::to_string(i))) break;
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
    Pair soft;
    now = 0;
    const Game sonic = game(320, 224, Scale::Sharp);
    for (int i = 0; i < 6; i++) {
        now += kFrameNs;
        if (!soft.push(blurRows(sonic.frame(1100 + i), 0.04), now, "soft rows " + std::to_string(i))) break;
    }
    Pair softer;
    now = 0;
    const Game bil = game(256, 224, Scale::Bilinear);
    for (int i = 0; i < 6; i++) {
        now += kFrameNs;
        if (!softer.push(blurColumns(bil.frame(1200 + i), 0.08), now, "soft columns " + std::to_string(i))) break;
    }
}

TEST(PixelGridParity, BobAndTurnedBuffers) {
    Pair pair;
    int64_t now = 0;
    for (int i = 0; i < 12; i++) {
        now += kFrameNs;
        if (!pair.push(bobField(2000 + i, i & 1), now, "bob " + std::to_string(i))) break;
    }
    const Game progressive = game(320, 240, Scale::Bilinear);
    run(pair, progressive, 2100, 6, 1, &now, "progressive");
    now += 1000000000;
    run(pair, progressive, 2200, 4, 1, &now, "after the hold");

    Pair turned;
    turned.turned(true);
    now = 0;
    for (int i = 0; i < 10; i++) {
        now += kFrameNs;
        if (!turned.push(transposed(bobField(2300 + i, i & 1)), now, "turned bob " + std::to_string(i))) break;
    }
    turned.turned(false);
    run(turned, progressive, 2400, 4, 1, &now, "turned back");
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
    // A fine lock holds through smooth frames and drops for another grid.
    Pair hold;
    hold.onlyAsked = true;
    now = 0;
    for (int i = 0; i < 4; i++) {
        Frame f = blank(720, 720);
        draw(f, pixelArt(512, 448, 800 + i), Scale::Bilinear, 0, 90, 720, 540);
        now += kFrameNs;
        if (!hold.push(f, now, "fine hold " + std::to_string(i))) return;
    }
    for (int i = 0; i < 4; i++) {
        Frame f = blank(720, 720);
        drawPhoto(f, 810 + i, 0, 90, 720, 540, 0.0);
        now += kFrameNs;
        if (!hold.push(f, now, "fine hold smooth " + std::to_string(i))) return;
    }
    for (int i = 0; i < 5; i++) {
        Frame f = blank(720, 720);
        draw(f, pixelArt(640, 448, 820 + i), Scale::Bilinear, 0, 90, 720, 540);
        now += kFrameNs;
        if (!hold.push(f, now, "fine change " + std::to_string(i))) return;
    }
    // A coarse game with the lines only when asked: it stops asking once locked.
    Pair coarse;
    coarse.onlyAsked = true;
    now = 0;
    const Game g = game(320, 224, Scale::Bilinear);
    run(coarse, g, 7000, 12, 1, &now, "coarse asked");
}

bool same(const ExactFit& a, const pg_exact& b) {
    return a.ok == (b.ok != 0) && a.measured == (b.measured != 0) && a.rms == b.rms && a.contrast == b.contrast &&
           a.origin == b.origin && a.s == b.s && a.spacingContrast == b.spacing_contrast;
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
    for (Scale m : {Scale::Bilinear, Scale::Nearest}) {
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
                    for (GridType type : {GridType::Bilinear, GridType::Plateau})
                        for (int search : {1, 0, -1}) {
                            const Grid g{sp, origin, 0, type};
                            pg_grid cg;
                            cg.s = sp;
                            cg.origin = origin;
                            cg.n = 0;
                            cg.type = type == GridType::Plateau ? PG_PLATEAU : PG_BILINEAR;
                            const ExactFit e = exactFit(a, s, g, t, search);
                            const pg_exact ce = pg_exact_fit(b, cs, &cg, &tun, search, ws.get());
                            EXPECT_TRUE(same(e, ce)) << "exact fit axis " << axis << " s=" << sp << " origin="
                                                     << origin << " search=" << search;
                        }
        }
    }
}

TEST(PixelGridParity, TapTables) {
    CBuffer<pg_tap_cache> cache{cAlloc<pg_tap_cache>()};
    std::vector<pg_tap_run> runs(PG_MAX_LEN);
    for (double s : {1.1, 1.125, 1.2, 1.25, 1.40625, 1.5, 2.25}) {
        for (double origin : {0.0, 0.5, 90.0}) {
            const int n = static_cast<int>(std::floor((720.0 - origin) / s));
            const Grid g{s, origin, n, GridType::Bilinear};
            pg_grid cg;
            cg.s = s;
            cg.origin = origin;
            cg.n = n;
            cg.type = PG_BILINEAR;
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
                pg_recon_axis cr;
                cr.mode = mode;
                cr.s = s;
                cr.origin = origin;
                cr.lo = 0;
                cr.hi = 720;
                cr.size = r.size;
                const std::vector<TapRun> taps = axisTaps(r);
                const int got = pg_axis_taps(&cr, runs.data(), PG_MAX_LEN, cache.get());
                ASSERT_EQ(got, r.size);
                bool ok = true;
                for (int k = 0; ok && k < got; k++) {
                    ok = taps[k].first == runs[k].first && static_cast<int>(taps[k].weight.size()) == runs[k].count;
                    for (int i = 0; ok && i < runs[k].count; i++) ok = taps[k].weight[i] == runs[k].weight[i];
                }
                EXPECT_TRUE(ok) << "axis taps s=" << s << " origin=" << origin << " mode=" << mode;
                EXPECT_EQ(tapCount(taps), pg_tap_count(runs.data(), got));
                const std::vector<uint16_t> packed = packTaps(taps);
                std::vector<uint16_t> cpacked(static_cast<size_t>(got) * PG_TAP_ROWS * 4);
                pg_pack_taps(runs.data(), got, cpacked.data());
                EXPECT_TRUE(packed == cpacked) << "packed taps s=" << s << " mode=" << mode;
            }
        }
    }
    // reconAxis: bilinear under exactBelow reads the tables (mode 3).
    for (double s : {1.125, 1.40625, 1.5, 2.25})
        for (GridType type : {GridType::Bilinear, GridType::Plateau}) {
            const AxisLock l = locked(static_cast<int>(720 / s), s, 0, type);
            const pg_axis_lock cl = toC(l);
            const ReconAxis r = reconAxis(l, 0, 720);
            const pg_recon_axis cr = pg_recon_axis_of(&cl, 0, 720);
            EXPECT_TRUE(r.mode == cr.mode && r.s == cr.s && r.origin == cr.origin && r.size == cr.size)
                    << "recon axis s=" << s;
        }
    // floatToHalf on every half's value, between them and outside the range.
    for (uint32_t h = 0; h <= 0xffff; h += 3) {
        const float v = halfToFloat(static_cast<uint16_t>(h));
        if (!std::isfinite(v)) continue;
        for (float x : {v, v * 1.0003f, -v * 0.9997f}) EXPECT_EQ(floatToHalf(x), pg_float_to_half(x)) << x;
    }
    for (float x : {65519.f, 65520.f, 1e9f, -1e9f, 1e-9f, 3.0e-5f}) EXPECT_EQ(floatToHalf(x), pg_float_to_half(x)) << x;
}

// --- Planning ------------------------------------------------------------------------------------

bool same(const ResampleAxis& a, const pg_resample_axis& b) {
    return a.span0 == b.span0 && a.span1 == b.span1 && a.period == b.period && a.origin == b.origin &&
           a.sharpK == b.sharp_k && a.reconOffset == b.recon_offset && a.reconLo == b.recon_lo &&
           a.reconHi == b.recon_hi && a.locked == (b.locked != 0) && a.texel == (b.texel != 0);
}

bool same(const ReconAxis& a, const pg_recon_axis& b) {
    return a.mode == b.mode && a.s == b.s && a.origin == b.origin && a.lo == b.lo && a.hi == b.hi && a.size == b.size;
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
           same(a.reconY, b.recon_y) && a.reconstruct == (b.reconstruct != 0) && a.perPxX == b.per_px_x &&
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
    const struct {
        const AxisLock* x;
        const AxisLock* y;
    } locks[] = {{&lx, &ly}, {&none, &ly}, {&lx, &none}, {&none, &none}, {&small, &ly}};
    const double scales[][2] = {{1, 1}, {k43, k43}, {k43, 4.0 / 3.0}, {5.0 / 6.0, 1.0}};
    const Rect bounds[] = {Rect{0, 0, 720, 720}, Rect{0, 0, 320, 240}, Rect{10, 20, 700, 600}};
    int planned = 0, cases = 0;
    for (const Affine& lt : maps)
        for (const Affine& ld : displays)
            for (const auto& lk : locks)
                for (const auto& sc : scales)
                    for (const Rect& b : bounds)
                        for (int flags = 0; flags < 4; flags++) {
                            const bool analyse = flags & 1, sharpen = flags & 2;
                            ResamplePlan p;
                            pg_resample_plan cp;
                            const pg_affine clt = toC(lt), cld = toC(ld);
                            const pg_rect cb = toC(b), cclip = toC(kPanel);
                            const pg_axis_lock cx = toC(*lk.x), cy = toC(*lk.y);
                            const bool ok = planResample(lt, ld, b, kPanel, sc[0], sc[1], 720, 720, *lk.x, *lk.y,
                                                         analyse, sharpen, &p);
                            const bool cok = pg_plan_resample(&clt, &cld, &cb, &cclip, sc[0], sc[1], 720, 720, &cx,
                                                              &cy, analyse, sharpen, &cp) != 0;
                            cases++;
                            EXPECT_EQ(ok, cok) << "plan " << cases;
                            if (!ok || !cok) continue;
                            planned++;
                            EXPECT_TRUE(same(p, cp)) << "plan " << cases << " differs";
                            NativeView v;
                            pg_native_view cv;
                            const bool nok = planNative(p, lt, &v);
                            const bool cnok = pg_plan_native(&cp, &clt, &cv) != 0;
                            EXPECT_EQ(nok, cnok) << "native view " << cases;
                            if (nok && cnok) EXPECT_TRUE(same(v, cv)) << "native view " << cases << " differs";
                        }
    EXPECT_GT(planned, 100);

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
                pg_grid cg;
                cg.s = s;
                cg.origin = origin;
                cg.n = 200;
                cg.type = type == GridType::Plateau ? PG_PLATEAU : PG_BILINEAR;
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
    const AxisLock* all[] = {&a, &bob, &none};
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
}

}  // namespace parity
}  // namespace
}  // namespace android::renderengine::skia::pixelgrid
