// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Stands in for Android's ThimsyBorderGrid.h under Android's own ThimsyBorderGrid_test.cpp, so its tests
// run on the C port (nano/shade/BorderGrid.h) and, in step with it, on Android's C++: every readback and
// every frame goes through both, whatever they decide must be the same bit for bit, and the test sees the
// C port's answer. Android's types stay (its header is included below, with its functions renamed).

#pragma once

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include "BorderGrid.h"
#include "ThimsyGridBorder.h"
#include "ThimsyPixelGrid.h"
#include "pixel_grid_convert.h"

#include "android_border_names.h"
#include "pixelgrid/ThimsyBorderGrid.h"
#undef borderLock
#undef borderGrids
#undef locksOf
#undef LayerGrids
#undef planFrame
#undef formatState
#undef formatBorder

namespace android::renderengine::skia::pixelgrid {
namespace parity {

inline AxisLock fromC(const pg_axis_lock& c) {
    AxisLock l;
    l.locked = c.locked != 0;
    l.bob = c.bob != 0;
    l.grid.s = c.grid.s;
    l.grid.origin = c.grid.origin;
    l.grid.n = c.grid.n;
    l.grid.type = c.grid.type == PG_PLATEAU ? GridType::Plateau
            : c.grid.type == PG_SHARP       ? GridType::Sharp
                                            : GridType::Bilinear;
    l.grid.ramp = c.grid.ramp;
    l.grid.smooth = c.grid.smooth != 0;
    l.tapLo = c.tap_lo;
    l.tapHi = c.tap_hi;
    return l;
}

inline BorderCase fromC(bg_case c) {
    return c == BG_LOCKED ? BorderCase::Locked
            : c == BG_DETAIL    ? BorderCase::Detail
            : c == BG_SAME_SIZE ? BorderCase::SameSize
                                : BorderCase::None;
}

inline bg_case toC(BorderCase c) {
    return c == BorderCase::Locked ? BG_LOCKED
            : c == BorderCase::Detail   ? BG_DETAIL
            : c == BorderCase::SameSize ? BG_SAME_SIZE
                                        : BG_NONE;
}

inline pg_irect toC(const IRect& r) {
    pg_irect c;
    c.left = r.left;
    c.top = r.top;
    c.right = r.right;
    c.bottom = r.bottom;
    return c;
}

inline bg_buffer toC(const LayerBuffer& b) {
    bg_buffer c;
    c.generation = b.generation;
    c.image_w = b.imageW;
    c.image_h = b.imageH;
    c.region = toC(b.region);
    c.turned = b.turned ? 1 : 0;
    return c;
}

inline BorderGrids fromC(const bg_grids& c) {
    BorderGrids g;
    g.x = fromC(c.x);
    g.y = fromC(c.y);
    g.crop = fromC(c.crop);
    g.custom = fromC(c.custom);
    return g;
}

inline GridView fromC(const bg_view& c) {
    GridView v;
    v.generation = c.generation;
    v.x = fromC(c.x);
    v.y = fromC(c.y);
    v.wantLines = c.want_lines != 0;
    v.plan = c.plan;
    v.border = c.border;
    v.grids = fromC(c.grids);
    v.shownX = c.shown_x != 0;
    v.shownY = c.shown_y != 0;
    return v;
}

inline bg_view toC(const GridView& v) {
    bg_view c;
    bg_view_init(&c);
    c.generation = v.generation;
    c.x = toC(v.x);
    c.y = toC(v.y);
    c.want_lines = v.wantLines ? 1 : 0;
    c.plan = v.plan;
    c.border = v.border;
    c.grids.x = toC(v.grids.x);
    c.grids.y = toC(v.grids.y);
    c.grids.crop = toC(v.grids.crop);
    c.grids.custom = toC(v.grids.custom);
    c.shown_x = v.shownX ? 1 : 0;
    c.shown_y = v.shownY ? 1 : 0;
    return c;
}

inline bool same(const tgb_plan& a, const tgb_plan& b) {
    if (a.serial != b.serial || a.run_count != b.run_count || a.every != b.every || a.wait != b.wait ||
        a.still != b.still || a.detector != b.detector) {
        return false;
    }
    for (int r = 0; r < a.run_count; r++) {
        if (a.run[r].columns != b.run[r].columns || a.run[r].first != b.run[r].first || a.run[r].step != b.run[r].step ||
            a.run[r].count != b.run[r].count || a.run[r].role != b.run[r].role) {
            return false;
        }
    }
    return true;
}

inline bool same(const tgb_multiple& a, const tgb_multiple& b) {
    return a.decided == b.decided && a.factor == b.factor && a.phase == b.phase;
}

inline bool same(const tgb_border& a, const tgb_border& b) {
    if (!a.valid || !b.valid) return !a.valid && !b.valid;
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height && a.frame_width == b.frame_width &&
           a.frame_height == b.frame_height && a.rotation == b.rotation && a.mirrored == b.mirrored &&
           same(a.mx, b.mx) && same(a.my, b.my) && a.tiles == b.tiles && a.conflicting == b.conflicting;
}

inline bool same(const BorderGrids& a, const bg_grids& b) {
    return same(a.x, b.x) && same(a.y, b.y) && toC(a.crop) == b.crop && toC(a.custom) == b.custom;
}

inline bool same(const GridView& a, const bg_view& b) {
    return a.generation == b.generation && same(a.x, b.x) && same(a.y, b.y) && a.wantLines == (b.want_lines != 0) &&
           same(a.plan, b.plan) && same(a.border, b.border) && same(a.grids, b.grids) &&
           a.shownX == (b.shown_x != 0) && a.shownY == (b.shown_y != 0);
}

inline std::string stateOf(const bg_view& v, bool customPreset, bool texelX, bool texelY) {
    char buf[256];
    bg_format_state(&v, customPreset, texelX, texelY, buf, sizeof(buf));
    return buf;
}

struct Free {
    void operator()(void* p) const { std::free(p); }
};
template <class T>
std::unique_ptr<T, Free> zeroed(size_t n = 1) {
    return std::unique_ptr<T, Free>(static_cast<T*>(std::calloc(n, sizeof(T))));
}

} // namespace parity

inline AxisLock borderLock(const tgb_axis& axis) {
    const pg_axis_lock c = bg_border_lock(&axis);
    EXPECT_TRUE(parity::same(androidBorderLock(axis), c)) << parity::describe(c);
    return parity::fromC(c);
}

inline BorderGrids borderGrids(const tgb_border& border, const IRect& region, int imageW, int imageH) {
    static const auto ws = parity::zeroed<bg_workspace>();
    const pg_irect r = parity::toC(region);
    const bg_grids c = bg_border_grids(&border, &r, imageW, imageH, ws.get());
    EXPECT_TRUE(parity::same(androidBorderGrids(border, region, imageW, imageH), c))
            << androidFormatBorder(border) << ": " << parity::describe(c.x) << " " << parity::describe(c.y);
    return parity::fromC(c);
}

inline FrameLocks locksOf(const GridView& view, bool customPreset) {
    const FrameLocks a = androidLocksOf(view, customPreset);
    const bg_view c = parity::toC(view);
    pg_axis_lock x, y;
    bg_locks_of(&c, customPreset, &x, &y);
    EXPECT_TRUE(parity::same(a.x, x) && parity::same(a.y, y)) << parity::describe(x) << " " << parity::describe(y);
    return {parity::fromC(x), parity::fromC(y)};
}

inline std::string formatState(const GridView& view, bool customPreset, bool texelX, bool texelY) {
    const std::string c = parity::stateOf(parity::toC(view), customPreset, texelX, texelY);
    EXPECT_EQ(androidFormatState(view, customPreset, texelX, texelY), c);
    return c;
}

inline std::string formatBorder(const tgb_border& border) {
    char c[200];
    bg_format_border(&border, c, sizeof(c));
    EXPECT_EQ(androidFormatBorder(border), std::string(c));
    return c;
}

class LayerGrids {
public:
    using Analysed = AndroidLayerGrids::Analysed;

