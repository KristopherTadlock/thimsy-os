// The CPU Quick Menu's drawing (NanoCpuRaster.h, PLAN.md section 4.4): it must fit and read on every
// panel Nano supports, 640x480 to 1080p, portrait panels and rotations, and repaint only what changed.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

#include "NanoBitmapFont.h"
#include "NanoCpuRaster.h"

using namespace android::nanoraster;

namespace {

struct Buffer {
    int w, h;
    std::vector<Pixel> px;
    Buffer(int w_, int h_) : w(w_), h(h_), px((size_t)w_ * h_, 0) {}
    Canvas canvas(int rot) { return Canvas{px.data(), w, h, w, rot}; }
};

struct Size {
    int w, h;
};
// The panels of PLAN.md's device list: RG405M (640x480), RG Cube (720x720), RG406H (960x720), RG DS
// Plus and TrimUI Brick (1024x768), 1280x720, RG556 / Vita Pro / monitors (1920x1080), and the portrait
// natives (RG405V 480x640, RG556 1080x1920).
const Size kPanels[] = {{640, 480}, {720, 720}, {960, 720}, {1024, 768}, {1280, 720},
                        {1920, 1080}, {480, 640}, {1080, 1920}};
const int kRots[] = {0, 90, 180, 270};

MenuTexts texts(BitmapText& bt, const Layout& l, int headerLines, int rows) {
    MenuTexts t;
    t.title = bt.render("Quick Menu", l.textH);
    for (int i = 0; i < headerLines; i++) t.header.push_back(bt.render("The game isn't responding.", l.textH));
    const char* labels[] = {"Close Game", "Resume", "Restart", "Power Off", "Extra"};
    for (int i = 0; i < rows; i++) t.rows.push_back(bt.render(labels[i % 5], l.textH));
    return t;
}

// Whether any pixel of the logical rectangle has the given colour.
bool anyPixel(const Canvas& c, const Rect& r, Pixel p) {
    for (int y = r.y; y < r.bottom(); y++)
        for (int x = r.x; x < r.right(); x++)
            if (*c.at(x, y) == p) return true;
    return false;
}

int countPixels(const Canvas& c, const Rect& r, Pixel p) {
    int n = 0;
    for (int y = r.y; y < r.bottom(); y++)
        for (int x = r.x; x < r.right(); x++)
            if (*c.at(x, y) == p) n++;
    return n;
}

}  // namespace

TEST(CpuRaster, ScaleFollowsTheSmallerSide) {
    EXPECT_EQ(scaleFor(640, 480), 2);
    EXPECT_EQ(scaleFor(480, 640), 2);
    EXPECT_EQ(scaleFor(720, 720), 3);
    EXPECT_EQ(scaleFor(960, 720), 3);
    EXPECT_EQ(scaleFor(1024, 768), 3);
    EXPECT_EQ(scaleFor(1280, 720), 3);
    EXPECT_EQ(scaleFor(1920, 1080), 4);
    EXPECT_EQ(scaleFor(3840, 2160), 4);   // capped
    EXPECT_EQ(scaleFor(320, 240), 1);     // never 0
}

TEST(CpuRaster, TheMenuFitsEveryPanelInEveryRotation) {
    for (const Size& sz : kPanels)
        for (int rot : kRots)
            for (int header = 1; header <= 4; header++)
                for (int rows = 3; rows <= 4; rows++) {
                    Buffer b(sz.w, sz.h);
                    Canvas c = b.canvas(rot);
                    const Layout l = layoutMenu(c.lw(), c.lh(), header, rows);
                    SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h) + " rot " + std::to_string(rot) +
                                 " header " + std::to_string(header) + " rows " + std::to_string(rows));
                    EXPECT_TRUE(l.screen.contains(l.panel));
                    EXPECT_TRUE(l.panel.contains(l.title));
                    ASSERT_EQ((int)l.rows.size(), rows);
                    ASSERT_EQ((int)l.header.size(), header);
                    for (int i = 0; i < rows; i++) {
                        EXPECT_TRUE(l.panel.contains(l.rows[i]));
                        EXPECT_GE(l.rows[i].h, l.textH);   // a row holds its text
                        for (int j = i + 1; j < rows; j++) EXPECT_FALSE(l.rows[i].overlaps(l.rows[j]));
                        EXPECT_FALSE(l.rows[i].overlaps(l.title));
                        for (const Rect& h : l.header) EXPECT_FALSE(l.rows[i].overlaps(h));
                    }
                    // 24 glyph cells always fit a row (the longest English label is 10).
                    EXPECT_GE(l.textMaxW, 24 * 8 * l.s);
                }
}

