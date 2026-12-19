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

package com.android.server.display;

/**
 * The monitor-gone decisions (GammaosDockGhost.java, dockghost52): when a monitor whose dock went with
 * no hotplug-out from the composer is removed, when a brief PD renegotiation is not, and when a
 * monitor removed here comes back. Exits 1 on a failure.
 */
public final class GammaosDockGhostCheck {
    private static int sFailures;

    private static void check(String what, Object expected, Object actual) {
        if (!String.valueOf(expected).equals(String.valueOf(actual))) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    private static GammaosDockGhost.Reading r(String v) {
        return GammaosDockGhost.parse(v);
    }

    /**
     * A watch that has seen the alternate mode with its monitor present and the USB-C port attached
     * (the docked state).
     */
    private static GammaosDockGhost.Watch docked() {
        final GammaosDockGhost.Watch w = new GammaosDockGhost.Watch();
        w.step(r("2@1000"), 2000, 2000, true, false);
        w.port(true, true);
        return w;
    }

    /**
     * dock53 (the owner's Cube, 2026-12-16): the USB-C detach and the wake gate. Times from the log:
     * the dock pulled at boot 22182228 ms (Nano's flag 0 then), the power-button wake 4.46 s later,
     * the panel dark because the gone monitor was turned on instead.
     */
    private static void dock53(long G, long B) {
        final long D = GammaosDockGhost.DETACH_MS;
        final long unplug = 22182228;
        final long screenOff = unplug - 19000;     // the power-button sleep at 14:22:34
        check("detach wait", 1000L, D);

        // (1) The log's exact sequence: flag 0 at the unplug, the wake 4.46 s later with the port detached:
        // removed before the monitor is turned on (the flag path alone would wait for GONE_MS and CONFIRM_MS).
        GammaosDockGhost.Watch w = docked();
        check("(1) flag path: nothing yet at the wake", "NONE",
                w.step(r("0@" + unplug), unplug + 4460, 900000, true, false));
        check("(1) wake, port detached: removed", "REMOVE",
                w.wake(r("0@" + unplug), unplug + 4460, screenOff, false, true));
        // The same wake with the port state unknown: the flag went 0 after the screen went off, but only
        // 4.46 s ago (a hard reset may still come back): not yet; once GONE_MS has passed: removed.
        w = docked();
        check("(1) wake, port unknown, flag 0 for 4.46 s: nothing", "NONE",
                w.wake(r("0@" + unplug), unplug + 4460, screenOff, null, true));
        check("(1) wake, port unknown, flag 0 for GONE_MS: removed", "REMOVE",
                w.wake(r("0@" + unplug), unplug + G, screenOff, null, true));
        check("(1) wake, port unknown, flag 0 since before the screen went off: nothing", "NONE",
                w.wake(r("0@" + (screenOff - 1)), unplug + G, screenOff, null, true));
        check("(1) wake, never off (no off time yet): nothing", "NONE",
                w.wake(r("0@" + unplug), unplug + G, Long.MAX_VALUE, null, true));

        // (2) The detach event with the monitor present: removed DETACH_MS later, with no confirm wait and no
        // restart from sleeps (the flag path's CONFIRM_MS restarts after each one).
        check("(2) detach check wanted on connected -> detached", true,
                GammaosDockGhost.detachCheckWanted(true, false));
        check("(2) detach check wanted on unknown -> detached", true,
                GammaosDockGhost.detachCheckWanted(null, false));
        check("(2) no check on detached -> detached", false, GammaosDockGhost.detachCheckWanted(false, false));
        check("(2) no check on attach", false, GammaosDockGhost.detachCheckWanted(false, true));
        check("(2) no check on unknown", false, GammaosDockGhost.detachCheckWanted(true, null));
        w = docked();
        // Sleeps in between (the boot clock ran ahead of the uptime): the flag path keeps restarting ...
        check("(2) flag path due", "NONE", w.step(r("0@" + unplug), unplug + G, 100000, true, false));
        check("(2) flag path restarted by a sleep", "NONE",
                w.step(r("0@" + unplug), unplug + G + 60000, 100000 + 3000, true, false));
        // ... the detach check does not.
        check("(2) detach check, port still detached: removed", "REMOVE", w.detach(false, true));
        w.removedHere();
        check("(2) removed", true, w.removed);
        check("(2) no second removal (device gone)", "NONE", w.detach(false, false));

        // (3) Detached, then attached again within DETACH_MS (a cable wiggle): nothing.
        w = docked();
        check("(3) re-attached by the check: nothing", "NONE", w.detach(true, true));
        check("(3) port unknown at the check: nothing", "NONE", w.detach(null, true));
        check("(3) still watched", false, w.removed);

        // (4) A wake with the port attached and the flag 0 for less than GONE_MS (a PD hard reset's blink):
        // nothing, and the port attached wins over any flag age.
        w = docked();
        check("(4) wake, port attached, flag 0 for 2 s: nothing", "NONE",
                w.wake(r("0@" + unplug), unplug + 2000, screenOff, true, true));
        // The port attached but the flag 0 since after the screen went off for GONE_MS: the cached port
        // state may predate a detach broadcast not yet heard at a wake from deep sleep (review dock53).
        check("(4) wake, port attached (stale?), flag 0 for GONE_MS after off: removed", "REMOVE",
                w.wake(r("0@" + unplug), unplug + G, screenOff, true, true));
        check("(4) wake, port attached, flag 0 for an hour: removed", "REMOVE",
                w.wake(r("0@" + unplug), unplug + 3600000, screenOff, true, true));
        check("(4) wake, port attached, flag 0 since before off: nothing", "NONE",
                w.wake(r("0@" + (screenOff - 1)), unplug + 3600000, screenOff, true, true));
        check("(4) wake, port attached, alt mode up: nothing", "NONE",
                w.wake(r("2@" + unplug), unplug + 2000, screenOff, true, true));

        // (5) A monitor that never had the alternate mode (another kind of adapter) is never removed by
        // detach or wake.
        w = new GammaosDockGhost.Watch();
        w.step(null, 2000, 2000, true, false);
        check("(5) never seen", false, w.altSeen);
        check("(5) detach: nothing", "NONE", w.detach(false, true));
        check("(5) wake, port detached: nothing", "NONE",
                w.wake(r("0@" + unplug), unplug + G, screenOff, false, true));
        check("(5) wake, device already gone: nothing", "NONE",
                docked().wake(r("0@" + unplug), unplug + G, screenOff, false, false));

        // (6) A wrongful removal (the dock was back) is still undone by READD: flag 2 for READD_AFTER_MS with
        // SurfaceFlinger still listing the display.
        w = docked();
        check("(6) removed at the detach", "REMOVE", w.detach(false, true));
        w.removedHere();
        final long back = unplug + 30000;
        check("(6) back, not long enough", "NONE", w.step(r("2@" + back), back + B - 1, 500000, false, true));
        check("(6) back for READD_AFTER_MS: re-added", "READD", w.step(r("2@" + back), back + B, 500000, false, true));
        check("(6) a dock alone (flag 1) never re-adds", "NONE",
                w.step(r("1@" + back), back + B, 500000, false, true));

        // (7) review dock53: a cable or dock whose USB HAL never reports the port attached while DisplayPort
        // works. The port never read attached with this monitor: its "detached" is ignored by detach and
        // by wake (the first port read arms a check, detachCheckWanted(null, false), which does nothing).
        w = new GammaosDockGhost.Watch();
        w.step(r("2@1000"), 2000, 2000, true, false);
        w.port(false, true);
        w.port(null, true);
        check("(7) port never seen attached", false, w.portSeen);
        check("(7) detach: nothing", "NONE", w.detach(false, true));
        check("(7) wake, port detached, flag 2: nothing", "NONE",
                w.wake(r("2@1000"), unplug, screenOff, false, true));
        // The flag path still applies to it: flag 0 after off for GONE_MS.
        check("(7) wake, port detached, flag 0 for GONE_MS after off: removed", "REMOVE",
                w.wake(r("0@" + unplug), unplug + G, screenOff, false, true));
        // Seen attached only while the device existed.
        w = new GammaosDockGhost.Watch();
        w.step(r("2@1000"), 2000, 2000, true, false);
        w.port(true, false);
        check("(7) attached with no device: not seen", false, w.portSeen);
        w.port(true, true);
        check("(7) attached with the device: seen", true, w.portSeen);

        // (8) review dock53: the port reads detached but Nano's flag shows the alternate mode since the
        // screen went off (fresh evidence DisplayPort is up): kept. A flag 2 from before the screen went
        // off is stale (Nano had not looked since the wake): removed.
        w = docked();
        check("(8) wake, port detached, flag 2 since after off: nothing", "NONE",
                w.wake(r("2@" + (screenOff + 5)), unplug + 4460, screenOff, false, true));
        check("(8) wake, port detached, flag 1 since after off: nothing", "NONE",
                w.wake(r("1@" + (screenOff + 5)), unplug + 4460, screenOff, false, true));
        check("(8) wake, port detached, flag 2 from before off: removed", "REMOVE",
                w.wake(r("2@1000"), unplug + 4460, screenOff, false, true));
        check("(8) wake, port detached, flag unknown: removed", "REMOVE",
                w.wake(null, unplug + 4460, screenOff, false, true));
        // A removal clears what was seen: a re-plugged monitor has to show both again.
        w.removedHere();
        check("(8) removal clears portSeen", false, w.portSeen);

        // The port state from UsbManager's ports.
        check("ports: none known", null, GammaosDockGhost.portState(0, 0));
        check("ports: one detached", false, GammaosDockGhost.portState(1, 0));
        check("ports: one attached", true, GammaosDockGhost.portState(1, 1));
        check("ports: two, one attached", true, GammaosDockGhost.portState(2, 1));
    }

    public static void main(String[] args) {
        final long G = GammaosDockGhost.GONE_MS;
        final long B = GammaosDockGhost.READD_AFTER_MS;
        final long C = GammaosDockGhost.CONFIRM_MS;

        // The published value.
        check("prop name (Nano's kDpAltProp)", "sys.gammaos.dock.dpalt", GammaosDockGhost.ALT_PROP);
        check("parse 1", "true@5000", r("1@5000").alt + "@" + r("1@5000").sinceMs);
        check("parse 0", "false@123456789012", r("0@123456789012").alt + "@" + r("0@123456789012").sinceMs);
        check("parse 1: no monitor", false, r("1@5000").monitor);
        check("parse 2: alt mode and a monitor", "true/true@5000", r("2@5000").alt + "/" + r("2@5000").monitor + "@" + r("2@5000").sinceMs);
        check("ghost prop name (Nano's kDockGhostProp)", "sys.gammaos.dock.ghost", GammaosDockGhost.GHOST_PROP);
        for (String bad : new String[] {"", "1", "1@", "@5", "3@5", "1@x", "1@-5", "10@5", " 1@5", "1@5 ", null}) {
            check("garbled value is unknown: " + bad, null, r(bad));
        }

        // The log's case: plugged with the alternate mode, unplugged while asleep, nothing from the composer.
        GammaosDockGhost.Watch w = new GammaosDockGhost.Watch();
        check("alt mode up: nothing", "NONE", w.step(r("1@1000"), 2000, 2000, true, false));
        check("seen", true, w.altSeen);
        check("just gone: nothing", "NONE", w.step(r("0@30000"), 30000, 30000, true, false));
        check("gone G-1: nothing", "NONE", w.step(r("0@30000"), 30000 + G - 1, 30000 + G - 1, true, false));
        check("gone G: due, not yet done", "NONE", w.step(r("0@30000"), 30000 + G, 30000 + G, true, false));
        check("due for less than CONFIRM_MS: nothing", "NONE",
                w.step(r("0@30000"), 30000 + G + C - 1, 30000 + G + C - 1, true, false));
        check("due for CONFIRM_MS: removed", "REMOVE", w.step(r("0@30000"), 30000 + G + C, 30000 + G + C, true, false));
        w.removedHere();
        check("removed flag", true, w.removed);
        check("altSeen reset", false, w.altSeen);
        // Removed, device gone: nothing until it is back.
        check("removed, still gone", "NONE", w.step(r("0@30000"), 90000, 90000, false, true));
        check("removed, no double removal", "NONE", w.step(r("0@30000"), 90000, 90000, false, true));

        // Slept through the unplug: Nano stamps the change on the boot clock, so the wake removes it at once.
        w = new GammaosDockGhost.Watch();
        w.step(r("1@1000"), 2000, 2000, true, false);
        // Uptime stood still while asleep (30000 -> 30000): the removal waits CONFIRM_MS of uptime after the wake.
        check("asleep for minutes, first look after the wake: due", "NONE",
                w.step(r("0@30000"), 30000 + 600000, 30000, true, false));
        check("Nano still reads it gone: removed", "REMOVE",
                w.step(r("0@30000"), 30000 + 600000 + C, 30000 + C, true, false));

        // Review 52: the dock plugged back in while the SoC slept. The first look after the wake reads
        // Nano's flag from before the sleep; Nano's own first look then publishes the dock: nothing removed.
        w = new GammaosDockGhost.Watch();
        w.step(r("2@1000"), 2000, 2000, true, false);
        check("stale 0 at the wake: due only", "NONE", w.step(r("0@30000"), 630000, 31000, true, false));
        check("Nano looked: the dock is back", "NONE", w.step(r("2@630500"), 631000, 32000, true, false));
        check("still nothing later", "NONE", w.step(r("2@630500"), 631000 + G + C, 32000 + G + C, true, false));

        // Review 52: a sleep inside the CONFIRM_MS wait starts it again (uptime alone cannot tell).
        w = new GammaosDockGhost.Watch();
        w.step(r("2@1000"), 2000, 2000, true, false);
        check("due before the sleep", "NONE", w.step(r("0@10000"), 10000 + G, 10000 + G, true, false));
        // 2.5 s of uptime later, then 60 s asleep, then 0.5 s of uptime: 3 s of uptime but a sleep between.
        check("sleep inside the wait: due again", "NONE",
                w.step(r("0@10000"), 10000 + G + 63000, 10000 + G + 3000, true, false));
        check("CONFIRM_MS after the wake: removed", "REMOVE",
                w.step(r("0@10000"), 10000 + G + 63000 + C, 10000 + G + 3000 + C, true, false));

        // A brief PD renegotiation: the flag drops and returns inside GONE_MS. Nothing is removed.
        w = new GammaosDockGhost.Watch();
        w.step(r("1@1000"), 2000, 2000, true, false);
        check("drop", "NONE", w.step(r("0@10000"), 10500, 10500, true, false));
        check("back before G", "NONE", w.step(r("1@14000"), 14500, 14500, true, false));
        check("and stays", "NONE", w.step(r("1@14000"), 100000, 100000, true, false));
        check("seen again", true, w.altSeen);

        // A monitor that never showed the alternate mode (another adapter) is never judged by it.
        w = new GammaosDockGhost.Watch();
        check("never seen, flag 0", "NONE", w.step(r("0@1000"), 1000 + 10 * G, 1000 + 10 * G, true, false));

        // Nothing published (Nano not running yet): nothing is done.
        w = new GammaosDockGhost.Watch();
        w.step(r("1@1000"), 2000, 2000, true, false);
        check("unknown reading", "NONE", w.step(null, 99999999, 99999999, true, false));

        // Back after a removal: the composer reports a plug-in (the device is there again): no re-add.
        w = new GammaosDockGhost.Watch();
        w.step(r("1@1000"), 2000, 2000, true, false);
        w.removedHere();
        check("composer plug-in", "NONE", w.step(r("1@70000"), 70500, 70500, true, false));
        check("removed cleared by the plug-in", false, w.removed);
        check("seen after the plug-in", true, w.step(r("1@70000"), 71000, 71000, true, false).equals(GammaosDockGhost.Action.NONE)
                && w.altSeen);

        // Back after a removal with no plug-in from the composer: added from SurfaceFlinger's list after B.
        w = new GammaosDockGhost.Watch();
        w.step(r("1@1000"), 2000, 2000, true, false);
        w.removedHere();
        check("monitor back, not yet B", "NONE", w.step(r("2@70000"), 70000 + B - 1, 70000 + B - 1, false, true));
        check("monitor back for B but not listed", "NONE", w.step(r("2@70000"), 70000 + B, 70000 + B, false, false));
        // Review 52: the dock alone (flag 1, no connector reading connected) never brings the gone monitor back.
        check("dock back without a monitor: no re-add", "NONE", w.step(r("1@70000"), 70000 + 10 * B, 70000 + 10 * B, false, true));
        check("monitor back for B, listed", "READD", w.step(r("2@70000"), 70000 + B, 70000 + B, false, true));
        // Still gone (flag 0) while removed: never re-added.
        check("flag 0: no re-add", "NONE", w.step(r("0@70000"), 70000 + 10 * B, 70000 + 10 * B, false, true));
        // Never removed here: a device that is missing is not re-added.
        w = new GammaosDockGhost.Watch();
        check("not removed here: no re-add", "NONE", w.step(r("1@1000"), 1000 + 10 * B, 1000 + 10 * B, false, true));

        // A real hotplug-out after a removal here, then a plug: the adapter drops the watch (a new one is
        // made for the new device), so nothing carries over.
        w = new GammaosDockGhost.Watch();
        check("a new watch has seen nothing", false, w.altSeen);
        check("a new watch is not removed", false, w.removed);

        // After a re-add the flag removes it again if the dock goes again.
        w = new GammaosDockGhost.Watch();
        w.step(r("1@1000"), 2000, 2000, true, false);
        w.removedHere();
        check("readd", "READD", w.step(r("2@70000"), 70000 + B, 70000 + B, false, true));
        check("device back, alt up", "NONE", w.step(r("1@70000"), 70000 + B + 1000, 70000 + B + 1000, true, false));
        check("gone again: due", "NONE", w.step(r("0@100000"), 100000 + G, 100000 + G, true, false));
        check("gone again: removed", "REMOVE", w.step(r("0@100000"), 100000 + G + C, 100000 + G + C, true, false));

        // Poll interval: fast with a device or a possible re-add, slow while a removed one waits.
        w = new GammaosDockGhost.Watch();
        check("never watched: no poll", 0L, w.pollMs(r("1@1000"), false));
        check("device: fast", GammaosDockGhost.FAST_POLL_MS, w.pollMs(r("0@1000"), true));
        w.removedHere();
        check("removed, flag 0: slow", GammaosDockGhost.SLOW_POLL_MS, w.pollMs(r("0@1000"), false));
        check("removed, unknown: slow", GammaosDockGhost.SLOW_POLL_MS, w.pollMs(null, false));
        check("removed, flag 1: fast", GammaosDockGhost.FAST_POLL_MS, w.pollMs(r("1@1000"), false));
        check("pending slow replaced by fast", true,
                GammaosDockGhost.supersedes(GammaosDockGhost.SLOW_POLL_MS - 500,
                        w.pollMs(r("1@1000"), false)));
        check("pending fast kept for slow", false,
                GammaosDockGhost.supersedes(500, GammaosDockGhost.SLOW_POLL_MS));

        // Poll interval: fast with a device or a possible re-add, slow while a removed one waits.
        w = new GammaosDockGhost.Watch();
        check("never watched: no poll", 0L, w.pollMs(r("1@1000"), false));
        check("device: fast", GammaosDockGhost.FAST_POLL_MS, w.pollMs(r("0@1000"), true));
        w.removedHere();
        check("removed, flag 0: slow", GammaosDockGhost.SLOW_POLL_MS, w.pollMs(r("0@1000"), false));
        check("removed, unknown: slow", GammaosDockGhost.SLOW_POLL_MS, w.pollMs(null, false));
        check("removed, flag 1: fast", GammaosDockGhost.FAST_POLL_MS, w.pollMs(r("1@1000"), false));

        dock53(G, B);

        if (sFailures > 0) {
            System.out.println(sFailures + " failed");
            System.exit(1);
        }
        System.out.println("all passed");
    }
}
