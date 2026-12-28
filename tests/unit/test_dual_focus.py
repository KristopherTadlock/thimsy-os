"""Dual Screen focus (build 48, item dualfocus, owner rules R1 and R2, decisions D1 and D2 of 2026-12-08).

In Dual Screen over a game on the main screen Nano's Quick Menu, Applications view and power-hold menu are
touch-only on the second screen: the game keeps running (no suspend), keeps the controller (no drop_input)
and Nano does not read the pad for them. The Quick Menu stays reachable by the function button (and Anbernic
+ Start for Applications) and by touch (review 49: Start + Select are the game's there); Nano takes the pad back by itself whenever the second
screen cannot show the menu. A text field on the second screen (Brave's address bar) gets Android's own
touch keyboard on that screen: NanoImeService hands it to the other keyboard instead of asking Nano, so no
overlay rises. The decisions run on the host in tests/unit/test_nano_rescue.py (NanoOverlayPause_test.cpp since W39-SYNC035B,
DualFocus.*); this file pins the wiring a host build cannot run: every raise path asks the decision,
the pad is dropped only for a touch-only menu, the chord keys stay Nano's, and a single screen is as before.
"""
import os

from tests import util
from tests.unit import test_dual_screen as dual

NANO = dual.NANO
OVERLAY = NANO + "NanoMenuOverlay.cpp"
INPUT = NANO + "NanoMenuInput.cpp"
RENDER = NANO + "NanoMenuRender.cpp"
PROMPT = NANO + "NanoMenuPrompt.cpp"
HEADER = NANO + "NanoMenu.h"
PLAN = NANO + "NanoOverlayPause.h"
IME = "packages/apps/ShaderControl/java/com/gammaos/shadercontrol/NanoImeService.java"
IME_CHOICE = "packages/apps/ShaderControl/java/com/gammaos/shadercontrol/NanoImeChoice.java"


# W39-SYNC035B: linux-next holds the game through GamePause, gated by the overlay-pause setting.
HOLD = "overlaypause::raiseHolds(property_get_bool(overlaypause::kSettingKey, overlaypause::kSettingDefault),"