TEST(CpuRaster, TheScaleIsTheTargetOneWhenItFits) {
    // PLAN.md: 640x480 draws at 2, 720x720 at 3, 1080p at 4, with a title, a status line and 4 rows.
    EXPECT_EQ(layoutMenu(640, 480, 1, 4).s, 2);
    EXPECT_EQ(layoutMenu(720, 720, 1, 4).s, 3);
    EXPECT_EQ(layoutMenu(1920, 1080, 1, 4).s, 4);
    EXPECT_EQ(layoutMenu(1080, 1920, 1, 4).s, 4);
    // Many header lines on a short panel: a smaller scale rather than spilling off screen.
    const Layout tight = layoutMenu(640, 480, 8, 4);
    EXPECT_LE(tight.s, 2);
    EXPECT_TRUE(tight.screen.contains(tight.panel));
}

TEST(CpuRaster, TheDialogFitsEveryPanel) {
    for (const Size& sz : kPanels)
        for (int rot : kRots)
            for (int lines = 1; lines <= 3; lines++) {
                Buffer b(sz.w, sz.h);
                Canvas c = b.canvas(rot);
                const Layout l = layoutMenu(c.lw(), c.lh(), 2, 4);
                const DialogLayout d = layoutDialog(l, lines);
                SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h) + " rot " + std::to_string(rot));
                EXPECT_TRUE(l.screen.contains(d.box));
                EXPECT_TRUE(d.box.contains(d.title));
                EXPECT_TRUE(d.box.contains(d.no));
                EXPECT_TRUE(d.box.contains(d.yes));
                EXPECT_FALSE(d.no.overlaps(d.yes));
                EXPECT_LT(d.no.x, d.yes.x);   // No on the left
                ASSERT_EQ((int)d.body.size(), lines);
                for (const Rect& r : d.body) {
                    EXPECT_TRUE(d.box.contains(r));
                    EXPECT_FALSE(r.overlaps(d.no));
                }
                // "No" and "Yes" fit their buttons at the menu's text size.
                EXPECT_GE(d.no.w, 3 * 8 * l.s);
            }
}

TEST(CpuRaster, BitmapTextScalesByIntegers) {
    BitmapText bt;
    const AlphaImage a = bt.render("Ab", 32);
    EXPECT_EQ(a.w, 2 * 8 * 2);
    EXPECT_EQ(a.h, 16 * 2);
    EXPECT_EQ(bt.measure("Ab", 32), a.w);
    EXPECT_EQ(bt.measure("Close Game", 64), 10 * 8 * 4);
    // Each source pixel becomes a 2x2 block.
    const uint8_t* g = android::nanofont::glyph('A');
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 8; x++) {
            EXPECT_EQ(a.at(x * 2, y * 2), g[y * 8 + x]);
            EXPECT_EQ(a.at(x * 2 + 1, y * 2 + 1), g[y * 8 + x]);
        }
    // Non-Latin-1 characters draw as '?'; Latin-1 accents have their own glyphs.
    const AlphaImage q = bt.render("\xE3\x81\x82", 16);   // U+3042
    const AlphaImage qm = bt.render("?", 16);
    EXPECT_TRUE(q.a == qm.a);
    const AlphaImage e = bt.render("\xC3\xA9", 16);         // U+00E9
    const AlphaImage plainE = bt.render("e", 16);
    EXPECT_FALSE(e.a == plainE.a);
    EXPECT_EQ(BitmapText::scaleFor(8), 1);
}

