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

// Linux's PDF renderer (PdfLinux.h; CU-PDF) against a stand-in helper: a shell script written here
// that speaks thimsy-pdf-render's protocol (linux/docs/manuals.md) and misbehaves on cue, chosen by
// the manual's file name. Also the replies' parsing and the shared page size (pdfPageFit).

#include "PdfLinux.h"

#include <stdio.h>
#include <sys/stat.h>

#include <string>
#include <vector>

#include "compat_test_util.h"

using nanoseam::PdfDoc;
using nanoseam::PdfErr;
namespace pdf = nanolinux::pdf;

namespace {

// The stand-in. Page 2's size is refused (that page only); page 1 is drawn at the wrong size (the
// helper is then ended). With "once" a helper ends after a page it drew. Every page is 2 x 1 points,
// so a 2 x 1 box draws it at 2 x 1 pixels.
const char kHelper[] = R"(#!/bin/sh
case "$1" in
  *password*) echo "error password"; exit 0 ;;
  *damaged*) echo "error open"; exit 0 ;;
  *silent*) exit 0 ;;
esac
echo "ok 3"
while IFS= read -r line; do
  set -- $line
  case "$1" in
    size)
      if [ "$2" = 2 ]; then echo "error page"; else echo "ok 2.000 1.000"; fi ;;
    render)
      case "$PDF_TEST_MODE" in
        short) echo "ok $3 $4"; printf '\001\002\003'; exit 0 ;;
      esac
      if [ "$2" = 1 ]; then echo "ok 9 9"; continue; fi
      echo "ok $3 $4"; printf '\001\002\003\000\004\005\006\000'
      if [ "$PDF_TEST_MODE" = once ]; then exit 0; fi ;;
    quit) exit 0 ;;
    *) echo "error request" ;;
  esac
done
)";

class PdfLinuxTest : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_FALSE(dir_.path().empty());
        helper_ = dir_ / "thimsy-pdf-render";
        FILE* f = fopen(helper_.c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs(kHelper, f);
        fclose(f);
        ASSERT_EQ(chmod(helper_.c_str(), 0755), 0);
        pdf::setHelperForTests(helper_);
        unsetenv("PDF_TEST_MODE");
    }
    void TearDown() override { pdf::setHelperForTests(pdf::kHelperPath); }

    PdfDoc* open(const std::string& name, int* pages, PdfErr* err) {
        return nanoseam::pdfDocOpen(dir_ / name, pages, err);
    }

    compat_test::ScratchDir dir_;
    std::string helper_;
};

}  // namespace

TEST(PdfReplies, Open) {
    int pages = -1;
    PdfErr err = PdfErr::None;
    EXPECT_TRUE(pdf::parseOpenReply("ok 12", &pages, &err));
    EXPECT_EQ(pages, 12);
    EXPECT_EQ(err, PdfErr::None);
    EXPECT_TRUE(pdf::parseOpenReply("ok 0", &pages, &err));
    EXPECT_EQ(pages, 0);
    EXPECT_FALSE(pdf::parseOpenReply("error password", &pages, &err));
    EXPECT_EQ(err, PdfErr::Password);
    EXPECT_EQ(pages, 0);
    for (const char* bad : {"error open", "ok", "ok -1", "ok 2000000", "ok 3 4", "ok 3x", "", "OK 3"}) {
        EXPECT_FALSE(pdf::parseOpenReply(bad, &pages, &err)) << bad;
        EXPECT_EQ(err, PdfErr::Open) << bad;
    }
}

TEST(PdfReplies, SizeAndRender) {
    float w = 0, h = 0;
    EXPECT_TRUE(pdf::parseSizeReply("ok 612.000 792.000", &w, &h));
    EXPECT_FLOAT_EQ(w, 612.0f);
    EXPECT_FLOAT_EQ(h, 792.0f);
    EXPECT_TRUE(pdf::parseSizeReply("ok 0.200 0.000", &w, &h));   // at least 1 point
    EXPECT_FLOAT_EQ(w, 1.0f);
    EXPECT_FLOAT_EQ(h, 1.0f);
    for (const char* bad : {"ok 612", "ok 612 792 1", "error page", "ok nan 1", "ok inf 1", "ok 2000000 1", "ok 1 1x"})
        EXPECT_FALSE(pdf::parseSizeReply(bad, &w, &h)) << bad;
    EXPECT_TRUE(pdf::parseRenderReply("ok 640 480", 640, 480));
    EXPECT_FALSE(pdf::parseRenderReply("ok 640 481", 640, 480));
    EXPECT_FALSE(pdf::parseRenderReply("ok 640 480 ", 640, 480));
    EXPECT_FALSE(pdf::parseRenderReply("error render", 640, 480));
}

TEST(PdfPageFit, AsTheViewerAsks) {
    int w = 0, h = 0;
    // Fit the page: a Letter page in a 640 x 446 box is as high as the box.
    nanoseam::pdfPageFit(612.0f, 792.0f, 0, 640, 446, &w, &h);
    EXPECT_EQ(h, 446);
    EXPECT_EQ(w, 345);
    // Fit the width, then twice the width.
    nanoseam::pdfPageFit(612.0f, 792.0f, 1, 640, 446, &w, &h);
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 828);
    nanoseam::pdfPageFit(612.0f, 792.0f, 2, 640, 446, &w, &h);
    EXPECT_EQ(w, 1280);
    EXPECT_EQ(h, 1656);
    // Never over kPdfMaxDim on either side, never under 1.
    nanoseam::pdfPageFit(612.0f, 792.0f, 2, 4000, 3000, &w, &h);
    EXPECT_EQ(h, nanoseam::kPdfMaxDim);
    EXPECT_LE(w, nanoseam::kPdfMaxDim);
    nanoseam::pdfPageFit(1.0f, 100000.0f, 0, 640, 446, &w, &h);
    EXPECT_EQ(w, 1);
    EXPECT_EQ(h, 446);
}

