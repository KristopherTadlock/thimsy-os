// The button map panel's layout at every screen size Thimsy meets (button_map_overlay_plan.md §9.2
// T5), and the navigation over it: the D-pad, the stick, L1/R1 pages and touch (§6.5). The scenes
// are the golden test's (test/buttonmap/scenes), laid out with the real font and art.

#include <gtest/gtest.h>

#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "NanoButtonMap.h"
#include "NanoButtonMapArt.h"
#include "NanoButtonMapNav.h"
#include "NanoFontSet.h"

using namespace android;
using namespace android::bmap;
using namespace android::bmart;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

std::string exeDir() {
    char exe[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return ".";
    exe[n] = '\0';
    std::string d(exe);
    return d.substr(0, d.find_last_of('/'));
}

// The Nano folder: the installed data beside the binary, NANO_SRC, or the source tree.
std::string nanoDir() {
    if (const char* e = getenv("NANO_SRC")) return e;
    if (access((exeDir() + "/ps3xmb/controllers/controllers.json").c_str(), R_OK) == 0) return exeDir();
    if (const char* top = getenv("ANDROID_BUILD_TOP")) return std::string(top) + "/frameworks/base/cmds/gammaos-nano";
    return ".";
}

std::string firstFile(const std::vector<std::string>& c) {
    for (const auto& p : c) if (!p.empty() && access(p.c_str(), R_OK) == 0) return p;
    return std::string();
}

std::string top() { return getenv("ANDROID_BUILD_TOP") ? getenv("ANDROID_BUILD_TOP") : nanoDir() + "/../../../.."; }

std::string realPath(const std::string& p) {   // a symlink's target must not hang on the working folder
    char out[PATH_MAX];
    return realpath(p.c_str(), out) ? out : p;
}

const Assets& assets() {
    static Catalog cat;
    static Assets a = [] {
        Assets x;
        EXPECT_TRUE(loadCatalogFrom(nanoDir() + "/ps3xmb/controllers", nanoDir() + "/ps3xmb/buttonmap", &cat));
        x.catalog = &cat;
        x.artDir = nanoDir() + "/ps3xmb/controllers";
        // NANO_TEST_FONTS: a folder with the image's fonts (nano/CMakeLists.txt sets it). The callouts'
        // rules hold for those exact files: a font one hundredth wider moves chips and lines.
        const char* dir = getenv("NANO_TEST_FONTS");
        const std::string given = dir ? std::string(dir) + "/" : std::string();
        x.fontPath = firstFile({given.empty() ? given : given + "Roboto-Regular.ttf", exeDir() + "/Roboto-Regular.ttf",
                                top() + "/external/roboto-fonts/Roboto-Regular.ttf"});
        const std::string he = firstFile({given.empty() ? given : given + "NotoSansHebrew-Regular.ttf",
                                          exeDir() + "/notosanshebrew/NotoSansHebrew-Regular.ttf", exeDir() + "/NotoSansHebrew-Regular.ttf",
                                          top() + "/external/noto-fonts/notosanshebrew/NotoSansHebrew-Regular.ttf"});
        if (!he.empty()) x.fallbackFonts.push_back(he);
        return x;
    }();
    return a;
}

std::vector<std::pair<std::string, Scene>> scenes() {
    std::vector<std::pair<std::string, Scene>> out;
    const std::string dir = nanoDir() + "/test/buttonmap/scenes";
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    std::vector<std::string> names;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0) names.push_back(n);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const auto& n : names) {
        Scene s;
        const bool parsed = sceneFromJson(slurp(dir + "/" + n), &s);
        EXPECT_TRUE(parsed) << n << " does not parse";
        if (parsed) out.emplace_back(n.substr(0, n.size() - 5), s);
    }
    return out;
}

struct Size { int w, h; };
const Size kSizes[] = {{640, 480}, {720, 720}, {800, 480}, {854, 480}, {960, 544}, {1024, 768},
                       {1280, 720}, {1280, 800}, {1920, 1080}, {1080, 1920}, {720, 1280},
                       {2560, 1440}};   // a 1440p monitor (External Only, Mirror): the panel centred

std::string dump(const Layout& L) {
    std::ostringstream o;
    o << "panel " << L.panel.x << "," << L.panel.y << " " << L.panel.w << "x" << L.panel.h << " body " << L.body.x << ","
      << L.body.y << " " << L.body.w << "x" << L.body.h << " px " << L.bodyPx << " content " << L.contentH << "\n";
    for (const auto& t : L.fixed) o << "  fixed " << t.r.x << "," << t.r.y << " " << t.r.w << "x" << t.r.h << " '" << t.text << "'\n";
    for (size_t i = 0; i < L.items.size(); i++) {
        const Item& it = L.items[i];
        o << "  item " << i << " y=" << it.y << " h=" << it.h << " s=" << it.section << (it.drawing ? " drawing" : "") << "\n";
        for (const auto& t : it.texts) o << "    text " << t.r.x << "," << t.r.y << " " << t.r.w << "x" << t.r.h << " w=" << t.textW << " '" << t.text << "'\n";
        for (const auto& c : it.chips) o << "    chip " << c.x << "," << c.y << " " << c.w << "x" << c.h << "\n";
    }
    return o.str();
}

bool segHits(const Leader& l, const Rect& r) {
    // Sampled: a leader that runs through a chip, not one that grazes its edge.
    for (int i = 1; i < 32; i++) {
        const float t = i / 32.0f, x = l.x0 + (l.x1 - l.x0) * t, y = l.y0 + (l.y1 - l.y0) * t;
        if (x > r.x + 1 && x < r.r() - 1 && y > r.y + 1 && y < r.b() - 1) return true;
    }
    return false;
}

}  // namespace

TEST(ButtonMapLayout, AssetsPresent) {
    ASSERT_FALSE(assets().fontPath.empty()) << "Roboto-Regular.ttf not found";
    EXPECT_FALSE(assets().fallbackFonts.empty()) << "NotoSansHebrew-Regular.ttf not found";
    ASSERT_GE(scenes().size(), 30u);
}

TEST(ButtonMapLayout, FontSizeFormula) {
    EXPECT_EQ(16, bodyPxFor(640, 480));
    EXPECT_EQ(18, bodyPxFor(960, 544));
    EXPECT_EQ(24, bodyPxFor(720, 720));
    EXPECT_EQ(24, bodyPxFor(1280, 720));
    EXPECT_EQ(26, bodyPxFor(1024, 768));
    EXPECT_EQ(36, bodyPxFor(1920, 1080));
    EXPECT_EQ(36, bodyPxFor(1080, 1920));
    EXPECT_EQ(14, bodyPxFor(320, 240));
    EXPECT_EQ(40, bodyPxFor(3840, 2160));
    EXPECT_EQ(14, bodyPxFor(640, 480, 0.5f));
}

TEST(ButtonMapLayout, RulesAtEverySize) {
    const auto all = scenes();
    for (const auto& sc : all) {
        int lastPx = 0, lastUnit = 0, lastW = 0;
        std::vector<Size> sizes(std::begin(kSizes), std::end(kSizes));
        std::sort(sizes.begin(), sizes.end(), [](Size a, Size b) { return std::min(a.w, a.h) < std::min(b.w, b.h); });
        for (const Size sz : sizes) {
            SCOPED_TRACE(sc.first + " " + std::to_string(sz.w) + "x" + std::to_string(sz.h));
            Layout L;
            ASSERT_TRUE(layout(sc.second, assets(), sz.w, sz.h, &L));
            const std::string d = dump(L);
            const int unit = std::min(sz.w, sz.h);
            const float aspect = (float)sz.w / sz.h;
            // 1. Centred on 16:9 and wider, full width otherwise.
            if (aspect >= 1.70f) {
                EXPECT_TRUE(L.centred) << d;
                EXPECT_LE(std::abs(L.panel.x + L.panel.w / 2 - sz.w / 2), 1) << d;
                EXPECT_LE(std::abs(L.panel.y + L.panel.h / 2 - sz.h / 2), 1) << d;
                EXPECT_LE(L.panel.w, (int)lroundf(sz.w * 0.80f)) << d;
            } else {
                const int m = std::max(4, (int)lroundf(unit * 0.02f));
                EXPECT_GE(L.panel.w, sz.w - 2 * (int)ceilf(0.02f * unit)) << d;
                EXPECT_LE(L.panel.h, sz.h - 2 * m) << d;
            }
            // 2. Inside the screen, everything inside the panel; items inside the body's columns.
            const Rect screen{0, 0, sz.w, sz.h};
            EXPECT_TRUE(L.panel.inside(screen)) << d;
            for (const auto& t : L.fixed) EXPECT_TRUE(t.r.inside(L.panel)) << t.text << "\n" << d;
            EXPECT_TRUE(L.body.inside(L.panel)) << d;
            for (const auto& it : L.items) {
                const Rect band{L.body.x, it.y, L.body.w, it.h};
                EXPECT_LE(it.h, L.body.h) << "an item taller than the view\n" << d;
                for (const auto& t : it.texts) EXPECT_TRUE(t.r.inside(band)) << t.text << "\n" << d;
                for (const auto& c : it.chips) EXPECT_TRUE(c.inside(band)) << d;
                for (const auto& l : it.lines) {
                    EXPECT_TRUE(l.x0 >= band.x - 1 && l.x0 <= band.r() + 1 && l.y0 >= band.y - 1 && l.y0 <= band.b() + 1) << d;
                    EXPECT_TRUE(l.x1 >= band.x - 1 && l.x1 <= band.r() + 1 && l.y1 >= band.y - 1 && l.y1 <= band.b() + 1) << d;
                }
                if (it.drawing) {
                    EXPECT_GE(it.drawBox.x, band.x - 1) << d;
                    EXPECT_LE(it.drawBox.r(), band.r() + 1) << d;
                }
            }
            // 3. No text narrower than its words.
            for (const auto& t : L.fixed) EXPECT_GE(t.r.w, t.textW) << t.text;
            for (const auto& it : L.items)
                for (const auto& t : it.texts) EXPECT_GE(t.r.w, t.textW) << t.text;
            // 4. Nothing overlaps; no leader runs through another chip.
            for (const auto& it : L.items) {
                std::vector<Rect> boxes;
                for (const auto& t : it.texts) if (t.role != Role::kChip) boxes.push_back(t.r);
                for (const auto& c : it.chips) boxes.push_back(c);
                for (size_t i = 0; i < boxes.size(); i++)
                    for (size_t j = i + 1; j < boxes.size(); j++) EXPECT_FALSE(boxes[i].intersects(boxes[j])) << i << " " << j << "\n" << d;
                for (size_t i = 0; i < it.lines.size(); i++)
                    for (size_t j = 0; j < it.chips.size(); j++)
                        if (i != j) EXPECT_FALSE(segHits(it.lines[i], it.chips[j])) << i << " " << j << "\n" << d;
            }
            for (size_t i = 0; i < L.fixed.size(); i++)
                for (size_t j = i + 1; j < L.fixed.size(); j++) EXPECT_FALSE(L.fixed[i].r.intersects(L.fixed[j].r)) << d;
            for (size_t i = 1; i < L.items.size(); i++) EXPECT_GE(L.items[i].y, L.items[i - 1].y + L.items[i - 1].h) << d;
            // 5. Legible at every size, never smaller on a bigger screen.
            EXPECT_GE(L.bodyPx, 14);
            EXPECT_GE(L.smallPx, 13);
            // (a square screen's panel can be narrower than a smaller wide screen's)
            if (unit > lastUnit && L.panel.w >= lastW) EXPECT_GE(L.bodyPx, lastPx) << d;
            lastPx = L.bodyPx;
            lastW = L.panel.w;
            lastUnit = unit;
            // 6. Every row and hotkey shown exactly once.
            if (!sc.second.rows.empty()) EXPECT_EQ((int)sc.second.rows.size(), L.rowsPlaced) << d;
            EXPECT_EQ((int)sc.second.hotkeys.size(), L.hotkeysPlaced) << d;
            // 7. At most two pages at 640x480.
            Nav nav;
            nav.setModel(L.nav());
            if (sz.w == 640 && sz.h == 480) EXPECT_LE(nav.pageCount(), 2) << d;
            // 8. Deterministic.
            Layout again;
            ASSERT_TRUE(layout(sc.second, assets(), sz.w, sz.h, &again));
            EXPECT_EQ(d, dump(again));
        }
    }
}

