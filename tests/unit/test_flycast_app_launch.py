"""Item flycastapp52-1: opening the Flycast app itself, not only a Dreamcast game in it.

Flycast 2.7's manifest (v2.7, shell/android-studio/flycast/src/main/AndroidManifest.xml) declares one activity,
com.flycast.emulator.NativeGLActivity, with no intent filter of its own, and one activity-alias,
com.flycast.emulator.MainActivity, that points at it. The alias carries both filters: MAIN with LAUNCHER and
LEANBACK_LAUNCHER, and VIEW for file URIs of the disc image types. Every game launch Nano makes names the alias.
Opening the app from Applications, Android Games or the second screen's list used to ask Android which activity
is the package's launcher, so the two routes differed; they now name the same component.

These tests keep the shipped sources agreeing on that component and keep the opening paths using the table.
The host test of the table itself is test_nano_units.py test_open_app_itself.
"""


from tests import util
from tests.unit import test_screen_arrangement as arrangement

NANO = "frameworks/base/cmds/gammaos-nano"
PKG = "com.flycast.emulator"
# From the manifest at the shipped tag (see the module text).
ALIAS = "com.flycast.emulator.MainActivity"
REAL_ACTIVITY = "com.flycast.emulator.NativeGLActivity"
COMPONENT = f"{PKG}/{ALIAS}"


def shipped(rel):
    """REL as the release ships it: nano/'s copy, the file the patch creates, else the patch's lines of one it changes."""
    patch = util.thimsy_patch(text=True)
    text = arrangement.nano_file(rel) or arrangement.new_file(patch, rel) or arrangement.section_post(patch, rel)
    if text is None:
        raise AssertionError(f"{rel} is not in the patch")
    return text


