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

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.Random;

/**
 * Writes nano/test/fixtures/monitor_policy/cases.tsv: firmware's monitor-mode rules
 * (GammaosScreenArrangement and GammaosEdid, as nano-144 has them) on fixed and seeded random
 * inputs, so NanoMonitorPolicy_test can hold the C++ port (NanoMonitorPolicy) to them. Run by
 * gen_cases.py, which compiles it beside the two Java files taken from the patch. One case a line,
 * fields separated by tabs: the kind, its inputs, then "=>" and what the Java gives.
 */
public final class MonitorPolicyCases {
    private static final StringBuilder OUT = new StringBuilder();

    private static final int[][] SIZES = {
        {640, 480}, {720, 480}, {720, 576}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 1024},
        {1366, 768}, {1440, 900}, {1600, 900}, {1680, 1050}, {1920, 1080}, {1920, 1200},
        {2560, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}, {4096, 2160}, {600, 400},
    };
    private static final float[] RATES = {
        23.976f, 24f, 25f, 29.97f, 30f, 48f, 49.5f, 50f, 56f, 59.94f, 59.95f, 60f, 60.06f, 65f,
        72f, 75f, 100f, 119.88f, 120f, 144f,
    };

    private static void line(String... fields) {
        OUT.append(String.join("\t", fields)).append('\n');
    }

    private static String b(boolean v) {
        return v ? "1" : "0";
    }

    private static String f(float v) {
        return Float.toString(v);
    }

    private static String mode(int w, int h, float r) {
        return w + "x" + h + "@" + f(r);
    }

    private static String modes(int[] w, int[] h, float[] r) {
        final List<String> s = new ArrayList<>();
        for (int i = 0; i < w.length; i++) s.add(mode(w[i], h[i], r[i]));
        return String.join(" ", s);
    }

    private static String mm(GammaosScreenArrangement.MonitorMode m) {
        return m == null ? "-" : mode(m.width, m.height, m.hz);
    }

    /** Random modes: 0 to 9 of the sizes and rates above. */
    private static int[][] randomModes(Random rnd, float[][] rates) {
        final int n = rnd.nextInt(10);
        final int[] w = new int[n];
        final int[] h = new int[n];
        final float[] r = new float[n];
        for (int i = 0; i < n; i++) {
            final int[] s = SIZES[rnd.nextInt(SIZES.length)];
            w[i] = s[0];
            h[i] = s[1];
            r[i] = RATES[rnd.nextInt(RATES.length)];
        }
        rates[0] = r;
        return new int[][] {w, h};
    }

    private static GammaosScreenArrangement.MonitorMode randomPick(Random rnd, int[] w, int[] h,
            float[] r) {
        final int k = rnd.nextInt(4);
        if (k == 0 || w.length == 0) return null;
        if (k == 1) {
            final int[] s = SIZES[rnd.nextInt(SIZES.length)];
            return new GammaosScreenArrangement.MonitorMode(s[0], s[1],
                    RATES[rnd.nextInt(RATES.length)]);
        }
        final int i = rnd.nextInt(w.length);
        // Sometimes a rate a little off the listed one, as a stored 59.94 against a listed 60.
        final float off = k == 3 ? (rnd.nextBoolean() ? 0.06f : -0.3f) : 0f;
        return new GammaosScreenArrangement.MonitorMode(w[i], h[i], r[i] + off);
    }

    private static byte[] dtd(int clock, int ha, int hb, int va, int vb, boolean interlaced) {
        final byte[] d = new byte[18];
        d[0] = (byte) clock;
        d[1] = (byte) (clock >> 8);
        d[2] = (byte) ha;
        d[3] = (byte) hb;
        d[4] = (byte) ((ha >> 8) << 4 | (hb >> 8));
        d[5] = (byte) va;
        d[6] = (byte) vb;
        d[7] = (byte) ((va >> 8) << 4 | (vb >> 8));
        d[17] = (byte) (interlaced ? 0x98 : 0x18);
        return d;
    }

    private static byte[] edid(int maker, int product, byte[]... descriptors) {
        final byte[] e = new byte[128];
        for (int i = 1; i < 7; i++) e[i] = (byte) 0xff;
        e[8] = (byte) (maker >> 8);
        e[9] = (byte) maker;
        e[10] = (byte) product;
        e[11] = (byte) (product >> 8);
        e[18] = 1;
        e[19] = 4;
        for (int i = 0; i < descriptors.length; i++) {
            System.arraycopy(descriptors[i], 0, e, 54 + 18 * i, 18);
        }
        int sum = 0;
        for (int i = 0; i < 127; i++) sum += e[i] & 0xff;
        e[127] = (byte) (-sum);
        return e;
    }

    private static byte[] hex(String s) {
        final byte[] out = new byte[s.length() / 2];
        for (int i = 0; i < out.length; i++) {
            out[i] = (byte) Integer.parseInt(s.substring(2 * i, 2 * i + 2), 16);
        }
        return out;
    }

    private static String hexOf(byte[] d) {
        final StringBuilder s = new StringBuilder();
        for (byte x : d) s.append(String.format(Locale.ROOT, "%02x", x & 0xff));
        return s.length() == 0 ? "-" : s.toString();
    }

    private static void edidCase(byte[] d) {
        final GammaosEdid e = GammaosEdid.parse(d);
        line("edid", hexOf(d), "=>", e == null ? "null"
                : e.pnpId + " " + e.productId + " " + e.width + "x" + e.height + " "
                        + Math.round(e.hz * 100f));
    }

    public static void main(String[] args) {
        final Random rnd = new Random(144);
        final float[][] rates = new float[1][];

        // Auto, with and without the native step; the held mode; try's refusals; list's order.
        for (int n = 0; n < 600; n++) {
            final int[][] wh = randomModes(rnd, rates);
            final int[] w = wh[0];
            final int[] h = wh[1];
            final float[] r = rates[0];
            final boolean dual = rnd.nextInt(4) == 0;
            final boolean uhd = rnd.nextBoolean();
            final int atConnect = w.length == 0 ? -1 : rnd.nextInt(w.length + 1) - 1;
            int nw = 0;
            int nh = 0;
            if (rnd.nextInt(3) != 0) {
                final int[] s = SIZES[rnd.nextInt(SIZES.length)];
                nw = s[0];
                nh = s[1];
            }
            final String m = modes(w, h, r);
            line("auto", b(dual), b(uhd), Integer.toString(atConnect), m, "=>",
                    Integer.toString(GammaosScreenArrangement.autoMode(w, h, r, atConnect, dual,
                            uhd)));
            line("nativeauto", b(dual), b(uhd), Integer.toString(atConnect), nw + "x" + nh, m,
                    "=>", Integer.toString(GammaosScreenArrangement.autoMode(w, h, r, atConnect,
                            dual, uhd, nw, nh)));
            final GammaosScreenArrangement.MonitorMode trial = randomPick(rnd, w, h, r);
            final GammaosScreenArrangement.MonitorMode stored = randomPick(rnd, w, h, r);
            final GammaosScreenArrangement.Choice c = GammaosScreenArrangement.monitorMode(w, h, r,
                    atConnect, trial, stored, dual, uhd, nw, nh);
            line("held", b(dual), b(uhd), Integer.toString(atConnect), nw + "x" + nh, mm(trial),
                    mm(stored), m, "=>", c.index + " " + c.why);
            final GammaosScreenArrangement.MonitorMode want = randomPick(rnd, w, h, r);
            if (want != null) {
                final String refusal = GammaosScreenArrangement.tryRefusal(w, h, r, want, dual,
                        uhd);
                line("refuse", b(dual), b(uhd), mm(want), m, "=>",
                        refusal == null ? "-" : refusal);
            }
            final int[] order = GammaosScreenArrangement.listOrder(w, h, r, dual, uhd);
            final List<String> o = new ArrayList<>();
            for (int i : order) o.add(Integer.toString(i));
            line("order", b(dual), b(uhd), m, "=>", o.isEmpty() ? "-" : String.join(" ", o));
        }

        // autoRank on its own, on the grid of sizes and rates.
        for (int[] s : SIZES) {
            for (float r : RATES) {
                line("rank", Integer.toString(s[0]), Integer.toString(s[1]), f(r), "=>",
                        Long.toString(GammaosScreenArrangement.autoRank(s[0], s[1], r)));
            }
        }

        // The native size and Auto's size.
        for (int[] s : SIZES) {
            final int[] ns = GammaosScreenArrangement.nativeSize(s[0], s[1]);
            final int[] as = GammaosScreenArrangement.autoSize(ns);
            line("native", s[0] + "x" + s[1], "=>", ns == null ? "null" : ns[0] + "x" + ns[1],
                    as == null ? "null" : as[0] + "x" + as[1]);
        }
        line("native", "0x0", "=>", "null", "null");
        line("native", "5120x1440", "=>", "2560x1440", "2560x1440");
        line("native", "5120x2160", "=>", "3840x2160", "1920x1080");

        // Modes as text, from a rate and from what "try" gets.
        for (float r : RATES) {
            line("text", f(r), "=>", new GammaosScreenArrangement.MonitorMode(1920, 1080, r)
                    .toString());
        }
        for (float r : new float[] {59.9f, 59.99f, 59.995f, 60.004f, 60.005f, 1f, 1000f, 0.5f,
                    74.973f, 119.9f}) {
            line("text", f(r), "=>", new GammaosScreenArrangement.MonitorMode(1920, 1080, r)
                    .toString());
        }
        for (String v : new String[] {"1920x1080@60", "1920x1080@59.94", "2560x1440@120",
                    "x1080@60", "1920x@60", "1920x1080@", "1920x1080", "1920*1080@60",
                    "0x1080@60", "16385x1080@60", "1920x16384@60", "1920x1080@0.5",
                    "1920x1080@1001", "1920x1080@1000", "1920x1080@NaN", "+1920x1080@60",
                    "-1920x1080@60", "1920x1080@6e1", "1920x1080@60.0", "a1920x1080@60",
                    "1920x1080@60@60", "1920xx1080@60", "640x480@1"}) {
            final GammaosScreenArrangement.MonitorMode m =
                    GammaosScreenArrangement.MonitorMode.parse(v);
            line("parse", v, "=>", m == null ? "-" : m.toString());
        }

        // Keys.
        final String[][] keys = {
            {"DEL", "41200", "2021", "DELL U2720Q"},
            {"DEL", "41201", "2021", "DELL U2720Q"},
            {"DEL", "41200", "2022", "DELL U2720Q"},
            {"DEL", "41200", "-1", ""},
            {"SKG", "10056", "-1", "H27S17"},
            {"HEC", "0", "2023", "6Series65"},
            {"", "", "2021", "TV"},
            {"", "7", "-1", ""},
            {"AAA", "", "-1", "x"},
        };
        for (String[] k : keys) {
            final String key = GammaosScreenArrangement.monitorKey(k[0], k[1],
                    Integer.parseInt(k[2]), k[3]);
            line("key", k[0], k[1], k[2], k[3], "=>", key == null ? "-" : key);
        }

        // EDIDs: the owner's two monitors (nano-144's check), made-up ones, and broken ones.
        final byte[] ktc = hex("00ffffffffffff004d674827010000000e230103803c2178af2b85ac5343a226"
                + "0a5054a5cb0081c081fc9500a9c0b300d1c0d1fca9fc565e00a0a0a029503020"
                + "350055502100001a000000ff0030303030303030303030303030000000fd0030"
                + "901ef03c000a202020202020000000fc004832375331370a202020202020017a");
        final byte[] tv = hex("00ffffffffffff0020a300000000000025210103808f50780a3041a5554d9c27"
                + "105054adcf00714f8140818081009500b300d1c081c004740030f2705a80b058"
                + "8a0020c23100001e023a801871382d40582c450020c23100001e000000fc0036"
                + "53657269657336350a202020000000fd00174c0f5122000a20202020202001a6");
        edidCase(ktc);
        edidCase(tv);
        edidCase(Arrays.copyOf(ktc, 256));
        edidCase(Arrays.copyOf(ktc, 127));
        final byte[] fhd = dtd(14850, 1920, 280, 1080, 45, false);
        final byte[] name = new byte[18];
        name[3] = (byte) 0xfc;
        for (int i = 5; i < 18; i++) name[i] = ' ';
        edidCase(edid(0x0421, 1, fhd));
        edidCase(edid(0x0421, 1, name, fhd));
        edidCase(edid(0x0421, 1, dtd(7425, 1920, 280, 540, 22, true)));
        edidCase(edid(0x0421, 1, dtd(31975, 3440, 160, 1440, 41, false)));
        edidCase(edid(0x0421, 1, name));
        edidCase(edid(0x0421, 1));
        edidCase(edid(0x0421, 1, dtd(14850, 0, 280, 1080, 45, false)));
        edidCase(edid(0, 1, fhd));
        final byte[] badSum = edid(0x0421, 1, fhd);
        badSum[20] ^= 1;
        edidCase(badSum);
        final byte[] badHeader = edid(0x0421, 1, fhd);
        badHeader[3] = 0;
        badHeader[127] = (byte) (badHeader[127] + 0xff);
        edidCase(badHeader);
        for (int n = 0; n < 60; n++) {
            final int[] s = SIZES[rnd.nextInt(SIZES.length)];
            final int clock = 2000 + rnd.nextInt(60000);
            edidCase(edid(0x0421 + rnd.nextInt(30000), rnd.nextInt(65536),
                    dtd(clock, s[0] & 0xfff, 40 + rnd.nextInt(400), s[1] & 0xfff,
                            5 + rnd.nextInt(80), rnd.nextInt(5) == 0)));
        }

        // The store: parse, format, then settle (clean end, crash outside the display code) and
        // what each start drops.
        final String[] stores = {
            "",
            "mode 00ff 2560x1440@60\nmode 0a0b 1920x1080@120\nmode 0c0d auto\napplying 0a0b\n"
                    + "applying\nother 1 2\n",
            "applying 0c0d\nnonative 0e0f\nnonative\nnonative BAD\n",
            "mode 00ff 2560x1440@60\nmode 0c0d 1920x1080@60\napplying 00ff\napplying 0c0d\n"
                    + "nonative 0e0f\n",
            "mode 00ff 2560x1440@60\napplying 00ff\ncrashkeep 00ff 1\n",
            "mode 00ff 2560x1440@60\napplying 00ff\ncrashkeep 00ff 2\n",
            "mode 00ff 2560x1440@60\ncrashkeep 00ff 2\ncrashkeep 0c0d 0\ncrashkeep 0e0f x\n",
            "mode 00ff 1920x1080@59.94\n  mode   0a0b   1280x720@50  \nmode 0A0B 1280x720@60\n",
            "mode 00ff 1920x1080@60 extra\napplying 00ff 1\n",
        };
        for (String text : stores) {
            for (int clean = 0; clean < 2; clean++) {
                for (int crash = 0; crash < 2; crash++) {
                    final GammaosScreenArrangement.MonitorModes s =
                            GammaosScreenArrangement.MonitorModes.parse(text);
                    final String formatted = s.format();
                    final List<String> dropped = s.settle(clean == 1, crash == 1);
                    line("store", text.replace("\n", "|"), b(clean == 1), b(crash == 1), "=>",
                            formatted.replace("\n", "|"), s.format().replace("\n", "|"),
                            dropped.isEmpty() ? "-" : String.join(",", dropped));
                }
            }
        }

        System.out.print(OUT);
    }
}