TEST(CpuRaster, TheFallbackFontHasEveryPrintableLatin1Glyph) {
    for (int cp = 0x21; cp <= 0x7E; cp++) {
        const uint8_t* g = android::nanofont::glyph(cp);
        int ink = 0;
        for (int i = 0; i < 128; i++) ink += g[i] ? 1 : 0;
        EXPECT_GT(ink, 0) << "U+" << cp;
    }
    // Space is empty.
    const uint8_t* sp = android::nanofont::glyph(' ');
    for (int i = 0; i < 128; i++) EXPECT_EQ(sp[i], 0);
}

TEST(CpuRaster, Utf8Decodes) {
    EXPECT_TRUE(decodeUtf8("Ab") == std::u32string(U"Ab"));
    EXPECT_TRUE(decodeUtf8("\xC3\xA9") == std::u32string(U"é"));
    EXPECT_TRUE(decodeUtf8("\xE3\x81\x82") == std::u32string(U"あ"));
    EXPECT_TRUE(decodeUtf8("\xF0\x9F\x98\x80") == std::u32string(U"\U0001F600"));
    // Malformed: a lone continuation byte, a truncated sequence.
    EXPECT_TRUE(decodeUtf8("\x80" "a") == std::u32string(U"�a"));
    EXPECT_TRUE(decodeUtf8("a\xE3\x81") == std::u32string(U"a��"));
}

TEST(CpuRaster, LongTextWraps) {
    BitmapText bt;
    const int px = 16;   // 8 pixels a character
    std::vector<std::string> lines =
        wrap(bt, "Super Mario World will be closed. Anything you haven't saved will be lost.", 30 * 8, px, 3);
    ASSERT_EQ(lines.size(), 3u);
    for (const std::string& l : lines) EXPECT_LE(bt.measure(l, px), 30 * 8);
    EXPECT_EQ(lines[0], "Super Mario World will be");
    // Too much for the lines allowed: the last ends in "..." and still fits.
    lines = wrap(bt, "one two three four five six seven eight nine ten", 10 * 8, px, 2);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[1].substr(lines[1].size() - 3), "...");
    EXPECT_LE(bt.measure(lines[1], px), 10 * 8);
    // A single word wider than the line goes on over the next lines: nothing is cut off at the edge.
    EXPECT_EQ(wrap(bt, "a Supercalifragilistic b", 8 * 8, px, 0),
              (std::vector<std::string>{"a", "Supercal", "ifragili", "stic b"}));
    // A line break in the text is a space.
    EXPECT_EQ(wrap(bt, "a\nb", 8 * 8, px, 0), std::vector<std::string>{"a b"});
    // Empty text: no lines.
    EXPECT_TRUE(wrap(bt, "", 100, px, 2).empty());
}

// Japanese, Chinese and Thai have no spaces between words: broken only at spaces, the Power Off
// dialog's one long line ran past its box, and "will be lost" with it.
TEST(CpuRaster, TextWithoutSpacesWraps) {
    BitmapText bt;
    const int px = 16;   // 8 pixels a character
    EXPECT_EQ(wrap(bt, "システムの電源をオフにします。保存していない内容は失われます。", 21 * 8, px, 3),
              (std::vector<std::string>{"システムの電源をオフにします。保存していな", "い内容は失われます。"}));
    // No line starts with the closing full stop.
    EXPECT_EQ(wrap(bt, "系统将关闭电源。所有未保存的内容都将丢失。", 20 * 8, px, 3),
              (std::vector<std::string>{"系统将关闭电源。所有未保存的内容都将丢", "失。"}));
    // Thai breaks at its spaces first, and never between a letter and its mark.
    EXPECT_EQ(wrap(bt, "ระบบจะปิดเครื่อง สิ่งที่คุณยังไม่ได้บันทึกจะหายไป", 16 * 8, px, 3),
              (std::vector<std::string>{"ระบบจะปิดเครื่อง", "สิ่งที่คุณยังไม่", "ได้บันทึกจะหายไป"}));
}

