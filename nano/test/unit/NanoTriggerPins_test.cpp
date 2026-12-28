// Xbox-style triggers (NanoTriggerPins.h): the emulators' saved L2/R2 key pins (104/105) moved to the
// trigger axes, each case on its own, with the owner's Cube files of 2026-12-15 (the l2dump) where
// there is one; then the run over a scratch folder: once per emulator (recorded in the sidecar),
// never while the emulator runs, Azahar at every run.

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "NanoJson.h"
#include "NanoOwnedFiles.h"
#include "NanoTriggerPins.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void put(const std::string& path, const std::string& text) {
    for (size_t i = 1; i < path.size(); i++)
        if (path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    std::ofstream(path, std::ios::binary) << text;
}

// The owner's retroarch.cfg, the lines that matter (l2dump/retroarch.cfg 298-299, 1494-1530, 2822-2823).
const char kRaOwner[] =
    "input_load_state_axis = \"nul\"\n"
    "input_load_state_btn = \"104\"\n"
    "input_player1_l2 = \"nul\"\n"
    "input_player1_l2_axis = \"nul\"\n"
    "input_player1_l2_btn = \"104\"\n"
    "input_player1_l2_mbtn = \"nul\"\n"
    "input_player1_r2 = \"nul\"\n"
    "input_player1_r2_axis = \"nul\"\n"
    "input_player1_r2_btn = \"105\"\n"
    "input_player1_r2_mbtn = \"nul\"\n"
    "input_save_state_axis = \"nul\"\n"
    "input_save_state_btn = \"105\"\n";
const char kRaOwnerAfter[] =
    "input_load_state_axis = \"+6\"\n"
    "input_load_state_btn = \"nul\"\n"
    "input_player1_l2 = \"nul\"\n"
    "input_player1_l2_axis = \"nul\"\n"
    "input_player1_l2_btn = \"nul\"\n"
    "input_player1_l2_mbtn = \"nul\"\n"
    "input_player1_r2 = \"nul\"\n"
    "input_player1_r2_axis = \"nul\"\n"
    "input_player1_r2_btn = \"nul\"\n"
    "input_player1_r2_mbtn = \"nul\"\n"
    "input_save_state_axis = \"+7\"\n"
    "input_save_state_btn = \"nul\"\n";

// The owner's GCPadNew.ini (l2dump/dolphin/GCPadNew.ini), as Dolphin's detect made it.
const std::string kGcPad = std::string("[GCPad1]\n") +
    "Device = Android/1/Xbox Wireless Controller\n"
    "Triforce/Coin = Select\n"
    "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n"
    "Buttons/A = `Button A`\n"
    "Buttons/Z = `Button L1`\n"
    "C-Stick/Left = `Axis 11-`\n"
    "Triggers/L = `Button L2`\n"
    "Triggers/R = `Button R2`\n"
    "Triggers/L-Analog = `Axis 17+`&`Axis 23+`\n"
    "Triggers/R-Analog = `Axis 18+`&`Axis 22+`\n"
    "D-Pad/Up = `Axis 16-`\n"
    "[GCPad2]\n"
    "Device = Android/1/Xbox Wireless Controller\n"
    "[GCPad3]\n"
    "Device = Android/1/Xbox Wireless Controller\n"
    "[GCPad4]\n"
    "Device = Android/1/Xbox Wireless Controller\n";

// An Azahar preferences file after its Auto-map (InputBindingSetting.kt applyDefaultButtonMapping:
// an int per key, the setting's text, its reverse mapping), beside the Thimsy hotkey sets.
const char kAzaharAutoMapped[] =
    "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n"
    "<map>\n"
    "    <string name=\"button_a\">Xbox Wireless Controller: Button B</string>\n"
    "    <int name=\"InputMapping_HostAxis_104\" value=\"707\" />\n"
    "    <string name=\"button_zl\">Button L2</string>\n"
    "    <string name=\"InputMapping_ReverseMapping_button_zl\">InputMapping_HostAxis_104</string>\n"
    "    <int name=\"InputMapping_HostAxis_105\" value=\"708\" />\n"
    "    <string name=\"button_zr\">Button R2</string>\n"
    "    <string name=\"InputMapping_ReverseMapping_button_zr\">InputMapping_HostAxis_105</string>\n"
    "    <set name=\"InputMapping_HostAxis_132\">\n"
    "        <string>10005</string>\n"
    "    </set>\n"
    "</map>\n";
const char kAzaharOnAxes[] =
    "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n"
    "<map>\n"
    "    <string name=\"button_a\">Xbox Wireless Controller: Button B</string>\n"
    "    <string name=\"button_zl\">Axis 17+</string>\n"
    "    <string name=\"InputMapping_ReverseMapping_button_zl\">InputMapping_HostAxis_17</string>\n"
    "    <string name=\"button_zr\">Axis 18+</string>\n"
    "    <string name=\"InputMapping_ReverseMapping_button_zr\">InputMapping_HostAxis_18</string>\n"
    "    <set name=\"InputMapping_HostAxis_132\">\n"
    "        <string>10005</string>\n"
    "    </set>\n"
    "    <int name=\"InputMapping_HostAxis_17_GuestButton\" value=\"707\" />\n"
    "    <int name=\"InputMapping_HostAxis_17_GuestOrientation\" value=\"0\" />\n"
    "    <boolean name=\"InputMapping_HostAxis_17_Inverted\" value=\"false\" />\n"
    "    <int name=\"InputMapping_HostAxis_18_GuestButton\" value=\"708\" />\n"
    "    <int name=\"InputMapping_HostAxis_18_GuestOrientation\" value=\"0\" />\n"
    "    <boolean name=\"InputMapping_HostAxis_18_Inverted\" value=\"false\" />\n"
    "</map>\n";

// The places of a scratch install under t.
trigpins::Places places(const nanotest::TempDir& t) {
    trigpins::Places p;
    p.raConfigs = {t / "ra/files/retroarch.cfg", t / "card/retroarch/retroarch.cfg"};
    p.raDefaultConfigDir = t / "ra/config";
    p.dolphinConfigDirs = {t / "dolphin/Config"};
    p.ppssppSystemDir = t / "PSP/SYSTEM";
    p.seedlessKeymaps = {t / "seedless/keymap.xml"};
    p.seedlessConfig = t / "seedless/seedless_config.xml";
    p.yabaKeymaps = {t / "yaba/keymap_v2.json", t / "yaba/keymap_player2_v2.json"};
    p.azaharPrefs = t / "azahar/prefs.xml";
    p.azaharConfigDir = t / "azahar/user/config";
    p.sidecar = t / "owned.json";
    return p;
}

// Azahar 2127.1.1's own default config.ini (default_ini.h) with `binds` ("key = value" lines) put on its
// "key =" lines, as Azahar's settings writer leaves them.
std::string azaharIni(const std::vector<std::pair<std::string, std::string>>& binds) {
    std::string t = slurp(nanotest::fixture("azahar/config-2127.1.1-default.ini"));
    for (const auto& b : binds) {
        const size_t at = t.find("\n" + b.first + " =\n");
        if (at == std::string::npos) return std::string();
        t.replace(at + 1, b.first.size() + 2, b.first + " = " + b.second);
    }
    return t;
}
const char kZlKey[] = "engine:gamepad,code:104";
const char kZrKey[] = "engine:gamepad,code:105";
const char kZlAxis[] = "engine:gamepad,axis:17,threshold:0.5,direction:1";
const char kZrAxis[] = "engine:gamepad,axis:18,threshold:0.5,direction:1";

}  // namespace

// ---- RetroArch ----

TEST(TriggerPinsRetroArch, TheOwnersPinsAndStateHotkeys) {
    // Player 1's L2/R2 pins become nul (the pad's autoconfig, +6/+7, decides); Select + L2 / R2
    // (load / save state) move to the axes +6 / +7.
    std::string t = kRaOwner;
    EXPECT_TRUE(trigpins::retroarchPins(&t));
    EXPECT_EQ(std::string(kRaOwnerAfter), t);
    EXPECT_FALSE(trigpins::retroarchPins(&t));   // a second run changes nothing
}

TEST(TriggerPinsRetroArch, TheUsersOwnBindsStay) {
    const std::string mine =
        "input_player1_l2_btn = \"99\"\ninput_player1_l2_axis = \"nul\"\n"     // L2 on a face button
        "input_player1_r2_btn = \"105\"\ninput_player1_r2_axis = \"+9\"\n"    // an axis of the user's own as well
        "input_player2_l2_btn = \"104\"\ninput_player2_l2_axis = \"-3\"\n"
        "input_player1_l2_mbtn = \"104\"\n"                                     // a mouse button, not a key
        "input_rewind_btn = \"1104\"\n"
        "video_driver = \"104\"\n";
    std::string t = mine;
    EXPECT_FALSE(trigpins::retroarchPins(&t));
    EXPECT_EQ(mine, t);
}

