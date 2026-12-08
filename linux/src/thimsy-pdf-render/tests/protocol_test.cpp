// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The helper's protocol and pixel work (core/Protocol.h), without Poppler: the requests it accepts
// and refuses, its replies, the shown size of a rotated page, the resolutions and the argb32 copy.

#include <cstring>
#include <string>
#include <vector>

#include "core/Protocol.h"
#include "gtest/gtest.h"

using namespace thimsy::pdfrender;

TEST(Protocol, Requests) {
    Request r = parseRequest("size 0");
    EXPECT_EQ(r.kind, Request::Size);
    EXPECT_EQ(r.page, 0);
    r = parseRequest("size 12");
    EXPECT_EQ(r.kind, Request::Size);
    EXPECT_EQ(r.page, 12);
    r = parseRequest("render 3 640 480");
    ASSERT_EQ(r.kind, Request::Render);
    EXPECT_EQ(r.page, 3);
    EXPECT_EQ(r.w, 640);
    EXPECT_EQ(r.h, 480);
    EXPECT_EQ(parseRequest("render 0 4096 4096").kind, Request::Render);
    EXPECT_EQ(parseRequest("render 0 1 1").kind, Request::Render);
    EXPECT_EQ(parseRequest("quit").kind, Request::Quit);
}

TEST(Protocol, BadRequests) {
    for (const char* bad : {"", "size", "size -1", "size +1", "size 01", "size 1 2", "size x", "size  1",
                            " size 1", "size 1 ", "render 0 640", "render 0 0 480", "render 0 640 0",
                            "render 0 4097 10", "render 0 10 4097", "render 1000001 1 1", "quit now",
                            "QUIT", "size 1\r", "size 9999999999", "hello"}) {
        EXPECT_EQ(parseRequest(bad).kind, Request::Bad) << "'" << bad << "'";
    }
    EXPECT_EQ(parseRequest(std::string(kMaxLine + 1, 'a')).kind, Request::Bad);
}

TEST(Protocol, Replies) {
    EXPECT_EQ(openOkReply(3), "ok 3\n");
    EXPECT_EQ(openOkReply(0), "ok 0\n");
    EXPECT_EQ(sizeReply(612.0, 792.0), "ok 612.000 792.000\n");
    EXPECT_EQ(sizeReply(595.2756, 841.8898), "ok 595.276 841.890\n");
    EXPECT_EQ(renderHeader(640, 480), "ok 640 480\n");
    EXPECT_EQ(errorReply("page"), "error page\n");
    EXPECT_EQ(errorReply("password"), "error password\n");
}

TEST(Protocol, ShownSize) {
    double w = 0, h = 0;
    shownSize(612, 792, 0, &w, &h);
    EXPECT_EQ(w, 612.0);
    EXPECT_EQ(h, 792.0);
    shownSize(200, 100, 90, &w, &h);
    EXPECT_EQ(w, 100.0);
    EXPECT_EQ(h, 200.0);
    shownSize(200, 100, 180, &w, &h);
    EXPECT_EQ(w, 200.0);
    EXPECT_EQ(h, 100.0);
    shownSize(200, 100, 270, &w, &h);
    EXPECT_EQ(w, 100.0);
    EXPECT_EQ(h, 200.0);
    shownSize(200, 100, 45, &w, &h);   // not a quarter turn: as 0
    EXPECT_EQ(w, 200.0);
    shownSize(0, -5, 0, &w, &h);
    EXPECT_EQ(w, 1.0);
    EXPECT_EQ(h, 1.0);
}

TEST(Protocol, Resolutions) {
    double x = 0, y = 0;
    resolutionFor(612, 792, 612, 792, &x, &y);
    EXPECT_DOUBLE_EQ(x, 72.0);
    EXPECT_DOUBLE_EQ(y, 72.0);
    resolutionFor(612, 792, 1224, 396, &x, &y);
    EXPECT_DOUBLE_EQ(x, 144.0);
    EXPECT_DOUBLE_EQ(y, 36.0);
    resolutionFor(0, 0, 10, 10, &x, &y);
    EXPECT_DOUBLE_EQ(x, 720.0);
}

TEST(Protocol, Argb32ToRgba) {
    // Two pixels in a row of 12 bytes (a padded stride), one row: red half-transparent, then blue.
    std::vector<uint8_t> src(12, 0xEE);
    const uint32_t red = 0x80FF0000u, blue = 0xFF0000FFu;
    memcpy(&src[0], &red, 4);
    memcpy(&src[4], &blue, 4);
    // Asked for 3 x 2: the third column and the second row are white.
    std::vector<uint8_t> dst(3 * 2 * 4, 0);
    argb32ToRgba(src.data(), 2, 1, 12, 3, 2, dst.data());
    const std::vector<uint8_t> want = {
        0xFF, 0x00, 0x00, 0xFF,  0x00, 0x00, 0xFF, 0xFF,  0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF,  0xFF, 0xFF, 0xFF, 0xFF,  0xFF, 0xFF, 0xFF, 0xFF,
    };
    EXPECT_EQ(dst, want);
    // Larger than asked: cut to 1 x 1.
    std::vector<uint8_t> one(4, 0);
    argb32ToRgba(src.data(), 2, 1, 12, 1, 1, one.data());
    EXPECT_EQ(one, (std::vector<uint8_t>{0xFF, 0x00, 0x00, 0xFF}));
    // No image, or a stride too short for its width: all white.
    argb32ToRgba(nullptr, 2, 1, 12, 1, 1, one.data());
    EXPECT_EQ(one, (std::vector<uint8_t>{0xFF, 0xFF, 0xFF, 0xFF}));
    argb32ToRgba(src.data(), 4, 1, 12, 1, 1, one.data());
    EXPECT_EQ(one, (std::vector<uint8_t>{0xFF, 0xFF, 0xFF, 0xFF}));
}
