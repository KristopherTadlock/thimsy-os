/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package com.android.server.power;

import java.util.HashMap;
import java.util.Map;

/**
 * Nano mode's screen pin (GammaosNanoScreenPin.java): Nano's menus follow the screen timeout (the
 * Cube's props of test 43 no longer pin it), while a game, a DS game, a video, the setup wizard,
 * Nano busy and a home that runs its own timer still keep the panel lit (test/README.md has the
 * command). Exits 1 on a failure.
 */
public final class GammaosNanoScreenPinCheck {
    private static int sFailures;

    private static void check(String what, Object expected, Object actual) {
        if (!String.valueOf(expected).equals(String.valueOf(actual))) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    /** Props as key=value pairs, in Nano mode unless the pairs say otherwise. */
    private static GammaosNanoScreenPin.Props props(String... pairs) {
        final Map<String, String> m = new HashMap<>();
        m.put(GammaosNanoScreenPin.MINIMAL_BOOT, "1");
        for (String p : pairs) {
            final int eq = p.indexOf('=');
            m.put(p.substring(0, eq), p.substring(eq + 1));
        }
        return key -> m.getOrDefault(key, "");
    }

    public static void main(String[] args) {
        // Test 43 on the Cube: the resident overlay is the home after the first game, no game
        // runs. dumpsys power showed a screen off timeout of Long.MAX_VALUE; now nothing pins.
        check("test 43 overlay home", false, GammaosNanoScreenPin.pinned(props(
                "sys.gammaos.nano.show_overlay=1", "sys.gammaos.nano.app_launched=0",
                "sys.gammaos.nano.drop_input=1")));
        check("test 43 describe", "false", GammaosNanoScreenPin.describe(props(
                "sys.gammaos.nano.show_overlay=1", "sys.gammaos.nano.app_launched=0")));
        // menu_active is no pin any more: the home that times itself says so in own_timeout.
        check("menu_active alone", false, GammaosNanoScreenPin.pinned(props(
                "sys.gammaos.nano.menu_active=1")));
        check("nothing set", false, GammaosNanoScreenPin.pinned(props()));
        // review44 round 1: the RG Cube's cold-boot home (SurfaceFlinger, drop_input 0) runs the
        // timer itself, since the framework sees none of its d-pad, stick or touch motion.
        check("cold-boot home", true, GammaosNanoScreenPin.pinned(props(
                "sys.gammaos.nano.menu_active=1", "sys.gammaos.nano.drop_input=0",
                "sys.gammaos.nano.own_timeout=1")));
        check("cold-boot home describe", "true (sys.gammaos.nano.own_timeout)",
                GammaosNanoScreenPin.describe(props("sys.gammaos.nano.own_timeout=1")));
        // grab_input set, with the resident overlay as the home: the overlay grabs nothing and runs
        // no timer of its own, so nothing pins (the persist prop pinned it for good before).
        check("grab_input with the overlay home", false, GammaosNanoScreenPin.pinned(props(
                "persist.gammaos.nano.grab_input=1", "sys.gammaos.nano.show_overlay=1",
                "sys.gammaos.nano.own_timeout=0")));
        check("grab_input alone", false, GammaosNanoScreenPin.pinned(props(
                "persist.gammaos.nano.grab_input=true")));

        // What still pins, each alone.
        final String[][] pins = {
            {"sys.gammaos.nano.own_timeout", "1"},
            {"sys.gammaos.nano.drm_active", "1"},
            {"sys.gammaos.nano.app_launched", "1"},
            {"sys.gammaos.nano.media_playing", "1"},
            {"sys.gammaos.drastic_nano.session", "1"},
            {"sys.gammaos.nano.setup_active", "1"},
            {"sys.gammaos.nano.screen_hold", "1"},
            {"sys.gammaos.nano.overlay.screen_hold", "1"},
        };
        for (String[] p : pins) {
            final GammaosNanoScreenPin.Props on = props(p[0] + "=" + p[1]);
            check(p[0] + "=" + p[1] + " pins", true, GammaosNanoScreenPin.pinned(on));
            check(p[0] + " describe", "true (" + p[0] + ")", GammaosNanoScreenPin.describe(on));
            check(p[0] + "=0", false, GammaosNanoScreenPin.pinned(props(p[0] + "=0")));
            // Outside Nano mode nothing ever pins.
            check(p[0] + " outside Nano mode", false, GammaosNanoScreenPin.pinned(props(
                    p[0] + "=" + p[1], GammaosNanoScreenPin.MINIMAL_BOOT + "=0")));
        }
        // Only "1" for the props GammaOS read as "1" (a "true" there never pinned).
        check("app_launched=true", false, GammaosNanoScreenPin.pinned(props(
                "sys.gammaos.nano.app_launched=true")));
        // The overlay raised over a running game: the game pins.
        check("overlay over a game", true, GammaosNanoScreenPin.pinned(props(
                "sys.gammaos.nano.show_overlay=1", "sys.gammaos.nano.app_launched=1")));
        // minimal_boot read with getBoolean.
        check("minimal_boot=true", true, GammaosNanoScreenPin.pinned(props(
                GammaosNanoScreenPin.MINIMAL_BOOT + "=true", "sys.gammaos.nano.app_launched=1")));

        // The end of a pin is seen once, at the first summary after it.
        final GammaosNanoScreenPin edge = new GammaosNanoScreenPin();
        check("not pinned at boot", false, edge.fell(false));
        check("pin starts", false, edge.fell(true));
        check("still pinned", false, edge.fell(true));
        check("pin ends", true, edge.fell(false));
        check("ended already", false, edge.fell(false));
        check("pins again", false, edge.fell(true));
        check("ends again", true, edge.fell(false));

        // A pin that ends is seen within RECHECK_MS, not never.
        check("recheck", 10_000L, GammaosNanoScreenPin.RECHECK_MS);

        if (sFailures > 0) {
            System.out.println(sFailures + " failed");
            System.exit(1);
        }
        System.out.println("GammaosNanoScreenPinCheck: all passed");
    }
}
