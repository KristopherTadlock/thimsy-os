// DS and 3DS screen profiles (NanoDsLayout.h, dslayout53): the geometry on every screen size
// GammaOS runs at, the choice file, each app's settings text, and the launch step's ownership rule.
#include "NanoDsLayout.h"

#include <errno.h>
#include <gtest/gtest.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

#include "NanoJson.h"
#include "NanoOwnedFiles.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android;
using namespace android::nanodsl;

namespace {

// Every window size of the GammaOS devices in Thimsy's catalog and the monitor modes (design 1.3),
// plus one panel of each two-screen device (RG DS 640x480, RG DS Plus 1024x768: in the list).
const Size kSizes[] = {{720, 720},   {640, 480},   {960, 720},   {1024, 768}, {1280, 960}, {1280, 720},
                       {1920, 1080}, {2560, 1440}, {3840, 2160}, {960, 544},  {960, 640},  {1620, 1080},
                       {1600, 1440}, {1334, 750},  {1240, 1080}, {1080, 1240}, {800, 480}, {480, 800}};
const Profile kResolved[] = {Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide,
                             Profile::kSideBL};

bool inside(const Rect& r, Size s) { return r.x >= 0 && r.y >= 0 && r.x + r.w <= s.w && r.y + r.h <= s.h; }
bool overlap(const Rect& a, const Rect& b) {
    return a.w > 0 && b.w > 0 && a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}
// The shape kept within 1 pixel: h as w gives it.
bool shapeKept(const Rect& r, Size native) { return std::fabs(r.h - (double)r.w * native.h / native.w) <= 1.0; }
std::string str(const Rect& r) {
    return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.w) + "x" + std::to_string(r.h);
}

std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
void spit(const std::string& p, const std::string& t) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << t;
}
int mkdirs(const std::string& p) {
    for (size_t i = 1; i <= p.size(); i++)
        if (i == p.size() || p[i] == '/') {
            const std::string part = p.substr(0, i);
            if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return errno;
        }
    return 0;
}
Io testIo(int* writes = nullptr) {
    Io io;
    io.read = [](const std::string& p, std::string* out) {
        struct stat st;
        if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
        *out = slurp(p);
        return true;
    };
    io.write = [writes](const std::string& p, const std::string& t) {
        struct stat st;
        if (stat(p.c_str(), &st) != 0) return ENOENT;
        if (writes) (*writes)++;
        spit(p, t);
        return 0;
    };
    io.create = [writes](const std::string& p, const std::string& t) {
        if (writes) (*writes)++;
        spit(p, t);
        struct stat st;
        return stat(p.c_str(), &st) == 0 ? 0 : EIO;
    };
    io.isDir = [](const std::string& p) {
        struct stat st;
        return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    };
    io.mkdirs = mkdirs;
    return io;
}

}  // namespace

// ---------------------------------------------------------------- geometry

// Every profile, swap and console on every size: inside the window, no overlap, the shape kept, the
// little screen between a third and the same size, centred.
TEST(DsLayoutGeometry, EverySizeEveryProfile) {
    for (Console c : {Console::kDs, Console::k3ds})
        for (Size s : kSizes)
            for (Profile p : kResolved)
                for (bool swap : {false, true}) {
                    SCOPED_TRACE(std::to_string(s.w) + "x" + std::to_string(s.h) + " " + profileId(p) + (swap ? " swap" : "")
                                 + (c == Console::kDs ? " DS" : " 3DS"));
                    const Geometry g = layout(c, p, swap, s.w, s.h);
                    EXPECT_EQ(g.profile, p);
                    const Rect t = pixels(g.top, s.w, s.h), b = pixels(g.bottom, s.w, s.h);
                    if (p == Profile::kSingle) {
                        EXPECT_EQ(g.showTop, !swap);
                        EXPECT_EQ(g.showBottom, swap);
                    } else {
                        EXPECT_TRUE(g.showTop && g.showBottom);
                        EXPECT_FALSE(overlap(t, b));
                    }
                    if (g.showTop) {
                        EXPECT_TRUE(inside(t, s));
                        EXPECT_TRUE(shapeKept(t, screenSize(c, true)));
                        EXPECT_GT(t.w, 0);
                    }
                    if (g.showBottom) {
                        EXPECT_TRUE(inside(b, s));
                        EXPECT_TRUE(shapeKept(b, screenSize(c, false)));
                        EXPECT_GT(b.w, 0);
                    }
                    EXPECT_GE(g.k, kMinK - 1e-9);
                    EXPECT_LE(g.k, 1.0 + 1e-9);
                    if (p == Profile::kStacked || p == Profile::kSide) { EXPECT_NEAR(g.k, 1.0, 1e-9); }
                    // Centred: the space left over is the same on both sides (to a pixel).
                    double x0 = 1e9, y0 = 1e9, x1 = -1, y1 = -1;
                    for (const RectF* r : {&g.top, &g.bottom}) {
                        if (r->w <= 0) continue;
                        x0 = std::min(x0, r->x); y0 = std::min(y0, r->y);
                        x1 = std::max(x1, r->x + r->w); y1 = std::max(y1, r->y + r->h);
                    }
                    EXPECT_NEAR(x0, s.w - x1, 1.0);
                    EXPECT_NEAR(y0, s.h - y1, 1.0);
                    // One side of the window is always used in full.
                    EXPECT_TRUE(std::fabs(x1 - x0 - s.w) < 1.0 || std::fabs(y1 - y0 - s.h) < 1.0);
                }
}

// Big + little fills the window exactly where the little screen is not held at its smallest: the
// square stacked, 16:9 side by side (DS), and the 3DS on the square.
TEST(DsLayoutGeometry, BigLittleFillsExactly) {
    struct Case { Console c; Size s; Profile p; bool swap; };
    const Case cases[] = {{Console::kDs, {720, 720}, Profile::kStackedBL, false},
                          {Console::kDs, {720, 720}, Profile::kStackedBL, true},
                          {Console::kDs, {1280, 720}, Profile::kSideBL, false},
                          {Console::kDs, {1920, 1080}, Profile::kSideBL, false},
                          {Console::kDs, {2560, 1440}, Profile::kSideBL, true},
                          {Console::kDs, {3840, 2160}, Profile::kSideBL, false},
                          {Console::k3ds, {720, 720}, Profile::kStackedBL, false},
                          {Console::k3ds, {720, 720}, Profile::kStackedBL, true},
                          {Console::k3ds, {1600, 1440}, Profile::kStackedBL, false}};
    for (const Case& k : cases) {
        SCOPED_TRACE(std::to_string(k.s.w) + "x" + std::to_string(k.s.h));
        const Geometry g = layout(k.c, k.p, k.swap, k.s.w, k.s.h);
        const RectF& a = k.swap ? g.bottom : g.top;
        const RectF& l = k.swap ? g.top : g.bottom;
        if (k.p == Profile::kStackedBL) {
            EXPECT_NEAR(a.w, k.s.w, 0.01);
            EXPECT_NEAR(a.h + l.h, k.s.h, 0.01);
        } else {
            EXPECT_NEAR(a.w + l.w, k.s.w, 0.01);
            EXPECT_NEAR(a.h, k.s.h, 0.01);
        }
    }
}

TEST(DsLayoutGeometry, GoldenValues) {
    Geometry g = layout(Console::kDs, Profile::kStackedBL, false, 720, 720);
    EXPECT_EQ(pixels(g.top, 720, 720), (Rect{0, 0, 720, 540}));
    EXPECT_EQ(pixels(g.bottom, 720, 720), (Rect{240, 540, 240, 180}));
    EXPECT_NEAR(g.k, 1.0 / 3, 1e-9);
    g = layout(Console::kDs, Profile::kSideBL, false, 1920, 1080);
    EXPECT_EQ(pixels(g.top, 1920, 1080), (Rect{0, 0, 1440, 1080}));
    EXPECT_EQ(pixels(g.bottom, 1920, 1080), (Rect{1440, 360, 480, 360}));   // centred (Q3)
    g = layout(Console::kDs, Profile::kSingle, false, 640, 480);
    EXPECT_EQ(pixels(g.top, 640, 480), (Rect{0, 0, 640, 480}));
    EXPECT_EQ(pixels(g.bottom, 640, 480), (Rect{0, 0, 0, 0}));
    g = layout(Console::kDs, Profile::kSide, false, 1920, 1080);
    EXPECT_EQ(pixels(g.top, 1920, 1080), (Rect{0, 180, 960, 720}));
    EXPECT_EQ(pixels(g.bottom, 1920, 1080), (Rect{960, 180, 960, 720}));
    g = layout(Console::kDs, Profile::kStacked, false, 720, 720);
    EXPECT_EQ(pixels(g.top, 720, 720), (Rect{120, 0, 480, 360}));
    EXPECT_EQ(pixels(g.bottom, 720, 720), (Rect{120, 360, 480, 360}));
    g = layout(Console::kDs, Profile::kSideBL, false, 640, 480);   // 4:3: 3/4 + 1/4
    EXPECT_EQ(pixels(g.top, 640, 480).w, 480);
    EXPECT_EQ(pixels(g.bottom, 640, 480).w, 160);
    g = layout(Console::kDs, Profile::kStackedBL, false, 1080, 1240);   // a portrait RP Classic
    EXPECT_EQ(pixels(g.top, 1080, 1240), (Rect{0, 0, 1080, 810}));
    EXPECT_NEAR(g.k, 0.53, 0.01);
    // 3DS
    g = layout(Console::k3ds, Profile::kStackedBL, false, 720, 720);
    EXPECT_EQ(pixels(g.top, 720, 720), (Rect{0, 0, 720, 432}));
    EXPECT_EQ(pixels(g.bottom, 720, 720), (Rect{168, 432, 384, 288}));
    EXPECT_NEAR(1 / g.k, 1.5, 1e-9);
    g = layout(Console::k3ds, Profile::kStackedBL, true, 720, 720);
    EXPECT_EQ(pixels(g.bottom, 720, 720), (Rect{0, 0, 720, 540}));
    EXPECT_EQ(pixels(g.top, 720, 720), (Rect{210, 540, 300, 180}));
    g = layout(Console::k3ds, Profile::kSideBL, false, 1920, 1080);
    EXPECT_EQ(pixels(g.top, 1920, 1080).w, 1516);
    EXPECT_EQ(pixels(g.top, 1920, 1080).h, 909);
    EXPECT_EQ(pixels(g.bottom, 1920, 1080).w, 404);
    EXPECT_NEAR(1 / g.k, 3, 1e-9);
    g = layout(Console::k3ds, Profile::kStackedBL, false, 1600, 1440);
    EXPECT_EQ(pixels(g.top, 1600, 1440), (Rect{0, 0, 1600, 960}));
    EXPECT_EQ(pixels(g.bottom, 1600, 1440), (Rect{480, 960, 640, 480}));
}

// CU-DS-SIDE-DEFAULT (owner 2026-12-28): side by side from 5:4 on, stacked on anything narrower, for the DS
// and the 3DS alike, swapped or not.
TEST(DsLayoutGeometry, AutoPicksByShape) {
    struct Case { int w, h; Profile want; };
    const Case cases[] = {// 4:3 (RG ARC-D and others), 3:2, 5:3, 16:10, 16:9, ultrawide
                          {640, 480, Profile::kSideBL},      {960, 720, Profile::kSideBL},
                          {1024, 768, Profile::kSideBL},     {1280, 960, Profile::kSideBL},
                          {960, 640, Profile::kSideBL},      {1620, 1080, Profile::kSideBL},
                          {800, 480, Profile::kSideBL},      {1920, 1200, Profile::kSideBL},
                          {960, 544, Profile::kSideBL},      {1334, 750, Profile::kSideBL},
                          {1280, 720, Profile::kSideBL},     {1920, 1080, Profile::kSideBL},
                          {2560, 1440, Profile::kSideBL},    {3840, 2160, Profile::kSideBL},
                          {2560, 1080, Profile::kSideBL},
                          // 5:4 itself, and one pixel narrower
                          {1280, 1024, Profile::kSideBL},    {1279, 1024, Profile::kStackedBL},
                          // the Cube, 10:9, 8:7, portrait
                          {720, 720, Profile::kStackedBL},   {1600, 1440, Profile::kStackedBL},
                          {1240, 1080, Profile::kStackedBL}, {1080, 1240, Profile::kStackedBL},
                          {480, 640, Profile::kStackedBL},   {480, 800, Profile::kStackedBL},
                          {0, 0, Profile::kStackedBL}};
    for (const Case& k : cases) {
        SCOPED_TRACE(std::to_string(k.w) + "x" + std::to_string(k.h));
        EXPECT_EQ(autoProfile(k.w, k.h), k.want);
        for (Console c : {Console::kDs, Console::k3ds})
            for (bool swap : {false, true}) EXPECT_EQ(layout(c, Profile::kAuto, swap, k.w, k.h).profile, k.want);
    }
    // Every size of Thimsy's devices and monitors has its place in the table above.
    for (Size s : kSizes) {
        bool listed = false;
        for (const Case& k : cases) listed = listed || (k.w == s.w && k.h == s.h);
        EXPECT_TRUE(listed) << s.w << "x" << s.h;
    }
    // Emulator's own lays out as Single (nothing is written for it).
    EXPECT_EQ(layout(Console::kDs, Profile::kOwn, false, 720, 720).profile, Profile::kSingle);
}

// The rule before it, the bigger first screen: only to know the files Nano wrote with it.
TEST(DsLayoutGeometry, AutoAsItWasBefore) {
    EXPECT_EQ(autoProfileBefore(Console::kDs, false, 720, 720), Profile::kStackedBL);
    EXPECT_EQ(autoProfileBefore(Console::kDs, false, 640, 480), Profile::kStackedBL);
    EXPECT_EQ(autoProfileBefore(Console::kDs, true, 1280, 960), Profile::kStackedBL);
    EXPECT_EQ(autoProfileBefore(Console::kDs, false, 960, 640), Profile::kSideBL);
    EXPECT_EQ(autoProfileBefore(Console::kDs, false, 1920, 1080), Profile::kSideBL);
    // The 3DS turned at 1.58:1: 3:2 was stacked too.
    EXPECT_EQ(autoProfileBefore(Console::k3ds, false, 960, 640), Profile::kStackedBL);
    EXPECT_EQ(autoProfileBefore(Console::k3ds, false, 1620, 1080), Profile::kStackedBL);
    EXPECT_EQ(autoProfileBefore(Console::k3ds, false, 1920, 1200), Profile::kSideBL);
}

TEST(DsLayoutGeometry, SwapPutsTheBottomScreenFirst) {
    const Geometry g = layout(Console::kDs, Profile::kSideBL, true, 1920, 1080);
    EXPECT_EQ(pixels(g.bottom, 1920, 1080), (Rect{0, 0, 1440, 1080}));
    EXPECT_EQ(pixels(g.top, 1920, 1080), (Rect{1440, 360, 480, 360}));
    const Geometry s = layout(Console::kDs, Profile::kStacked, true, 720, 720);
    EXPECT_LT(s.bottom.y, s.top.y);
}

TEST(DsLayoutGeometry, ThreeDsSameSizeSideBySideIsSmallOnNarrowScreens) {
    // Offered, below 1x on 640x480 (0.89) and 1.0 on the square's width; Auto never picks it.
    EXPECT_NEAR(layout(Console::k3ds, Profile::kSide, false, 640, 480).scale, 640.0 / 720, 1e-9);
    EXPECT_NEAR(layout(Console::k3ds, Profile::kSide, false, 720, 720).scale, 1.0, 1e-9);
}

// ---------------------------------------------------------------- choices

TEST(DsLayoutChoices, GameThenSystemThenAuto) {
    Choices c;
    Resolved r = resolve(c, Console::kDs, "/sdcard/ROMs/nds/a.nds");
    EXPECT_EQ(r.profile, Profile::kAuto);
    EXPECT_FALSE(r.swap);
    cycleSystem(&c, Console::kDs, Item::kLayout);   // Auto -> Single
    cycleSystem(&c, Console::kDs, Item::kSwap);
    r = resolve(c, Console::kDs, "/sdcard/ROMs/nds/a.nds");
    EXPECT_EQ(r.profile, Profile::kSingle);
    EXPECT_TRUE(r.swap);
    EXPECT_FALSE(r.fromGame);
    cycleGame(&c, Console::kDs, "/sdcard/ROMs/nds/a.nds", Item::kLayout);   // System Default -> Auto
    cycleGame(&c, Console::kDs, "/sdcard/ROMs/nds/a.nds", Item::kLayout);   // -> Single
    cycleGame(&c, Console::kDs, "/sdcard/ROMs/nds/a.nds", Item::kLayout);   // -> Stacked
    r = resolve(c, Console::kDs, "/sdcard/ROMs/nds/a.nds");
    EXPECT_EQ(r.profile, Profile::kStacked);
    EXPECT_TRUE(r.swap);   // the system's swap still
    EXPECT_TRUE(r.fromGame);
    EXPECT_EQ(resolve(c, Console::k3ds, "/sdcard/ROMs/3ds/b.3ds").profile, Profile::kAuto);
    EXPECT_EQ(gameValue(c, Console::kDs, "/sdcard/ROMs/nds/a.nds", Item::kLayout), "Stacked");
    EXPECT_EQ(gameValue(c, Console::kDs, "/sdcard/ROMs/nds/a.nds", Item::kSwap), "System Default");
    EXPECT_EQ(systemValue(c, Console::kDs, Item::kLayout), "Single Screen");
    EXPECT_EQ(systemValue(c, Console::kDs, Item::kSwap), "On");
}

TEST(DsLayoutChoices, TheCycles) {
    Profile p = Profile::kAuto;
    std::vector<Profile> seen;
    for (int i = 0; i < 7; i++) { seen.push_back(p); p = nextProfile(p); }
    EXPECT_EQ(p, Profile::kAuto);
    EXPECT_EQ(seen.back(), Profile::kOwn);
    Choices c;
    const std::string k = "/sdcard/x.nds";
    cycleGame(&c, Console::kDs, k, Item::kSwap);
    EXPECT_EQ(gameValue(c, Console::kDs, k, Item::kSwap), "Off");
    cycleGame(&c, Console::kDs, k, Item::kSwap);
    EXPECT_EQ(gameValue(c, Console::kDs, k, Item::kSwap), "On");
    cycleGame(&c, Console::kDs, k, Item::kSwap);
    EXPECT_EQ(gameValue(c, Console::kDs, k, Item::kSwap), "System Default");
    EXPECT_FALSE(c.games[k].hasProfile || c.games[k].hasSwap);   // nothing of its own left but the pick
    for (int i = 0; i < 7; i++) cycleGame(&c, Console::kDs, k, Item::kLayout);
    EXPECT_EQ(gameValue(c, Console::kDs, k, Item::kLayout), "Emulator's Own");
    cycleGame(&c, Console::kDs, k, Item::kLayout);
    EXPECT_EQ(gameValue(c, Console::kDs, k, Item::kLayout), "System Default");
}

TEST(DsLayoutChoices, APickCountsAndClearsKept) {
    Choices c;
    c.kept = {kMelonPkg, kSeedlessPkg, kAzaharPkg};
    cycleSystem(&c, Console::kDs, Item::kLayout);
    EXPECT_EQ(c.counter, 1);
    EXPECT_EQ(c.systems["nds"].picked, 1);
    EXPECT_EQ(c.kept.count(kMelonPkg), 0u);
    EXPECT_EQ(c.kept.count(kSeedlessPkg), 0u);
    EXPECT_EQ(c.kept.count(kAzaharPkg), 1u);   // the other console's app
    cycleGame(&c, Console::kDs, "/sdcard/a.nds", Item::kSwap);
    EXPECT_EQ(resolve(c, Console::kDs, "/sdcard/a.nds").picked, 2);
    EXPECT_EQ(resolve(c, Console::kDs, "/sdcard/b.nds").picked, 1);
}

TEST(DsLayoutChoices, FileRoundTrip) {
    Choices c;
    cycleSystem(&c, Console::k3ds, Item::kLayout);
    cycleGame(&c, Console::kDs, "/sdcard/a.nds", Item::kLayout);
    c.kept.insert(kAzaharPkg);
    Choices back;
    ASSERT_TRUE(parseChoices(choicesText(c), &back));
    EXPECT_EQ(choicesText(back), choicesText(c));
    EXPECT_EQ(back.counter, 2);
    EXPECT_EQ(back.systems["3ds"].profile, Profile::kSingle);
    EXPECT_TRUE(back.kept.count(kAzaharPkg));
    nanotest::TempDir d("dslchoice");
    ASSERT_TRUE(saveChoices(d / "c.json", c));
    EXPECT_EQ(choicesText(loadChoices(d / "c.json")), choicesText(c));
    EXPECT_EQ(loadChoices(d / "missing.json").counter, 0);
    EXPECT_FALSE(parseChoices("[1]", &back));
}

TEST(DsLayoutChoices, RomKeyLikeGameOptions) {
    EXPECT_EQ(romKey("/data/media/0/ROMs/nds/a.nds"), "/sdcard/ROMs/nds/a.nds");
    EXPECT_EQ(romKey("/storage/emulated/0/ROMs/nds/a.nds"), "/sdcard/ROMs/nds/a.nds");
    EXPECT_EQ(romKey("/mnt/media_rw/1234-ABCD/ROMs/a.nds"), "/storage/1234-ABCD/ROMs/a.nds");
    EXPECT_EQ(romKey("/sdcard/a.nds"), "/sdcard/a.nds");
    bool known = false;
    EXPECT_EQ(consoleOf(kAzaharPkg, &known), Console::k3ds);
    EXPECT_TRUE(known);
    consoleOf("org.ppsspp.ppsspp", &known);
    EXPECT_FALSE(known);
}

// ---------------------------------------------------------------- WatermelonDS

