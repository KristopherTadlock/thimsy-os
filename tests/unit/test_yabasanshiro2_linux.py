"""The YabaSanshiro 2 Linux frontend's settings parser and player rule (tools/yabasanshiro2/linux),
compiled and run on the host: the headers are pure so no SDL or core is needed."""
import os
import re
import shutil
import subprocess
import tempfile

from tests import util

FRONTEND = os.path.join(util.ROOT, "tools/yabasanshiro2/linux")

MAIN = r'''
#include <cassert>
#include <string>
#include "yaba_linux_config.h"
int main() {
    YabaLinuxConfig c;
    assert(c.filter == 0 && c.bios.empty() && c.cart == 7 && c.volume == 100);
    assert(!c.auto_state_save && c.frameskip && c.frame_limit == 0);
    yabaParseConfig("filter=7\ncustom_shader=/storage/shaders/crt.glsl\n"
                    "frameskip=0\nbios=sega_101.bin\nvolume=250\naspect_rate=9\n", &c);
    assert(c.filter == 7 && c.custom_shader == "/storage/shaders/crt.glsl");
    assert(!c.frameskip && c.bios == "sega_101.bin" && c.volume == 100);
    assert(c.aspect_rate == 0);
    yabaParseConfig("bios=builtin\nfilter=99\n", &c);
    assert(c.bios == "builtin" && c.filter == 7);
    YabaLinuxConfig d;
    yabaParseConfig(yabaDefaultConfigText(), &d);
    assert(d.bios.empty() && d.filter == 0 && d.cart == 7 && !d.auto_state_save);
    assert(yabaStateDirName("MK-81000") == "MK-81000");
    assert(yabaStateDirName("../x") == "x");
    assert(yabaStateDirName("") == "unknown");
    // The pad map the frontend plays is keymap_v2.json's (CU-YABA2-LINUX-1 review):
    // a swapped A/B map swaps them; an unknown name, a number or MENU keeps the default.
    std::string names[kYabaPadSlots];
    assert(yabaParseKeymap(yabaDefaultKeymapText(), names));
    for (int s = 0; s < kYabaPadSlots; s++) assert(names[s] == yabaPadDefault(s));
    assert(names[kYabaC] == "rightshoulder" && names[kYabaZ] == "leftshoulder");
    assert(yabaParseKeymap("{\"BUTTON_A\": \"b\", \"BUTTON_B\":\"a\", \"MENU\": \"back\"}", names));
    assert(names[kYabaA] == "b" && names[kYabaB] == "a" && names[kYabaX] == "x");
    assert(yabaParseKeymap("{\"BUTTON_A\": \"zz\", \"BUTTON_B\": 96, \"BUTTON_X\": \"y\","
                           " \"BUTTON_X\": \"rightstick\"}", names));
    assert(names[kYabaA] == "a" && names[kYabaB] == "b" && names[kYabaX] == "rightstick");
    assert(!yabaParseKeymap("{broken", names) && names[kYabaA] == "a");
    assert(!yabaParseKeymap("", names));
    // Broken off partway: the defaults, not the part read (what Nano's Button Map shows).
    assert(!yabaParseKeymap("{\"BUTTON_A\": \"b\", broken", names) && names[kYabaA] == "a");
    assert(!yabaParseKeymap("{\"BUTTON_A\": \"b\"", names) && names[kYabaA] == "a");
    // The 10 newest states of a game are kept.
    auto states = [](int n) {   // s00.yss the newest: the time decides, not the name
        std::vector<YabaStateFile> f;
        for (int i = 0; i < n; i++) {
            YabaStateFile s;
            s.name = std::string("s") + char('0' + i / 10) + char('0' + i % 10) + ".yss";
            s.mtime = 1000 - i;
            f.push_back(s);
        }
        return f;
    };
    typedef std::vector<std::string> Names;
    assert(yabaStatesToDrop({}, "s00.yss").empty());
    assert(yabaStatesToDrop(states(9), "s00.yss").empty());
    assert(yabaStatesToDrop(states(10), "s00.yss").empty());
    assert(yabaStatesToDrop(states(11), "s00.yss") == Names{"s10.yss"});
    assert((yabaStatesToDrop(states(13), "s00.yss") == Names{"s12.yss", "s11.yss", "s10.yss"}));
    // The state just written stays although a clock that went back made it the oldest.
    assert(yabaStatesToDrop(states(11), "s10.yss") == Names{"s09.yss"});
    std::vector<YabaStateFile> same = states(12);
    for (YabaStateFile& s : same) s.mtime = 5;
    assert((yabaStatesToDrop(same, "s11.yss") == Names{"s00.yss", "s01.yss"}));
    std::vector<YabaStateFile> mixed = states(10);   // what is no state is neither counted nor removed
    for (const char* n : {"notes.txt", "yss", "x.yss.png"}) {
        YabaStateFile s;
        s.name = n;
        mixed.push_back(s);
    }
    assert(yabaStatesToDrop(mixed, "s00.yss").empty());
    assert(yabaDefaultKeymapText().find("MENU") == std::string::npos);
    // A settings file holding bios= alone (the BIOS installer's) gets every other key,
    // its own line kept; a complete file is left as it is.
    std::string done = yabaCompleteConfig("bios=sega_101.bin");
    assert(done.find("bios=sega_101.bin\n") == 0);
    assert(done.find("\nbios=\n") == std::string::npos);
    assert(done.find("\nfilter=0\n") != std::string::npos && done.find("\nvolume=100\n") != std::string::npos);
    YabaLinuxConfig e;
    yabaParseConfig(done, &e);
    assert(e.bios == "sega_101.bin" && e.cart == 7);
    assert(yabaCompleteConfig(done) == done);
    assert(yabaCompleteConfig(yabaDefaultConfigText()) == yabaDefaultConfigText());
    assert(yabaCompleteConfig("") == yabaCompleteConfig("# only a comment\n").substr(17));
    assert(yabaCartFile(7) == "dram32.ram" && yabaCartFile(3) == "cart3.ram");
    return 0;
}
'''