// A note in a language without spaces between its words breaks where the menus' own text does: no line starts
// with a Thai vowel or tone mark, or with Japanese closing punctuation or the long vowel mark, and none ends
// with a Thai leading vowel or an opening bracket. (The fonts here have none of these characters: each is as
// wide as the empty box, so lines wrap all the same.)
TEST(ButtonMapLayout, ThaiAndJapaneseLineBreaks) {
    Scene base;
    for (const auto& sc : scenes())
        if (sc.first == "snes") base = sc.second;
    ASSERT_FALSE(base.rows.empty());
    const auto marks = [](const std::string& s) {   // its characters, all of three bytes
        std::set<std::string> out;
        for (size_t i = 0; i + 3 <= s.size(); i += 3) out.insert(s.substr(i, 3));
        return out;
    };
    const std::set<std::string> neverFirst =
        marks("\u0E30\u0E31\u0E32\u0E33\u0E34\u0E35\u0E36\u0E37\u0E38\u0E39\u0E47\u0E48\u0E49\u0E4A\u0E4B\u0E4C。、」）ー");
    const std::set<std::string> neverLast = marks("\u0E40\u0E41\u0E42\u0E43\u0E44「（");
    for (const std::string& part : {std::string("กดปุ่มนี้ค้างไว้เพื่อเปิดเมนูและเลือกเกมที่ต้องการเล่นต่อ"),
                                    std::string("設定は「コントローラー」の画面で変えられます。（いつでも元に戻せます。）")}) {
        const std::string note = part + part + part;
        Scene s = base;
        s.notes = {note};
        int wrapped = 0;
        for (const Size sz : kSizes) {
            SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h));
            Layout L;
            ASSERT_TRUE(layout(s, assets(), sz.w, sz.h, &L));
            std::vector<std::string> lines;
            std::string joined;
            for (const auto& t : L.fixed)
                if (note.find(t.text) != std::string::npos) {
                    lines.push_back(t.text);
                    joined += t.text;
                }
            EXPECT_EQ(note, joined) << dump(L);
            for (size_t i = 1; i < lines.size(); i++) {
                wrapped++;
                ASSERT_GE(lines[i - 1].size(), 3u);
                EXPECT_EQ(0u, neverFirst.count(lines[i].substr(0, 3))) << lines[i];
                EXPECT_EQ(0u, neverLast.count(lines[i - 1].substr(lines[i - 1].size() - 3))) << lines[i - 1];
            }
        }
        EXPECT_GT(wrapped, 0);
    }
}

// The design targets of §7.2: panel sizes and body text.
TEST(ButtonMapLayout, PanelTargets) {
    Scene s;
    s.title = "SNES";
    s.rows.push_back({"btn-a", "A", "A", false});
    struct T { int w, h, pw, ph, px; bool centred; };
    const T kT[] = {{1280, 720, 972, 648, 24, true},  {1920, 1080, 1458, 972, 36, true}, {960, 544, 735, 490, 18, true},
                    {854, 480, 648, 432, 16, true},   {640, 480, 620, 460, 16, false},   {720, 720, 692, 692, 24, false},
                    {1024, 768, 994, 738, 26, false}, {800, 480, 780, 460, 16, false}};
    for (const auto& t : kT) {
        Layout L;
        ASSERT_TRUE(layout(s, assets(), t.w, t.h, &L));
        EXPECT_EQ(t.pw, L.panel.w) << t.w << "x" << t.h;
        EXPECT_EQ(t.ph, L.panel.h) << t.w << "x" << t.h;
        EXPECT_EQ(t.px, L.bodyPx) << t.w << "x" << t.h;
        EXPECT_EQ(t.centred, L.centred) << t.w << "x" << t.h;
    }
    Layout P;
    ASSERT_TRUE(layout(s, assets(), 1080, 1920, &P));
    EXPECT_LT(P.panel.h, 1920 - 44);   // portrait: as tall as the content
    EXPECT_EQ(1036, P.panel.w);
}

// ---- navigation over real layouts ----

TEST(ButtonMapNav, PagingAtEverySize) {
    for (const auto& sc : scenes()) {
        for (const Size sz : kSizes) {
            SCOPED_TRACE(sc.first + " " + std::to_string(sz.w) + "x" + std::to_string(sz.h));
            Layout L;
            ASSERT_TRUE(layout(sc.second, assets(), sz.w, sz.h, &L));
            Nav nav;
            nav.setModel(L.nav());
            const int pages = nav.pageCount();
            EXPECT_EQ(1, nav.page());
            EXPECT_FALSE(nav.pageUp());
            EXPECT_FALSE(nav.lineUp());
            int steps = 0;
            std::vector<bool> seen(L.items.size(), false);
            auto mark = [&] {
                for (size_t i = 0; i < L.items.size(); i++)
                    if (L.items[i].y >= nav.scroll() - 0.5f && L.items[i].y + L.items[i].h <= nav.scroll() + L.body.h + 0.5f) seen[i] = true;
            };
            mark();
            while (nav.pageDown()) {
                steps++;
                EXPECT_EQ(steps + 1, nav.page());
                mark();
                ASSERT_LE(steps, 50);
            }
            EXPECT_EQ(pages - 1, steps);
            EXPECT_EQ(pages, nav.page());
            EXPECT_FALSE(nav.canDown());
            EXPECT_FALSE(nav.pageDown());
            EXPECT_FALSE(nav.lineDown());   // no movement past the end
            for (size_t i = 0; i < seen.size(); i++) EXPECT_TRUE(seen[i]) << "item " << i << " never wholly on screen";
            int back = 0;
            while (nav.pageUp()) ASSERT_LE(++back, 50);
            EXPECT_EQ(pages - 1, back);
            EXPECT_EQ(0.0f, nav.scroll());
            // Line by line reaches the same end, one item at a time.
            int lines = 0;
            while (nav.lineDown()) ASSERT_LE(++lines, 500);
            EXPECT_EQ(nav.maxScroll(), nav.scroll());
            EXPECT_LE(lines, (int)L.items.size());
        }
    }
}

TEST(ButtonMapNav, SectionsWithTheDpad) {
    int checked = 0;
    for (const auto& sc : scenes()) {
        if (sc.second.hotkeys.empty()) continue;
        Layout L;
        ASSERT_TRUE(layout(sc.second, assets(), 640, 480, &L));
        Nav nav;
        nav.setModel(L.nav());
        ASSERT_EQ(2u, L.sections.size()) << sc.first;
        EXPECT_EQ(0, nav.section());
        // To the hotkeys, or as far as the panel scrolls; there, or with all of it on one page, no further.
        const float hotkeys = std::min((float)L.items[L.sections[1]].y, nav.maxScroll());
        EXPECT_EQ(hotkeys > 0.5f, nav.nextSection()) << sc.first;
        EXPECT_EQ(hotkeys, nav.scroll()) << sc.first;
        EXPECT_FALSE(nav.nextSection()) << sc.first;
        EXPECT_EQ(hotkeys, nav.scroll()) << sc.first;
        nav.prevSection();
        nav.prevSection();
        EXPECT_EQ(0.0f, nav.scroll()) << sc.first;
        EXPECT_FALSE(nav.prevSection());
        checked++;
    }
    EXPECT_GT(checked, 0);
}

// ---- touch, on real layouts ----

TEST(ButtonMapNav, TapOutsideClosesTapInsideDoesNothing) {
    const auto all = scenes();
    ASSERT_FALSE(all.empty());
    const Scene s = all.front().second;
    for (const Size sz : {Size{640, 480}, Size{1920, 1080}}) {
        Layout L;
        ASSERT_TRUE(layout(s, assets(), sz.w, sz.h, &L));
        Nav nav;
        nav.setModel(L.nav());
        nav.touchDown(2, 2, 0);
        EXPECT_EQ(NavAction::kClose, nav.touchUp(50)) << sz.w;
        nav.touchDown(L.panel.x + L.panel.w / 2.0f, L.panel.y + 10.0f, 100);
        EXPECT_EQ(NavAction::kNone, nav.touchUp(150)) << sz.w;
        // The same taps from a touch panel at another resolution, mapped onto the layout.
        nav.setTouchSpace(sz.w / 2.0f, sz.h / 2.0f, sz.w, sz.h);
        nav.touchDown((L.panel.x + L.panel.w / 2.0f) / 2, (L.panel.y + 10.0f) / 2, 200);
        EXPECT_EQ(NavAction::kNone, nav.touchUp(250));
        nav.touchDown(0.5f, 0.5f, 300);
        EXPECT_EQ(NavAction::kClose, nav.touchUp(350));
    }
}

// ---- touch and keys on a synthetic body ----

namespace {
NavModel model(int items = 20, int h = 30, int view = 200) {
    NavModel m;
    for (int i = 0; i < items; i++) { m.itemY.push_back(i * h); m.itemH.push_back(h); }
    m.sections = {0, items / 2};
    m.viewH = view;
    m.panel = {20, 20, 600, 440};
    m.body = {40, 80, 560, (float)view};
    m.slop = 10;
    m.swipeMin = 38;
    return m;
}
}  // namespace

