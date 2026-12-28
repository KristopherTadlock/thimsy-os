"""The built-in screen as the main screen swaps the roles properly (swaproles49, owner report 2026-12-10).

With Main Screen set to Built-in Screen Nano treated the arrangement as a single screen: the Quick Menu stayed on
the built-in screen and paused the game, apps opened there, and the monitor stayed blank. The framework already
named the monitor as the second screen; Nano only knew the usual arrangement. The decisions run on the host
(NanoScreenRoles_test.cpp, NanoDisplayTarget_test.cpp, NanoOverlayPause_test.cpp since W39-SYNC035B); this file pins the wiring a host
build cannot run, and that the usual arrangement runs the same code as before. There is no Dual Screen on Linux,
so nothing to match there.
"""
import re

from tests import util
from tests.unit import test_dual_screen as dual

NANO = dual.NANO
OVERLAY = NANO + "NanoMenuOverlay.cpp"
MENU = NANO + "NanoMenu.cpp"
HEADER = NANO + "NanoMenu.h"
RENDER = NANO + "NanoMenuRender.cpp"
PS3 = NANO + "NanoMenuPS3Menu.cpp"
THEME = NANO + "NanoThemeEngine.cpp"
ROLES = NANO + "NanoScreenRoles.h"
TARGET = NANO + "NanoDisplayTarget.cpp"


# W39-SYNC035B: linux-next holds the game through GamePause, gated by the overlay-pause setting.
HOLD = "overlaypause::raiseHolds(property_get_bool(overlaypause::kSettingKey, overlaypause::kSettingDefault),"

