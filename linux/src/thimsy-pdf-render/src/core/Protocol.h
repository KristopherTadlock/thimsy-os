// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-pdf-render's protocol and pixel work (linux/docs/manuals.md, "The helper's protocol";
// DECISIONS.md CU-PDF). Pure: no Poppler, no I/O, so the tests run without either.
//
// One helper serves one document, named on its command line. Its standard input carries requests
// and its standard output replies, one ASCII line each, ending with '\n':
//
//   at start               "ok <pages>" | "error password" | "error open"
//   "size <page>"          "ok <width> <height>": the page's size in points as it is shown (after
//                          its /Rotate), three decimals | "error page"
//   "render <page> <w> <h>"
//                          "ok <w> <h>" then exactly w*h*4 bytes: RGBA rows, top first, opaque, the
//                          page on white, drawn to fill w x h | "error page" | "error render"
//   "quit"                 no reply; the helper exits. So does it at the end of its input.
//   anything else          "error request"
//
// Pages count from 0. w and h are 1 to kMaxDim. The caller (Nano, platform/linux/Pdf.cpp) picks the
// size; the helper never draws larger than it was asked.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace thimsy {
namespace pdfrender {

// The largest side of a page drawn, in pixels: 4096 x 4096 x 4 bytes is 64 MiB at most.
constexpr int kMaxDim = 4096;
// The longest request line read (a longer one ends the helper).
constexpr size_t kMaxLine = 128;
// The highest page number a request may name.
constexpr int kMaxPage = 1000000;

struct Request {
    enum Kind { Size, Render, Quit, Bad };
    Kind kind = Bad;
    int page = 0;
    int w = 0, h = 0;
};

// One request line, without its '\n'. Bad for anything that is not exactly one of the three forms
// with its numbers in range.
Request parseRequest(const std::string& line);

std::string openOkReply(int pages);
std::string sizeReply(double widthPt, double heightPt);
std::string renderHeader(int w, int h);
std::string errorReply(const char* why);   // "error <why>\n"

// The size a page is shown at, in points, from its crop box and its /Rotate (0, 90, 180 or 270;
// anything else as 0): a quarter turn swaps the sides. Sides under 1 point count as 1.
void shownSize(double boxW, double boxH, int rotate, double* w, double* h);

// The resolutions (dots per inch) that draw a page shown at shownW x shownH points into w x h
// pixels.
void resolutionFor(double shownW, double shownH, int w, int h, double* xres, double* yres);

// Converts a drawn image to the reply's pixels: src is srcH rows of srcStride bytes, each pixel one
// native-endian 32-bit word 0xAARRGGBB (Poppler's argb32); dst gets w x h RGBA pixels with alpha
// 0xFF. Where the image is smaller than w x h the rest is white; where it is larger it is cut.
void argb32ToRgba(const uint8_t* src, int srcW, int srcH, int srcStride, int w, int h, uint8_t* dst);

}  // namespace pdfrender
}  // namespace thimsy
