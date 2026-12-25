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
        self.assertEqual(strings(art, "String[] ESDE_ORDER = {"),
                         ["miximages"] + strings(plan, "kEsdeAfterMiximages[] = {"))

    def test_nano_clears_and_asks(self):
        """Where Nano uses the rules (which have unit tests of their own): a picture it stores takes the
        helper's miximage away, no icon is there when folders are copied into one another, and the helper
        runs again whenever Nano deleted an icon or the cover in its place."""
        scraper, home, menu, folder, move, theme, store, xmb = nano_sources([
            "NanoScraper.cpp", "NanoMenuScraper.cpp", "NanoMenuPS3Menu.cpp", "NanoMenuPS3Folder.cpp",
            "NanoSdMove.cpp", "NanoThemeEngine.cpp", "NanoEsdeStore.cpp", "NanoMenuXmb.cpp"])

        def body(text, start):
            at = text.index(start)
            return text[at:text.index("\n}\n", at)]

        # Stored: a scraped cover (both services), a scraped extra, a picked cover.
        self.assertIn("dropAndroidGamesMiximage(to);", body(scraper, "static void dropOtherArt("))
        self.assertEqual(scraper.count("r.boxFile = to; dropOtherArt(dest.box);"), 2)
        extra = body(scraper, "bool fetchExtraMedia(")
        self.assertLess(extra.index("rename(tmp.c_str(), dest.c_str())"), extra.index("dropAndroidGamesMiximage(dest);"))
        pick = body(home, "void NanoMenu::boxartApplyPick(")
        self.assertLess(pick.index("nanoshared::copyFile(srcFile, dest)"), pick.index("dropAndroidGamesMiximage(dest);"))
        # Removed: the helper draws the icon again.
        for name in ("void NanoMenu::resetBoxart(", "void NanoMenu::gsClearSystemArt("):
            self.assertIn("androidGamesSync();", body(home, name))
        # Copied: no icon in the way, and the helper runs again however it ends.
        start = body(move, "void NanoMenu::esdeMoveStart(")
        drop = start.index("sdadopt::dropIcons(artRoots, nanoscraper::isAndroidGamesIcon);")
        self.assertLess(drop, start.index('fileCopyStart(3, "Move ES-DE to microSD"'))
        self.assertIn("androidGamesSync();", start[drop:])
        self.assertIn("if (kind == 3) androidGamesSync();", body(move, "void NanoMenu::sdMoveFinish("))
        self.assertLess(menu.index("sdadopt::dropIcons({dst}, nanoscraper::isAndroidGamesIcon);"),
                        menu.index('fileCopyStart(1, "ES-DE Media Folder"'))
        self.assertIn("if (kind == 1 && (cancelled || failed > 0)) androidGamesSync();", folder)
        # One way to ask, which also looks for the icons afterwards.
        self.assertIn("mAndroidGamesLooks.start(", body(theme, "void NanoMenu::androidGamesSync("))
        for text in (home, menu, folder, move, store, xmb):
            self.assertNotIn("syncAndroidGames();", text)
