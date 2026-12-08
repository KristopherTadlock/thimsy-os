// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// PopplerDoc on tests/data/two-pages.pdf (made by tests/data/make_fixture.py): the page count, the
// shown sizes (a /Rotate 90 page swaps its sides), drawing at the asked size with the right colours,
// and the refusals. Built only where poppler-cpp's development files are (Makefile, CMakeLists.txt).

#include <stdio.h>

#include <string>
#include <vector>

#include "core/Protocol.h"
#include "gtest/gtest.h"
#include "io/PopplerDoc.h"

#ifndef THIMSY_PDF_TEST_DATA
#error "THIMSY_PDF_TEST_DATA (tests/data) must be defined"
#endif

using namespace thimsy::pdfrender;

namespace {

std::string fixture() { return std::string(THIMSY_PDF_TEST_DATA) + "/two-pages.pdf"; }

struct Rgb {
    int r, g, b;
};

Rgb at(const std::vector<uint8_t>& px, int w, int x, int y) {
    const uint8_t* p = &px[((size_t)y * w + x) * 4];
    return {p[0], p[1], p[2]};
}

bool isRed(Rgb c) { return c.r > 200 && c.g < 60 && c.b < 60; }
bool isBlue(Rgb c) { return c.b > 200 && c.r < 60 && c.g < 60; }
bool isWhite(Rgb c) { return c.r > 230 && c.g > 230 && c.b > 230; }

std::string writeTemp(const std::string& name, const std::string& bytes) {
    const std::string path = testing::TempDir() + name;
    FILE* f = fopen(path.c_str(), "wb");
    if (f) {
        fwrite(bytes.data(), 1, bytes.size(), f);
        fclose(f);
    }
    return path;
}

}  // namespace

TEST(Render, OpensAndCounts) {
    PopplerDoc::OpenError err = PopplerDoc::OpenError::Open;
    std::unique_ptr<PopplerDoc> doc = PopplerDoc::open(fixture(), &err);
    ASSERT_TRUE(doc != nullptr);
    EXPECT_EQ(err, PopplerDoc::OpenError::None);
    EXPECT_EQ(doc->pages(), 2);
}

TEST(Render, ShownSizes) {
    PopplerDoc::OpenError err;
    std::unique_ptr<PopplerDoc> doc = PopplerDoc::open(fixture(), &err);
    ASSERT_TRUE(doc != nullptr);
    double w = 0, h = 0;
    ASSERT_TRUE(doc->shownSize(0, &w, &h));
    EXPECT_NEAR(w, 612.0, 0.01);
    EXPECT_NEAR(h, 792.0, 0.01);
    ASSERT_TRUE(doc->shownSize(1, &w, &h));   // 200 x 100, turned a quarter
    EXPECT_NEAR(w, 100.0, 0.01);
    EXPECT_NEAR(h, 200.0, 0.01);
    EXPECT_FALSE(doc->shownSize(2, &w, &h));
    EXPECT_FALSE(doc->shownSize(-1, &w, &h));
}

TEST(Render, PageOneLeftHalfRed) {
    PopplerDoc::OpenError err;
    std::unique_ptr<PopplerDoc> doc = PopplerDoc::open(fixture(), &err);
    ASSERT_TRUE(doc != nullptr);
    std::vector<uint8_t> px;
    ASSERT_TRUE(doc->render(0, 62, 80, &px));
    ASSERT_EQ(px.size(), (size_t)62 * 80 * 4);
    EXPECT_TRUE(isRed(at(px, 62, 10, 40)));
    EXPECT_TRUE(isWhite(at(px, 62, 50, 40)));
    for (size_t i = 3; i < px.size(); i += 4) ASSERT_EQ(px[i], 0xFF);
}

TEST(Render, RotatedPageIsTurned) {
    PopplerDoc::OpenError err;
    std::unique_ptr<PopplerDoc> doc = PopplerDoc::open(fixture(), &err);
    ASSERT_TRUE(doc != nullptr);
    std::vector<uint8_t> px;
    ASSERT_TRUE(doc->render(1, 50, 100, &px));
    ASSERT_EQ(px.size(), (size_t)50 * 100 * 4);
    // The blue half of the unrotated page is now one end, top or bottom, across the whole width.
    const Rgb top = at(px, 50, 25, 20), bottom = at(px, 50, 25, 80);
    EXPECT_TRUE((isBlue(top) && isWhite(bottom)) || (isWhite(top) && isBlue(bottom)));
    EXPECT_TRUE(isBlue(at(px, 50, 5, 20)) == isBlue(top));
    EXPECT_TRUE(isBlue(at(px, 50, 45, 20)) == isBlue(top));
}

TEST(Render, Refusals) {
    PopplerDoc::OpenError err = PopplerDoc::OpenError::None;
    EXPECT_TRUE(PopplerDoc::open(testing::TempDir() + "no-such-manual.pdf", &err) == nullptr);
    EXPECT_EQ(err, PopplerDoc::OpenError::Open);
    err = PopplerDoc::OpenError::None;
    EXPECT_TRUE(PopplerDoc::open(writeTemp("not-a-pdf.pdf", "hello, not a PDF\n"), &err) == nullptr);
    EXPECT_EQ(err, PopplerDoc::OpenError::Open);
    std::unique_ptr<PopplerDoc> doc = PopplerDoc::open(fixture(), &err);
    ASSERT_TRUE(doc != nullptr);
    std::vector<uint8_t> px;
    EXPECT_FALSE(doc->render(2, 10, 10, &px));
    EXPECT_FALSE(doc->render(0, 0, 10, &px));
    EXPECT_FALSE(doc->render(0, kMaxDim + 1, 10, &px));
    EXPECT_TRUE(px.empty());
}
