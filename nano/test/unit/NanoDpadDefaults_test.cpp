// D-pad defaults per platform and per game (NanoDpadDefaults.h, CU-DPAD-AXIS-10 on): the built-in list, the
// names of a platform, a game's key, the store, the order, and what is published.
#include <gtest/gtest.h>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "NanoDpadDefaults.h"

using namespace android;
using dpadaxis::Mode;
using dpadaxis::Source;
using dpadaxis::Sticks;
using dpaddefault::Section;
using dpaddefault::Store;

namespace {

const Sticks kNone{false, false}, kLeftOnly{true, false}, kRightOnly{false, true}, kBoth{true, true};

struct File {
    std::string dir, path;
    File() {
        char t[] = "/tmp/dpaddefaults.XXXXXX";
        dir = mkdtemp(t);
        path = dir + "/store.json";
    }
    ~File() {
        unlink(path.c_str());
        unlink((path + ".lock").c_str());
        rmdir(dir.c_str());
    }
    void write(const char* text) {
        FILE* f = fopen(path.c_str(), "w");
        fputs(text, f);
        fclose(f);
    }
    std::string read() {
        std::string out;
        FILE* f = fopen(path.c_str(), "r");
        if (!f) return out;
        char buf[4096];
        out.assign(buf, fread(buf, 1, sizeof(buf), f));
        fclose(f);
        return out;
    }
};

}  // namespace

TEST(DpadDefaults, TheBuiltInPlatforms) {
    for (const char* p : {"dreamcast", "xbox", "ps2", "gc", "wii", "vita"})
        EXPECT_TRUE(dpaddefault::leftStickPlatform(p)) << p;
    for (const char* p : {"psx", "psp", "n64", "naomi", "atomiswave", "snes", "xbox360", ""})
        EXPECT_FALSE(dpaddefault::leftStickPlatform(p)) << p;
}

TEST(DpadDefaults, APlatformUnderItsOtherNames) {
    EXPECT_EQ(dpaddefault::platformOf("dc", ""), "dreamcast");
    EXPECT_EQ(dpaddefault::platformOf("Dreamcast", ""), "dreamcast");
    EXPECT_EQ(dpaddefault::platformOf("psvita", ""), "vita");
    EXPECT_EQ(dpaddefault::platformOf("gamecube", ""), "gc");
    EXPECT_EQ(dpaddefault::platformOf("wiiware", ""), "wii");
    EXPECT_EQ(dpaddefault::platformOf("my-games", "ps2"), "ps2");   // by the short name
    EXPECT_EQ(dpaddefault::platformOf("snes", "snes"), "snes");
    EXPECT_EQ(dpaddefault::platformOf("", "psx"), "psx");
}

TEST(DpadDefaults, AGamesKeyIsItsPlatformAndFileName) {
    EXPECT_EQ(dpaddefault::gameKey("ps2", "/storage/emulated/0/ROMs/ps2/Game.chd", "ps2"), "ps2/Game.chd");
    EXPECT_EQ(dpaddefault::gameKey("ps2", "/storage/ABCD-1234/roms/ps2/Game.chd", "ps2"), "ps2/Game.chd");   // moved
    EXPECT_EQ(dpaddefault::gameKey("dreamcast", "/r/dc/Skies.m3u", "dc"), "dreamcast/Skies.m3u");
    EXPECT_EQ(dpaddefault::gameKey("ps2", "", "ps2"), "");
    EXPECT_EQ(dpaddefault::gameKey("", "/r/x.iso", "r"), "");
    EXPECT_EQ(dpaddefault::platformOfKey("wii/a b.rvz"), "wii");
    EXPECT_EQ(dpaddefault::platformOfKey("nothing"), "");
}

TEST(DpadDefaults, TheStoreBothWays) {
    File f;
    EXPECT_TRUE(dpaddefault::load(f.path).readable);   // not there: empty
    EXPECT_TRUE(dpaddefault::save(f.path, Section::Platform, "ps2", Mode::Dpad));
    EXPECT_TRUE(dpaddefault::save(f.path, Section::Game, "ps2/a.chd", Mode::Right));
    Store s = dpaddefault::load(f.path);
    EXPECT_EQ(s.platforms.at("ps2"), Mode::Dpad);
    EXPECT_EQ(s.games.at("ps2/a.chd"), Mode::Right);
    EXPECT_TRUE(dpaddefault::save(f.path, Section::Game, "ps2/a.chd", std::nullopt));
    s = dpaddefault::load(f.path);
    EXPECT_TRUE(s.games.empty());
    EXPECT_EQ(s.platforms.size(), 1u);
    EXPECT_FALSE(dpaddefault::save(f.path, Section::Game, "", Mode::Left));
}

