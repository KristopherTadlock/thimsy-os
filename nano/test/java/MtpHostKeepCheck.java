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

package com.android.server.usb;

import com.android.server.usb.MtpHostKeep.Decision;
import com.android.server.usb.MtpHostKeep.Step;

/**
 * The MTP host binding (MtpHostKeep.java): UsbDeviceManager keeps com.android.mtp's MtpService
 * bound exactly while MtpReceiver keeps it started, and binds again for a new user
 * (test/README.md has the command). Exits 1 on a failure.
 */
public final class MtpHostKeepCheck {
    private static final int USER_0 = 0;
    private static final int USER_10 = 10;
    /** UserHandle.USER_NULL, what UsbDeviceManager keeps while nothing is bound. */
    private static final int USER_NULL = -10000;

    private static int sFailures;

    private static void check(String what, Object expected, Object actual) {
        if (!String.valueOf(expected).equals(String.valueOf(actual))) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    /**
     * MtpReceiver.handleUsbState (packages/services/Mtp), written out again: 1 when it starts
     * MtpService, -1 when it stops it, 0 when it does neither.
     */
    private static int receiver(boolean connected, boolean configured, boolean mtpOrPtp) {
        if (configured && mtpOrPtp) {
            return 1;
        } else if (!connected || !mtpOrPtp) {
            return -1;
        }
        return 0;
    }

    public static void main(String[] args) {
        // The USB states the Cube goes through.
        check("configured, MTP", Decision.KEEP, MtpHostKeep.decide(true, true, true));
        check("connected, MTP, not configured yet", Decision.NOTHING,
                MtpHostKeep.decide(true, false, true));
        check("unplugged with MTP set", Decision.RELEASE, MtpHostKeep.decide(false, false, true));
        check("configured, charging only with USB debugging on (ADB), or RNDIS", Decision.RELEASE,
                MtpHostKeep.decide(true, true, false));
        check("connected, charging only", Decision.RELEASE, MtpHostKeep.decide(true, false, false));
        check("unplugged", Decision.RELEASE, MtpHostKeep.decide(false, false, false));
        // Charging only with USB debugging off is MTP to Android (getChargingFunctions, the data
        // locked), and MtpReceiver still starts MtpService: kept until the cable comes out.
        check("configured, charging only with USB debugging off (MTP, locked)", Decision.KEEP,
                MtpHostKeep.decide(true, true, true));

        // The binding follows MtpReceiver's start and stop, in all eight states, so MtpService
        // runs exactly while it is bound: never bound with no session, never stopped while bound.
        for (int i = 0; i < 8; i++) {
            boolean connected = (i & 1) != 0;
            boolean configured = (i & 2) != 0;
            boolean mtpOrPtp = (i & 4) != 0;
            int r = receiver(connected, configured, mtpOrPtp);
            Decision want = r > 0 ? Decision.KEEP : r < 0 ? Decision.RELEASE : Decision.NOTHING;
            check("as MtpReceiver: connected=" + connected + " configured=" + configured
                    + " mtpOrPtp=" + mtpOrPtp, want,
                    MtpHostKeep.decide(connected, configured, mtpOrPtp));
        }

        // What to do with the binding.
        final int N = USER_NULL;
        check("unbound, keep", Step.BIND, MtpHostKeep.step(false, N, Decision.KEEP, USER_0, N));
        check("bound, keep, same user", Step.NONE,
                MtpHostKeep.step(true, USER_0, Decision.KEEP, USER_0, N));
        check("bound, keep, user switched", Step.REBIND,
                MtpHostKeep.step(true, USER_0, Decision.KEEP, USER_10, N));
        check("bound, release", Step.UNBIND,
                MtpHostKeep.step(true, USER_0, Decision.RELEASE, USER_0, N));
        check("bound, release, user switched", Step.UNBIND,
                MtpHostKeep.step(true, USER_0, Decision.RELEASE, USER_10, N));
        check("unbound, release", Step.NONE,
                MtpHostKeep.step(false, N, Decision.RELEASE, USER_0, N));
        check("bound, nothing", Step.NONE,
                MtpHostKeep.step(true, USER_0, Decision.NOTHING, USER_0, N));
        check("bound, nothing, user switched", Step.NONE,
                MtpHostKeep.step(true, USER_0, Decision.NOTHING, USER_10, N));
        check("unbound, nothing", Step.NONE,
                MtpHostKeep.step(false, N, Decision.NOTHING, USER_0, N));

        // A bind that failed (no com.android.mtp on the image) is not tried again in the session,
        // for that user; another user still gets a try.
        check("unbound, keep, failed before", Step.NONE,
                MtpHostKeep.step(false, N, Decision.KEEP, USER_0, USER_0));
        check("unbound, keep, failed for another user", Step.BIND,
                MtpHostKeep.step(false, N, Decision.KEEP, USER_10, USER_0));
        check("bound for another user, keep, failed for this one", Step.UNBIND,
                MtpHostKeep.step(true, USER_0, Decision.KEEP, USER_10, USER_10));
        check("bound, keep, same user, failed before", Step.NONE,
                MtpHostKeep.step(true, USER_0, Decision.KEEP, USER_0, USER_0));
        check("bound, release, failed before", Step.UNBIND,
                MtpHostKeep.step(true, USER_0, Decision.RELEASE, USER_0, USER_0));

        // A session as UsbDeviceManager sees it: plug in, MTP comes up, the host suspends and
        // resumes, Nano's stall reset ('usb none', then mtp), unplug. One bind per session, and
        // no binding once it is over.
        boolean[][] states = {
            // connected, configured, mtpOrPtp
            {true, false, false},  // cable in, charging functions (ADB: USB debugging on)
            {true, false, true},   // MTP set, not configured yet
            {true, true, true},    // configured: bind
            {true, true, true},    // the same state again (a repeated update)
            {true, false, true},   // the computer suspends: keep
            {true, true, true},    // resumes
            {false, false, false}, // stall reset: the gadget goes down ('usb none'): unbind
            {true, true, true},    // mtp again: bind
            {false, false, true},  // unplugged
        };
        String[] want = {"NONE", "NONE", "BIND", "NONE", "NONE", "NONE", "UNBIND", "BIND", "UNBIND"};
        boolean bound = false;
        int boundUser = USER_NULL;
        int binds = 0;
        for (int i = 0; i < states.length; i++) {
            Step s = MtpHostKeep.step(bound, boundUser,
                    MtpHostKeep.decide(states[i][0], states[i][1], states[i][2]), USER_0,
                    USER_NULL);
            check("session step " + i, want[i], s);
            if (s == Step.BIND || s == Step.REBIND) {
                bound = true;
                boundUser = USER_0;
                binds++;
            } else if (s == Step.UNBIND) {
                bound = false;
                boundUser = USER_NULL;
            }
        }
        check("binds in the session", 2, binds);
        check("bound after the unplug", false, bound);

        if (sFailures > 0) {
            System.out.println("MtpHostKeepCheck: " + sFailures + " failed");
            System.exit(1);
        }
        System.out.println("MtpHostKeepCheck: all passed");
    }
}
