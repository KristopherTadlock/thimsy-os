"""The Android Games helper's game files and icons (tools/android-games): GameFilesCheck and IconsCheck run
GameFiles.java and Icons.java on the host, and the helper and Nano agree on the folders. What Nano shows them for is NanoScrapePlan_test.cpp's; where it asks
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


class HostCheck(util.TestCase):
    def java_check(self, name):
        """Compiles <name>.java with test/<name>Check.java and runs the check."""
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        classes, work = self.path("classes"), self.path("work")
        os.makedirs(work)
        self.assertOk(util.run([javac, "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", classes,
                                os.path.join(SRC, name + ".java"), os.path.join(GAMES, "test", name + "Check.java")],
                               timeout=300))
        proc = self.assertOk(util.run([java, "-cp", classes, f"org.thimsy.androidgames.{name}Check", work]))
        self.assertIn(f"{name}Check: all passed", proc.stdout)


class AndroidGamesFiles(HostCheck):
    def test_game_files_check(self):
        """A game's file goes only when its app was seen installed and is uninstalled now: a disabled game's,
        an app's added by hand and one from a backup stay. No game is listed twice, and no file is
        overwritten but one a power cut left empty."""
        self.java_check("GameFiles")

    def test_what_counts_as_installed(self):
        """A disabled app and one on adopted storage that is out are installed; from targetSdk 30 on Android
        would call every app the helper can't see uninstalled."""
        games = util.slurp(os.path.join(SRC, "Games.java"), text=True)
        manifest = util.slurp(os.path.join(GAMES, "AndroidManifest.xml"), text=True)
        installed = games[games.index("boolean isInstalled("):games.index("Set<String> readExclude(")]
        self.assertIn("pm.getApplicationInfo(pkg, 0);", installed)
        self.assertNotIn("hasLauncher", installed)
        self.assertIn("return isOnAbsentStorage(pm, pkg);", installed)
        self.assertIn("(app.flags & ApplicationInfo.FLAG_INSTALLED) != 0\n"
                      "                    && !StorageManager.UUID_DEFAULT.equals(app.storageUuid)", installed)
        self.assertLess(int(re.search(r'targetSdkVersion="(\d+)"', manifest).group(1)), 30)

    def test_nothing_uncaught(self):
        """What another app's package, icon or activity throws is no crash dialog over a game."""
        games = util.slurp(os.path.join(SRC, "Games.java"), text=True)
        for call, caught in (("            syncFiles(context);\n", "RuntimeException e"),
                             ("            context.startActivity(intent);\n", "RuntimeException e"),
                             ("            icon.draw(new Canvas(bitmap));\n",
                              "PackageManager.NameNotFoundException | RuntimeException | OutOfMemoryError e")):
            self.assertIn(call + "        } catch (" + caught + ") {", games)

    def test_an_update_is_one_sync(self):
        """Of the three broadcasts of an update only PACKAGE_REPLACED, the last, starts one."""
        receiver = util.slurp(os.path.join(SRC, "SyncReceiver.java"), text=True)
        manifest = util.slurp(os.path.join(GAMES, "AndroidManifest.xml"), text=True)
        self.assertLess(receiver.index("intent.getBooleanExtra(Intent.EXTRA_REPLACING, false)\n"
                                       "                && !Intent.ACTION_PACKAGE_REPLACED.equals("),
                        receiver.index("goAsync()"))
        self.assertIn("android.intent.action.PACKAGE_REPLACED", manifest)

    def test_nano_keeps_the_same_files(self):
        """Nano's folder is the helper's, and adding an app fills a file a power cut left empty, never
        another one, and syncs it."""
        xmb, = nano_sources(["NanoMenuXmb.cpp"])
        games = util.slurp(os.path.join(SRC, "Games.java"), text=True)
        nanos = re.search(r'kAndroidGamesDir\[\] = "([^"]+)"', xmb).group(1)
        self.assertEqual(nanos,
                         re.search(r'ROMS = new File\("([^"]+)"\)', games).group(1))
        toggle = body(xmb, "void NanoMenu::androidGameToggle(")
        made = toggle.index("O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC")
        self.assertLess(made, toggle.index("S_ISREG(st.st_mode) && st.st_size == 0)\n"
                                           "                fd = open(file.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC);"))
        self.assertLess(toggle.index("fsync(fd)"), toggle.index("am broadcast -a org.thimsy.androidgames.SYNC"))
        self.assertEqual(xmb.count("nanoscraper::appFilePackage("), 1)
        self.assertEqual(xmb.count("readAppFilePackage("), 4)

    def test_a_game_that_cannot_start_closes_nothing(self):
        """A file whose app is not installed (restored from a backup) or has nothing to open (disabled) is refused
        with a message before anything is recorded or launched, so a running game stays. The app already
        running is not asked about; a file that can't be read is the caller's "not found"."""
        xmb, overlay = nano_sources(["NanoMenuXmb.cpp", "NanoMenuOverlay.cpp"])
        pick = body(xmb, "bool NanoMenu::launchSelectedAppShortcut() {")
        missing = pick.index("if (!nanoscraper::androidGamesFile(rom)) return false;")
        unread = pick.index("if (missing.empty()) return false;", missing)
        said = pick.index('showXmbMessage(xmbFmt(trDyn("%s not installed"), name.c_str()), "", 300);\n'
                          "        return true;", unread)
        off = pick.index("if (!(mOverlayMode && pkg == mOverlayPausedPkg) && nanoseam::apps::nothingToOpen(pkg)) {", said)
        refused = pick.index('showXmbMessage(trDyn("Cannot launch this game"), name, 300);\n        return true;', off)
        for after in ("esdeGamelistPlayed(rom)", "addXmbRecent(s, g)", "saveXmbRecent()", "property_set(",
                      "noteLaunchPlace(", "launchInstalledApp(pkg, false)"):
            self.assertLess(refused, pick.index(after), after)
        game = body(overlay, "void NanoMenu::overlayLaunchGame(")
        self.assertLess(game.index("if (launchSelectedAppShortcut()) return;"), game.index("    overlayLaunchCommand("))