    LayerGrids()
          : mC(parity::zeroed<bg_layer>()),
            mX(parity::zeroed<pg_profile>()),
            mY(parity::zeroed<pg_profile>()),
            mLinesX(parity::zeroed<float>(PG_LINES_LEN)),
            mLinesY(parity::zeroed<float>(PG_LINES_LEN)) {
        bg_layer_init(mC.get(), nullptr);
        mX->lines = mLinesX.get();
        mY->lines = mLinesY.get();
        check("start");
    }

    Analysed pushProfiles(const LayerBuffer& buffer, uint32_t frame, const AxisProfile& horizontal,
                          const AxisProfile& vertical, int64_t timeNs) {
        const Analysed a = mAndroid.pushProfiles(buffer, frame, horizontal, vertical, timeNs);
        const bg_buffer b = parity::toC(buffer);
        int reset = 0;
        parity::toC(horizontal, mX.get());
        parity::toC(vertical, mY.get());
        const int used = bg_push_profiles(mC.get(), &b, frame, mX.get(), mY.get(), timeNs, &reset);
        EXPECT_TRUE(a.used == (used != 0) && a.reset == (reset != 0)) << "profiles of frame " << frame;
        check("profiles");
        Analysed c;
        c.used = used != 0;
        c.reset = reset != 0;
        return c;
    }