TEST(CpuRaster, FillsAndFramesStayInsideTheirRectangle) {
    for (int rot : kRots) {
        Buffer b(64, 48);
        Canvas c = b.canvas(rot);
        const Rect r{5, 7, 20, 10};
        fill(c, r, rgb(255, 0, 0));
        EXPECT_EQ(countPixels(c, Rect{0, 0, c.lw(), c.lh()}, rgb(255, 0, 0)), 200);
        EXPECT_EQ(countPixels(c, r, rgb(255, 0, 0)), 200);
        frame(c, r, 1, rgb(0, 255, 0));
        EXPECT_EQ(countPixels(c, r, rgb(0, 255, 0)), 2 * 20 + 2 * 8);
        // Off-screen parts are clipped, not wrapped around.
        fill(c, Rect{-10, -10, 15, 15}, rgb(0, 0, 255));
        EXPECT_EQ(countPixels(c, Rect{0, 0, c.lw(), c.lh()}, rgb(0, 0, 255)), 25);
        fill(c, Rect{c.lw() - 2, c.lh() - 2, 50, 50}, rgb(9, 9, 9));
        EXPECT_EQ(countPixels(c, Rect{0, 0, c.lw(), c.lh()}, rgb(9, 9, 9)), 4);
    }
}

TEST(CpuRaster, BlendingIsExactAtTheEnds) {
    Buffer b(4, 1);
    Canvas c = b.canvas(0);
    fill(c, Rect{0, 0, 4, 1}, rgb(0, 0, 0));
    AlphaImage img;
    img.w = 4;
    img.h = 1;
    img.a = {0, 128, 255, 64};
    blit(c, img, 0, 0, rgb(255, 255, 255), Rect{0, 0, 4, 1});
    EXPECT_EQ(b.px[0], rgb(0, 0, 0));
    EXPECT_EQ(red(b.px[1]), 128u);
    EXPECT_EQ(b.px[2], rgb(255, 255, 255));
    EXPECT_EQ(red(b.px[3]), 64u);
    // Clipped to the clip rectangle.
    fill(c, Rect{0, 0, 4, 1}, rgb(0, 0, 0));
    blit(c, img, 0, 0, rgb(255, 255, 255), Rect{0, 0, 2, 1});
    EXPECT_EQ(b.px[2], rgb(0, 0, 0));
}

TEST(CpuRaster, RotatedOutputIsTheUnrotatedOutputRotated) {
    // The same menu drawn for each rotation lands on the same logical pixels.
    BitmapText bt;
    const int W = 720, H = 480;
    Buffer upright(W, H);
    Canvas c0 = upright.canvas(0);
    const Layout l0 = layoutMenu(c0.lw(), c0.lh(), 1, 4);
    const MenuTexts t0 = texts(bt, l0, 1, 4);
    paintMenu(c0, l0, t0, 1, -1);
    for (int rot : {90, 180, 270}) {
        // A buffer whose rotation makes it W x H logically.
        Buffer b((rot == 180) ? W : H, (rot == 180) ? H : W);
        Canvas c = b.canvas(rot);
        ASSERT_EQ(c.lw(), W);
        ASSERT_EQ(c.lh(), H);
        const Layout l = layoutMenu(c.lw(), c.lh(), 1, 4);
        paintMenu(c, l, texts(bt, l, 1, 4), 1, -1);
        int diff = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                if (*c.at(x, y) != *c0.at(x, y)) diff++;
        EXPECT_EQ(diff, 0) << "rot " << rot;
    }
}

TEST(CpuRaster, TheSelectedRowStandsOut) {
    BitmapText bt;
    Buffer b(640, 480);
    Canvas c = b.canvas(0);
    const Layout l = layoutMenu(640, 480, 1, 4);
    paintMenu(c, l, texts(bt, l, 1, 4), 0, -1);
    const Theme th;
    EXPECT_TRUE(anyPixel(c, l.rows[0], th.selected));
    for (int i = 1; i < 4; i++) EXPECT_FALSE(anyPixel(c, l.rows[i], th.selected));
    // Every row shows text (white pixels).
    for (int i = 0; i < 4; i++) EXPECT_TRUE(anyPixel(c, l.rows[i], th.text)) << "row " << i;
    EXPECT_TRUE(anyPixel(c, l.title, th.text));
    EXPECT_TRUE(anyPixel(c, l.header[0], th.dimText));   // why the menu is up
}

