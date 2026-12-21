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

package com.android.server.audio;

/**
 * External Display > Audio Output (GammaosMonitorAudio.java): whether a monitor's audio device is
 * registered, for each value the setting can hold, and when a change of the setting moves the sound
 * (test/README.md has the command). Exits 1 on a failure.
 */
public final class GammaosMonitorAudioCheck {
    private static int sFailures;

    private static void check(String what, Object expected, Object actual) {
        if (!String.valueOf(expected).equals(String.valueOf(actual))) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    public static void main(String[] args) {
        // The property and its values, as Nano's Audio Output row writes them.
        check("property", "persist.gammaos.display.audio", GammaosMonitorAudio.PROP);
        check("monitor value", "monitor", GammaosMonitorAudio.MONITOR);
        check("speakers value", "speakers", GammaosMonitorAudio.SPEAKERS);
        check("watch period", 1000L, GammaosMonitorAudio.WATCH_MS);

        // Off by default: unset, empty, monitor and anything unknown play on the monitor.
        for (String v : new String[] {null, "", "monitor", " monitor ", "Monitor", "SPEAKERS",
                "speaker", "1", "true", "panel"}) {
            check("register with a monitor, value " + v, true,
                    GammaosMonitorAudio.register(true, v));
            check("speakers(" + v + ")", false, GammaosMonitorAudio.speakers(v));
        }

        // Built-in Speakers: the monitor's audio device is never registered.
        for (String v : new String[] {"speakers", " speakers", "speakers\n"}) {
            check("register with a monitor, value " + v, false,
                    GammaosMonitorAudio.register(true, v));
            check("speakers(" + v + ")", true, GammaosMonitorAudio.speakers(v));
        }

        // No monitor audio: nothing to register, whatever the setting.
        for (String v : new String[] {null, "", "monitor", "speakers"}) {
            check("register without a monitor, value " + v, false,
                    GammaosMonitorAudio.register(false, v));
        }

        // A change moves the sound only when it changes what the setting means.
        check("unset to speakers", true, GammaosMonitorAudio.changed("", "speakers"));
        check("speakers to unset", true, GammaosMonitorAudio.changed("speakers", ""));
        check("monitor to speakers", true, GammaosMonitorAudio.changed("monitor", "speakers"));
        check("speakers to monitor", true, GammaosMonitorAudio.changed("speakers", "monitor"));
        check("unset to monitor", false, GammaosMonitorAudio.changed("", "monitor"));
        check("null to unset", false, GammaosMonitorAudio.changed(null, ""));
        check("monitor to junk", false, GammaosMonitorAudio.changed("monitor", "junk"));
        check("speakers to speakers", false, GammaosMonitorAudio.changed("speakers", "speakers"));

        // dock53: the kernel's evidence does not stand for a monitor the display service removed as gone
        // (its dock pulled while the Cube slept; extcon and the connector stayed "connected"), so its
        // audio device is unregistered and no sound opens DisplayPort audio on a powered-down controller.
        check("ghost prop (LocalDisplayAdapter's GHOST_PROP)", "sys.gammaos.dock.ghost",
                GammaosMonitorAudio.GHOST_PROP);
        check("evidence, no ghost", true, GammaosMonitorAudio.present(true, ""));
        check("evidence, ghost unset", true, GammaosMonitorAudio.present(true, null));
        check("evidence, blank ghost", true, GammaosMonitorAudio.present(true, "  "));
        check("evidence, the monitor removed as gone", false,
                GammaosMonitorAudio.present(true, "4619827259835644672"));
        check("no evidence, no ghost", false, GammaosMonitorAudio.present(false, ""));
        check("removed as gone: never registered whatever the setting", false,
                GammaosMonitorAudio.register(GammaosMonitorAudio.present(true, "1"), "monitor"));

        if (sFailures > 0) {
            System.out.println("GammaosMonitorAudioCheck: " + sFailures + " failed");
            System.exit(1);
        }
        System.out.println("GammaosMonitorAudioCheck: all passed");
    }
}
