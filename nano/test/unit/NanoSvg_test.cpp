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

// Our changes to the vendored nanosvg (nanosvg/README.md): a damaged or made-up SVG in a theme ends
// quickly and in bounds, and an ordinary one draws as it did.

#include <gtest/gtest.h>

#include <stdint.h>

#include <string>
#include <vector>

#include "nano_test_svg.h"

namespace {

// The parser changes its text, so it gets its own copy of exactly the right size (ASan sees a read past it).
struct Svg {
    NSVGimage* img = nullptr;
    explicit Svg(const std::string& body, const std::string& size = "width=\"10\" height=\"10\" viewBox=\"0 0 10 10\"") {
        const std::string text = "<svg " + size + ">" + body + "</svg>";
        std::vector<char> buf(text.begin(), text.end());
        buf.push_back('\0');
        img = nsvgParse(buf.data(), "px", 96.0f);
    }
    ~Svg() { nsvgDelete(img); }
    Svg(const Svg&) = delete;
    Svg& operator=(const Svg&) = delete;

    int shapes() const {
        int n = 0;
        for (NSVGshape* s = img ? img->shapes : nullptr; s; s = s->next) n++;
        return n;
    }
    std::vector<uint8_t> draw(int w, int h) const {
        std::vector<uint8_t> px((size_t)w * h * 4, 0);
        NSVGrasterizer* r = nsvgCreateRasterizer();
        nsvgRasterize(r, img, 0.0f, 0.0f, 1.0f, px.data(), w, h, w * 4);
        nsvgDeleteRasterizer(r);
        return px;
    }
};

// 0xAABBGGRR, as nanosvg writes it.
uint32_t pixel(const std::vector<uint8_t>& px, int w, int x, int y) {
    const uint8_t* p = &px[((size_t)y * w + x) * 4];
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

const char kRect[] = "x=\"2\" y=\"2\" width=\"6\" height=\"6\"";

std::string rect(const std::string& more) { return std::string("<rect ") + kRect + " " + more + "/>"; }

std::string repeat(const std::string& s, int n) {
    std::string out;
    out.reserve(s.size() * (size_t)n);
    for (int i = 0; i < n; i++) out += s;
    return out;
}

}  // namespace

TEST(NanoSvg, AnOrdinaryDrawing) {
    Svg svg(rect("fill=\"#f00\""));
    ASSERT_EQ(1, svg.shapes());
    const std::vector<uint8_t> px = svg.draw(10, 10);
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 10; x++) {
            const bool in = x >= 2 && x < 8 && y >= 2 && y < 8;
            EXPECT_EQ(in ? 0xFFu : 0u, pixel(px, 10, x, y) >> 24);
        }
    EXPECT_EQ(0xFF0000FFu, pixel(px, 10, 5, 5));
}

TEST(NanoSvg, AClassThatNamesItselfEnds) {
    for (const char* css : {".a{class:a;fill:#0f0}", ".a{class:b;fill:#0f0}.b{class:a}", ".a{style:class:a;fill:#0f0}"}) {
        Svg svg(std::string("<style>") + css + "</style>" + rect("class=\"a\""));
        ASSERT_EQ(1, svg.shapes());
        EXPECT_EQ(0xFF00FF00u, svg.img->shapes->fill.color);
    }
}

TEST(NanoSvg, AStyleEndingInSpacesIsReadToItsEnd) {
    Svg svg("<style>.a{\n  fill: #0f0;\n}</style>" + rect("class=\"a\""));
    ASSERT_EQ(1, svg.shapes());
    EXPECT_EQ(0xFF00FF00u, svg.img->shapes->fill.color);
}

TEST(NanoSvg, ATransformWithoutItsArgumentsIsIgnored) {
    for (const char* t : {"translate()", "translate", "scale()", "scale(2 2 2)", "rotate()", "rotate(45 10)", "skewX()",
                          "skewY()", "matrix(1 2)", "matrix(1 2 3 4 5 6 7)"}) {
        Svg svg(rect(std::string("transform=\"") + t + "\""));
        ASSERT_EQ(1, svg.shapes());
        EXPECT_FLOAT_EQ(2.0f, svg.img->shapes->bounds[0]);
        EXPECT_FLOAT_EQ(8.0f, svg.img->shapes->bounds[3]);
    }
    Svg svg(rect("transform=\"rotate(45 10) translate(1) scale(1)\""));
    ASSERT_EQ(1, svg.shapes());
    EXPECT_FLOAT_EQ(3.0f, svg.img->shapes->bounds[0]);
    EXPECT_FLOAT_EQ(2.0f, svg.img->shapes->bounds[1]);
}

// Each of these took time by the square of its length (12 s for half a megabyte).
TEST(NanoSvg, ALongBrokenTransformIsPassedOverOnce) {
    Svg open(rect("transform=\"" + repeat("matrix(", 200000) + "\""));
    EXPECT_EQ(1, open.shapes());
    Svg many(rect("transform=\"" + repeat("scale(1 1 1 ", 100000) + ")\""));
    EXPECT_EQ(1, many.shapes());
}

