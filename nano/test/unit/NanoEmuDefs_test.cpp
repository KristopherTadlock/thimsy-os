// NanoEmuDefs: the emulator definitions' reader and rules (CU-EMU-DEFS; per_device_config_plan.md
// phase 0b; user_emulators_plan.md 1a's launch.linux block), the folders they load from, safe mode,
// OA-22's per-device visibility, the argv templates and the content extensions the multi-disc rule
// reads.

#include <gtest/gtest.h>

#include <stdio.h>
#include <sys/stat.h>

#include <map>
#include <string>
#include <vector>

#include "NanoDiscs.h"
#include "NanoEmuDefs.h"
#include "nano_test_fs.h"

using namespace android;
namespace defs = android::nanoemudefs;

namespace {

bool writeFile(const std::string& path, const std::string& text, mode_t mode = 0644) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return fclose(f) == 0 && ok && chmod(path.c_str(), mode) == 0;
}

bool mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++)
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// The user's folder, as Linux gives it (nanolinux::kUserDefinitionsDir).
const char kUserDir[] = "/storage/.config/thimsy/emulators";

const char kPpsspp[] = R"({
  "schema": 1,
  "id": "ppsspp",
  "name": "PPSSPP",
  "kind": "standalone",
  "packages": ["org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"],
  "systems": ["PSP"],
  "extensions": ["iso", ".CSO", ".pbp", ".iso"],
  "config": {"home": "/storage/.config/ppsspp", "main": "/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini"},
  "bios": [{"slot": "ppsspp_font", "dir": "{card}/emulator_config/ppsspp/PSP/flash0/font",
            "no_card_dir": "{home}/PSP/flash0/font"}],
  "devices": {"not_families": ["rk3326"], "min_ram_mb": 1024},
  "launch": {"linux": [{
    "id": "ppsspp",
    "argv": ["/usr/bin/ppsspp", "--fullscreen", "{file.path}"],
    "env": {"HOME": "/storage", "SDL_VIDEO_DRIVER": "kmsdrm"},
    "sdl": true,
    "rotation": {"mode": "sdl"},
    "first_frame_timeout_s": 30,
    "close": {"step": "sigterm", "grace_ms": 4000},
    "exit_key": "hotkey+start"
  }]},
  "actions": {"save_state": {"driver": "key", "key": "F2"}}
})";

const char kRetroarch[] = R"({
  "schema": 1,
  "id": "retroarch",
  "name": "RetroArch",
  "kind": "retroarch",
  "packages": ["com.retroarch.aarch64"],
  "systems": ["nes", "psx"],
  "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "launch": {"linux": [{
    "id": "retroarch",
    "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "--config", "{config}", "--appendconfig", "{append}",
             "{file.path}"],
    "core_file": "{core}_libretro.so",
    "frontend": "libretro",
    "hook": "linked",
    "close": {"step": "retroarch_quit"}
  }]}
})";

std::string withEntryKey(const std::string& key, const std::string& value) {
    return std::string(R"({"schema": 1, "id": "x", "name": "X", "kind": "standalone", "systems": ["psp"],
      "launch": {"linux": [{"id": "x", "argv": ["/usr/bin/x", "{file.path}"], ")") + key + "\": " + value + "}]}}";
}

std::string refusal(const std::string& text, defs::Origin origin = defs::Origin::Image) {
    defs::Definition d;
    std::string error;
    if (defs::parse(text, origin, &d, &error, origin == defs::Origin::User ? kUserDir : "")) return "(accepted)";
    return error;
}

}  // namespace

TEST(NanoEmuDefs, ReadsAStandalone) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(kPpsspp, defs::Origin::Image, &d, &error)) << error;
    EXPECT_EQ("ppsspp", d.id);
    EXPECT_EQ("PPSSPP", d.name);
    EXPECT_EQ(defs::Kind::Standalone, d.kind);
    EXPECT_EQ((std::vector<std::string>{"org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"}), d.packages);
    EXPECT_EQ((std::vector<std::string>{"psp"}), d.systems);   // lower case
    // Lower case, with the dot, each once, in the file's order.
    EXPECT_EQ((std::vector<std::string>{".iso", ".cso", ".pbp"}), d.extensions);
    EXPECT_EQ("/storage/.config/ppsspp", d.configHome);
    ASSERT_EQ(1u, d.bios.size());
    EXPECT_EQ("ppsspp_font", d.bios[0].slot);
    EXPECT_EQ("{home}/PSP/flash0/font", d.bios[0].noCardDir);
    EXPECT_EQ((std::vector<std::string>{"rk3326"}), d.devices.notFamilies);
    EXPECT_EQ(1024, d.devices.minRamMb);
    ASSERT_EQ(1u, d.launch.size());
    const defs::LinuxLaunch& e = d.launch[0];
    EXPECT_EQ("/usr/bin/ppsspp", e.argv[0]);
    ASSERT_EQ(2u, e.env.size());
    EXPECT_EQ("HOME", e.env[0].first);   // in the file's order
    EXPECT_FALSE(e.hookStated);   // W40-D15c: launch.json leaves it out
    EXPECT_EQ(defs::Hook::Preload, e.hook);   // the default
    EXPECT_EQ(defs::Display::Kms, e.display);
    EXPECT_TRUE(e.sdl);
    EXPECT_EQ("sdl", e.rotation.mode);
    EXPECT_EQ(30, e.firstFrameTimeoutS);
    EXPECT_EQ(defs::CloseStep::Sigterm, e.close.step);
    EXPECT_EQ(4000, e.close.graceMs);
    EXPECT_FALSE(e.close.clean);   // the default: Close Game stops it at once
    EXPECT_EQ("hotkey+start", e.exitKey);
    EXPECT_FALSE(e.frontendLibretro);
}