class SwapRoles(dual.Sections):
    def test_the_monitor_gets_the_second_screen_surfaces_while_the_built_in_screen_is_main(self):
        follow = dual.function(self.left(OVERLAY), "void NanoMenu::followDisplay0() {")
        self.assertIn('nanodock::derive(c, mainScreenNow() == "panel", mDualPanel,', follow)
        self.assertIn("setDualPanel(screens.dual, screens.dual ? ids[screens.secondIndex].value : 0);", follow)
        # The usual path is the same call as before: the panel beside a monitor is c.second.
        target = self.left(TARGET)
        second = dual.function(target, "SecondScreen secondScreen(const Choice& c, bool panelIsMain) {")
        self.assertIn("if (c.monitor) {\n        s.index = c.second;", second)
        self.assertIn("panelIsMain && c.second < 0 && c.secondMonitor >= 0", second)
        # And at start-up.
        self.assertIn('nanodisplay::secondScreen(choice, mainScreenNow() == "panel")', self.left(MENU))
        self.assertNotIn("setDualPanel(choice.monitor && choice.second >= 0", self.left(MENU))
        self.assertNotIn("setDualPanel(c.monitor && c.second >= 0", self.left(OVERLAY))

    def test_one_flag_tells_the_arrangements_apart(self):
        header = self.left(HEADER)
        self.assertIn("bool secondIsMonitor() const { return mDualPanel && !mTargetMonitor; }", header)
        # Every new branch is behind it (or the pure roles), so the usual arrangement's code is unchanged.
        ov = self.left(OVERLAY)
        for fn in ("bool NanoMenu::dualGameOnMain() const {", "bool NanoMenu::panelOpenWanted(const std::string& pkg) {",
                   "bool NanoMenu::panelUiRaw(bool* overGame) const {"):
            self.assertIn("secondIsMonitor()", dual.function(ov, fn))

    def test_a_menu_over_a_game_goes_to_the_monitor_only_with_a_mouse(self):
        ov = self.left(OVERLAY)
        game = dual.function(ov, "bool NanoMenu::dualGameOnMain() const {")
        self.assertIn("if (secondIsMonitor()) return monitorMenuPlace() == nanoroles::MenuPlace::SecondTouchOnly;", game)
        # The touch input setting stays the usual arrangement's check.
        self.assertLess(game.index("secondIsMonitor()"), game.index("persist.gammaos.nano.touch_input"))
        pad = dual.function(ov, "bool NanoMenu::secondPadMenu() const {")
        self.assertIn("nanoroles::MenuPlace::SecondPad && dualGameBehind()", pad)
        show = dual.function(ov, "void NanoMenu::overlayShow() {")
        self.assertIn("const bool secondPad = secondPadMenu();", show)
        self.assertIn("dualGameOnMain(), !mPromptToSecond, secondPad)", show)
        self.assertIn("if (treat.freeze && !goingHome &&\n            " + HOLD, show)
        ui = dual.function(ov, "bool NanoMenu::panelUiRaw(bool* overGame) const {")
        self.assertIn("s.menu = s.settingsOpen = s.media = false;", ui)
        self.assertIn("s.overGame = s.overGame && nanoroles::menuOnSecond(monitorMenuPlace());", ui)
        # A refused move does not freeze the game for the pad menu either.
        self.assertIn("quickMenuShowing() && !mDualTouchOnly && !mSecondPadRaise", ov)
        # The raise ends it on hide.
        self.assertIn("mSecondPadRaise = false;", dual.function(ov, "void NanoMenu::overlayHide() {"))

    def test_a_mouse_going_ends_the_touch_only_menu_and_the_game_pauses(self):
        rec = dual.function(self.left(OVERLAY), "void NanoMenu::overlayTouchOnlyReconcile() {")
        self.assertIn("(secondIsMonitor() ? !pointerPresent() : mTouchInputOff == 1)", rec)
        self.assertIn("if (!menuOnMonitor &&\n        " + HOLD, rec)

    def test_the_mouse_is_looked_for_at_most_once_a_second(self):
        pointer = dual.function(self.left(OVERLAY), "bool NanoMenu::pointerPresent() const {")
        self.assertIn("if (now - mPointerCheckMs < 1000) return mPointerPresent;", pointer)
        self.assertIn("has(rel, REL_X) && has(rel, REL_Y) && has(key, BTN_LEFT)", pointer)
        # review51: gammapad's own uinput devices (its browser mode's virtual mouse) are no mouse, nor
        # are thimsy-padd's on Linux.
        self.assertIn('if (ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys) >= 0 &&\n            (strncmp(phys, "gammapad-", 9) == 0 '
                      '|| strncmp(phys, "thimsy-padd/", 12) == 0)) continue;', pointer)
        self.assertLess(pointer.index("EVIOCGPHYS"), pointer.index("has(rel, REL_X)"))
        self.assertIn('nm->second == "virtual_gamepad"', pointer)
        # Nothing asks it unless the monitor is the second screen.
        header = self.left(HEADER)
        self.assertIn("bool secondOperableNow() const { return nanoroles::secondOperable(secondIsMonitor(), pointerPresent()); }",
                      header)

    def test_apps_open_on_the_second_screen_by_the_roles(self):
        ov = self.left(OVERLAY)
        wanted = dual.function(ov, "bool NanoMenu::panelOpenWanted(const std::string& pkg) {")
        # review51: an Android app goes to a monitor second screen only when chosen for it (Android's mouse
        # pointer stays on display 0, so nothing could operate it there).
        self.assertIn("nanoroles::openOnSecond(screenMonitorHas(pkg), screenPanelHas(pkg), gameOnMonitor(), false);", wanted)
        self.assertNotIn("secondOperableNow()", wanted.split("\n", 1)[1].replace("use secondOperableNow().", ""))
        self.assertIn("return nanoscreen::openOnPanel(screenPanelHas(pkg), screenMonitorHas(pkg), gameOnMonitor());", wanted)
        launch = dual.function(ov, "bool NanoMenu::panelLaunch(const std::string& pkg, bool settings, bool always) {")
        self.assertIn("const int disp = secondDisplayId();", launch)
        self.assertNotIn("const int disp = (int)mSecondaryAppliedLayerStacks[0];", launch)
        self.assertIn("if (settings && secondIsMonitor() && !always) return false;", launch)
        disp = dual.function(ov, "int NanoMenu::secondDisplayId() const {")
        self.assertIn('property_get_int32("sys.gammaos.display.second", -1)', disp)

    def test_pop_ups_stay_on_the_main_screen_beside_a_monitor(self):
        to2 = dual.function(self.left(OVERLAY), "bool NanoMenu::promptToSecond(const nanoprompt::Request& req) const {")
        self.assertIn("if (!nanoroles::promptOnSecond(secondIsMonitor(), true)) return false;", to2)

    def test_the_built_in_touchscreen_is_the_games_while_the_ui_is_on_the_monitor(self):
        route = dual.function(self.left(PS3), "nanodisplay::TouchRoute NanoMenu::touchRouteNow() const {")
        self.assertIn("secondIsMonitor())", route)
        tt = self.left(TARGET)
        self.assertIn("if (!targetMonitor && secondIsMonitor && uiOnPanel) return TouchRoute::kIgnore;", tt)
        place = dual.function(tt, "LayerPlace rescuePlace(const std::vector<Display>& displays, const Choice& c, bool placed, uint32_t placedStack,\n                       bool uiOnPanel) {")
        self.assertIn("uiOnPanel && !c.monitor && c.second < 0 && c.secondMonitor >= 0", place)

    def test_the_second_screen_is_never_blank(self):
        render = self.left(RENDER)
        self.assertIn("} else if (secondIsMonitor()) {", render)
        branch = render[render.index("} else if (secondIsMonitor()) {"):]
        branch = branch[:branch.index("} else if (mNdsTheme) {")]
        self.assertIn("renderPanelBackdrop();", branch)
        # Ahead of the themes' own (touch) second screens.
        start = render.index("} else if (secondIsMonitor()) {")
        self.assertIn("} else if (mNdsTheme) {", render[start:start + 1500])
        # Every other frame, not more per frame than the last build's single screen did on its own.
        self.assertIn("const bool skipMonitorSecond = secondIsMonitor() && !mPanelRevealPending && "
                      "((sMonitorSecondFrame++ & 1u) != 0);", render)
        self.assertIn("!mUiOnPanel && !skipMonitorSecond", render)
        # The ES-DE game list beside a monitor is for a monitor main screen only.
        split = dual.function(self.left(THEME), "bool NanoMenu::esdeSplit() const {")
        self.assertIn("mDualPanel && mTargetMonitor && !mUiOnPanel", split)

    def test_the_roles_header_is_pure(self):
        roles = self.left(ROLES)
        self.assertNotIn("#include", roles)
        # Owner decision swaproles-2 (2026-12-10): no mouse, the menu stays on the main screen and pauses the game.
        self.assertIn("inline constexpr MenuPlace kMenuPlaceWithoutPointer = MenuPlace::MainSingle;", roles)
        self.assertNotIn("kMenuPlaceWithoutPointer = MenuPlace::SecondPad", roles)
        # So nothing raises a pad menu on the monitor: the no-mouse place is never SecondPad.
        self.assertIn("return pointerPresent ? MenuPlace::SecondTouchOnly : kMenuPlaceWithoutPointer;", roles)

    def test_the_usual_arrangement_has_no_new_work_per_frame(self):
        # Nothing new runs per frame outside the monitor-as-second branches: the new functions are guarded.
        ov = self.left(OVERLAY)
        self.assertIn("if (secondIsMonitor()) return monitorMenuPlace()", dual.function(ov, "bool NanoMenu::dualGameOnMain() const {"))
        ui = dual.function(ov, "bool NanoMenu::panelUiRaw(bool* overGame) const {")
        self.assertEqual(ui.count("pointerPresent()"), 0)
        self.assertEqual(ui.count("monitorMenuPlace()"), 1)   # inside the secondIsMonitor() block only
        block = ui[ui.index("if (secondIsMonitor()) {"):]
        self.assertIn("monitorMenuPlace()", block[:block.index("}\n")])


