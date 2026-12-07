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

import java.util.Arrays;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicIntegerArray;

/**
 * A docked boot's audio device (GammaosEarlyUnmutes.java): an accessory-plug unmute asked for
 * before AudioService is ready waits, once per device, and is sent when it is; after that each is
 * sent at once, and none is lost or sent twice when the two race (test/README.md has the command).
 * Exits 1 on a failure.
 */
public final class GammaosEarlyUnmutesCheck {
    private static final int HDMI = 0x400;
    private static final int HEADPHONE = 0x8;
    private static final int USB_HEADSET = 0x4000000;

    private static int sFailures;

    private static void check(String what, Object expected, Object actual) {
        if (!String.valueOf(expected).equals(String.valueOf(actual))) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    public static void main(String[] args) throws Exception {
        // The docked boot: the monitor's audio connects (twice: the broker's constructor and a
        // display event) before AudioService is ready, then a headset.
        final GammaosEarlyUnmutes boot = new GammaosEarlyUnmutes();
        check("monitor audio before ready waits", false, boot.sendNow(HDMI));
        check("again, before ready", false, boot.sendNow(HDMI));
        check("headphones before ready", false, boot.sendNow(HEADPHONE));
        check("ready: each once, in order", Arrays.toString(new int[] {HDMI, HEADPHONE}),
                Arrays.toString(boot.ready()));
        check("after ready: sent at once", true, boot.sendNow(USB_HEADSET));
        check("after ready: the monitor again", true, boot.sendNow(HDMI));
        check("ready twice: nothing more", "[]", Arrays.toString(boot.ready()));
        check("still sent at once", true, boot.sendNow(HEADPHONE));

        // A boot with nothing connected early.
        final GammaosEarlyUnmutes quiet = new GammaosEarlyUnmutes();
        check("nothing waited", "[]", Arrays.toString(quiet.ready()));
        check("then at once", true, quiet.sendNow(HDMI));

        // The broker's thread asks while the audio thread gets ready: every unmute is sent
        // exactly once, either at once or from ready().
        for (int round = 0; round < 200; round++) {
            final GammaosEarlyUnmutes race = new GammaosEarlyUnmutes();
            final int devices = 64;
            final AtomicIntegerArray sent = new AtomicIntegerArray(devices);
            final CountDownLatch go = new CountDownLatch(1);
            final Thread broker = new Thread(() -> {
                try {
                    go.await();
                } catch (InterruptedException e) {
                    return;
                }
                for (int d = 0; d < devices; d++) {
                    if (race.sendNow(d)) sent.incrementAndGet(d);
                }
            });
            broker.start();
            go.countDown();
            for (int d : race.ready()) sent.incrementAndGet(d);
            broker.join();
            for (int d : race.ready()) sent.incrementAndGet(d);
            for (int d = 0; d < devices; d++) {
                if (sent.get(d) != 1) {
                    check("race round " + round + ", device " + d + " sent", 1, sent.get(d));
                }
            }
        }

        if (sFailures > 0) {
            System.out.println("GammaosEarlyUnmutesCheck: " + sFailures + " failed");
            System.exit(1);
        }
        System.out.println("GammaosEarlyUnmutesCheck: all passed");
    }
}
