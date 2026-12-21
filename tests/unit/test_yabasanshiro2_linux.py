"""The YabaSanshiro 2 Linux frontend's settings parser (tools/yabasanshiro2/linux),
compiled and run on the host: the header is pure so no SDL or core is needed."""
import os
import shutil
import subprocess
import tempfile

from tests import util

HEADER = os.path.join(util.ROOT, "tools/yabasanshiro2/linux/yaba_linux_config.h")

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
    return 0;
}
'''


class YabaSanshiro2LinuxConfig(util.TestCase):
    def test_settings_parser(self):
        cxx = shutil.which("c++") or shutil.which("g++")
        if not cxx:
            self.skipTest("no C++ compiler")
        with tempfile.TemporaryDirectory() as td:
            src = os.path.join(td, "main.cpp")
            with open(src, "w", encoding="utf-8") as f:
                f.write(MAIN)
            exe = os.path.join(td, "cfg_test")
            built = subprocess.run([cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
                                    "-I" + os.path.dirname(HEADER), src, "-o", exe],
                                   capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            ran = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stderr)