class AndroidGamesIcons(HostCheck):
    def test_icons_check(self):
        """An icon is saved once and again after an update, whole or not at all; the icons of games that
        are gone go; of the old art only files with one of the two marks go, and a folder that can't be
        read is tried again."""
        self.java_check("Icons")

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

    def test_an_icon_counts_for_the_no_media_variant(self):
        """A theme keeps its layout with pictures for Android games that have only their icons."""
        theme, = nano_sources(["NanoThemeEngine.cpp"])
        self.assertIn("if (!esdeGameMediaPath(rom, t).empty() || !androidGameIcon(rom, t).empty()) return true;",
                      body(theme, "bool NanoMenu::esdeSystemHasMedia("))

    def test_icons_that_arrive_later_show(self):
        """When the icon folder changes, the focused Android Games system is resolved again, its variant too.
        Another system's misses stay, so no large system is searched again for an app update."""
        theme, = nano_sources(["NanoThemeEngine.cpp"])
        render = body(theme, "void NanoMenu::renderEsde(")
        focused = render.index('mXmbSystems[mEsdeLoadedSysIdx].romDir == "androidgames"')
        waited = render.index("now - mEsdeAppIconsCheckMs > 5000", focused)
        looked = render.index("stat(nanoseam::apps::androidGamesIconDir(), &st)", waited)
        again = render.index("if (stamp != mEsdeAppIconsStamp) mEsdeLoadedSysIdx = -1;", looked)
        self.assertLess(again, render.index("if (foc != mEsdeLoadedSysIdx) esdeReloadForSystem(foc);"))
        self.assertEqual(theme.count("mEsdeAppIconsStamp"), 2)
        self.assertIn("esdeForgetMediaMisses();", body(theme, "void NanoMenu::esdeReloadForSystem("))

    def test_a_picture_that_went_is_looked_for_again(self):
        """An old icon the helper cleared after Nano had found it: the game's own pictures come first again,
        in the theme and in the media viewer, and the icon only after them."""
        theme, viewer = nano_sources(["NanoThemeEngine.cpp", "NanoMenuEsdeMenu.cpp"])
        self.assertIn("    if (!a.tex && !a.pending && nanoscraper::appFile(romPath) && access(found.c_str(), F_OK) != 0) {",
                      body(theme, "GLuint NanoMenu::esdeGameMediaTex("))
        self.assertIn("        mEsdeTexCache.erase(found);\n        esdeForgetGameMedia(romPath);\n"
                      "        return esdeGameMediaTex(romPath, imageType, outAR);\n", theme)
        opened = body(viewer, "void NanoMenu::esdeViewerOpen(")
        self.assertLess(opened.index("if (nanoscraper::appFile(rom)) esdeForgetGameMedia(rom);"),
                        opened.index("esdeGameMediaPath("))

    def test_the_helper_is_asked_at_normal_priority(self):
        """`am` would inherit the render thread's SCHED_FIFO."""
        toggle = body(nano_sources(["NanoMenuXmb.cpp"])[0], "void NanoMenu::androidGameToggle(")
        self.assertLess(toggle.index("std::thread([file] {\n        nanoThreadNormalPriority();"),
                        toggle.index("am broadcast -a org.thimsy.androidgames.SYNC"))