// The save and load hotkeys Thimsy took out (DECISIONS.md CU-ARCD-RA-MENU-3) are not put back.
TEST(TriggerPinsRetroArch, StateHotkeysTakenOutStayOut) {
    const std::string out =
        "input_enable_hotkey_btn = \"nul\"\n"
        "input_load_state_axis = \"nul\"\ninput_load_state_btn = \"nul\"\n"
        "input_save_state_axis = \"nul\"\ninput_save_state_btn = \"nul\"\n";
    std::string t = out;
    EXPECT_FALSE(trigpins::retroarchPins(&t));
    EXPECT_EQ(out, t);
}

TEST(TriggerPinsRetroArch, OtherBindsOnTheTriggerKeysMoveToTheAxis) {
    // A player's swapped triggers and a face button on L2 keep working from the axis; a hotkey with no
    // axis line gets one after it; any player's pins (an override's player 2) become nul.
    std::string t =
        "input_player1_l2_btn = \"105\"\n"
        "input_player1_l2_axis = \"nul\"\n"
        "input_player1_a_btn = \"104\"\n"
        "input_player2_r2_btn = \"105\"\n"
        "input_toggle_fast_forward_btn = \"105\"\n"
        "input_enable_hotkey_btn = \"109\"";
    EXPECT_TRUE(trigpins::retroarchPins(&t));
    EXPECT_EQ(std::string("input_player1_l2_btn = \"nul\"\n"
                          "input_player1_l2_axis = \"+7\"\n"
                          "input_player1_a_btn = \"nul\"\n"
                          "input_player1_a_axis = \"+6\"\n"
                          "input_player2_r2_btn = \"nul\"\n"
                          "input_toggle_fast_forward_btn = \"nul\"\n"
                          "input_toggle_fast_forward_axis = \"+7\"\n"
                          "input_enable_hotkey_btn = \"109\""), t);
}

TEST(TriggerPinsRetroArch, LineEndsAndTheLastLineAreKept) {
    std::string t = "a = \"1\"\r\ninput_save_state_btn = \"105\"";
    EXPECT_TRUE(trigpins::retroarchPins(&t));
    EXPECT_EQ(std::string("a = \"1\"\r\ninput_save_state_btn = \"nul\"\ninput_save_state_axis = \"+7\""), t);
    std::string crlf = "input_load_state_btn = \"104\"\r\ninput_load_state_axis = \"nul\"\r\n";
    EXPECT_TRUE(trigpins::retroarchPins(&crlf));
    EXPECT_EQ(std::string("input_load_state_btn = \"nul\"\r\ninput_load_state_axis = \"+6\"\r\n"), crlf);
}

TEST(TriggerPinsRetroArch, AHandEditedConfigIsReadAsRetroArchReadsIt) {
    // Indented, without quotes, a note after the value; a comment is no setting. Of two lines with one key
    // the first counts: the later save_state line is dead, and moving it would put Save State on R2.
    std::string t =
        "  input_player1_l2_btn = 104\n"
        "input_player1_a_btn = \"105\" # firm pull\n"
        "# input_player1_r2_btn = \"105\"\n"
        "input_save_state_btn = \"99\"\n"
        "input_save_state_btn = \"105\"\n"
        "input_load_state_btn = \"104\"\n"
        "input_load_state_axis = \"nul\"\n"
        "input_load_state_axis = \"+9\"\n";
    EXPECT_TRUE(trigpins::retroarchPins(&t));
    EXPECT_EQ(std::string("  input_player1_l2_btn = \"nul\"\n"
                          "input_player1_a_btn = \"nul\" # firm pull\n"
                          "input_player1_a_axis = \"+7\"\n"
                          "# input_player1_r2_btn = \"105\"\n"
                          "input_save_state_btn = \"99\"\n"
                          "input_save_state_btn = \"105\"\n"
                          "input_load_state_btn = \"nul\"\n"
                          "input_load_state_axis = \"+6\"\n"
                          "input_load_state_axis = \"+9\"\n"), t);
    EXPECT_FALSE(trigpins::retroarchPins(&t));
}

// ---- Dolphin ----

TEST(TriggerPinsDolphin, TheOwnersGameCubePad) {
    // The digital L/R click comes from the axis (at Triggers/Threshold, 90 by default); the analog
    // lines and everything else stay.
    std::string t = kGcPad;
    EXPECT_TRUE(trigpins::dolphinPins(&t, "Xbox Wireless Controller"));
    std::string want = kGcPad;
    want.replace(want.find("`Button L2`"), 11, "`Axis 17+`");
    want.replace(want.find("`Button R2`"), 11, "`Axis 18+`");
    EXPECT_EQ(want, t);
    EXPECT_FALSE(trigpins::dolphinPins(&t, "Xbox Wireless Controller"));
}

TEST(TriggerPinsDolphin, QualifiedTokensAndOtherDevices) {
    const std::string in =
        "[Wiimote1]\r\n"
        "Device = Android/0/Some Other Pad\r\n"
        "Classic/Triggers/L = `Button L2`\r\n"                                                  // another pad's: stays
        "Classic/Triggers/R = `Android/2/Xbox Wireless Controller:Button R2` | `Button R1`\r\n"   // names the pad
        "[Profile]\r\n"
        "Device = Android/3/Xbox Wireless Controller\r\n"
        "Triggers/L = (`Button L2` & !`Button A`)\r\n"
        "Buttons/Z = `Android/0/Some Other Pad:Button L2`\r\n";
    std::string t = in;
    EXPECT_TRUE(trigpins::dolphinPins(&t, "Xbox Wireless Controller"));
    EXPECT_EQ(std::string("[Wiimote1]\r\n"
                          "Device = Android/0/Some Other Pad\r\n"
                          "Classic/Triggers/L = `Button L2`\r\n"
                          "Classic/Triggers/R = `Android/2/Xbox Wireless Controller:Axis 18+` | `Button R1`\r\n"
                          "[Profile]\r\n"
                          "Device = Android/3/Xbox Wireless Controller\r\n"
                          "Triggers/L = (`Axis 17+` & !`Button A`)\r\n"
                          "Buttons/Z = `Android/0/Some Other Pad:Button L2`\r\n"), t);
    // A pad given another name (gammapad's device_name): only that one.
    std::string other = kGcPad;
    EXPECT_FALSE(trigpins::dolphinPins(&other, "My Pad"));
    EXPECT_EQ(kGcPad, other);
}

// ---- PPSSPP ----

TEST(TriggerPinsPpsspp, FastForwardAndPauseKeepOnlyTheAxes) {
    // The owner's (l2dump/ppsspp_controls.ini) and the shipped payload's lines; a byte order mark kept.
    std::string t = std::string("\xEF\xBB\xBF") + "[General]\nX = 10-104\n[ControlMapping]\n"
        "Fast-forward = 10-4036,10-105,10-4044,1-136,0-136\n"
        "Pause = 10-4034,10-104,10-4046,0-4\n"
        "Rewind = 10-4036,10-105,1-62\n";
    EXPECT_TRUE(trigpins::ppssppPins(&t));
    EXPECT_EQ(std::string("\xEF\xBB\xBF") + "[General]\nX = 10-104\n[ControlMapping]\n"
              "Fast-forward = 10-4036,10-4044,1-136,0-136\n"
              "Pause = 10-4034,10-4046,0-4\n"
              "Rewind = 10-4036,1-62\n", t);
    EXPECT_FALSE(trigpins::ppssppPins(&t));
}

TEST(TriggerPinsPpsspp, AUsersOwnKeyBindMovesToTheAxis) {
    std::string t = "[ControlMapping]\r\nCircle = 10-104\r\nL = 10-102:10-105,11-104\r\nCross = 10-96,10-96\r\n";
    EXPECT_TRUE(trigpins::ppssppPins(&t));
    // A second pad's (11-) is its own; a list with no trigger key is left exactly as it is.
    EXPECT_EQ(std::string("[ControlMapping]\r\nCircle = 10-4034\r\nL = 10-102:10-4036,11-104\r\nCross = 10-96,10-96\r\n"), t);
}

// ---- Azahar ----

TEST(TriggerPinsAzahar, AutoMappedZlZrGoToTheAxes) {
    std::string t = kAzaharAutoMapped;
    std::vector<std::string> left;
    EXPECT_TRUE(trigpins::azaharPins(&t, &left));
    EXPECT_EQ(std::string(kAzaharOnAxes), t);
    EXPECT_TRUE(left.empty());
    EXPECT_FALSE(trigpins::azaharPins(&t, &left));   // nothing on the keys any more
}