# Players follow their device (patch 0012's rule on Linux; build 8).
PLAYERS_MAIN = r'''
#include <cassert>
#include "yaba_linux_players.h"
// The ports' pads as ids, given the pads and the ids the ports had.
struct Got { int one, two; };
static Got assign(const std::vector<YabaPad>& pads, int one = -1, int two = -1) {
    const int current[kYabaPlayers] = {one, two};
    int out[kYabaPlayers];
    yabaAssignPads(pads, current, out);
    return {out[0] < 0 ? -1 : pads[out[0]].id, out[1] < 0 ? -1 : pads[out[1]].id};
}
static bool is(Got g, int one, int two) { return g.one == one && g.two == two; }
int main() {
    assert(yabaPlayerFromPhys("thimsy-padd/p1\n") == 1);
    assert(yabaPlayerFromPhys("thimsy-padd/p1") == 1);
    assert(yabaPlayerFromPhys("thimsy-padd/p2/usb-xhci-hcd.0.auto-1/input0\n") == 2);
    assert(yabaPlayerFromPhys("thimsy-padd/p12/x/usb-1/input0") == 12);
    assert(yabaPlayerFromPhys("thimsy-padd/keys") == 0);
    assert(yabaPlayerFromPhys("thimsy-padd/p") == 0);
    assert(yabaPlayerFromPhys("thimsy-padd/p2x") == 0);
    assert(yabaPlayerFromPhys("usb-xhci-hcd.0.auto-1/input0") == 0);
    assert(yabaPlayerFromPhys("") == 0);
    assert(yabaPhysFile("/dev/input/event5") == "/sys/class/input/event5/device/phys");
    assert(yabaPhysFile("/dev/input/js0") == "/sys/class/input/js0/device/phys");
    assert(yabaPhysFile("/dev/hidraw0").empty() && yabaPhysFile("").empty());
    assert(yabaPhysFile("/dev/input/").empty() && yabaPhysFile("/dev/input/../x").empty());

    // padd's numbers decide, not the order the pads came in.
    assert(is(assign({{10, 1}}), 10, -1));
    assert(is(assign({{11, 2}, {10, 1}}), 10, 11));
    // Extra pads drive nobody: padd's player 3 and up, or a device padd did not make.
    assert(is(assign({{12, 3}, {10, 1}, {13, 4}, {14, 0}}), 10, -1));
    // Player 2 joins mid-game, leaves (player 3 does not take the place) and is back as a new device.
    assert(is(assign({{10, 1}, {12, 3}, {11, 2}}, 10, -1), 10, 11));
    assert(is(assign({{10, 1}, {12, 3}}, 10, 11), 10, -1));
    assert(is(assign({{10, 1}, {12, 3}, {15, 2}}, 10, -1), 10, 15));
    // Two pads swapped in External Controllers: padd makes both again with their new numbers.
    assert(is(assign({{10, 1}, {21, 3}, {22, 2}}, 10, 11), 10, 22));
    // Player 1's pad missing: the first pad that is not player 2's, until its own is back.
    assert(is(assign({{11, 2}, {12, 3}, {13, 4}}, 10, 11), 12, 11));
    assert(is(assign({{11, 2}, {14, 0}}), 14, 11));
    assert(is(assign({{11, 2}}), -1, 11));
    assert(is(assign({{11, 2}, {12, 3}, {16, 1}}, 12, 11), 16, 11));
    // padd not running: the pads in order, and a pad keeps the port it has.
    assert(is(assign({}), -1, -1));
    assert(is(assign({{1, 0}, {2, 0}, {3, 0}}), 1, 2));
    assert(is(assign({{2, 0}}, 1, 2), -1, 2));
    assert(is(assign({{2, 0}, {4, 0}}, -1, 2), 4, 2));
    assert(is(assign({{1, 0}, {3, 0}}, 1, 2), 1, 3));
    return 0;
}
'''


