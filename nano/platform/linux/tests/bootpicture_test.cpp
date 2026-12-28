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
// The boot screen's picture in Nano's first buffer (display/BootPicture.h): painted before the display
// is known to anything else, at the panel's own turn, only at a start, until the menu's first flip.
#include "display/BootPicture.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <drm.h>
#include <drm_mode.h>
#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include "compat_test_util.h"

using namespace nanolinux::display;

namespace {

constexpr uint32_t kFill = 0xFF1A0D0Du, kBgPx = 0xFF1A1A2Eu, kWhite = 0xFFFFFFFFu;

// Connector 42 of card 9 has the property "panel orientation", "Right Side Up" (the RG ARC-D's).
int orientationIoctl(int fd, unsigned long request, void* arg) {
    if (fd != 9) return -1;
    if (request == DRM_IOCTL_MODE_OBJ_GETPROPERTIES) {
        auto* op = static_cast<drm_mode_obj_get_properties*>(arg);
        if (op->obj_id != 42) return -1;
        if (op->count_props >= 1 && op->props_ptr) {
            *reinterpret_cast<uint32_t*>((uintptr_t)op->props_ptr) = 7;
            *reinterpret_cast<uint64_t*>((uintptr_t)op->prop_values_ptr) = 3;
        }
        op->count_props = 1;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_GETPROPERTY) {
        auto* gp = static_cast<drm_mode_get_property*>(arg);
        snprintf(gp->name, sizeof(gp->name), "panel orientation");
        gp->flags = DRM_MODE_PROP_ENUM;
        if (gp->count_enum_blobs >= 1 && gp->enum_blob_ptr) {
            auto* e = reinterpret_cast<drm_mode_property_enum*>((uintptr_t)gp->enum_blob_ptr);
            e->value = 3;
            snprintf(e->name, sizeof(e->name), "Right Side Up");
        }
        gp->count_enum_blobs = 1;
        return 0;
    }
    return -1;
}

struct Buffer {
    int w, h;
    std::vector<uint32_t> px;
    Buffer(int w_, int h_) : w(w_), h(h_), px((size_t)w_ * h_, kFill) {}
    nanoboot::Surface surface() {
        nanoboot::Surface s;
        s.pixels = px.data();
        s.w = w;
        s.h = h;
        s.pitch = (size_t)w * 4;
        return s;
    }
    uint32_t at(int x, int y) const { return px[(size_t)y * w + x]; }
    bool untouched() const {
        for (uint32_t p : px)
            if (p != kFill) return false;
        return true;
    }
};

class BootPictureTest : public compat_test::StoreTest {
 protected:
    // An 8 x 6 picture; its line at y 5: "menu" at x 0 (German: x 1), "theme" at x 2.
    void SetUp() override {
        StoreTest::SetUp();
        const uint8_t bg[3] = {0x1a, 0x1a, 0x2e};
        nanoboot::BootPackWriter w(8, 6, bg);
        ASSERT_TRUE(w.strip("menu", "en", nanoboot::Box{0, 5, 1, 1}, {255}));
        ASSERT_TRUE(w.strip("menu", "de", nanoboot::Box{1, 5, 1, 1}, {255}));
        ASSERT_TRUE(w.strip("theme", "en", nanoboot::Box{2, 5, 1, 1}, {255}));
        const std::vector<uint8_t> bytes = w.bytes();
        FILE* f = fopen((dir_ / "8x6.pack").c_str(), "wb");
        ASSERT_TRUE(f != nullptr);
        fwrite(bytes.data(), 1, bytes.size(), f);
        fclose(f);
        o.packDir = dir_.path();
        o.statusFile = dir_ / "status";
        o.fbconRotatePath = dir_ / "fbcon";
        o.ioctl = orientationIoctl;
        put("status", "services\n");
    }
    void put(const std::string& name, const std::string& text) {
        FILE* f = fopen((dir_ / name).c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs(text.c_str(), f);
        fclose(f);
    }
    BootPicture::Options o;
};

}  // namespace

// The panel's turn comes from the connector handed over: nothing of the display is lit yet.
TEST_F(BootPictureTest, PaintsAtThePanelsTurn) {
    property_set("persist.gammaos.nano.orientation", "portrait");   // the home's own turn is not the picture's
    BootPicture p(o);
    Buffer b(6, 8);
    p.paint(9, 42, false, b.surface());
    EXPECT_EQ(b.at(0, 0), kWhite);   // (0, 5) of the picture, 90 clockwise: x = 6 - 1 - 5, y = 0
    EXPECT_EQ(b.at(5, 0), kBgPx);
    EXPECT_EQ(p.turnOf(9, 42), 90);
}

TEST_F(BootPictureTest, AMonitorIsNeverTurned) {
    BootPicture p(o);
    Buffer b(8, 6);
    p.paint(9, 42, true, b.surface());
    EXPECT_EQ(b.at(0, 5), kWhite);
}

TEST_F(BootPictureTest, TheLineFollowsTheStartUntilTheFirstFlip) {
    property_set("persist.sys.locale", "de-AT");
    BootPicture p(o);
    Buffer b(8, 6);
    p.paint(9, 42, true, b.surface());
    EXPECT_EQ(b.at(1, 5), kWhite);       // "menu" in German
    put("deferred-start", "2.5\n");      // the deferred services start right after the splash: no change
    p.status("theme", {b.surface()});
    EXPECT_EQ(b.at(1, 5), kBgPx);
    EXPECT_EQ(b.at(2, 5), kWhite);
    const std::vector<uint32_t> before = b.px;
    p.finish();
    p.status("menu", {b.surface()});
    EXPECT_EQ(b.px, before);
    Buffer later(8, 6);                  // a take-back after a game, in the same process
    p.paint(9, 42, true, later.surface());
    EXPECT_TRUE(later.untouched());
}

TEST_F(BootPictureTest, NothingAfterAGame) {
    property_set(kMenuShownKey, "1");    // a Nano of this boot has shown its menu
    BootPicture p(o);
    Buffer b(8, 6);
    p.paint(9, 42, true, b.surface());
    EXPECT_TRUE(b.untouched());
    // Decided at the first splash: a later one in this process paints nothing either.
    property_set(kMenuShownKey, "");
    p.paint(9, 42, true, b.surface());
    EXPECT_TRUE(b.untouched());
}

TEST_F(BootPictureTest, NothingWithoutTheInitScriptsOrThePack) {
    unlink((dir_ / "status").c_str());
    BootPicture none(o);
    Buffer b(8, 6);
    none.paint(9, 42, true, b.surface());
    EXPECT_TRUE(b.untouched());
    put("status", "services\n");
    o.packDir = dir_ / "nowhere";
    BootPicture unpacked(o);
    unpacked.paint(9, 42, true, b.surface());
    unpacked.status("theme", {b.surface()});
    EXPECT_TRUE(b.untouched());
}

// A display that refused its mode: its buffer is unmapped (freed here, so the sanitizer sees a write),
// and another may get the same address at another size.
TEST_F(BootPictureTest, ABufferWhoseModesetFailedIsNotWritten) {
    ASSERT_EQ(::link((dir_ / "8x6.pack").c_str(), (dir_ / "default.pack").c_str()), 0);   // for the other sizes
    BootPicture p(o);
    std::unique_ptr<Buffer> refused(new Buffer(80, 60));
    p.paint(9, 41, true, refused->surface());
    refused.reset();
    Buffer panel(8, 6);
    p.paint(9, 43, true, panel.surface());
    p.status("theme", {panel.surface()});
    EXPECT_EQ(panel.at(2, 5), kWhite);

    Buffer pixels(12, 10);               // the refused one was 12 x 10, the panel at its address 8 x 6
    BootPicture again(o);
    again.paint(9, 41, true, pixels.surface());
    nanoboot::Surface small = pixels.surface();
    small.w = 8;
    small.h = 6;
    small.pitch = 32;
    again.paint(9, 43, true, small);
    const std::vector<uint32_t> before = pixels.px;
    again.status("theme", {small});
    EXPECT_EQ(pixels.px[5 * 8 + 2], kWhite);
    for (size_t i = 8 * 6; i < before.size(); i++) ASSERT_EQ(pixels.px[i], before[i]) << i;
}

TEST_F(BootPictureTest, TheTurnsSources) {
    BootPicture p(o);
    EXPECT_EQ(p.turnOf(9, 41), 0);       // a connector without the property, and nothing else says
    put("fbcon", "3\n");
    EXPECT_EQ(p.turnOf(9, 41), 270);
    property_set("ro.thimsy.device.panel.rotation", "180");
    EXPECT_EQ(p.turnOf(9, 41), 180);
}
