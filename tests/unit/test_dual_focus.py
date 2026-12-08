"""Dual Screen focus (build 48, item dualfocus, owner rules R1 and R2, decisions D1 and D2 of 2026-12-08).

In Dual Screen over a game on the main screen Nano's Quick Menu, Applications view and power-hold menu are
touch-only on the second screen: the game keeps running (no suspend), keeps the controller (no drop_input)
and Nano does not read the pad for them. The Quick Menu stays reachable by the button chord (the Anbernic or
Home function button, Start + Select) and by touch; Nano takes the pad back by itself whenever the second
screen cannot show the menu. A text field on the second screen (Brave's address bar) gets Android's own
touch keyboard on that screen: NanoImeService hands it to the other keyboard instead of asking Nano, so no
overlay rises. The decisions run on the host in tests/unit/test_nano_rescue.py (NanoSuspendPlan_test.cpp,
DualFocus.*); this file pins the wiring a host build cannot run: every raise path asks the decision,
the pad is dropped only for a touch-only menu, the chord keys stay Nano's, and a single screen is as before.
"""
import re

from tests.unit import test_dual_screen as dual

NANO = dual.NANO
OVERLAY = NANO + "NanoMenuOverlay.cpp"
INPUT = NANO + "NanoMenuInput.cpp"
RENDER = NANO + "NanoMenuRender.cpp"
PROMPT = NANO + "NanoMenuPrompt.cpp"
HEADER = NANO + "NanoMenu.h"
PLAN = NANO + "NanoSuspendPlan.h"
IME = "packages/apps/ShaderControl/java/com/gammaos/shadercontrol/NanoImeService.java"


class DualFocus(dual.Sections):
    def test_the_decision_lives_in_the_shared_header(self):
        plan = self.left(PLAN)
        self.assertIn("inline Treatment raiseTreatment(RaiseKind kind, nanofocus::FocusKind focus, bool dualOverGame)", plan)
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
        self.assertIn("nanosuspend::raiseTreatment(kind, mRaiseFocus.kind, dualGameOnMain())", show)
        self.assertIn('property_set("sys.gammaos.nano.drop_input", treat.dropInput ? "1" : "0");', show)
        self.assertIn("if (treat.freeze) overlayPauseApp(true);", show)
        self.assertIn("mDualTouchOnly = !treat.readPad;", show)
        # No unconditional drop_input=1 or freeze is left in the raise.
        self.assertNotIn('property_set("sys.gammaos.nano.drop_input", "1");', show)
        self.assertNotIn("nanosuspend::raiseSuspends(", show)
        # The kinds the raise passes: a pop-up, the clock and the keyboard are never touch-only.
        for k in ("Prompt", "Clock", "Keyboard"):
            self.assertIn("RaiseKind::" + k, show)

    def test_a_menu_on_a_layer_already_up_asks_it_too(self):
        text = self.left(OVERLAY)
        self.assertIn("if (!mOverlayWallpaper && menuOpen) overlayMenuRaised(nanosuspend::raiseKindForSummon(summon));",
                      text)
        self.assertIn("overlayMenuRaised(nanosuspend::raiseKindForSummon(overlayraise::kSummonQuickMenu))",
                      self.left(PROMPT))
        raised = dual.function(text, "void NanoMenu::overlayMenuRaised(nanosuspend::RaiseKind kind) {")
        self.assertIn("nanosuspend::raiseTreatment(kind, mRaiseFocus.kind, dualGameOnMain())", raised)
        # Over a touch-only menu a menu that needs the pad (the controller view) takes the pad back.
        self.assertIn('if (mDualTouchOnly) property_set("sys.gammaos.nano.drop_input", "1");', raised)
        # A refused move re-freezes the app only for a menu that froze it.
        self.assertIn("quickMenuShowing() && !mDualTouchOnly", text)

    def test_touch_only_needs_the_second_screen_to_show_the_menu(self):
        text = self.left(OVERLAY)
        game = dual.function(text, "bool NanoMenu::dualGameOnMain() const {")
        for cond in ("!mDualPanel", "mSecondaryEglSurfaces.empty()", "mPromptStandalone", "mPromptRaise", "mOskOverApp",
                     "gameOnMonitor()", "mOverlayPausedPkg != mPanelApp",
                     'persist.gammaos.nano.touch_input'):
            self.assertIn(cond, game)
        rec = dual.function(text, "void NanoMenu::overlayTouchOnlyReconcile() {")
        self.assertIn("mTouchInputOff == 1", rec)   # Touch Input turned Off: the pad comes back
        tick = dual.function(text, "void NanoMenu::imeAwayTick() {")
        self.assertIn("(mDualPanel || mMonitorSecond) && !mPanelApp.empty()", tick)
        bm = dual.function(self.left(NANO + "NanoMenuButtonMap.cpp"), "bool NanoMenu::bmapChordKey(int fd, int code, int value) {")
        self.assertIn("if (mDualTouchOnly) overlayMenuRaised(nanosuspend::RaiseKind::ButtonMap);", bm)

    def test_the_pad_comes_back_when_the_second_screen_cannot_show_the_menu(self):
        """R1: a touch-only menu ends, and Nano drops the input and freezes as on a single screen, when the
        second screen's surfaces are gone, the overlay turned into the home, or the UI did not reach the panel."""
        text = self.left(OVERLAY)
        rec = dual.function(text, "void NanoMenu::overlayTouchOnlyReconcile() {")
        for cond in ("!mDualPanel", "mSecondaryEglSurfaces.empty()", "mOverlayWallpaper", "!mUiOnPanel",
                     'property_set("sys.gammaos.nano.drop_input", "1");',
                     "nanosuspend::raiseSuspends(mRaiseKind, mRaiseFocus.kind)"):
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
        self.assertIn("!mDualTouchOnly &&\n        !android::base::GetBoolProperty(\"sys.gammaos.nano.drop_input\", false))",
                      self.left(OVERLAY))

    def test_poll_input_ignores_only_the_pad(self):
        poll = self.left(INPUT)
        gate = "if (mDualTouchOnly && !mKeyReplayTouch && !touchEv && nanosuspend::isPadEvent(ev.type, ev.code))\n                continue;"
        self.assertIn(gate, poll)
        # It sits after the Anbernic and Start + Select chords, the pair combos and Back (earlier in the loop,
        # unchanged), so the button chord still opens the Quick Menu and Home (R1), and right before the
        # touchscreen handling.
        self.assertIn(gate + "\n            // Touchscreen -> OSK. Read straight from the shared evdev stream:", poll)
        self.assertIn("pairMarkUsed(-1);", poll)   # the context above it: the pair handling it follows

    def test_the_keyboard_for_a_game_stays_on_the_main_screen_and_is_drawn(self):
        raw = dual.function(self.left(OVERLAY), "bool NanoMenu::panelUiRaw(bool* overGame) const {")
        self.assertIn("!mPromptStandalone && !mPromptRaise &&\n                 !mOskOverApp;", raw)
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

    def test_header_declares_what_the_overlay_uses(self):
        header = self.left(HEADER)
        for decl in ("bool dualGameOnMain() const;", "void overlayMenuRaised(nanosuspend::RaiseKind kind);",
                     "void overlayTouchOnlyReconcile();", "void imeAwayTick();", "bool mDualTouchOnly = false;"):
            self.assertIn(decl, header)