class YabaSanshiro2Linux(util.TestCase):
    def compile_and_run(self, source):
        cxx = shutil.which("c++") or shutil.which("g++")
        if not cxx:
            self.skipTest("no C++ compiler")
        with tempfile.TemporaryDirectory() as td:
            src = os.path.join(td, "main.cpp")
            with open(src, "w", encoding="utf-8") as f:
                f.write(source)
            exe = os.path.join(td, "cfg_test")
            built = subprocess.run([cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                                    "-I" + FRONTEND, src, "-o", exe],
                                   capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            ran = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stderr)

    def test_settings_parser(self):
        self.compile_and_run(MAIN)

    def test_players_follow_their_device(self):
        self.compile_and_run(PLAYERS_MAIN)

    def test_the_player_phys_is_padds(self):
        """The frontend's copy of the prefix is libthimsy's padd_protocol.h one and playerPhys's "p<N>"."""
        header = util.slurp(os.path.join(FRONTEND, "yaba_linux_players.h"), text=True)
        copy = re.search(r'kYabaPlayerPhys\[\] = "([^"]*)"', header).group(1)
        protocol = util.slurp(os.path.join(util.ROOT, "libthimsy/include/thimsy/padd_protocol.h"), text=True)
        prefix = re.search(r'kPhysPrefix = "([^"]*)"', protocol).group(1)
        self.assertEqual(copy, prefix + "p")
        padclass = util.slurp(os.path.join(util.ROOT, "linux/src/thimsy-padd/src/core/PadClass.cpp"), text=True)
        self.assertRegex(padclass, r'std::string playerPhys\(int player\) \{ return '
                                   r'std::string\(kPhysPrefix\) \+ "p" \+ std::to_string\(player\); \}')

    def test_the_frontend_plays_the_rule(self):
        """main.cpp reads the ports through yabaAssignPads at the start and at each pad event, and lets a
        port's held buttons go before its pad is closed."""
        main = util.slurp(os.path.join(FRONTEND, "main.cpp"), text=True)
        self.assertIn("ev.type == SDL_JOYDEVICEADDED || ev.type == SDL_JOYDEVICEREMOVED", main)
        self.assertIn("if (pads_changed) updatePads();", main)
        self.assertIn("yabaAssignPads(pads, current, next);", main)
        close = main[main.index("void closePort(int p) {"):]
        close = close[:close.index("\n}")]
        self.assertLess(close.index("PerKeyUp("), close.index("SDL_GameControllerClose("))
        self.assertEqual(main.count("SDL_GameControllerOpen("), 1)
        self.assertEqual(main.count("SDL_GameControllerClose("), 1)

    def test_one_thread_has_the_window(self):
        """The drawing thread has the window; this one keeps the shared context with no surface, and a
        resize takes the window back and gives it up again (CU-YABA8-LINUX-2)."""
        main = util.slurp(os.path.join(FRONTEND, "main.cpp"), text=True)
        self.assertIn("SDL_GL_MakeCurrent(nullptr, g_sub_ctx)", main)
        self.assertNotIn("SDL_GL_MakeCurrent(g_window, g_sub_ctx)", main)
        self.assertEqual(main.count("VIDOGL.Resize("), 1)
        body = main[main.index("void resizeCore("):]
        body = body[:body.index("\n}")]
        steps = ["SDL_GL_MakeCurrent(g_window, nullptr)", "VdpRevoke();", "YuiUseOGLOnThisThread();",
                 "OSDChangeCore(", "VIDOGL.Resize(", "VdpResume();", "YuiRevokeOGLOnThisThread();"]
        at = [body.index(s) for s in steps]
        self.assertEqual(at, sorted(at))