TEST(NanoEmuDefs, ReadsRetroArchAsTheLibretroFrontend) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(kRetroarch, defs::Origin::Image, &d, &error)) << error;
    EXPECT_EQ(defs::Kind::RetroArch, d.kind);
    EXPECT_TRUE(d.extensionsFromCoreInfo);
    EXPECT_TRUE(d.extensions.empty());
    EXPECT_EQ("/usr/share/libretro/info", d.coreInfoDir);
    ASSERT_EQ(1u, d.launch.size());
    EXPECT_TRUE(d.launch[0].frontendLibretro);
    EXPECT_EQ(defs::Hook::Linked, d.launch[0].hook);
    EXPECT_EQ(defs::CloseStep::RetroarchQuit, d.launch[0].close.step);
    EXPECT_EQ(20, d.launch[0].firstFrameTimeoutS);   // the default
    EXPECT_EQ("snes9x_libretro.so", defs::coreFileName(d.launch[0], "snes9x"));
    std::vector<defs::Definition> all = {d};
    EXPECT_EQ(&all[0], defs::libretroFrontend(all));
}

TEST(NanoEmuDefs, RefusesWhatBreaksTheRules) {
    EXPECT_NE("(accepted)", refusal("[]"));
    EXPECT_NE("(accepted)", refusal(R"({"schema": 2, "id": "x", "name": "X", "kind": "app"})"));
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "X!", "name": "X", "kind": "app"})"));
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "emulator"})"));
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "app", "extensions": ["a/b"]})"));
    // "core_info" only for a RetroArch definition, with its info folder.
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "standalone",
                                       "extensions": "core_info"})"));
    // A settings-file game list needs the settings file.
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "app", "game_list": "scummvm_ini"})"));
    // Its own folder and settings file are plain paths: {home} and {config} come from them.
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "app",
                                       "config": {"home": "/storage/{card}/x"}})"));
    // Entries: unknown keys, a relative or templated program, unknown placeholders, bad values.
    EXPECT_NE("(accepted)", refusal(withEntryKey("shell", "true")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("hook", "\"inject\"")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("display", "\"x11\"")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("first_frame_timeout_s", "0")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("first_frame_timeout_s", "1.5")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("close", R"({"step": "key"})")));   // which key?
    EXPECT_NE("(accepted)", refusal(withEntryKey("close", R"({"step": "kill"})")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("close", R"({"step": "sigterm", "clean": 1})")));
    // RetroArch is never asked by Close Game (OA-80: no save).
    EXPECT_NE("(accepted)", refusal(withEntryKey("close", R"({"step": "retroarch_quit", "clean": true})")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("rotation", R"({"mode": "config"})")));   // which values?
    EXPECT_NE("(accepted)", refusal(withEntryKey("core_file", "\"libretro.so\"")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("env", R"({"A": "{nope}"})")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("cwd", "\"relative\"")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("frontend", "\"libretro\"")));   // a standalone, no core_file
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "standalone", "systems": ["psp"],
      "launch": {"linux": [{"id": "x", "argv": ["bin/x"]}]}})"));
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "standalone", "systems": ["psp"],
      "launch": {"linux": [{"id": "x", "argv": ["/usr/{file.dir}/x"]}]}})"));
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "standalone", "systems": ["psp"],
      "launch": {"linux": [{"id": "x", "argv": ["/usr/bin/../x"]}]}})"));
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "standalone", "systems": ["psp"],
      "launch": {"linux": [{"id": "x", "argv": ["/usr/bin/x", "{rom}"]}]}})"));
    // Two entries of one id; a definition that opens nothing.
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "standalone", "systems": ["psp"],
      "launch": {"linux": [{"id": "a", "argv": ["/usr/bin/x"]}, {"id": "a", "argv": ["/usr/bin/y"]}]}})"));
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "standalone",
      "launch": {"linux": [{"id": "a", "argv": ["/usr/bin/x"]}]}})"));
    // A bios target of a slot the installer does not know.
    EXPECT_NE("(accepted)", refusal(R"({"schema": 1, "id": "x", "name": "X", "kind": "app",
      "bios": [{"slot": "dolphin", "dir": "/storage/x"}]})"));
    // Joey64's 64DD IPL slot (CU-JOEY64-LINUX-6) is one the installer knows.
    std::string joey = kPpsspp;
    joey.replace(joey.find("\"ppsspp_font\""), std::string("\"ppsspp_font\"").size(), "\"joey64\"");
    EXPECT_EQ("(accepted)", refusal(joey));
    // hakuX's two (CU-HAKUX-LINUX-4).
    for (const char* slot : {"\"hakux\"", "\"hakux_c\""}) {
        std::string hakux = kPpsspp;
        hakux.replace(hakux.find("\"ppsspp_font\""), std::string("\"ppsspp_font\"").size(), slot);
        EXPECT_EQ("(accepted)", refusal(hakux)) << slot;
    }
    // The good ones still pass.
    EXPECT_EQ("(accepted)", refusal(kPpsspp));
    EXPECT_EQ("(accepted)", refusal(withEntryKey("close", R"({"step": "key", "key": "KEY_ESC"})")));
}

// CU-CARD-FILES: what an emulator keeps on the card.
std::string withShared(const std::string& entries, const std::string& folder = "ppsspp",
                       const std::string& home = "/storage/.config/ppsspp") {
    return R"({"schema": 1, "id": "ppsspp", "name": "P", "kind": "standalone", "systems": ["psp"],
      "config": {"home": ")" + home + R"("},)" +
           (folder.empty() ? "" : R"("storage": {"card_folder": ")" + folder + R"("},)") + R"("files": {"shared": [)" +
           entries + R"(]}, "launch": {"linux": [{"id": "p", "argv": ["/usr/bin/ppsspp"]}]}})";
}

TEST(NanoEmuDefs, ReadsWhatGoesOnTheCard) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(withShared(R"(
        {"base": "config", "rel": "PSP/SAVEDATA", "class": "saves", "unit": "folder"},
        {"base": "share", "rel": "data", "card": "data", "class": "bios", "point": "none"},
        {"base": "share", "rel": "", "card": "data", "class": "saves"},
        {"base": "config", "rel": "*.ram", "class": "saves", "point": "none"})"),
                            defs::Origin::Image, &d, &error))
            << error;
    EXPECT_EQ("ppsspp", d.cardFolder);
    ASSERT_EQ(4u, d.shared.size());
    EXPECT_EQ("/storage/.config/ppsspp/PSP/SAVEDATA", d.shared[0].local);
    EXPECT_EQ("PSP/SAVEDATA", d.shared[0].card);   // the same path on the card unless it says another
    EXPECT_TRUE(d.shared[0].link && d.shared[0].whole);
    EXPECT_EQ("/storage/.local/share/ppsspp/data", d.shared[1].local);
    EXPECT_FALSE(d.shared[1].link || d.shared[1].whole);
    EXPECT_EQ("/storage/.local/share/ppsspp", d.shared[2].local);   // the folder itself
    EXPECT_EQ("data", d.shared[2].card);
    EXPECT_EQ("/storage/.config/ppsspp", d.shared[3].local);
    EXPECT_EQ("", d.shared[3].card);
    EXPECT_EQ("*.ram", d.shared[3].pattern);
}