TEST(CpuRaster, AMoveRepaintsOnlyTwoRows) {
    BitmapText bt;
    Buffer b(1920, 1080);
    Canvas c = b.canvas(0);
    const Layout l = layoutMenu(1920, 1080, 1, 4);
    const MenuTexts t = texts(bt, l, 1, 4);
    std::vector<Rect> dirty = paintMenu(c, l, t, 0, -1);
    ASSERT_EQ(dirty.size(), 1u);
    EXPECT_TRUE(dirty[0] == l.screen);
    const std::vector<Pixel> before = b.px;
    dirty = paintMenu(c, l, t, 1, 0);
    ASSERT_EQ(dirty.size(), 2u);
    EXPECT_TRUE(dirty[0] == l.rows[0]);
    EXPECT_TRUE(dirty[1] == l.rows[1]);
    // Nothing outside those two rows changed.
    for (int y = 0; y < 1080; y++)
        for (int x = 0; x < 1920; x++) {
            const size_t i = (size_t)y * 1920 + x;
            if (b.px[i] == before[i]) continue;
            const Rect p{x, y, 1, 1};
            ASSERT_TRUE(l.rows[0].contains(p) || l.rows[1].contains(p)) << x << "," << y;
        }
    // Same selection: nothing to repaint.
    EXPECT_TRUE(paintMenu(c, l, t, 1, 1).empty());
    // The repainted result equals a full paint at the new selection.
    Buffer full(1920, 1080);
    Canvas cf = full.canvas(0);
    paintMenu(cf, l, t, 1, -1);
    EXPECT_TRUE(full.px == b.px);
}

TEST(CpuRaster, TheDialogPaintsInsideItsBoxWithTheChoiceHighlighted) {
    BitmapText bt;
    Buffer b(960, 720);
    Canvas c = b.canvas(0);
    const Layout l = layoutMenu(960, 720, 1, 4);
    paintMenu(c, l, texts(bt, l, 1, 4), 0, -1);
    const std::vector<Pixel> menuOnly = b.px;
    const DialogLayout d = layoutDialog(l, 2);
    DialogTexts dt;
    dt.title = bt.render("Close Game?", l.textH);
    dt.body = {bt.render("Super Mario World will be", l.textH), bt.render("closed.", l.textH)};
    dt.no = bt.render("No", l.textH);
    dt.yes = bt.render("Yes", l.textH);
    const Theme th;
    EXPECT_TRUE(paintDialog(c, d, dt, 0) == d.box);
    EXPECT_TRUE(anyPixel(c, d.no, th.selected));
    EXPECT_FALSE(anyPixel(c, d.yes, th.selected));
    // What is asked, what it does and both answers can be read.
    EXPECT_TRUE(anyPixel(c, d.title, th.text));
    for (const Rect& r : d.body) EXPECT_TRUE(anyPixel(c, r, th.dimText));
    EXPECT_TRUE(anyPixel(c, d.no, th.text));
    EXPECT_TRUE(anyPixel(c, d.yes, th.text));
    for (int y = 0; y < 720; y++)
        for (int x = 0; x < 960; x++) {
            const size_t i = (size_t)y * 960 + x;
            if (b.px[i] != menuOnly[i]) { ASSERT_TRUE(d.box.contains(Rect{x, y, 1, 1})); }
        }
    paintDialog(c, d, dt, 1);
    EXPECT_FALSE(anyPixel(c, d.no, th.selected));
    EXPECT_TRUE(anyPixel(c, d.yes, th.selected));
}