namespace {
Screens cube() {
    Screens s;
    s.mode = Mode::kHandheld;
    s.main = {720, 720};
    s.panel = {720, 720};
    return s;
}
}  // namespace

TEST(DsLayoutMelon, TheSizesItCovers) {
    const MelonSizes m = melonSizes(cube());
    ASSERT_EQ(m.single.size(), 5u);
    EXPECT_EQ(m.single[0], (Size{720, 720}));
    for (Size mon : monitorSizes()) EXPECT_NE(std::find(m.single.begin(), m.single.end(), mon), m.single.end());
    EXPECT_EQ(m.panel, (Size{720, 720}));
    ASSERT_EQ(m.dual.size(), 4u);
    for (const auto& pr : m.dual) EXPECT_EQ(pr.second, (Size{720, 720}));
    Screens d = cube();
    d.mode = Mode::kDocked;
    d.main = {1600, 900};   // a size not in the list: added
    EXPECT_EQ(melonSizes(d).single.size(), 6u);
    EXPECT_EQ(melonSizes(d).dual.size(), 5u);
}

// Dual Screen with Main Screen = Built-in Screen: the panel is display 0. Pairs (panel, monitor) for
// every monitor size and the usual (monitor, panel) ones; no pair of a monitor with itself.
TEST(DsLayoutMelon, TheSizesWithThePanelAsTheMainScreen) {
    Screens s = cube();
    s.mode = Mode::kDual;
    s.panelMain = true;
    s.main = {720, 720};
    s.second = {1920, 1080};
    const MelonSizes m = melonSizes(s);
    EXPECT_EQ(m.single.size(), 5u);
    ASSERT_EQ(m.dual.size(), 8u);
    int panelMain = 0;
    for (const auto& pr : m.dual) {
        EXPECT_FALSE(pr.first == pr.second);
        EXPECT_TRUE(pr.first == (Size{720, 720}) || pr.second == (Size{720, 720}));
        if (pr.first == (Size{720, 720})) panelMain++;
    }
    EXPECT_EQ(panelMain, 4);
    // A monitor at a size of its own, either way round.
    s.second = {1600, 900};
    EXPECT_EQ(melonSizes(s).dual.size(), 10u);
    EXPECT_EQ(melonSizes(s).single.size(), 6u);
}

// A device with two built-in screens (AYN Thor class): its own pair, one console screen per screen.
TEST(DsLayoutMelon, TwoBuiltInScreens) {
    Screens s;
    s.mode = Mode::kDual;
    s.secondBuiltIn = true;
    s.main = {1920, 1080};
    s.panel = {1920, 1080};
    s.second = {1240, 1080};
    const MelonSizes m = melonSizes(s);
    EXPECT_NE(std::find(m.dual.begin(), m.dual.end(), std::make_pair(Size{1920, 1080}, Size{1240, 1080})), m.dual.end());
    const njson::Value e = melonLayout(Console::kDs, Profile::kAuto, false, m);
    bool found = false;
    for (const auto& v : e.find("layoutVariants")->arr) {
        const njson::Value* sd = v.find("variant")->find("displays")->find("secondaryScreenDisplay");
        if (sd->isNull() || sd->getInt("width") != 1240) continue;
        found = true;
        const auto& mc = v.find("layout")->find("mainScreenLayoutDto")->find("components")->arr;
        const auto& sc = v.find("layout")->find("secondaryScreenLayoutDto")->find("components")->arr;
        ASSERT_EQ(mc.size(), 1u);
        ASSERT_EQ(sc.size(), 1u);
        EXPECT_EQ(mc[0].getString("component"), "TOP_SCREEN");
        EXPECT_EQ(sc[0].getString("component"), "BOTTOM_SCREEN");
        EXPECT_EQ(sc[0].find("rect")->getInt("width"), 1240);   // 1240x930 on the 1240x1080 panel
    }
    EXPECT_TRUE(found);
}

TEST(DsLayoutMelon, EveryLayoutRoundTripsUnderTheAppsRules) {
    const MelonSizes m = melonSizes(cube());
    std::set<std::string> ids;
    for (Profile p : {Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide, Profile::kSideBL,
                      Profile::kAuto})
        for (bool swap : {false, true}) {
            const njson::Value e = melonLayout(Console::kDs, p, swap, m);
            std::string why;
            EXPECT_TRUE(melonEntryValid(e, &why)) << why;
            njson::Value back;
            ASSERT_TRUE(njson::parse(njson::serialize(e, false), &back));
            EXPECT_TRUE(melonEntryValid(back, &why)) << why;
            EXPECT_EQ(e.getString("id"), melonLayoutId(p, swap));
            EXPECT_TRUE(isMelonThimsyId(e.getString("id")));
            ids.insert(e.getString("id"));
            EXPECT_EQ(e.getString("name"), std::string("Thimsy ") + profileLabel(p) + (swap ? " (Swapped)" : ""));
            const njson::Value& vs = *e.find("layoutVariants");
            // The panel's size both as built-in and external; every Dual pair with each display either way.
            EXPECT_EQ(vs.arr.size(), m.single.size() + 1 + 4 * m.dual.size());
            for (const auto& v : vs.arr) {
                const njson::Value& key = *v.find("variant");
                const njson::Value& lay = *v.find("layout");
                const bool dual = !key.find("displays")->find("secondaryScreenDisplay")->isNull();
                const auto& mainC = lay.find("mainScreenLayoutDto")->find("components")->arr;
                if (dual) {
                    // Exactly one screen per display: top on the monitor, bottom on the panel (Swapped:
                    // the other way round).
                    const auto& secC = lay.find("secondaryScreenLayoutDto")->find("components")->arr;
                    ASSERT_EQ(mainC.size(), 1u);
                    ASSERT_EQ(secC.size(), 1u);
                    EXPECT_EQ(mainC[0].getString("component"), swap ? "BOTTOM_SCREEN" : "TOP_SCREEN");
                    EXPECT_EQ(secC[0].getString("component"), swap ? "TOP_SCREEN" : "BOTTOM_SCREEN");
                } else {
                    EXPECT_EQ(mainC.size(), p == Profile::kSingle ? 1u : 2u);
                    EXPECT_TRUE(lay.find("secondaryScreenLayoutDto")->find("components")->isNull());
                    const int w = key.find("uiSize")->getInt("x"), h = key.find("uiSize")->getInt("y");
                    for (const auto& c : mainC) {
                        const njson::Value& r = *c.find("rect");
                        EXPECT_LE(r.getInt("x") + r.getInt("width"), w);
                        EXPECT_LE(r.getInt("y") + r.getInt("height"), h);
                    }
                    if (w != 720) { EXPECT_EQ(key.find("displays")->find("mainScreenDisplay")->getString("type"), "EXTERNAL"); }
                }
            }
        }
    EXPECT_EQ(ids.size(), 12u);
    EXPECT_FALSE(isMelonThimsyId(kMelonDefaultId));
}

TEST(DsLayoutMelon, TheCubeVariantIsTheGeometry) {
    const njson::Value e = melonLayout(Console::kDs, Profile::kStackedBL, true, melonSizes(cube()));
    const njson::Value& v = e.find("layoutVariants")->arr[0];
    EXPECT_EQ(v.find("variant")->find("uiSize")->getInt("x"), 720);
    EXPECT_EQ(v.find("variant")->getString("orientation"), "LANDSCAPE");
    const auto& c = v.find("layout")->find("mainScreenLayoutDto")->find("components")->arr;
    // Swapped: the bottom screen in the big rect.
    EXPECT_EQ(c[0].getString("component"), "TOP_SCREEN");
    EXPECT_EQ(c[0].find("rect")->getInt("width"), 240);
    EXPECT_EQ(c[1].getString("component"), "BOTTOM_SCREEN");
    EXPECT_EQ(c[1].find("rect")->getInt("width"), 720);
}

namespace {
// The screen components of the first variant of `e` for a one-display size.
std::vector<std::pair<std::string, int>> screensAt(const njson::Value& e, Size ui) {
    std::vector<std::pair<std::string, int>> out;
    for (const auto& v : e.find("layoutVariants")->arr) {
        const njson::Value& k = *v.find("variant");
        if (!k.find("displays")->find("secondaryScreenDisplay")->isNull()) continue;
        if (k.find("uiSize")->getInt("x") != ui.w || k.find("uiSize")->getInt("y") != ui.h) continue;
        for (const auto& c : v.find("layout")->find("mainScreenLayoutDto")->find("components")->arr)
            out.push_back({c.getString("component"), c.find("rect")->getInt("width")});
        break;
    }
    return out;
}
}  // namespace

// Auto's own layout: each size holds the arrangement Auto picks there, so docking during a game started
// on the Cube goes side by side, and undocking goes back to stacked.
TEST(DsLayoutMelon, TheAutoLayoutFollowsTheSize) {
    const njson::Value e = melonLayout(Console::kDs, Profile::kAuto, false, melonSizes(cube()));
    EXPECT_EQ(e.getString("id"), melonLayoutId(Profile::kAuto, false));
    EXPECT_EQ(e.getString("name"), "Thimsy Auto");
    using V = std::vector<std::pair<std::string, int>>;
    EXPECT_EQ(screensAt(e, {720, 720}), (V{{"TOP_SCREEN", 720}, {"BOTTOM_SCREEN", 240}}));     // stacked: 720x540 + 240x180
    EXPECT_EQ(screensAt(e, {1920, 1080}), (V{{"TOP_SCREEN", 1440}, {"BOTTOM_SCREEN", 480}}));  // side by side
    const njson::Value& v1080 = [&]() -> const njson::Value& {
        for (const auto& v : e.find("layoutVariants")->arr)
            if (v.find("variant")->find("uiSize")->getInt("x") == 1920
                && v.find("variant")->find("displays")->find("secondaryScreenDisplay")->isNull())
                return v;
        return e;
    }();
    const auto& c = v1080.find("layout")->find("mainScreenLayoutDto")->find("components")->arr;
    ASSERT_EQ(c.size(), 2u);
    EXPECT_EQ(c[1].find("rect")->getInt("x"), 1440);   // the little screen to the right
    EXPECT_EQ(c[1].find("rect")->getInt("y"), 360);
    // A 4:3 panel: side by side too (CU-DS-SIDE-DEFAULT).
    Screens arc;
    arc.main = arc.panel = {640, 480};
    EXPECT_EQ(screensAt(melonLayout(Console::kDs, Profile::kAuto, false, melonSizes(arc)), {640, 480}),
              (V{{"TOP_SCREEN", 480}, {"BOTTOM_SCREEN", 160}}));
    // Swapped: the touch screen big.
    const njson::Value s = melonLayout(Console::kDs, Profile::kAuto, true, melonSizes(cube()));
    EXPECT_EQ(screensAt(s, {1920, 1080}), (V{{"TOP_SCREEN", 480}, {"BOTTOM_SCREEN", 1440}}));
    // An explicit profile stays itself at every size.
    const njson::Value st = melonLayout(Console::kDs, Profile::kStackedBL, false, melonSizes(cube()));
    EXPECT_EQ(screensAt(st, {1920, 1080}), (V{{"TOP_SCREEN", 1080}, {"BOTTOM_SCREEN", 360}}));
}

namespace {
// WatermelonDS 0.8.0.rc3's lookup (UILayoutProvider: the exact key, then findSimilarLayoutVariant's
// "same secondary display, its id ignored", then "no secondary display", then "same orientation and
// uiSize"). Returns the variant index and how it was found.
njson::Value keyNoSecondId(const njson::Value& k) {
    njson::Value c = k;
    njson::Value* d = nullptr;
    for (auto& kv : c.obj)
        if (kv.first == "displays") d = &kv.second;
    if (d)
        for (auto& kv : d->obj)
            if (kv.first == "secondaryScreenDisplay" && kv.second.isObject()) kv.second.set("id") = njson::Value::makeNumber(-1);
    return c;
}
int appLookup(const njson::Value& layout, const njson::Value& want, std::string* how) {
    const auto& vs = layout.find("layoutVariants")->arr;
    for (size_t i = 0; i < vs.size(); i++)
        if (entryHash(*vs[i].find("variant")) == entryHash(want)) { *how = "exact"; return (int)i; }
    const bool dual = !want.find("displays")->find("secondaryScreenDisplay")->isNull();
    if (dual) {
        for (size_t i = 0; i < vs.size(); i++)
            if (entryHash(keyNoSecondId(*vs[i].find("variant"))) == entryHash(keyNoSecondId(want))) { *how = "equivalent"; return (int)i; }
        njson::Value noSecond = want;
        for (auto& kv : noSecond.obj)
            if (kv.first == "displays") kv.second.set("secondaryScreenDisplay") = njson::Value();
        for (size_t i = 0; i < vs.size(); i++)
            if (entryHash(*vs[i].find("variant")) == entryHash(noSecond)) { *how = "no secondary"; return (int)i; }
    }
    for (size_t i = 0; i < vs.size(); i++) {
        const njson::Value& k = *vs[i].find("variant");
        if (k.getString("orientation") == want.getString("orientation")
            && k.find("uiSize")->getInt("x") == want.find("uiSize")->getInt("x")
            && k.find("uiSize")->getInt("y") == want.find("uiSize")->getInt("y")) { *how = "orientation and size"; return (int)i; }
    }
    *how = "none";
    return -1;
}
njson::Value appKey(Size ui, const char* mainType, const Size* second, const char* secType, int secId) {
    njson::Value k = njson::Value::makeObject();
    njson::Value& u = k.set("uiSize");
    u = njson::Value::makeObject();
    u.set("x") = njson::Value::makeNumber(ui.w);
    u.set("y") = njson::Value::makeNumber(ui.h);
    njson::Value& in = k.set("insets");
    in = njson::Value::makeObject();
    for (const char* n : {"left", "top", "right", "bottom"}) in.set(n) = njson::Value::makeNumber(0);
    k.set("orientation") = njson::Value::makeString("LANDSCAPE");
    k.set("folds") = njson::Value::makeArray();
    njson::Value& d = k.set("displays");
    d = njson::Value::makeObject();
    auto disp = [](int id, const char* t, Size z) {
        njson::Value v = njson::Value::makeObject();
        v.set("id") = njson::Value::makeNumber(id);
        v.set("type") = njson::Value::makeString(t);
        v.set("width") = njson::Value::makeNumber(z.w);
        v.set("height") = njson::Value::makeNumber(z.h);
        return v;
    };
    d.set("mainScreenDisplay") = disp(0, mainType, ui);
    d.set("secondaryScreenDisplay") = second ? disp(secId, secType, *second) : njson::Value();
    return k;
}
}  // namespace

// Whatever the app calls the displays (its type comes from the name: exactly "Built-in Screen" is
// BUILT_IN), a Dual Screen launch finds a variant with one console screen per display, never the
// single-display fallback; and the panel alone finds its exact variant either way.
TEST(DsLayoutMelon, DualVariantsMatchWhateverTheDisplaysAreCalled) {
    const njson::Value e = melonLayout(Console::kDs, Profile::kAuto, false, melonSizes(cube()));
    const Size pan{720, 720};
    for (Size mon : monitorSizes())
        for (const char* mt : {"BUILT_IN", "EXTERNAL"})
            for (const char* st : {"BUILT_IN", "EXTERNAL"}) {
                SCOPED_TRACE(std::to_string(mon.w) + " " + mt + "/" + st);
                std::string how;
                const int i = appLookup(e, appKey(mon, mt, &pan, st, 5), &how);
                ASSERT_GE(i, 0);
                EXPECT_EQ(how, "equivalent");
                const njson::Value& lay = *e.find("layoutVariants")->arr[i].find("layout");
                EXPECT_EQ(lay.find("mainScreenLayoutDto")->find("components")->arr.size(), 1u);
                EXPECT_EQ(lay.find("secondaryScreenLayoutDto")->find("components")->arr.size(), 1u);
            }
    for (const char* t : {"BUILT_IN", "EXTERNAL"}) {
        std::string how;
        EXPECT_GE(appLookup(e, appKey(pan, t, nullptr, nullptr, 0), &how), 0);
        EXPECT_EQ(how, "exact");
    }
}

// An entry is Nano's when it is Nano's formula, whatever sizes it holds (a card from a 1080p device,
// or an older Nano's sizes), even after the app's own rewrite; an edit in the app makes it the user's.
TEST(DsLayoutMelon, AnEntryIsNanosByItsFormula) {
    Screens rg556;
    rg556.main = rg556.panel = {1920, 1080};
    for (Profile p : {Profile::kAuto, Profile::kStackedBL, Profile::kSingle})
        for (bool swap : {false, true}) {
            const njson::Value e = melonLayout(Console::kDs, p, swap, melonSizes(rg556));
            EXPECT_TRUE(melonEntryIsNanos(Console::kDs, e));
            std::string text = njson::serialize(e, false);
            size_t at;
            while ((at = text.find("\"backgroundId\":null,")) != std::string::npos) text.erase(at, 20);
            njson::Value g;
            ASSERT_TRUE(njson::parse(text, &g));
            EXPECT_TRUE(melonEntryIsNanos(Console::kDs, g));
        }
    njson::Value e = melonLayout(Console::kDs, Profile::kSideBL, false, melonSizes(rg556));
    EXPECT_FALSE(melonEntryIsNanos(Console::k3ds, e));   // another console's numbers
    njson::Value edited;
    // Move the big screen by one pixel: the user's.
    std::string t = njson::serialize(e, false);
    const size_t at = t.find("\"x\":0");
    ASSERT_NE(at, std::string::npos);
    t.replace(at, 5, "\"x\":1");
    ASSERT_TRUE(njson::parse(t, &edited));
    EXPECT_FALSE(melonEntryIsNanos(Console::kDs, edited));
    njson::Value renamed = e;
    renamed.set("name") = njson::Value::makeString("Mine");
    EXPECT_FALSE(melonEntryIsNanos(Console::kDs, renamed));
    // A layout the user made, with an id of its own: never.
    njson::Value other = e;
    other.set("id") = njson::Value::makeString("11111111-2222-3333-4444-555555555555");
    EXPECT_FALSE(melonEntryIsNanos(Console::kDs, other));
}

namespace {
// Thimsy's Auto layout as Nano wrote it before CU-DS-SIDE-DEFAULT, for a 4:3 panel.
njson::Value melonAutoBefore(bool swap, const Screens& s) {
    const MelonSizes sizes = melonSizes(s);
    njson::Value e = melonLayout(Console::kDs, Profile::kAuto, swap, sizes);
    const njson::Value st = melonLayout(Console::kDs, Profile::kStackedBL, swap, sizes);
    auto& vs = e.set("layoutVariants");
    vs = njson::Value::makeArray();
    const njson::Value now = melonLayout(Console::kDs, Profile::kAuto, swap, sizes);
    for (size_t i = 0; i < st.find("layoutVariants")->arr.size(); i++) {
        const njson::Value& v = st.find("layoutVariants")->arr[i];
        const njson::Value* ui = v.find("variant")->find("uiSize");
        const bool stacked = autoProfileBefore(Console::kDs, swap, ui->getInt("x"), ui->getInt("y")) == Profile::kStackedBL;
        vs.arr.push_back(stacked ? v : now.find("layoutVariants")->arr[i]);
    }
    return e;
}
}  // namespace

// Thimsy's Auto layout from before, with 4:3 stacked, is still Nano's and becomes the new one: from this
// device (its hash is recorded) and from another device's card (nothing recorded).
TEST(DsLayoutMelon, TheAutoLayoutFromBeforeIsStillNanos) {
    Screens arc;
    arc.main = arc.panel = {640, 480};
    for (bool swap : {false, true}) {
        const njson::Value old = melonAutoBefore(swap, arc), now = melonLayout(Console::kDs, Profile::kAuto, swap, melonSizes(arc));
        ASSERT_NE(entryHash(old), entryHash(now));
        EXPECT_TRUE(melonEntryIsNanos(Console::kDs, old));
        for (bool recorded : {false, true}) {
            std::map<std::string, std::string> owned;
            if (recorded) owned[melonLayoutId(Profile::kAuto, swap)] = entryHash(old);
            MelonMerge m;
            ASSERT_TRUE(melonMerge("[" + njson::serialize(old, false) + "]", {now}, owned, &m,
                                   [](const njson::Value& e) { return melonEntryIsNanos(Console::kDs, e); }));
            EXPECT_TRUE(m.kept.empty());
            EXPECT_EQ(m.written[melonLayoutId(Profile::kAuto, swap)], entryHash(now));
        }
        // One pixel moved by the user is still the user's.
        std::string t = njson::serialize(old, false);
        const size_t at = t.find("\"x\":80,");
        ASSERT_NE(at, std::string::npos);
        t.replace(at, 7, "\"x\":81,");
        njson::Value edited;
        ASSERT_TRUE(njson::parse(t, &edited));
        EXPECT_FALSE(melonEntryIsNanos(Console::kDs, edited));
    }
}

// A rewrite by the app (Gson: members in its class's order, nulls left out, 1.0 for alpha) hashes the same.
TEST(DsLayoutMelon, GsonsRewriteHashesTheSame) {
    const njson::Value e = melonLayout(Console::kDs, Profile::kSide, false, melonSizes(cube()));
    std::string text = njson::serialize(e, false);
    size_t at;
    while ((at = text.find("\"backgroundId\":null,")) != std::string::npos) text.erase(at, 20);
    while ((at = text.find("\"alpha\":1,")) != std::string::npos) text.replace(at, 10, "\"alpha\":1.0,");
    njson::Value g;
    ASSERT_TRUE(njson::parse(text, &g));
    std::reverse(g.obj.begin(), g.obj.end());
    EXPECT_EQ(entryHash(g), entryHash(e));
    njson::Value edited = e;
    edited.set("name") = njson::Value::makeString("Mine now");
    EXPECT_NE(entryHash(edited), entryHash(e));
}

