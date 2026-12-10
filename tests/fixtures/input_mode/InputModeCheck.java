package com.android.server.wm;

import java.util.HashMap;
import java.util.Map;

/**
 * Runs GammaosInputMode's decisions on the host (tests/unit/test_input_mode.py), and a model of the
 * paths that move focus in Android (a tap outside the focused window, an app starting, a key that
 * names a display, a focus pass), each asking the mode as WindowManager, PhoneWindowManager and
 * InputDispatcher do. Prints a FAIL line per failed check, then "N checks, M failed".
 */
public final class InputModeCheck {
    static int checks = 0;
    static int failures = 0;

    static void check(String name, Object got, Object want) {
        checks++;
        if (!String.valueOf(got).equals(String.valueOf(want))) {
            failures++;
            System.out.println("FAIL " + name + ": got " + got + ", want " + want);
        }
    }

    static final int NONE = GammaosInputMode.NO_DISPLAY;
    static final int MAIN = GammaosInputMode.MAIN_DISPLAY;
    static final int SECOND = 3;   // the panel beside a monitor (not fixed at 2)
    static final int KEY_A = 96;   // KeyEvent.KEYCODE_BUTTON_A
    static final int HOME = GammaosInputMode.KEY_HOME;
    static final int BACK = GammaosInputMode.KEY_BACK;
    static final int APP_SWITCH = GammaosInputMode.KEY_APP_SWITCH;

    /**
     * The focus paths of stock Android, with GammaosInputMode's decisions where Thimsy asks it. The
     * controller's events name no display, so InputDispatcher sends them to eventTargetDisplay:
     * the main screen in dual screen mode, else the top focused display (keyDisplay's rule).
     */
    static final class Model {
        GammaosInputMode mode;
        int top = MAIN;
        // moveDisplayToTopIfAllowed's input syncs, each a wait on the reader thread.
        int syncs = 0;
        final Map<Integer, String> focusedApp = new HashMap<>();

        Model(GammaosInputMode mode) {
            this.mode = mode;
        }

        /** WindowManagerService.moveDisplayToTopInternal (a key naming a display, a tap). */
        void moveDisplayToTop(int display) {
            if (mode.mayTakeTopFocus(display)) top = display;
        }

        /** InputDispatcher -> onPointerDownOutsideFocusLocked: a tap on APP's window. */
        void tap(int display, String app) {
            final boolean focused = app.equals(focusedApp.get(display));
            switch (mode.tapAction(display, focused)) {
                case GammaosInputMode.TAP_FOCUS_WINDOW:
                    break;
                case GammaosInputMode.TAP_FOCUS_TASK:
                    focusedApp.put(display, app);   // that screen's focus only
                    break;
                default:   // stock: handleTapOutsideFocusInsideSelf
                    moveDisplayToTop(display);
                    focusedApp.put(display, app);
                    break;
            }
            focusPass();
        }

        /** An activity starting or coming to the front on DISPLAY (ActivityStarter, Task.moveToFront). */
        void launch(int display, String app) {
            focusedApp.put(display, app);
            moveDisplayToTop(display);
            focusPass();
        }

        /** PhoneWindowManager.interceptKeyBeforeQueueing: a key naming a display not top focused. */
        void keyNaming(int display) {
            final int target = mode.keyDisplay(display, top, KEY_A);
            if (target != top && mode.mayTakeTopFocus(target)) {
                moveDisplayToTop(target);
                syncs++;
            }
            focusPass();
        }

        /** RootWindowContainer.updateFocusedWindowLocked. */
        void focusPass() {
            final int forced = mode.forcedTopFocusDisplay();
            if (forced != NONE) top = forced;
        }

        /** The app the controller's next key reaches. */
        String controller() {
            return focusedApp.get(mode.keyDisplay(NONE, top, KEY_A));
        }
    }

    static Model dualWithBrowser() {
        final Model m = new Model(GammaosInputMode.of(SECOND));
        m.focusedApp.put(MAIN, "game");
        m.focusedApp.put(SECOND, "browser");
        m.focusPass();
        return m;
    }

