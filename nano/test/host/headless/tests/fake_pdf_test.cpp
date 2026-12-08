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

// The host's fake PDF renderer (platform/host/Pdf.cpp; CU-PDF): what opens and what does not, and,
// on linux/src/thimsy-pdf-render's fixture (two-pages.pdf, the file the real helper's render_test
// reads), the page count, the fake's own page sizes and a drawn page: its size from pdfPageFit,
// white, opaque, with its number in black at the top left. The fake draws every page as US Letter,
// turned for /Rotate 90 or 270, whatever its MediaBox: its sizes are not the real helper's.

#include <stdio.h>
#include <stdlib.h>

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "platform/seams/Pdf.h"

using nanoseam::PdfDoc;
using nanoseam::PdfErr;

namespace {

std::string repoFile(const char* rel) {
    // This file is nano/test/host/headless/tests/fake_pdf_test.cpp (compiled by its absolute path):
    // six path components up is the repository.
    std::string here = __FILE__;
    for (int i = 0; i < 6; i++) here = here.substr(0, here.find_last_of('/'));
    return here + "/" + rel;
}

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

TEST(FakePdf, OpensTheHelpersFixture) {
    int pages = 0;
    PdfErr err = PdfErr::Open;
    PdfDoc* d = nanoseam::pdfDocOpen(repoFile("linux/src/thimsy-pdf-render/tests/data/two-pages.pdf"), &pages, &err);
    ASSERT_TRUE(d != nullptr);
    EXPECT_EQ(err, PdfErr::None);
    EXPECT_EQ(pages, 2);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    // Page 1 is US Letter: fit in 640 x 446 it is 345 x 446, as on both devices.
    ASSERT_TRUE(nanoseam::pdfDocRender(d, 0, 0, 640, 446, &w, &h, &px));
    EXPECT_EQ(w, 345);
    EXPECT_EQ(h, 446);
    ASSERT_EQ(px.size(), (size_t)w * h * 4);
    for (size_t i = 3; i < px.size(); i += 4) ASSERT_EQ(px[i], 0xFF);
    EXPECT_EQ(px[((size_t)(h / 2) * w + w / 2) * 4], 0xFF);   // white in the middle
    // The "1" drawn from three frame widths in: some black at the top left.
    bool black = false;
    for (int y = 0; y < h / 8 && !black; y++)
        for (int x = 0; x < w / 4 && !black; x++) black = px[((size_t)y * w + x) * 4] == 0;
    EXPECT_TRUE(black);
    // The fake draws a /Rotate 90 page as a US Letter page turned (landscape), whatever its MediaBox,
    // so in the same box it is wider than high. The real helper shows this 200 x 100 page as
    // 100 x 200 (render_test's ShownSizes).
    ASSERT_TRUE(nanoseam::pdfDocRender(d, 1, 0, 640, 446, &w, &h, &px));
    EXPECT_GT(w, h);
    EXPECT_FALSE(nanoseam::pdfDocRender(d, 2, 0, 640, 446, &w, &h, &px));
    EXPECT_TRUE(px.empty());
    nanoseam::pdfDocClose(d);
    nanoseam::pdfDocClose(nullptr);
}

TEST(FakePdf, Refusals) {
    int pages = -1;
    PdfErr err = PdfErr::None;
    EXPECT_TRUE(nanoseam::pdfDocOpen(testing::TempDir() + "no-such.pdf", &pages, &err) == nullptr);
    EXPECT_EQ(err, PdfErr::Open);
    EXPECT_EQ(pages, 0);
    EXPECT_TRUE(nanoseam::pdfDocOpen(writeTemp("text.pdf", "hello"), &pages, &err) == nullptr);
    EXPECT_EQ(err, PdfErr::Open);
    EXPECT_TRUE(nanoseam::pdfDocOpen(writeTemp("locked.pdf", "%PDF-1.4\n<< /Encrypt 5 0 R >>\n"), &pages, &err) ==
                nullptr);
    EXPECT_EQ(err, PdfErr::Password);
    // A PDF with no page objects opens with no pages; the viewer says so.
    PdfDoc* d = nanoseam::pdfDocOpen(writeTemp("empty.pdf", "%PDF-1.4\n<< /Type /Pages /Count 0 >>\n"), &pages, &err);
    ASSERT_TRUE(d != nullptr);
    EXPECT_EQ(pages, 0);
    nanoseam::pdfDocClose(d);
}