TEST(DsLayoutMelon, ArrayElementsAreTheExactText) {
    std::vector<std::string> el;
    ASSERT_TRUE(arrayElements(" [ {\"a\":\"x,]}\"} , {\"b\":[1,2]},{} ] \n", &el));
    ASSERT_EQ(el.size(), 3u);
    EXPECT_EQ(el[0], "{\"a\":\"x,]}\"}");
    EXPECT_EQ(el[1], "{\"b\":[1,2]}");
    EXPECT_EQ(el[2], "{}");
    EXPECT_TRUE(arrayElements("[]", &el));
    EXPECT_TRUE(el.empty());
    EXPECT_FALSE(arrayElements("{}", &el));
    EXPECT_FALSE(arrayElements("[1,2", &el));
}

TEST(DsLayoutMelon, AMergeKeepsTheUsersLayoutsByteForByte) {
    const std::string user1 = "{\"id\":\"11111111-2222-3333-4444-555555555555\",\"name\":\"Mine\",\"type\":\"CUSTOM\","
                              "\"orientation\":\"FOLLOW_SYSTEM\",\"useCustomOpacity\":true,\"opacity\":70,\"layoutVariants\":[]}";
    const std::string user2 = "{ \"id\" : \"aaaaaaaa-2222-3333-4444-555555555555\", \"name\":\"Spaced \\u00e9\" ,"
                              "\"layoutVariants\":[ ] }";
    const std::string file = "[" + user1 + ",\n" + user2 + "]";
    std::vector<njson::Value> mine{melonLayout(Console::kDs, Profile::kSingle, false, melonSizes(cube()))};
    MelonMerge m;
    ASSERT_TRUE(melonMerge(file, mine, {}, &m));
    EXPECT_NE(m.text.find(user1), std::string::npos);
    EXPECT_NE(m.text.find(user2), std::string::npos);
    EXPECT_EQ(m.written.size(), 1u);
    njson::Value all;
    ASSERT_TRUE(njson::parse(m.text, &all));
    EXPECT_EQ(all.arr.size(), 3u);
    // Again: nothing changes.
    MelonMerge again;
    ASSERT_TRUE(melonMerge(m.text, mine, m.written, &again));
    EXPECT_EQ(again.text, m.text);
    // No file yet.
    ASSERT_TRUE(melonMerge("", mine, {}, &m));
    EXPECT_EQ(m.text, "[" + njson::serialize(mine[0], false) + "]");
}

TEST(DsLayoutMelon, AFileThatDoesNotParseIsLeftAlone) {
    std::vector<njson::Value> mine{melonLayout(Console::kDs, Profile::kSingle, false, melonSizes(cube()))};
    MelonMerge m;
    EXPECT_FALSE(melonMerge("[{\"id\":\"x\"", mine, {}, &m));
    EXPECT_FALSE(melonMerge("{\"id\":\"x\"}", mine, {}, &m));
    EXPECT_FALSE(melonMerge("[1,2]", mine, {}, &m));
    EXPECT_TRUE(m.text.empty());
}

TEST(DsLayoutMelon, AnEditedThimsyLayoutIsKeptAndAVersionBumpRewritesOwnedOnes) {
    const MelonSizes sizes = melonSizes(cube());
    njson::Value old = melonLayout(Console::kDs, Profile::kStacked, false, sizes);
    old.set("opacity") = njson::Value::makeNumber(40);   // as an earlier version wrote it
    njson::Value edited = melonLayout(Console::kDs, Profile::kSide, false, sizes);
    edited.set("name") = njson::Value::makeString("My Thimsy edit");
    const std::string file = "[" + njson::serialize(old, false) + "," + njson::serialize(edited, false) + "]";
    std::map<std::string, std::string> owned{{old.getString("id"), entryHash(old)},
                                             {edited.getString("id"), "not-the-hash-of-the-edit"}};
    std::vector<njson::Value> now{melonLayout(Console::kDs, Profile::kStacked, false, sizes),
                                  melonLayout(Console::kDs, Profile::kSide, false, sizes)};
    MelonMerge m;
    ASSERT_TRUE(melonMerge(file, now, owned, &m));
    EXPECT_EQ(m.kept, std::vector<std::string>{edited.getString("id")});
    EXPECT_NE(m.text.find("My Thimsy edit"), std::string::npos);
    EXPECT_EQ(m.written[old.getString("id")], entryHash(now[0]));
    EXPECT_EQ(m.written.count(edited.getString("id")), 0u);
    EXPECT_NE(m.text.find(njson::serialize(now[0], false)), std::string::npos);
}

// ---------------------------------------------------------------- SharedPreferences

// A string set as Android writes it (WatermelonDS's input_cycle_layout_ids): read sorted, written one
// member a line, taken out whole.
TEST(DsLayoutPrefs, StringSets) {
    std::string x = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
                    "    <set name=\"input_cycle_layout_ids\">\n        <string>b</string>\n"
                    "        <string>a</string>\n    </set>\n    <string name=\"k\">v</string>\n</map>\n";
    std::string v, t;
    ASSERT_TRUE(prefGet(x, "input_cycle_layout_ids", &v, &t));
    EXPECT_EQ(v, "a,b");
    EXPECT_EQ(t, "set");
    ASSERT_TRUE(prefSet(&x, {{"input_cycle_layout_ids", "set", "c,d&e"}}));
    EXPECT_EQ(x, "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
                 "    <set name=\"input_cycle_layout_ids\">\n        <string>c</string>\n"
                 "        <string>d&amp;e</string>\n    </set>\n    <string name=\"k\">v</string>\n</map>\n");
    ASSERT_TRUE(prefGet(x, "input_cycle_layout_ids", &v));
    EXPECT_EQ(v, "c,d&e");
    ASSERT_TRUE(prefGet(x, "k", &v));
    EXPECT_EQ(v, "v");
    // An empty set, as Android writes it.
    std::string e = "<map>\n    <set name=\"s\" />\n</map>\n";
    ASSERT_TRUE(prefGet(e, "s", &v, &t));
    EXPECT_EQ(v, "");
    EXPECT_EQ(t, "set");
    ASSERT_TRUE(prefErase(&x, "input_cycle_layout_ids"));
    EXPECT_EQ(x, "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
                 "    <string name=\"k\">v</string>\n</map>\n");
    EXPECT_FALSE(prefErase(&x, "input_cycle_layout_ids"));
    EXPECT_EQ(setValue({"z", "a", "z"}), "a,z");
}

TEST(DsLayoutPrefs, GetAndSet) {
    std::string x = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
                    "    <string name=\"input_layout_id\">abc</string>\n    <float name=\"dpad_x\" value=\"0.25\" />\n</map>\n";
    std::string v, t;
    ASSERT_TRUE(prefGet(x, "input_layout_id", &v, &t));
    EXPECT_EQ(v, "abc");
    EXPECT_EQ(t, "string");
    ASSERT_TRUE(prefSet(&x, {{"input_layout_id", "string", "d&e"}, {"top_scale", "float", "2.0"}}));
    ASSERT_TRUE(prefGet(x, "input_layout_id", &v));
    EXPECT_EQ(v, "d&e");
    EXPECT_NE(x.find("d&amp;e"), std::string::npos);
    ASSERT_TRUE(prefGet(x, "top_scale", &v, &t));
    EXPECT_EQ(v, "2.0");
    EXPECT_EQ(t, "float");
    EXPECT_NE(x.find("<float name=\"dpad_x\" value=\"0.25\" />"), std::string::npos);
    std::string empty = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map />\n";
    ASSERT_TRUE(prefSet(&empty, {{"a", "int", "1"}}));
    EXPECT_NE(empty.find("<int name=\"a\" value=\"1\" />\n</map>"), std::string::npos);
    std::string bad = "nothing";
    EXPECT_FALSE(prefSet(&bad, {{"a", "int", "1"}}));
}

// ---------------------------------------------------------------- SeedlessDS

// The nudges move SeedlessDS's own base rects (layout 0) onto the targets, through a port of its maths,
// on every size and profile; its research values where it has them.
namespace {
// What SeedlessDS 1.0.1 shows for the settings Nano wrote (DsGlView.kt rawRects and writeScreenGeometry).
void seedlessShows(const std::map<std::string, std::string>& v, int w, int h, RectF* top, RectF* bottom) {
    auto num = [&](const char* k) { return strtod(v.at(k).c_str(), nullptr); };
    auto on = [&](const char* k) { return v.at(k) == "true"; };
    auto fit = [](double mw, double mh) {
        RectF r;
        r.w = std::min(mw, mh * 4 / 3);
        r.h = r.w * 3 / 4;
        return r;
    };
    const Nudge nt{num("top_scale"), num("top_offx"), num("top_offy")}, nb{num("bot_scale"), num("bot_offx"), num("bot_offy")};
    *top = *bottom = RectF();
    if (on("_SingleScreen")) {
        RectF r = fit(w, h);
        r.x = (w - r.w) / 2;
        r.y = (h - r.h) / 2;
        const bool b = on("_SingleScreenBottom") != on("_ScreenSwap");
        *(b ? bottom : top) = seedlessXform(r, w, h, b ? nb : nt);
        return;
    }
    RectF first = seedlessBase(false, w, h), second = seedlessBase(true, w, h);
    if (v.at("_DefaultLayout") == "1") {
        first = fit(w * 0.72, h);
        first.y = (h - first.h) / 2;
        second.w = w * 0.24;
        second.h = second.w * 3 / 4;
        second.x = w - second.w - 8;
        second.y = h - second.h - 8;
    } else {
        ASSERT_EQ(v.at("_DefaultLayout"), "0");   // no other is ever written
    }
    if (on("_ScreenSwap")) std::swap(first, second);
    *top = seedlessXform(first, w, h, nt);
    *bottom = seedlessXform(second, w, h, nb);
}

std::map<std::string, std::string> seedlessValues(Profile p, bool swap, Size s, bool before = false) {
    const Geometry g = layout(Console::kDs, p, swap, s.w, s.h);
    std::map<std::string, std::string> v;
    for (const auto& pr : seedlessConfig(g, Mode::kHandheld, swap, 1, before)) v[pr.name] = pr.value;
    for (const auto& pr : seedlessCtrl(seedlessNudges(g, s.w, s.h, before))) v[pr.name] = pr.value;
    return v;
}
}  // namespace

// CU-DS-SIDE-DEFAULT: Single and the two side by side profiles are SeedlessDS's own layouts with its own
// swap and no move, so both screens are on the display, apart, and L3 (its swap) gives exactly Nano's
// swapped profile. The stacked ones are moved, with the app's swap off, as before.
TEST(DsLayoutSeedless, ItsOwnLayoutsAndTheMovedOnes) {
    for (Size s : kSizes)
        for (Profile p : kResolved)
            for (bool swap : {false, true}) {
                SCOPED_TRACE(std::to_string(s.w) + "x" + std::to_string(s.h) + " " + profileId(p) + (swap ? " swap" : ""));
                std::map<std::string, std::string> v = seedlessValues(p, swap, s);
                const bool moved = p == Profile::kStacked || p == Profile::kStackedBL;
                EXPECT_EQ(seedlessMoved(p), moved);
                EXPECT_EQ(v["_DefaultLayout"], p == Profile::kSideBL ? "1" : "0");
                EXPECT_EQ(v["_ScreenSwap"], swap && !moved ? "true" : "false");
                EXPECT_EQ(v["_SingleScreen"], p == Profile::kSingle ? "true" : "false");
                EXPECT_EQ(v["_SingleScreenBottom"], "false");
                RectF t, b;
                seedlessShows(v, s.w, s.h, &t, &b);
                const double wide = std::min(t.x + t.w, b.x + b.w) - std::max(t.x, b.x);
                const double high = std::min(t.y + t.h, b.y + b.h) - std::max(t.y, b.y);
                EXPECT_TRUE(p == Profile::kSingle || wide < 0.01 || high < 0.01) << wide << " x " << high;
                for (const RectF& r : {t, b}) {
                    EXPECT_GE(r.x, -0.01);
                    EXPECT_GE(r.y, -0.01);
                    EXPECT_LE(r.x + r.w, s.w + 0.01);
                    EXPECT_LE(r.y + r.h, s.h + 0.01);
                }
                const Geometry g = layout(Console::kDs, p, swap, s.w, s.h);
                if (p != Profile::kSideBL) {   // exactly Nano's own geometry
                    EXPECT_NEAR(t.x, g.top.x, 0.01);
                    EXPECT_NEAR(t.y, g.top.y, 0.01);
                    EXPECT_NEAR(t.w, g.top.w, 0.01);
                    EXPECT_NEAR(b.x, g.bottom.x, 0.01);
                    EXPECT_NEAR(b.y, g.bottom.y, 0.01);
                    EXPECT_NEAR(b.w, g.bottom.w, 0.01);
                }
                if (moved) {
                    EXPECT_NE(v["top_scale"] + v["top_offx"] + v["top_offy"], "1.00.00.0");
                    EXPECT_EQ(v.count("_ScreenLayout2"), 0u);   // the app's or the user's own
                    continue;
                }
                for (const Pref& none : seedlessCtrl(SeedlessNudges())) EXPECT_EQ(v[none.name], none.value) << none.name;
                // L3 (s_4): the same as Nano's own swap.
                v["_ScreenSwap"] = swap ? "false" : "true";
                EXPECT_EQ(v, seedlessValues(p, !swap, s));
                v["_ScreenSwap"] = swap ? "true" : "false";
                // R3 (s_5): the other side by side layout, and back. One screen: nothing changes at all.
                std::swap(v["_DefaultLayout"], v["_ScreenLayout2"]);
                EXPECT_EQ(v, seedlessValues(p == Profile::kSide ? Profile::kSideBL : p == Profile::kSideBL ? Profile::kSide : p,
                                            swap, s));
            }
    // The RG ARC-D's default: 461x346 and 154x115 in the corner.
    RectF t, b;
    seedlessShows(seedlessValues(Profile::kAuto, false, {640, 480}), 640, 480, &t, &b);
    EXPECT_EQ(pixels(t, 640, 480), (Rect{0, 67, 461, 346}));
    EXPECT_EQ(pixels(b, 640, 480), (Rect{478, 357, 154, 115}));
}

// The nudges of the stacked profiles, and as Nano wrote them before for the side by side ones too.
TEST(DsLayoutSeedless, TheNudgesReproduceTheTargets) {
    const Size sizes[] = {{720, 720}, {1920, 1080}, {640, 480}, {960, 640}, {1920, 1152}, {480, 640}, {2560, 1440},
                          {1280, 720}, {1600, 1440}, {1240, 1080}};
    for (Size s : sizes)
        for (Profile p : kResolved)
            for (bool swap : {false, true}) {
                SCOPED_TRACE(std::to_string(s.w) + "x" + std::to_string(s.h) + " " + profileId(p));
                const Geometry g = layout(Console::kDs, p, swap, s.w, s.h);
                const SeedlessNudges n = seedlessNudges(g, s.w, s.h, true);
                if (p == Profile::kSingle) {
                    EXPECT_EQ(n.top.scale, 1);
                    EXPECT_EQ(n.bot.offx, 0);
                    continue;
                }
                const RectF t = seedlessXform(seedlessBase(false, s.w, s.h), s.w, s.h, n.top);
                const RectF b = seedlessXform(seedlessBase(true, s.w, s.h), s.w, s.h, n.bot);
                EXPECT_NEAR(t.x, g.top.x, 0.01);
                EXPECT_NEAR(t.y, g.top.y, 0.01);
                EXPECT_NEAR(t.w, g.top.w, 0.01);
                EXPECT_NEAR(b.x, g.bottom.x, 0.01);
                EXPECT_NEAR(b.y, g.bottom.y, 0.01);
                EXPECT_NEAR(b.h, g.bottom.h, 0.01);
            }
    // Reference values (the SeedlessDS research, calc.py).
    SeedlessNudges n = seedlessNudges(layout(Console::kDs, Profile::kStackedBL, false, 720, 720), 720, 720);
    EXPECT_NEAR(n.top.scale, 2.0, 1e-6);
    EXPECT_NEAR(n.top.offx, 0.5, 1e-6);
    EXPECT_NEAR(n.top.offy, -0.125, 1e-6);
    EXPECT_NEAR(n.bot.scale, 0.666667, 1e-6);
    EXPECT_NEAR(n.bot.offx, -0.166667, 1e-6);
    EXPECT_NEAR(n.bot.offy, 0.375, 1e-6);
    n = seedlessNudges(layout(Console::kDs, Profile::kStackedBL, true, 720, 720), 720, 720);
    EXPECT_NEAR(n.top.scale, 0.666667, 1e-6);
    EXPECT_NEAR(n.top.offx, 0.166667, 1e-6);
    EXPECT_NEAR(n.top.offy, 0.375, 1e-6);
    EXPECT_NEAR(n.bot.scale, 2.0, 1e-6);
    EXPECT_NEAR(n.bot.offx, -0.5, 1e-6);
    EXPECT_NEAR(n.bot.offy, -0.125, 1e-6);
    n = seedlessNudges(layout(Console::kDs, Profile::kStacked, false, 720, 720), 720, 720);
    EXPECT_NEAR(n.top.scale, 1.333333, 1e-6);
    EXPECT_NEAR(n.top.offy, -0.25, 1e-6);
    EXPECT_NEAR(n.bot.offx, -0.333333, 1e-6);
    // Side by side same size on 16:9 is layout 0 itself.
    n = seedlessNudges(layout(Console::kDs, Profile::kSide, false, 1920, 1080), 1920, 1080, true);
    EXPECT_NEAR(n.top.scale, 1, 1e-9);
    EXPECT_NEAR(n.bot.offy, 0, 1e-9);
    // 1080p side by side big + little (the little screen centred): top 1.5/0.25/0, bottom 0.5/0.25/0.
    n = seedlessNudges(layout(Console::kDs, Profile::kSideBL, false, 1920, 1080), 1920, 1080, true);
    EXPECT_NEAR(n.top.scale, 1.5, 1e-9);
    EXPECT_NEAR(n.top.offx, 0.25, 1e-9);
    EXPECT_NEAR(n.bot.scale, 0.5, 1e-9);
    EXPECT_NEAR(n.bot.offx, 0.25, 1e-9);
    EXPECT_NEAR(n.bot.offy, 0, 1e-9);
    // Only the shape counts: 720p and 1440p get 1080p's numbers.
    const SeedlessNudges a = seedlessNudges(layout(Console::kDs, Profile::kSideBL, false, 1280, 720), 1280, 720, true);
    EXPECT_NEAR(a.bot.offx, n.bot.offx, 1e-9);
}

TEST(DsLayoutSeedless, TheKeysAndTheLegacyOnes) {
    const Geometry g = layout(Console::kDs, Profile::kStackedBL, false, 720, 720);
    const std::vector<Pref> ctrl = seedlessCtrl(seedlessNudges(g, 720, 720));
    std::map<std::string, Pref> m;
    for (const auto& p : ctrl) m[p.name] = p;
    EXPECT_EQ(m["top_scale"].value, "2.0");
    EXPECT_EQ(m["top_scale"].type, "float");
    EXPECT_EQ(m["bot_scale"].value, "0.6666667");
    EXPECT_EQ(m["screen_scale"].value, m["top_scale"].value);
    EXPECT_EQ(m["screen_offx"].value, m["top_offx"].value);
    EXPECT_EQ(m["screen_offy"].value, m["top_offy"].value);
    EXPECT_EQ(m["ext_scale"].value, "1.0");
    std::map<std::string, std::string> cfg;
    for (const auto& p : seedlessConfig(g, Mode::kHandheld, false)) cfg[p.name] = p.type + ":" + p.value;
    EXPECT_EQ(cfg["_DefaultLayout"], "int:0");   // never 2 (portrait) or 4 (stretched)
    EXPECT_EQ(cfg["_DualScreenPreset"], "int:0");
    EXPECT_EQ(cfg["_ExtDisplayType"], "int:0");
    EXPECT_EQ(cfg["_SingleScreen"], "boolean:false");
    EXPECT_EQ(cfg["_ScreenSwap"], "boolean:false");
    EXPECT_EQ(cfg["_RotationMode"], "int:1");
    EXPECT_EQ(cfg["_IntegerScale"], "boolean:false");
    EXPECT_EQ(cfg["_DsKeepRatio"], "boolean:true");
    EXPECT_EQ(cfg.count("_CurrentFx"), 0u);   // an extra key, written by run
    cfg.clear();
    for (const auto& p : seedlessConfig(layout(Console::kDs, Profile::kSingle, true, 720, 720), Mode::kHandheld, true))
        cfg[p.name] = p.value;
    EXPECT_EQ(cfg["_SingleScreen"], "true");
    EXPECT_EQ(cfg["_SingleScreenBottom"], "false");   // the app's own swap does it
    EXPECT_EQ(cfg["_ScreenSwap"], "true");
    EXPECT_EQ(cfg["_ScreenLayout2"], cfg["_DefaultLayout"]);
}