class SwapRolesReview(dual.Sections):
    def test_a_pad_menu_on_the_monitor_ends_when_the_monitor_goes(self):
        rec = dual.function(self.left(OVERLAY), "void NanoMenu::overlayTouchOnlyReconcile() {")
        self.assertIn("if (mSecondPadRaise && mOverlayShown && !mDualTouchOnly) {", rec)
        self.assertIn("nanoroles::secondPadMenuEnds(", rec)
        self.assertIn("overlayGameHold(overlaypause::kReasonMenu, true)", rec[rec.index("secondPadMenuEnds"):rec.index("if (!mDualTouchOnly) {")])

    def test_the_touch_routing_uses_the_second_screens_display_id_and_a_mouse_is_not_a_pad(self):
        sync = dual.function(self.left(OVERLAY), "void NanoMenu::panelTouchSync() {")
        self.assertIn("const int secondDisp = secondDisplayId();", sync)
        self.assertNotIn("mSecondaryAppliedLayerStacks", sync)
        self.assertIn("!has(key, BTN_GAMEPAD)", self.left(OVERLAY))


class SwapRolesDocs(util.TestCase):
    def test_decisions_readme_and_todo(self):
        od = util.slurp(util.ROOT + "/OWNER_DECISIONS_45.md", text=True)
        for n in range(1, 10):
            self.assertIn(f"### swaproles-{n}:", od)
        block = od[od.index("## swaproles:"):]
        self.assertEqual(len(re.findall(r"^- To change:", block, re.M)) >= 4, True)
        self.assertIn("OWNER DECIDED 2026-12-10", block)
        self.assertIn("apps also open on the built-in screen", block)
        readme = util.slurp(util.ROOT + "/README.md", text=True)
        self.assertIn("the roles are the same as with the monitor\n    main, with the screens exchanged", readme)
        todo = util.slurp(util.ROOT + "/TODO.md", text=True)
        self.assertIn("### Built-in screen as the main screen (swaproles, owner report 2026-12-10)", todo)
        for word in ("Swap with a game", "no mouse", "Apps from Nano", "Close the game", "Swap back", "Mirror"):
            self.assertIn(word, todo)