class DualFocus(dual.Sections):
    def test_the_decision_lives_in_the_shared_header(self):
        plan = self.left(PLAN)
        self.assertIn("inline Treatment raiseTreatment(RaiseKind kind, nanofocus::FocusKind focus, bool dualOverGame,\n"
                      "                                bool promptFromMainApp = true, bool secondPad = false)", plan)
        # Review 49 (owner, 2026-12-08): a pop-up the main screen's app did not ask for is touch-only too.
        self.assertIn("(kind == RaiseKind::Prompt && !promptFromMainApp)", plan)
        self.assertIn("inline bool isPadEvent(int type, int code)", plan)
        # Only the three menus the user summons for the Nano menus are touch-only; the map, the keyboard and
        # pop-ups need the pad.
        kind = dual.function(plan, "inline bool dualTouchOnlyKind(RaiseKind kind)")
        for k in ("QuickMenu", "Applications", "PowerHold"):
            self.assertIn("RaiseKind::" + k, kind)
        for k in ("ButtonMap", "Keyboard", "Prompt"):
            self.assertNotIn("RaiseKind::" + k, kind)

    def test_overlay_show_asks_the_decision_before_it_drops_input_or_freezes(self):
        show = dual.function(self.left(OVERLAY), "void NanoMenu::overlayShow() {")
        # Review 49: the panel's surfaces are made before the decision (a parked overlay has none yet).
        self.assertLess(show.index("if (mDualPanel && mSecondaryEglSurfaces.empty()) setupSecondaryEglSurfaces();"),
                        show.index("overlaypause::raiseTreatment("))
        self.assertIn('property_set("sys.gammaos.nano.drop_input", treat.dropInput ? "1" : "0");', show)
        # W39-SYNC035B: the freeze is a GamePause hold, gated by the overlay-pause setting (NanoOverlayPause.h).
        self.assertIn("if (treat.freeze && !goingHome &&\n            " + HOLD, show)
        self.assertIn("overlayGameHold(overlaypause::kReasonMenu, true);", show)
        self.assertIn("mDualTouchOnly = !treat.readPad;", show)
        # No unconditional drop_input=1 or freeze is left in the raise.
        self.assertNotIn('property_set("sys.gammaos.nano.drop_input", "1");', show)
        self.assertNotIn("raiseSuspends(", show)
        # The kinds the raise passes: a pop-up, the clock and the keyboard are never touch-only.
        for k in ("Prompt", "Clock", "Keyboard"):
            self.assertIn("RaiseKind::" + k, show)

    def test_a_menu_on_a_layer_already_up_asks_it_too(self):
        text = self.left(OVERLAY)
        self.assertIn("if (!mOverlayWallpaper && menuOpen) overlayMenuRaised(overlaypause::raiseKindForSummon(summon));",
                      text)
        self.assertIn("overlayMenuRaised(overlaypause::raiseKindForSummon(overlayraise::kSummonQuickMenu))",
                      self.left(PROMPT))
        raised = dual.function(text, "void NanoMenu::overlayMenuRaised(overlaypause::RaiseKind kind) {")
        self.assertIn("overlaypause::raiseTreatment(", raised)
        # Over a touch-only menu a menu that needs the pad (the controller view) takes the pad back.
        self.assertIn('if (mDualTouchOnly) property_set("sys.gammaos.nano.drop_input", "1");', raised)
        # A refused move re-freezes the app only for a menu that froze it.
        self.assertIn("quickMenuShowing() && !mDualTouchOnly", text)

    def test_touch_only_needs_the_second_screen_to_show_the_menu(self):
        text = self.left(OVERLAY)
        # dualGameOnMain keeps the touch input check; what it shares with the pad-on-the-monitor menu is in
        # dualGameBehind (swaproles49).
        game = (dual.function(text, "bool NanoMenu::dualGameOnMain() const {") +
                dual.function(text, "bool NanoMenu::dualGameBehind() const {"))
        for cond in ("!mDualPanel", "mSecondaryEglSurfaces.empty()", "mPromptStandalone", "mPromptRaise", "mOskOverApp",
                     "gameOnMonitor()", "mOverlayPausedPkg != mPanelApp",
                     'persist.gammaos.nano.touch_input'):
            self.assertIn(cond, game)
        rec = dual.function(text, "void NanoMenu::overlayTouchOnlyReconcile() {")
        self.assertIn("mTouchInputOff == 1", rec)   # Touch Input turned Off: the pad comes back
        tick = dual.function(text, "void NanoMenu::imeAwayTick() {")
        self.assertIn("(mDualPanel || mMonitorSecond) && !mPanelApp.empty()", tick)
        # single53 (one overlay at a time): the map chord over a touch-only menu opens nothing (the gate, in the
        # chord's body bmapOpenHere since wiibmap53), so the map never takes the pad from a touch-only menu.
        src = self.left(NANO + "NanoMenuButtonMap.cpp")
        chord = dual.function(src, "bool NanoMenu::bmapChordKey(int fd, int code, int value) {")
        run = dual.function(src, "void NanoMenu::bmapChordRun(int fd) {")   # as the chord's button is let go
        self.assertIn("bmapOpenForChord(fd, 0, deviceOfFd(fd), mBmapChordPair);", run)
        self.assertNotIn("overlayMenuRaised(", run)
        self.assertNotIn("overlayMenuRaised(", chord)
        here = dual.function(src, "bool NanoMenu::bmapOpenHere(")
        self.assertIn("if (overGame && overlayGate(nanogate::Chord::ButtonMap) != nanogate::Verdict::Open) return true;", here)
        self.assertNotIn("overlayMenuRaised(", here)
        self.assertNotIn("mBmapOverTouchOnly", src)
        # The Quick Menu's Button Map row (wiibmap53, merged with single53): the Quick Menu closes and the map
        # opens over the game alone; only then does the map's raise take the pad (as the chord over the game).
        row = dual.function(src, "void NanoMenu::bmapOpenFromQuickMenu() {")
        self.assertLess(row.index("bmapOpenOverApp(&dev);"), row.index("overlayMenuRaised(overlaypause::RaiseKind::ButtonMap);"))

    def test_the_pad_comes_back_when_the_second_screen_cannot_show_the_menu(self):
        """R1: a touch-only menu ends, and Nano drops the input and freezes as on a single screen, when the
        second screen's surfaces are gone, the overlay turned into the home, or the UI did not reach the panel."""
        text = self.left(OVERLAY)
        rec = dual.function(text, "void NanoMenu::overlayTouchOnlyReconcile() {")
        for cond in ("!mDualPanel", "mSecondaryEglSurfaces.empty()", "mOverlayWallpaper", "!mUiOnPanel",
                     "mEscGate.take();",
                     "mOverlayWallpaper, mRaiseKind, mRaiseFocus.kind))"):
            self.assertIn(cond, rec)
        poll = dual.function(text, "void NanoMenu::overlayPoll() {")
        self.assertIn("overlayTouchOnlyReconcile();", poll)

    def test_hide_gives_the_game_nothing_to_lose(self):
        hide = dual.function(self.left(OVERLAY), "void NanoMenu::overlayHide() {")
        # The fence that drops the input up to now is for a dismissing Back the game never saw; a touch-only
        # menu never dropped anything, so a press the game was meant to get is not dropped.
        self.assertIn("if (!mDualTouchOnly) {", hide)
        self.assertIn("mDualTouchOnly = false;", hide)

    def test_nano_does_not_take_the_pad_back_while_a_touch_only_menu_is_up(self):
        self.assertIn("!mDualTouchOnly &&\n        !android::base::GetBoolProperty(\"sys.gammaos.nano.drop_input\", false))\n        mEscGate.take();",
                      self.left(OVERLAY))

    def test_a_game_being_closed_gets_its_esc_with_an_app_on_the_second_screen(self):
        """The once a second look that takes the pad back shut the input gate about a second into the wait for
        RetroArch's save: the Esc sent again was dropped, and RetroArch was force-stopped without its save.
        EscGate's rules run on the host (NanoOverlayPause_test.cpp); each wait opens and closes it here."""
        text = self.left(OVERLAY)
        waits = (dual.function(text, "void NanoMenu::overlayQuitToHome(bool keepApp) {"),
                 dual.function(text, "void NanoMenu::overlayCloseRunningApp("),
                 self.left(NANO + "NanoMenuPS3Folder.cpp"))
        for wait in waits:
            esc = wait.index('property_set("sys.gammaos.nano.overlay_esc", "1");')
            self.assertEqual(wait[:esc].rstrip()[-len("mEscGate.open();"):], "mEscGate.open();")
            self.assertGreater(wait.index("mEscGate.close("), wait.rindex('"sys.gammaos.nano.overlay_esc", "1"'))

    def test_a_file_move_that_closes_retroarch_gives_the_pad_back_to_the_menu(self):
        """It left the input gate open: with the launcher up, the pad also reached the app behind it."""
        move = dual.function(self.left(NANO + "NanoMenuPS3Folder.cpp"), "void NanoMenu::fileCopyThreadFunc(")
        end = " ".join(move[move.index("mEscGate.close("):].split(";")[0].split())
        self.assertEqual(end, 'mEscGate.close(property_get_bool("sys.gammaos.nano.show_overlay", false) && '
                              '!property_get_bool("sys.gammaos.nano.touch_only", false))')

    def test_poll_input_ignores_only_the_pad(self):
        poll = self.left(INPUT)
        gate = "if (mDualTouchOnly && !mKeyReplayTouch && !touchEv && overlaypause::isPadEvent(ev.type, ev.code))\n                continue;"
        self.assertIn(gate, poll)
        # It sits after the Anbernic and Start + Select chords, the pair combos and Back (earlier in the loop,
        # unchanged), so the button chord still opens the Quick Menu and Home (R1), and right before the
        # touchscreen handling.
        self.assertIn(gate + "\n            // Touchscreen -> OSK. Read straight from the shared evdev stream:", poll)
        self.assertIn("pairMarkUsed(-1);", poll)   # the context above it: the pair handling it follows

    def test_the_keyboard_for_a_game_stays_on_the_main_screen_and_is_drawn(self):
        raw = dual.function(self.left(OVERLAY), "bool NanoMenu::panelUiRaw(bool* overGame) const {")
        self.assertIn("((!mPromptStandalone && !mPromptRaise) || mPromptToSecond) && !mOskOverApp;", raw)
        render = self.left(RENDER)
        self.assertIn("const bool oskOnSecondary = mPs3Xmb && !setupBlankDual && !mDualPanel &&", render)

    def test_a_field_on_the_second_screen_goes_to_the_system_keyboard(self):
        ime = self.left(IME)
        # Nano is never asked: no request property is set on this path, which ends before the request below.
        route = ime[ime.index("if (fieldOnSecondScreen(info)) {"):ime.index("mInfo = info;")]
        self.assertIn("switchAway();", route)
        self.assertIn('SystemProperties.set(PROP + "ime_away", "1");', route)
        self.assertNotIn("osk_req", route)
        decide = ime[ime.index("    static boolean secondScreenField("):ime.index("    private void switchAway()")]
        for part in ('"dual".equals(mode)', '"dual".equals(arranged)', "displayId != Display.DEFAULT_DISPLAY",
                     "fieldPkg.equals(panelApp)"):
            self.assertIn(part, decide)
        # Nano gives its own keyboard back once the second screen's app is gone.
        tick = dual.function(self.left(OVERLAY), "void NanoMenu::imeAwayTick() {")
        self.assertIn("selectDefaultIme();", tick)
        self.assertIn("panelAppTick", self.left(OVERLAY))
        self.assertIn("    imeAwayTick();\n    panelTouchSync();", self.left(OVERLAY))

    def test_the_switch_does_not_depend_on_the_enabled_list(self):
        """Live 2026-12-09 (build 49): getEnabledInputMethodList() in the service came back without LatinIME,
        so nothing switched and Nano's 1-px keyboard stayed current under Brave's address bar."""
        ime = self.left(IME)
        away = ime[ime.index("    private void switchAway() {"):ime.index("    private static boolean write(")]
        # Enabled list first, then every installed one, each failure logged with the list sizes.
        self.assertLess(away.index("imm.getEnabledInputMethodList()"), away.index("imm.getInputMethodList()"))
        self.assertIn('"no other keyboard found: list sizes "', away)
        self.assertIn("switchInputMethod(id);", away)
        # An exception or a service still alive after 500 ms is a second try, then Nano's.
        self.assertIn("SWITCH_CHECK_MS = 500", ime)
        self.assertIn("switchToNextInputMethod(false)", away)
        self.assertIn("if (threw) {", away)   # the next-keyboard switch only after a refused one, not a late one
        self.assertIn('PROP + "ime_need_switch"', away)
        self.assertIn('PROP + "ime_other"', away)
        self.assertIn("mMain.removeCallbacks(mSwitchCheck);   // the switch took", ime)
        # The restore direction never asks the service's lists: Nano does it as root with "ime enable; ime set".
        self.assertNotIn("getEnabledInputMethodList", ime[ime.index("public void onFinishInputView"):ime.index("    private boolean fieldOnSecondScreen")])
        self.assertIn("NanoImeChoice.choose(getPackageName(), cands)", ime)
        self.assertIn("class NanoImeChoice", self.left(IME_CHOICE))

    def test_nano_switches_as_root_when_the_service_could_not(self):
        text = self.left(OVERLAY)
        fb = dual.function(text, "void NanoMenu::imeFallbackTick() {")
        for part in ('"sys.gammaos.nano.ime_need_switch"', 'property_set("sys.gammaos.nano.ime_need_switch", "");',
                     "mPanelApp.empty()", "mPanelApp != need", "mOskOverApp", "mImeFallbackTries >= 3",
                     "nanoseam::keyboards::currentLine()", "com.gammaos.shadercontrol",
                     "pickOtherIme(nanoseam::keyboards::enabledList(), hint)", "selectImeNow(id);"):
            self.assertIn(part, fb)
        # The lookups are Android's commands, behind the Keyboards seam (CU-W40-C1).
        kb = self.left(NANO + "platform/firmware/Keyboards.cpp")
        for part in ("dumpsys input_method 2>/dev/null | grep -m1 mCurMethodId", "ime list -s 2>/dev/null"):
            self.assertIn(part, kb)
        # The restore may have run during the lookups: rechecked before and after the switch.
        self.assertEqual(fb.count('property_get_bool("sys.gammaos.nano.ime_away", false)'), 2)
        # review50: the switch runs on this thread, so the second check really comes after it.
        self.assertNotIn("selectIme(id);", fb)
        self.assertLess(fb.index("selectImeNow(id);"), fb.rindex("selectDefaultIme();"))
        pick = dual.function(text, "static std::string pickOtherIme(const std::string& listOut, const std::string& hint) {")
        self.assertIn('rfind("com.gammaos.shadercontrol/", 0) == 0', pick)
        self.assertIn('find("latin")', pick)
        # Only while the second screen's keyboard is in use; the tick still ends it when the app is gone.
        tick = dual.function(text, "void NanoMenu::imeAwayTick() {")
        self.assertLess(tick.index("imeFallbackTick();"), tick.index("selectDefaultIme();"))
        self.assertLess(tick.index('property_get_bool("sys.gammaos.nano.ime_away", false)'), tick.index("imeFallbackTick();"))
        for part in ('property_set("sys.gammaos.nano.ime_need_switch", "");', "mImeFallbackTries = 0;"):
            self.assertIn(part, tick)
        header = self.left(HEADER)
        for decl in ("void imeFallbackTick();", "int mImeFallbackTries = 0;"):
            self.assertIn(decl, header)

    def test_header_declares_what_the_overlay_uses(self):
        header = self.left(HEADER)
        for decl in ("bool dualGameOnMain() const;", "void overlayMenuRaised(overlaypause::RaiseKind kind);",
                     "void overlayTouchOnlyReconcile();", "void imeAwayTick();", "bool mDualTouchOnly = false;"):
            self.assertIn(decl, header)