TEST(NanoSvg, NumbersThatRunOffDoNotReachTheCaller) {
    Svg size("", "width=\"1e999\" height=\"10\"");
    ASSERT_TRUE(size.img != nullptr);
    EXPECT_EQ(0.0f, size.img->width);
    EXPECT_EQ(0.0f, size.img->height);

    // The shape that runs off is hidden, the one after it is drawn.
    Svg far("<rect x=\"1e999\" y=\"0\" width=\"5\" height=\"5\"/>" + rect("fill=\"rgb(1e999%, 0%, 0%)\""));
    ASSERT_EQ(2, far.shapes());
    EXPECT_EQ(0, far.img->shapes->flags & NSVG_FLAGS_VISIBLE);
    EXPECT_EQ(NSVG_FLAGS_VISIBLE, far.img->shapes->next->flags & NSVG_FLAGS_VISIBLE);
    EXPECT_EQ(0xFFu, pixel(far.draw(10, 10), 10, 5, 5) >> 24);
}

TEST(NanoSvg, AnArcTooLargeForAFloatIsALine) {
    Svg svg("<path d=\"M0 0A1e38 1e38 0 0 1 9 9\"/>");
    ASSERT_EQ(1, svg.shapes());
    ASSERT_EQ(4, svg.img->shapes->paths->npts);
    EXPECT_FLOAT_EQ(9.0f, svg.img->shapes->paths->pts[6]);
    EXPECT_FLOAT_EQ(9.0f, svg.img->shapes->paths->pts[7]);
}

TEST(NanoSvg, HugeShapesAndLinesAreDrawnInBounds) {
    Svg big("<polygon points=\"-9e8,-9e8 9e8,-9e8 9e8,9e8 -9e8,9e8\"/>");
    EXPECT_EQ(0xFFu, pixel(big.draw(10, 10), 10, 5, 5) >> 24);
    Svg wide("<path d=\"M1 1L9 5L1 9\" fill=\"none\" stroke=\"#000\" stroke-width=\"1e8\""
             " stroke-linecap=\"round\" stroke-linejoin=\"round\"/>");
    EXPECT_EQ(400u, wide.draw(10, 10).size());
}

TEST(NanoSvg, DashesTooFineToAdvanceEnd) {
    const std::string size = "width=\"200\" height=\"10\" viewBox=\"0 0 200 10\"";
    const std::string line = "<line x1=\"100\" y1=\"5\" x2=\"190\" y2=\"5\" stroke=\"#000\" stroke-width=\"4\" stroke-dasharray=";
    // At x = 100 a step of 0.000002 is lost in a float: the loop over the dashes never ended.
    EXPECT_EQ(0xFFu, pixel(Svg(line + "\"0.000002\"/>", size).draw(200, 10), 200, 150, 5) >> 24);
    const std::vector<uint8_t> px = Svg(line + "\"10 10\"/>", size).draw(200, 10);
    EXPECT_EQ(0xFFu, pixel(px, 200, 105, 5) >> 24);
    EXPECT_EQ(0u, pixel(px, 200, 115, 5) >> 24);
    EXPECT_EQ(0xFFu, pixel(px, 200, 125, 5) >> 24);
}

TEST(NanoSvg, MarkupInACommentIsNotDrawn) {
    Svg svg("<!-- <g>" + rect("") + rect("") + "</g> -->" + rect("fill=\"#0f0\""));
    ASSERT_EQ(1, svg.shapes());
    EXPECT_EQ(0xFF00FF00u, svg.img->shapes->fill.color);
    EXPECT_EQ(1, Svg(rect("") + "<!-- never closed " + rect("")).shapes());
}

TEST(NanoSvg, AViewBoxMayStartWithASpace) {
    Svg svg("<rect width=\"20\" height=\"20\"/>", "width=\"10\" height=\"10\" viewBox=\" 0 0 20 20\"");
    ASSERT_EQ(1, svg.shapes());
    EXPECT_FLOAT_EQ(10.0f, svg.img->shapes->bounds[2]);
}

TEST(NanoSvg, AGradientOfNoLengthIsItsLastColour) {
    for (const char* href : {"href", "xlink:href"}) {
        Svg svg(std::string("<linearGradient id=\"a\"><stop offset=\"0\" stop-color=\"#f00\"/>"
                            "<stop offset=\"1\" stop-color=\"#00f\"/></linearGradient><linearGradient id=\"b\" x1=\"0\" x2=\"0\" ") +
                href + "=\"#a\"/>" + rect("fill=\"url(#b)\""));
        EXPECT_EQ(0xFFFF0000u, pixel(svg.draw(10, 10), 10, 5, 5));
    }
}

TEST(NanoSvg, AFileOfNothingButShapesOrStopsIsLimited) {
    EXPECT_EQ(NSVG_MAX_SHAPES, Svg(repeat("<path d='M0 0h1'/>", NSVG_MAX_SHAPES + 10)).shapes());
    Svg stops("<linearGradient id=\"a\">" + repeat("<stop offset=\"1\"/>", 1000) + "</linearGradient>" + rect("fill=\"url(#a)\""));
    ASSERT_EQ(1, stops.shapes());
    ASSERT_EQ(NSVG_PAINT_LINEAR_GRADIENT, stops.img->shapes->fill.type);
    EXPECT_EQ(NSVG_MAX_STOPS, stops.img->shapes->fill.gradient->nstops);
}

