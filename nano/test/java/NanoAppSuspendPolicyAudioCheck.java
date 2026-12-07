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

package com.android.server.gammaos;

import java.util.Arrays;

/**
 * The audio players a suspend paused (NanoAppSuspendPolicy.PausedPlayers): a resume starts each one
 * once, a second suspend while frozen keeps the first one's players, a close drops them
 * (test/README.md has the command). Exits 1 on a failure.
 */
public final class NanoAppSuspendPolicyAudioCheck {
    private static int sFailures;

    private static void expect(String what, int[] got, int... want) {
        if (!Arrays.equals(got, want)) {
            System.out.println("FAIL " + what + ": got " + Arrays.toString(got) + ", want " + Arrays.toString(want));
            sFailures++;
        }
    }

    public static void main(String[] args) {
        NanoAppSuspendPolicy.PausedPlayers p = new NanoAppSuspendPolicy.PausedPlayers();
        expect("nothing paused", p.take("ra"));

        p.paused("ra", 10, new int[] {15, 7});
        expect("a resume starts them", p.takeUpTo("ra", 20), 7, 15);
        expect("only once", p.take("ra"));

        // The overlay and nano-rescue both suspend: the second finds nothing playing.
        p.paused("ra", 10, new int[] {7});
        p.paused("ra", 11, new int[0]);
        p.paused("ra", 12, null);
        expect("a second suspend keeps the first one's players", p.takeUpTo("ra", 20), 7);

        p.paused("ra", 10, new int[] {7});
        p.paused("ra", 11, new int[] {9, 7});
        expect("merged without repeats", p.take("ra"), 7, 9);

        p.paused("ra", 10, new int[] {3});
        p.paused("drastic", 10, new int[] {4});
        p.take("ra");   // a close
        expect("per package", p.take("drastic"), 4);
        expect("closed", p.take("ra"));

        final int[] mine = {5};
        p.paused("ra", 10, mine);
        mine[0] = 6;
        expect("a copy is held", p.take("ra"), 5);

        // An older resume, slow to arrive, never starts what a newer suspend paused.
        p.paused("ra", 30, new int[] {8});
        expect("a resume made before the suspend starts nothing", p.takeUpTo("ra", 20));
        expect("the resume after it does", p.takeUpTo("ra", 40), 8);
        p.paused("ra", 10, new int[] {1});
        p.paused("ra", 30, new int[] {2});
        expect("only the players paused before the resume", p.takeUpTo("ra", 20), 1);
        expect("the rest wait for the next", p.takeUpTo("ra", 40), 2);
        p.paused("ra", 10, new int[] {3});
        p.paused("ra", 30, new int[] {3});
        expect("a player paused again keeps the later time", p.takeUpTo("ra", 20));
        expect("and is started after it", p.takeUpTo("ra", 30), 3);
        expect("requestTime: the caller's", new int[] {(int) NanoAppSuspendPolicy.requestTime(5, 9)}, 5);
        expect("requestTime: now when unsaid", new int[] {(int) NanoAppSuspendPolicy.requestTime(0, 9)}, 9);

        if (sFailures > 0) {
            System.out.println(sFailures + " failure(s)");
            System.exit(1);
        }
        System.out.println("NanoAppSuspendPolicyAudioCheck: all passed");
    }
}