TEST(CpuRaster, ALineWithRaisedMarksIsWholeInItsRow) {
    // A Thai line at scale 2: 32 rows of its own and 5 over them (37 in a row of 36), ink in the first
    // row (a tone mark) and in the last that fits.
    BitmapText bt;
    Buffer b(640, 480);
    Canvas c = b.canvas(0);
    const Layout l = layoutMenu(640, 480, 1, 4);
    ASSERT_EQ(l.s, 2);
    MenuTexts t = texts(bt, l, 1, 4);
    AlphaImage img;
    img.w = 40;
    img.above = 5;
    img.h = l.textH + img.above;
    img.a.assign((size_t)img.w * img.h, 0);
    for (int x = 0; x < img.w; x++) img.a[x] = img.a[(size_t)35 * img.w + x] = 255;
    t.rows[1] = img;
    paintMenu(c, l, t, 0, -1);
    const Theme th;
    EXPECT_EQ(countPixels(c, l.rows[1], th.text), 2 * img.w);
    EXPECT_EQ(countPixels(c, Rect{l.rows[1].x, l.rows[1].y, l.rows[1].w, 1}, th.text), img.w);
    // Another line stands where it stood: the row's middle.
    img.above = 0;
    img.h = l.textH;
    img.a.assign((size_t)img.w * img.h, 255);
    t.rows[1] = img;
    paintMenu(c, l, t, 0, -1);
    const Rect middle{l.rows[1].x, l.rows[1].y + (l.rowH - l.textH) / 2, l.rows[1].w, l.textH};
    EXPECT_EQ(countPixels(c, middle, th.text), img.w * img.h);
}

TEST(CpuRaster, AMarkBeforeTheLinesStartIsWholeAndTheLineStaysInPlace) {
    // ปิด: two columns before the line's start, ink in the first of them and in the line's own first.
    BitmapText bt;
    Buffer b(640, 480);
    Canvas c = b.canvas(0);
    const Layout l = layoutMenu(640, 480, 1, 4);
    AlphaImage img;
    img.left = 2;
    img.w = img.left + 40;
    img.h = l.textH;
    img.a.assign((size_t)img.w * img.h, 0);
    for (int y = 0; y < img.h; y++) img.a[(size_t)y * img.w] = img.a[(size_t)y * img.w + 2] = 255;
    MenuTexts t = texts(bt, l, 1, 4);
    t.rows[1] = img;
    paintMenu(c, l, t, 0, -1);
    const Theme th;
    const Rect& row = l.rows[1];
    const int start = row.x + l.margin / 2;
    EXPECT_EQ(countPixels(c, row, th.text), 2 * img.h);
    EXPECT_EQ(countPixels(c, Rect{start - 2, row.y, 1, row.h}, th.text), img.h);
    EXPECT_EQ(countPixels(c, Rect{start, row.y, 1, row.h}, th.text), img.h);
    // A centred answer: its own 40 columns are in the button's middle.
    const DialogLayout d = layoutDialog(l, 1);
    DialogTexts dt;
    dt.no = img;
    paintDialog(c, d, dt, 0);
    const int middle = d.no.x + (d.no.w - 40) / 2;
    EXPECT_EQ(countPixels(c, d.no, th.text), 2 * img.h);
    EXPECT_EQ(countPixels(c, Rect{middle - 2, d.no.y, 1, d.no.h}, th.text), img.h);
    EXPECT_EQ(countPixels(c, Rect{middle, d.no.y, 1, d.no.h}, th.text), img.h);
}

TEST(CpuRaster, CanvasRotationAddsTheMountAndTheUserRotation) {
    EXPECT_EQ(canvasRotation(0, 0), 0);
    EXPECT_EQ(canvasRotation(90, 0), 90);
    EXPECT_EQ(canvasRotation(270, 180), 90);
    EXPECT_EQ(canvasRotation(-90, 0), 270);
    EXPECT_EQ(canvasRotation(180, 180), 0);
    EXPECT_EQ(canvasRotation(85, 0), 90);   // snapped to a quarter turn
}

TEST(CpuRaster, ToBufferMapsCornersForEachRotation) {
    Buffer b(100, 50);
    for (int rot : kRots) {
        Canvas c = b.canvas(rot);
        const Rect lr{3, 4, 10, 6};
        const Rect br = c.toBuffer(lr);
        EXPECT_EQ(br.w * br.h, 60);
        // Every logical pixel of the rectangle maps inside its buffer rectangle.
        for (int y = lr.y; y < lr.bottom(); y++)
            for (int x = lr.x; x < lr.right(); x++) {
                const Pixel* p = c.at(x, y);
                const int off = (int)(p - b.px.data());
                const Rect one{off % 100, off / 100, 1, 1};
                EXPECT_TRUE(br.contains(one));
            }
    }
}