// The golden table the SeedlessDS Linux frontend's layout test reads too (parity-17,
// CU-SEEDLESS-LINUX-2; test/fixtures/dslayout/seedless_layout_golden.json, copied into the app fork's
// linux/tests): for each size, profile and swap, the seedless_config and ctrl_layout values Nano
// writes, and the rects SeedlessDS 1.0.1 gives from them. A change to Nano's SeedlessDS
// maths shows here and updates both copies.
TEST(DsLayoutSeedless, GoldenTable) {
    std::ifstream in(nanotest::fixture("dslayout/seedless_layout_golden.json"));
    ASSERT_TRUE(in.good());
    std::stringstream ss;
    ss << in.rdbuf();
    njson::Value doc;
    ASSERT_TRUE(njson::parse(ss.str(), &doc));
    const njson::Value* cases = doc.find("cases");
    ASSERT_TRUE(cases != nullptr && cases->isArray());
    ASSERT_EQ(cases->arr.size(), 24u);
    auto rectOf = [](const njson::Value* v) {
        RectF r;
        if (!v || !v->isArray() || v->arr.size() != 4) return r;
        r.x = v->arr[0].asNumber();
        r.y = v->arr[1].asNumber();
        r.w = v->arr[2].asNumber();
        r.h = v->arr[3].asNumber();
        return r;
    };
    auto near = [](const RectF& a, const RectF& b, double tol) {
        return std::fabs(a.x - b.x) <= tol && std::fabs(a.y - b.y) <= tol && std::fabs(a.w - b.w) <= tol
               && std::fabs(a.h - b.h) <= tol;
    };
    for (const njson::Value& c : cases->arr) {
        const int w = c.getInt("w"), h = c.getInt("h");
        const bool swap = c.getBool("swap");
        Profile prof;
        ASSERT_TRUE(profileFrom(c.getString("layout"), &prof));
        const Mode mode = c.getString("mode") == "docked" ? Mode::kDocked : Mode::kHandheld;
        const std::string what = std::to_string(w) + "x" + std::to_string(h) + " " + c.getString("layout")
                                 + (swap ? " swapped" : "");
        const Geometry g = layout(Console::kDs, prof, swap, w, h);
        EXPECT_EQ(profileId(g.profile), c.getString("resolved")) << what;
        const njson::Value* cfg = c.find("seedless_config");
        const njson::Value* ctl = c.find("ctrl_layout");
        ASSERT_TRUE(cfg && cfg->isObject() && ctl && ctl->isObject()) << what;
        const std::vector<Pref> written = seedlessConfig(g, mode, swap);
        EXPECT_EQ(written.size(), cfg->obj.size()) << what;
        for (const Pref& pr : written) EXPECT_EQ(cfg->getString(pr.name), pr.type + ":" + pr.value) << what << " " << pr.name;
        const SeedlessNudges n = seedlessNudges(g, w, h);
        const std::vector<Pref> nudges = seedlessCtrl(n);
        EXPECT_EQ(nudges.size(), ctl->obj.size()) << what;
        for (const Pref& pr : nudges) EXPECT_EQ(ctl->getString(pr.name), pr.type + ":" + pr.value) << what << " " << pr.name;
        // Nano's geometry is the table's rects, but for the app's own Side by Side Big + Little.
        if (g.profile != Profile::kSideBL) {
            EXPECT_TRUE(near(g.top, rectOf(c.find("top")), 1e-3)) << what;
            EXPECT_TRUE(near(g.bottom, rectOf(c.find("bottom")), 1e-3)) << what;
        }
        // And SeedlessDS's own maths gives them back from the written values (the floats as written,
        // seven digits), as the frontend computes them.
        std::map<std::string, std::string> v;
        for (const njson::Value* from : {cfg, ctl})
            for (const auto& kv : from->obj) v[kv.first] = kv.second.asString().substr(kv.second.asString().find(':') + 1);
        RectF top, bottom;
        seedlessShows(v, w, h, &top, &bottom);
        EXPECT_TRUE(near(top, rectOf(c.find("top")), 0.05)) << what;
        EXPECT_TRUE(near(bottom, rectOf(c.find("bottom")), 0.05)) << what;
    }
}

TEST(DsLayoutSeedless, TheDualScreenKeys) {
    std::map<std::string, std::string> cfg;
    for (const auto& p : seedlessConfig(layout(Console::kDs, Profile::kSideBL, false, 720, 720), Mode::kDual, false))
        cfg[p.name] = p.value;
    EXPECT_EQ(cfg["_DualScreenPreset"], "1");
    EXPECT_EQ(cfg["_ExtDisplayType"], "2");
    EXPECT_EQ(cfg["_ExtDisplayScreen"], "1");
    EXPECT_EQ(cfg["_SingleScreen"], "true");
    EXPECT_EQ(cfg["_SingleScreenBottom"], "false");
    EXPECT_EQ(cfg["_DsIntAlign"], "1");
    EXPECT_EQ(cfg["_DsExtAlign"], "1");
    EXPECT_EQ(cfg["_DsExtFillH"], "false");
    EXPECT_EQ(cfg["_ExtDisplayBorder"], "0");
    EXPECT_EQ(cfg["_DefaultLayout"], "0");
    cfg.clear();
    for (const auto& p : seedlessConfig(layout(Console::kDs, Profile::kSideBL, true, 720, 720), Mode::kDual, true))
        cfg[p.name] = p.value;
    EXPECT_EQ(cfg["_DualScreenPreset"], "2");
    EXPECT_EQ(cfg["_ExtDisplayScreen"], "0");
    EXPECT_EQ(cfg["_SingleScreenBottom"], "true");
}

TEST(DsLayoutSeedless, ProfileAndPerGameFiles) {
    EXPECT_EQ(javaHash("abc"), 96354);
    EXPECT_EQ(javaHash(""), 0);
    EXPECT_EQ(javaHash("Default"), -1085510111);
    EXPECT_EQ(javaHash("\xc3\xa9"), 233);          // é: one UTF-16 unit
    EXPECT_EQ(javaHash("\xf0\x9f\x98\x80"), 1772899);   // an emoji: two units (0xd83d, 0xde00)
    EXPECT_EQ(seedlessConfigName(""), "seedless_config.xml");
    const std::string profiles = "<map>\n    <string name=\"_current\">Default</string>\n</map>\n";
    EXPECT_EQ(seedlessConfigName(profiles), "seedless_config.xml");
    const std::string mine = "<map>\n    <string name=\"_current\">abc</string>\n</map>\n";
    EXPECT_EQ(seedlessConfigName(mine), "seedless_config__96354.xml");
    EXPECT_EQ(seedlessPerGameName("", "/sdcard/ROMs/nds/abc.nds"), "pg_96354.xml");
    EXPECT_EQ(seedlessPerGameName(mine, "/sdcard/ROMs/nds/abc.zip"), "pg__96354_96354.xml");
    EXPECT_TRUE(seedlessPerGameLayout("<map>\n<boolean name=\"_HasPerGame\" value=\"true\" />\n"
                                      "<int name=\"_DefaultLayout\" value=\"1\" />\n</map>\n"));
    EXPECT_FALSE(seedlessPerGameLayout("<map>\n<boolean name=\"_HasPerGame\" value=\"true\" />\n"
                                       "<string name=\"_CurrentFx\">Linear</string>\n</map>\n"));
    EXPECT_FALSE(seedlessPerGameLayout("<map>\n<int name=\"_DefaultLayout\" value=\"1\" />\n</map>\n"));
}

// The game key of SeedlessDS's per-game files (EmulatorActivity's gameBase): the ROM file's name without
// its folder and extension, hashed as Java's String.hashCode over UTF-16 code units. The Linux frontend's
// prefs model (parity item 21, the app fork's linux/tests) checks the same vectors, so a per-game setting
// made on one build is found on the other for any name, not only ASCII ones (CU-SEEDLESS-SCREENS-6).
TEST(DsLayoutSeedless, PerGameNamesForNamesBeyondAscii) {
    // Japanese: each kana one UTF-16 unit.
    const std::string jp = "\xe3\x83\x9d\xe3\x82\xb1\xe3\x83\xa2\xe3\x83\xb3 "
                           "\xe3\x83\x96\xe3\x83\xa9\xe3\x83\x83\xe3\x82\xaf (Japan)";
    EXPECT_EQ(javaHash(jp), -18165787);
    EXPECT_EQ(seedlessPerGameName("", "/storage/1234-ABCD/ROMs/nds/" + jp + ".nds"), "pg_-18165787.xml");
    // A Latin-1 letter and an astral-plane character (a surrogate pair).
    const std::string astral = "Pok\xc3\xa9mon \xf0\x9f\x8e\xae Edition";
    EXPECT_EQ(javaHash(astral), -2084072063);
    EXPECT_EQ(seedlessPerGameName("", "/storage/1234-ABCD/ROMs/nds/" + astral + ".zip"), "pg_-2084072063.xml");
    // Only the last extension goes; the folder never counts.
    EXPECT_EQ(seedlessPerGameName("", "/a/b.c/abc.nds"), "pg_96354.xml");
}

// ---------------------------------------------------------------- Azahar

namespace {

// Azahar 2127.1.1's LargeFrameLayout (framebuffer_layout.cpp), gap 0, no integer scaling.
void azaharLarge(int width, int height, bool swapped, float scale, bool below, Rect* top, Rect* bot) {
    const unsigned largeH = swapped ? 240 : 240, largeW = swapped ? 320 : 400;
    const unsigned smallH = (unsigned)((swapped ? 240 : 240) / scale), smallW = (unsigned)((swapped ? 400 : 320) / scale);
    unsigned ew, eh;
    if (below) { ew = std::max(largeW, smallW); eh = largeH + smallH; }
    else { ew = largeW + smallW; eh = std::max(largeH, smallH); }
    const float sc = std::min((float)width / ew, (float)height / eh);
    const unsigned tw = (unsigned)(ew * sc), th = (unsigned)(eh * sc);
    const int left = (int)((width - tw) / 2), topY = (int)((height - th) / 2);
    const float amt = (float)th / eh;
    Rect L{left, topY, (int)(largeW * amt + left) - left, (int)(largeH * amt + topY) - topY};
    Rect S{left, topY, (int)(smallW * amt + left) - left, (int)(smallH * amt + topY) - topY};
    if (below) {
        if ((unsigned)L.w < tw) L.x += (int)((tw - L.w) / 2);
        S.y += L.h;
        S.x += (L.x - left) + L.w / 2 - S.w / 2;
    } else {
        S.x += L.w;
        S.y += (L.h - S.h) / 2 + L.y - S.y;
    }
    *top = swapped ? S : L;
    *bot = swapped ? L : S;
}

std::map<std::string, std::string> iniMap(const AzaharPlan& a) {
    std::map<std::string, std::string> m;
    for (const auto& k : a.ini) m[k.section + "/" + k.key] = k.value;
    return m;
}

}  // namespace

// Azahar's own Large Screen preset, with the proportion Nano writes, lands within 2 px of the
// geometry on every landscape size it can show (its rounding is its own).
TEST(DsLayoutAzahar, TheProportionMatchesItsOwnLayout) {
    for (Size s : kSizes) {
        if (s.h > s.w) continue;
        for (Profile p : {Profile::kStackedBL, Profile::kSideBL})
            for (bool swap : {false, true}) {
                SCOPED_TRACE(std::to_string(s.w) + "x" + std::to_string(s.h) + " " + profileId(p) + (swap ? " swap" : ""));
                const Geometry g = layout(Console::k3ds, p, swap, s.w, s.h);
                const AzaharPlan a = azaharPlan(g, Mode::kHandheld, s.w, s.h);
                if (a.custom) continue;   // below Azahar's minimum: Custom (its own test)
                auto m = iniMap(a);
                EXPECT_EQ(m["Layout/layout_option"], "2");
                EXPECT_EQ(m["Layout/small_screen_position"], p == Profile::kStackedBL ? "7" : "1");
                EXPECT_NEAR(std::stod(m["Layout/large_screen_proportion"]), 1 / g.k, 1e-4);
                EXPECT_EQ(a.swapScreens, swap);
                Rect t, b;
                azaharLarge(s.w, s.h, swap, (float)std::stod(m["Layout/large_screen_proportion"]), p == Profile::kStackedBL, &t, &b);
                const Rect wt = pixels(g.top, s.w, s.h), wb = pixels(g.bottom, s.w, s.h);
                // Azahar's float scale and truncations: 2 px, or 0.25% of the width at 4K.
                const int tol = std::max(2, (int)std::ceil(s.w * 0.0025));
                EXPECT_LE(std::abs(t.x - wt.x), tol) << str(t) << " / " << str(wt);
                EXPECT_LE(std::abs(t.y - wt.y), tol) << str(t) << " / " << str(wt);
                EXPECT_LE(std::abs(t.w - wt.w), tol) << str(t) << " / " << str(wt);
                EXPECT_LE(std::abs(b.x - wb.x), tol) << str(b) << " / " << str(wb);
                EXPECT_LE(std::abs(b.y - wb.y), tol) << str(b) << " / " << str(wb);
                EXPECT_LE(std::abs(b.h - wb.h), tol) << str(b) << " / " << str(wb);
            }
    }
}

// Auto (CU-DS-SIDE-DEFAULT) on every size Thimsy knows, swapped or not: both screens whole on the display,
// apart, through Azahar's own preset or, below its minimum and in portrait, Custom; the side by side ones
// have the little screen right in the middle (1), the stacked ones below (7).
TEST(DsLayoutAzahar, AutoIsNeverCutOff) {
    for (Size s : knownSizes())
        for (bool swap : {false, true}) {
            SCOPED_TRACE(std::to_string(s.w) + "x" + std::to_string(s.h) + (swap ? " swap" : ""));
            const Geometry g = layout(Console::k3ds, Profile::kAuto, swap, s.w, s.h);
            const AzaharPlan a = azaharPlan(g, Mode::kHandheld, s.w, s.h);
            auto m = iniMap(a);
            Rect t, b;
            if (a.custom) {
                const std::string at = s.h > s.w ? "Layout/custom_portrait_" : "Layout/custom_";
                auto rect = [&](const std::string& which) {
                    auto n = [&](const char* k) { return atoi(m[at + which + k].c_str()); };
                    return Rect{n("_x"), n("_y"), n("_width"), n("_height")};
                };
                t = rect("top");
                b = rect("bottom");
            } else {
                EXPECT_EQ(m["Layout/layout_option"], "2");
                const bool below = g.profile == Profile::kStackedBL;
                EXPECT_EQ(m["Layout/small_screen_position"], below ? "7" : "1");
                azaharLarge(s.w, s.h, swap, (float)std::stod(m["Layout/large_screen_proportion"]), below, &t, &b);
            }
            EXPECT_TRUE(inside(t, s)) << str(t);
            EXPECT_TRUE(inside(b, s)) << str(b);
            EXPECT_FALSE(overlap(t, b)) << str(t) << " / " << str(b);
            EXPECT_GT(t.w, 0);
            EXPECT_GT(b.w, 0);
            // Every landscape size is above the preset's minimum: R3 has its Large Screen stop there.
            if (s.w >= s.h) EXPECT_FALSE(a.custom);
        }
    // The RG ARC-D: 505x303 beside 135x101.
    const Geometry arc = layout(Console::k3ds, Profile::kAuto, false, 640, 480);
    EXPECT_EQ(pixels(arc.top, 640, 480).w, 505);
    EXPECT_EQ(iniMap(azaharPlan(arc, Mode::kHandheld, 640, 480))["Layout/large_screen_proportion"], "3");
}

TEST(DsLayoutAzahar, PresetsAndTheirKeys) {
    auto m = iniMap(azaharPlan(layout(Console::k3ds, Profile::kSingle, true, 720, 720), Mode::kHandheld, 720, 720));
    EXPECT_EQ(m["Layout/layout_option"], "1");
    EXPECT_EQ(m["Layout/aspect_ratio"], "0");
    EXPECT_EQ(m["Layout/screen_gap"], "0");
    EXPECT_EQ(m["Layout/upright_screen"], "false");   // as its settings screen writes on/off back
    EXPECT_EQ(m["Renderer/use_integer_scaling"], "false");
    EXPECT_EQ(m.count("Layout/screen_orientation"), 0u);   // left alone
    EXPECT_TRUE(azaharPlan(layout(Console::k3ds, Profile::kSingle, true, 720, 720), Mode::kHandheld, 720, 720).swapScreens);
    m = iniMap(azaharPlan(layout(Console::k3ds, Profile::kStacked, false, 720, 720), Mode::kHandheld, 720, 720));
    EXPECT_EQ(m["Layout/layout_option"], "0");
    m = iniMap(azaharPlan(layout(Console::k3ds, Profile::kSide, false, 1920, 1080), Mode::kDocked, 1920, 1080));
    EXPECT_EQ(m["Layout/layout_option"], "3");
    const AzaharPlan cube = azaharPlan(layout(Console::k3ds, Profile::kStackedBL, false, 720, 720), Mode::kHandheld, 720, 720);
    EXPECT_EQ(iniMap(cube)["Layout/large_screen_proportion"], "1.5");
    const AzaharPlan tv = azaharPlan(layout(Console::k3ds, Profile::kSideBL, false, 1920, 1080), Mode::kDocked, 1920, 1080);
    EXPECT_EQ(iniMap(tv)["Layout/large_screen_proportion"], "3");
}

// Same-size side by side on a window narrower than 720: Azahar's minimum would cut the bottom screen
// off, so a Custom layout with the geometry's rects; swapped, each screen's keys hold its own place.
TEST(DsLayoutAzahar, NarrowSideBySideIsCustom) {
    AzaharPlan a = azaharPlan(layout(Console::k3ds, Profile::kSide, false, 640, 480), Mode::kHandheld, 640, 480);
    EXPECT_TRUE(a.custom);
    EXPECT_FALSE(a.swapScreens);
    auto m = iniMap(a);
    EXPECT_EQ(m["Layout/layout_option"], "5");
    EXPECT_EQ(m["Layout/custom_top_x"], "0");
    EXPECT_EQ(m["Layout/custom_top_y"], "133");
    EXPECT_EQ(m["Layout/custom_top_width"], "356");
    EXPECT_EQ(m["Layout/custom_top_height"], "213");
    EXPECT_EQ(m["Layout/custom_bottom_x"], "356");
    EXPECT_EQ(m["Layout/custom_bottom_y"], "133");
    EXPECT_EQ(m["Layout/custom_bottom_width"], "284");
    EXPECT_EQ(m["Layout/custom_bottom_height"], "213");
    EXPECT_EQ(m["Renderer/custom_second_layer_opacity"], "100");   // where Azahar reads it
    EXPECT_EQ(m.count("Layout/custom_second_layer_opacity"), 0u);
    a = azaharPlan(layout(Console::k3ds, Profile::kSide, true, 640, 480), Mode::kHandheld, 640, 480);
    m = iniMap(a);
    EXPECT_FALSE(a.swapScreens);
    EXPECT_EQ(m["Layout/custom_bottom_x"], "0");      // the bottom screen first, in its own keys
    EXPECT_EQ(m["Layout/custom_top_x"], std::to_string(pixels(layout(Console::k3ds, Profile::kSide, true, 640, 480).top, 640, 480).x));
    EXPECT_EQ(azaharMinimum(3, false, 1).w, 720);
    // 720 wide is enough for the preset.
    EXPECT_FALSE(azaharPlan(layout(Console::k3ds, Profile::kSide, false, 720, 720), Mode::kHandheld, 720, 720).custom);
}

TEST(DsLayoutAzahar, PortraitIsCustomPortrait) {
    const AzaharPlan a = azaharPlan(layout(Console::k3ds, Profile::kStackedBL, false, 480, 800), Mode::kHandheld, 480, 800);
    auto m = iniMap(a);
    EXPECT_TRUE(a.custom);
    EXPECT_EQ(m["Layout/portrait_layout_option"], "1");
    EXPECT_EQ(m["Layout/custom_portrait_top_width"], "480");
    EXPECT_EQ(m.count("Layout/layout_option"), 0u);
}

TEST(DsLayoutAzahar, TheDualScreenKeys) {
    const AzaharPlan a = azaharPlan(layout(Console::k3ds, Profile::kStackedBL, true, 720, 720), Mode::kDual, 720, 720);
    auto m = iniMap(a);
    EXPECT_EQ(m["Layout/layout_option"], "1");
    EXPECT_EQ(m["Layout/enable_secondary_display"], "true");
    EXPECT_EQ(m["Layout/secondary_display_layout"], "4");
    EXPECT_EQ(m["Layout/aspect_ratio"], "0");
    EXPECT_TRUE(a.swapScreens);
}

// ---- the live keys (dslayout53-8): what Azahar's Cycle Layout (R3) goes through

TEST(DsLayoutAzahar, TheCycleStopsOnTheCube) {
    // Auto on the Cube: Single, Stacked, Auto's Stacked Big + Little, Side by Side (720 wide fits it).
    auto st = azaharCycle(Profile::kAuto, false, Mode::kHandheld, 720, 720);
    EXPECT_EQ(azaharCycleText(st), "1, 0, 2, 3");
    EXPECT_EQ(azaharCycleMap(st), "1=single,0=stacked,2=auto,3=side");
    // An explicit big + little profile is its own stop; another profile's big + little stop is Auto.
    EXPECT_EQ(azaharCycleMap(azaharCycle(Profile::kSideBL, false, Mode::kHandheld, 720, 720)),
              "1=single,0=stacked,2=side_bl,3=side");
    EXPECT_EQ(azaharCycleMap(azaharCycle(Profile::kSingle, true, Mode::kHandheld, 720, 720)),
              "1=single,0=stacked,2=auto,3=side");
    // Single on the Cube puts Auto's big + little position and proportion beside (not layout keys), for
    // R3's Large stop.
    auto beside = [](const AzaharPlan& a) {
        std::map<std::string, std::string> m;
        for (const auto& k : a.beside) m[k.section + "/" + k.key] = k.value;
        return m;
    };
    const AzaharPlan single = azaharPlan(layout(Console::k3ds, Profile::kSingle, false, 720, 720), Mode::kHandheld, 720, 720);
    auto m = iniMap(single);
    EXPECT_EQ(m["Layout/layout_option"], "1");
    EXPECT_EQ(m.count("Layout/small_screen_position"), 0u);
    m = beside(single);
    EXPECT_EQ(m["Layout/small_screen_position"], "7");
    EXPECT_EQ(m["Layout/large_screen_proportion"], "1.5");
    // At 1080p Auto's big + little is side by side: MiddleRight, proportion 3.
    const AzaharPlan stacked = azaharPlan(layout(Console::k3ds, Profile::kStacked, false, 1920, 1080), Mode::kDocked, 1920, 1080);
    EXPECT_EQ(iniMap(stacked)["Layout/layout_option"], "0");
    m = beside(stacked);
    EXPECT_EQ(m["Layout/small_screen_position"], "1");
    EXPECT_EQ(m["Layout/large_screen_proportion"], "3");
    // A big + little profile: they are its own layout keys, nothing beside.
    EXPECT_TRUE(azaharPlan(layout(Console::k3ds, Profile::kStackedBL, false, 720, 720), Mode::kHandheld, 720, 720)
                    .beside.empty());
}