TEST(ButtonMapNav, ScrollBoundsAndPages) {
    Nav nav;
    nav.setModel(model());
    // 20 items of 30 in a 200 view: 6 whole items a page, the last page from item 18.
    EXPECT_EQ(4, nav.pageCount());
    EXPECT_EQ(540.0f, nav.maxScroll());
    EXPECT_TRUE(nav.lineDown());
    EXPECT_EQ(30.0f, nav.scroll());
    EXPECT_TRUE(nav.pageDown());
    EXPECT_EQ(210.0f, nav.scroll());   // item 7, the first not wholly shown
    nav.scrollTo(10000);
    EXPECT_EQ(540.0f, nav.scroll());
    EXPECT_EQ(4, nav.page());
    nav.scrollTo(-50);
    EXPECT_EQ(0.0f, nav.scroll());
    EXPECT_TRUE(nav.nextSection());
    EXPECT_EQ(300.0f, nav.scroll());
    EXPECT_TRUE(nav.prevSection());
    EXPECT_EQ(0.0f, nav.scroll());
    // Content that fits: one page, nothing moves.
    Nav small;
    small.setModel(model(3));
    EXPECT_EQ(1, small.pageCount());
    EXPECT_FALSE(small.lineDown());
    EXPECT_FALSE(small.pageDown());
    EXPECT_FALSE(small.nextSection());
    EXPECT_EQ(0.0f, small.scroll());
}

TEST(ButtonMapNav, DragFollowsTheFinger) {
    Nav nav;
    nav.setModel(model());
    nav.touchDown(300, 300, 0);
    nav.touchMove(300, 295, 10);    // inside the slop: nothing
    EXPECT_EQ(0.0f, nav.scroll());
    nav.touchMove(300, 285, 20);    // past it: the drag starts here
    nav.touchMove(300, 205, 1000);  // 80 px up, slowly
    EXPECT_EQ(80.0f, nav.scroll());
    EXPECT_TRUE(nav.dragging());
    nav.touchMove(300, 405, 2000);  // past the top: clamped
    EXPECT_EQ(0.0f, nav.scroll());
    EXPECT_EQ(NavAction::kNone, nav.touchUp(3000));
    EXPECT_FALSE(nav.flinging());   // held still: no flick
}

TEST(ButtonMapNav, FlingDecaysAndStopsAtTheEnds) {
    Nav nav;
    nav.setModel(model());
    nav.touchDown(300, 400, 0);
    nav.touchMove(300, 380, 16);
    nav.touchMove(300, 340, 32);
    nav.touchMove(300, 300, 48);    // 2.5 px/ms upward
    nav.touchUp(56);
    ASSERT_TRUE(nav.flinging());
    float last = nav.scroll(), lastStep = 1e9f;
    int64_t t = 56;
    while (nav.tick(t += 16)) {
        const float step = nav.scroll() - last;
        EXPECT_GE(step, -0.001f);             // one way
        EXPECT_LE(step, lastStep + 0.001f);   // slowing down
        lastStep = step;
        last = nav.scroll();
        ASSERT_LT(t, 20000);
    }
    EXPECT_FALSE(nav.flinging());
    EXPECT_LE(nav.scroll(), nav.maxScroll());
    // A hard flick stops at the end, exactly.
    nav.touchDown(300, 400, 30000);
    nav.touchMove(300, 300, 30010);
    nav.touchMove(300, 100, 30020);   // 20 px/ms
    nav.touchUp(30025);
    while (nav.tick(t += 16)) ASSERT_LT(t, 60000);
    EXPECT_EQ(nav.maxScroll(), nav.scroll());
    // A finger landing on a fling stops it and taps nothing (not even outside the panel).
    nav.scrollTo(0);
    nav.touchDown(300, 100, 70000);
    nav.touchMove(300, 300, 70010);
    nav.touchMove(300, 100, 70020);
    nav.touchUp(70025);
    EXPECT_EQ(200.0f, nav.scroll());   // the drag's 200 px, short of the end
    ASSERT_TRUE(nav.flinging());
    nav.touchDown(5, 5, 70030);
    EXPECT_FALSE(nav.flinging());
    EXPECT_EQ(NavAction::kNone, nav.touchUp(70040));
}

TEST(ButtonMapNav, SwipeSwitchesSections) {
    Nav nav;
    nav.setModel(model());
    nav.touchDown(400, 300, 0);
    nav.touchMove(380, 302, 10);
    nav.touchMove(340, 303, 20);   // 60 px left
    EXPECT_EQ(NavAction::kNextSection, nav.touchUp(30));
    EXPECT_EQ(300.0f, nav.scroll());
    nav.touchDown(300, 300, 100);
    nav.touchMove(320, 300, 110);
    nav.touchMove(360, 301, 120);
    EXPECT_EQ(NavAction::kPrevSection, nav.touchUp(130));
    EXPECT_EQ(0.0f, nav.scroll());
    nav.touchDown(300, 300, 200);
    nav.touchMove(325, 300, 210);   // past the slop, short of a swipe
    EXPECT_EQ(NavAction::kNone, nav.touchUp(220));
}

TEST(ButtonMapNav, MultiFingerGesturesAreDropped) {
    Nav nav;
    nav.setModel(model());
    nav.pointers(1);
    nav.touchDown(5, 5, 0);
    nav.pointers(2);   // a second finger: Nano's two-finger tap, not the overlay's
    EXPECT_EQ(NavAction::kNone, nav.touchUp(20));
    nav.touchDown(5, 5, 30);
    EXPECT_EQ(NavAction::kNone, nav.touchUp(40));   // still multi until every finger is up
    nav.pointers(0);
    nav.touchDown(5, 5, 50);
    EXPECT_EQ(NavAction::kClose, nav.touchUp(60));
}

// ---- buttons and the stick ----

TEST(ButtonMapNavInput, ButtonsByPositionThroughThePadModel) {
    PadSpec s;
    std::string json = slurp(nanoDir() + "/test/fixtures/buttonmap/pads/rg_cube.json");
    ASSERT_TRUE(padSpecFromJson(json, &s));
    GamepadState off;
    const NavConfig c = navConfigFor(padModel(s, off));
    EXPECT_EQ(Phys::South, c.back);    // Nano's Back is BTN_EAST, the bottom button on the Cube
    EXPECT_EQ(Phys::West, c.toggle);
    EXPECT_EQ(Phys::East, c.ok);       // BTN_SOUTH, the right button
    EXPECT_EQ(Phys::North, c.edit);    // BTN_NORTH, the top one
    GamepadState swap;
    swap.running = swap.swap = true;
    // With gammapad running and ABXY Swap on, the bottom button still sends BTN_EAST to Nano (the swap
    // reaches the game's pad only: NanoButtonMap_test's southEvdev(cube(true, true))).
    EXPECT_EQ(Phys::South, navConfigFor(padModel(s, swap)).back);
    NavInput in(c);
    EXPECT_EQ(NavAction::kClose, in.button(Phys::South, true, 0));
    EXPECT_EQ(NavAction::kClose, in.button(Phys::Start, true, 0));
    EXPECT_EQ(NavAction::kToggleView, in.button(Phys::West, true, 0));
    EXPECT_EQ(NavAction::kPageDown, in.button(Phys::R1, true, 0));
    in.button(Phys::R1, false, 10);
    EXPECT_EQ(NavAction::kPageUp, in.button(Phys::L1, true, 20));
    in.button(Phys::L1, false, 30);
    EXPECT_EQ(NavAction::kNextSection, in.button(Phys::DRight, true, 40));
    in.button(Phys::DRight, false, 50);
    EXPECT_EQ(NavAction::kNone, in.button(Phys::North, true, 60));
}

TEST(ButtonMapNavInput, RepeatOnHold) {
    NavInput in;
    EXPECT_EQ(NavAction::kLineDown, in.button(Phys::DDown, true, 0));
    EXPECT_EQ(NavAction::kNone, in.tick(349));
    EXPECT_EQ(NavAction::kLineDown, in.tick(350));
    EXPECT_EQ(NavAction::kNone, in.tick(400));
    EXPECT_EQ(NavAction::kLineDown, in.tick(440));
    EXPECT_EQ(NavAction::kLineDown, in.tick(2000));   // a late tick repeats once, not a burst
    EXPECT_EQ(NavAction::kNone, in.tick(2001));
    in.button(Phys::DDown, false, 2010);
    EXPECT_EQ(NavAction::kNone, in.tick(5000));
}

TEST(ButtonMapNavInput, StickDeadzoneEdgeAndRepeat) {
    NavInput in;
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.3f, 0));    // inside the dead zone
    EXPECT_EQ(NavAction::kNone, in.stick(0.2f, 0.49f, 10));
    EXPECT_EQ(NavAction::kLineDown, in.stick(0.1f, 0.6f, 20));   // the edge acts once
    EXPECT_EQ(NavAction::kNone, in.stick(0.1f, 0.9f, 30));
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.4f, 40));   // above the release: still held
    EXPECT_EQ(NavAction::kLineDown, in.tick(20 + 350));       // held: repeats
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.3f, 400));  // below the release
    EXPECT_EQ(NavAction::kNone, in.tick(2000));
    EXPECT_EQ(NavAction::kLineUp, in.stick(0.0f, -0.7f, 2100));
    EXPECT_EQ(NavAction::kPrevSection, in.stick(-0.9f, -0.2f, 2200));   // a new direction past the dead zone
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.0f, 2300));
    EXPECT_EQ(NavAction::kNextSection, in.stick(0.8f, 0.1f, 2400));
    // Turned to another direction short of the dead zone: the old one stops repeating.
    EXPECT_EQ(NavAction::kNone, in.stick(0.1f, 0.4f, 2500));
    EXPECT_EQ(NavAction::kNone, in.tick(4000));
}

TEST(ButtonMapScene, BadgeHeaderAndHintFromTheResult) {
    DeviceId xbox;
    xbox.vendor = 0x045e;
    PadModel pad = padModel(standardPadSpec(xbox), GamepadState());
    MapResult r;
    r.ctx.kind = Context::kBrowser;
    r.consoleName = "Browser Controls";
    r.emulatorName = "Brave";
    r.source = Source::kConfig;
    r.browserGreyed = true;
    r.browserHint = browserHint(BrowserState::kNeedsControllerEnable);
    Scene s = sceneFor(r, pad);
    EXPECT_EQ("Action", s.consoleHeader);
    EXPECT_TRUE(s.greyed);
    EXPECT_EQ(r.browserHint, s.hint);
    EXPECT_EQ("", s.badge);

    MapResult d;
    d.ctx.kind = Context::kGame;
    d.consoleName = "GameCube";
    d.emulatorName = "Dolphin";
    d.source = Source::kNotMapped;
    d.notMappedWhere = "Settings > GameCube Input";
    d.notes.push_back("ignored");
    // wiictl53: not mapped keeps the drawing's controls (build() gives each one unbound): dimmed, "—".
    Row unbound;
    unbound.consoleId = "btn-a";
    unbound.consoleName = "A";
    d.rows = {unbound};
    unbound.consoleId = "dpad";
    unbound.consoleName = "D-Pad";
    d.rows.push_back(unbound);
    s = sceneFor(d, pad);
    EXPECT_EQ("Console button", s.consoleHeader);
    EXPECT_EQ("Not mapped in Dolphin", s.badge);
    EXPECT_EQ("Map it in Settings > GameCube Input", s.hint);
    ASSERT_EQ(2u, s.rows.size());
    for (const auto& row : s.rows) {
        EXPECT_TRUE(row.dim) << row.anchor;
        EXPECT_EQ("\xE2\x80\x94", row.keys) << row.anchor;
    }
    EXPECT_EQ("btn-a", s.rows[0].anchor);
    // A row bound to what this handheld lacks (a motion sensor) is dimmed too.
    Row motion;
    motion.consoleName = "Motion";
    motion.offPad = "Motion sensor";
    motion.keys = "Needs a motion sensor";
    motion.dim = true;
    d.source = Source::kConfig;
    d.rows = {motion};
    s = sceneFor(d, pad);
    ASSERT_EQ(1u, s.rows.size());
    EXPECT_TRUE(s.rows[0].dim);
    EXPECT_EQ("Needs a motion sensor", s.rows[0].keys);
    d.rows.clear();
    d.source = Source::kNotMapped;

    d.source = Source::kConfig;
    d.emulatorName = "RetroArch Snes9x";
    d.notes = {"Game remap: Super Metroid (USA).rmp"};
    s = sceneFor(d, pad);
    EXPECT_EQ("From your RetroArch settings \xC2\xB7 Game remap: Super Metroid (USA).rmp", s.badge);
}