TEST(DpadDefaults, RemovingNothingWritesNoFile) {
    File f;
    EXPECT_TRUE(dpaddefault::save(f.path, Section::Game, "ps2/a.chd", std::nullopt));
    EXPECT_EQ(f.read(), "");
}

TEST(DpadDefaults, AFileThatIsNotTheStoresIsLeftAlone) {
    for (const char* bad : {"not json", "[]", "{\"version\":2,\"games\":{}}", ""}) {
        File f;
        f.write(bad);
        EXPECT_FALSE(dpaddefault::load(f.path).readable) << bad;
        EXPECT_FALSE(dpaddefault::save(f.path, Section::Game, "ps2/a", Mode::Left)) << bad;
        EXPECT_EQ(f.read(), bad);
    }
}

TEST(DpadDefaults, AWordThatIsNoModeAndAModeTheDeviceHasNotAreIgnored) {
    File f;
    f.write("{\"version\":1,\"platforms\":{\"ps2\":\"sideways\"},\"games\":{\"ps2/a\":\"left\"}}");
    const Store s = dpaddefault::load(f.path);
    EXPECT_TRUE(s.platforms.empty());
    EXPECT_EQ(dpaddefault::chosen(s, Section::Game, "ps2/a", kNone), Mode::Left);
    EXPECT_FALSE(dpaddefault::chosen(s, Section::Game, "ps2/a", kLeftOnly).has_value());
}

TEST(DpadDefaults, TheOrder) {
    Store s;
    auto is = [&](const char* platform, const char* game, std::optional<Mode> shipped, Mode m, Source src) {
        const dpadaxis::Default d = dpaddefault::resolve(s, kNone, platform, game, shipped);
        EXPECT_EQ(d.mode, m);
        EXPECT_EQ(d.source, src);
    };
    is("snes", "snes/a", std::nullopt, Mode::Dpad, Source::Builtin);
    is("ps2", "ps2/a", std::nullopt, Mode::Left, Source::Builtin);
    s.platforms["ps2"] = Mode::Right;
    is("ps2", "ps2/a", std::nullopt, Mode::Right, Source::Platform);   // platform over built-in
    is("ps2", "ps2/a", Mode::Dpad, Mode::Dpad, Source::Shipped);       // shipped over platform
    s.games["ps2/a"] = Mode::Both;
    is("ps2", "ps2/a", Mode::Dpad, Mode::Both, Source::Game);          // game over shipped
    is("ps2", "ps2/b", std::nullopt, Mode::Right, Source::Platform);   // another game
}

TEST(DpadDefaults, NothingWithALeftStick) {
    Store s;
    s.games["ps2/a"] = Mode::Right;
    for (const Sticks& sticks : {kLeftOnly, kBoth, Sticks{}}) {
        EXPECT_EQ(dpaddefault::published(s, sticks, "ps2", "ps2/a", Mode::Dpad, "p"), "");
        EXPECT_EQ(dpaddefault::publishedForApp(s, sticks, {"ps2"}, "p"), "");
    }
}

TEST(DpadDefaults, WhatIsPublished) {
    Store s;
    EXPECT_EQ(dpaddefault::published(s, kNone, "ps2", "ps2/a", std::nullopt, "xyz.aethersx2.android"),
              "left;builtin;xyz.aethersx2.android");
    EXPECT_EQ(dpaddefault::published(s, kNone, "wii", "wii/a", Mode::Dpad, "org.dolphinemu.dolphinemu"),
              "dpad;shipped;org.dolphinemu.dolphinemu");
    // A stick the device has not is never published.
    EXPECT_EQ(dpaddefault::published(s, kRightOnly, "ps2", "ps2/a", std::nullopt, "p"), "left;builtin;p");
}