TEST(DsLayoutAzahar, TheCycleStopsElsewhere) {
    // 640x480: same-size side by side would be cut off (Custom): not a stop...
    EXPECT_EQ(azaharCycleText(azaharCycle(Profile::kAuto, false, Mode::kHandheld, 640, 480)), "1, 0, 2");
    // R3's big + little stop there is Auto's, side by side: written beside another profile.
    const AzaharPlan arc = azaharPlan(layout(Console::k3ds, Profile::kSingle, false, 640, 480), Mode::kHandheld, 640, 480);
    ASSERT_EQ(arc.beside.size(), 2u);
    EXPECT_EQ(arc.beside[0].key + "=" + arc.beside[0].value, "small_screen_position=1");
    EXPECT_EQ(arc.beside[1].key + "=" + arc.beside[1].value, "large_screen_proportion=3");
    // ...unless it is the profile in use, as Custom.
    EXPECT_EQ(azaharCycleMap(azaharCycle(Profile::kSide, false, Mode::kHandheld, 640, 480)),
              "1=single,0=stacked,2=auto,5=side");
    // Dual Screen: one screen per display, Single alone (R3 changes nothing there).
    EXPECT_EQ(azaharCycleText(azaharCycle(Profile::kAuto, true, Mode::kDual, 720, 720)), "1");
    // A portrait window (Azahar cycles its own portrait layouts) and Emulator's Own: none.
    EXPECT_TRUE(azaharCycle(Profile::kAuto, false, Mode::kHandheld, 480, 800).empty());
    EXPECT_TRUE(azaharCycle(Profile::kOwn, false, Mode::kHandheld, 720, 720).empty());
    // Every size and profile: the stops are distinct layout options, and the one in use is among them.
    for (Size z : kSizes) {
        if (z.h > z.w) continue;
        for (Profile pr : {Profile::kAuto, Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide,
                           Profile::kSideBL})
            for (bool sw : {false, true}) {
                const auto st = azaharCycle(pr, sw, Mode::kHandheld, z.w, z.h);
                std::set<int> opts;
                for (const auto& x : st) opts.insert(x.option);
                EXPECT_EQ(opts.size(), st.size()) << z.w << "x" << z.h;
                const auto plan = iniMap(azaharPlan(layout(Console::k3ds, pr, sw, z.w, z.h), Mode::kHandheld, z.w, z.h));
                EXPECT_TRUE(opts.count(atoi(plan.at("Layout/layout_option").c_str())))
                    << z.w << "x" << z.h << " " << profileId(pr);
            }
    }
}

TEST(DsLayoutAzahar, IniGetAndSet) {
    std::string t = "[Renderer]\nfilter_mode =\n\n[Layout]\n# comment\nlayout_option =\nscreen_gap = 5\n";
    bool found = false;
    EXPECT_EQ(iniGet(t, "Layout", "screen_gap", &found), "5");
    EXPECT_TRUE(found);
    iniGet(t, "Layout", "nope", &found);
    EXPECT_FALSE(found);
    iniSet(&t, "Layout", "layout_option", "2");
    iniSet(&t, "Layout", "large_screen_proportion", "1.5");
    iniSet(&t, "Controls", "x", "y");
    EXPECT_EQ(t, "[Renderer]\nfilter_mode =\n\n[Layout]\n# comment\nlayout_option = 2\nscreen_gap = 5\n"
                 "large_screen_proportion = 1.5\n\n[Controls]\nx = y\n");
    EXPECT_EQ(azaharShaderKeys(false).size(), 0u);
    EXPECT_EQ(azaharShaderKeys(true).size(), 3u);
}

// ---------------------------------------------------------------- the launch step

namespace {

struct World {
    nanotest::TempDir d{"dslrun"};
    Places p;
    int writes = 0;
    World(const std::string& pkg) {
        p.pkg = pkg;
        p.romPath = "/data/media/0/ROMs/nds/Game One.nds";
        p.screens = cube();
        p.choicesFile = d / "choices.json";
        p.sidecar = d / "owned.json";
        p.melonVersion = kMelonVersionCode;
        p.seedlessVersion = kSeedlessVersionCode;
        p.melonData = d / "melon";
        p.seedlessData = d / "seedless";
        p.azaharData = d / "azahar";
        p.azaharUser = d / "azuser";
        p.dataDir = d / "etc";
        p.io = testIo(&writes);
        mkdirs(p.melonData + "/files");
        mkdirs(p.melonData + "/shared_prefs");
        spit(p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", emptyPrefs());
        mkdirs(p.seedlessData + "/shared_prefs");
        mkdirs(p.azaharData + "/shared_prefs");
        spit(p.azaharData + "/shared_prefs/org.azahar_emu.azahar_preferences.xml", emptyPrefs());
        mkdirs(p.azaharUser + "/config/custom");
        spit(p.azaharUser + "/config/config.ini", "[Renderer]\ngraphics_api = 2\nfilter_mode =\n\n[Layout]\nlayout_option =\n");
        mkdirs(p.dataDir + "/watermelonds/thimsy");
        mkdirs(p.dataDir + "/azahar");
        spit(p.dataDir + "/watermelonds/thimsy/sharp-bilinear.slangp", "shaders = 1\n");
        spit(p.dataDir + "/watermelonds/thimsy/sharp-bilinear.slang", "#version 450\n");
        spit(p.dataDir + "/azahar/thimsy-sharp-bilinear.glsl", "void main() {}\n");
    }
    std::string melonPrefs() { return slurp(p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml"); }
    std::string pref(const std::string& file, const std::string& name) {
        std::string v;
        prefGet(slurp(file), name, &v);
        return v;
    }
    void pick(Console c, Item i) {
        Choices ch = loadChoices(p.choicesFile);
        cycleSystem(&ch, c, i);
        saveChoices(p.choicesFile, ch);
    }
};

}  // namespace

TEST(DsLayoutRun, WatermelonDsGetsItsLayoutsAndTheChoice) {
    World w(kMelonPkg);
    Result r = run(w.p);
    EXPECT_EQ(r.ran, Ran::kWritten);
    const std::string layouts = slurp(w.p.melonData + "/files/layouts.json");
    njson::Value all;
    ASSERT_TRUE(njson::parse(layouts, &all));
    EXPECT_EQ(all.arr.size(), 12u);
    EXPECT_LT(layouts.size(), 256u * 1024);   // about 180 KB on the Cube: read once per game start
    // Auto: Thimsy's Auto layout (Stacked Big + Little on the Cube); no Dual screen preset (it would
    // swap the layouts).
    EXPECT_EQ(w.pref(w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", "input_layout_id"),
              melonLayoutId(Profile::kAuto, false));
    EXPECT_EQ(w.pref(w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", "dual_screen_preset"), "off");
    nanoowned::FileRecord rec;
    ASSERT_TRUE(nanoowned::fileRecord(w.p.sidecar, w.p.melonData + "/files/layouts.json", &rec));
    EXPECT_EQ(rec.owner, "ds-layouts");
    EXPECT_EQ(rec.keys.size(), 12u);
    // A second run writes nothing.
    const int before = w.writes;
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    EXPECT_EQ(w.writes, before);
    // Docked at 1080p: nothing to write; the Auto layout's 1080p variant is already side by side.
    w.p.screens.mode = Mode::kDocked;
    w.p.screens.main = {1920, 1080};
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    EXPECT_EQ(w.pref(w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", "input_layout_id"),
              melonLayoutId(Profile::kAuto, false));
    EXPECT_EQ(slurp(w.p.melonData + "/files/layouts.json"), layouts);
    // An explicit profile: its own fixed layout.
    w.pick(Console::kDs, Item::kLayout);   // Single
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", "input_layout_id"),
              melonLayoutId(Profile::kSingle, false));
}

TEST(DsLayoutRun, WatermelonDsUserChangeStandsNanoDownUntilAPick) {
    World w(kMelonPkg);
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string prefs = w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    std::string t = slurp(prefs);
    prefSet(&t, {{"input_layout_id", "string", "11111111-2222-3333-4444-555555555555"}});
    spit(prefs, t);
    EXPECT_EQ(run(w.p).ran, Ran::kKept);
    EXPECT_EQ(w.pref(prefs, "input_layout_id"), "11111111-2222-3333-4444-555555555555");
    EXPECT_TRUE(loadChoices(w.p.choicesFile).kept.count(kMelonPkg));
    EXPECT_EQ(run(w.p).ran, Ran::kKept);   // and the next time
    w.pick(Console::kDs, Item::kLayout);   // Single, chosen in Nano: explicit
    EXPECT_FALSE(loadChoices(w.p.choicesFile).kept.count(kMelonPkg));
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(prefs, "input_layout_id"), melonLayoutId(Profile::kSingle, false));
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
}

TEST(DsLayoutRun, WatermelonDsFirstRunKeepsAnOwnLayout) {
    World w(kMelonPkg);
    const std::string prefs = w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    std::string t = emptyPrefs();
    prefSet(&t, {{"input_layout_id", "string", "11111111-2222-3333-4444-555555555555"}});
    spit(prefs, t);
    EXPECT_EQ(run(w.p).ran, Ran::kKept);
    struct stat st;
    EXPECT_NE(stat((w.p.melonData + "/files/layouts.json").c_str(), &st), 0);
    // The Default layout is not an own layout.
    World d(kMelonPkg);
    t = emptyPrefs();
    prefSet(&t, {{"input_layout_id", "string", kMelonDefaultId}});
    spit(d.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", t);
    EXPECT_EQ(run(d.p).ran, Ran::kWritten);
}

TEST(DsLayoutRun, WatermelonDsGuards) {
    World w(kMelonPkg);
    w.p.melonVersion = 42;
    EXPECT_EQ(run(w.p).ran, Ran::kNotSetUp);
    w.p.melonVersion = kMelonVersionCode;
    w.p.running = {kMelonPkg};
    EXPECT_EQ(run(w.p).ran, Ran::kRunning);
    w.p.running.clear();
    spit(w.p.melonData + "/files/layouts.json", "[{broken");
    EXPECT_EQ(run(w.p).ran, Ran::kFailed);
    EXPECT_EQ(slurp(w.p.melonData + "/files/layouts.json"), "[{broken");
    // Emulator's own: nothing at all.
    World o(kMelonPkg);
    Choices c;
    for (int i = 0; i < 6; i++) cycleSystem(&c, Console::kDs, Item::kLayout);
    ASSERT_EQ(resolve(c, Console::kDs, "").profile, Profile::kOwn);
    saveChoices(o.p.choicesFile, c);
    EXPECT_EQ(run(o.p).ran, Ran::kOwn);
    EXPECT_EQ(o.writes, 0);
    // Not set up: no settings file yet.
    World n(kMelonPkg);
    unlink((n.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml").c_str());
    EXPECT_EQ(run(n.p).ran, Ran::kNotSetUp);
}

TEST(DsLayoutRun, WatermelonDsSharpBilinearShaderOption) {
    World w(kMelonPkg);
    w.p.melonShader = true;
    mkdirs(w.p.melonData + "/files/retroarch-shaders");
    spit(w.p.melonData + "/files/retroarch-shaders/installed.json", "");   // no pack: no subfolder
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string prefs = w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    EXPECT_EQ(w.pref(prefs, "video_filtering"), "retroarch");
    EXPECT_EQ(w.pref(prefs, "video_retroarch_shader_preset"), "thimsy/sharp-bilinear.slangp");
    EXPECT_EQ(slurp(w.p.melonData + "/files/retroarch-shaders/installed/thimsy/sharp-bilinear.slangp"), "shaders = 1\n");
    // Turned off: put back as it was (the key was not there).
    w.p.melonShader = false;
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    std::string v;
    EXPECT_FALSE(prefGet(slurp(prefs), "video_filtering", &v));
    // Changed by the user: theirs, and no reason to stand down from the layouts.
    World u(kMelonPkg);
    u.p.melonShader = true;
    ASSERT_EQ(run(u.p).ran, Ran::kWritten);
    std::string t = slurp(prefs.substr(0, 0) + u.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml");
    prefSet(&t, {{"video_filtering", "string", "quilez"}});
    spit(u.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", t);
    EXPECT_EQ(run(u.p).ran, Ran::kUnchanged);
    EXPECT_EQ(u.pref(u.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", "video_filtering"), "quilez");
    // A shader pack the app unpacked into a subfolder: Thimsy's goes in there.
    World s(kMelonPkg);
    s.p.melonShader = true;
    mkdirs(s.p.melonData + "/files/retroarch-shaders");
    spit(s.p.melonData + "/files/retroarch-shaders/installed.json", "{\"rootSubdirectory\":\"shaders_slang\"}");
    ASSERT_EQ(run(s.p).ran, Ran::kWritten);
    EXPECT_EQ(slurp(s.p.melonData + "/files/retroarch-shaders/installed/shaders_slang/thimsy/sharp-bilinear.slang"),
              "#version 450\n");
}

// R3 in WatermelonDS (its Cycle Layout) goes through the five arrangements' Thimsy layouts with the
// swap in use, in layouts.json's order; in Dual Screen only the layout in use. A list the user set in
// WatermelonDS stays theirs.
TEST(DsLayoutRun, WatermelonDsCycleList) {
    World w(kMelonPkg);
    const std::string prefs = w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    std::vector<std::string> five;
    for (Profile pr : kResolved) five.push_back(melonLayoutId(pr, false));
    EXPECT_EQ(w.pref(prefs, "input_cycle_layout_ids"), setValue(five));
    EXPECT_NE(w.melonPrefs().find("<set name=\"input_cycle_layout_ids\">"), std::string::npos);
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    // The order is layouts.json's: Single, Stacked, Stacked Big + Little, Side by Side, Side by Side Big
    // + Little (Auto, the last Thimsy layout, is not a stop).
    njson::Value all;
    ASSERT_TRUE(njson::parse(slurp(w.p.melonData + "/files/layouts.json"), &all));
    std::vector<std::string> order;
    for (const auto& e : all.arr)
        if (std::find(five.begin(), five.end(), e.getString("id")) != five.end()) order.push_back(e.getString("id"));
    EXPECT_EQ(order, five);
    // Swap Top and Bottom on: the swapped five.
    w.pick(Console::kDs, Item::kSwap);
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    std::vector<std::string> swapped;
    for (Profile pr : kResolved) swapped.push_back(melonLayoutId(pr, true));
    EXPECT_EQ(w.pref(prefs, "input_cycle_layout_ids"), setValue(swapped));
    // Dual Screen: only an id no layout has, so WatermelonDS has nothing to go to: R3 changes nothing and
    // saves nothing, also in a game with its own layout (review53).
    w.p.screens.mode = Mode::kDual;
    w.p.screens.main = {1920, 1080};
    w.p.screens.second = {720, 720};
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(prefs, "input_cycle_layout_ids"), kMelonNoCycleId);
    EXPECT_FALSE(isMelonThimsyId(kMelonNoCycleId));
    EXPECT_EQ(slurp(w.p.melonData + "/files/layouts.json").find(kMelonNoCycleId), std::string::npos);
    // The user's own list, set in WatermelonDS after Nano's: theirs, and no reason to stand down.
    std::string t = w.melonPrefs();
    prefSet(&t, {{"input_cycle_layout_ids", "set", melonLayoutId(Profile::kSingle, true)}});
    spit(prefs, t);
    w.p.screens = cube();
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    EXPECT_EQ(w.pref(prefs, "input_cycle_layout_ids"), melonLayoutId(Profile::kSingle, true));
    // And one set before Nano ever wrote: kept from the start.
    World u(kMelonPkg);
    t = emptyPrefs();
    prefSet(&t, {{"input_cycle_layout_ids", "set", "11111111-2222-3333-4444-555555555555"}});
    spit(u.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", t);
    ASSERT_EQ(run(u.p).ran, Ran::kWritten);
    EXPECT_EQ(u.pref(u.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml", "input_cycle_layout_ids"),
              "11111111-2222-3333-4444-555555555555");
}

TEST(DsLayoutRun, SeedlessDsWritesNudgesAndKeepsItsButtons) {
    World w(kSeedlessPkg);
    const std::string ctrl = w.p.seedlessData + "/shared_prefs/ctrl_layout.xml";
    std::string t = emptyPrefs();
    prefSet(&t, {{"dpad_x", "float", "0.1"}, {"background_uri", "string", "content://x"}});
    spit(ctrl, t);
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(ctrl, "top_scale"), "2.0");   // Auto on the Cube: Stacked Big + Little
    EXPECT_EQ(w.pref(ctrl, "dpad_x"), "0.1");
    EXPECT_EQ(w.pref(ctrl, "background_uri"), "content://x");
    const std::string cfg = w.p.seedlessData + "/shared_prefs/seedless_config.xml";
    EXPECT_EQ(w.pref(cfg, "_CurrentFx"), "sharp_bilinear");
    EXPECT_EQ(w.pref(cfg, "_DefaultLayout"), "0");
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    // SeedlessDS saves its floats its own way: still Nano's.
    t = slurp(ctrl);
    prefSet(&t, {{"top_scale", "float", "2.0000000"}});
    spit(ctrl, t);
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    // The user's nudge in Edit controls: Nano stands down.
    prefSet(&t, {{"top_scale", "float", "1.5"}});
    spit(ctrl, t);
    EXPECT_EQ(run(w.p).ran, Ran::kKept);
    EXPECT_EQ(w.pref(ctrl, "top_scale"), "1.5");
}

TEST(DsLayoutRun, SeedlessDsProfileAndPerGameFiles) {
    World w(kSeedlessPkg);
    const std::string dir = w.p.seedlessData + "/shared_prefs/";
    spit(dir + "profiles.xml", "<map>\n    <string name=\"_current\">abc</string>\n</map>\n");
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    struct stat st;
    EXPECT_EQ(stat((dir + "seedless_config__96354.xml").c_str(), &st), 0);
    EXPECT_NE(stat((dir + "seedless_config.xml").c_str(), &st), 0);
    // The game's own layout in SeedlessDS: kept, nothing written.
    World g(kSeedlessPkg);
    const std::string gdir = g.p.seedlessData + "/shared_prefs/";
    spit(gdir + seedlessPerGameName("", g.p.romPath),
         "<map>\n<boolean name=\"_HasPerGame\" value=\"true\" />\n<boolean name=\"_SingleScreen\" value=\"true\" />\n</map>\n");
    EXPECT_EQ(run(g.p).ran, Ran::kKept);
    EXPECT_EQ(g.writes, 0);
    // First run with the user's own nudges from before: kept.
    World o(kSeedlessPkg);
    std::string t = emptyPrefs();
    prefSet(&t, {{"bot_scale", "float", "0.8"}});
    spit(o.p.seedlessData + "/shared_prefs/ctrl_layout.xml", t);
    EXPECT_EQ(run(o.p).ran, Ran::kKept);
}

TEST(DsLayoutRun, SeedlessDsDualScreenIsHeldUntilT7) {
    World w(kSeedlessPkg);
    w.p.screens.mode = Mode::kDual;
    w.p.screens.main = {1920, 1080};
    w.p.screens.second = {720, 720};
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string cfg = w.p.seedlessData + "/shared_prefs/seedless_config.xml";
    EXPECT_EQ(w.pref(cfg, "_DualScreenPreset"), "0");   // both screens on the monitor
    w.p.seedlessDual = true;
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(cfg, "_DualScreenPreset"), "1");
    EXPECT_EQ(w.pref(cfg, "_ExtDisplayScreen"), "1");
    EXPECT_EQ(w.pref(w.p.seedlessData + "/shared_prefs/ctrl_layout.xml", "top_scale"), "1.0");
}

// SeedlessDS's Linux frontend (parity-17): the places Linux gives (its definition's config.home,
// 640x480 handheld) write the same files under /storage/.config/seedlessds/shared_prefs, and a
// frontend whose prefs-version is not 1.0.1's settings model is left alone, as Android leaves 1.0.4.
TEST(DsLayoutRun, SeedlessDsLinuxConfigHome) {
    World w(kSeedlessPkg);
    w.p.seedlessData = w.d / "storage/.config/seedlessds";
    mkdirs(w.p.seedlessData + "/shared_prefs");
    w.p.screens = Screens();
    w.p.screens.main = {640, 480};
    w.p.screens.panel = {640, 480};
    w.p.romPath = "/storage/1234-ABCD/roms/nds/Game One.nds";
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string cfg = w.p.seedlessData + "/shared_prefs/seedless_config.xml";
    const std::string ctrl = w.p.seedlessData + "/shared_prefs/ctrl_layout.xml";
    EXPECT_EQ(w.pref(cfg, "_CurrentFx"), "sharp_bilinear");
    EXPECT_EQ(w.pref(cfg, "_SingleScreen"), "false");
    EXPECT_EQ(w.pref(cfg, "_DefaultLayout"), "1");   // Auto on 640x480: Side by Side Big + Little, its own
    EXPECT_EQ(w.pref(cfg, "_ScreenLayout2"), "0");
    EXPECT_EQ(w.pref(ctrl, "top_scale"), "1.0");
    EXPECT_EQ(w.pref(ctrl, "bot_scale"), "1.0");
    struct stat st;
    EXPECT_NE(stat((w.d / "seedless/shared_prefs/seedless_config.xml").c_str(), &st), 0);   // not Android's folder

    World v(kSeedlessPkg);
    v.p.seedlessVersion = 115;   // 1.0.4's layout system (Q11)
    EXPECT_EQ(run(v.p).ran, Ran::kNotSetUp);
    EXPECT_EQ(v.writes, 0);
    v.p.seedlessVersion = -1;    // no prefs-version: not set up
    EXPECT_EQ(run(v.p).ran, Ran::kNotSetUp);
    EXPECT_EQ(v.writes, 0);
}

// _RotationMode is the place's: 0 where the system turns the window (Linux), so the program never turns
// the picture back out of the user's Screen Orientation. Nano's own 0 stays Nano's, a 1 from before is
// brought to 0, and a rotation picked in SeedlessDS itself is the user's: nothing is written over it.
TEST(DsLayoutRun, SeedlessDsRotationIsThePlaces) {
    World w(kSeedlessPkg);
    const std::string cfg = w.p.seedlessData + "/shared_prefs/seedless_config.xml";
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(cfg, "_RotationMode"), "1");
    w.p.seedlessRotation = 0;
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(cfg, "_RotationMode"), "0");
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    std::string t = slurp(cfg);
    prefSet(&t, {{"_RotationMode", "int", "2"}});
    spit(cfg, t);
    EXPECT_EQ(run(w.p).ran, Ran::kKept);
    EXPECT_EQ(w.pref(cfg, "_RotationMode"), "2");
}

TEST(DsLayoutRun, AzaharWritesTheIniAndTheSwapPreference) {
    World w(kAzaharPkg);
    w.p.romPath = "/sdcard/ROMs/3ds/a.3ds";
    const std::string ini = w.p.azaharUser + "/config/config.ini";
    const std::string custom = w.p.azaharUser + "/config/custom/0004000000055D00.ini";
    spit(custom, "[Layout]\nlayout_option = 3\n");
    w.pick(Console::k3ds, Item::kSwap);
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string t = slurp(ini);
    EXPECT_EQ(iniGet(t, "Layout", "layout_option"), "2");
    EXPECT_EQ(iniGet(t, "Layout", "small_screen_position"), "7");
    EXPECT_EQ(iniGet(t, "Layout", "large_screen_proportion"), "3");   // swapped on the square: 720x540 + 300x180
    EXPECT_EQ(iniGet(t, "Renderer", "graphics_api"), "2");           // Vulkan left alone
    EXPECT_FALSE(iniGet(t, "Layout", "swap_screen") == "1");
    const std::string prefs = w.p.azaharData + "/shared_prefs/org.azahar_emu.azahar_preferences.xml";
    EXPECT_EQ(w.pref(prefs, "EmulationMenuSettings_SwapScreens"), "true");
    EXPECT_EQ(slurp(custom), "[Layout]\nlayout_option = 3\n");   // the game's own file
    // Azahar saves its settings back ("3.000000"): still Nano's.
    std::string back = t;
    iniSet(&back, "Layout", "large_screen_proportion", "3.000000");
    spit(ini, back);
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    // The user picks a layout in Azahar that R3 does not go to (Hybrid, 4): Nano stands down. (One R3
    // goes to is taken as the choice: AzaharR3AndL3BecomeTheChoice.)
    iniSet(&back, "Layout", "layout_option", "4");
    spit(ini, back);
    EXPECT_EQ(run(w.p).ran, Ran::kKept);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "4");
}

// R3 (Azahar's Cycle Layout) and L3 (its Swap Screens) save what they did; at the next launch that is
// the choice in Nano, where the profile and the swap came from, and is written as Nano's.
TEST(DsLayoutRun, AzaharR3AndL3BecomeTheChoice) {
    World w(kAzaharPkg);
    w.p.romPath = "/sdcard/ROMs/3ds/a.3ds";
    const std::string ini = w.p.azaharUser + "/config/config.ini";
    const std::string prefs = w.p.azaharData + "/shared_prefs/org.azahar_emu.azahar_preferences.xml";
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layouts_to_cycle"), "1, 0, 2, 3");
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "2");   // Auto on the Cube: Stacked Big + Little
    // R3 once: Side by Side (3), as Azahar saves it.
    std::string t = slurp(ini);
    iniSet(&t, "Layout", "layout_option", "3");
    spit(ini, t);
    Result r = run(w.p);
    EXPECT_NE(r.ran, Ran::kKept);   // the keys already hold Side by Side: nothing else to write
    EXPECT_EQ(r.notes.at(0), "Azahar's Cycle Layout / Swap Screens taken as the 3DS system's choice: Side by Side");
    EXPECT_EQ(systemValue(loadChoices(w.p.choicesFile), Console::k3ds, Item::kLayout), "Side by Side");
    EXPECT_FALSE(loadChoices(w.p.choicesFile).kept.count(kAzaharPkg));
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "3");
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    // L3 once: the swap, in its preferences.
    std::string pt = slurp(prefs);
    prefSet(&pt, {{"EmulationMenuSettings_SwapScreens", "boolean", "true"}});
    spit(prefs, pt);
    EXPECT_NE(run(w.p).ran, Ran::kKept);
    EXPECT_EQ(systemValue(loadChoices(w.p.choicesFile), Console::k3ds, Item::kSwap), "On");
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "3");
    EXPECT_EQ(w.pref(prefs, "EmulationMenuSettings_SwapScreens"), "true");
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    // R3 to the big + little stop: Auto again.
    t = slurp(ini);
    iniSet(&t, "Layout", "layout_option", "2");
    spit(ini, t);
    EXPECT_NE(run(w.p).ran, Ran::kKept);
    EXPECT_EQ(systemValue(loadChoices(w.p.choicesFile), Console::k3ds, Item::kLayout), "Auto");
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "large_screen_proportion"), "3");   // swapped on the square
    // A pick in Nano since: Nano's pick wins over what R3 left.
    t = slurp(ini);
    iniSet(&t, "Layout", "layout_option", "0");
    spit(ini, t);
    w.pick(Console::k3ds, Item::kLayout);   // Auto -> Single
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "1");
    EXPECT_EQ(systemValue(loadChoices(w.p.choicesFile), Console::k3ds, Item::kLayout), "Single Screen");
    // R3 and another change in Azahar's settings at once: the user's, Nano stands down.
    t = slurp(ini);
    iniSet(&t, "Layout", "layout_option", "0");
    iniSet(&t, "Layout", "screen_gap", "20");
    spit(ini, t);
    EXPECT_EQ(run(w.p).ran, Ran::kKept);
    EXPECT_EQ(systemValue(loadChoices(w.p.choicesFile), Console::k3ds, Item::kLayout), "Single Screen");
}

// A game with its own Screen Layout in Nano: R3 in that game changes that game's choice, and L3 the
// system's swap when the game has none of its own.
TEST(DsLayoutRun, AzaharR3InAGameWithItsOwnChoice) {
    World w(kAzaharPkg);
    w.p.romPath = "/sdcard/ROMs/3ds/a.3ds";
    Choices ch;
    cycleGame(&ch, Console::k3ds, romKey(w.p.romPath), Item::kLayout);   // Auto, the game's own
    saveChoices(w.p.choicesFile, ch);
    const std::string ini = w.p.azaharUser + "/config/config.ini";
    const std::string prefs = w.p.azaharData + "/shared_prefs/org.azahar_emu.azahar_preferences.xml";
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    std::string t = slurp(ini);
    iniSet(&t, "Layout", "layout_option", "0");   // R3 twice: Single, then Stacked
    spit(ini, t);
    std::string pt = slurp(prefs);
    prefSet(&pt, {{"EmulationMenuSettings_SwapScreens", "boolean", "true"}});
    spit(prefs, pt);
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    const Choices after = loadChoices(w.p.choicesFile);
    EXPECT_EQ(gameValue(after, Console::k3ds, romKey(w.p.romPath), Item::kLayout), "Stacked");
    EXPECT_EQ(gameValue(after, Console::k3ds, romKey(w.p.romPath), Item::kSwap), "System Default");
    EXPECT_EQ(systemValue(after, Console::k3ds, Item::kLayout), "Auto");
    EXPECT_EQ(systemValue(after, Console::k3ds, Item::kSwap), "On");
    // Another game, which has none of its own: the system's choice (Auto, swapped).
    w.p.romPath = "/sdcard/ROMs/3ds/b.3ds";
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "2");
}

// A list the user set in Azahar (Settings > Layout > Layouts to cycle) stays theirs; its empty or
// default list does not count.
TEST(DsLayoutRun, AzaharOwnCycleListStays) {
    World w(kAzaharPkg);
    spit(w.p.azaharUser + "/config/config.ini", "[Layout]\nlayout_option =\nlayouts_to_cycle = 0, 1, 2, 3, 4, 5\n");
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(w.p.azaharUser + "/config/config.ini"), "Layout", "layouts_to_cycle"), "1, 0, 2, 3");
    World u(kAzaharPkg);
    spit(u.p.azaharUser + "/config/config.ini", "[Layout]\nlayout_option =\nlayouts_to_cycle = 2, 4\n");
    ASSERT_EQ(run(u.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(u.p.azaharUser + "/config/config.ini"), "Layout", "layouts_to_cycle"), "2, 4");
    // Changed after Nano's: theirs too, and no reason to stand down from the layout.
    std::string t = slurp(w.p.azaharUser + "/config/config.ini");
    iniSet(&t, "Layout", "layouts_to_cycle", "1, 3");
    spit(w.p.azaharUser + "/config/config.ini", t);
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    EXPECT_EQ(iniGet(slurp(w.p.azaharUser + "/config/config.ini"), "Layout", "layouts_to_cycle"), "1, 3");
}