// Arcade games' own button names (arcade_controls_plan.md phase 3) are longer than a console's
// letters: the arcade scene with every name at the longest the arcade layer passes on
// (bmap::arcade::kMaxLabel, 32 bytes) still lays out at every size, each row once, inside the panel,
// nothing cut narrower than its words and nothing overlapping.
TEST(ButtonMapLayout, LongArcadeLabels) {
    Scene base;
    bool found = false;
    for (const auto& sc : scenes())
        if (sc.first == "arcade") { base = sc.second; found = true; }
    ASSERT_TRUE(found) << "test/buttonmap/scenes/arcade.json";
    static const char* const kNames[] = {"High Attack - Medium", "Low Attack - Fierce", "Fierce Punch", "Roundhouse Kick",
                                         "Left/Right (Right Stick)", "Up/Down (Right Stick)", "Brake Pedal", "Gear Shift"};
    size_t i = 0;
    for (auto& row : base.rows) {
        if (row.anchor == "btn-coin" || row.anchor == "btn-start" || row.anchor.compare(0, 5, "stick") == 0) continue;
        std::string name = kNames[i++ % (sizeof(kNames) / sizeof(kNames[0]))];
        while (name.size() < 32) name += name.size() == 31 ? "!" : " X";
        row.console = name.substr(0, 32);
    }
    base.rows.push_back({"", "3x Punch (all three punches)  XY", "L2", false});
    base.badge = "From your RetroArch settings \xC2\xB7 FinalBurn Neo's layout for this game";
    for (const Size sz : kSizes) {
        SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h));
        Layout L;
        ASSERT_TRUE(layout(base, assets(), sz.w, sz.h, &L));
        const std::string d = dump(L);
        EXPECT_EQ((int)base.rows.size(), L.rowsPlaced) << d;
        for (const auto& t : L.fixed) {
            EXPECT_TRUE(t.r.inside(L.panel)) << t.text << "\n" << d;
            EXPECT_GE(t.r.w, t.textW) << t.text;
        }
        for (const auto& it : L.items) {
            const Rect band{L.body.x, it.y, L.body.w, it.h};
            std::vector<Rect> boxes;
            for (const auto& t : it.texts) {
                EXPECT_TRUE(t.r.inside(band)) << t.text << "\n" << d;
                EXPECT_GE(t.r.w, t.textW) << t.text << "\n" << d;
                if (t.role != Role::kChip) boxes.push_back(t.r);
            }
            for (const auto& c : it.chips) boxes.push_back(c);
            for (size_t a = 0; a < boxes.size(); a++)
                for (size_t b = a + 1; b < boxes.size(); b++) EXPECT_FALSE(boxes[a].intersects(boxes[b])) << a << " " << b << "\n" << d;
        }
        EXPECT_GE(L.bodyPx, 14);
    }
}

// The arcade header's notes (phase 4): under the badge, one line, inside the panel at every size; the
// scene takes them from the result and the golden scenes from their JSON.
TEST(ButtonMapScene, ArcadeHeaderNotes) {
    DeviceId xbox;
    xbox.vendor = 0x045e;
    const PadModel pad = padModel(standardPadSpec(xbox), GamepadState());
    MapResult r;
    r.ctx.kind = Context::kGame;
    r.consoleName = "Arcade";
    r.emulatorName = "RetroArch MAME";
    r.source = Source::kConfig;
    r.drawing = "arcade1";
    r.headerNotes = {"4-way stick", "Insert a coin with Select, then press Start",
                     "Each pad is its own player; its Select and Start are that player's Coin and Start"};
    Scene s = sceneFor(r, pad);
    EXPECT_EQ(r.headerNotes, s.notes);
    r.source = Source::kNotMapped;
    EXPECT_TRUE(sceneFor(r, pad).notes.empty());
    Scene fromJson;
    ASSERT_TRUE(sceneFromJson("{\"title\": \"Arcade\", \"notes\": [\"4-way stick\", \"\"]}", &fromJson));
    EXPECT_EQ(std::vector<std::string>{"4-way stick"}, fromJson.notes);
    s.rows.push_back({"stick-l", "Stick", "D-pad / Left stick", false});
    s.rows.push_back({"btn-1", "1", "B", false});
    for (const Size sz : kSizes) {
        SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h));
        Layout L;
        ASSERT_TRUE(layout(s, assets(), sz.w, sz.h, &L));
        bool found = false;
        for (const auto& t : L.fixed) {
            EXPECT_TRUE(t.r.inside(L.panel)) << t.text;
            if (t.text.find("4-way stick") == 0) found = true;
        }
        EXPECT_TRUE(found) << dump(L);
        EXPECT_EQ(2, L.rowsPlaced);
    }
}

// ---- wiibmap53: per-game labels in the panel (cases 19-25, 27) ----

namespace {

Scene labelledScene(bool table) {
    Scene base;
    for (const auto& sc : scenes())
        if (sc.first == "wii_nunchuk") base = sc.second;
    EXPECT_FALSE(base.rows.empty()) << "test/buttonmap/scenes/wii_nunchuk.json";
    base.table = table;
    static const char* const kLabels[] = {"Jump", "Shoot Star Bits", "Spin", "", "Abcdefghijklmnopqrstuvwx",
                                          "Star Pointer", "Tilt mode", "Camera"};
    size_t i = 0;
    for (auto& r : base.rows) r.label = kLabels[i++ % (sizeof(kLabels) / sizeof(kLabels[0]))];
    return base;
}

void checkInside(const Layout& L, const std::string& d) {
    for (const auto& t : L.fixed) {
        EXPECT_TRUE(t.r.inside(L.panel)) << t.text << "\n" << d;
        EXPECT_GE(t.r.w, t.textW) << t.text;
    }
    for (const auto& it : L.items) {
        const Rect band{L.body.x, it.y, L.body.w, it.h};
        std::vector<Rect> boxes;
        for (const auto& t : it.texts) {
            EXPECT_TRUE(t.r.inside(band)) << t.text << "\n" << d;
            EXPECT_GE(t.r.w, t.textW) << t.text << "\n" << d;
            if (t.role != Role::kChip) boxes.push_back(t.r);
        }
        for (const auto& c : it.chips) boxes.push_back(c);
        for (size_t a = 0; a < boxes.size(); a++)
            for (size_t b = a + 1; b < boxes.size(); b++) EXPECT_FALSE(boxes[a].intersects(boxes[b])) << a << " " << b << "\n" << d;
    }
}

const TextBox* textOf(const Item& it, const std::string& text) {
    for (const auto& t : it.texts)
        if (t.text == text) return &t;
    return nullptr;
}

}  // namespace

// Settings > Font Size at its largest (1.30) on the small screens: the text is larger where nothing wraps,
// never smaller than at the normal size, and everything still has its place.
TEST(ButtonMapLayout, LargestFontSize) {
    EXPECT_EQ(21, bodyPxFor(640, 480, 1.30f));
    EXPECT_EQ(31, bodyPxFor(720, 720, 1.30f));
    for (const auto& sc : scenes())
        for (const Size sz : {Size{640, 480}, Size{720, 720}}) {
            SCOPED_TRACE(sc.first + " " + std::to_string(sz.w) + "x" + std::to_string(sz.h));
            Layout normal, large;
            ASSERT_TRUE(layout(sc.second, assets(), sz.w, sz.h, &normal));
            Scene s = sc.second;
            s.fontScale = 1.30f;
            ASSERT_TRUE(layout(s, assets(), sz.w, sz.h, &large));
            const std::string d = dump(large);
            EXPECT_GE(large.bodyPx, normal.bodyPx) << d;
            if (sc.first == "snes" || sc.first == "n64_table") EXPECT_EQ(bodyPxFor(sz.w, sz.h, 1.30f), large.bodyPx) << d;
            checkInside(large, d);
            for (const auto& it : large.items) EXPECT_LE(it.h, large.body.h) << d;
            if (!s.rows.empty()) EXPECT_EQ((int)s.rows.size(), large.rowsPlaced) << d;
            EXPECT_EQ((int)s.hotkeys.size(), large.hotkeysPlaced) << d;
        }
}

// Cases 19, 20, 21: the table's third column at every size (portrait too: the label under the console
// name), a 24-character label wrapping inside its column, every row once, right to left mirrored.
TEST(ButtonMapLabelsLayout, ThreeColumnTable) {
    const Scene s = labelledScene(true);
    ASSERT_FALSE(s.rows.empty());
    for (bool rtl : {false, true}) {
        Scene sc = s;
        sc.rtl = rtl;
        for (const Size sz : kSizes) {
            SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h) + (rtl ? " rtl" : ""));
            Layout L;
            ASSERT_TRUE(layout(sc, assets(), sz.w, sz.h, &L));
            const std::string d = dump(L);
            EXPECT_TRUE(L.labelColumn) << d;
            EXPECT_EQ((int)sc.rows.size(), L.rowsPlaced) << d;
            checkInside(L, d);
            ASSERT_EQ(sc.rows.size(), L.rowItem.size());
            for (size_t i = 0; i < sc.rows.size(); i++) EXPECT_GE(L.rowItem[i], 0) << i;
            // The first row: console | keys | label, the label's column last in reading order.
            const Item& first = L.items[L.rowItem[0]];
            const TextBox* con = textOf(first, sc.rows[0].console);
            const TextBox* lab = textOf(first, sc.rows[0].label);
            ASSERT_NE(nullptr, con) << d;
            ASSERT_NE(nullptr, lab) << d;
            if (sz.w >= sz.h) EXPECT_TRUE(rtl ? lab->r.x < con->r.x : lab->r.x > con->r.x) << d;
            else EXPECT_GT(lab->r.y, con->r.y) << d;   // portrait: under the console name
            // A row with no label shows a dim dash.
            const Item& none = L.items[L.rowItem[3]];
            const TextBox* dash = textOf(none, "\xE2\x80\x94");
            ASSERT_NE(nullptr, dash) << d;
        }
    }
    // Without labels: the two-column table of before.
    Scene plain = s;
    for (auto& r : plain.rows) r.label.clear();
    Layout L;
    ASSERT_TRUE(layout(plain, assets(), 1280, 720, &L));
    EXPECT_FALSE(L.labelColumn);
}