// hakuX (CU-HAKUX-LINUX-6): its settings and data are one folder, the share one.
TEST(NanoEmuDefs, AHomeInTheShareFolderIsTheShareBase) {
    const char* disk = R"({"base": "share", "rel": "files/native", "card": "native", "class": "drive", "unit": "folder"})";
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(withShared(disk, "ppsspp", "/storage/.local/share/ppsspp"), defs::Origin::Image, &d, &error))
            << error;
    ASSERT_EQ(1u, d.shared.size());
    EXPECT_EQ("/storage/.local/share/ppsspp/files/native", d.shared[0].local);
    EXPECT_EQ("native", d.shared[0].card);
    // Only its own folder there: not another program's, all of them, or a folder in it.
    for (const char* home : {"/storage/.local/share/flycast", "/storage/.local/share", "/storage/.local/share/ppsspp/files",
                             "/.local/share/ppsspp"})
        EXPECT_NE("(accepted)", refusal(withShared(disk, "ppsspp", home))) << home;
}

TEST(NanoEmuDefs, RefusesAFolderThatIsNotTheEmulatorsToMove) {
    const char* good = R"({"base": "config", "rel": "saves", "class": "saves"})";
    EXPECT_EQ("(accepted)", refusal(withShared(good)));
    EXPECT_NE("(accepted)", refusal(withShared(good, "")));           // no folder on the card
    EXPECT_NE("(accepted)", refusal(withShared(good, "PSP")));        // exFAT ignores case: one spelling
    EXPECT_NE("(accepted)", refusal(withShared(good, "../psp")));
    EXPECT_NE("(accepted)", refusal(withShared(good, "ppsspp", "/storage/ports")));   // not a settings folder
    EXPECT_NE("(accepted)", refusal(withShared("")));
    EXPECT_NE("(accepted)", refusal(withShared(std::string(good) + "," + good)));     // twice
    for (const char* entry : {
                 R"({"base": "config", "rel": "../other", "class": "saves"})",
                 R"({"base": "config", "rel": "/etc", "class": "saves"})",
                 R"({"base": "config", "rel": "a/../../b", "class": "saves"})",
                 R"({"base": "config", "rel": "", "class": "saves"})",   // the settings folder itself as a link
                 R"({"base": "share", "rel": "", "class": "saves"})",    // the card's folder itself must be said
                 R"({"base": "home", "rel": "saves", "class": "saves"})",
                 R"({"base": "config", "rel": "saves"})",
                 R"({"base": "config", "rel": "saves", "class": "settings"})",
                 R"({"base": "config", "rel": "saves", "class": "saves", "unit": "game"})",
                 R"({"base": "config", "rel": "saves", "class": "saves", "point": "ini"})",
                 R"({"base": "config", "rel": "saves", "class": "saves", "unit": "folder", "point": "none"})",
                 R"({"base": "config", "rel": "*.ram", "class": "saves"})",   // files cannot be one link
                 R"({"base": "config", "rel": "a*/b", "class": "saves", "point": "none"})",
                 R"({"base": "config", "rel": "*.*", "class": "saves", "point": "none"})",
                 R"({"base": "config", "rel": "saves", "card": "../up", "class": "saves"})",
                 R"({"base": "config", "rel": "saves", "class": "saves", "owner": "nano"})"})
        EXPECT_NE("(accepted)", refusal(withShared(entry))) << entry;
}

// Nano moves and deletes what these name, so a user's definition cannot; it works without.
TEST(NanoEmuDefs, AUsersDefinitionMovesNothingToTheCard) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(withShared(R"({"base": "config", "rel": "saves", "class": "saves"})"), defs::Origin::User, &d,
                            &error))
            << error;
    EXPECT_TRUE(d.cardFolder.empty() && d.shared.empty());
    ASSERT_EQ(2u, d.notes.size());
    EXPECT_NE(std::string::npos, d.notes[0].find("\"storage\""));
    EXPECT_NE(std::string::npos, d.notes[1].find("\"files\""));
}

// Flycast's (CU-CLOSE58-1): Close Game asks the program to end and waits for it.
TEST(NanoEmuDefs, ACleanCloseIsRead) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(withEntryKey("close", R"({"step": "sigterm", "grace_ms": 5000, "clean": true})"),
                            defs::Origin::Image, &d, &error))
            << error;
    ASSERT_EQ(1u, d.launch.size());
    EXPECT_TRUE(d.launch[0].close.clean);
    EXPECT_EQ(5000, d.launch[0].close.graceMs);
}

TEST(NanoEmuDefs, AUserDefinitionKeepsToItsOwn) {
    // Not the libretro frontend.
    EXPECT_NE("(accepted)", refusal(kRetroarch, defs::Origin::User));
    // Its program is the image's or under its own folder.
    const std::string own = R"({"schema": 1, "id": "duck", "name": "Duck", "kind": "standalone", "systems": ["psx"],
      "launch": {"linux": [{"id": "duck", "argv": [")";
    EXPECT_EQ("(accepted)", refusal(own + R"(/usr/bin/duck"]}]}})", defs::Origin::User));
    EXPECT_EQ("(accepted)",
              refusal(own + R"(/storage/.config/thimsy/emulators/duck/bin/duck"]}]}})", defs::Origin::User));
    EXPECT_NE("(accepted)", refusal(own + R"(/storage/roms/duck"]}]}})", defs::Origin::User));
    EXPECT_NE("(accepted)",
              refusal(own + R"(/storage/.config/thimsy/emulators/other/duck"]}]}})", defs::Origin::User));
    // It never changes where libraries come from.
    EXPECT_NE("(accepted)", refusal(withEntryKey("env", R"({"LD_PRELOAD": "/tmp/x.so"})"), defs::Origin::User));
    EXPECT_EQ("(accepted)", refusal(withEntryKey("env", R"({"LD_PRELOAD": "/tmp/x.so"})"), defs::Origin::Image));
}

