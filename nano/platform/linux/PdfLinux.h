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

// Linux's PDF renderer (platform/seams/Pdf.h; CU-PDF, linux/docs/manuals.md): the pieces of
// platform/linux/Pdf.cpp its test drives without the real helper (tests/pdf_test.cpp).
//
// The helper is thimsy-pdf-render (linux/src/thimsy-pdf-render, MIT source, a GPL binary because it
// links Poppler: OA-43). Nano starts one per open manual, "thimsy-pdf-render <file>", with its
// standard input and output on one end of a socket pair, and speaks the protocol of
// linux/docs/manuals.md, "The helper's protocol" (written here from that text: I5, no code of the
// helper is copied or linked):
//
//   helper, at start   "ok <pages>" | "error password" | "error open"
//   "size <page>"      "ok <width> <height>" (points, after the page's rotation) | "error <why>"
//   "render <page> <w> <h>"
//                      "ok <w> <h>" then exactly w*h*4 bytes, RGBA rows, opaque | "error <why>"
//   "quit", or the socket closed: the helper exits.
//
// A line is ASCII and ends with '\n'. A reply that is late, malformed or of the wrong size ends the
// helper: the document is then dead, and each later page is a page that can't be shown.
#pragma once

#include <string>

#include "platform/seams/Pdf.h"

namespace nanolinux {
namespace pdf {

constexpr const char* kHelperPath = "/usr/libexec/thimsy/thimsy-pdf-render";
// The longest the helper may take: to open a file (a large scan is parsed whole), to give a page's
// size, to draw one page at up to kPdfMaxDim (a scanned page at 4096 px on an A55 core; TODO Phase 0,
// CU-PDF-7: measure page turns on a 1 GB RK3566 and lower these if a hung helper is noticed late).
constexpr int kOpenTimeoutMs = 30000;
constexpr int kSizeTimeoutMs = 10000;
constexpr int kRenderTimeoutMs = 30000;
// How long a closing helper has to exit after "quit" before it is killed.
constexpr int kQuitGraceMs = 500;
// The longest line either side writes.
constexpr size_t kMaxLine = 128;

// The helper started for each document (kHelperPath unless a test set another). Not thread-safe:
// tests set it before any document is open.
void setHelperForTests(const std::string& path);
const std::string& helperPath();

// The helper's first line. True with *pages for "ok <pages>" (0 to 1,000,000); false with *err for
// "error password" (Password) or anything else (Open).
bool parseOpenReply(const std::string& line, int* pages, nanoseam::PdfErr* err);
// "ok <width> <height>": true with both sizes, each clamped to at least 1 point; false otherwise,
// and for a size that is not finite or over 1,000,000 points.
bool parseSizeReply(const std::string& line, float* pw, float* ph);
// "ok <w> <h>" for the size asked: true only when both match.
bool parseRenderReply(const std::string& line, int w, int h);

}  // namespace pdf
}  // namespace nanolinux