TEST(CpuRaster, AFull1080pFrameIsFast) {
    // A guard against an accidental per-pixel slow path, loose enough for any build host.
    BitmapText bt;
    Buffer b(1920, 1080);
    Canvas c = b.canvas(0);
    const Layout l = layoutMenu(1920, 1080, 2, 4);
    const MenuTexts t = texts(bt, l, 2, 4);
    // The fastest of a few frames: a busy host slows some of them, a slow path all.
    const auto fastest = [](Canvas& cv, const Layout& lay, const MenuTexts& tx) {
        long long best = 1000000;
        for (int i = 0; i < 5; i++) {
            const auto t0 = std::chrono::steady_clock::now();
            paintMenu(cv, lay, tx, i % 4, -1);
            const auto took = std::chrono::steady_clock::now() - t0;
            best = std::min<long long>(best, std::chrono::duration_cast<std::chrono::milliseconds>(took).count());
        }
        return best;
    };
    EXPECT_LT(fastest(c, l, t), 50);
    // A rotated panel (per-pixel mapping for text) is still well within a frame budget.
    Buffer r(1080, 1920);
    Canvas cr = r.canvas(90);
    const Layout lr = layoutMenu(cr.lw(), cr.lh(), 2, 4);
    EXPECT_LT(fastest(cr, lr, texts(bt, lr, 2, 4)), 100);
}

TEST(CpuRaster, TheFallbackFontsAccentsAndControls) {
    // Every Latin-1 letter and sign has ink; the no-break space is empty.
    for (uint32_t cp = 0xA0; cp <= 0xFF; cp++) {
        const uint8_t* g = android::nanofont::glyph(cp);
        int ink = 0;
        for (int i = 0; i < 128; i++) ink += g[i] ? 1 : 0;
        EXPECT_EQ(ink > 0, cp != 0xA0) << "U+" << cp;
    }
    // Controls and everything outside the table are '?'.
    const uint8_t* q = android::nanofont::glyph('?');
    for (uint32_t cp : {0u, 0x1Fu, 0x7Fu, 0x85u, 0x9Fu, 0x100u, 0xFFFFFFFFu})
        EXPECT_TRUE(android::nanofont::glyph(cp) == q) << "U+" << cp;
}

TEST(CpuRaster, Utf8RefusesOtherSpellings) {
    // Two and three bytes for an ASCII character, a surrogate, past U+10FFFF: no character of theirs.
    for (const char* bad : {"\xC0\xAF", "\xE0\x81\xA1", "\xED\xA0\x80", "\xF4\x90\x80\x80"})
        for (char32_t c : decodeUtf8(bad)) EXPECT_EQ((uint32_t)c, 0xFFFDu);
    // The first and last of each length are kept.
    EXPECT_TRUE(decodeUtf8("\xC2\x80\xDF\xBF") == (std::u32string{0x80, 0x7FF}));
    EXPECT_TRUE(decodeUtf8("\xE0\xA0\x80\xEF\xBF\xBF") == (std::u32string{0x800, 0xFFFF}));
    EXPECT_TRUE(decodeUtf8("\xF0\x90\x80\x80\xF4\x8F\xBF\xBF") == (std::u32string{0x10000, 0x10FFFF}));
}

TEST(CpuRaster, AVeryLongNameStaysSmall) {
    BitmapText bt;
    const std::string name(100000, 'a');
    const AlphaImage img = bt.render(name, 64);
    EXPECT_EQ(img.w, 65536);
    EXPECT_EQ(img.h, 64);
    EXPECT_EQ(bt.measure(name, 64), 100000 * 8 * 4);
    EXPECT_EQ(bt.render("A", 1 << 20).h, 512);
    const std::vector<std::string> lines = wrap(bt, name, 40 * 8, 16, 3);
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0], std::string(40, 'a'));
    EXPECT_EQ(lines[2], std::string(37, 'a') + "...");
}