// The picture Applications shows (CU-APP-ICONS).
TEST(NanoEmuDefs, AnIconIsAPngOfTheImagesOrTheUsersOwn) {
    const auto with = [](const std::string& icon) {
        return R"({"schema": 1, "id": "tool", "name": "Tool", "kind": "app", )" + icon +
               R"("launch": {"linux": [{"id": "tool", "argv": ["/usr/bin/tool"]}]}})";
    };
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(with(R"("icon": "/usr/share/thimsy/app-icons/tool.png", )"), defs::Origin::Image, &d,
                            &error)) << error;
    EXPECT_EQ("/usr/share/thimsy/app-icons/tool.png", d.icon);
    ASSERT_TRUE(defs::parse(with(""), defs::Origin::Image, &d, &error)) << error;
    EXPECT_EQ("", d.icon);
    // The image's is checked at the build; a bad one there is a mistake to hear of.
    for (const char* bad : {R"("icon": "tool.png", )", R"("icon": "/usr/share/tool.svg", )", R"("icon": 3, )",
                            R"("icon": "/data/tool.png", )", R"("icon": "/usr/../data/tool.png", )"})
        EXPECT_NE("(accepted)", refusal(with(bad))) << bad;
    // A user's may be in its own folder; one that breaks the rule is left out, and the app stays.
    const std::string own = "/storage/.config/thimsy/emulators/tool/icon.png";
    ASSERT_TRUE(defs::parse(with(R"("icon": ")" + own + R"(", )"), defs::Origin::User, &d, &error,
                            kUserDir)) << error;
    EXPECT_EQ(own, d.icon);
    EXPECT_TRUE(d.notes.empty());
    ASSERT_TRUE(defs::parse(with(R"("icon": "/storage/.config/thimsy/emulators/other/icon.png", )"),
                            defs::Origin::User, &d, &error, kUserDir)) << error;
    EXPECT_EQ("", d.icon);
    EXPECT_EQ(1u, d.notes.size());
}

TEST(NanoEmuDefs, LoadsTheImagesThenTheUsers) {
    nanotest::TempDir dir("emudefs");
    ASSERT_FALSE(dir.path().empty());
    const std::string root = dir.path();
    ASSERT_TRUE(mkdirs(root + defs::kImageDir));
    ASSERT_TRUE(mkdirs(root + kUserDir));
    ASSERT_TRUE(writeFile(root + defs::kImageDir + "/ppsspp.json", kPpsspp));
    ASSERT_TRUE(writeFile(root + defs::kImageDir + "/retroarch.json", kRetroarch));
    ASSERT_TRUE(writeFile(root + defs::kImageDir + "/broken.json", "{"));
    ASSERT_TRUE(writeFile(root + defs::kImageDir + "/README.md", "not a definition"));
    // The user's: one of its own, one that takes an image definition's id.
    ASSERT_TRUE(writeFile(root + kUserDir + "/duck.json", R"({"schema": 1, "id": "duck", "name": "Duck",
      "kind": "standalone", "systems": ["psx"], "launch": {"linux": [{"id": "duck", "argv": ["/usr/bin/duck"]}]}})"));
    ASSERT_TRUE(writeFile(root + kUserDir + "/ppsspp.json", R"({"schema": 1, "id": "ppsspp", "name": "My PPSSPP",
      "kind": "standalone", "packages": ["my.ppsspp"], "systems": ["psp"],
      "launch": {"linux": [{"id": "ppsspp", "argv": ["/usr/bin/my-ppsspp"]}]}})"));
    ASSERT_TRUE(mkdirs(root + "/usr/bin"));
    ASSERT_TRUE(writeFile(root + "/usr/bin/my-ppsspp", "#!/bin/sh\n", 0755));
    // A file not named after its id, and one with the libretro frontend's: both refused.
    ASSERT_TRUE(writeFile(root + kUserDir + "/ppsspp2.json", kPpsspp));
    ASSERT_TRUE(writeFile(root + kUserDir + "/retroarch.json", R"({"schema": 1, "id": "retroarch", "name": "Mine",
      "kind": "standalone", "systems": ["nes"], "launch": {"linux": [{"id": "ra", "argv": ["/usr/bin/duck"]}]}})"));

    defs::LoadOptions o;
    o.root = root;
    o.userDirs = {kUserDir};
    const defs::LoadResult r = defs::load(o);
    ASSERT_EQ(3u, r.defs.size());
    EXPECT_EQ("ppsspp", r.defs[0].id);   // the image's first, in name order
    EXPECT_EQ("retroarch", r.defs[1].id);
    EXPECT_EQ("duck", r.defs[2].id);
    EXPECT_EQ(defs::Origin::User, r.defs[2].origin);
    // The user's ppsspp is in the shipped one's place, and still found by the shipped one's package.
    EXPECT_EQ("My PPSSPP", r.defs[0].name);
    EXPECT_EQ(defs::Origin::User, r.defs[0].origin);
    EXPECT_EQ(std::string(kUserDir) + "/ppsspp.json", r.defs[0].file);
    EXPECT_EQ(std::string(defs::kImageDir) + "/ppsspp.json", r.defs[0].replaces);
    EXPECT_EQ("my.ppsspp", r.defs[0].packages[0]);
    EXPECT_EQ(&r.defs[0], defs::byPackage(r.defs, "org.ppsspp.ppsspp"));
    EXPECT_EQ("", r.defs[2].replaces);
    EXPECT_EQ(defs::Origin::Image, r.defs[1].origin);
    EXPECT_EQ(&r.defs[1], defs::libretroFrontend(r.defs));
    ASSERT_EQ(3u, r.errors.size());
    EXPECT_NE(std::string::npos, r.errors[0].find("broken.json"));
    EXPECT_NE(std::string::npos, r.errors[1].find("ppsspp2.json"));
    EXPECT_NE(std::string::npos, r.errors[1].find("must be named ppsspp.json"));
    EXPECT_NE(std::string::npos, r.errors[2].find("cannot be replaced"));
}

namespace {

// A root with the shipped PPSSPP and the user's folder, for what one user file changes.
struct UsersFile {
    nanotest::TempDir dir{"emudefs_user"};
    std::string root = dir.path();