TEST(TriggerPinsAzahar, ASetKeepsItsOtherButtons) {
    // A key mapped by hand (a set): ZL leaves it, A (700) stays and is named; the bare
    // InputMapping_HostAxis_17 (keycode 17's set) is never written.
    std::string t =
        "<map>\n"
        "    <set name=\"InputMapping_HostAxis_104\">\n"
        "        <string>707</string>\n"
        "        <string>700</string>\n"
        "    </set>\n"
        "</map>\n";
    std::vector<std::string> left;
    EXPECT_TRUE(trigpins::azaharPins(&t, &left));
    EXPECT_EQ(std::string("<map>\n"
                          "    <set name=\"InputMapping_HostAxis_104\">\n"
                          "        <string>700</string>\n"
                          "    </set>\n"
                          "    <int name=\"InputMapping_HostAxis_17_GuestButton\" value=\"707\" />\n"
                          "    <int name=\"InputMapping_HostAxis_17_GuestOrientation\" value=\"0\" />\n"
                          "    <boolean name=\"InputMapping_HostAxis_17_Inverted\" value=\"false\" />\n"
                          "    <string name=\"button_zl\">Axis 17+</string>\n"
                          "    <string name=\"InputMapping_ReverseMapping_button_zl\">InputMapping_HostAxis_17</string>\n"
                          "</map>\n"), t);
    EXPECT_EQ(1u, left.size());
    EXPECT_EQ(std::string::npos, t.find("name=\"InputMapping_HostAxis_17\""));
}

TEST(TriggerPinsAzahar, AnAxisTheUserBoundElsewhereKeepsTheKey) {
    // The left trigger already presses L (773) by the user's choice: ZL stays on key 104, named.
    const std::string in =
        "<map>\n"
        "    <int name=\"InputMapping_HostAxis_17_GuestButton\" value=\"773\" />\n"
        "    <int name=\"InputMapping_HostAxis_104\" value=\"707\" />\n"
        "</map>\n";
    std::string t = in;
    std::vector<std::string> left;
    EXPECT_FALSE(trigpins::azaharPins(&t, &left));
    EXPECT_EQ(in, t);
    EXPECT_EQ(1u, left.size());
    // ZL already on the axis by a pull (orientation 1, inverted: what Azahar writes) and on the key
    // too: only the key's binding goes, the user's axis entries stay as they are.
    std::string both =
        "<map>\n"
        "    <int name=\"InputMapping_HostAxis_17_GuestOrientation\" value=\"1\" />\n"
        "    <int name=\"InputMapping_HostAxis_17_GuestButton\" value=\"707\" />\n"
        "    <boolean name=\"InputMapping_HostAxis_17_Inverted\" value=\"true\" />\n"
        "    <int name=\"InputMapping_HostAxis_104\" value=\"707\" />\n"
        "</map>\n";
    EXPECT_TRUE(trigpins::azaharPins(&both, &left));
    EXPECT_EQ(std::string("<map>\n"
                          "    <int name=\"InputMapping_HostAxis_17_GuestOrientation\" value=\"1\" />\n"
                          "    <int name=\"InputMapping_HostAxis_17_GuestButton\" value=\"707\" />\n"
                          "    <boolean name=\"InputMapping_HostAxis_17_Inverted\" value=\"true\" />\n"
                          "    <string name=\"button_zl\">Axis 17+</string>\n"
                          "    <string name=\"InputMapping_ReverseMapping_button_zl\">InputMapping_HostAxis_17</string>\n"
                          "</map>\n"), both);
}

TEST(TriggerPinsAzahar, TheOwnersFileHasNothingToMove) {
    // l2dump: only button_a and InputMapping_HostAxis_97, an empty set for 96.
    const std::string in =
        "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
        "    <string name=\"button_a\">Xbox Wireless Controller: Button B</string>\n"
        "    <set name=\"InputMapping_HostAxis_96\" />\n"
        "    <set name=\"InputMapping_HostAxis_97\">\n        <string>700</string>\n    </set>\n"
        "</map>\n";
    std::string t = in;
    EXPECT_FALSE(trigpins::azaharPins(&t, nullptr));
    EXPECT_EQ(in, t);
}

// Azahar 2127.0 on: config.ini's [Controls] (InputMappingSetting.kt). Auto-map on the Xbox pad
// (GamepadHelper.commonButtonMappings) puts ZL/ZR on KEYCODE_BUTTON_L2/R2.
TEST(TriggerPinsAzahar, Config2127AutoMappedZlZrGoToTheAxes) {
    const std::string in = azaharIni({{"button_a", "engine:gamepad,code:97"}, {"button_zl", kZlKey}, {"button_zr", kZrKey},
                                      {"hotkey_quicksave", "engine:gamepad,code:132"}});
    ASSERT_FALSE(in.empty());
    std::string t = in;
    std::vector<std::string> left;
    EXPECT_TRUE(trigpins::azaharIniPins(&t, &left));
    EXPECT_EQ(azaharIni({{"button_a", "engine:gamepad,code:97"}, {"button_zl", kZlAxis}, {"button_zr", kZrAxis},
                         {"hotkey_quicksave", "engine:gamepad,code:132"}}), t);
    EXPECT_TRUE(left.empty());
    EXPECT_FALSE(trigpins::azaharIniPins(&t, &left));   // nothing on the keys any more
    // The default file (nothing bound) and the file before 2127 (no [Controls] binds) are left alone.
    std::string def = azaharIni({});
    EXPECT_FALSE(trigpins::azaharIniPins(&def, &left));
    EXPECT_EQ(azaharIni({}), def);
}

TEST(TriggerPinsAzahar, Config2127AnAxisTheUserBoundElsewhereKeepsTheKey) {
    // The left trigger already presses L by the user's choice: ZL stays on key 104, named. The other
    // way (direction -1) is not the trigger's, so ZR moves; a hotkey on 105 is named, not moved.
    const std::string in = azaharIni({{"button_l", "engine:gamepad,axis:17,threshold:0.5,direction:1"},
                                      {"button_zl", kZlKey}, {"button_zr", kZrKey},
                                      {"cstick_up", "engine:gamepad,axis:18,direction:-1"},
                                      {"hotkey_swap", "engine:gamepad,code:105"}});
    std::string t = in;
    std::vector<std::string> left;
    EXPECT_TRUE(trigpins::azaharIniPins(&t, &left));
    EXPECT_EQ(azaharIni({{"button_l", "engine:gamepad,axis:17,threshold:0.5,direction:1"},
                         {"button_zl", kZlKey}, {"button_zr", kZrAxis},
                         {"cstick_up", "engine:gamepad,axis:18,direction:-1"},
                         {"hotkey_swap", "engine:gamepad,code:105"}}), t);
    ASSERT_EQ(2u, left.size());
    EXPECT_EQ("button_zl stays on key 104: axis 17 presses button_l", left[0]);
    EXPECT_EQ("hotkey_swap is on key 105, which the triggers no longer send", left[1]);
}

TEST(TriggerPinsAzahar, Config2127LineEndsAndOtherSections) {
    // CRLF kept; only [Controls] counts (a key of that name elsewhere is not a binding). Azahar's own
    // reader would take the key from any section, but it always writes these keys under [Controls], so
    // the difference is deliberate and only a hand-edited file shows it.
    std::string t = "[Core]\r\nbutton_zl = engine:gamepad,code:104\r\n[Controls]\r\nbutton_zl =engine:gamepad,code:104\r\n"
                    "button_zr = engine:keyboard,code:105";
    EXPECT_TRUE(trigpins::azaharIniPins(&t, nullptr));
    EXPECT_EQ(std::string("[Core]\r\nbutton_zl = engine:gamepad,code:104\r\n[Controls]\r\nbutton_zl =") + kZlAxis +
              "\r\nbutton_zr = engine:keyboard,code:105", t);
}