TEST(DpadDefaults, AnEmulatorOpenedWithNoGame) {
    Store s;
    EXPECT_EQ(dpaddefault::publishedForApp(s, kNone, {}, "com.example"), "");   // no system launches it
    EXPECT_EQ(dpaddefault::publishedForApp(s, kNone, {"ps2", "psx"}, "p"), "");
    EXPECT_EQ(dpaddefault::publishedForApp(s, kNone, {"gc", "wii"}, "p"), "left;builtin;p");
    s.platforms["gc"] = Mode::Dpad;
    EXPECT_EQ(dpaddefault::publishedForApp(s, kNone, {"gc", "wii"}, "p"), "left;builtin;p");   // they differ
    s.platforms["wii"] = Mode::Dpad;
    EXPECT_EQ(dpaddefault::publishedForApp(s, kNone, {"gc", "wii"}, "p"), "dpad;platform;p");
}

// ---- the daemons' rules (NanoDpadAxis.h) ----

TEST(DpadDefaults, ThePublishedWordBothWays) {
    for (Source src : {Source::Game, Source::Shipped, Source::Platform, Source::Builtin}) {
        dpadaxis::Default d, back;
        d.mode = Mode::Left;
        d.source = src;
        d.package = "a.b";
        ASSERT_TRUE(dpadaxis::parseDefault(dpadaxis::defaultValue(d), &back));
        EXPECT_EQ(back.mode, d.mode);
        EXPECT_EQ(back.source, src);
        EXPECT_EQ(back.package, "a.b");
    }
    dpadaxis::Default d;
    for (const char* bad : {"", "left", "left;game", ";game;p", "up;game;p", "left;me;p"})
        EXPECT_FALSE(dpadaxis::parseDefault(bad, &d)) << bad;
}

TEST(DpadDefaults, TheModeAtAStart) {
    const struct {
        const char* published; bool reset; const char* kept; Mode current; Sticks sticks; Mode want;
    } rows[] = {
        {"left;builtin;p", true, "right", Mode::Dpad, kNone, Mode::Left},    // reset on: the default
        {"", true, "right", Mode::Left, kNone, Mode::Dpad},                  // ... none: the D-pad
        {"dpad;game;p", false, "left", Mode::Left, kNone, Mode::Dpad},       // off: the player's setting
        {"dpad;platform;p", false, "left", Mode::Left, kNone, Mode::Dpad},
        {"dpad;shipped;p", false, "left", Mode::Left, kNone, Mode::Left},    // ... else the kept choice
        {"left;builtin;p", false, "right", Mode::Left, kNone, Mode::Right},
        {"left;builtin;p", false, "", Mode::Dpad, kNone, Mode::Left},        // ... else the default
        {"", false, "", Mode::Left, kNone, Mode::Dpad},                      // no default before stays
        {"", false, "", Mode::Right, kLeftOnly, Mode::Right},                // left stick: as it was
        {"left;game;p", false, "", Mode::Dpad, kLeftOnly, Mode::Dpad},       // ... and nothing applies
        {"left;game;p", true, "", Mode::Right, kBoth, Mode::Dpad},
    };
    for (const auto& r : rows)
        EXPECT_EQ(dpadaxis::atLaunch(r.published, r.reset, r.kept, r.current, r.sticks), r.want)
                << r.published << " reset=" << r.reset << " kept=" << r.kept;
}

TEST(DpadDefaults, WhatASessionTakes) {
    const std::string v = "left;builtin;a.b";
    EXPECT_EQ(dpadaxis::defaultFor(v, "a.b", false), v);
    EXPECT_EQ(dpadaxis::defaultFor(v, "c.d", false), "");
    EXPECT_EQ(dpadaxis::defaultFor(v, "a.b", true), "");             // Android brought it up
    EXPECT_EQ(dpadaxis::defaultFor(v, "runner:libretro", false), v);
    EXPECT_EQ(dpadaxis::defaultFor("", "runner:libretro", false), "");
}

TEST(DpadDefaults, OnlyAChoiceIsKept) {
    EXPECT_EQ(dpadaxis::keptAfter(true, true, Mode::Left, "right", kNone), "");
    EXPECT_EQ(dpadaxis::keptAfter(false, true, Mode::Left, "", kNone), "left");
    EXPECT_EQ(dpadaxis::keptAfter(false, false, Mode::Left, "right", kNone), "right");
    EXPECT_EQ(dpadaxis::keptAfter(false, false, Mode::Left, "", kNone), "");
    EXPECT_EQ(dpadaxis::keptAfter(false, false, Mode::Right, "", kLeftOnly), "right");   // as before
}