    UsersFile() {
        if (root.empty()) return;
        mkdirs(root + defs::kImageDir);
        mkdirs(root + kUserDir);
        mkdirs(root + "/usr/bin");
        writeFile(root + defs::kImageDir + "/ppsspp.json", kPpsspp);
        writeFile(root + "/usr/bin/ppsspp", "#!/bin/sh\n", 0755);
    }
    defs::LoadResult load(const std::string& name, const std::string& text) {
        EXPECT_TRUE(writeFile(root + kUserDir + "/" + name, text));
        defs::LoadOptions o;
        o.root = root;
        o.userDirs = {kUserDir};
        return defs::load(o);
    }
};

bool says(const std::vector<std::string>& lines, const std::string& what) {
    for (const std::string& l : lines)
        if (l.find(what) != std::string::npos) return true;
    return false;
}

}  // namespace

// PR 160: a user's file with a shipped id takes its place only when it can start.
TEST(NanoEmuDefs, AHalfMadeReplacementLeavesTheShippedOne) {
    UsersFile u;
    ASSERT_FALSE(u.root.empty());
    // No launch entry yet, or the key mistyped.
    defs::LoadResult r = u.load("ppsspp.json", R"({"schema": 1, "id": "ppsspp", "name": "Mine", "kind": "standalone",
      "systems": ["psp"], "lunch": {}})");
    ASSERT_EQ(1u, r.defs.size());
    EXPECT_EQ("PPSSPP", r.defs[0].name);
    EXPECT_TRUE(defs::installed(r.defs[0], u.root));
    EXPECT_TRUE(says(r.errors, "no launch.linux entry; the shipped \"ppsspp\" stays"));
    // The program is there but was copied without its executable bit.
    const std::string own = std::string(kUserDir) + "/ppsspp";
    ASSERT_TRUE(mkdirs(u.root + own));
    ASSERT_TRUE(writeFile(u.root + own + "/ppsspp", "#!/bin/sh\n", 0644));
    const std::string mine = R"({"schema": 1, "id": "ppsspp", "name": "Mine", "kind": "standalone", "systems": ["psp"],
      "colour": "red", "launch": {"linux": [{"id": "p", "argv": [")" + own + R"(/ppsspp", "{file.path}"]}]}})";
    r = u.load("ppsspp.json", mine);
    ASSERT_EQ(1u, r.defs.size());
    EXPECT_EQ("PPSSPP", r.defs[0].name);
    EXPECT_TRUE(says(r.errors, "chmod +x"));
    ASSERT_EQ(0, chmod((u.root + own + "/ppsspp").c_str(), 0755));
    r = u.load("ppsspp.json", mine);
    ASSERT_EQ(1u, r.defs.size());
    EXPECT_EQ("Mine", r.defs[0].name);
    EXPECT_TRUE(r.errors.empty());
    EXPECT_TRUE(says(r.notes, "unknown key \"colour\""));   // a replacement's notes are kept too
}

// The user's own build of a shipped emulator keeps its saves on the card while it uses the same settings
// folder; one with a folder of its own has nothing there (CU-CARD-FILES).
TEST(NanoEmuDefs, AReplacementKeepsTheSavesOnTheCard) {
    nanotest::TempDir dir("emudefs");
    ASSERT_FALSE(dir.path().empty());
    const std::string root = dir.path();
    ASSERT_TRUE(mkdirs(root + defs::kImageDir) && mkdirs(root + kUserDir) && mkdirs(root + "/usr/bin"));
    ASSERT_TRUE(writeFile(root + "/usr/bin/ppsspp", "#!/bin/sh\n", 0755));
    ASSERT_TRUE(writeFile(root + defs::kImageDir + "/ppsspp.json",
                          withShared(R"({"base": "config", "rel": "PSP/SAVEDATA", "class": "saves"})")));
    defs::LoadOptions o;
    o.root = root;
    o.userDirs = {kUserDir};
    for (const char* home : {"/storage/.config/ppsspp", "/storage/.config/my-ppsspp"}) {
        ASSERT_TRUE(writeFile(root + kUserDir + "/ppsspp.json",
                              std::string(R"({"schema": 1, "id": "ppsspp", "name": "Mine", "kind": "standalone",
          "systems": ["psp"], "config": {"home": ")") + home + R"("},
          "launch": {"linux": [{"id": "p", "argv": ["/usr/bin/ppsspp"]}]}})"));
        const defs::LoadResult r = defs::load(o);
        ASSERT_EQ(1u, r.defs.size());
        EXPECT_EQ("Mine", r.defs[0].name);
        const bool same = std::string(home) == "/storage/.config/ppsspp";
        EXPECT_EQ(same ? 1u : 0u, r.defs[0].shared.size()) << home;
        EXPECT_EQ(same ? "ppsspp" : "", r.defs[0].cardFolder) << home;
    }
}

// PR 160: what a user's definition says to no effect is said in the log.
TEST(NanoEmuDefs, AUsersDefinitionWithNoEffectSaysWhy) {
    UsersFile u;
    ASSERT_FALSE(u.root.empty());
    // It claims PPSSPP's package: that keeps starting PPSSPP, and this one keeps its other name.
    const defs::LoadResult r = u.load("duck.json", R"({"schema": 1, "id": "duck", "name": "Duck", "kind": "standalone",
      "packages": ["org.ppsspp.ppsspp", "com.example.duck"], "systems": ["psp"], "extention": [".iso"],
      "defaults": [{"system": "psp"}], "launch": {"linux": [{"id": "d", "argv": ["/usr/bin/duck"]}]}})");
    ASSERT_EQ(2u, r.defs.size());
    EXPECT_EQ((std::vector<std::string>{"com.example.duck"}), r.defs[1].packages);
    EXPECT_EQ("ppsspp", defs::byPackage(r.defs, "org.ppsspp.ppsspp")->id);
    EXPECT_TRUE(r.errors.empty());
    ASSERT_EQ(3u, r.notes.size());
    EXPECT_TRUE(says(r.notes, "duck.json: unknown key \"extention\""));
    EXPECT_TRUE(says(r.notes, "package \"org.ppsspp.ppsspp\" is already \"ppsspp\"'s"));
    EXPECT_TRUE(says(r.notes, "/usr/bin/duck is not there"));
}