class DualFocusReview49(dual.Sections):
    """Review 49 (owner, 2026-12-08): a touch-only menu holds the panel's touches and the function button,
    pop-ups go to the second screen unless the main screen's app asked, and three edge cases."""

    def test_a_touch_only_menu_holds_the_panels_touches(self):
        sync = dual.function(self.left(OVERLAY), "void NanoMenu::panelTouchSync() {")
        self.assertIn("if (mDualTouchOnly && uiOnPanel && secondDisp >= 0)", sync)
        self.assertIn('property_set("sys.gammaos.nano.touch_hold", std::to_string(hold).c_str());', sync)
        self.assertIn('property_set("sys.gammaos.nano.touch_only", touchOnly ? "1" : "0");', sync)
        rec = dual.function(self.left(OVERLAY), "void NanoMenu::overlayTouchOnlyReconcile() {")
        self.assertTrue(rec.split("\n")[1].strip().startswith("panelTouchSync();"))
        hide = dual.function(self.left(OVERLAY), "void NanoMenu::overlayHide() {")
        self.assertIn("panelTouchSync();   // the panel's touches back to its app", hide)
        rc = self.left(NANO + "gammaos-nano.rc")
        for svc in ("gammaos-nano", "gammaos-nano-overlay"):
            block = rc[rc.index("on property:init.svc.%s=stopped\n" % svc):]
            block = block[:block.index("\n\n")]
            self.assertIn("setprop sys.gammaos.nano.touch_hold -1", block)
            self.assertIn("setprop sys.gammaos.nano.touch_only 0", block)
        disp = self.left("frameworks/native/services/inputflinger/dispatcher/InputDispatcher.cpp")
        self.assertIn('if (gammaos::nanoTouchHoldDrops(isFromSource(motionEntry->source,\n'
                      '                                                             AINPUT_SOURCE_TOUCHSCREEN),', disp)
        # review51: a mouse is Nano's too while it holds a screen (its clicks also reached the game).
        self.assertIn('gammaos::nanoTouchHoldDropsMouse(\n'
                      '                            isFromSource(motionEntry->source, AINPUT_SOURCE_MOUSE) ||', disp)
        pwm = self.left("frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java")
        self.assertIn('"1".equals(SystemProperties.get("sys.gammaos.nano.touch_only", "0"))', pwm)

    def test_the_game_keeps_start_and_select_under_a_touch_only_menu(self):
        poll = self.left(INPUT)
        self.assertIn("if (!mKeyReplaying && !mDualTouchOnly) {\n                if (pairIdx >= 0", poll)

    def test_the_controller_view_is_never_opened_over_a_touch_only_menu(self):
        """single53 (one overlay at a time, owner 2026-12-16): the map is no longer opened over the touch-only
        Quick Menu or Applications, so there is no pad to give back when it closes."""
        bmap = self.left(NANO + "NanoMenuButtonMap.cpp")
        self.assertNotIn("mBmapOverTouchOnly", bmap)
        close = dual.function(bmap, "void NanoMenu::bmapClose(bool resumeApp, const char* why) {")
        self.assertNotIn("overlayMenuRaised(", close)
        self.assertNotIn("mBmapOverTouchOnly", self.left(NANO + "NanoMenu.h"))
        self.assertNotIn("mBmapOverTouchOnly", self.left(OVERLAY))

    def test_pop_ups_go_to_the_second_screen_unless_the_game_asked(self):
        ov = self.left(OVERLAY)
        to2 = dual.function(ov, "bool NanoMenu::promptToSecond(const nanoprompt::Request& req) const {")
        self.assertIn('return req.appPkg != android::base::GetProperty("sys.gammaos.gamepad.fg_pkg", "");', to2)
        self.assertIn("if (req.appPkg.empty()) return true;", to2)
        self.assertIn("persist.gammaos.nano.touch_input", to2)
        game = dual.function(ov, "bool NanoMenu::dualGameBehind() const {")
        self.assertIn("((mPromptStandalone || mPromptRaise) && !mPromptToSecond)", game)
        prompt = self.left(PROMPT)
        self.assertLess(prompt.index("mPromptToSecond = promptToSecond(req);"), prompt.index("mPromptRaise = true;"))
        # The pad under a touch-only pop-up is the game's: it never answers the pop-up. Nor another player's
        # while player 1 holds the function button.
        self.assertIn("!(mDualTouchOnly && !mKeyReplayTouch && overlaypause::isPadEvent(ev.type, ev.code)\n"
                      "                  && !(mAnbernicHeld && fdHotkeys(fd)))", self.left(INPUT))
        # Pop-ups wait for a touch-only menu as for the Quick Menu.
        self.assertIn('if (mOverlayMode && mOverlayShown && mDualTouchOnly && !mPromptUp) return "touch-only menu";', prompt)

    def test_no_quick_menu_by_itself_on_a_monitor_plug_in(self):
        menu = self.left(NANO + "NanoMenu.cpp")
        self.assertNotIn("monitor plugged in behind the game: Quick Menu on the panel", menu)
        self.assertNotIn("mPanelRaisePending", menu + self.left(HEADER) + self.left(OVERLAY))
        # The parked loop's look at the displays raises nothing, under any name.
        start = menu.index("// Dual screen: a monitor plugged in or out behind the game, checked about once a")
        block = menu[start:menu.index("panelAppTick();   // dual screen: the panel's app exiting while a game runs", start)]
        self.assertNotIn("show_overlay", block)
        self.assertNotIn("qs_summon", block)

    def test_launches_in_dual_screen_keep_the_game_and_open_elsewhere(self):
        tlpm = self.left("frameworks/base/services/core/java/com/android/server/wm/TaskLaunchParamsModifier.java")
        self.assertIn("GammaosInputMode.current().keepsTaskOnItsScreen(taskRoot.getDisplayId(),", tlpm)
        self.assertIn("GammaosInputMode.current().fallbackLaunchDisplay(stockDisplayId, appCaller);", tlpm)
        self.assertLess(tlpm.index("keepsTaskOnItsScreen("), tlpm.index('appendLog("display-area-from-source="'))

    def test_every_recovery_lets_go_of_the_touch_holds(self):
        rescue = self.left(NANO + "rescue/nano_rescue.cpp")
        self.assertIn('setProp("sys.gammaos.nano.touch_hold", "-1");', rescue)
        self.assertIn('setProp("sys.gammaos.nano.touch_only", "0");', rescue)
        rc = self.left(NANO + "gammaos-nano.rc")
        for svc in ("gammaos-nano", "gammaos-nano-overlay"):
            block = rc[rc.index("on property:init.svc.%s=stopped\n" % svc):]
            block = block[:block.index("\n\n")]
            self.assertIn("write /proc/sys/vm/dirty_bytes 33554432", block)   # the write buffer's idle cap too

    def test_a_usb_pop_up_names_the_callers_own_package(self):
        usb = self.left("frameworks/base/services/usb/java/com/android/server/usb/UsbUserPermissionManager.java")
        start = usb.index("    private void requestNanoPermission(")
        body = usb[start:usb.index("\n    }\n", start)]
        self.assertIn("pkgUid = pm.getPackageUidAsUser(packageName, UserHandle.getUserId(uid));", body)
        self.assertIn("if (pkgUid != uid) {", body)
        self.assertIn('args.put("app_pkg", appPkg);', body)
        self.assertNotIn('args.put("app_pkg", packageName);', body)