    public static void main(String[] args) {
        // The mode itself.
        final GammaosInputMode regular = GammaosInputMode.of(NONE);
        final GammaosInputMode dual = GammaosInputMode.of(SECOND);
        check("no second screen is regular", regular.isDualScreen(), false);
        check("regular is the shared regular mode", regular == GammaosInputMode.REGULAR_MODE, true);
        check("display 0 as the second is regular", GammaosInputMode.of(MAIN).isDualScreen(),
                false);
        check("a second screen is dual", dual.isDualScreen(), true);
        check("main", dual.mainDisplayId, MAIN);
        check("second", dual.secondDisplayId, SECOND);
        check("equal modes", dual.equals(GammaosInputMode.of(SECOND)), true);
        check("another second screen is another mode", dual.equals(GammaosInputMode.of(5)), false);
        check("toString", dual.toString(), "DUAL_SCREEN main=0 second=3");
        // Owner rule 2026-12-10: the controller never has focus on the second screen. The mode holds
        // no controller owner but the main screen, and controllerDisplay is the main screen in dual
        // screen mode whatever display is top focused, the top focused one in regular mode (stock).
        for (int topFocused : new int[] {MAIN, SECOND, 5, NONE}) {
            check("dual: the controller's display, top " + topFocused,
                    dual.controllerDisplay(topFocused), MAIN);
        }
        check("regular: the controller follows the top focus (stock)",
                regular.controllerDisplay(SECOND), SECOND);
        check("the controller's display is never the second screen",
                dual.controllerDisplay(SECOND) != dual.secondDisplayId, true);
        check("toString regular", regular.toString(), "REGULAR");

        // Publishing: regular until WindowManager's first pass; true only on a change.
        check("current before any pass", GammaosInputMode.current(), "REGULAR");
        check("publish dual", GammaosInputMode.publish(dual), true);
        check("publish it again", GammaosInputMode.publish(GammaosInputMode.of(SECOND)), false);
        check("current", GammaosInputMode.current().isDualScreen(), true);
        check("publish regular", GammaosInputMode.publish(regular), true);
        check("current again", GammaosInputMode.current().isDualScreen(), false);

        // The decisions.
        check("regular: any display may take the top", regular.mayTakeTopFocus(SECOND), true);
        check("dual: the main screen may", dual.mayTakeTopFocus(MAIN), true);
        check("dual: the second screen may not", dual.mayTakeTopFocus(SECOND), false);
        check("dual: nor another display", dual.mayTakeTopFocus(7), false);
        check("forced top: regular", regular.forcedTopFocusDisplay(), NONE);
        check("forced top: dual", dual.forcedTopFocusDisplay(), MAIN);
        check("tap: regular", regular.tapAction(SECOND, false), GammaosInputMode.TAP_STOCK);
        check("tap: dual, main screen", dual.tapAction(MAIN, false), GammaosInputMode.TAP_STOCK);
        check("tap: dual, second screen's focused app", dual.tapAction(SECOND, true),
                GammaosInputMode.TAP_FOCUS_WINDOW);
        check("tap: dual, another app there", dual.tapAction(SECOND, false),
                GammaosInputMode.TAP_FOCUS_TASK);
        check("tap: dual, a virtual display", dual.tapAction(7, false), GammaosInputMode.TAP_STOCK);
        check("key display: a device key, regular", regular.keyDisplay(NONE, SECOND, KEY_A), SECOND);
        check("key display: regular with no top", regular.keyDisplay(NONE, NONE, KEY_A), MAIN);
        check("key display: regular, a key naming a display keeps it",
                regular.keyDisplay(SECOND, MAIN, KEY_A), SECOND);
        for (int nav : new int[] {HOME, BACK, APP_SWITCH}) {
            check("key display: regular, navigation " + nav + " goes to the top focused (stock)",
                    regular.keyDisplay(SECOND, MAIN, nav), MAIN);
            check("key display: regular, navigation " + nav + " with no top keeps its display",
                    regular.keyDisplay(SECOND, NONE, nav), SECOND);
            check("key display: dual, navigation " + nav + " naming none is the main screen's",
                    dual.keyDisplay(NONE, SECOND, nav), MAIN);
        }
        check("key display: a device key, dual", dual.keyDisplay(NONE, SECOND, KEY_A), MAIN);
        check("key display: a key naming a display keeps it", dual.keyDisplay(SECOND, MAIN, KEY_A),
                SECOND);
        check("key display: dual, a Back naming the second screen stays (as the dispatcher)",
                dual.keyDisplay(SECOND, MAIN, BACK), SECOND);
        check("key display: dual, Home naming the second screen is the main screen's",
                dual.keyDisplay(SECOND, MAIN, HOME), MAIN);
        check("key display: dual, Recents naming the second screen is the main screen's",
                dual.keyDisplay(SECOND, MAIN, APP_SWITCH), MAIN);
        check("tap-outside: regular, another display", regular.tapTakesFocusFrom(SECOND, MAIN), true);
        check("tap-outside: dual, the same screen", dual.tapTakesFocusFrom(SECOND, SECOND), true);
        check("tap-outside: dual, the main screen's", dual.tapTakesFocusFrom(MAIN, MAIN), true);
        check("tap-outside: dual, never the main screen's from another",
                dual.tapTakesFocusFrom(SECOND, MAIN), false);
        check("second prop: a display", GammaosInputMode.secondScreen(" 3 "), SECOND);
        check("second prop: none", GammaosInputMode.secondScreen("-1"), NONE);
        check("second prop: display 0 is not a second screen", GammaosInputMode.secondScreen("0"),
                NONE);
        check("second prop: unset", GammaosInputMode.secondScreen(""), NONE);
        check("second prop: null", GammaosInputMode.secondScreen(null), NONE);
        check("foreground: regular is any", regular.foregroundDisplay(), NONE);
        check("foreground: dual is the main screen's", dual.foregroundDisplay(), MAIN);
        // Owner, 2026-12-08: a start from the other screen leaves the main screen's game where it is.
        check("task: dual keeps the game on main", dual.keepsTaskOnItsScreen(MAIN, true, SECOND), true);
        check("task: dual moves a task behind the game", dual.keepsTaskOnItsScreen(MAIN, false, SECOND), false);
        check("task: dual, a start on its own screen", dual.keepsTaskOnItsScreen(MAIN, true, MAIN), false);
        check("task: dual, the second screen's task", dual.keepsTaskOnItsScreen(SECOND, true, MAIN), false);
        check("task: regular is stock", regular.keepsTaskOnItsScreen(MAIN, true, SECOND), false);
        // ... and a start that names no screen opens on the second screen for an app, never over the game.
        check("fallback: dual app start", dual.fallbackLaunchDisplay(MAIN, true), SECOND);
        check("fallback: dual system or Nano start", dual.fallbackLaunchDisplay(MAIN, false), MAIN);
        check("fallback: regular app start", regular.fallbackLaunchDisplay(MAIN, true), MAIN);
        check("second screen", dual.isSecondScreen(SECOND), true);
        check("not the second screen", dual.isSecondScreen(MAIN), false);
        check("no second screen in regular", regular.isSecondScreen(SECOND), false);

        // The owner's report: in dual screen mode touches on the second screen took the controller.
        // Now no handler there asks for it: the game keeps it.
        Model m = dualWithBrowser();
        check("dual: the game has the controller", m.controller(), "game");
        m.tap(SECOND, "browser");
        check("dual: after a tap on the browser", m.controller(), "game");
        m.tap(SECOND, "settings");
        check("dual: after a tap on another app there", m.controller(), "game");
        check("dual: that app is focused on its screen", m.focusedApp.get(SECOND), "settings");
        m.launch(SECOND, "video");
        check("dual: after an app starts there", m.controller(), "game");
        m.keyNaming(SECOND);
        check("dual: after a key naming the second screen", m.controller(), "game");
        check("dual: the main screen stays top", m.top, MAIN);
        check("dual: no input sync for a key naming the second screen", m.syncs, 0);
        // Keys naming the second screen (a device stamped it, or an injected one) never move it to the
        // top, and the controller's next key still reaches the main screen's app.
        final Model stamped = dualWithBrowser();
        for (int i = 0; i < 4; i++) stamped.keyNaming(SECOND);
        check("a stamped key: no input sync per key", stamped.syncs, 0);
        check("a stamped key: the main screen stays top", stamped.top, MAIN);
        check("a stamped key: the controller stays with the game", stamped.controller(), "game");
        m.top = SECOND;   // anything else that moved the top focus (a transition, a stale pass)
        check("dual: even with the second screen top focused", m.controller(), "game");
        // The main screen's own app changes the owner.
        m.launch(MAIN, "emulator");
        check("dual: the main screen's new app", m.controller(), "emulator");

        // Regular mode is stock: the controller follows the last touch (the owner's diagnosis).
        Model r = new Model(regular);
        r.focusedApp.put(MAIN, "game");
        r.focusedApp.put(SECOND, "browser");
        r.focusPass();
        check("regular: the game first", r.controller(), "game");
        r.tap(SECOND, "browser");
        check("regular: a tap takes the controller (stock)", r.controller(), "browser");
        r.tap(MAIN, "game");
        check("regular: and back", r.controller(), "game");
        r.keyNaming(SECOND);
        check("regular: a key naming a display moves it to the top (stock)", r.top, SECOND);
        check("regular: with the stock input sync", r.syncs, 1);

        // The monitor going (dual screen ends): the next pass is regular, stock again.
        m = dualWithBrowser();
        m.mode = GammaosInputMode.of(NONE);
        m.focusPass();
        check("dual ended: regular again", m.mode.isDualScreen(), false);
        check("dual ended: the main screen's app", m.controller(), "game");

        System.out.println(checks + " checks, " + failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