// Case 22: edit mode: one row a line, the selected row marked, "Default: ..." under the user's label.
TEST(ButtonMapLabelsLayout, EditModeHighlightAndDefault) {
    Scene s = labelledScene(true);
    ASSERT_GE(s.rows.size(), 3u);
    s.editing = true;
    s.selRow = 2;
    s.rows[2].label = "Spin attack";
    s.rows[2].labelUser = true;
    s.rows[2].labelDefault = "Spin";
    for (const Size sz : kSizes) {
        SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h));
        Layout L;
        ASSERT_TRUE(layout(s, assets(), sz.w, sz.h, &L));
        const std::string d = dump(L);
        checkInside(L, d);
        int selected = 0;
        for (const auto& it : L.items) selected += it.selected ? 1 : 0;
        EXPECT_EQ(1, selected) << d;
        const Item& sel = L.items[L.rowItem[2]];
        EXPECT_TRUE(sel.selected);
        EXPECT_NE(nullptr, textOf(sel, "Default: Spin")) << d;
        const TextBox* user = textOf(sel, "Spin attack");
        ASSERT_NE(nullptr, user) << d;
        EXPECT_EQ(Role::kLabelUser, user->role);
        // Another row's user label equal to nothing of Thimsy's: "Default: none" only when selected.
        EXPECT_EQ(nullptr, textOf(L.items[L.rowItem[1]], "Default: none"));
    }
    s.rows[2].labelDefault.clear();
    Layout L;
    ASSERT_TRUE(layout(s, assets(), 1280, 720, &L));
    EXPECT_NE(nullptr, textOf(L.items[L.rowItem[2]], "Default: none"));
    // A long translated format with a long default (wiibmap53 review): the line is whole (no fixed
    // buffer cuts it), and its "%s" is replaced, never used as a printf format ("%d" stays as text).
    s.rows[2].labelDefault = "Punch Kick Punch Kick Punch Kick Punch Kick Punch Kick";
    s.defaultFormat = "Thimsy ships this label for this control in this game, before any of yours %d: %s (end)";
    ASSERT_TRUE(layout(s, assets(), 1920, 1080, &L));
    std::string joined;
    for (const auto& t : L.items[L.rowItem[2]].texts)
        if (t.role == Role::kHint) joined += t.text;
    std::string want = "Thimsy ships this label for this control in this game, before any of yours %d: " +
                       s.rows[2].labelDefault + " (end)";
    auto noSpaces = [](std::string x) { x.erase(std::remove(x.begin(), x.end(), ' '), x.end()); return x; };
    EXPECT_EQ(noSpaces(want), noSpaces(joined)) << dump(L);
}

// Case 25: the "Reset all" box inside the panel, No first in reading order.
TEST(ButtonMapLabelsLayout, ConfirmBox) {
    Scene s = labelledScene(true);
    s.editing = true;
    s.selRow = 0;
    s.confirm = true;
    for (bool rtl : {false, true}) {
        s.rtl = rtl;
        for (const Size sz : kSizes) {
            SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h));
            Layout L;
            ASSERT_TRUE(layout(s, assets(), sz.w, sz.h, &L));
            EXPECT_TRUE(L.confirmBox.inside(L.panel)) << dump(L);
            EXPECT_TRUE(L.noBox.inside(L.confirmBox));
            EXPECT_TRUE(L.yesBox.inside(L.confirmBox));
            EXPECT_FALSE(L.noBox.intersects(L.yesBox));
            EXPECT_TRUE(rtl ? L.noBox.x > L.yesBox.x : L.noBox.x < L.yesBox.x);
            ASSERT_GE(L.confirmTexts.size(), 3u);
            for (const auto& t : L.confirmTexts) EXPECT_TRUE(t.r.inside(L.confirmBox)) << t.text;
            std::vector<uint8_t> px;
            EXPECT_TRUE(render(s, assets(), L, 0, &px));
        }
    }
}

// The answer the box is on shows in every look: its button in the accent colour, the other not (the DSi
// and Minima looks draw their chips in the accent too, and both answers were drawn as chips).
TEST(ButtonMapLabelsLayout, ConfirmAnswerShows) {
    Scene s = labelledScene(true);
    s.editing = s.confirm = true;
    s.selRow = 0;
    for (const Palette& pal : {paletteXmb(), paletteDsi(), paletteMinima()}) {
        s.pal = pal;
        for (bool yes : {false, true}) {
            s.confirmYes = yes;
            Layout L;
            ASSERT_TRUE(layout(s, assets(), 720, 720, &L));
            std::vector<uint8_t> px;
            ASSERT_TRUE(render(s, assets(), L, 0, &px));
            // Beside the word, inside the button's round end.
            auto isAccent = [&](const Rect& b) {
                const uint8_t* p = &px[((size_t)(b.y + b.h / 2) * L.w + b.x + b.h / 2) * 4];
                return p[0] == pal.accent.r && p[1] == pal.accent.g && p[2] == pal.accent.b;
            };
            EXPECT_EQ(yes, isAccent(L.yesBox));
            EXPECT_EQ(!yes, isAccent(L.noBox));
        }
    }
}

// A name cut in the middle of a character is drawn, not thrown on; the fallback fonts are enough.
TEST(ButtonMapLabelsLayout, CutCharacterAndFallbackFontAlone) {
    Scene s = labelledScene(true);
    ASSERT_FALSE(s.rows.empty());
    s.rows[0].console = std::string(200, 'w') + "\xE3\x81";
    Layout L;
    EXPECT_TRUE(layout(s, assets(), 640, 480, &L));
    Assets a = assets();
    a.fallbackFonts = {a.fontPath};
    a.fontPath = "/nonexistent.ttf";
    EXPECT_TRUE(layout(s, a, 640, 480, &L));
    a.fallbackFonts.clear();
    EXPECT_FALSE(layout(s, a, 640, 480, &L));
}

// A Chinese Nano asks for the CJK collection's third face: a plain font under that name has only one, which
// draws.
TEST(ButtonMapLabelsLayout, ACollectionWithoutTheLanguagesFaceDrawsWithItsFirst) {
    char dir[] = "/tmp/bmapttcXXXXXX";
    ASSERT_TRUE(mkdtemp(dir) != nullptr);
    const std::string ttc = std::string(dir) + "/NotoSansCJK-Regular.ttc";
    const std::string font = realPath(assets().fontPath);
    ASSERT_EQ(symlink(font.c_str(), ttc.c_str()), 0);
    Assets a = assets();
    a.fallbackFonts = {ttc};
    a.fontPath = "/nonexistent.ttf";
    Layout first, third;
    EXPECT_TRUE(layout(labelledScene(false), a, 640, 480, &first));
    a.cjkFace = 2;
    EXPECT_TRUE(layout(labelledScene(false), a, 640, 480, &third));
    EXPECT_EQ(dump(first), dump(third));
    unlink(ttc.c_str());
    rmdir(dir);
}

// Cases 23, 24: a chip says what the button does after its keys, clipped at 14 characters; a crowded
// drawing sends chips to the strip, every row still shown once.
TEST(ButtonMapLabelsLayout, ChipsWithLabels) {
    EXPECT_EQ("Jump", chipLabel("Jump"));
    EXPECT_EQ("Shoot Star Bit\xE2\x80\xA6", chipLabel("Shoot Star Bits"));
    EXPECT_EQ("Abcdefghijklmn\xE2\x80\xA6", chipLabel("Abcdefghijklmnopqrstuvwx"));
    std::string ja;
    for (int i = 0; i < 20; i++) ja += "\xE3\x81\x82";
    EXPECT_EQ(ja.substr(0, 14 * 3) + "\xE2\x80\xA6", chipLabel(ja));
    const Scene s = labelledScene(false);
    for (const Size sz : kSizes) {
        SCOPED_TRACE(std::to_string(sz.w) + "x" + std::to_string(sz.h));
        Layout L;
        ASSERT_TRUE(layout(s, assets(), sz.w, sz.h, &L));
        const std::string d = dump(L);
        EXPECT_EQ((int)s.rows.size(), L.rowsPlaced) << d;
        bool labelledChip = false;
        for (const auto& it : L.items)
            for (const auto& t : it.texts)
                if (t.role == Role::kChip && t.text.find(" \xC2\xB7 ") != std::string::npos) labelledChip = true;
        EXPECT_TRUE(labelledChip) << d;
        for (const auto& it : L.items) {
            const Rect band{L.body.x, it.y, L.body.w, it.h};
            for (const auto& c : it.chips) EXPECT_TRUE(c.inside(band)) << d;
        }
    }
}

// Case 27: the user's labels and Thimsy's Wii actions are never looked up; an arcade name is.
TEST(ButtonMapLabelsLayout, TranslateLabels) {
    Scene s;
    s.rows.push_back({"btn-a", "A", "B", false, "Pause", true, "Jump", "Buttons/A", false});
    s.rows.push_back({"btn-b", "B", "R2", false, "Jump", false, "Jump", "Buttons/B", false});
    s.rows.push_back({"btn-1", "1", "Y", false, "Weak Punch", false, "Weak Punch", "button1", true});
    s.rows.push_back({"btn-2", "2", "X", false, "Pause", true, "Jump", "button2", true});
    const Translator de = [](const char* k) -> const char* {
        if (!strcmp(k, "Pause")) return "Pausieren";
        if (!strcmp(k, "Jump")) return "Springen";
        if (!strcmp(k, "Weak Punch")) return "Schwacher Schlag";
        if (!strcmp(k, "In game")) return "Im Spiel";
        return k;
    };
    s.subtitle = "Jump";   // the map's subtitle (the emulator) is looked up
    Scene edit = s;
    edit.editing = true;    // in edit mode it is the game's title: never looked up
    translateScene(&edit, de);
    EXPECT_EQ("Jump", edit.subtitle);
    translateScene(&s, de);
    EXPECT_EQ("Springen", s.subtitle);
    EXPECT_EQ("Pause", s.rows[0].label);          // the user's own
    EXPECT_EQ("Jump", s.rows[1].label);           // Thimsy's Wii action (English, Q6)
    EXPECT_EQ("Schwacher Schlag", s.rows[2].label);   // an arcade name, as before
    EXPECT_EQ("Pause", s.rows[3].label);          // the user's, over an arcade name
    EXPECT_EQ("Springen", s.rows[3].labelDefault);
    EXPECT_EQ("Im Spiel", s.labelHeader);
}