TEST(DsLayoutRun, AzaharFirstRunKeepsACustomLayoutAndTheShaderOption) {
    World w(kAzaharPkg);
    spit(w.p.azaharUser + "/config/config.ini", "[Layout]\nlayout_option = 5\n");
    EXPECT_EQ(run(w.p).ran, Ran::kKept);
    World s(kAzaharPkg);
    s.p.azaharShader = true;
    ASSERT_EQ(run(s.p).ran, Ran::kWritten);
    const std::string ini = s.p.azaharUser + "/config/config.ini";
    EXPECT_EQ(iniGet(slurp(ini), "Renderer", "graphics_api"), "1");
    EXPECT_EQ(iniGet(slurp(ini), "Renderer", "pp_shader_name"), "thimsy-sharp-bilinear");
    EXPECT_EQ(slurp(s.p.azaharUser + "/shaders/thimsy-sharp-bilinear.glsl"), "void main() {}\n");
    s.p.azaharShader = false;   // off again: Vulkan back
    ASSERT_EQ(run(s.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Renderer", "graphics_api"), "2");
}

// Azahar's settings screen saves every setting it knows when the user leaves it: on/off as
// true/false, decimals as 3.0. Still Nano's, whatever else the user changed there.
TEST(DsLayoutRun, AzaharSettingsScreenRewriteIsStillNanos) {
    World w(kAzaharPkg);
    w.p.screens.mode = Mode::kDual;
    w.p.screens.main = {1920, 1080};
    w.p.screens.second = {720, 720};
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string ini = w.p.azaharUser + "/config/config.ini";
    std::string t = slurp(ini);
    for (const char* k : {"upright_screen", "enable_secondary_display"}) {
        const std::string v = iniGet(t, "Layout", k);
        iniSet(&t, "Layout", k, v == "true" ? "1" : v == "false" ? "0" : v);   // the other spelling
    }
    iniSet(&t, "Layout", "screen_gap", "0");
    iniSet(&t, "Renderer", "use_integer_scaling", "0");
    iniSet(&t, "Audio", "volume", "0.5");   // what the user changed
    spit(ini, t);
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    // And the same on one screen, with the proportion as 3.0.
    World h(kAzaharPkg);
    h.p.screens.mode = Mode::kDocked;
    h.p.screens.main = {1920, 1080};
    ASSERT_EQ(run(h.p).ran, Ran::kWritten);
    t = slurp(h.p.azaharUser + "/config/config.ini");
    iniSet(&t, "Layout", "large_screen_proportion", "3.0");
    iniSet(&t, "Layout", "upright_screen", "false");
    iniSet(&t, "Renderer", "use_integer_scaling", "false");
    spit(h.p.azaharUser + "/config/config.ini", t);
    EXPECT_EQ(run(h.p).ran, Ran::kUnchanged);
}

// Dual Screen with the panel as the main screen: Auto is resolved for the panel (the screen the game
// returns to at an undock), not the monitor beside it.
TEST(DsLayoutRun, DualWithThePanelAsTheMainScreen) {
    World w(kAzaharPkg);
    w.p.screens.mode = Mode::kDual;
    w.p.screens.panelMain = true;
    w.p.screens.main = {720, 720};
    w.p.screens.second = {1920, 1080};
    const Result r = run(w.p);
    ASSERT_EQ(r.ran, Ran::kWritten);
    EXPECT_EQ(r.geometry.profile, Profile::kStackedBL);
    EXPECT_EQ(iniGet(slurp(w.p.azaharUser + "/config/config.ini"), "Layout", "secondary_display_layout"), "4");
    // SeedlessDS held until T7: both screens on display 0, here the panel.
    World s(kSeedlessPkg);
    s.p.screens = w.p.screens;
    const Result rs = run(s.p);
    ASSERT_EQ(rs.ran, Ran::kWritten);
    EXPECT_EQ(s.pref(s.p.seedlessData + "/shared_prefs/ctrl_layout.xml", "top_scale"), "2.0");   // the Cube's stacked
    bool noted = false;
    for (const auto& n : rs.notes) noted = noted || n.find("display 0 (the panel)") != std::string::npos;
    EXPECT_TRUE(noted);
}

// Two built-in screens (AYN Thor class): one console screen per screen, not the picture twice.
TEST(DsLayoutRun, TwoBuiltInScreensAreDualScreen) {
    World w(kAzaharPkg);
    w.p.screens.mode = Mode::kDual;
    w.p.screens.secondBuiltIn = true;
    w.p.screens.main = w.p.screens.panel = {1920, 1080};
    w.p.screens.second = {1240, 1080};
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string t = slurp(w.p.azaharUser + "/config/config.ini");
    EXPECT_EQ(iniGet(t, "Layout", "layout_option"), "1");
    EXPECT_EQ(iniGet(t, "Layout", "enable_secondary_display"), "true");
    EXPECT_EQ(iniGet(t, "Layout", "secondary_display_layout"), "4");
}

// A card shared with another device (or an older card copy that won the sync) brings Nano's layout for
// another screen size: still Nano's, rewritten for this screen, not "changed in the app".
TEST(DsLayoutRun, ACardCopyFromAnotherScreenSizeIsStillNanos) {
    // SeedlessDS: written on the Cube, then the card brings the 1080p device's files.
    World w(kSeedlessPkg);
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string ctrl = w.p.seedlessData + "/shared_prefs/ctrl_layout.xml";
    const std::string cube = slurp(ctrl);
    World o(kSeedlessPkg);
    o.p.screens.mode = Mode::kHandheld;
    o.p.screens.main = o.p.screens.panel = {1920, 1080};
    ASSERT_EQ(run(o.p).ran, Ran::kWritten);
    spit(ctrl, slurp(o.p.seedlessData + "/shared_prefs/ctrl_layout.xml"));
    spit(w.p.seedlessData + "/shared_prefs/seedless_config.xml", slurp(o.p.seedlessData + "/shared_prefs/seedless_config.xml"));
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(slurp(ctrl), cube);
    EXPECT_FALSE(loadChoices(w.p.choicesFile).kept.count(kSeedlessPkg));
    // First run on this device with the other device's files: Nano's too.
    World f(kSeedlessPkg);
    spit(f.p.seedlessData + "/shared_prefs/ctrl_layout.xml", slurp(o.p.seedlessData + "/shared_prefs/ctrl_layout.xml"));
    EXPECT_EQ(run(f.p).ran, Ran::kWritten);
    EXPECT_EQ(f.pref(f.p.seedlessData + "/shared_prefs/ctrl_layout.xml", "top_scale"), "2.0");
    // Azahar: the 16:9 proportion on the Cube.
    World a(kAzaharPkg);
    ASSERT_EQ(run(a.p).ran, Ran::kWritten);
    const std::string ini = a.p.azaharUser + "/config/config.ini";
    std::string t = slurp(ini);
    const std::string cubeP = iniGet(t, "Layout", "large_screen_proportion");
    iniSet(&t, "Layout", "small_screen_position", "1");
    iniSet(&t, "Layout", "large_screen_proportion", "3");
    spit(ini, t);
    EXPECT_EQ(run(a.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "large_screen_proportion"), cubeP);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "small_screen_position"), "7");
    // WatermelonDS: the other device's Thimsy layouts (no 720x720 variant) are Nano's, not "edited".
    World m(kMelonPkg);
    Screens rg556;
    rg556.main = rg556.panel = {1920, 1080};
    std::string file = "[";
    for (Profile p : {Profile::kAuto, Profile::kStackedBL})
        file += (file.size() > 1 ? "," : "") + njson::serialize(melonLayout(Console::kDs, p, false, melonSizes(rg556)), false);
    spit(m.p.melonData + "/files/layouts.json", file + "]");
    const Result rm = run(m.p);
    EXPECT_EQ(rm.ran, Ran::kWritten);
    for (const auto& n : rm.notes) EXPECT_EQ(n.find("was edited in the app"), std::string::npos) << n;
    EXPECT_NE(slurp(m.p.melonData + "/files/layouts.json").find("\"x\":720,\"y\":720"), std::string::npos);
    // But a value no size gives is the user's: Nano stands down.
    t = slurp(ini);
    iniSet(&t, "Layout", "large_screen_proportion", "2.5");
    spit(ini, t);
    EXPECT_EQ(run(a.p).ran, Ran::kKept);
}

// SeedlessDS's own layout setting from before Nano wrote (Q13): kept. Build 43's side by side (1) and
// the default (0) are not the user's.
TEST(DsLayoutRun, SeedlessDsFirstRunKeepsItsOwnLayoutSetting) {
    for (const auto& kv : std::vector<std::pair<Pref, Ran>>{{{"_DefaultLayout", "int", "2"}, Ran::kKept},
                                                            {{"_SingleScreen", "boolean", "true"}, Ran::kKept},
                                                            {{"_ScreenSwap", "boolean", "true"}, Ran::kKept},
                                                            {{"_DualScreenPreset", "int", "1"}, Ran::kKept},
                                                            {{"_DefaultLayout", "int", "1"}, Ran::kWritten},
                                                            {{"_DefaultLayout", "int", "0"}, Ran::kWritten}}) {
        SCOPED_TRACE(kv.first.name + "=" + kv.first.value);
        World w(kSeedlessPkg);
        std::string t = emptyPrefs();
        prefSet(&t, {kv.first, {"_ScreenLayout2", "int", "2"}});
        spit(w.p.seedlessData + "/shared_prefs/seedless_config.xml", t);
        EXPECT_EQ(run(w.p).ran, kv.second);
    }
}

namespace {
struct Seedless : World {
    std::string cfg, ctrl;
    explicit Seedless(Size s) : World(kSeedlessPkg) {
        p.screens = Screens();
        p.screens.main = p.screens.panel = s;
        cfg = p.seedlessData + "/shared_prefs/seedless_config.xml";
        ctrl = p.seedlessData + "/shared_prefs/ctrl_layout.xml";
    }
    void choose(Profile pr, bool swap) {
        Choices c;
        Choice& e = c.systems[systemKey(Console::kDs)];
        e.hasProfile = e.hasSwap = true;
        e.profile = pr;
        e.swap = swap;
        saveChoices(p.choicesFile, c);
    }
    // The two files as Nano wrote them before CU-DS-SIDE-DEFAULT for a screen of `s`. saved: the app has
    // saved its settings since, with every key it knows.
    void before(Profile pr, bool swap, Size s, bool saved) {
        const Geometry g = layout(Console::kDs, pr == Profile::kAuto ? autoProfileBefore(Console::kDs, swap, s.w, s.h) : pr,
                                  swap, s.w, s.h);
        std::string t = emptyPrefs();
        prefSet(&t, seedlessConfig(g, Mode::kHandheld, swap, 1, true));
        if (saved) prefSet(&t, {{"_ScreenLayout2", "int", "2"}, {"_Volume", "int", "7"}});
        spit(cfg, t);
        t = emptyPrefs();
        prefSet(&t, seedlessCtrl(seedlessNudges(g, s.w, s.h, true)));
        spit(ctrl, t);
    }
    // What this launch would have recorded for the files as they are.
    void record() {
        for (const std::string& f : {cfg, ctrl}) {
            nanoowned::FileRecord r;
            r.file = f;
            r.owner = kOwner;
            const std::string t = slurp(f);
            for (const auto& pr : f == cfg ? seedlessConfig(Geometry(), Mode::kHandheld, false, 1, true)
                                           : seedlessCtrl(SeedlessNudges())) {
                r.keys.push_back(pr.name);
                prefGet(t, pr.name, &r.values[pr.name]);
            }
            r.keys.push_back("ds:picked");
            r.values["ds:picked"] = "0";
            r.sha256 = nanoowned::sha256Hex(t);
            nanoowned::recordFile(p.sidecar, r);
        }
    }
    // The app's files hold what Nano writes now.
    void expectNow(Profile pr, bool swap) {
        const Size s = p.screens.main;
        const Geometry g = layout(Console::kDs, pr, swap, s.w, s.h);
        for (const auto& k : seedlessConfig(g, Mode::kHandheld, swap)) EXPECT_EQ(pref(cfg, k.name), k.value) << k.name;
        for (const auto& k : seedlessCtrl(seedlessNudges(g, s.w, s.h)))
            EXPECT_NEAR(strtod(pref(ctrl, k.name).c_str(), nullptr), strtod(k.value.c_str(), nullptr), 1e-4) << k.name;
    }
};
}  // namespace