// What the panel is sent, read from the buffer itself and not back through the canvas.

TEST(CpuRaster, APixelIsRedGreenBlueInMemory) {
    // Android's RGBX_8888 and the plane's XBGR8888 (libthimsy-plane's TP_RESCUE_FORMAT).
    const Pixel p = rgb(0x11, 0x22, 0x33);
    const unsigned char want[4] = {0x11, 0x22, 0x33, 0xFF};
    EXPECT_EQ(std::memcmp(&p, want, 4), 0);
}

TEST(CpuRaster, EachTurnPutsThePictureTheRightWayUp) {
    // A 480x640 panel. The ARC-D's is mounted for 90: the picture's top left is the panel's top right, as
    // libthimsy-plane's tests/fixtures/panel_rotation.txt has it.
    const int W = 480, H = 640;
    const struct { int rot, topLeft, topRight; } cases[] = {
        {0, 0, W - 1},
        {90, W - 1, W * H - 1},
        {180, W * H - 1, W * (H - 1)},
        {270, W * (H - 1), 0},
    };
    AlphaImage dot;
    dot.w = dot.h = 1;
    dot.a = {255};
    const Pixel left = rgb(255, 0, 0), right = rgb(0, 255, 0);
    for (const auto& k : cases) {
        SCOPED_TRACE(k.rot);
        Buffer filled(W, H), drawn(W, H);
        Canvas f = filled.canvas(k.rot), t = drawn.canvas(k.rot);
        const Rect all{0, 0, f.lw(), f.lh()};
        fill(f, Rect{0, 0, 1, 1}, left);
        fill(f, Rect{f.lw() - 1, 0, 1, 1}, right);
        blit(t, dot, 0, 0, left, all);   // text takes another way to the buffer than the boxes
        blit(t, dot, t.lw() - 1, 0, right, all);
        for (const Buffer* b : {&filled, &drawn}) {
            EXPECT_EQ(b->px[(size_t)k.topLeft], left);
            EXPECT_EQ(b->px[(size_t)k.topRight], right);
        }
    }
}

TEST(CpuRaster, ABufferWithPaddedRowsHoldsTheSamePicture) {
    // A display's rows can be longer than the picture (the stride): 720 pixels in rows of 768.
    BitmapText bt;
    const int W = 720, H = 480, S = 768;
    const Pixel untouched = 0x12345678;
    for (int rot : kRots) {
        SCOPED_TRACE(rot);
        Buffer tight(W, H), padded(S, H);
        std::fill(padded.px.begin(), padded.px.end(), untouched);
        Canvas a = tight.canvas(rot);
        Canvas b{padded.px.data(), W, H, S, rot};
        const Layout l = layoutMenu(a.lw(), a.lh(), 1, 4);
        const DialogLayout d = layoutDialog(l, 1);
        DialogTexts dt;
        dt.title = bt.render("Restart?", l.textH);
        dt.body = {bt.render("Unsaved is lost.", l.textH)};
        dt.no = bt.render("No", l.textH);
        dt.yes = bt.render("Yes", l.textH);
        for (Canvas* c : {&a, &b}) {
            paintMenu(*c, l, texts(bt, l, 1, 4), 0, -1);
            paintDialog(*c, d, dt, 0);
        }
        int wrong = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < S; x++)
                if (padded.px[(size_t)y * S + x] != (x < W ? tight.px[(size_t)y * W + x] : untouched)) wrong++;
        EXPECT_EQ(wrong, 0);
    }
}

TEST(CpuRaster, TheFallbackFontCoversLatin1Only) {
    BitmapText bt;
    EXPECT_TRUE(bt.covers("Super Mario World (USA)?"));
    EXPECT_TRUE(bt.covers("Pok\xC3\xA9mon"));
    EXPECT_TRUE(bt.covers(""));
    EXPECT_FALSE(bt.covers("\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80"));   // ゼルダ
    EXPECT_FALSE(bt.covers("Zelda \xE3\x82\xBC"));
}