// The Virtual Boy's right D-pad has a chip at each arrow (RetroArch puts other controls on each): the
// direction alone, also in a language that writes it without a space ("RPADue: L2" had the whole name).
TEST(ButtonMapLabelsLayout, ArrowChipsSayTheDirectionAlone) {
    Scene s;
    s.title = "Virtual Boy";
    s.drawing = "virtualboy";
    s.rows.push_back({"rpad-up", "Right D-pad Up", "L2"});
    s.rows.push_back({"rpad-down", "Right D-pad Down", "L3"});
    const Translator tr = [](const char* k) -> const char* {
        if (!strcmp(k, "Left stick")) return "STICK";
        if (!strcmp(k, "Left stick Up")) return "STICKue";
        if (!strcmp(k, "Left stick Down")) return "STICKshita";
        if (!strcmp(k, "Right D-pad")) return "RPAD";
        return k;
    };
    auto chips = [](const Scene& scene) {
        Layout L;
        EXPECT_TRUE(layout(scene, assets(), 720, 720, &L));
        std::set<std::string> texts;
        for (const auto& it : L.items)
            for (const auto& t : it.texts)
                if (t.role == Role::kChip) texts.insert(t.text);
        return texts;
    };
    EXPECT_EQ((std::set<std::string>{"Up: L2", "Down: L3"}), chips(s));
    translateScene(&s, tr);
    EXPECT_EQ("RPADue", s.rows[0].console);   // the table has the whole name
    EXPECT_EQ((std::set<std::string>{"ue: L2", "shita: L3"}), chips(s));
}

// ---- callouts (the owner's 3DS map, 2026-12-16: "unreadable") ----

