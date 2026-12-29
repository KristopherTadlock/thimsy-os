// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The pixel grid's cost per frame, build 47's detector against the one with grids under 1.5 texels
// per pixel (make bench-grid; the owner's rule "no performance regressions", CU-GRID-6). The same
// file is built twice: against the shared C detector as linux-next had it before GRID
// (nano/shade/PixelGrid.c at GRID_BASE_REV, build 47's rules) and against today's. Each run times
// pg_tracker_push, the worker thread's work per frame, on 240 distinct frames of each content type,
// the frames made by Android's own generator (ThimsyPixelGrid_test.cpp, as pixel_grid_parity.cpp uses
// it) and their profiles computed before the clock starts. Today's detector gets the raw lines only
// on the frames whose Pass A the tracker asked for two frames before, as the hook reads them.
//
// The content types are Android's own measurement's (pixel_grid_plan.md section 16): a coarse
// 320x224 game (bilinear, nearest and sharp bilinear), smooth 3D, a 2x PS2 picture, and 512x448 and
// 640x480 games (bilinear, and nearest). Pass criterion, by the owner's rule: today's mean is at or
// below build 47's for every type, within the timer's noise (the bench prints both; the integrator
// reads them). The GPU passes' cost (Pass A's four or twenty rows, Pass B from tables) is device
// check SL-10 on RK3566 and H700, not this bench.
//
// Written, not yet compiled (OA-36).

#include "pixel_grid_body.cpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <vector>

#include "PixelGrid.h"

namespace android::renderengine::skia::pixelgrid {
namespace {
namespace bench {

struct Content {
    const char* name;
    std::function<Frame(int)> frame;
};

void toC(const AxisProfile& a, pg_profile* p, bool withLines) {
    p->n = a.size();
    for (int j = 0; j < a.size(); j++) {
        p->e[j] = a.e[j];
        p->f[j] = a.f[j];
        p->max_r[j] = a.maxR[j];
        p->max_g[j] = a.maxG[j];
        p->max_b[j] = a.maxB[j];
        p->range[j] = a.range[j];
    }
#ifdef PG_EXACT_LINES
    p->line_count = 0;
    if (withLines && p->lines != nullptr) {
        for (size_t i = 0; i < a.lines.size() && i < static_cast<size_t>(PG_LINES_LEN); i++) p->lines[i] = a.lines[i];
        p->line_count = a.lineCount();
    }
#else
    (void)withLines;
#endif
}

void runContent(const Content& c, int frames) {
    pg_tracker* t = static_cast<pg_tracker*>(std::calloc(1, sizeof(pg_tracker)));
    pg_profile* px = static_cast<pg_profile*>(std::calloc(1, sizeof(pg_profile)));
    pg_profile* py = static_cast<pg_profile*>(std::calloc(1, sizeof(pg_profile)));
#ifdef PG_EXACT_LINES
    std::vector<float> lx(PG_LINES_LEN), ly(PG_LINES_LEN);
    px->lines = lx.data();
    py->lines = ly.data();
#endif
    std::vector<Profiles> profiles;
    for (int i = 0; i < frames; i++) profiles.push_back(profilesOf(c.frame(i)));
    pg_tracker_init(t, nullptr);
    double total = 0.0, worst = 0.0;
    int asked = 1, askedBefore = 1;
#ifdef PG_ASKED_ALL
    asked = askedBefore = PG_ASKED_ALL;
#endif
    int withLines = 0;
    for (int i = 0; i < frames; i++) {
        toC(profiles[i].x, px, askedBefore != 0);
        toC(profiles[i].y, py, askedBefore != 0);
#ifdef PG_ASKED_ALL
        px->asked = py->asked = askedBefore;
#endif
        withLines += askedBefore != 0;
        const auto start = std::chrono::steady_clock::now();
        pg_tracker_push(t, px, py, static_cast<int64_t>(i) * kFrameNs);
        const auto end = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(end - start).count();
        total += ms;
        worst = std::max(worst, ms);
        askedBefore = asked;
#ifdef PG_EXACT_LINES
        asked = pg_tracker_wants_lines(t);
#else
        asked = 0;
#endif
    }
    std::printf("%-34s %8.3f ms mean %8.3f ms worst  x=%s y=%s  (raw lines on %d of %d frames)\n", c.name,
                total / frames, worst, t->x.lock.locked ? "locked" : "-", t->y.lock.locked ? "locked" : "-",
#ifdef PG_EXACT_LINES
                withLines,
#else
                0,
#endif
                frames);
    std::free(t);
    std::free(px);
    std::free(py);
}

Frame scaled(const Native& n, Scale m) {
    Frame f = blank(720, 720);
    draw(f, n, m, 0, 90, 720, 540);
    return f;
}

TEST(GridBench, PerContentType) {
    const int frames = 240;
    const std::vector<Content> contents = {
            {"2D native 320x224 bilinear", [](int i) { return scaled(pixelArt(320, 224, 100 + i), Scale::Bilinear); }},
            {"2D native 320x224 nearest", [](int i) { return scaled(pixelArt(320, 224, 200 + i), Scale::Nearest); }},
            {"2D native 320x224 sharp bilinear", [](int i) { return scaled(pixelArt(320, 224, 300 + i), Scale::Sharp); }},
            {"3D upscaled (smooth)",
             [](int i) {
                 Frame f = blank(720, 720);
                 drawPhoto(f, 400 + i, 0, 90, 720, 540, 0.0);
                 return f;
             }},
            {"PS2 at 2x (1024x896 shown)", [](int i) { return scaled(pixelArt(1024, 896, 500 + i), Scale::Bilinear); }},
            {"PS2/GameCube 512x448 bilinear", [](int i) { return scaled(pixelArt(512, 448, 600 + i), Scale::Bilinear); }},
            {"PS2/GameCube 512x448 nearest", [](int i) { return scaled(pixelArt(512, 448, 700 + i), Scale::Nearest); }},
            {"480i 640x480 bilinear", [](int i) { return scaled(pixelArt(640, 480, 800 + i), Scale::Bilinear); }},
    };
#ifdef PG_EXACT_LINES
    std::printf("pixel grid, today's detector (grids from 1.1 texels per pixel)\n");
#else
    std::printf("pixel grid, build 47's detector (grids from 1.5 texels per pixel)\n");
#endif
    for (const Content& c : contents) runContent(c, frames);
}

}  // namespace bench
}  // namespace
}  // namespace android::renderengine::skia::pixelgrid
