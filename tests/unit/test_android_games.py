"""The Android Games helper's icons (tools/android-games): IconsCheck runs Icons.java on the host, and the
helper and Nano agree on the folder. What Nano shows them for is NanoScrapePlan_test.cpp's; where it asks
is read from the source here, since the host's GL is a stub."""
import os
import re

from tests import util
from tests.unit.test_nano_units import nano_sources

GAMES = os.path.join(util.ROOT, "tools", "android-games")
SRC = os.path.join(GAMES, "src", "org", "thimsy", "androidgames")


def body(text, start):
    at = text.index(start)
    return text[at:text.index("\n}\n", at)]


class AndroidGamesIcons(util.TestCase):
    def test_icons_check(self):
        """An icon is saved once and again after an update, whole or not at all; the icons of games that
        are gone go; of the old art only files with one of the two marks go, and a folder that can't be
        read is tried again."""
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        classes, work = self.path("classes"), self.path("work")
        os.makedirs(work)
        self.assertOk(util.run([javac, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", classes,
                                os.path.join(SRC, "Icons.java"), os.path.join(GAMES, "test", "IconsCheck.java")],
                               timeout=300))
        proc = self.assertOk(util.run([java, "-cp", classes, "org.thimsy.androidgames.IconsCheck", work]))
        self.assertIn("IconsCheck: all passed", proc.stdout)

    def test_the_folder_is_nanos(self):
        """Nano reads the icons in the helper's own external files, and the old art is cleared only from
        the fixed internal folder, once."""
        games = util.slurp(os.path.join(SRC, "Games.java"), text=True)
        manifest = util.slurp(os.path.join(GAMES, "AndroidManifest.xml"), text=True)
        firmware, = nano_sources(["platform/firmware/Apps.cpp"])
        package = re.search(r'package="([^"]+)"', manifest).group(1)
        sub = re.search(r'getExternalFilesDir\("([^"]+)"\)', games).group(1)
        self.assertIn(f'"/data/media/0/Android/data/{package}/files/{sub}"', firmware)
        self.assertEqual(games.count("removeOld("), 1)
        self.assertIn('all && saved && !state.getBoolean("old_icons_removed", false) && Icons.removeOld(OLD_MEDIA)', games)
        self.assertIn('OLD_MEDIA = new File("/storage/emulated/0/ES-DE/downloaded_media/androidgames");', games)

    def test_nano_looks_there_last(self):
        """An icon is asked for only after the game's files, is dropped with the misses, and nothing that
        scrapes, moves or copies art knows its folder."""
        theme, scraper, viewer = nano_sources(["NanoThemeEngine.cpp", "NanoMenuScraper.cpp", "NanoMenuEsdeMenu.cpp"])
        self.assertIn("    std::string found = esdeGameMediaPath(romPath, imageType);\n"
                      "    if (found.empty()) found = androidGameIcon(romPath, imageType);\n",
                      body(theme, "GLuint NanoMenu::esdeGameMediaTex("))
        self.assertNotIn("androidGameIcon(", body(theme, "std::string NanoMenu::esdeGameMediaPath("))
        self.assertIn("it->second.empty() || icon ?", body(theme, "void NanoMenu::esdeForgetMediaMisses("))
        self.assertIn('            box = esdeGameMediaPath(romPath, "cover");\n'
                      '            if (box.empty()) box = androidGameIcon(romPath, "cover");\n', scraper)
        self.assertIn('    if (mEsdeViewerFiles.empty()) {', body(viewer, "void NanoMenu::esdeViewerOpen("))
        for text in nano_sources(["NanoSdMove.cpp", "NanoScraper.cpp", "NanoScrapeWorker.cpp", "NanoScrapeQueue.cpp",
                                  "NanoEsdeStore.cpp", "NanoMenuPS3Folder.cpp", "NanoMenuPS3Menu.cpp"]):
            self.assertNotIn("androidGameIcon(", text)
            self.assertNotIn("androidGamesIconDir", text)

    def test_the_helper_is_asked_at_normal_priority(self):
        """`am` would inherit the render thread's SCHED_FIFO."""
        toggle = body(nano_sources(["NanoMenuXmb.cpp"])[0], "void NanoMenu::androidGameToggle(")
        self.assertLess(toggle.index("std::thread([] {\n        nanoThreadNormalPriority();"),
                        toggle.index("am broadcast -a org.thimsy.androidgames.SYNC"))