class FlycastAppLaunch(util.TestCase):
    def test_every_route_names_the_alias(self):
        """The table's component, the game launch of the home, ES-DE's systems list and the Daijishou template
        are one component, the manifest's alias (not NativeGLActivity, which has no launcher filter)."""
        table = shipped(f"{NANO}/NanoLaunch.cpp")
        self.assertIn(f'{{"{PKG}", "{COMPONENT}"}}', table)
        self.assertNotIn(REAL_ACTIVITY, table)
        xmb = shipped(f"{NANO}/NanoMenuXmb.cpp")
        self.assertIn(f'"-n {COMPONENT} -a android.intent.action.VIEW -d {{file.uri}}"', xmb)
        systems = util.slurp(util.ROOT + "/mods/nano-systems.txt", text=True)
        dreamcast = [ln for ln in systems.splitlines() if ln.startswith("dreamcast ")]
        self.assertEqual(len(dreamcast), 1)
        self.assertIn(f"intent=-n {COMPONENT} -a android.intent.action.VIEW", dreamcast[0])
        template = shipped(f"{NANO}/ps3xmb/daijishou/Dreamcast.json")
        self.assertIn(COMPONENT, template)

    def test_opening_the_app_uses_the_table(self):
        """The places that open an app by itself (the overlay's Applications, the second screen's
        app list, the Control Center's bottom panel and its move to the panel) take the shell lookup from
        plainAppActCommand; none keeps its own resolve-activity text. The home's launch writes the
        intent file from plainAppIntentTabbed. The second screen's list and the Control Center go through
        startAppOnScreen to the Apps seam (nanoseam::apps::launchOnDisplay, platform/seams/Apps.h), whose
        firmware side takes the lookup from plainAppActCommand (CU-SYNC54)."""
        overlay = shipped(f"{NANO}/NanoMenuOverlay.cpp")
        self.assertIn("startAppOnScreen(\"\", pkg, disp, ", overlay)   # the second screen's list
        self.assertEqual(overlay.count("nanolaunch::plainAppStartCommand(pkg)"), 2)
        # The Applications list, and a game whose system has neither template nor args (am start without a
        # target started nothing, after the running game was closed for it).
        game = overlay[overlay.index("void NanoMenu::overlayLaunchGame("):]
        game = game[:game.index("\n}\n")]
        self.assertIn("cmd = toks.empty() ? nanolaunch::plainAppStartCommand(pkg)", game)
        cc = shipped(f"{NANO}/NanoControlCenter.cpp")
        self.assertEqual(cc.count("self->startAppOnScreen("), 2)   # beside the top app, and in its place
        self.assertIn("nanoseam::apps::launchOnDisplay(stopPkg, pkg, display);", shipped(f"{NANO}/NanoSdMove.cpp"))
        apps = shipped(f"{NANO}/platform/firmware/Apps.cpp")
        on_display = apps[apps.index("void launchOnDisplay("):]
        on_display = on_display[:on_display.index("\n}\n")]
        self.assertIn("nanolaunch::plainAppActCommand(package)", on_display)
        # nothingToOpen only asks whether an app has anything to start (a disabled one), and starts nothing.
        ask = apps[apps.index("bool nothingToOpen("):]
        ask = ask[:ask.index("\n}\n")]
        self.assertNotIn("am start", ask)
        apps = apps.replace(ask, "")
        for rel, text in (("NanoMenuOverlay.cpp", overlay), ("NanoControlCenter.cpp", cc),
                          ("platform/firmware/Apps.cpp", apps)):
            self.assertNotIn("cmd package resolve-activity", text, rel)
        xmb = shipped(f"{NANO}/NanoMenuXmb.cpp")
        body = xmb[xmb.index("void NanoMenu::launchInstalledApp("):]
        body = body[:body.index("\n}\n")]
        self.assertIn("nanolaunch::plainAppIntentTabbed(pkg)", body)
        # The launch tuple's intent (launch_intent through the launch seam, CU-SYNC54); the file only where
        # the platform has one (Apps seam: "" on Linux, which has no framework file).
        self.assertIn('const char* intentFile = nanoseam::apps::plainAppIntentFile();', body)
        self.assertIn('commitLaunch(LaunchTuple().intent(plainWrote ? "file" : ""));', body)
        # The file and the property come before the hand-off is armed, so the framework reads them.
        self.assertLess(body.index("plainAppIntentTabbed"), body.index("armAppLaunchTrigger()"))
        self.assertLess(body.index("LaunchTuple().intent(plainWrote"), body.index("armAppLaunchTrigger()"))
        # The overlay path (overlayLaunchPackage) returns before the home's, so it has its own use above.
        self.assertLess(body.index("overlayLaunchPackage(pkg)"), body.index("plainAppIntentTabbed"))

    def test_search_and_options_menu_open_the_app_through_the_home_launch(self):
        """review52 round 2: a search result and the Triangle options menu's launch of an app go through
        launchInstalledApp at the home (so Flycast is opened by its component), not their own launch_app
        lines that leave the framework to look up the package's launcher."""
        search = shipped(f"{NANO}/NanoMenuSearch.cpp")
        app = search[search.index("        case PS3_APP: {"):]
        app = app[:app.index("        case PS3_MUSIC_TRACK:")]
        self.assertIn("launchInstalledApp(r.payload, true);", app)
        self.assertNotIn('"sys.gammaos.nano.launch_app"', app)
        self.assertLess(app.index("overlayLaunchPackage(r.payload)"), app.index("launchInstalledApp(r.payload, true);"))
        menu = shipped(f"{NANO}/NanoMenuPS3Menu.cpp")
        opt = menu[menu.index("if (mPs3OptCtxKind == PS3_APP || mPs3OptCtxKind == PS3_LAUNCH_PKG) {"):]
        opt = opt[:opt.index("\n        }\n")]
        self.assertIn("launchInstalledApp(mPs3OptCtxPayload, true);", opt)
        self.assertNotIn('"sys.gammaos.nano.launch_app"', opt)
        self.assertLess(opt.index("overlayLaunchPackage(mPs3OptCtxPayload)"), opt.index("launchInstalledApp(mPs3OptCtxPayload, true);"))