TEST(NanoSvg, DashesOnALineFarTooLongEnd) {
    // The length of a line to 1e20 is infinite in a float: such a shape is hidden, the next one drawn.
    const std::string line = "<line y1=\"5\" y2=\"5\" stroke=\"#000\" ";
    Svg endless(line + "x1=\"0\" x2=\"1e20\" stroke-dasharray=\"10\"/>" + rect(""));
    ASSERT_EQ(2, endless.shapes());
    EXPECT_EQ(0, endless.img->shapes->flags & NSVG_FLAGS_VISIBLE);
    EXPECT_EQ(0xFFu, pixel(endless.draw(10, 10), 10, 5, 5) >> 24);

    // At x = 10 million floats are one apart: a dash of 0.1 does not move at all.
    Svg away(line + "x1=\"10000000\" x2=\"10000100\" stroke-dasharray=\"0.1\"/>" + rect(""));
    ASSERT_EQ(2, away.shapes());
    EXPECT_EQ(NSVG_FLAGS_VISIBLE, away.img->shapes->flags & NSVG_FLAGS_VISIBLE);
    EXPECT_EQ(0xFFu, pixel(away.draw(10, 10), 10, 5, 5) >> 24);
}

// The top side rises by less than a millionth over 800000 pixels, so its slope is far outside fixed point.
TEST(NanoSvg, ASideThatIsAlmostLevelIsDrawnInBounds) {
    const std::vector<uint8_t> px =
        Svg("<polygon points=\"-400000,5.0999999 400000,5.1000004 400000,9 -400000,9\"/>").draw(10, 10);
    for (int x = 0; x < 10; x++) {
        EXPECT_EQ(0u, pixel(px, 10, x, 4) >> 24);
        for (int y = 6; y < 9; y++) EXPECT_EQ(0xFFu, pixel(px, 10, x, y) >> 24);
        EXPECT_EQ(0u, pixel(px, 10, x, 9) >> 24);
    }
}

// Only the pages the last shape used are reset: a small shape between two that need several pages.
TEST(NanoSvg, ShapesShareTheMemoryOfTheirEdges) {
    const std::string size = "width=\"200\" height=\"20\" viewBox=\"0 0 200 20\"";
    const auto comb = [](int y) {   // 60 teeth, 120 edges on a line
        std::string d;
        for (int i = 0; i < 60; i++) d += "M" + std::to_string(3 * i) + " " + std::to_string(y) + "h1v4h-1z";
        return "<path d=\"" + d + "\"/>";
    };
    const auto pages = [](const Svg& svg, std::vector<uint8_t>* px) {
        px->assign(200u * 20u * 4u, 0);
        NSVGrasterizer* r = nsvgCreateRasterizer();
        nsvgRasterize(r, svg.img, 0.0f, 0.0f, 1.0f, px->data(), 200, 20, 200 * 4);
        int n = 0;
        for (const NSVGmemPage* p = r->pages; p; p = p->next) n++;
        nsvgDeleteRasterizer(r);
        return n;
    };
    std::vector<uint8_t> px;
    const int one = pages(Svg(comb(1), size), &px);
    EXPECT_GT(one, 1);
    const std::string small = "<rect x=\"190\" y=\"1\" width=\"6\" height=\"6\"/>";
    EXPECT_EQ(one, pages(Svg(comb(1) + small + comb(11), size), &px));
    EXPECT_EQ(0xFFu, pixel(px, 200, 192, 3) >> 24);
    for (int i = 0; i < 60; i++)
        for (int y : {2, 12}) {
            EXPECT_EQ(0xFFu, pixel(px, 200, 3 * i, y) >> 24);
            EXPECT_EQ(0u, pixel(px, 200, 3 * i + 1, y) >> 24);
        }
}

// A shape of more edges than any drawing has ends the picture there, before it takes the device's memory.
TEST(NanoSvg, AShapeOfTooManyEdgesEndsThePicture) {
    Svg svg(rect("") + "<path d=\"M0 0" + repeat("V9V0", 300000) + "\" fill=\"none\" stroke=\"#000\"/>");
    ASSERT_EQ(2, svg.shapes());
    std::vector<uint8_t> px(10u * 10u * 4u, 0);
    NSVGrasterizer* r = nsvgCreateRasterizer();
    nsvgRasterize(r, svg.img, 0.0f, 0.0f, 1.0f, px.data(), 10, 10, 10 * 4);
    EXPECT_LE((size_t)r->cedges * sizeof(NSVGedge), (size_t)32 << 20);
    EXPECT_LE((size_t)r->cpoints * sizeof(NSVGpoint), (size_t)32 << 20);
    nsvgDeleteRasterizer(r);
    EXPECT_EQ(0xFFu, pixel(px, 10, 5, 5) >> 24);
    EXPECT_EQ(0u, pixel(px, 10, 0, 5) >> 24);
}