class ControllerNeverOnTheSecondScreen(dual.Sections):
    """Owner rule 2026-12-10 (ctlfocus): in Dual Screen the controller never has focus on the second
    screen. The framework sends the pad to the main screen only (test_input_mode.py, test_dual_screen.py);
    this pins Nano's side: a UI the pad would drive never draws on the second screen, there is no
    Controller Focus row, and the Quick Menu, Back hold and the keyboard on the second screen are kept."""

    def test_only_a_touch_only_ui_goes_to_the_second_screen(self):
        raw = dual.function(self.left(OVERLAY), "bool NanoMenu::panelUiRaw(bool* overGame) const {")
        # Touch-only is what the raise decided (overlaypause::raiseTreatment, no per-frame property read).
        self.assertIn("s.touchOnly = mDualTouchOnly;", raw)
        self.assertNotIn("dockNotice", raw)   # the dock notice is no exception: it draws on the main screen
        self.assertNotIn("property_get", raw)
        self.assertNotIn("GetBoolProperty", raw)
        self.assertNotIn("dualGameOnMain()", raw)
        target = self.left(NANO + "NanoDisplayTarget.cpp")
        self.assertIn("if (!s.touchOnly) return false;", target)
        self.assertNotIn("dockNotice", target)
        # The pure decision sits before every other rule.
        body = dual.function(target, "bool uiOnPanel(const UiState& s) {")
        self.assertLess(body.index("!s.touchOnly"), body.index("s.overGame"))
        self.assertIn("bool touchOnly = false;", self.left(NANO + "NanoDisplayTarget.h"))

    def test_the_panel_ui_is_touch_only_so_the_pad_never_drives_it(self):
        # Over a game the raise sets mDualTouchOnly for the touch-only kinds only; the controller view
        # (ButtonMap) takes the pad and so draws on the main screen.
        plan = self.left(PLAN)
        kind = dual.function(plan, "inline bool dualTouchOnlyKind(RaiseKind kind)")
        self.assertNotIn("ButtonMap", kind)
        self.assertIn("overlayGate(nanogate::Chord::ButtonMap)",
                      dual.function(self.left(NANO + "NanoMenuButtonMap.cpp"),
                                    "bool NanoMenu::bmapOpenHere("))   # the chord's body (wiibmap53)
        # And the pad is ignored for it (the Anbernic / Back chords stay Nano's, as before).
        self.assertIn("mDualTouchOnly && !mKeyReplayTouch && !touchEv && overlaypause::isPadEvent(ev.type, ev.code)",
                      self.left(INPUT))

    def test_no_controller_focus_row_or_setting(self):
        for name in ("NanoMenuPS3Menu.cpp", "NanoMenuMonitorMode.cpp", "NanoMenu.h", "NanoMenuOverlay.cpp"):
            text = self.left(NANO + name)
            self.assertNotIn('"Controller Focus"', text, name)
            self.assertNotIn("persist.gammaos.display.ctrl_focus", text, name)
            self.assertNotIn("sys.gammaos.display.controller", text, name)
        self.assertNotIn("controllerFocusValue", self.left(NANO + "NanoScreenChoice.h"))
        # Switch Screen still only glows the main screen (it stays the stub it was; ctlfocus-4).
        swap = dual.function(self.left(OVERLAY), "void NanoMenu::screenSwap() {")
        self.assertIn("nanoscreen::kControllerDisplay", swap)

    def test_the_quick_menu_and_back_hold_do_not_need_pad_focus_on_the_second_screen(self):
        pwm = self.left(dual.REL_PWM)
        # The chord is read by PhoneWindowManager and Nano from the device's own keys, not from a
        # display's focus, and the Back hold does not ask for a second screen's key target.
        self.assertIn('nanoSummonQuickMenu("Anbernic button");', pwm)
        self.assertNotIn("mNanoBackDisplayId", pwm)
        self.assertNotIn("mNanoChordDisplayId", pwm)

    def test_the_second_screens_keyboard_stays_touch_only(self):
        owner = self.left(dual.SERVER + "wm/GammaosImeOwner.java")
        self.assertIn("static int afterUserAction(int owner, boolean dual, int displayId, boolean eligible,", owner)
        self.assertNotIn("controllerDisplay", owner)
        self.assertIn('gammaosImeUserAction(displayId, "touch");', self.left(dual.REL_WMS))