TEST(TriggerPinsAzahar, Config2127AnAxisWithNoDirectionTakesNothing) {
    // Azahar ignores an axis binding without a direction (InputMappingManager.register keys axes by axis
    // and direction), and direction 2 never matches a pushed axis: neither keeps ZL / ZR off the axes.
    const std::string in = azaharIni({{"button_l", "engine:gamepad,axis:17,threshold:0.5"},
                                      {"button_r", "engine:gamepad,axis:18,threshold:0.5,direction:2"},
                                      {"button_zl", kZlKey}, {"button_zr", kZrKey}});
    std::string t = in;
    std::vector<std::string> left;
    EXPECT_TRUE(trigpins::azaharIniPins(&t, &left));
    EXPECT_EQ(azaharIni({{"button_l", "engine:gamepad,axis:17,threshold:0.5"},
                         {"button_r", "engine:gamepad,axis:18,threshold:0.5,direction:2"},
                         {"button_zl", kZlAxis}, {"button_zr", kZrAxis}}), t);
    EXPECT_TRUE(left.empty());
    // "+1" is direction 1 to Azahar (toIntOrNull): that one does keep ZL on its key.
    t = azaharIni({{"button_l", "engine:gamepad,axis:17,threshold:0.5,direction:+1"}, {"button_zl", kZlKey}});
    left.clear();
    EXPECT_FALSE(trigpins::azaharIniPins(&t, &left));
    ASSERT_EQ(1u, left.size());
    EXPECT_EQ("button_zl stays on key 104: axis 17 presses button_l", left[0]);
}

TEST(TriggerPinsAzahar, Config2127AsAzaharResavesIt) {
    // config.ini as Azahar re-saves it after Auto-map on the Xbox pad (ini4j: "key = value", every unset
    // key "key = " with a trailing space, blank lines gone): only the ZL / ZR lines change.
    const std::string in = slurp(nanotest::fixture("azahar/config-2127.1.1-automap-resaved.ini"));
    ASSERT_NE(std::string::npos, in.find("\nbutton_zl = engine:gamepad,code:104\n"));
    ASSERT_NE(std::string::npos, in.find("\nhotkey_quicksave = \n"));
    std::string want = in;
    want.replace(want.find("\nbutton_zl = engine:gamepad,code:104\n"), 37, std::string("\nbutton_zl = ") + kZlAxis + "\n");
    want.replace(want.find("\nbutton_zr = engine:gamepad,code:105\n"), 37, std::string("\nbutton_zr = ") + kZrAxis + "\n");
    std::string t = in;
    std::vector<std::string> left;
    EXPECT_TRUE(trigpins::azaharIniPins(&t, &left));
    EXPECT_EQ(want, t);
    EXPECT_TRUE(left.empty());
    EXPECT_FALSE(trigpins::azaharIniPins(&t, &left));
}

// ---- SeedlessDS ----

TEST(TriggerPinsSeedless, LAndROnTheTriggerKeysAreCleared) {
    // DS L / R on L2 / R2 (in any of its three profiles) are pressed by its analog-trigger path; the
    // key binds go (-1, its own "cleared"). A special on a trigger key is named: SeedlessDS has no
    // other way to press it.
    std::string t =
        "<map>\n"
        "    <int name=\"k_8\" value=\"104\" />\n"
        "    <int name=\"k_9\" value=\"105\" />\n"
        "    <int name=\"p1_k_8\" value=\"104\" />\n"
        "    <int name=\"p2_k_9\" value=\"103\" />\n"
        "    <int name=\"s_4\" value=\"105\" />\n"
        "    <int name=\"s_1\" value=\"136\" />\n"
        "    <int name=\"_KeyMapVer\" value=\"2\" />\n"
        "</map>\n";
    std::vector<std::string> left;
    EXPECT_TRUE(trigpins::seedlessPins(&t, &left));
    EXPECT_EQ(std::string("<map>\n"
                          "    <int name=\"k_8\" value=\"-1\" />\n"
                          "    <int name=\"k_9\" value=\"-1\" />\n"
                          "    <int name=\"p1_k_8\" value=\"-1\" />\n"
                          "    <int name=\"p2_k_9\" value=\"103\" />\n"
                          "    <int name=\"s_4\" value=\"105\" />\n"
                          "    <int name=\"s_1\" value=\"136\" />\n"
                          "    <int name=\"_KeyMapVer\" value=\"2\" />\n"
                          "</map>\n"), t);
    ASSERT_EQ(1u, left.size());
    EXPECT_EQ(0u, left[0].find("s_4"));
    left.clear();
    EXPECT_FALSE(trigpins::seedlessPins(&t, &left));
    // A DS A on L2 is named, not cleared (the analog path presses only L/R).
    std::string a = "<map>\n    <int name=\"k_4\" value=\"104\" />\n</map>\n";
    left.clear();
    EXPECT_FALSE(trigpins::seedlessPins(&a, &left));
    EXPECT_EQ(1u, left.size());
}

TEST(TriggerPinsSeedless, ACommentIsNoEntry) {
    std::string t = "<map>\n    <!-- <int name=\"k_8\" value=\"104\" /> -->\n    <int name=\"k_8\" value=\"104\" />\n</map>\n";
    EXPECT_TRUE(trigpins::seedlessPins(&t, nullptr));
    EXPECT_EQ(std::string("<map>\n    <!-- <int name=\"k_8\" value=\"104\" /> -->\n    <int name=\"k_8\" value=\"-1\" />\n</map>\n"), t);
}

// ---- YabaSanshiro 2 ----

TEST(TriggerPinsYaba, KeyCodesBecomeTheAxisCodes) {
    std::string t =
        "{\"BUTTON_UP\":-2147450864,\"BUTTON_LEFT_TRIGGER\":104,\"BUTTON_RIGHT_TRIGGER\": 105,"
        "\"BUTTON_A\":96,\"PERANALOG_AXIS_LTRIGGER\":104,\"PERANALOG_AXIS_RTRIGGER\":105,"
        "\"MENU\":1104,\"IS_LTRIGGER_ANALOG\":false}";
    EXPECT_TRUE(trigpins::yabaPins(&t));
    EXPECT_EQ(std::string("{\"BUTTON_UP\":-2147450864,\"BUTTON_LEFT_TRIGGER\":-2147483631,\"BUTTON_RIGHT_TRIGGER\": -2147483630,"
                          "\"BUTTON_A\":96,\"PERANALOG_AXIS_LTRIGGER\":-1879048175,\"PERANALOG_AXIS_RTRIGGER\":-1879048174,"
                          "\"MENU\":1104,\"IS_LTRIGGER_ANALOG\":false}"), t);
    EXPECT_FALSE(trigpins::yabaPins(&t));
    // The owner's (axis 17/18) and the app's own default for an Xbox pad (BRAKE/GAS): nothing to do.
    std::string owner = "{\"BUTTON_LEFT_TRIGGER\":-2147483631,\"BUTTON_RIGHT_TRIGGER\":-2147483630}";
    std::string fresh = "{\"BUTTON_LEFT_TRIGGER\":-2147483625,\"BUTTON_RIGHT_TRIGGER\":-2147483626,"
                        "\"PERANALOG_AXIS_LTRIGGER\":-1879048169,\"PERANALOG_AXIS_RTRIGGER\":-1879048170,\"MENU\":4}";
    EXPECT_FALSE(trigpins::yabaPins(&owner));
    EXPECT_FALSE(trigpins::yabaPins(&fresh));
}

// ---- the run ----