TEST_F(PdfLinuxTest, NoHelperIsUnsupported) {
    pdf::setHelperForTests(dir_ / "missing-helper");
    int pages = -1;
    PdfErr err = PdfErr::None;
    EXPECT_TRUE(open("Game.pdf", &pages, &err) == nullptr);
    EXPECT_EQ(err, PdfErr::Unsupported);
    EXPECT_EQ(pages, 0);
}

TEST_F(PdfLinuxTest, OpensRendersAndCloses) {
    int pages = 0;
    PdfErr err = PdfErr::Open;
    PdfDoc* d = open("Game.pdf", &pages, &err);
    ASSERT_TRUE(d != nullptr);
    EXPECT_EQ(err, PdfErr::None);
    EXPECT_EQ(pages, 3);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_TRUE(nanoseam::pdfDocRender(d, 0, 0, 2, 1, &w, &h, &px));
    EXPECT_EQ(w, 2);
    EXPECT_EQ(h, 1);
    // Opaque whatever the helper sent.
    EXPECT_EQ(px, (std::vector<uint8_t>{1, 2, 3, 0xFF, 4, 5, 6, 0xFF}));
    // A page whose size is refused fails alone; the next page still draws.
    EXPECT_FALSE(nanoseam::pdfDocRender(d, 2, 0, 2, 1, &w, &h, &px));
    EXPECT_TRUE(px.empty());
    EXPECT_EQ(w, 0);
    ASSERT_TRUE(nanoseam::pdfDocRender(d, 0, 0, 2, 1, &w, &h, &px));
    EXPECT_EQ(px.size(), 8u);
    nanoseam::pdfDocClose(d);
    nanoseam::pdfDocClose(nullptr);
}

TEST_F(PdfLinuxTest, WrongSizeFailsThatPageOnly) {
    int pages = 0;
    PdfErr err = PdfErr::Open;
    PdfDoc* d = open("Game.pdf", &pages, &err);
    ASSERT_TRUE(d != nullptr);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    EXPECT_FALSE(nanoseam::pdfDocRender(d, 1, 0, 2, 1, &w, &h, &px));
    EXPECT_TRUE(px.empty());
    // That helper was ended; the next page is drawn by another.
    ASSERT_TRUE(nanoseam::pdfDocRender(d, 0, 0, 2, 1, &w, &h, &px));
    EXPECT_EQ(px.size(), 8u);
    nanoseam::pdfDocClose(d);
}

// The system ends the helper first when memory runs out: the manual goes on with another.
TEST_F(PdfLinuxTest, AHelperThatEndedIsStartedAgain) {
    setenv("PDF_TEST_MODE", "once", 1);
    int pages = 0;
    PdfErr err = PdfErr::Open;
    PdfDoc* d = open("Game.pdf", &pages, &err);
    ASSERT_TRUE(d != nullptr);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    for (int i = 0; i < 3; i++) {
        ASSERT_TRUE(nanoseam::pdfDocRender(d, 0, 0, 2, 1, &w, &h, &px)) << i;
        EXPECT_EQ(px.size(), 8u);
    }
    // None to start any more: the page fails, and so does the next.
    pdf::setHelperForTests(dir_ / "missing-helper");
    EXPECT_FALSE(nanoseam::pdfDocRender(d, 0, 0, 2, 1, &w, &h, &px));
    EXPECT_FALSE(nanoseam::pdfDocRender(d, 0, 0, 2, 1, &w, &h, &px));
    EXPECT_TRUE(px.empty());
    nanoseam::pdfDocClose(d);
}

TEST_F(PdfLinuxTest, PageCutShort) {
    setenv("PDF_TEST_MODE", "short", 1);
    int pages = 0;
    PdfErr err = PdfErr::Open;
    PdfDoc* d = open("Game.pdf", &pages, &err);
    ASSERT_TRUE(d != nullptr);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    EXPECT_FALSE(nanoseam::pdfDocRender(d, 0, 0, 2, 1, &w, &h, &px));
    EXPECT_TRUE(px.empty());
    EXPECT_FALSE(nanoseam::pdfDocRender(d, 0, 0, 2, 1, &w, &h, &px));
    nanoseam::pdfDocClose(d);
}

TEST_F(PdfLinuxTest, Refusals) {
    int pages = -1;
    PdfErr err = PdfErr::None;
    EXPECT_TRUE(open("password.pdf", &pages, &err) == nullptr);
    EXPECT_EQ(err, PdfErr::Password);
    EXPECT_EQ(pages, 0);
    EXPECT_TRUE(open("damaged.pdf", &pages, &err) == nullptr);
    EXPECT_EQ(err, PdfErr::Open);
    // A helper that ends without a word.
    EXPECT_TRUE(open("silent.pdf", &pages, &err) == nullptr);
    EXPECT_EQ(err, PdfErr::Open);
    // No document: nothing to draw.
    std::vector<uint8_t> px(4, 1);
    int w = 7, h = 7;
    EXPECT_FALSE(nanoseam::pdfDocRender(nullptr, 0, 0, 2, 1, &w, &h, &px));
    EXPECT_TRUE(px.empty());
    EXPECT_EQ(w, 0);
}