TEST(NanoEmuDefs, SafeModeLoadsOnlyTheImagesAndNoPorts) {
    nanotest::TempDir dir("emudefs_safe");
    const std::string root = dir.path();
    ASSERT_TRUE(mkdirs(root + defs::kImageDir));
    ASSERT_TRUE(mkdirs(root + kUserDir));
    ASSERT_TRUE(writeFile(root + defs::kImageDir + "/ppsspp.json", kPpsspp));
    ASSERT_TRUE(writeFile(root + defs::kImageDir + "/portmaster.json", R"({"schema": 1, "id": "portmaster",
      "name": "Ports", "kind": "port", "systems": ["ports"], "extensions": [".sh"],
      "launch": {"linux": [{"id": "port", "argv": ["/usr/bin/thimsy-port", "{file.path}"]}]}})"));
    ASSERT_TRUE(writeFile(root + kUserDir + "/duck.json", R"({"schema": 1, "id": "duck", "name": "Duck",
      "kind": "standalone", "systems": ["psx"], "launch": {"linux": [{"id": "duck", "argv": ["/usr/bin/duck"]}]}})"));
    ASSERT_TRUE(writeFile(root + kUserDir + "/myport.json", R"({"schema": 1, "id": "myport", "name": "Mine",
      "kind": "port", "systems": ["ports"], "launch": {"linux": [{"id": "p", "argv": ["/usr/bin/thimsy-port"]}]}})"));

    defs::LoadOptions o;
    o.root = root;
    o.userDirs = {kUserDir};
    EXPECT_EQ(4u, defs::load(o).defs.size());   // a normal boot: all four

    o.safeMode = true;
    const defs::LoadResult safe = defs::load(o);
    ASSERT_EQ(1u, safe.defs.size());   // the image's, without its port; nothing of the user's
    EXPECT_EQ("ppsspp", safe.defs[0].id);
    EXPECT_TRUE(safe.errors.empty());   // set aside, not refused

    EXPECT_TRUE(defs::safeModeOn("1"));
    EXPECT_TRUE(defs::safeModeOn("TRUE"));
    EXPECT_FALSE(defs::safeModeOn(""));
    EXPECT_FALSE(defs::safeModeOn("0"));
}

TEST(NanoEmuDefs, FindsByPackageIdAndPortableKey) {
    std::vector<defs::Definition> all(2);
    std::string error;
    ASSERT_TRUE(defs::parse(kPpsspp, defs::Origin::Image, &all[0], &error)) << error;
    ASSERT_TRUE(defs::parse(kRetroarch, defs::Origin::Image, &all[1], &error)) << error;
    EXPECT_EQ(&all[0], defs::byPackage(all, "org.ppsspp.ppssppgold"));
    EXPECT_EQ(&all[0], defs::byPackage(all, "ppsspp"));
    EXPECT_EQ(&all[0], defs::byPackage(all, "emu:ppsspp"));
    EXPECT_EQ(&all[1], defs::byPackage(all, "com.retroarch.aarch64"));
    EXPECT_EQ(nullptr, defs::byPackage(all, "org.scummvm.scummvm"));
    EXPECT_EQ(nullptr, defs::byPackage(all, ""));
    EXPECT_EQ(&all[1], defs::byId(all, "retroarch"));
}

TEST(NanoEmuDefs, ShowsAnEmulatorOnlyWhereTheDeviceMayRunIt) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(kPpsspp, defs::Origin::Image, &d, &error)) << error;
    EXPECT_TRUE(defs::visibleOn(d, {"rk3566", 2048}));
    EXPECT_FALSE(defs::visibleOn(d, {"RK3326", 2048}));   // a family it is never on
    EXPECT_FALSE(defs::visibleOn(d, {"rk3566", 512}));    // too little memory
    EXPECT_TRUE(defs::visibleOn(d, {"", 0}));             // nothing known: nothing hides it
    d.devices.families = {"rk3588"};
    EXPECT_FALSE(defs::visibleOn(d, {"rk3566", 2048}));   // only on the families it lists
    EXPECT_TRUE(defs::visibleOn(d, {"rk3588", 8192}));
}

TEST(NanoEmuDefs, InstalledMeansItsProgramCanRun) {
    nanotest::TempDir dir("emudefs_bin");
    const std::string root = dir.path();
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(kPpsspp, defs::Origin::Image, &d, &error)) << error;
    EXPECT_FALSE(defs::installed(d, root));
    ASSERT_TRUE(mkdirs(root + "/usr/bin"));
    ASSERT_TRUE(writeFile(root + "/usr/bin/ppsspp", "#!/bin/sh\n", 0644));
    EXPECT_FALSE(defs::installed(d, root));   // not executable
    ASSERT_EQ(0, chmod((root + "/usr/bin/ppsspp").c_str(), 0755));
    EXPECT_TRUE(defs::installed(d, root));
    defs::Definition none;
    EXPECT_FALSE(defs::installed(none, root));   // no Linux entry: Android's alone
}

TEST(NanoEmuDefs, FillsTheArgvTokenByToken) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(kRetroarch, defs::Origin::Image, &d, &error)) << error;
    std::map<std::string, std::string> vars = {
        {"core.path", "/usr/lib/libretro/snes9x_libretro.so"}, {"config", "/storage/.config/retroarch/retroarch.cfg"},
        {"append", "/run/thimsy/append.cfg"}, {"file.path", "/storage/roms/snes/Two Words.sfc"}};
    std::vector<std::string> argv;
    ASSERT_TRUE(defs::argvFor(d.launch[0], vars, &argv, &error)) << error;
    ASSERT_EQ(8u, argv.size());
    EXPECT_EQ("/usr/bin/retroarch", argv[0]);
    EXPECT_EQ("/usr/lib/libretro/snes9x_libretro.so", argv[2]);
    EXPECT_EQ("/storage/roms/snes/Two Words.sfc", argv[7]);   // one argument, spaces and all
    vars.erase("append");
    EXPECT_FALSE(defs::argvFor(d.launch[0], vars, &argv, &error));
    EXPECT_NE(std::string::npos, error.find("{append}"));
    std::string out;
    ASSERT_TRUE(defs::expand("--config={config}", {{"config", "/a b.ini"}}, &out, &error));
    EXPECT_EQ("--config=/a b.ini", out);
}