TEST(TriggerPinsRun, OnceForEachEmulatorThenNever) {
    nanotest::TempDir t("trigpins");
    const trigpins::Places p = places(t);
    // RetroArch: the default config naming its config folder on the "card", the launch config there,
    // and a game override (with player 1's pin) in a core's folder.
    put(t / "ra/files/retroarch.cfg", std::string(kRaOwner) + "rgui_config_directory = \"" + (t / "card/config") + "\"\n");
    put(t / "card/retroarch/retroarch.cfg", std::string(kRaOwner) + "rgui_config_directory = \"default\"\n");
    put(t / "card/config/Beetle PSX HW/Game.cfg", "input_player1_l2_btn = \"104\"\n");
    put(t / "ra/config/mGBA/mGBA.cfg", "input_player1_r2_btn = \"105\"\ninput_player1_r2_axis = \"+7\"\n");
    put(t / "dolphin/Config/GCPadNew.ini", kGcPad);
    put(t / "dolphin/Config/Profiles/GCPad/Mine.ini", "[Profile]\nDevice = Android/1/Xbox Wireless Controller\nTriggers/R = `Button R2`\n");
    put(t / "PSP/SYSTEM/controls.ini", "[ControlMapping]\nPause = 10-4034,10-104\n");
    put(t / "PSP/SYSTEM/ULUS10041_ppsspp.ini", "[ControlMapping]\nFast-forward = 10-105\n");
    put(t / "seedless/keymap.xml", "<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n");
    put(t / "yaba/keymap_v2.json", "{\"BUTTON_LEFT_TRIGGER\":104}");
    put(t / "azahar/prefs.xml", kAzaharAutoMapped);

    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kDone);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kDone);
    EXPECT_TRUE(r.ppsspp == trigpins::Ran::kDone);
    EXPECT_TRUE(r.seedless == trigpins::Ran::kDone);
    EXPECT_TRUE(r.yaba == trigpins::Ran::kDone);
    EXPECT_TRUE(r.azahar == trigpins::Ran::kDone);
    EXPECT_EQ(std::string(kRaOwnerAfter) + "rgui_config_directory = \"" + (t / "card/config") + "\"\n",
              slurp(t / "ra/files/retroarch.cfg"));
    EXPECT_EQ(std::string(kRaOwnerAfter) + "rgui_config_directory = \"default\"\n", slurp(t / "card/retroarch/retroarch.cfg"));
    EXPECT_EQ(std::string("input_player1_l2_btn = \"nul\"\n"), slurp(t / "card/config/Beetle PSX HW/Game.cfg"));
    EXPECT_EQ(std::string("input_player1_r2_btn = \"105\"\ninput_player1_r2_axis = \"+7\"\n"),
              slurp(t / "ra/config/mGBA/mGBA.cfg"));   // the user's own axis
    EXPECT_NE(std::string::npos, slurp(t / "dolphin/Config/GCPadNew.ini").find("Triggers/L = `Axis 17+`\n"));
    EXPECT_EQ(std::string("[Profile]\nDevice = Android/1/Xbox Wireless Controller\nTriggers/R = `Axis 18+`\n"),
              slurp(t / "dolphin/Config/Profiles/GCPad/Mine.ini"));
    EXPECT_EQ(std::string("[ControlMapping]\nPause = 10-4034\n"), slurp(t / "PSP/SYSTEM/controls.ini"));
    EXPECT_EQ(std::string("[ControlMapping]\nFast-forward = 10-4036\n"), slurp(t / "PSP/SYSTEM/ULUS10041_ppsspp.ini"));
    EXPECT_EQ(std::string("<map>\n    <int name=\"k_8\" value=\"-1\" />\n</map>\n"), slurp(t / "seedless/keymap.xml"));
    EXPECT_EQ(std::string("{\"BUTTON_LEFT_TRIGGER\":-2147483631}"), slurp(t / "yaba/keymap_v2.json"));
    EXPECT_EQ(std::string(kAzaharOnAxes), slurp(t / "azahar/prefs.xml"));
    EXPECT_EQ(10u, r.changed.size());
    for (const std::string& id : {trigpins::retroarchStepId(t / "ra/files/retroarch.cfg"),
                                  trigpins::retroarchStepId(t / "card/retroarch/retroarch.cfg"),
                                  trigpins::dolphinStepId(t / "dolphin/Config"), std::string(trigpins::kPpssppId),
                                  std::string(trigpins::kSeedlessId), std::string(trigpins::kYabaId)})
        EXPECT_TRUE(nanoowned::migrationDone(p.sidecar, id)) << id;
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, trigpins::kRetroArchId));   // only per config

    // The user puts a pin back (with digital triggers switched on, say): the one-time steps leave it.
    put(t / "ra/files/retroarch.cfg", kRaOwner);
    put(t / "seedless/keymap.xml", "<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n");
    // Azahar's Auto-map run again: moved again, at every run.
    put(t / "azahar/prefs.xml", kAzaharAutoMapped);
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kAlreadyDone);
    EXPECT_TRUE(r.seedless == trigpins::Ran::kAlreadyDone);
    EXPECT_EQ(std::string(kRaOwner), slurp(t / "ra/files/retroarch.cfg"));
    EXPECT_EQ(std::string("<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n"), slurp(t / "seedless/keymap.xml"));
    EXPECT_TRUE(r.azahar == trigpins::Ran::kDone);
    EXPECT_EQ(std::string(kAzaharOnAxes), slurp(t / "azahar/prefs.xml"));
    ASSERT_EQ(1u, r.changed.size());
    EXPECT_EQ(p.azaharPrefs, r.changed[0]);
}

// Azahar 2127: its config.ini and each per-game file in config/custom are done at every run, beside the
// SharedPreferences (2127 takes them over at its first run); never while Azahar runs; no user folder
// set yet (no config dir) is not a failure.
TEST(TriggerPinsRun, Azahar2127ConfigAndPerGameFiles) {
    nanotest::TempDir t("trigpins");
    trigpins::Places p = places(t);
    const std::string automap = azaharIni({{"button_zl", kZlKey}, {"button_zr", kZrKey}});
    const std::string onAxes = azaharIni({{"button_zl", kZlAxis}, {"button_zr", kZrAxis}});
    const std::string game = "[Controls]\nbutton_zl = engine:gamepad,code:104\n";
    put(t / "azahar/user/config/config.ini", automap);
    put(t / "azahar/user/config/custom/0004000000055D00.ini", game);
    put(t / "azahar/user/config/custom/notes.txt", game);
    p.running = {"org.azahar_emu.azahar"};
    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.azahar == trigpins::Ran::kRunning);
    EXPECT_EQ(automap, slurp(t / "azahar/user/config/config.ini"));
    p.running.clear();
    r = trigpins::run(p);
    EXPECT_TRUE(r.azahar == trigpins::Ran::kDone);
    EXPECT_EQ(onAxes, slurp(t / "azahar/user/config/config.ini"));
    EXPECT_EQ(std::string("[Controls]\nbutton_zl = ") + kZlAxis + "\n", slurp(t / "azahar/user/config/custom/0004000000055D00.ini"));
    EXPECT_EQ(game, slurp(t / "azahar/user/config/custom/notes.txt"));
    ASSERT_EQ(2u, r.changed.size());
    // Auto-map again: moved again.
    put(t / "azahar/user/config/config.ini", automap);
    r = trigpins::run(p);
    EXPECT_TRUE(r.azahar == trigpins::Ran::kDone);
    EXPECT_EQ(onAxes, slurp(t / "azahar/user/config/config.ini"));
    // No user folder set: only the preferences are looked at.
    p.azaharConfigDir.clear();
    r = trigpins::run(p);
    EXPECT_TRUE(r.azahar == trigpins::Ran::kNoFile);
}

// The pad still has its L2/R2 keys (the Switch Pro, Xbox 360/One or DualShock identity, digital_triggers
// on, gammapad off): 104/105 still arrive and the axes may not, so nothing moves, nothing is recorded and
// no file is written. Once the pad is analog-only, every step runs.
TEST(TriggerPinsRun, NothingMovesWhileThePadHasItsTriggerKeys) {
    nanotest::TempDir t("trigpins");
    trigpins::Places p = places(t);
    put(t / "ra/files/retroarch.cfg", kRaOwner);
    put(t / "dolphin/Config/GCPadNew.ini", kGcPad);
    put(t / "PSP/SYSTEM/controls.ini", "[ControlMapping]\nPause = 10-104\n");
    put(t / "seedless/keymap.xml", "<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n");
    put(t / "yaba/keymap_v2.json", "{\"BUTTON_LEFT_TRIGGER\":104}");
    put(t / "azahar/prefs.xml", kAzaharAutoMapped);
    p.padAnalogOnly = false;
    trigpins::Result r = trigpins::run(p);
    for (trigpins::Ran ran : {r.retroarch, r.dolphin, r.ppsspp, r.seedless, r.yaba, r.azahar})
        EXPECT_TRUE(ran == trigpins::Ran::kNoFile);
    EXPECT_TRUE(r.changed.empty());
    EXPECT_TRUE(r.notes.empty());
    EXPECT_EQ(0u, r.looked);
    EXPECT_EQ(std::string(kRaOwner), slurp(t / "ra/files/retroarch.cfg"));
    EXPECT_EQ(std::string(kGcPad), slurp(t / "dolphin/Config/GCPadNew.ini"));
    EXPECT_EQ(std::string("[ControlMapping]\nPause = 10-104\n"), slurp(t / "PSP/SYSTEM/controls.ini"));
    EXPECT_EQ(std::string("<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n"), slurp(t / "seedless/keymap.xml"));
    EXPECT_EQ(std::string("{\"BUTTON_LEFT_TRIGGER\":104}"), slurp(t / "yaba/keymap_v2.json"));
    EXPECT_EQ(std::string(kAzaharAutoMapped), slurp(t / "azahar/prefs.xml"));
    for (const std::string& id : {trigpins::retroarchStepId(t / "ra/files/retroarch.cfg"),
                                  trigpins::dolphinStepId(t / "dolphin/Config"), std::string(trigpins::kPpssppId),
                                  std::string(trigpins::kSeedlessId), std::string(trigpins::kYabaId)})
        EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, id)) << id;
    // The pad made analog-only later (the default identity again): the steps run then.
    p.padAnalogOnly = true;
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kDone);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kDone);
    EXPECT_TRUE(r.seedless == trigpins::Ran::kDone);
    EXPECT_TRUE(r.azahar == trigpins::Ran::kDone);
    EXPECT_EQ(std::string("[ControlMapping]\nPause = 10-4034\n"), slurp(t / "PSP/SYSTEM/controls.ini"));
}

