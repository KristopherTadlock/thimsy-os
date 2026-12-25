"""The Android Games helper's art (tools/android-games): which folder a game's icon goes to, and that
only the helper's own images are replaced or deleted. Runs ArtCheck against Art.java, and checks that
Art.java and Nano agree on the image types and the mark."""
import os
import re

from tests import util
from tests.unit.test_nano_units import nano_sources

GAMES = os.path.join(util.ROOT, "tools", "android-games")
SRC = os.path.join(GAMES, "src", "org", "thimsy", "androidgames")


class AndroidGamesArt(util.TestCase):
    def test_art_check(self):
        """The icon goes to the ES-DE folder Nano uses, else the default one, never the chosen media
        folder; not over or beside a picture of any type Nano reads, also one saved while the icon is
        drawn; not to miximages when the game has a picture ES-DE shows after it; not to a card that is
        out; the old folder's icons go, and those of games that are gone; an interrupted write's file
        goes; older builds' marks count; a name with & works."""
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        classes = self.path("classes")
        self.assertOk(util.run([javac, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", classes,
                                os.path.join(SRC, "Art.java"), os.path.join(GAMES, "test", "ArtCheck.java")],
                               timeout=300))
        proc = self.assertOk(util.run([java, "-cp", classes, "org.thimsy.androidgames.ArtCheck", self.path("work")]))
        self.assertIn("ArtCheck: all passed", proc.stdout)

    def test_nano_agrees(self):
        """Nano finds what the helper looks for, and knows both marks."""
        art = util.slurp(os.path.join(SRC, "Art.java"), text=True)
        plan, theme = nano_sources(["NanoScrapePlan.h", "NanoThemeEngine.cpp"])

        def strings(text, start):
            at = text.index(start) + len(start)
            return re.findall(r'"([^"]+)"', text[at:text.index("}", at)])

        self.assertEqual(strings(art, "String[] TYPES = {"), strings(theme, "const kImage[] = {"))
        self.assertEqual(strings(art, "String[] PACKAGES = {"), strings(plan, "kAndroidGamesPackages[] = {"))
