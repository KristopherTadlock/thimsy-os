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

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Who gets the card's groups from ProcessList (NanoCardGroups.java, owner decision rr1-16): only
 * the emulators Thimsy ships and installs, signed like the APK Thimsy ships (test/README.md has
 * the command). Exits 1 on a failure.
 */
public final class NanoCardGroupsCheck {
    private static int sFailures;

    private static void check(String what, Object expected, Object actual) {
        if (!String.valueOf(expected).equals(String.valueOf(actual))) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    /** An apps.list as the build makes it: the base's lines, then the added emulators. */
    private static final String APPS_LIST = String.join("\n",
            "# GammaOS first-boot app list, consumed by /system/bin/setup.sh (see install_apps there).",
            "#   display name | package | source | condition | post-install hook",
            "RetroArch|com.retroarch.aarch64|/system/etc/RetroArch_aarch64.apk||post_retroarch",
            "Aurora Store|com.aurora.store|/system/etc/AuroraStore_4.8.4.apk||post_aurora",
            "PPSSPP|org.ppsspp.ppsspp|/system/etc/ppsspp_1.20.4.apk||post_ppsspp",
            "Flycast|com.flycast.emulator|/system/etc/flycast-release.apk||post_flycast",
            "M64Plus FZ|org.mupen64plusae.v3.fzurita|/system/etc/mupen64plusae_3.0.335.apk||post_mupen",
            "Dolphin|org.dolphinemu.dolphinemu|/system/etc/dolphin-master-2609-197.apk||",
            "  hakuX | com.rfandango.haku_x | /system/etc/hakuX-1.3.0-a7cdb5a-thimsy1.apk | | ",
            "# DraStic|com.dsemu.drastic|/system/etc/drastic_r2.6.0.4a.apk||post_drastic",
            "Vita3K|org.vita3k.emulator|/data/local/tmp/vita3k.apk||",
            "ScummVM|org.scummvm.scummvm|/system/etc/../../data/scummvm.apk||",
            "Azahar|org.azahar_emu.azahar|/system/etc/azahar|| ",
            "ARMSX2|com.armsx2",
            "Dolphin again|org.dolphinemu.dolphinemu|/system/etc/other-dolphin.apk||",
            "");

    /** Signers from a table: package -> the shipped APK it is signed like; calls are counted. */
    private static final class Table implements NanoCardGroups.Signers {
        final Map<String, String> signedLike = new HashMap<>();
        final List<String> calls = new ArrayList<>();
        String unreadable;

        @Override
        public boolean sameSigner(String pkg, String apk) throws Exception {
            calls.add(pkg + " " + apk);
            if (pkg.equals(unreadable)) throw new Exception("no signers");
            return apk.equals(signedLike.get(pkg));
        }
    }

    public static void main(String[] args) {
        // apps.list: only shipped card emulators with an APK in the system image.
        final Map<String, String> shipped = NanoCardGroups.shippedApks(APPS_LIST);
        check("shipped", "{com.retroarch.aarch64=/system/etc/RetroArch_aarch64.apk, "
                + "org.ppsspp.ppsspp=/system/etc/ppsspp_1.20.4.apk, "
                + "com.flycast.emulator=/system/etc/flycast-release.apk, "
                + "org.mupen64plusae.v3.fzurita=/system/etc/mupen64plusae_3.0.335.apk, "
                + "org.dolphinemu.dolphinemu=/system/etc/dolphin-master-2609-197.apk, "
                + "com.rfandango.haku_x=/system/etc/hakuX-1.3.0-a7cdb5a-thimsy1.apk}", shipped);
        check("null list", "{}", NanoCardGroups.shippedApks(null));
        check("DraStic is no card emulator", false, NanoCardGroups.CARD_EMULATORS.contains("com.dsemu.drastic"));
        check("SeedlessDS is not listed", false, NanoCardGroups.CARD_EMULATORS.contains("com.seedlessds.app"));

        final int[] reads = {0};
        final NanoCardGroups groups = new NanoCardGroups(path -> {
            reads[0]++;
            check("reads apps.list", NanoCardGroups.APPS_LIST, path);
            return APPS_LIST;
        });
        final Table t = new Table();
        t.signedLike.put("org.dolphinemu.dolphinemu", "/system/etc/dolphin-master-2609-197.apk");
        t.signedLike.put("com.retroarch.aarch64", "/system/etc/RetroArch_aarch64.apk");

        // The shipped Dolphin, signed like its APK: yes, decided now, then kept for that version.
        NanoCardGroups.Decision d = groups.decide("org.dolphinemu.dolphinemu", "/data/app/a|197", t);
        check("dolphin", "SHIPPED_SIGNER (/system/etc/dolphin-master-2609-197.apk)", d);
        check("dolphin grants", true, d.grants());
        check("dolphin fresh", true, d.fresh);
        d = groups.decide("org.dolphinemu.dolphinemu", "/data/app/a|197", t);
        check("dolphin kept", "SHIPPED_SIGNER false", d.reason + " " + d.fresh);
        check("one signer read", 1, t.calls.size());

        // DraStic installed by the user: never, and no signer is read.
        d = groups.decide("com.dsemu.drastic", "/data/app/d|1", t);
        check("drastic", "NOT_A_CARD_EMULATOR false", d.reason + " " + d.fresh);
        check("a plain app", "NOT_A_CARD_EMULATOR", groups.decide("com.android.chrome", "x", t).reason);
        check("null package", "NOT_A_CARD_EMULATOR", groups.decide(null, "x", t).reason);
        check("still one signer read", 1, t.calls.size());

        // A card emulator apps.list does not install from the system image.
        check("vita3k from /data", "NOT_SHIPPED", groups.decide("org.vita3k.emulator", "v", t).reason);
        check("scummvm escapes", "NOT_SHIPPED", groups.decide("org.scummvm.scummvm", "s", t).reason);
        check("azahar no .apk", "NOT_SHIPPED", groups.decide("org.azahar_emu.azahar", "z", t).reason);
        check("armsx2 short line", "NOT_SHIPPED", groups.decide("com.armsx2", "a", t).reason);

        // The same name, another key (the user installed someone else's build): no.
        d = groups.decide("com.rfandango.haku_x", "/data/app/h|1", t);
        check("hakuX other key", "OTHER_SIGNER (/system/etc/hakuX-1.3.0-a7cdb5a-thimsy1.apk)", d);
        check("hakuX grants", false, d.grants());
        // The shipped build reinstalled (a new version): decided again.
        t.signedLike.put("com.rfandango.haku_x", "/system/etc/hakuX-1.3.0-a7cdb5a-thimsy1.apk");
        check("hakuX kept while the same", "OTHER_SIGNER",
                groups.decide("com.rfandango.haku_x", "/data/app/h|1", t).reason);
        d = groups.decide("com.rfandango.haku_x", "/data/app/h2|2", t);
        check("hakuX reinstalled", "SHIPPED_SIGNER true", d.reason + " " + d.fresh);

        // Unreadable signers: no, and tried again next time.
        t.unreadable = "org.ppsspp.ppsspp";
        check("ppsspp unreadable", "UNKNOWN_SIGNER",
                groups.decide("org.ppsspp.ppsspp", "p|1", t).reason);
        t.unreadable = null;
        t.signedLike.put("org.ppsspp.ppsspp", "/system/etc/ppsspp_1.20.4.apk");
        check("ppsspp read again", "SHIPPED_SIGNER", groups.decide("org.ppsspp.ppsspp", "p|1", t).reason);

        check("apps.list read once", 1, reads[0]);

        // An unreadable apps.list: nothing is granted, and it is read again.
        final int[] tries = {0};
        final NanoCardGroups none = new NanoCardGroups(path -> ++tries[0] < 2 ? null : APPS_LIST);
        check("no apps.list", "NOT_SHIPPED", none.decide("com.retroarch.aarch64", "r|1", t).reason);
        check("apps.list back", "SHIPPED_SIGNER", none.decide("com.retroarch.aarch64", "r|1", t).reason);

        if (sFailures > 0) {
            System.out.println(sFailures + " failed");
            System.exit(1);
        }
        System.out.println("NanoCardGroupsCheck: all passed");
    }
}