TEST(NanoEmuDefs, NamesCores) {
    EXPECT_EQ("snes9x", defs::coreFromPath("/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so"));
    EXPECT_EQ("pcsx_rearmed", defs::coreFromPath("pcsx_rearmed_libretro.so"));
    EXPECT_EQ("mesen", defs::coreFromPath("mesen"));
    EXPECT_EQ("", defs::coreFromPath(".so"));
    EXPECT_EQ("", defs::coreFromPath("../x y_libretro.so"));
}

// W40-D2d: an info file's corename, the library_name a core's options file is named by.
TEST(NanoEmuDefs, ReadsAValueFromAnInfoFile) {
    std::string v;
    EXPECT_TRUE(defs::coreInfoValue("display_name = \"x\"\r\ncorename_note = \"y\"\n  corename = \"Beetle PSX HW\"  \r\n",
                                    "corename", &v));
    EXPECT_EQ("Beetle PSX HW", v);
    EXPECT_TRUE(defs::coreInfoValue("corename = plain\n", "corename", &v));
    EXPECT_EQ("plain", v);
    EXPECT_FALSE(defs::coreInfoValue("corename_x = \"a\"\ndisplay_name = \"b\"\n", "corename", &v));
}

TEST(NanoEmuDefs, ReadsACoresExtensionsFromItsInfoFile) {
    EXPECT_EQ((std::vector<std::string>{".bin", ".cue", ".m3u", ".pbp"}),
              defs::parseCoreInfoExtensions("display_name = \"Sony - PlayStation (PCSX ReARMed)\"\r\n"
                                            "supported_extensions_note = \"x\"\n"
                                            "supported_extensions = \"BIN|cue|m3u||pbp|cue\"\n"));
    EXPECT_TRUE(defs::parseCoreInfoExtensions("corename = \"x\"\n").empty());

    nanotest::TempDir dir("emudefs_info");
    const std::string root = dir.path();
    ASSERT_TRUE(mkdirs(root + "/usr/share/libretro/info"));
    ASSERT_TRUE(writeFile(root + "/usr/share/libretro/info/pcsx_rearmed_libretro.info",
                          "supported_extensions = \"bin|cue|img|mdf|pbp|toc|cbn|m3u|chd|iso|exe\"\n"));
    ASSERT_TRUE(writeFile(root + "/usr/share/libretro/info/discsonly_libretro.info",
                          "supported_extensions = \"cue|iso|mds|ccd|zip|chd\"\n"));
    defs::Definition ra;
    std::string error;
    ASSERT_TRUE(defs::parse(kRetroarch, defs::Origin::Image, &ra, &error)) << error;

    // The multi-disc rule (nano-144 e78560cd, NanoDiscs): a core that opens .m3u gets the playlist,
    // any other gets the chosen disc's own file.
    const std::string pcsx = defs::joinExtensions(defs::extensionsFor(ra, "pcsx_rearmed_libretro_android.so", root));
    EXPECT_TRUE(nanodiscs::extsAccept(pcsx, "/storage/roms/psx/Game.m3u"));
    // discsonly: a test core whose info lists no .m3u (Android dropped YabaSanshiro at yaba49).
    const std::string yaba = defs::joinExtensions(defs::extensionsFor(ra, "discsonly_libretro_android.so", root));
    EXPECT_FALSE(yaba.empty());
    EXPECT_FALSE(nanodiscs::extsAccept(yaba, "/storage/roms/saturn/Game.m3u"));
    EXPECT_TRUE(nanodiscs::extsAccept(yaba, "/storage/roms/saturn/Game (Disc 1).cue"));
    // No info file: nothing known.
    EXPECT_TRUE(defs::extensionsFor(ra, "opera_libretro_android.so", root).empty());

    // A standalone's are its own list.
    defs::Definition pp;
    ASSERT_TRUE(defs::parse(kPpsspp, defs::Origin::Image, &pp, &error)) << error;
    EXPECT_EQ(".iso,.cso,.pbp", defs::joinExtensions(defs::extensionsFor(pp, "", root)));
}

namespace {

std::string configRotation(const std::string& values, const std::string& file = "") {
    return withEntryKey("rotation", R"({"mode": "config")" + (file.empty() ? "" : ", \"file\": \"" + file + "\"")
                                    + ", \"values\": " + values + "}");
}

const char kFourRotations[] = R"({"0": {"scummvm": {"rotation_mode": "0"}},
    "90": {"scummvm": {"rotation_mode": "270"}, "extra": {"x": "1"}},
    "180": {"scummvm": {"rotation_mode": "180"}}, "270": {"scummvm": {"rotation_mode": "90"}}})";

}  // namespace

// W40-D2e: a config rotation names its file and the settings for each of the four rotations.
TEST(NanoEmuDefs, ReadsAConfigRotation) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(configRotation(kFourRotations), defs::Origin::Image, &d, &error)) << error;
    const defs::Rotation& r = d.launch[0].rotation;
    EXPECT_EQ("config", r.mode);
    EXPECT_EQ("{config}", r.file);   // the default
    ASSERT_EQ(4u, r.values.size());
    ASSERT_EQ(2u, r.values.at(90).size());
    EXPECT_EQ("scummvm", r.values.at(90)[0].section);
    EXPECT_EQ("rotation_mode", r.values.at(90)[0].key);
    EXPECT_EQ("270", r.values.at(90)[0].value);
    EXPECT_EQ("extra", r.values.at(90)[1].section);
    ASSERT_TRUE(defs::parse(configRotation(kFourRotations, "{home}/x.ini"), defs::Origin::Image, &d, &error)) << error;
    EXPECT_EQ("{home}/x.ini", d.launch[0].rotation.file);
}

// CU-APPS-TURN-5: SDL turns the window, and the program's own turn is written as off.
TEST(NanoEmuDefs, ReadsAnSdlRotationWithSettings) {
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(withEntryKey("rotation", std::string(R"({"mode": "sdl", "values": )") + kFourRotations + "}"),
                            defs::Origin::Image, &d, &error)) << error;
    EXPECT_EQ("sdl", d.launch[0].rotation.mode);
    EXPECT_EQ("{config}", d.launch[0].rotation.file);
    EXPECT_EQ(4u, d.launch[0].rotation.values.size());
}