// The probe's rule: the virtual pad's node found, with neither trigger key.
TEST(TriggerPinsRun, ThePadIsAnalogOnlyWithoutBothTriggerKeys) {
    EXPECT_TRUE(trigpins::padAnalogOnly(true, false, false));
    EXPECT_FALSE(trigpins::padAnalogOnly(true, true, true));    // digital_triggers on, another identity
    EXPECT_FALSE(trigpins::padAnalogOnly(true, true, false));
    EXPECT_FALSE(trigpins::padAnalogOnly(true, false, true));
    EXPECT_FALSE(trigpins::padAnalogOnly(false, false, false)); // no gammapad node
}

TEST(TriggerPinsRun, NotWhileTheEmulatorRuns) {
    nanotest::TempDir t("trigpins");
    trigpins::Places p = places(t);
    put(t / "ra/files/retroarch.cfg", kRaOwner);
    put(t / "dolphin/Config/GCPadNew.ini", kGcPad);
    put(t / "azahar/prefs.xml", kAzaharAutoMapped);
    p.running = {"com.retroarch.aarch64", "org.dolphinemu.dolphinemu", "org.azahar_emu.azahar"};
    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kRunning);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kRunning);
    EXPECT_TRUE(r.azahar == trigpins::Ran::kRunning);
    EXPECT_EQ(std::string(kRaOwner), slurp(t / "ra/files/retroarch.cfg"));
    EXPECT_EQ(kGcPad, slurp(t / "dolphin/Config/GCPadNew.ini"));
    EXPECT_EQ(std::string(kAzaharAutoMapped), slurp(t / "azahar/prefs.xml"));
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, trigpins::retroarchStepId(t / "ra/files/retroarch.cfg")));
    // Closed: done at the next provisioning.
    p.running.clear();
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kDone);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kDone);
    EXPECT_EQ(std::string(kRaOwnerAfter), slurp(t / "ra/files/retroarch.cfg"));
}

TEST(TriggerPinsRun, NoFileYetOrOneThatCannotBeWrittenIsTriedAgain) {
    nanotest::TempDir t("trigpins");
    const trigpins::Places p = places(t);
    trigpins::Result r = trigpins::run(p);   // nothing set up
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kNoFile);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kNoFile);
    EXPECT_TRUE(r.azahar == trigpins::Ran::kNoFile);
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, trigpins::dolphinStepId(t / "dolphin/Config")));
    // A link in a settings file's place is never followed: not recorded, so tried again.
    put(t / "elsewhere.ini", kGcPad);
    put(t / "dolphin/Config/x", "");
    ASSERT_EQ(0, symlink((t / "elsewhere.ini").c_str(), (t / "dolphin/Config/GCPadNew.ini").c_str()));
    r = trigpins::run(p);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kFailed);
    EXPECT_EQ(kGcPad, slurp(t / "elsewhere.ini"));
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, trigpins::dolphinStepId(t / "dolphin/Config")));
    // With nothing to change, a file that is there records the step (a fresh install's payload).
    put(t / "PSP/SYSTEM/controls.ini", "[ControlMapping]\nPause = 10-4034\n");
    r = trigpins::run(p);
    EXPECT_TRUE(r.ppsspp == trigpins::Ran::kDone);
    EXPECT_TRUE(nanoowned::migrationDone(p.sidecar, trigpins::kPpssppId));
    EXPECT_TRUE(r.changed.empty());
}

TEST(TriggerPinsRun, TheCardsLaunchConfigIsDoneWhenItIsThere) {
    // The first provisioning after the update came before the card was mounted: Nano's launch config
    // was the internal default (raLaunchConfigNow's fallback), so only that one was there. The card's
    // config (the owner's live one) is done at a later provisioning, once it is mounted; another card
    // later gets its own step too.
    nanotest::TempDir t("trigpins");
    trigpins::Places p = places(t);
    p.raConfigs = {t / "ra/files/retroarch.cfg", t / "ra/files/retroarch.cfg"};   // the card not mounted
    put(t / "ra/files/retroarch.cfg", kRaOwner);
    put(t / "card/retroarch/retroarch.cfg", kRaOwner);
    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kDone);
    EXPECT_EQ(std::string(kRaOwnerAfter), slurp(t / "ra/files/retroarch.cfg"));
    EXPECT_EQ(std::string(kRaOwner), slurp(t / "card/retroarch/retroarch.cfg"));   // not reached
    ASSERT_EQ(1u, r.changed.size());   // the same config twice: done once
    // Mounted: the card's config is the launch config now.
    p.raConfigs = {t / "ra/files/retroarch.cfg", t / "card/retroarch/retroarch.cfg"};
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kDone);
    EXPECT_EQ(std::string(kRaOwnerAfter), slurp(t / "card/retroarch/retroarch.cfg"));
    EXPECT_TRUE(nanoowned::migrationDone(p.sidecar, trigpins::retroarchStepId(t / "card/retroarch/retroarch.cfg")));
    // Then never again for either (a pin the user puts back stays).
    put(t / "card/retroarch/retroarch.cfg", kRaOwner);
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kAlreadyDone);
    EXPECT_EQ(std::string(kRaOwner), slurp(t / "card/retroarch/retroarch.cfg"));
    // A launch config named but not there yet (its card's folder still empty): tried again.
    p.raConfigs = {t / "ra/files/retroarch.cfg", t / "card2/retroarch/retroarch.cfg"};
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kNoFile);
    put(t / "card2/retroarch/retroarch.cfg", kRaOwner);
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kDone);
    EXPECT_EQ(std::string(kRaOwnerAfter), slurp(t / "card2/retroarch/retroarch.cfg"));
}

TEST(TriggerPinsRun, ARecordedStepReadsNothing) {
    // Provisioning runs at every overlay raise: once a step is recorded, its files are neither read
    // nor listed (Result::looked counts the configs read and folders listed to find them). (A
    // config that is not there yet, such as the card's before it is mounted, is tried each time: one
    // open that fails.)
    nanotest::TempDir t("trigpins");
    trigpins::Places p = places(t);
    p.raConfigs = {t / "ra/files/retroarch.cfg"};   // launch config = default
    put(t / "ra/files/retroarch.cfg", kRaOwner);
    put(t / "PSP/SYSTEM/controls.ini", "[ControlMapping]\nPause = 10-4034\n");
    put(t / "dolphin/Config/GCPadNew.ini", kGcPad);
    put(t / "seedless/keymap.xml", "<map>\n</map>\n");
    put(t / "yaba/keymap_v2.json", "{}");
    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kDone);
    EXPECT_TRUE(r.ppsspp == trigpins::Ran::kDone);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kDone);
    EXPECT_TRUE(r.seedless == trigpins::Ran::kDone);
    EXPECT_TRUE(r.yaba == trigpins::Ran::kDone);
    EXPECT_LT(0u, r.looked);
    // Each file now has a pin again and its folder a new override / per-game file with one: a step
    // that read or listed would change them.
    put(t / "ra/files/retroarch.cfg", kRaOwner);
    put(t / "ra/config/mGBA/mGBA.cfg", "input_player1_l2_btn = \"104\"\n");
    put(t / "PSP/SYSTEM/ULUS10041_ppsspp.ini", "[ControlMapping]\nFast-forward = 10-105\n");
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kAlreadyDone);
    EXPECT_TRUE(r.ppsspp == trigpins::Ran::kAlreadyDone);
    EXPECT_EQ(std::string("input_player1_l2_btn = \"104\"\n"), slurp(t / "ra/config/mGBA/mGBA.cfg"));
    EXPECT_EQ(std::string("[ControlMapping]\nFast-forward = 10-105\n"), slurp(t / "PSP/SYSTEM/ULUS10041_ppsspp.ini"));
    EXPECT_TRUE(r.changed.empty());
    EXPECT_EQ(0u, r.looked);
}