    bool pushLines(const LayerBuffer& buffer, uint32_t frame, bool customPreset, const tgb_plan& plan,
                   const uint8_t* rgba, size_t rowBytes) {
        const bool a = mAndroid.pushLines(buffer, frame, customPreset, plan, rgba, rowBytes);
        const bg_buffer b = parity::toC(buffer);
        const bool c = bg_push_lines(mC.get(), &b, frame, customPreset, &plan, rgba, rowBytes) != 0;
        EXPECT_EQ(a, c) << "lines of frame " << frame;
        check("lines");
        return c;
    }

    const GridView& view() const { return mView; }
    const PixelGridTracker& tracker() const { return mAndroid.tracker(); }
    tgb_state readerState() const {
        EXPECT_EQ(static_cast<int>(mAndroid.readerState()), static_cast<int>(tgb_state_of(&mC->reader)));
        return tgb_state_of(&mC->reader);
    }

private:
    void check(const char* what) {
        const GridView& a = mAndroid.view();
        const bg_view& c = mC->view;
        mView = parity::fromC(c);
        EXPECT_TRUE(parity::same(a, c)) << what << ": Android has " << androidFormatState(a, false, false, false) << ", plan "
                                        << a.plan.serial << "; the port " << parity::stateOf(c, false, false, false)
                                        << ", plan " << c.plan.serial;
        const PixelGridTracker& t = mAndroid.tracker();
        EXPECT_TRUE(parity::same(t.horizontal(), mC->tracker.x.lock) && parity::same(t.vertical(), mC->tracker.y.lock))
                << what << ": the trackers";
    }

    AndroidLayerGrids mAndroid;
    std::unique_ptr<bg_layer, parity::Free> mC;
    std::unique_ptr<pg_profile, parity::Free> mX, mY;
    std::unique_ptr<float, parity::Free> mLinesX, mLinesY;
    GridView mView;
};

inline FramePlan planFrame(const GridView& view, const LayerBuffer& buffer, bool customPreset, bool readBorder,
                           bool newFrame, int linesInFlight, bool linesLost, tgb_pace* pace) {
    tgb_pace pa = *pace;
    const FramePlan a = androidPlanFrame(view, buffer, customPreset, readBorder, newFrame, linesInFlight, linesLost, &pa);
    const bg_view cv = parity::toC(view);
    const bg_buffer cb = parity::toC(buffer);
    bg_frame_plan c;
    bg_plan_frame(&cv, &cb, customPreset, readBorder, newFrame, linesInFlight, linesLost, pace, &c);
    EXPECT_TRUE(parity::same(a.plan, c.plan) && a.lines == (c.lines != 0) && a.detector == (c.detector != 0) &&
                parity::same(a.x, c.x) && parity::same(a.y, c.y) && pa.serial == pace->serial &&
                pa.frames == pace->frames && pa.issued == pace->issued)
            << "the frame's plan: Android's serial " << a.plan.serial << ", the port's " << c.plan.serial;
    FramePlan f;
    f.plan = c.plan;
    f.lines = c.lines != 0;
    f.detector = c.detector != 0;
    f.x = parity::fromC(c.x);
    f.y = parity::fromC(c.y);
    return f;
}

} // namespace android::renderengine::skia::pixelgrid