// CU-DS-SIDE-DEFAULT: the files Nano wrote with the formula before (every profile over layout 0 with moves,
// Auto stacked on 4:3) are Nano's still, on this device (recorded) and from another device's card (nothing
// recorded, or this device's own record), as the app saved them too. They become the new form.
TEST(DsLayoutRun, SeedlessDsFilesFromBeforeAreStillNanos) {
    for (Size here : {Size{640, 480}, Size{720, 720}})
        for (Size from : {Size{640, 480}, Size{720, 720}, Size{1620, 1080}})
            for (Profile pr : {Profile::kAuto, Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide,
                               Profile::kSideBL})
                for (bool swap : {false, true})
                    for (int how = 0; how < 3; how++) {
                        SCOPED_TRACE(std::string(profileId(pr)) + (swap ? " swap " : " ") + std::to_string(from.w) + " on "
                                     + std::to_string(here.w) + " how " + std::to_string(how));
                        Seedless w(here);
                        w.choose(pr, swap);
                        if (how == 2) ASSERT_EQ(run(w.p).ran, Ran::kWritten);   // the new form, then the card's files
                        w.before(pr, swap, from, true);
                        if (how == 1) w.record();
                        const Result r = run(w.p);
                        EXPECT_NE(r.ran, Ran::kKept) << (r.notes.empty() ? "" : r.notes[0]);
                        w.expectNow(pr, swap);
                        EXPECT_FALSE(loadChoices(w.p.choicesFile).kept.count(kSeedlessPkg));
                        EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
                    }
}

// What L3 and R3 left in SeedlessDS is the user's until a pick in Nano, for each layout they work in: it
// never reads like Nano's own files for another layout or size. In one screen R3
// changes nothing.
TEST(DsLayoutRun, SeedlessDsL3AndR3StayUntilAPick) {
    for (Size s : {Size{640, 480}, Size{720, 720}, Size{1920, 1080}, Size{480, 800}})
        for (Profile pr : {Profile::kAuto, Profile::kSingle, Profile::kSide, Profile::kSideBL})
            for (bool swap : {false, true})
                for (int key : {3, 5, 8}) {   // L3, R3, both
                    if (seedlessMoved(layout(Console::kDs, pr, swap, s.w, s.h).profile)) continue;
                    SCOPED_TRACE(std::string(profileId(pr)) + (swap ? " swap " : " ") + std::to_string(s.w) + "x"
                                 + std::to_string(s.h) + " key " + std::to_string(key));
                    Seedless w(s);
                    w.choose(pr, swap);
                    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
                    std::string t = slurp(w.cfg);
                    if (key != 5) prefSet(&t, {{"_ScreenSwap", "boolean", swap ? "false" : "true"}});
                    if (key != 3)
                        prefSet(&t, {{"_DefaultLayout", "int", w.pref(w.cfg, "_ScreenLayout2")},
                                     {"_ScreenLayout2", "int", w.pref(w.cfg, "_DefaultLayout")}});
                    spit(w.cfg, t);
                    if (pr == Profile::kSingle && key == 5) {
                        EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
                        continue;
                    }
                    EXPECT_EQ(run(w.p).ran, Ran::kKept);
                    EXPECT_EQ(slurp(w.cfg), t);
                    EXPECT_EQ(run(w.p).ran, Ran::kKept);
                    // A pick in Nano: the profile picked, as Nano writes it.
                    Choices c = loadChoices(w.p.choicesFile);
                    cycleSystem(&c, Console::kDs, Item::kSwap);
                    saveChoices(w.p.choicesFile, c);
                    EXPECT_NE(run(w.p).ran, Ran::kKept);   // unchanged where L3 had already done the same
                    w.expectNow(pr, !swap);
                }
}

// The user resets the moved screens in SeedlessDS's Edit controls and saves: no moves, as beside Nano's own
// layouts for another screen, but its settings are still the moved layout's. Theirs until a pick in Nano.
// (Reset alone clears the file.) With a card's settings of the same layout the same file is Nano's.
TEST(DsLayoutRun, SeedlessDsMovesResetInTheAppStay) {
    for (Profile pr : {Profile::kAuto, Profile::kStacked, Profile::kStackedBL})
        for (bool swap : {false, true})
            for (bool saved : {false, true}) {
                SCOPED_TRACE(std::string(profileId(pr)) + (swap ? " swap" : "") + (saved ? " saved" : ""));
                Seedless w({720, 720});
                w.choose(pr, swap);
                ASSERT_EQ(run(w.p).ran, Ran::kWritten);
                std::string t = emptyPrefs();
                if (saved) prefSet(&t, seedlessCtrl(SeedlessNudges()));
                spit(w.ctrl, t);
                EXPECT_EQ(run(w.p).ran, Ran::kKept);
                EXPECT_EQ(slurp(w.ctrl), t);
            }
    // The RG ARC-D's two files on the Cube: Nano's, and stacked again.
    for (bool swap : {false, true}) {
        Seedless w({720, 720});
        w.choose(Profile::kAuto, swap);
        ASSERT_EQ(run(w.p).ran, Ran::kWritten);
        const Geometry g = layout(Console::kDs, Profile::kAuto, swap, 640, 480);
        std::string t = slurp(w.cfg), c = slurp(w.ctrl);
        prefSet(&t, seedlessConfig(g, Mode::kHandheld, swap));
        prefSet(&c, seedlessCtrl(SeedlessNudges()));
        spit(w.cfg, t);
        spit(w.ctrl, c);
        EXPECT_EQ(run(w.p).ran, Ran::kWritten);
        w.expectNow(Profile::kAuto, swap);
    }
}

// From one of the app's own layouts to a stacked one and back, as docking the Cube does: the moves come and
// go with it, and the app's own swap is never left on beside them.
TEST(DsLayoutRun, SeedlessDsBetweenItsOwnAndTheMovedLayouts) {
    for (bool swap : {false, true}) {
        Seedless w({720, 720});
        w.choose(Profile::kAuto, swap);
        for (Size s : {Size{720, 720}, Size{1920, 1080}, Size{720, 720}, Size{640, 480}}) {
            SCOPED_TRACE(std::to_string(s.w) + (swap ? " swap" : ""));
            w.p.screens.main = s;
            ASSERT_EQ(run(w.p).ran, Ran::kWritten);
            w.expectNow(Profile::kAuto, swap);
            const bool moved = s.w == 720;
            EXPECT_EQ(w.pref(w.ctrl, "top_scale") + w.pref(w.ctrl, "bot_scale") == "1.01.0", !moved);
            EXPECT_EQ(w.pref(w.cfg, "_ScreenSwap"), swap && !moved ? "true" : "false");
        }
    }
}

// Azahar with Nano's Auto from before (4:3 stacked, 3:2 stacked), recorded here or brought by a card: still
// Nano's, and side by side now.
TEST(DsLayoutRun, AzaharAutoFromBeforeIsStillNanos) {
    for (Size s : {Size{640, 480}, Size{960, 640}, Size{1620, 1080}})
        for (bool swap : {false, true}) {
            // Swapped (the narrower touch screen first), 3:2 was side by side already.
            if (swap && s.w != 640) continue;
            for (bool recorded : {false, true}) {
                SCOPED_TRACE(std::to_string(s.w) + (swap ? " swap" : "") + (recorded ? " recorded" : ""));
                World w(kAzaharPkg);
                w.p.screens = Screens();
                w.p.screens.main = w.p.screens.panel = s;
                if (swap) w.pick(Console::k3ds, Item::kSwap);
                const std::string ini = w.p.azaharUser + "/config/config.ini";
                ASSERT_EQ(run(w.p).ran, Ran::kWritten);
                const std::string now = slurp(ini);
                EXPECT_EQ(iniGet(now, "Layout", "small_screen_position"), "1");
                const Geometry g = layout(Console::k3ds, autoProfileBefore(Console::k3ds, swap, s.w, s.h), swap, s.w, s.h);
                ASSERT_EQ(g.profile, Profile::kStackedBL);
                std::string old = now;
                for (const auto& k : azaharPlan(g, Mode::kHandheld, s.w, s.h).ini) iniSet(&old, k.section, k.key, k.value);
                ASSERT_NE(old, now);
                spit(ini, old);
                if (recorded) {   // as the Nano before wrote it
                    nanoowned::FileRecord r;
                    ASSERT_TRUE(nanoowned::fileRecord(w.p.sidecar, ini, &r));
                    for (const auto& k : azaharPlan(g, Mode::kHandheld, s.w, s.h).ini)
                        r.values[k.section + "/" + k.key] = k.value;
                    r.sha256 = nanoowned::sha256Hex(old);
                    ASSERT_TRUE(nanoowned::recordFile(w.p.sidecar, r));
                }
                EXPECT_EQ(run(w.p).ran, Ran::kWritten);
                EXPECT_EQ(slurp(ini), now);
                EXPECT_EQ(systemValue(loadChoices(w.p.choicesFile), Console::k3ds, Item::kLayout), "Auto");
            }
        }
}

TEST(DsLayoutRun, SeedlessDsOtherVersionsAreLeftAlone) {
    World w(kSeedlessPkg);
    for (long long v : {-1LL, 110LL, 115LL}) {
        w.p.seedlessVersion = v;
        EXPECT_EQ(run(w.p).ran, Ran::kNotSetUp);
    }
    EXPECT_EQ(w.writes, 0);
}

TEST(DsLayoutRun, NotADsApp) {
    World w("org.ppsspp.ppsspp");
    EXPECT_EQ(run(w.p).ran, Ran::kNotDs);
    EXPECT_EQ(w.writes, 0);
}

// ---- review53 (dslayout53-8): what the review found

// An unrelated pick in Nano (the DS system, another 3DS game) between R3/L3 and the next launch: what R3
// and L3 left is still taken as the choice. A pick of this game's or the 3DS system's choice wins.
TEST(DsLayoutRun, AzaharR3AndL3AfterAnUnrelatedPick) {
    for (int unrelated = 0; unrelated < 2; unrelated++) {
        SCOPED_TRACE(unrelated ? "another 3DS game" : "the DS system");
        World w(kAzaharPkg);
        w.p.romPath = "/sdcard/ROMs/3ds/a.3ds";
        const std::string ini = w.p.azaharUser + "/config/config.ini";
        const std::string prefs = w.p.azaharData + "/shared_prefs/org.azahar_emu.azahar_preferences.xml";
        ASSERT_EQ(run(w.p).ran, Ran::kWritten);
        // R3 once (Side by Side), then the pick elsewhere in Nano.
        std::string t = slurp(ini);
        iniSet(&t, "Layout", "layout_option", "3");
        spit(ini, t);
        Choices ch = loadChoices(w.p.choicesFile);
        if (unrelated) cycleGame(&ch, Console::k3ds, romKey("/sdcard/ROMs/3ds/b.3ds"), Item::kLayout);
        else cycleSystem(&ch, Console::kDs, Item::kLayout);
        saveChoices(w.p.choicesFile, ch);
        Result r = run(w.p);
        EXPECT_NE(r.ran, Ran::kKept);
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ(r.notes.at(0), "Azahar's Cycle Layout / Swap Screens taken as the 3DS system's choice: Side by Side");
        EXPECT_EQ(systemValue(loadChoices(w.p.choicesFile), Console::k3ds, Item::kLayout), "Side by Side");
        EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "3");
        // L3 once, then again a pick elsewhere: the swap is taken too.
        std::string pt = slurp(prefs);
        prefSet(&pt, {{"EmulationMenuSettings_SwapScreens", "boolean", "true"}});
        spit(prefs, pt);
        ch = loadChoices(w.p.choicesFile);
        if (unrelated) cycleGame(&ch, Console::k3ds, romKey("/sdcard/ROMs/3ds/b.3ds"), Item::kSwap);
        else cycleSystem(&ch, Console::kDs, Item::kSwap);
        saveChoices(w.p.choicesFile, ch);
        EXPECT_NE(run(w.p).ran, Ran::kKept);
        EXPECT_EQ(systemValue(loadChoices(w.p.choicesFile), Console::k3ds, Item::kSwap), "On");
        EXPECT_EQ(w.pref(prefs, "EmulationMenuSettings_SwapScreens"), "true");
        EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    }
    // This game's own pick in Nano since: Nano's wins (the game's Auto, not R3's Side by Side).
    World g(kAzaharPkg);
    g.p.romPath = "/sdcard/ROMs/3ds/a.3ds";
    const std::string ini = g.p.azaharUser + "/config/config.ini";
    ASSERT_EQ(run(g.p).ran, Ran::kWritten);
    std::string t = slurp(ini);
    iniSet(&t, "Layout", "layout_option", "3");
    spit(ini, t);
    Choices ch = loadChoices(g.p.choicesFile);
    cycleGame(&ch, Console::k3ds, romKey(g.p.romPath), Item::kLayout);   // System Default -> Auto
    saveChoices(g.p.choicesFile, ch);
    EXPECT_EQ(run(g.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "2");
    EXPECT_EQ(gameValue(loadChoices(g.p.choicesFile), Console::k3ds, romKey(g.p.romPath), Item::kLayout), "Auto");
}

// R3's Large Screen keys beside another profile: Azahar's defaults are replaced; a position or proportion
// the user set in Azahar stays theirs (and stands nothing down); Nano's own big + little values from an
// earlier big + little profile are Nano's.
TEST(DsLayoutRun, AzaharLargeScreenKeysBesideAreTheUsersOnceSet) {
    World w(kAzaharPkg);
    const std::string ini = w.p.azaharUser + "/config/config.ini";
    spit(ini, "[Layout]\nlayout_option =\nsmall_screen_position = 2\nlarge_screen_proportion = 4.000000\n");
    Choices ch;
    cycleSystem(&ch, Console::k3ds, Item::kLayout);   // Auto -> Single
    saveChoices(w.p.choicesFile, ch);
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layout_option"), "1");
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "small_screen_position"), "7");
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "large_screen_proportion"), "1.5");
    // The user sets their own proportion in Azahar while on Single: kept, Nano does not stand down.
    std::string t = slurp(ini);
    iniSet(&t, "Layout", "large_screen_proportion", "2.25");
    spit(ini, t);
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "large_screen_proportion"), "2.25");
    // An install where the user set one before Nano ever wrote: kept from the start.
    World u(kAzaharPkg);
    spit(u.p.azaharUser + "/config/config.ini", "[Layout]\nlayout_option = 1\nlarge_screen_proportion = 2.5\n");
    saveChoices(u.p.choicesFile, ch);
    ASSERT_EQ(run(u.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(u.p.azaharUser + "/config/config.ini"), "Layout", "large_screen_proportion"), "2.5");
    // A big + little profile first (its own keys), then Single: Nano's earlier values are not the user's.
    World b(kAzaharPkg);
    const std::string bini = b.p.azaharUser + "/config/config.ini";
    b.p.screens.mode = Mode::kDocked;
    b.p.screens.main = {1920, 1080};
    ASSERT_EQ(run(b.p).ran, Ran::kWritten);   // Auto at 1080p: Side by Side Big + Little
    EXPECT_EQ(iniGet(slurp(bini), "Layout", "small_screen_position"), "1");
    b.p.screens = cube();
    b.pick(Console::k3ds, Item::kLayout);   // Auto -> Single
    ASSERT_EQ(run(b.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(bini), "Layout", "layout_option"), "1");
    EXPECT_EQ(iniGet(slurp(bini), "Layout", "small_screen_position"), "7");   // the Cube's Auto: below
    EXPECT_EQ(iniGet(slurp(bini), "Layout", "large_screen_proportion"), "1.5");
    // And back to a big + little profile: its own keys written, nothing put back over them.
    b.pick(Console::k3ds, Item::kLayout);   // Single -> Stacked
    b.pick(Console::k3ds, Item::kLayout);   // Stacked -> Stacked Big + Little
    ASSERT_EQ(run(b.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(bini), "Layout", "layout_option"), "2");
    EXPECT_EQ(iniGet(slurp(bini), "Layout", "small_screen_position"), "7");
    EXPECT_EQ(iniGet(slurp(bini), "Layout", "large_screen_proportion"), "1.5");
    EXPECT_EQ(run(b.p).ran, Ran::kUnchanged);
}

TEST(DsLayoutMelon, ThimsyIdsGiveTheirProfile) {
    for (Profile pr : {Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide, Profile::kSideBL,
                       Profile::kAuto})
        for (bool sw : {false, true}) {
            Profile got;
            bool gotSwap = !sw;
            ASSERT_TRUE(melonIdProfile(melonLayoutId(pr, sw), &got, &gotSwap));
            EXPECT_EQ(got, pr);
            EXPECT_EQ(gotSwap, sw);
        }
    Profile got;
    bool sw;
    EXPECT_FALSE(melonIdProfile(kMelonDefaultId, &got, &sw));
    EXPECT_FALSE(melonIdProfile(kMelonNoCycleId, &got, &sw));
}

// WatermelonDS's rom_data.json: the game's entry by its document uri (internal storage, the SD card, a
// file:// uri), else by its file name when only one game has it.
TEST(DsLayoutMelon, TheGamesOwnLayoutInRomData) {
    const std::string side = melonLayoutId(Profile::kSide, true);
    auto entry = [](const std::string& name, const std::string& uri, const std::string& layout) {
        return "{\"name\":\"x\",\"fileName\":\"" + name + "\",\"uri\":\"" + uri + "\",\"config\":{\"runtimeConsoleType\":"
               "\"DEFAULT\"" + (layout.empty() ? std::string() : ",\"layoutId\":\"" + layout + "\"") + "}}";
    };
    const std::string text = "[" +
        entry("Game One.nds",
              "content://com.android.externalstorage.documents/tree/primary%3AROMs%2Fnds/document/primary%3AROMs%2Fnds%2FGame%20One.nds",
              side) + "," +
        entry("Game One.nds",
              "content://com.android.externalstorage.documents/tree/1234-ABCD%3ARoms/document/1234-ABCD%3ARoms%2Fnds%2FGame%20One.nds",
              "") + "," +
        entry("Two.nds", "file:///sdcard/Other/Two.nds", "11111111-2222-3333-4444-555555555555") + "," +
        entry("Three.nds", "content://com.example.provider/x/Three.nds", side) + "]";
    std::string id;
    ASSERT_TRUE(melonGameLayout(text, "/data/media/0/ROMs/nds/Game One.nds", &id));
    EXPECT_EQ(id, side);
    ASSERT_TRUE(melonGameLayout(text, "/storage/1234-ABCD/Roms/nds/Game One.nds", &id));
    EXPECT_EQ(id, "");   // listed, none of its own
    ASSERT_TRUE(melonGameLayout(text, "/storage/emulated/0/Other/Two.nds", &id));
    EXPECT_EQ(id, "11111111-2222-3333-4444-555555555555");
    // Not a uri Nano can read: the only game with that file name.
    ASSERT_TRUE(melonGameLayout(text, "/sdcard/Elsewhere/Three.nds", &id));
    EXPECT_EQ(id, side);
    // Two games with the name, neither at this path: not known.
    EXPECT_FALSE(melonGameLayout(text, "/sdcard/Elsewhere/Game One.nds", &id));
    EXPECT_FALSE(melonGameLayout(text, "/sdcard/ROMs/nds/Four.nds", &id));
    EXPECT_FALSE(melonGameLayout("{broken", "/sdcard/ROMs/nds/Four.nds", &id));
}

// R3 in WatermelonDS saves the game's own layout: at the next launch Nano records it, and the menu shows
// it ("Set in WatermelonDS (Side by Side)"); "Use global layout" in WatermelonDS clears it again.
TEST(DsLayoutRun, WatermelonDsGameLayoutIsShown) {
    World w(kMelonPkg);   // Game One, on internal storage
    const std::string romData = w.p.melonData + "/files/rom_data.json";
    const std::string uri =
        "content://com.android.externalstorage.documents/tree/primary%3AROMs/document/primary%3AROMs%2Fnds%2FGame%20One.nds";
    auto file = [&](const std::string& layout) {
        return "[{\"fileName\":\"Game One.nds\",\"uri\":\"" + uri + "\",\"config\":{" +
               (layout.empty() ? std::string("\"layoutId\":null") : "\"layoutId\":\"" + layout + "\"") + "}}]";
    };
    spit(romData, file(""));
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    const std::string key = romKey(w.p.romPath);
    std::string v;
    EXPECT_FALSE(melonGameValue(loadChoices(w.p.choicesFile), key, Item::kLayout, &v));
    // R3 during the game: WatermelonDS saved Side by Side (Swapped) as the game's own.
    spit(romData, file(melonLayoutId(Profile::kSide, true)));
    Result r = run(w.p);
    EXPECT_EQ(r.ran, Ran::kUnchanged);   // Nano's choice itself is written as before
    bool noted = false;
    for (const auto& n : r.notes) noted = noted || n.find("its own layout in WatermelonDS") != std::string::npos;
    EXPECT_TRUE(noted);
    Choices c = loadChoices(w.p.choicesFile);
    ASSERT_TRUE(melonGameValue(c, key, Item::kLayout, &v));
    EXPECT_EQ(v, "Side by Side");
    ASSERT_TRUE(melonGameValue(c, key, Item::kSwap, &v));
    EXPECT_EQ(v, "On");
    // Kept across a save and load of the choices.
    Choices back;
    ASSERT_TRUE(parseChoices(choicesText(c), &back));
    EXPECT_EQ(back.melonGames, c.melonGames);
    // A layout of the user's own: "Emulator's Own".
    spit(romData, file("11111111-2222-3333-4444-555555555555"));
    run(w.p);
    ASSERT_TRUE(melonGameValue(loadChoices(w.p.choicesFile), key, Item::kLayout, &v));
    EXPECT_EQ(v, "Emulator's Own");
    // "Use global layout": gone again.
    spit(romData, file(""));
    run(w.p);
    EXPECT_FALSE(melonGameValue(loadChoices(w.p.choicesFile), key, Item::kLayout, &v));
    EXPECT_TRUE(loadChoices(w.p.choicesFile).melonGames.empty());
}

// ---- PR 160's review: files Nano cannot read, a change that stays the user's, names on disk