TEST(DpadDefaults, TwoFilesOfOneNameAreTwoGames) {
    const std::string a = dpaddefault::gameKey("dreamcast", "/r/dreamcast/Game A/disc.gdi", "dreamcast");
    EXPECT_EQ(a, "dreamcast/Game A/disc.gdi");
    EXPECT_NE(a, dpaddefault::gameKey("dreamcast", "/r/dreamcast/Game B/disc.gdi", "dreamcast"));
    // The same game on the card, and a folder's name in another case.
    EXPECT_EQ(a, dpaddefault::gameKey("dreamcast", "/storage/1234-5678/ROMs/Dreamcast/Game A/disc.gdi", "dreamcast"));
    EXPECT_NE(dpaddefault::gameKey("ps2", "/r/ps2/x.iso", "ps2"), dpaddefault::gameKey("ps2", "/r/ps2_2/x.iso", "ps2"));
    EXPECT_EQ(dpaddefault::gameKey("ps2", "x.iso", "ps2"), "ps2/x.iso");
    EXPECT_EQ(dpaddefault::gameKey("ps2", "/x.iso", ""), "ps2/x.iso");
    EXPECT_EQ(dpaddefault::gameKey("ps2", "/r/ps2/", "ps2"), "");
}

TEST(DpadDefaults, VitaFromItsAppWithNoSystem) {
    EXPECT_EQ(dpaddefault::publishedForApp(Store(), kNone, {}, "org.vita3k.emulator"),
              "left;builtin;org.vita3k.emulator");
    EXPECT_EQ(dpaddefault::publishedForApp(Store(), kLeftOnly, {}, "org.vita3k.emulator"), "");
    EXPECT_EQ(dpaddefault::publishedForApp(Store(), kNone, {}, "org.example.app"), "");
}

TEST(DpadDefaults, TheRunningGameIsTheAppBehindOrNothing) {
    dpaddefault::Running r;
    ASSERT_TRUE(dpaddefault::parseRunning("ps2/x.iso\ncom.armsx2\nps2\n/r/ps2/x.iso", &r));
    EXPECT_EQ(r.disc, "/r/ps2/x.iso");
    EXPECT_TRUE(dpaddefault::runningBehind(r, "com.armsx2"));
    EXPECT_FALSE(dpaddefault::runningBehind(r, "org.example.app"));
    EXPECT_FALSE(dpaddefault::runningBehind(r, ""));
    EXPECT_FALSE(dpaddefault::parseRunning("", &r));
}

TEST(DpadDefaults, AShippedDefaultIsReadOnceAndOffThreadFromAShare) {
    dpaddefault::ShippedCache cache;
    int reads = 0;
    bool readable = false;
    std::vector<std::function<void()>> later;
    const auto read = [&](std::optional<Mode>* out) {
        ++reads;
        if (readable) *out = Mode::Dpad;
        return readable;
    };
    const auto run = [&](std::function<void()> f) { later.push_back(std::move(f)); };
    EXPECT_FALSE(cache.get("a", false, read, run).has_value());   // not readable: asked again
    readable = true;
    EXPECT_EQ(cache.get("a", false, read, run), std::optional<Mode>(Mode::Dpad));
    EXPECT_EQ(cache.get("a", false, read, run), std::optional<Mode>(Mode::Dpad));
    EXPECT_EQ(reads, 2);
    EXPECT_FALSE(cache.get("b", true, read, run).has_value());
    EXPECT_FALSE(cache.get("b", true, read, run).has_value());   // one read under way
    ASSERT_EQ(later.size(), 1u);
    EXPECT_EQ(reads, 2);
    later[0]();
    EXPECT_EQ(cache.get("b", true, read, run), std::optional<Mode>(Mode::Dpad));
}

TEST(DpadDefaults, TheValueThatKeepsAModeIsNoDefault) {
    dpadaxis::Default d;
    EXPECT_FALSE(dpadaxis::parseDefault(dpadaxis::keepValue("com.flycast.emulator"), &d));
}