TEST(NanoEmuDefs, RefusesAConfigRotationThatBreaksTheRules) {
    // Every rotation given; only the four.
    EXPECT_NE("(accepted)", refusal(configRotation(R"({"0": {"s": {"k": "0"}}, "90": {"s": {"k": "1"}}})")));
    EXPECT_NE("(accepted)", refusal(configRotation(R"({"0": {"s": {"k": "0"}}, "90": {"s": {"k": "1"}},
        "180": {"s": {"k": "2"}}, "270": {"s": {"k": "3"}}, "45": {"s": {"k": "4"}}})")));
    // Names and values: no brackets, no '=' or newline, strings only, something set.
    EXPECT_NE("(accepted)", refusal(configRotation(R"({"0": {"s]": {"k": "0"}}, "90": {"s": {"k": "1"}},
        "180": {"s": {"k": "2"}}, "270": {"s": {"k": "3"}}})")));
    EXPECT_NE("(accepted)", refusal(configRotation(R"({"0": {"s": {"k=x": "0"}}, "90": {"s": {"k": "1"}},
        "180": {"s": {"k": "2"}}, "270": {"s": {"k": "3"}}})")));
    EXPECT_NE("(accepted)", refusal(configRotation(R"({"0": {"s": {"k": "0\nx"}}, "90": {"s": {"k": "1"}},
        "180": {"s": {"k": "2"}}, "270": {"s": {"k": "3"}}})")));
    EXPECT_NE("(accepted)", refusal(configRotation(R"({"0": {"s": {"k": 0}}, "90": {"s": {"k": "1"}},
        "180": {"s": {"k": "2"}}, "270": {"s": {"k": "3"}}})")));
    EXPECT_NE("(accepted)", refusal(configRotation(R"({"0": {}, "90": {"s": {"k": "1"}},
        "180": {"s": {"k": "2"}}, "270": {"s": {"k": "3"}}})")));
    // The file: an absolute path or a placeholder's.
    EXPECT_NE("(accepted)", refusal(configRotation(kFourRotations, "relative.ini")));
    EXPECT_NE("(accepted)", refusal(configRotation(kFourRotations, "{nope}/x.ini")));
    // Modes none and hook take neither key, sdl only a whole set; a user definition never writes a file.
    for (const char* mode : {"none", "hook"})
        EXPECT_NE("(accepted)", refusal(withEntryKey("rotation", std::string(R"({"mode": ")") + mode
                                                     + R"(", "values": )" + kFourRotations + "}"))) << mode;
    EXPECT_NE("(accepted)", refusal(withEntryKey("rotation", R"({"mode": "sdl", "file": "/x.ini"})")));
    EXPECT_NE("(accepted)", refusal(withEntryKey("rotation", std::string(R"({"mode": "sdl", "values": )")
                                                 + kFourRotations + "}"), defs::Origin::User));
    EXPECT_NE("(accepted)", refusal(withEntryKey("rotation", R"({"mode": "sdl", "values": {}})")));
    EXPECT_NE("(accepted)", refusal(configRotation(kFourRotations), defs::Origin::User));
    EXPECT_EQ("(accepted)", refusal(withEntryKey("rotation", R"({"mode": "sdl"})"), defs::Origin::User));
}

// CU-BROWSER: "browser": true (kind app only) and {url} as a whole argv item, filled with the page
// as one argument or dropped when the launch has none.
TEST(NanoEmuDefs, BrowserDefinitionAndUrlPlaceholder) {
    const char* kCog = R"({"schema": 1, "id": "cog", "name": "Cog", "kind": "app", "browser": true,
        "launch": {"linux": [{"id": "browser", "argv": ["/usr/libexec/thimsy/cog-start", "{url}"]}]}})";
    defs::Definition d;
    std::string error;
    ASSERT_TRUE(defs::parse(kCog, defs::Origin::Image, &d, &error)) << error;
    EXPECT_TRUE(d.browser);
    std::vector<std::string> argv;
    ASSERT_TRUE(defs::argvFor(d.launch[0], {{"url", "https://example.com/a b"}}, &argv, &error)) << error;
    EXPECT_EQ(argv, (std::vector<std::string>{"/usr/libexec/thimsy/cog-start", "https://example.com/a b"}));
    ASSERT_TRUE(defs::argvFor(d.launch[0], {}, &argv, &error)) << error;
    EXPECT_EQ(argv, (std::vector<std::string>{"/usr/libexec/thimsy/cog-start"}));   // dropped, not empty
    EXPECT_FALSE(defs::knownPlaceholder("url"));

    auto variant = [](const std::string& kind, const std::string& browser, const std::string& argvJson,
                      const std::string& envJson = "{}") {
        return std::string(R"({"schema": 1, "id": "x", "name": "X", "kind": )") + kind +
               R"(, "browser": )" + browser + R"(, "systems": ["nes"], "launch": {"linux": [{"id": "a", "argv": )" +
               argvJson + R"(, "env": )" + envJson + "}]}}";
    };
    // {url} only in a browser app definition, as a whole item, never in env.
    EXPECT_EQ("(accepted)", refusal(variant(R"("app")", "true", R"(["/usr/bin/x", "{url}"])")));
    EXPECT_NE("(accepted)", refusal(variant(R"("app")", "false", R"(["/usr/bin/x", "{url}"])")));
    EXPECT_NE("(accepted)", refusal(variant(R"("standalone")", "true", R"(["/usr/bin/x", "{url}"])")));
    EXPECT_NE("(accepted)", refusal(variant(R"("app")", "true", R"(["/usr/bin/x", "--url={url}"])")));
    EXPECT_NE("(accepted)", refusal(variant(R"("app")", "true", R"(["/usr/bin/x", "{url}/y"])")));
    EXPECT_NE("(accepted)", refusal(variant(R"("app")", "true", R"(["/usr/bin/x"])", R"({"U": "{url}"})")));
    EXPECT_NE("(accepted)", refusal(variant(R"("app")", R"("yes")", R"(["/usr/bin/x"])")));
    EXPECT_EQ("(accepted)", refusal(variant(R"("app")", "false", R"(["/usr/bin/x"])")));
}