// The names other files hold (WatermelonDS's preferences and layouts.json, Nano's choice file and its
// ownership records): written out here, since another name would lose every choice and layout on a device.
TEST(DsLayoutChoices, TheNamesOnDiskStay) {
    const struct { Profile p; const char* id; const char* melon; const char* swapped; } kNames[] = {
        {Profile::kSingle, "single", "7468696d-7379-4473-9000-000000000001", "7468696d-7379-4473-9000-000000000011"},
        {Profile::kStacked, "stacked", "7468696d-7379-4473-9000-000000000002", "7468696d-7379-4473-9000-000000000012"},
        {Profile::kStackedBL, "stacked_bl", "7468696d-7379-4473-9000-000000000003", "7468696d-7379-4473-9000-000000000013"},
        {Profile::kSide, "side", "7468696d-7379-4473-9000-000000000004", "7468696d-7379-4473-9000-000000000014"},
        {Profile::kSideBL, "side_bl", "7468696d-7379-4473-9000-000000000005", "7468696d-7379-4473-9000-000000000015"},
        {Profile::kAuto, "auto", "7468696d-7379-4473-9000-000000000006", "7468696d-7379-4473-9000-000000000016"}};
    for (const auto& n : kNames) {
        EXPECT_STREQ(profileId(n.p), n.id);
        EXPECT_EQ(melonLayoutId(n.p, false), n.melon);
        EXPECT_EQ(melonLayoutId(n.p, true), n.swapped);
    }
    EXPECT_STREQ(profileId(Profile::kOwn), "own");
    Choices c;
    ASSERT_TRUE(parseChoices(
        "{\"version\":1,\"counter\":3,\"systems\":{\"nds\":{\"layout\":\"stacked_bl\",\"swap\":true,\"picked\":3}},"
        "\"games\":{\"/sdcard/a.nds\":{\"layout\":\"side\",\"picked\":2}},\"kept\":[\"org.azahar_emu.azahar\"],"
        "\"watermelonGames\":{\"/sdcard/b.nds\":\"7468696d-7379-4473-9000-000000000014\"}}", &c));
    EXPECT_EQ(c.counter, 3);
    EXPECT_EQ(resolve(c, Console::kDs, "").profile, Profile::kStackedBL);
    EXPECT_TRUE(resolve(c, Console::kDs, "").swap);
    EXPECT_EQ(resolve(c, Console::kDs, "/sdcard/a.nds").profile, Profile::kSide);
    EXPECT_EQ(c.kept.count(kAzaharPkg), 1u);
    EXPECT_EQ(c.melonGames["/sdcard/b.nds"], melonLayoutId(Profile::kSide, true));
}

// A pick is always newer than every pick in the file, whatever its counter says; a number that is no
// count of picks is none.
TEST(DsLayoutChoices, ThePickCounterNeverFallsBehind) {
    Choices c;
    ASSERT_TRUE(parseChoices("{\"counter\":1,\"games\":{\"/sdcard/a.nds\":{\"layout\":\"side\",\"picked\":9}}}", &c));
    EXPECT_EQ(c.counter, 9);
    cycleSystem(&c, Console::kDs, Item::kLayout);
    EXPECT_EQ(resolve(c, Console::kDs, "/sdcard/a.nds").picked, 10);
    for (const char* odd : {"1e100", "-1e100", "-3", "\"7\""}) {
        SCOPED_TRACE(odd);
        ASSERT_TRUE(parseChoices(std::string("{\"systems\":{\"nds\":{\"layout\":\"side\",\"picked\":") + odd + "}}}", &c));
        EXPECT_EQ(resolve(c, Console::kDs, "").picked, 0);
        EXPECT_EQ(c.counter, 0);
    }
}

// Every size the test knows is one Nano recognises its own layouts at (a card from another device).
TEST(DsLayoutGeometry, EveryDeviceSizeIsKnown) {
    const std::vector<Size> known = knownSizes();
    for (Size s : kSizes)
        EXPECT_NE(std::find(known.begin(), known.end(), s), known.end()) << s.w << "x" << s.h;
}

// A choice file that is there but not readable as one: nothing is written, and nothing is saved over it.
// The next pick in Nano makes a new one.
TEST(DsLayoutRun, ABrokenChoiceFileIsLeftAlone) {
    World w(kSeedlessPkg);
    spit(w.p.choicesFile, "{\"systems\":{\"nds\"");
    EXPECT_EQ(run(w.p).ran, Ran::kFailed);
    EXPECT_EQ(slurp(w.p.choicesFile), "{\"systems\":{\"nds\"");
    EXPECT_EQ(w.writes, 0);
    w.pick(Console::kDs, Item::kLayout);
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    World e(kSeedlessPkg);   // an empty file is no choice yet
    spit(e.p.choicesFile, "\n");
    EXPECT_EQ(run(e.p).ran, Ran::kWritten);
}

// The choice file lost after picks: the count starts again, and a pick made then still counts as one.
TEST(DsLayoutRun, APickAfterTheChoiceFileWasLostCounts) {
    World w(kMelonPkg);
    const std::string prefs = w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    for (int i = 0; i < 3; i++) w.pick(Console::kDs, Item::kLayout);
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    std::string t = slurp(prefs);
    prefSet(&t, {{"input_layout_id", "string", "11111111-2222-3333-4444-555555555555"}});
    spit(prefs, t);
    unlink(w.p.choicesFile.c_str());
    EXPECT_EQ(run(w.p).ran, Ran::kKept);   // no pick: the user's layout stays
    w.pick(Console::kDs, Item::kLayout);
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(prefs, "input_layout_id"), melonLayoutId(Profile::kSingle, false));
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
}

// An app's file that is there but cannot be read is never replaced by a new one of Nano's.
TEST(DsLayoutRun, AFileThatCannotBeReadIsNeverReplaced) {
    const auto unreadable = [](World* w, const std::string& path) {
        const auto read = w->p.io.read;
        w->p.io.read = [read, path](const std::string& p, std::string* out) { return p != path && read(p, out); };
    };
    World m(kMelonPkg);
    const std::string layouts = m.p.melonData + "/files/layouts.json";
    spit(layouts, "[{\"id\":\"the user's\"}]");
    unreadable(&m, layouts);
    EXPECT_EQ(run(m.p).ran, Ran::kFailed);
    EXPECT_EQ(slurp(layouts), "[{\"id\":\"the user's\"}]");
    for (const char* name : {"seedless_config.xml", "ctrl_layout.xml"}) {
        SCOPED_TRACE(name);
        World s(kSeedlessPkg);
        const std::string file = s.p.seedlessData + "/shared_prefs/" + name;
        spit(file, "<map>\n    <int name=\"_Volume\" value=\"7\" />\n</map>\n");
        unreadable(&s, file);
        EXPECT_EQ(run(s.p).ran, Ran::kFailed);
        EXPECT_EQ(slurp(file), "<map>\n    <int name=\"_Volume\" value=\"7\" />\n</map>\n");
    }
    // An empty settings file has nothing to lose: filled, as the app itself would.
    World e(kSeedlessPkg);
    const std::string cfg = e.p.seedlessData + "/shared_prefs/seedless_config.xml";
    spit(cfg, "");
    EXPECT_EQ(run(e.p).ran, Ran::kWritten);
    EXPECT_EQ(e.pref(cfg, "_CurrentFx"), "sharp_bilinear");
}

// A shader, filter or R3 list the user changed in the app stays theirs at every later launch.
TEST(DsLayoutRun, AnExtraKeyTheUserChangedStaysTheirs) {
    World m(kMelonPkg);
    m.p.melonShader = true;
    const std::string prefs = m.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    ASSERT_EQ(run(m.p).ran, Ran::kWritten);
    std::string t = slurp(prefs);
    prefSet(&t, {{"video_filtering", "string", "quilez"}});
    spit(prefs, t);
    for (int launch = 0; launch < 3; launch++) {
        EXPECT_EQ(run(m.p).ran, Ran::kUnchanged);
        EXPECT_EQ(m.pref(prefs, "video_filtering"), "quilez");
    }
    m.pick(Console::kDs, Item::kLayout);   // a layout picked in Nano is no pick of a filter
    EXPECT_EQ(run(m.p).ran, Ran::kWritten);
    EXPECT_EQ(m.pref(prefs, "video_filtering"), "quilez");
    m.p.melonShader = false;               // nor is the option turned off
    run(m.p);
    EXPECT_EQ(m.pref(prefs, "video_filtering"), "quilez");

    World s(kSeedlessPkg);
    const std::string cfg = s.p.seedlessData + "/shared_prefs/seedless_config.xml";
    ASSERT_EQ(run(s.p).ran, Ran::kWritten);
    t = slurp(cfg);
    prefSet(&t, {{"_CurrentFx", "string", "nearest"}});
    spit(cfg, t);
    for (int launch = 0; launch < 3; launch++) {
        EXPECT_EQ(run(s.p).ran, Ran::kUnchanged);
        EXPECT_EQ(s.pref(cfg, "_CurrentFx"), "nearest");
    }

    // Azahar's own default list, picked over Nano's: theirs until a layout is picked in Nano.
    World a(kAzaharPkg);
    const std::string ini = a.p.azaharUser + "/config/config.ini";
    ASSERT_EQ(run(a.p).ran, Ran::kWritten);
    t = slurp(ini);
    iniSet(&t, "Layout", "layouts_to_cycle", "0, 1, 2, 3, 4, 5");
    spit(ini, t);
    for (int launch = 0; launch < 3; launch++) {
        EXPECT_EQ(run(a.p).ran, Ran::kUnchanged);
        EXPECT_EQ(iniGet(slurp(ini), "Layout", "layouts_to_cycle"), "0, 1, 2, 3, 4, 5");
    }
    a.pick(Console::k3ds, Item::kLayout);
    EXPECT_EQ(run(a.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "layouts_to_cycle"), "1, 0, 2, 3");
}

// WatermelonDS's data cleared: its new settings file holds none of Nano's keys, which is no change of
// the user's. The layout and the shader are written again.
TEST(DsLayoutRun, WatermelonDsDataClearedGetsItsLayoutAgain) {
    World w(kMelonPkg);
    w.p.melonShader = true;
    const std::string prefs = w.p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    std::string t = emptyPrefs();
    prefSet(&t, {{"last_update_check", "long", "1"}});
    spit(prefs, t);
    unlink((w.p.melonData + "/files/layouts.json").c_str());
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(prefs, "input_layout_id"), melonLayoutId(Profile::kAuto, false));
    EXPECT_EQ(w.pref(prefs, "video_filtering"), "retroarch");
    EXPECT_EQ(w.pref(prefs, "last_update_check"), "1");
    EXPECT_FALSE(loadChoices(w.p.choicesFile).kept.count(kMelonPkg));
}

// A pick that reached only one of SeedlessDS's two files is still due at the next launch.
TEST(DsLayoutRun, AHalfWrittenPickIsWrittenAtTheNextLaunch) {
    World w(kSeedlessPkg);
    const std::string cfg = w.p.seedlessData + "/shared_prefs/seedless_config.xml";
    const std::string ctrl = w.p.seedlessData + "/shared_prefs/ctrl_layout.xml";
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    std::string t = slurp(ctrl);
    prefSet(&t, {{"top_scale", "float", "1.7"}});
    spit(ctrl, t);
    w.pick(Console::kDs, Item::kLayout);   // Single, over the user's nudge
    const auto write = w.p.io.write;
    w.p.io.write = [write, ctrl](const std::string& p, const std::string& s) { return p == ctrl ? ENOSPC : write(p, s); };
    EXPECT_EQ(run(w.p).ran, Ran::kFailed);
    EXPECT_EQ(w.pref(cfg, "_SingleScreen"), "true");
    EXPECT_EQ(w.pref(ctrl, "top_scale"), "1.7");
    w.p.io.write = write;
    EXPECT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(w.pref(ctrl, "top_scale"), "1.0");
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
}

// Out of Dual Screen, Azahar's second screen goes back to Azahar's default; one the user turned on
// outside Dual Screen is theirs.
TEST(DsLayoutRun, AzaharsSecondScreenGoesWithDualScreen) {
    World w(kAzaharPkg);
    const std::string ini = w.p.azaharUser + "/config/config.ini";
    w.p.screens.mode = Mode::kDual;
    w.p.screens.main = {1920, 1080};
    w.p.screens.second = {720, 720};
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "enable_secondary_display"), "true");
    w.p.screens = cube();
    ASSERT_EQ(run(w.p).ran, Ran::kWritten);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "enable_secondary_display"), "");
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "secondary_display_layout"), "");
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    std::string t = slurp(ini);
    iniSet(&t, "Layout", "enable_secondary_display", "true");
    spit(ini, t);
    EXPECT_EQ(run(w.p).ran, Ran::kUnchanged);
    EXPECT_EQ(iniGet(slurp(ini), "Layout", "enable_secondary_display"), "true");
}

// A nudge of SeedlessDS's single screen, or of its second display, from before Nano wrote is an own
// layout too.
TEST(DsLayoutRun, SeedlessDsFirstRunKeepsEveryNudge) {
    for (const char* k : {"screen_scale", "screen_offx", "screen_offy", "ext_scale"}) {
        SCOPED_TRACE(k);
        World w(kSeedlessPkg);
        std::string t = emptyPrefs();
        prefSet(&t, {{k, "float", "0.8"}});
        spit(w.p.seedlessData + "/shared_prefs/ctrl_layout.xml", t);
        EXPECT_EQ(run(w.p).ran, Ran::kKept);
        EXPECT_EQ(w.writes, 0);
    }
    World d(kSeedlessPkg);   // the app's defaults are no nudge
    std::string t = emptyPrefs();
    prefSet(&t, {{"screen_scale", "float", "1.0"}, {"screen_offx", "float", "0.0"}, {"ext_scale", "float", "1.0"}});
    spit(d.p.seedlessData + "/shared_prefs/ctrl_layout.xml", t);
    EXPECT_EQ(run(d.p).ran, Ran::kWritten);
}

// A game of the same name in another folder is another game: its own layout is not this one's.
TEST(DsLayoutMelon, AnotherFoldersGameOfTheSameName) {
    const std::string side = melonLayoutId(Profile::kSide, false);
    auto file = [&](const std::string& doc) {
        return "[{\"fileName\":\"Game One.nds\",\"uri\":\"content://com.android.externalstorage.documents/tree/x/document/"
               + doc + "\",\"config\":{\"layoutId\":\"" + side + "\"}}]";
    };
    std::string id;
    EXPECT_FALSE(melonGameLayout(file("primary%3AROMs%2Fb%2FGame%20One.nds"), "/sdcard/ROMs/a/Game One.nds", &id));
    EXPECT_EQ(id, "");
    ASSERT_TRUE(melonGameLayout(file("primary%3AROMs%2Fa%2FGame%20One.nds"), "/sdcard/ROMs/a/Game One.nds", &id));
    EXPECT_EQ(id, side);
    // The provider's "home" is the Documents folder.
    ASSERT_TRUE(melonGameLayout(file("home%3AROMs%2FGame%20One.nds"), "/sdcard/Documents/ROMs/Game One.nds", &id));
    EXPECT_EQ(id, side);
}

// The package manager lists every package whose name contains the one asked for: a beta installed beside
// the app is another app, whichever comes first.
TEST(DsLayoutVersion, ABetaBesideTheAppIsAnotherApp) {
    const std::string beta = "package:com.seedlessds.app.beta versionCode:115\n";
    const std::string app = "package:com.seedlessds.app versionCode:111\n";
    EXPECT_EQ(listedVersionCode(beta + app, kSeedlessPkg), 111);
    EXPECT_EQ(listedVersionCode(app + beta, kSeedlessPkg), 111);
    EXPECT_EQ(listedVersionCode(beta, kSeedlessPkg), -1);
}

// No answer, or none that names a version, is "not known" and never version 0.
TEST(DsLayoutVersion, NoAnswerIsNotKnown) {
    EXPECT_EQ(listedVersionCode("", kMelonPkg), -1);
    EXPECT_EQ(listedVersionCode("cmd: Can't find service: package\n", kMelonPkg), -1);
    EXPECT_EQ(listedVersionCode("package:me.magnum.melondualds versionCode:", kMelonPkg), -1);
    EXPECT_EQ(listedVersionCode("package:me.magnum.melondualds versionCode:41", kMelonPkg), 41);
}

// A game set back to System Default is a pick for that game alone: nothing was picked for the system or for
// another game, also after the file was saved and read again.
TEST(DsLayoutChoices, AGameBackAtSystemDefaultIsItsOwnPick) {
    const std::string a = "/sdcard/a.nds", b = "/sdcard/b.nds";
    Choices c;
    cycleSystem(&c, Console::kDs, Item::kLayout);                            // Single, pick 1
    for (int i = 0; i < 3; i++) cycleGame(&c, Console::kDs, a, Item::kSwap);   // Off, On, System Default: pick 4
    for (int saved = 0; saved < 2; saved++) {
        SCOPED_TRACE(saved ? "read from the file" : "as picked");
        EXPECT_EQ(gameValue(c, Console::kDs, a, Item::kLayout), "System Default");
        EXPECT_EQ(gameValue(c, Console::kDs, a, Item::kSwap), "System Default");
        const Resolved ra = resolve(c, Console::kDs, a);
        EXPECT_EQ(ra.profile, Profile::kSingle);   // the system's
        EXPECT_FALSE(ra.fromGame);
        EXPECT_EQ(ra.picked, 4);
        EXPECT_EQ(resolve(c, Console::kDs, b).picked, 1);
        EXPECT_EQ(resolve(c, Console::kDs, "").picked, 1);
        Choices back;
        ASSERT_TRUE(parseChoices(choicesText(c), &back));
        c = back;
    }
}

namespace {

// SeedlessDS with two games, and a screen the user moved in it (its settings hold no other copy of that).
struct TwoGames : World {
    const std::string a = "/data/media/0/ROMs/nds/A.nds", b = "/data/media/0/ROMs/nds/B.nds";
    const std::string ctrl = p.seedlessData + "/shared_prefs/ctrl_layout.xml";
    TwoGames() : World(kSeedlessPkg) {}
    Ran launch(const std::string& rom) {
        p.romPath = rom;
        return run(p).ran;
    }
    void pickFor(const std::string& rom, Item item, int presses) {
        Choices c = loadChoices(p.choicesFile);
        for (int i = 0; i < presses; i++) cycleGame(&c, Console::kDs, romKey(rom), item);
        saveChoices(p.choicesFile, c);
    }
    void moveInTheApp() {
        std::string t = slurp(ctrl);
        prefSet(&t, {{"top_scale", "float", "1.7"}});
        spit(ctrl, t);
    }
    std::string scale() { return pref(ctrl, "top_scale"); }
};

}  // namespace

// The user's own layout in the app, then one game's Swap Top and Bottom tried and put back: the next start
// of another game keeps the user's layout. The game it was picked for gets the system's, as the menu said.
TEST(DsLayoutRun, AGamePutBackLeavesTheOtherGamesAlone) {
    TwoGames w;
    ASSERT_EQ(w.launch(w.b), Ran::kWritten);
    w.moveInTheApp();
    EXPECT_EQ(w.launch(w.b), Ran::kKept);
    w.pickFor(w.a, Item::kSwap, 3);   // Off, On, System Default
    EXPECT_EQ(w.launch(w.b), Ran::kKept);
    EXPECT_EQ(w.scale(), "1.7");
    EXPECT_TRUE(loadChoices(w.p.choicesFile).kept.count(kSeedlessPkg));
    EXPECT_EQ(w.launch(w.a), Ran::kWritten);
    EXPECT_NE(w.scale(), "1.7");
}

// A game with a layout of its own in Nano, written long ago; another game played since; then the user moves
// a screen in the app. The first game's old pick is no new one: the user's layout stays, until the next pick.
TEST(DsLayoutRun, AnOldPickOfAGameIsNotANewOne) {
    TwoGames w;
    w.pickFor(w.a, Item::kLayout, 2);   // Single
    ASSERT_EQ(w.launch(w.a), Ran::kWritten);
    ASSERT_EQ(w.launch(w.b), Ran::kWritten);   // the system's Auto
    ASSERT_EQ(w.launch(w.a), Ran::kWritten);   // unchanged in the app: each game still gets its own
    ASSERT_EQ(w.launch(w.b), Ran::kWritten);
    w.moveInTheApp();
    EXPECT_EQ(w.launch(w.a), Ran::kKept);
    EXPECT_EQ(w.scale(), "1.7");
    EXPECT_EQ(w.launch(w.b), Ran::kKept);
    EXPECT_EQ(w.scale(), "1.7");
    w.pickFor(w.a, Item::kLayout, 1);
    EXPECT_EQ(w.launch(w.a), Ran::kWritten);
    EXPECT_NE(w.scale(), "1.7");
}

// A pick for one game that no start has used yet, and another game started first. With nothing changed in the
// app the first game still starts with its pick; a screen moved in the app after that start is the later
// choice and stays, until the next pick.
TEST(DsLayoutRun, AnUnusedPickGivesWayToALaterChangeInTheApp) {
    for (bool moved : {false, true}) {
        SCOPED_TRACE(moved ? "a screen moved in the app" : "nothing changed in the app");
        TwoGames w;
        const std::string cfg = w.p.seedlessData + "/shared_prefs/seedless_config.xml";
        w.pickFor(w.a, Item::kLayout, 2);   // Single
        ASSERT_EQ(w.launch(w.b), Ran::kWritten);   // the system's Auto
        EXPECT_EQ(w.pref(cfg, "_SingleScreen"), "false");
        if (moved) {
            w.moveInTheApp();
            EXPECT_EQ(w.launch(w.a), Ran::kKept);
            EXPECT_EQ(w.scale(), "1.7");
            EXPECT_EQ(w.pref(cfg, "_SingleScreen"), "false");
            w.pickFor(w.a, Item::kLayout, 8);   // round to Single again: a new pick
        }
        EXPECT_EQ(w.launch(w.a), Ran::kWritten);
        EXPECT_NE(w.scale(), "1.7");
        EXPECT_EQ(w.pref(cfg, "_SingleScreen"), "true");
    }
}