namespace {

// The RG Cube's key names for a drawing's controls (scripts/check_buttonmap_assets.py CHIP_KEYS).
std::string chipKeys(const Anchor& a) {
    static const std::map<std::string, std::string> keys = {
        {"btn-a", "A"}, {"btn-b", "B"}, {"btn-x", "X"}, {"btn-y", "Y"}, {"btn-l", "L1"}, {"btn-r", "R1"},
        {"btn-zl", "L2"}, {"btn-zr", "R2"}, {"btn-l1", "L1"}, {"btn-r1", "R1"}, {"btn-l2", "L2"}, {"btn-r2", "R2"},
        {"btn-z", "R2"}, {"btn-c", "R1"}, {"btn-start", "Start"}, {"btn-select", "Select"}, {"btn-home", "Home"},
        {"dpad", "D-pad"}, {"stick-l", "Left stick"}, {"stick-r", "Right stick"}, {"btn-l3", "L3"},
        {"btn-r3", "R3"}, {"touch", "Touch"}};
    auto it = keys.find(a.id);
    return it != keys.end() ? it->second : a.name;
}

// The scenes the callouts are checked in (review 2026-12-16: one easy scene hid problems the owner's
// real ones show): the Cube's keys with one hotkey; with an in-game label on every chip; not mapped
// (every chip "Name: —", dim, the badge and hint of the owner's Azahar map); keys with eight hotkeys
// (the Azahar and Dolphin profiles' lists, two pages on the Cube).
enum class Variant { kKeys, kLabels, kNotMapped, kHotkeys };
const char* variantName(Variant v) {
    switch (v) {
        case Variant::kKeys: return "";
        case Variant::kLabels: return " labelled";
        case Variant::kNotMapped: return " not mapped";
        default: return " 8 hotkeys";
    }
}

// A chip for each of the drawing's controls (the D-pad's arrows folded into the D-pad).
Scene calloutScene(const Drawing& dr, Variant v) {
    Scene s;
    s.title = dr.id;
    s.subtitle = "Emulator \xC2\xB7 RG Cube";
    s.badge = v == Variant::kNotMapped ? "Not mapped" : "Default mapping";
    if (v == Variant::kNotMapped) s.hint = "Map the controls in the emulator's own settings";
    s.drawing = dr.id;
    for (const auto& a : dr.anchors) {
        if (a.kind == "dpad-dir" && dr.find("dpad")) continue;
        SceneRow r;
        r.anchor = a.id;
        r.console = a.name;
        r.keys = chipKeys(a);
        if (v == Variant::kLabels) r.label = "Swap weapon";
        if (v == Variant::kNotMapped) { r.keys = "\xE2\x80\x94"; r.dim = true; }
        s.rows.push_back(r);
    }
    s.hotkeys.push_back({"Home", "Pause menu"});
    if (v == Variant::kHotkeys || v == Variant::kNotMapped)
        for (const char* h : {"Save state", "Load state", "Fast forward", "Rewind", "Screenshot", "Swap screens",
                              "Next slot"})
            s.hotkeys.push_back({"Anbernic + R1", h});
    s.footer = {"B Close", "Y Table"};
    return s;
}
Scene calloutScene(const Drawing& dr, bool labelled) { return calloutScene(dr, labelled ? Variant::kLabels : Variant::kKeys); }

struct Pt { float x, y; };

float segDist(Pt p, Pt q, Pt c) {
    const float dx = q.x - p.x, dy = q.y - p.y, n = dx * dx + dy * dy;
    const float t = n == 0 ? 0 : std::max(0.0f, std::min(1.0f, ((c.x - p.x) * dx + (c.y - p.y) * dy) / n));
    return hypotf(p.x + t * dx - c.x, p.y + t * dy - c.y);
}

bool cross(Pt p0, Pt p1, Pt q0, Pt q1) {
    auto orient = [](Pt a, Pt b, Pt c) {
        const float v = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        return fabsf(v) < 1e-3f ? 0 : v > 0 ? 1 : -1;
    };
    if (orient(p0, p1, q0) * orient(p0, p1, q1) >= 0 || orient(q0, q1, p0) * orient(q0, q1, p1) >= 0) return false;
    // A line that ends within half a pixel of the other only touches it: the chips are set on whole pixels
    // after the layout's own check, which moves a line's end by up to that much (the Switch's R and ZR,
    // whose edges meet, overlap by less than a tenth of a pixel on two monitors).
    const float end = std::min({segDist(p0, p1, q0), segDist(p0, p1, q1), segDist(q0, q1, p0), segDist(q0, q1, p1)});
    return end >= 0.5f;
}

// Leaders that may graze a control (pass its outer half, never its middle half), each looked at in a
// render, with the reason (drawing, the chip's control, the control it grazes).
struct Graze { const char* drawing; const char* from; const char* over; };
const Graze kGrazes[] = {
    // Buttons inside a diamond or a cluster: every way out passes a neighbour's edge at some size.
    {"dualshock", "btn-square", "btn-cross"},
    {"n3ds", "btn-y", "stick-r"},           // the C-Stick, small, just above Y
    {"jaguar", "btn-c", "btn-a"},
    {"jaguar", "btn-c", "btn-b"},
    {"phone", "btn-fire", "dpad-up"},
    {"wii", "btn-home", "btn-plus"},        // Home between - and + (wide "Name: —" chips on a monitor)
    // Number keypads: a key's line passes the edge of a key or a side button beside it.
    {"jaguar", "key-2", "btn-pause"},
    {"keypad", "btn-reset", "btn-2"},
    {"keypad", "key-1", "btn-3"},
    {"keypad", "key-2", "key-0"},
    {"keypad", "key-3", "btn-2"},
    {"keypad", "key-3", "btn-4"},
};
bool grazeAllowed(const std::string& d, const std::string& from, const std::string& over) {
    for (const auto& g : kGrazes)
        if (g.drawing && d == g.drawing && from == g.from && over == g.over) return true;
    return false;
}

// What makes a laid-out drawing's callouts hard to read (check_buttonmap_assets.py --callouts, the
// same rules on the real layout): leaders that cross, chips that overlap, a leader through a chip, a
// chip over a control, a leader over any other control of the drawing (its circle, a pixel of line
// included; with labels the chips are wide, so only through its middle half), a number keypad's key
// line over more than one other key, and, without labels, a chip sent off the drawing to the strip
// (strip: the chips that may leave, -1 none counted).
std::vector<std::string> calloutProblems(const Layout& L, const Drawing& dr, bool labelled, int strip = 0) {
    std::vector<std::string> out;
    const Item* d = nullptr;
    for (const auto& it : L.items) if (it.drawing) d = &it;
    if (!d) return {"no drawing"};
    if (!labelled && strip >= 0 && L.stripRows > strip) out.push_back(std::to_string(L.stripRows) + " chips leave the drawing");
    const float s = d->drawScale;
    auto centre = [&](const Anchor& a) { return Pt{d->drawBox.x + (a.x - dr.vb[0]) * s, d->drawBox.y + (a.y - dr.vb[1]) * s}; };
    const size_t n = d->chips.size();
    std::vector<const Anchor*> an(n);
    for (size_t i = 0; i < n; i++) an[i] = dr.find(d->anchors[i]);
    for (size_t i = 0; i < n; i++)
        for (size_t j = i + 1; j < n; j++) {
            const Leader& a = d->lines[i];
            const Leader& b = d->lines[j];
            if (an[i] != an[j] && cross({a.x0, a.y0}, {a.x1, a.y1}, {b.x0, b.y0}, {b.x1, b.y1}))
                out.push_back("the leaders of " + an[i]->id + " and " + an[j]->id + " cross");
            if (d->chips[i].intersects(d->chips[j])) out.push_back("the chips of " + an[i]->id + " and " + an[j]->id + " overlap");
        }
    for (size_t i = 0; i < n; i++) {
        const Leader& l = d->lines[i];
        for (size_t j = 0; j < n; j++)
            if (j != i && segHits(l, d->chips[j])) out.push_back("the leader of " + an[i]->id + " runs through the chip of " + an[j]->id);
        const Pt mine = centre(*an[i]);
        int keysUnder = 0;
        for (const Anchor& b : dr.anchors) {   // every control, with a chip or not (review 2026-12-16)
            if (&b == an[i] || b.kind == "touch") continue;
            // Two arrows of one D-pad or stick are one control.
            if (b.kind == "dpad-dir" && an[i]->kind == "dpad-dir" &&
                b.id.substr(0, b.id.find('-')) == an[i]->id.substr(0, an[i]->id.find('-')))
                continue;
            const Pt c = centre(b);
            const float r = b.r * s;
            if (hypotf(c.x - mine.x, c.y - mine.y) < r + an[i]->r * s) continue;   // part of it (a stick's directions)
            const float reach = labelled || grazeAllowed(dr.id, an[i]->id, b.id) ? r * 0.5f : r + kLeaderOverPx;
            if (segDist({l.x0, l.y0}, {l.x1, l.y1}, c) < reach) {
                // A number keypad's middle keys are reached only over one neighbour.
                if (an[i]->kind == "key" && b.kind == "key" && ++keysUnder <= 1) continue;
                out.push_back("the leader of " + an[i]->id + " runs over " + b.id);
            }
            const Rect& ch = d->chips[i];
            const float nx = std::min(std::max(c.x, (float)ch.x), (float)ch.r()), ny = std::min(std::max(c.y, (float)ch.y), (float)ch.b());
            if (hypotf(nx - c.x, ny - c.y) < r * 0.75f) out.push_back("the chip of " + an[i]->id + " covers " + b.id);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

const Size kCalloutSizes[] = {{720, 720}, {640, 480}, {960, 544}, {1024, 768}, {1280, 720}, {1920, 1080}, {2560, 1440}};

// Which chips may go to the strip: none without labels on any screen, nor on the Cube (720x720) in any
// scene but the labelled one; on a monitor, "not mapped" chips ("Touch screen: —") and the eight
// hotkeys' layout may send a few there, where the row is whole (-1: not counted).
int stripAllowed(Size sz, Variant v) {
    if (v == Variant::kKeys || (v != Variant::kLabels && sz.w == 720 && sz.h == 720)) return 0;
    return -1;
}

// The accepted exceptions (drawing, size, scene, the problem), each looked at in a render, with the
// reason above it. Size 0x0: every monitor size (never the Cube's 720x720, listed apart). None is in
// the keys-only scene: there every drawing passes every rule at every size.
struct Exception { const char* drawing; int w, h; Variant v; const char* problem; };
const Exception kCalloutExceptions[] = {
    // With in-game labels the Cube's chips are wide; these lines pass a neighbour's middle (never
    // another line or chip).
    {"n3ds", 720, 720, Variant::kLabels, "%sbtn-x runs over btn-r"},
    {"jaguar", 720, 720, Variant::kLabels, "%skey-2 runs over btn-pause"},
    {"jaguar", 2560, 1440, Variant::kLabels, "%skey-2 runs over btn-pause"},
    {"gamecube", 1024, 768, Variant::kLabels, "%sbtn-start runs over btn-l"},
    // Not mapped on the Cube (the owner's Azahar map): the top row is full of "Name: —" chips, so L
    // goes to the row under the drawing, where it reads "L —"; the Jaguar's two widest keys likewise.
    {"n3ds", 720, 720, Variant::kNotMapped, "1 chips leave the drawing"},
    {"jaguar", 720, 720, Variant::kNotMapped, "2 chips leave the drawing"},
    // The DualShock's Square sits inside the diamond: with "Square: —" its chip's row pushes the line
    // across Cross's middle on the Cube.
    {"dualshock", 720, 720, Variant::kNotMapped, "%sbtn-square runs over btn-cross"},
    // On monitors, the wide "Name: —" chips and the eight hotkeys' smaller drawing push a column's
    // chips together: the 3DS's B (and A) line passes over its neighbour.
    {"n3ds", 0, 0, Variant::kNotMapped, "%sbtn-b runs over btn-a"},
    {"n3ds", 0, 0, Variant::kNotMapped, "%sbtn-a runs over btn-r"},
    {"n3ds", 0, 0, Variant::kNotMapped, "%sbtn-x runs over btn-r"},
    {"n3ds", 0, 0, Variant::kHotkeys, "%sbtn-b runs over btn-a"},
    {"n3ds", 0, 0, Variant::kHotkeys, "%stouch runs over stick-l"},
    {"xbox", 0, 0, Variant::kNotMapped, "%sbtn-x runs over btn-a"},
    {"jaguar", 0, 0, Variant::kNotMapped, "%sbtn-c runs over btn-b"},
    // Number keypads (ColecoVision / Atari 5200 style): a key's line passes the side buttons beside the keys.
    {"keypad", 0, 0, Variant::kNotMapped, "%skey-8 runs over btn-2"},
    {"keypad", 0, 0, Variant::kNotMapped, "%skey-6 runs over btn-4"},
    {"keypad", 0, 0, Variant::kNotMapped, "%skey-3 runs over btn-2"},
    {"keypad", 0, 0, Variant::kHotkeys, "%skey-8 runs over btn-2"},
    {"keypad", 0, 0, Variant::kHotkeys, "%skey-6 runs over btn-4"},
};
bool excepted(const std::string& id, Size sz, Variant v, const std::string& problem) {
    for (const auto& e : kCalloutExceptions) {
        const bool size = e.w == 0 ? !(sz.w == 720 && sz.h == 720) : sz.w == e.w && sz.h == e.h;
        std::string p = e.problem;
        if (p.compare(0, 2, "%s") == 0) p = "the leader of " + p.substr(2);
        if (id == e.drawing && size && v == e.v && problem == p) return true;
    }
    return false;
}

}  // namespace

// Cases 28-30 and 33: every drawing's callouts at every size, in four scenes (keys; an in-game label on
// every chip; not mapped; eight hotkeys): no crossing leaders, no overlapping chips, no leader through a
// chip or over another control (kGrazes: the outer half of a listed control allowed), no chip in the
// strip where stripAllowed says so; kCalloutExceptions lists any other accepted problem. Every control
// has one chip or a row in the strip. The keyboards are left out: they label only the keys a game uses.
TEST(ButtonMapLayout, CalloutsReadable) {
    const Catalog& cat = *assets().catalog;
    int checked = 0;
    std::set<std::string> keyboards;
    for (const auto& kv : cat.drawings) {
        const Drawing& dr = kv.second;
        if (dr.dynamicLabels) { keyboards.insert(kv.first); continue; }
        EXPECT_FALSE(dr.anchors.empty()) << kv.first;
        for (const Variant v : {Variant::kKeys, Variant::kLabels, Variant::kNotMapped, Variant::kHotkeys})
            for (const Size sz : kCalloutSizes) {
                const std::string where = dr.id + " " + std::to_string(sz.w) + "x" + std::to_string(sz.h) + variantName(v);
                Layout L;
                const Scene s = calloutScene(dr, v);
                ASSERT_TRUE(layout(s, assets(), sz.w, sz.h, &L)) << where;
                std::set<std::string> shown;
                size_t chips = 0;
                for (const auto& it : L.items) {
                    shown.insert(it.anchors.begin(), it.anchors.end());
                    chips += it.chips.size();
                }
                EXPECT_EQ(chips, shown.size()) << where << ": a control with two chips";
                EXPECT_EQ(s.rows.size(), chips + (size_t)L.stripRows) << where;
                if (getenv("NANO_CALLOUTS_SCALE"))
                    for (const auto& it : L.items)
                        if (it.drawing) printf("SCALE %s: %.4f body %dx%d px %d strip %d\n", where.c_str(), it.drawScale, L.body.w, L.body.h, L.bodyPx, L.stripRows);
                for (const auto& p : calloutProblems(L, dr, v == Variant::kLabels, stripAllowed(sz, v))) {
                    if (!excepted(dr.id, sz, v, p)) ADD_FAILURE() << where << ": " << p;
                }
                checked++;
            }
    }
    EXPECT_EQ((std::set<std::string>{"keyboard", "keyboard_mouse"}), keyboards);
    EXPECT_GE(checked, 52 * 4 * 7);   // the drawings shipped now
}

// Case 34: the checks themselves (review 2026-12-16): a leader that cuts the outer half of another
// control's circle is caught (the old half-radius rule missed it), one through a control with no chip
// too, and a keypad key's line may pass over one other key but not two.
TEST(ButtonMapLayout, CalloutRulesCatchALineThroughAButton) {
    Drawing dr;
    dr.id = "probe";
    dr.vb[2] = 1000; dr.vb[3] = 1000;
    auto anchor = [](const char* id, const char* kind, float x, float y) {
        Anchor a; a.id = id; a.name = id; a.kind = kind; a.x = x; a.y = y; a.r = 40; a.side = "e"; return a;
    };
    dr.anchors = {anchor("btn-y", "button", 100, 500), anchor("btn-x", "button", 300, 470),
                  anchor("key-1", "key", 100, 800), anchor("key-2", "key", 300, 800), anchor("key-3", "key", 500, 800)};
    Layout L;
    Item it;
    it.drawing = true;
    it.drawScale = 1;
    it.drawBox = {0, 0, 1000, 1000};
    // Y's line passes 28 px from X's centre (0.71 r: outside the old half-radius rule, inside its circle).
    it.chips = {Rect{900, 215, 60, 30}};
    it.lines = {Leader{900, 230, 140, 496}};
    it.anchors = {"btn-y"};
    L.items.push_back(it);
    std::vector<std::string> p = calloutProblems(L, dr, false);
    EXPECT_NE(p.end(), std::find(p.begin(), p.end(), "the leader of btn-y runs over btn-x")) << p.size();
    // X has no chip and is still checked; with labels only the middle half counts.
    std::vector<std::string> pl = calloutProblems(L, dr, true);
    EXPECT_EQ(pl.end(), std::find(pl.begin(), pl.end(), "the leader of btn-y runs over btn-x"));
    // key-1's line straight east over key-2 (allowed), then over key-3 too (not).
    L.items[0].anchors = {"key-1"};
    L.items[0].chips = {Rect{900, 785, 60, 30}};
    L.items[0].lines = {Leader{900, 800, 140, 800}};
    p = calloutProblems(L, dr, false);
    EXPECT_EQ(p.end(), std::find(p.begin(), p.end(), "the leader of key-1 runs over key-2"));
    EXPECT_NE(p.end(), std::find(p.begin(), p.end(), "the leader of key-1 runs over key-3"));
    L.items[0].lines = {Leader{340, 800, 140, 800}};   // short: over no key
    L.items[0].chips = {Rect{340, 785, 60, 30}};
    p = calloutProblems(L, dr, false);
    for (const auto& q : p) EXPECT_EQ(std::string::npos, q.find("runs over")) << q;
    // Two lines that cross are caught; one that ends a fifth of a pixel past the other is not a crossing,
    // two pixels past it is.
    EXPECT_TRUE(cross({0, 0}, {100, 100}, {0, 100}, {100, 0}));
    EXPECT_FALSE(cross({0, 0}, {100, 0}, {50, 80}, {50, -0.2f}));
    EXPECT_TRUE(cross({0, 0}, {100, 0}, {50, 80}, {50, -2}));
}

// The Classic Controller on the Cube with a label on every chip: the line of + ran across L. L's chip and
// +'s trade places: neither line comes near another control's middle, and no chip is lost for it.
TEST(ButtonMapLayout, ClassicControllerPlusKeepsOffL) {
    const Drawing* dr = assets().catalog->drawing("wii_classic");
    ASSERT_TRUE(dr != nullptr);
    Layout L;
    ASSERT_TRUE(layout(calloutScene(*dr, true), assets(), 720, 720, &L));
    EXPECT_EQ(std::vector<std::string>(), calloutProblems(L, *dr, true)) << dump(L);
    std::set<std::string> shown;
    for (const auto& it : L.items) shown.insert(it.anchors.begin(), it.anchors.end());
    EXPECT_EQ(1u, shown.count("btn-l")) << dump(L);
    EXPECT_EQ(1u, shown.count("btn-plus")) << dump(L);
}

// Chips on whole pixels: up to a pixel from where the layout weighed their lines, which put these on another
// control. The chip moves one or two pixels, those in its way along with it (the Xbox's Y, B and White), and
// none goes to the strip for it.
TEST(ButtonMapLayout, ChipsSettleOffAControl) {
    struct Case { const char* drawing; Size sz; int strip; };
    const Case cases[] = {
        {"jaguar", {960, 544}, 7},    // 7 over 0
        {"modern", {720, 720}, 0},    // Back over the left stick
        {"wiiu", {720, 720}, 0},      // Touch screen over -
        {"xbox", {640, 480}, 0},      // A over Black
        {"xbox", {1280, 720}, 1},     // A over Black
        {"n64", {960, 544}, 0},       // Start over the D-pad
    };
    for (const Case& c : cases) {
        const Drawing* dr = assets().catalog->drawing(c.drawing);
        ASSERT_TRUE(dr != nullptr) << c.drawing;
        const std::string where = std::string(c.drawing) + " " + std::to_string(c.sz.w) + "x" + std::to_string(c.sz.h);
        Layout L;
        ASSERT_TRUE(layout(calloutScene(*dr, Variant::kNotMapped), assets(), c.sz.w, c.sz.h, &L)) << where;
        EXPECT_EQ(std::vector<std::string>(), calloutProblems(L, *dr, false, -1)) << where << "\n" << dump(L);
        EXPECT_EQ(c.strip, L.stripRows) << where;
        for (const auto& it : L.items) {
            const Rect band{L.body.x, it.y, L.body.w, it.h};
            for (const auto& chip : it.chips) EXPECT_TRUE(chip.inside(band)) << where << "\n" << dump(L);
        }
    }
}

// Case 31: the 3DS (the owner's report): nothing under the drawing, each side's chips in the order of
// their controls from top to bottom (keys only: with labels a chip may trade places to keep its line
// off a button), the not-mapped chips name their control.
TEST(ButtonMapLayout, N3dsCallouts) {
    const Drawing* dr = assets().catalog->drawing("n3ds");
    ASSERT_TRUE(dr != nullptr);
    for (const auto& a : dr->anchors) EXPECT_NE("s", a.side) << a.id;
    for (const bool labelled : {false, true})
        for (const Size sz : kCalloutSizes) {
            const std::string where = std::to_string(sz.w) + "x" + std::to_string(sz.h) + (labelled ? " labelled" : "");
            Layout L;
            ASSERT_TRUE(layout(calloutScene(*dr, labelled), assets(), sz.w, sz.h, &L));
            const Item* d = nullptr;
            for (const auto& it : L.items) if (it.drawing) d = &it;
            ASSERT_TRUE(d != nullptr) << where;
            for (const auto& c : d->chips) EXPECT_LE(c.b(), d->drawBox.b() + 1) << where << "\n" << dump(L);
            for (const char side : {'w', 'e'}) {
                if (labelled) break;
                std::vector<std::pair<int, float>> chips;   // chip y, control y
                for (size_t i = 0; i < d->chips.size(); i++) {
                    const Anchor* a = dr->find(d->anchors[i]);
                    if (a->side[0] == side) chips.push_back({d->chips[i].y, a->y});
                }
                std::sort(chips.begin(), chips.end());
                for (size_t i = 1; i < chips.size(); i++)
                    if (chips[i].second + 20 < chips[i - 1].second)   // a control well above the one before
                        EXPECT_TRUE(false) << where << " side " << side << ": chip " << i << " out of order\n" << dump(L);
            }
        }
    // Not mapped: "ZL: —", never a dash alone.
    Scene s = calloutScene(*dr, false);
    for (auto& r : s.rows) { r.keys = "\xE2\x80\x94"; r.dim = true; }
    Layout L;
    ASSERT_TRUE(layout(s, assets(), 720, 720, &L));
    int named = 0;
    for (const auto& it : L.items)
        for (const auto& t : it.texts)
            if (t.role == Role::kChip) {
                EXPECT_NE("\xE2\x80\x94", t.text);
                named += t.text == "ZL: \xE2\x80\x94";
            }
    EXPECT_EQ(1, named);
}

// Case 32: the chips keep the panel's own text size when the hotkeys' wrapping shrinks the rest
// (720x720: 24 px); a long label is shortened ("…"), never below kChipLabelMinChars.
TEST(ButtonMapLayout, ChipTextSizeAndLabelFit) {
    const Drawing* dr = assets().catalog->drawing("n3ds");
    ASSERT_TRUE(dr != nullptr);
    Scene s = calloutScene(*dr, true);
    for (auto& r : s.rows) r.label = "Throw a very long rope";
    for (int i = 0; i < 12; i++)   // long hotkeys: the body wraps and shrinks
        s.hotkeys.push_back({"Anbernic + R1 + L1 + Start", "Save the state to slot " + std::to_string(i) + " and keep going on"});
    Layout L;
    ASSERT_TRUE(layout(s, assets(), 720, 720, &L));
    EXPECT_LT(L.bodyPx, 24) << dump(L);
    int chips = 0;
    const std::string shortest = chipLabel("Throw a very long rope", kChipLabelMinChars);
    for (const auto& it : L.items)
        for (const auto& t : it.texts)
            if (t.role == Role::kChip) {
                chips++;
                EXPECT_EQ(24, t.px) << t.text;
                EXPECT_NE(std::string::npos, t.text.find("\xE2\x80\xA6")) << t.text;   // shortened
                EXPECT_GE(t.text.size(), shortest.size()) << t.text;
            }
    EXPECT_GT(chips, 0);
    EXPECT_EQ("Jump", chipLabel("Jump", 4));
    EXPECT_EQ("Thro\xE2\x80\xA6", chipLabel("Throw a very long rope", 4));
    EXPECT_EQ("Throw\xE2\x80\xA6", chipLabel("Throw a very long rope", 6));   // the space before "…" dropped
}

// Case 35 (review 2026-12-16): a label is shortened only as far as the drawing needs, the widest chips
// first. The GameCube on a 1280x720 monitor has room for "Right stick · Special move" whole; on the
// Cube only the two stick chips are shortened, and they keep at least 7 letters (a fixed 30 % share
// cut them to "Spec…"); "A · Jump" stays whole.
TEST(ButtonMapLayout, StickLabelThatFitsIsWhole) {
    const Drawing* dr = assets().catalog->drawing("gamecube");
    ASSERT_TRUE(dr != nullptr);
    Scene s = calloutScene(*dr, false);
    for (auto& r : s.rows) {
        if (r.anchor == "stick-l") r.label = "Item menu";
        else if (r.anchor == "stick-r") r.label = "Special move";
        else if (r.anchor == "btn-a") r.label = "Jump";
    }
    auto chipTexts = [&](int w, int h, Layout* L) {
        EXPECT_TRUE(layout(s, assets(), w, h, L));
        std::set<std::string> texts;
        for (const auto& it : L->items)
            for (const auto& t : it.texts)
                if (t.role == Role::kChip) texts.insert(t.text);
        return texts;
    };
    Layout L;
    std::set<std::string> texts = chipTexts(1280, 720, &L);
    EXPECT_EQ(1u, texts.count("Left stick \xC2\xB7 Item menu")) << dump(L);
    EXPECT_EQ(1u, texts.count("Right stick \xC2\xB7 Special move")) << dump(L);
    EXPECT_EQ(1u, texts.count("A \xC2\xB7 Jump")) << dump(L);
    EXPECT_EQ(0, L.stripRows) << dump(L);
    texts = chipTexts(720, 720, &L);
    EXPECT_EQ(1u, texts.count("A \xC2\xB7 Jump")) << dump(L);
    int sticks = 0;
    for (const auto& t : texts) {
        const std::string dot = " \xC2\xB7 ";
        if (t.rfind("Left stick" + dot, 0) != 0 && t.rfind("Right stick" + dot, 0) != 0) continue;
        sticks++;
        const std::string label = t.substr(t.find(dot) + dot.size());
        const bool cut = label.size() >= 3 && label.compare(label.size() - 3, 3, "\xE2\x80\xA6") == 0;
        EXPECT_GE(cut ? label.size() - 3 : label.size(), 7u) << t;
    }
    EXPECT_EQ(2, sticks) << dump(L);
    EXPECT_EQ(0, L.stripRows) << dump(L);
}

// In Nano a font beyond the Latin ones is lent by Nano's own set, which reads the storage in the background: the
// panel is drawn at once without the texts whose letters are not here, and laid out again it is as ever.
TEST(ButtonMapLayout, TextsWaitForTheFontsNanoReads) {
    ASSERT_FALSE(assets().fallbackFonts.empty()) << "no Hebrew font";
    struct Card : nanofont::FileReader {
        std::atomic<bool> held{true};
        bool read(const std::string& path, uint32_t off, void* dst, uint32_t n) override {
            while (held) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return FileReader::read(path, off, dst, n);
        }
    };
    const auto card = std::make_shared<Card>();
    nanofont::FontWorker::Setup setup;
    setup.reader = card;
    setup.open = nanofont::fontOpener(nullptr, "");
    setup.wake = [] {};
    setup.nowMs = [] { return (int64_t)1000; };
    Assets lent = assets();
    lent.fonts = std::make_shared<nanofont::FontSet>(setup);
    lent.nowMs = 1000;
    ASSERT_GE(lent.fonts->add(lent.fallbackFonts[0], nanofont::FontSet::Script::Hebrew), 0);

    Scene s = scenes().at(0).second, latin = s;
    s.subtitle = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    latin.subtitle.clear();
    const auto picture = [](const Scene& scene, const Assets& a) {
        Layout L;
        std::vector<uint8_t> rgba;
        EXPECT_TRUE(layout(scene, a, 720, 720, &L));
        EXPECT_TRUE(render(scene, a, L, 0.0f, &rgba));
        return rgba;
    };
    const auto whole = picture(s, assets());
    const auto waiting = picture(s, lent);
    EXPECT_FALSE(waiting == whole);
    card->held = false;
    for (int i = 0; i < 5000 && !lent.fonts->idle(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_TRUE(lent.fonts->take(1000).redraw);
    EXPECT_TRUE(picture(s, lent) == whole);
}

// Files that are in memory are not read again: the panel is the same with paths that lead nowhere.
TEST(ButtonMapLayout, FontsThatAreInMemory) {
    ASSERT_FALSE(assets().fallbackFonts.empty()) << "no Hebrew font";
    Assets held = assets();
    nanofont::FileReader reader;
    const auto move = [&](std::string* path, const char* to) {
        auto bytes = std::make_shared<std::vector<uint8_t>>();
        ASSERT_TRUE(nanofont::readAll(reader, *path, 32 * 1024 * 1024, bytes.get()));
        *path = to;
        held.held.emplace_back(*path, std::move(bytes));
    };
    move(&held.fontPath, "/nowhere/latin.ttf");
    move(&held.fallbackFonts[0], "/nowhere/hebrew.ttf");
    Scene s = scenes().at(0).second;
    s.subtitle = "Zelda \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    const auto picture = [&](const Assets& a) {
        Layout L;
        std::vector<uint8_t> rgba;
        EXPECT_TRUE(layout(s, a, 720, 720, &L));
        EXPECT_TRUE(render(s, a, L, 0.0f, &rgba));
        return rgba;
    };
    EXPECT_TRUE(picture(held) == picture(assets()));
}