class OverThePhotoPicker(util.TestCase):
    """Android's photo picker is MediaProvider's: nothing to suspend or close (Focus kind None), but the menu
    goes over it as over an app (NanoFocus.h shownKind; the rule itself is NanoFocus_test.cpp's). Read from
    nano/ itself, not the patch made from it."""

    def body(self, file, signature):
        return dual.function(util.slurp(os.path.join(util.ROOT, "nano", file), text=True), signature)

    def test_the_raise_is_over_it_not_nanos_home(self):
        show = self.body("NanoMenuOverlay.cpp", "void NanoMenu::overlayShow() {")
        self.assertIn('bool appBehind = property_get_bool("sys.gammaos.nano.app_launched", false) ||\n'
                      '                         (mRaiseFocus.shownKind() != nanofocus::FocusKind::None && '
                      'strcmp(wp, "1") != 0);', show)

    def test_in_dual_screen_the_menu_is_touch_only_over_it(self):
        show = self.body("NanoMenuOverlay.cpp", "void NanoMenu::overlayShow() {")
        self.assertIn("overlaypause::raiseTreatment(kind, mRaiseFocus.shownKind(), dualGameOnMain(), "
                      "!mPromptToSecond, secondPad)", show)
        raised = self.body("NanoMenuOverlay.cpp", "void NanoMenu::overlayMenuRaised(overlaypause::RaiseKind kind) {")
        self.assertIn("overlaypause::raiseTreatment(kind, mRaiseFocus.shownKind(), dualGameOnMain(), true, secondPad)",
                      raised)
        self.assertIn("mRaiseFocus.storageUi ||",
                      self.body("NanoMenuOverlay.cpp", "bool NanoMenu::dualGameBehind() const {"))
        # The hold asks what may be suspended, never what is shown.
        for body in (show, raised):
            self.assertIn("mOverlayWallpaper, kind, mRaiseFocus.kind))", body)

    def test_no_touchscreen_is_touch_input_off(self):
        """A handheld without a touchscreen (the RG ARC-S): all three places that ask for Touch Input."""
        for signature in ("bool NanoMenu::dualGameOnMain() const {", "void NanoMenu::overlayTouchOnlyReconcile() {",
                          "bool NanoMenu::promptToSecond(const nanoprompt::Request& req) const {"):
            self.assertIn("touchscreenPresent()", self.body("NanoMenuOverlay.cpp", signature))

    def test_home_held_over_it_goes_home(self):
        behind = self.body("NanoMenuPS3Menu.cpp", "bool NanoMenu::quickAppBehind() const {")
        self.assertIn("const nanofocus::FocusKind shown = mRaiseFocus.shownKind();", behind)
        self.assertIn("quickAppBehind()", self.body("NanoMenuInput.cpp", "void NanoMenu::functionHomeHeld() {"))