// The overrides are in a folder on a card, the config that names it is internal, and the first provisioning
// came before the card was mounted: the config is done, the step is not recorded, so the overrides follow.
TEST(TriggerPinsRun, OverridesOnACardThatIsOutAreWaitedFor) {
    nanotest::TempDir t("trigpins");
    trigpins::Places p = places(t);
    p.raConfigs = {t / "ra/files/retroarch.cfg"};
    const std::string id = trigpins::retroarchStepId(p.raConfigs[0]);
    const std::string away = "rgui_config_directory = \"/storage/THIMSY-NO-CARD/retroarch/config\"\n";
    put(p.raConfigs[0], kRaOwner + away);
    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kFailed);
    EXPECT_EQ(kRaOwnerAfter + away, slurp(p.raConfigs[0]));
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, id));
    r = trigpins::run(p);   // still out: looked at again, nothing written
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kFailed);
    EXPECT_TRUE(r.changed.empty());
    // There (a folder the test can make stands in for the card's): the overrides are done and it is recorded.
    put(p.raConfigs[0], kRaOwnerAfter + ("rgui_config_directory = \"" + (t / "card/config") + "\"\n"));
    put(t / "card/config/mGBA/mGBA.cfg", "input_player1_l2_btn = \"104\"\n");
    r = trigpins::run(p);
    EXPECT_TRUE(r.retroarch == trigpins::Ran::kDone);
    EXPECT_EQ(std::string("input_player1_l2_btn = \"nul\"\n"), slurp(t / "card/config/mGBA/mGBA.cfg"));
    EXPECT_TRUE(nanoowned::migrationDone(p.sidecar, id));
    // A folder that is simply not there (nobody made an override yet) is no reason to wait.
    nanotest::TempDir u("trigpins");
    trigpins::Places q = places(u);
    q.raConfigs = {u / "ra/files/retroarch.cfg"};
    put(q.raConfigs[0], kRaOwner);
    EXPECT_TRUE(trigpins::run(q).retroarch == trigpins::Ran::kDone);
}

// Move Emulator Files puts Dolphin's Config folder on the card; the old dolphin-emu/Config stays internal. With
// the card out only the old one is there: the card's is done once it is back.
TEST(TriggerPinsRun, EachDolphinFolderHasItsOwnStep) {
    nanotest::TempDir t("trigpins");
    trigpins::Places p = places(t);
    p.dolphinConfigDirs = {t / "card/dolphin/Config", t / "dolphin-emu/Config"};
    put(t / "dolphin-emu/Config/GCPadNew.ini", kGcPad);
    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kDone);
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, trigpins::dolphinStepId(p.dolphinConfigDirs[0])));
    put(t / "card/dolphin/Config/GCPadNew.ini", kGcPad);
    r = trigpins::run(p);
    EXPECT_TRUE(r.dolphin == trigpins::Ran::kDone);
    EXPECT_NE(std::string::npos, slurp(t / "card/dolphin/Config/GCPadNew.ini").find("Triggers/L = `Axis 17+`\n"));
    EXPECT_TRUE(trigpins::run(p).dolphin == trigpins::Ran::kAlreadyDone);
}

// The one step for all folders of test 57 and before, and of test 58: a folder it did not see (the card out)
// or whose files still named the old pad is under the same record, so every folder is done once more.
TEST(TriggerPinsRun, DolphinsStepForAllFoldersIsDoneOnceMoreForEach) {
    for (const char* recorded : {"xbox_triggers_dolphin", "xbox_triggers_dolphin_v2"}) {
        SCOPED_TRACE(recorded);
        nanotest::TempDir t("trigpins");
        const trigpins::Places p = places(t);
        const std::string file = t / "dolphin/Config/GCPadNew.ini";
        put(file, kGcPad);
        ASSERT_TRUE(nanoowned::recordMigration(p.sidecar, recorded, {}));
        EXPECT_TRUE(trigpins::run(p).dolphin == trigpins::Ran::kDone);
        EXPECT_NE(std::string::npos, slurp(file).find("Triggers/L = `Axis 17+`\n"));
        put(file, kGcPad);   // put back by the player since: theirs
        EXPECT_TRUE(trigpins::run(p).dolphin == trigpins::Ran::kAlreadyDone);
        EXPECT_EQ(kGcPad, slurp(file));
    }
}

// The pad's new name could not be written into Dolphin's files yet (slots56, a full card): the pins would not
// be found by it, so the folder waits for the rename instead of being recorded.
TEST(TriggerPinsRun, DolphinWaitsForThePadsNewName) {
    nanotest::TempDir t("trigpins");
    trigpins::Places p = places(t);
    p.padName = "Thimsy Player 1";
    p.dolphinRenameId = "slots56-dolphin:";
    const std::string file = t / "dolphin/Config/GCPadNew.ini", dir = t / "dolphin/Config";
    put(file, kGcPad);
    EXPECT_TRUE(trigpins::run(p).dolphin == trigpins::Ran::kFailed);
    EXPECT_EQ(kGcPad, slurp(file));
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, trigpins::dolphinStepId(dir)));
    put(file, "[GCPad1]\nDevice = Android/1/Thimsy Player 1\nTriggers/L = `Button L2`\n");
    ASSERT_TRUE(nanoowned::recordMigration(p.sidecar, p.dolphinRenameId + dir, {file}));
    EXPECT_TRUE(trigpins::run(p).dolphin == trigpins::Ran::kDone);
    EXPECT_EQ(std::string("[GCPad1]\nDevice = Android/1/Thimsy Player 1\nTriggers/L = `Axis 17+`\n"), slurp(file));
}

TEST(TriggerPinsSeedless, WhetherTheAnalogTriggersAreOn) {
    using trigpins::AnalogTriggers;
    auto of = [](const std::string& entry) { return trigpins::seedlessAnalogTriggers("<map>\n" + entry + "</map>\n"); };
    EXPECT_TRUE(trigpins::seedlessAnalogTriggers("") == AnalogTriggers::kOn);   // the app's default
    EXPECT_TRUE(of("    <boolean name=\"_AnalogTriggers\" value=\"true\" />\n") == AnalogTriggers::kOn);
    EXPECT_TRUE(of("    <boolean name=\"_AnalogTriggers\" value=\"false\" />\n") == AnalogTriggers::kOff);
    EXPECT_TRUE(of("    <boolean\n        name=\"_AnalogTriggers\"\n        value=\"false\" />\n") == AnalogTriggers::kOff);
    EXPECT_TRUE(of("    <boolean name=\"x_AnalogTriggers\" value=\"false\" />\n") == AnalogTriggers::kOn);
    EXPECT_TRUE(of("    <boolean name=\"_Other\" value=\"false\" />\n") == AnalogTriggers::kOn);
    EXPECT_TRUE(of("    <string name=\"_AnalogTriggers\">off</string>\n") == AnalogTriggers::kUnknown);
}

TEST(TriggerPinsRun, SeedlessWaitsWhenItsSettingCannotBeRead) {
    // The user may have turned the analog triggers off (D7 keeps the key binds then): nothing is cleared on a
    // guess, and the step is not recorded. A folder in the file's place stands in for a read that fails.
    nanotest::TempDir t("trigpins");
    const trigpins::Places p = places(t);
    const std::string keymap = "<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n";
    put(t / "seedless/keymap.xml", keymap);
    put(t / "seedless/seedless_config.xml/x", "");
    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.seedless == trigpins::Ran::kFailed);
    EXPECT_EQ(keymap, slurp(t / "seedless/keymap.xml"));
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, trigpins::kSeedlessId));
    // Readable again, and off: kept and recorded.
    ASSERT_EQ(0, unlink((t / "seedless/seedless_config.xml/x").c_str()));
    ASSERT_EQ(0, rmdir((t / "seedless/seedless_config.xml").c_str()));
    put(t / "seedless/seedless_config.xml", "<map>\n    <boolean name=\"_AnalogTriggers\" value=\"false\" />\n</map>\n");
    r = trigpins::run(p);
    EXPECT_TRUE(r.seedless == trigpins::Ran::kDone);
    EXPECT_EQ(keymap, slurp(t / "seedless/keymap.xml"));
}

TEST(TriggerPinsRun, SeedlessKeepsLAndRWhenItsAnalogTriggersAreOff) {
    // The user turned SeedlessDS's analog triggers off (D7 keeps that): DS L / R keep their L2 / R2
    // key binds, so persist.gammaos.gamepad.digital_triggers=1 still brings the old behaviour back.
    // The step is recorded (nothing was lost) and the kept binds are named in the log.
    nanotest::TempDir t("trigpins");
    const trigpins::Places p = places(t);
    const std::string keymap = "<map>\n    <int name=\"k_8\" value=\"104\" />\n    <int name=\"k_9\" value=\"105\" />\n</map>\n";
    put(t / "seedless/keymap.xml", keymap);
    put(t / "seedless/seedless_config.xml", "<map>\n    <boolean name=\"_AnalogTriggers\" value=\"false\" />\n</map>\n");
    trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.seedless == trigpins::Ran::kDone);
    EXPECT_EQ(keymap, slurp(t / "seedless/keymap.xml"));
    EXPECT_TRUE(nanoowned::migrationDone(p.sidecar, trigpins::kSeedlessId));
    EXPECT_TRUE(r.changed.empty());
    bool named = false;
    for (const auto& n : r.notes) named = named || n.find("_AnalogTriggers is off") != std::string::npos;
    EXPECT_TRUE(named);
    // With the path on (or unset: the app's default), they are cleared, as before.
    nanotest::TempDir u("trigpins");
    const trigpins::Places q = places(u);
    put(u / "seedless/keymap.xml", keymap);
    put(u / "seedless/seedless_config.xml", "<map>\n    <boolean name=\"_AnalogTriggers\" value=\"true\" />\n</map>\n");
    r = trigpins::run(q);
    EXPECT_TRUE(r.seedless == trigpins::Ran::kDone);
    EXPECT_EQ(std::string("<map>\n    <int name=\"k_8\" value=\"-1\" />\n    <int name=\"k_9\" value=\"-1\" />\n</map>\n"),
              slurp(u / "seedless/keymap.xml"));
}

// Every file the steps are for, each with a trigger pin of its own: one whose name or folder is no longer looked
// at keeps its pin for good, as the step is recorded all the same.
TEST(TriggerPinsRun, EveryFileOfEveryEmulatorIsMoved) {
    nanotest::TempDir t("trigpins");
    const trigpins::Places p = places(t);
    const std::string pad = "Device = Android/1/Xbox Wireless Controller\n";
    const std::string ini = "[Controls]\nbutton_zl = engine:gamepad,code:104\n";
    const std::string iniAfter = std::string("[Controls]\nbutton_zl = ") + kZlAxis + "\n";
    struct File {
        std::string path, before, after;
    };
    const std::vector<File> files = {   // in the order of the run
        {"ra/files/retroarch.cfg", "input_player1_l2_btn = \"104\"\nrgui_config_directory = \"default\"\n",
         "input_player1_l2_btn = \"nul\"\nrgui_config_directory = \"default\"\n"},
        {"ra/config/mGBA/mGBA.cfg", "input_player1_r2_btn = \"105\"\n", "input_player1_r2_btn = \"nul\"\n"},
        {"dolphin/Config/GCPadNew.ini", "[GCPad1]\n" + pad + "Triggers/L = `Button L2`\n",
         "[GCPad1]\n" + pad + "Triggers/L = `Axis 17+`\n"},
        {"dolphin/Config/WiimoteNew.ini", "[Wiimote1]\n" + pad + "Buttons/B = `Button R2`\n",
         "[Wiimote1]\n" + pad + "Buttons/B = `Axis 18+`\n"},
        {"dolphin/Config/Profiles/GCPad/Mine.ini", "[Profile]\n" + pad + "Triggers/R = `Button R2`\n",
         "[Profile]\n" + pad + "Triggers/R = `Axis 18+`\n"},
        {"dolphin/Config/Profiles/Wiimote/Mine.ini", "[Profile]\n" + pad + "Buttons/B = `Button L2`\n",
         "[Profile]\n" + pad + "Buttons/B = `Axis 17+`\n"},
        {"PSP/SYSTEM/controls.ini", "[ControlMapping]\nPause = 10-104\n", "[ControlMapping]\nPause = 10-4034\n"},
        {"PSP/SYSTEM/ULUS10041_ppsspp.ini", "[ControlMapping]\nPause = 10-105\n", "[ControlMapping]\nPause = 10-4036\n"},
        {"seedless/keymap.xml", "<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n",
         "<map>\n    <int name=\"k_8\" value=\"-1\" />\n</map>\n"},
        {"yaba/keymap_v2.json", "{\"BUTTON_LEFT_TRIGGER\":104}", "{\"BUTTON_LEFT_TRIGGER\":-2147483631}"},
        {"yaba/keymap_player2_v2.json", "{\"BUTTON_RIGHT_TRIGGER\":105}", "{\"BUTTON_RIGHT_TRIGGER\":-2147483630}"},
        {"azahar/prefs.xml", kAzaharAutoMapped, kAzaharOnAxes},
        {"azahar/user/config/config.ini", ini, iniAfter},
        {"azahar/user/config/custom/0004000000055D00.ini", ini, iniAfter},
    };
    std::vector<std::string> paths;
    for (const File& f : files) {
        put(t / f.path, f.before);
        paths.push_back(t / f.path);
    }
    const trigpins::Result r = trigpins::run(p);
    for (const File& f : files) EXPECT_EQ(f.after, slurp(t / f.path)) << f.path;
    EXPECT_EQ(paths, r.changed);
}

// An emulator that is open writes its settings back when it closes, over what was moved, and the step would be
// recorded. The packages are those of its hotkey profile (mods/hotkeys).
TEST(TriggerPinsRun, AStepWaitsForEveryPackageOfItsEmulator) {
    const std::string repo = nanotest::buildRepo("mods/hotkeys/retroarch.json");
    if (repo.empty()) GTEST_SKIP() << "the build repo's mods/hotkeys is not reachable (THIMSY_DIR)";
    struct Step {
        const char* profile;
        trigpins::Ran trigpins::Result::*ran;
        std::string file, before;
    };
    const std::vector<Step> steps = {
        {"retroarch", &trigpins::Result::retroarch, "ra/files/retroarch.cfg", kRaOwner},
        {"dolphin", &trigpins::Result::dolphin, "dolphin/Config/GCPadNew.ini", kGcPad},
        {"ppsspp", &trigpins::Result::ppsspp, "PSP/SYSTEM/controls.ini", "[ControlMapping]\nPause = 10-104\n"},
        {"seedlessds", &trigpins::Result::seedless, "seedless/keymap.xml",
         "<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n"},
        {"yabasanshiro2", &trigpins::Result::yaba, "yaba/keymap_v2.json", "{\"BUTTON_LEFT_TRIGGER\":104}"},
        {"azahar", &trigpins::Result::azahar, "azahar/prefs.xml", kAzaharAutoMapped},
    };
    for (const Step& s : steps) {
        njson::Value profile;
        ASSERT_TRUE(njson::parse(slurp(repo + "/mods/hotkeys/" + s.profile + ".json"), &profile)) << s.profile;
        const njson::Value* packages = profile.find("packages");
        ASSERT_TRUE(packages != nullptr) << s.profile;
        ASSERT_FALSE(packages->arr.empty()) << s.profile;
        for (const njson::Value& package : packages->arr) {
            const std::string name = package.asString();
            nanotest::TempDir t("trigpins");
            trigpins::Places p = places(t);
            put(t / s.file, s.before);
            p.running = {name};
            trigpins::Result r = trigpins::run(p);
            EXPECT_TRUE(r.*s.ran == trigpins::Ran::kRunning) << name;
            EXPECT_EQ(s.before, slurp(t / s.file)) << name;
            p.running.clear();   // closed: the step was not recorded and is done now
            r = trigpins::run(p);
            EXPECT_TRUE(r.*s.ran == trigpins::Ran::kDone) << name;
            EXPECT_EQ(1u, r.changed.size()) << name;
        }
    }
}

// The ids are on players' devices: with one renamed the step would run again and move the binds the player has
// put back since. Written out here as the builds record them (Dolphin's older ids: the test above).
TEST(TriggerPinsRun, WhatAnEarlierBuildRecordedIsNotRunAgain) {
    nanotest::TempDir t("trigpins");
    const trigpins::Places p = places(t);
    std::string recorded = "{\"version\":1,\"migrations\":{";
    for (const std::string& id : {"xbox_triggers_retroarch:" + (t / "ra/files/retroarch.cfg"),
                                  "xbox_triggers_dolphin_v2:" + (t / "dolphin/Config"),
                                  std::string("xbox_triggers_ppsspp"), std::string("xbox_triggers_seedlessds")})
        recorded += "\"" + id + "\":{\"files\":[]},";
    recorded += "\"xbox_triggers_yabasanshiro2\":{\"files\":[]}}}";
    const std::vector<std::pair<std::string, std::string>> files = {
        {"ra/files/retroarch.cfg", kRaOwner},
        {"dolphin/Config/GCPadNew.ini", kGcPad},
        {"PSP/SYSTEM/controls.ini", "[ControlMapping]\nPause = 10-104\n"},
        {"seedless/keymap.xml", "<map>\n    <int name=\"k_8\" value=\"104\" />\n</map>\n"},
        {"yaba/keymap_v2.json", "{\"BUTTON_LEFT_TRIGGER\":104}"},
        {"owned.json", recorded},
    };
    for (const auto& f : files) put(t / f.first, f.second);
    bool usable = false;   // a sidecar that cannot be read counts as recording everything
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, "xbox_triggers_other", &usable));
    ASSERT_TRUE(usable);
    const trigpins::Result r = trigpins::run(p);
    EXPECT_TRUE(r.changed.empty());
    for (const auto& f : files) EXPECT_EQ(f.second, slurp(t / f.first)) << f.first;
}
