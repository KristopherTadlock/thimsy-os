package com.android.server.gammaos;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * Host checks of ThimsyPromptCodec, ThimsyPromptPolicy and NanoProcessGuard for
 * tests/unit/test_thimsy_prompt.py. With no argument it runs every check and prints "PASS name" or
 * "FAIL name: why" lines. "reply" and "ready" parse each stdin line and print what they read ("-" for
 * nothing); "json" prints a request for Nano to read.
 */
public final class PromptCheck {
    private static final List<String> sFails = new ArrayList<>();
    private static String sCheck;

    private static void expect(boolean ok, String what) {
        if (!ok) sFails.add(sCheck + ": " + what);
    }

    private static void run(String name, Runnable r) {
        sCheck = name;
        final int before = sFails.size();
        try {
            r.run();
        } catch (RuntimeException e) {
            sFails.add(name + ": " + e);
        }
        System.out.println(sFails.size() == before ? "PASS " + name : "FAIL " + sFails.get(before));
    }

    /** Records what the Machine asks for. */
    static final class Fx implements ThimsyPromptPolicy.Effects {
        final List<String> events = new ArrayList<>();

        @Override
        public void publish(ThimsyPromptPolicy.Entry e) {
            events.add("publish " + e.id + "." + e.seq + " to " + e.nanoPid);
        }

        @Override
        public void withdraw(ThimsyPromptPolicy.Entry e) {
            events.add("withdraw " + e.id + "." + e.seq);
        }

        @Override
        public void finish(ThimsyPromptPolicy.Entry e) {
            events.add("finish " + e.id + " " + e.outcome + (e.always ? " always" : ""));
        }

        @Override
        public void log(String line) {}

        String last() {
            return events.isEmpty() ? "" : events.get(events.size() - 1);
        }

        boolean has(String s) {
            return events.contains(s);
        }

        int count(String prefix) {
            int n = 0;
            for (String e : events) if (e.startsWith(prefix)) n++;
            return n;
        }
    }

    static final String NONCE = "0123456789abcdef";
    static final ThimsyPromptPolicy.Nano NANO = new ThimsyPromptPolicy.Nano(100, false, Set.of("adb_wifi", "adb_usb"));
    static final ThimsyPromptPolicy.Nano NANO2 = new ThimsyPromptPolicy.Nano(200, false, Set.of("adb_wifi", "adb_usb"));
    static final ThimsyPromptPolicy.Nano HANDOFF = new ThimsyPromptPolicy.Nano(100, true, Set.of("adb_wifi", "adb_usb"));

    static ThimsyPromptPolicy.Entry entry(long id, String type) {
        return new ThimsyPromptPolicy.Entry(id, type, NONCE, new LinkedHashMap<>(), true);
    }

    static ThimsyPromptCodec.Reply reply(String s) {
        final ThimsyPromptCodec.Reply r = ThimsyPromptCodec.parseReply(s);
        if (r == null) throw new IllegalStateException("bad reply in the check: " + s);
        return r;
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 1 && args[0].equals("json")) {
            final Map<String, String> a = new LinkedHashMap<>();
            a.put("ssid", ThimsyPromptCodec.ssid("\"Café ‮Wi\nFi⁦\""));
            a.put("bssid", "aa:bb:cc:dd:ee:ff");
            System.out.println(ThimsyPromptCodec.requestJson(4242, NONCE, "adb_wifi", 60000, 0, a, true));
            return;
        }
        if (args.length == 1 && (args[0].equals("reply") || args[0].equals("ready"))) {
            final BufferedReader in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
            for (String line; (line = in.readLine()) != null; ) {
                if (args[0].equals("reply")) {
                    final ThimsyPromptCodec.Reply r = ThimsyPromptCodec.parseReply(line);
                    System.out.println(r == null ? "-" : r.id + " " + r.seq + " " + r.nonce + " " + r.state + " "
                            + r.shownMs + " " + r.choice + " " + r.pressMs + " " + r.always);
                } else {
                    final ThimsyPromptCodec.Ready r = ThimsyPromptCodec.parseReady(line);
                    System.out.println(r == null ? "-" : r.pid + " " + r.schema + " " + String.join(",", r.types)
                            + " " + r.mode);
                }
            }
            return;
        }

        run("guard", () -> {
            final Set<String> extra = NanoProcessGuard.EXTRA;
            expect(NanoProcessGuard.refuses("com.android.systemui", true, extra), "SystemUI in Nano mode");
            expect(NanoProcessGuard.refuses("com.stevesoltys.seedvault", true, extra), "Seedvault listed");
            expect(!NanoProcessGuard.refuses("com.stevesoltys.seedvault", true, Set.of()), "Seedvault not listed");
            expect(NanoProcessGuard.refuses("com.android.launcher3", true, extra), "Android's launcher listed");
            for (String p : new String[] {"com.android.settings", "android", "com.android.networkstack", "",
                    null, "com.android.systemui.plugin", "com.android.systemuix", "com.android.launcher3.x",
                    "org.es_de.frontend", "com.retroarch.aarch64"}) {
                expect(!NanoProcessGuard.refuses(p, true, extra), "refused " + p);
            }
            for (String p : new String[] {"com.android.systemui", "com.stevesoltys.seedvault",
                    "com.android.launcher3"}) {
                expect(!NanoProcessGuard.refuses(p, false, extra), "Android mode refused " + p);
            }
            expect(!NanoProcessGuard.refusesNow("com.android.systemui"), "refused before the mode is set");
            NanoProcessGuard.setNanoMode(true);
            expect(NanoProcessGuard.refusesNow("com.android.systemui"), "Nano mode set");
            NanoProcessGuard.setNanoMode(false);
            expect(!NanoProcessGuard.refusesNow("com.android.systemui"), "Android mode set");
            expect(NanoProcessGuard.shouldLog("activity x", 1000), "first log");
            expect(!NanoProcessGuard.shouldLog("activity x", 30_000), "again within a minute");
            expect(NanoProcessGuard.shouldLog("activity y", 30_000), "another component");
            expect(NanoProcessGuard.shouldLog("activity x", 61_000), "after a minute");
        });

        run("clean", () -> {
            expect(ThimsyPromptCodec.clean("a\nb\tc\u007fd\u0085e", 64, 0).equals("abcde"), "controls");
            expect(ThimsyPromptCodec.clean("x‮y⁦z‏w v", 64, 0).equals("xyzwv"), "bidi and separators");
            expect(ThimsyPromptCodec.clean("ok\ud800!", 64, 0).equals("ok!"), "lone surrogate");
            expect(ThimsyPromptCodec.clean("a".repeat(100), 64, 0).length() == 64, "64 characters");
            expect(ThimsyPromptCodec.ssid("\"" + "é".repeat(20) + "\"").equals("é".repeat(16)), "32 bytes");
            expect(ThimsyPromptCodec.ssid("\"Home\"").equals("Home"), "quotes");
            expect(ThimsyPromptCodec.ssid(null).equals(""), "null");
            expect(ThimsyPromptCodec.clean("😀x", 1, 0).equals("😀"), "a pair is one");
        });

        run("json", () -> {
            final Map<String, String> a = new LinkedHashMap<>();
            a.put("ssid", "100% \"%s\" %n\\");
            final String j = ThimsyPromptCodec.requestJson(1, NONCE, "adb_wifi", 60000, 0, a, true);
            for (char c : j.toCharArray()) expect(c >= 0x20 && c < 0x7f, "ASCII only");
            expect(j.startsWith("{\"v\":1,\"id\":1,\"nonce\":\"" + NONCE + "\",\"type\":\"adb_wifi\""), j);
            expect(j.contains("\"ssid\":\"100% \\\"%s\\\" %n\\\\\""), "the value is data: " + j);
            expect(j.endsWith("\"checkbox\":{\"id\":\"always\",\"checked\":false},\"options\":[\"deny\",\"allow\"],"
                    + "\"default\":\"deny\"}"), j);
            expect(!ThimsyPromptCodec.requestJson(1, NONCE, "adb_usb", 60000, 0, a, false).contains("checkbox"),
                    "no box");
        });

        run("replies", () -> {
            ThimsyPromptCodec.Reply r = reply("73104.2|-|shown|12345");
            expect(r.id == 73104 && r.seq == 2 && r.nonce == null && r.state.equals("shown") && r.shownMs == 12345,
                    "shown");
            r = reply("7.1|0123456789abcdef|answer|1000|allow|1700|always=1");
            expect(r.isAnswer() && r.choice.equals("allow") && r.pressMs == 1700 && r.always, "answer");
            // A deny carries no nonce; an allow without one is not read at all (below).
            r = reply("7.1|-|answer|1000|deny|1100|always=0");
            expect(r.isAnswer() && r.choice.equals("deny") && r.nonce == null, "deny without the nonce");
            for (String bad : new String[] {"", "7.1|-|answer|1000|allow|1700|always=1", "7.1|-|shown|1|allow|2|always=0",
                    "7.1|-|shown", "7|-|shown|1", "0.1|-|shown|1", "7.0|-|shown|1", "7.1|ABCDEF0123456789|shown|1",
                    "7.1|-|later|1", "7.1|0123456789abcdef|answer|1000|maybe|1700|always=1",
                    "7.1|0123456789abcdef|answer|1000|allow|1700|always=2", "7.1|-|shown|1 ", " 7.1|-|shown|1",
                    "7.1|-|shown|1\n"}) {
                expect(ThimsyPromptCodec.parseReply(bad) == null, "accepted " + bad);
            }
            final String longest = "999999999999.999999999|0123456789abcdef|answer|9999999999999|allow|9999999999999|always=1";
            expect(longest.length() <= ThimsyPromptCodec.PROP_MAX && ThimsyPromptCodec.parseReply(longest) != null,
                    "the longest reply fits");
            ThimsyPromptCodec.Ready d = ThimsyPromptCodec.parseReady("77|1|adb_wifi,adb_usb|home");
            expect(d != null && d.pid == 77 && d.types.contains("adb_usb") && !d.handoff(), "ready");
            expect(ThimsyPromptCodec.parseReady("77|1|adb_wifi|handoff").handoff(), "handoff");
            expect(ThimsyPromptCodec.parseReady("0|1|adb_wifi|home") == null, "pid 0");
            expect(ThimsyPromptCodec.parseReady("") == null, "empty");
            expect(ThimsyPromptCodec.reqShow(5, 2).equals("5.2") && ThimsyPromptCodec.reqCancel(5, 2).equals("5.2|cancel"),
                    "req");
        });

        run("allow_needs_a_fresh_press", () -> {
            expect(ThimsyPromptPolicy.allowCounts(1000, 1100, 1600, 2000), "500 ms");
            expect(!ThimsyPromptPolicy.allowCounts(1000, 1100, 1599, 2000), "499 ms");
            expect(!ThimsyPromptPolicy.allowCounts(1000, 900, 1600, 2000), "shown before the publish");
            expect(!ThimsyPromptPolicy.allowCounts(1000, 1100, 2001, 2000), "pressed in the future");
            expect(!ThimsyPromptPolicy.allowCounts(-1, 1100, 1600, 2000), "never published");
            // Whatever the poll delay: a quick allow read late is still a deny.
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(1, "adb_usb"), 1000, NANO);
            m.reply(reply("1.1|" + NONCE + "|answer|1100|allow|1300|always=1"), 9000, NANO);
            expect(fx.last().equals("finish 1 DENIED"), fx.last());
            m.submit(entry(2, "adb_usb"), 10_000, NANO);
            m.reply(reply("2.1|" + NONCE + "|answer|10100|allow|10700|always=1"), 10_800, NANO);
            expect(fx.last().equals("finish 2 ALLOWED always"), fx.last());
            m.submit(entry(3, "adb_usb"), 20_000, NANO);
            m.reply(reply("3.1|" + NONCE + "|answer|20100|allow|20700|always=0"), 20_800, NANO);
            expect(fx.last().equals("finish 3 ALLOWED"), "always only when ticked: " + fx.last());
            m.submit(entry(4, "adb_usb"), 30_000, NANO);
            m.reply(reply("4.1|" + NONCE + "|answer|30100|deny|30700|always=1"), 30_800, NANO);
            expect(fx.last().equals("finish 4 DENIED"), "always only with allow: " + fx.last());
            m.submit(entry(41, "adb_usb"), 40_000, NANO);
            m.reply(reply("41.1|-|answer|40100|deny|40300|always=0"), 40_400, NANO);
            expect(fx.last().equals("finish 41 DENIED"), "a deny without the nonce: " + fx.last());
        });

        run("replies_for_another_request_are_ignored", () -> {
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(5, "adb_usb"), 1000, NANO);
            m.reply(reply("5.1|fedcba9876543210|answer|1100|allow|1800|always=0"), 1900, NANO);
            m.reply(reply("6.1|" + NONCE + "|answer|1100|allow|1800|always=0"), 1900, NANO);
            m.reply(reply("5.2|" + NONCE + "|answer|1100|allow|1800|always=0"), 1900, NANO);
            expect(fx.count("finish") == 0 && m.isCurrent(5), "still waiting: " + fx.events);
            // An answer needs no earlier shown.
            m.reply(reply("5.1|" + NONCE + "|answer|1100|allow|1800|always=0"), 1900, NANO);
            expect(fx.last().equals("finish 5 ALLOWED"), fx.last());
            // Answered once.
            m.reply(reply("5.1|" + NONCE + "|answer|1100|deny|1800|always=0"), 1950, NANO);
            expect(fx.count("finish") == 1 && m.idle(), "answered twice");
        });

        run("timeouts_deny", () -> {
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(7, "adb_wifi"), 1000, NANO);
            m.reply(reply("7.1|-|shown|1100"), 1200, NANO);
            m.tick(60_999, NANO);
            expect(fx.count("finish") == 0, "early");
            m.tick(61_000, NANO);
            expect(fx.has("withdraw 7.1") && fx.last().equals("finish 7 TIMED_OUT"), fx.events.toString());
            expect(ThimsyPromptPolicy.answerTimeoutMs("adb_wifi") == 60_000
                    && ThimsyPromptPolicy.answerTimeoutMs("adb_usb") == 60_000, "60 s (D12)");
        });

        run("busy_is_asked_again", () -> {
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(8, "adb_usb"), 1000, NANO);
            m.reply(reply("8.1|-|busy|0"), 1100, NANO);
            m.tick(1900, NANO);
            expect(fx.count("publish") == 1, "too soon");
            m.tick(2000, NANO);
            expect(fx.has("publish 8.2 to 100"), fx.events.toString());
            // busy meets the 3 s reply deadline, again and again, until the answer timeout
            for (long t = 2000; t < 60_000; t += 1000) {
                m.reply(reply("8." + m.active().seq + "|-|busy|0"), t + 100, NANO);
                m.tick(t + 1000, NANO);
            }
            expect(fx.count("finish") == 0, "ended while busy: " + fx.last());
            m.tick(61_000, NANO);
            expect(fx.last().equals("finish 8 TIMED_OUT"), fx.last());
        });

        run("no_reply_in_3_s", () -> {
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(9, "adb_wifi"), 1000, NANO);
            m.tick(3999, NANO);
            expect(fx.count("finish") == 0, "early");
            m.tick(4000, NANO);
            expect(fx.last().equals("finish 9 NANO_LOST"), "Wi-Fi denied: " + fx.last());
            m.submit(entry(10, "adb_usb"), 5000, NANO);
            m.tick(8000, NANO);
            expect(fx.has("publish 10.2 to 100") && fx.count("finish") == 1, "USB asked again: " + fx.events);
        });

        run("no_nano", () -> {
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(11, "adb_wifi"), 1000, ThimsyPromptPolicy.Nano.NONE);
            expect(fx.events.equals(List.of("finish 11 NANO_LOST")), "Wi-Fi denied at once: " + fx.events);
            m.submit(entry(12, "adb_usb"), 1000, ThimsyPromptPolicy.Nano.NONE);
            m.tick(30_000, ThimsyPromptPolicy.Nano.NONE);
            expect(fx.count("publish") == 0 && m.isCurrent(12), "USB waits");
            m.tick(31_000, NANO);
            expect(fx.has("publish 12.1 to 100"), "shown when Nano is ready");
            m.tick(61_000, NANO);
            expect(fx.last().equals("finish 12 TIMED_OUT"), "the original timeout: " + fx.last());
            // A Nano that doesn't list the type is no Nano for it.
            final ThimsyPromptPolicy.Nano wifiOnly = new ThimsyPromptPolicy.Nano(100, false, Set.of("adb_wifi"));
            m.submit(entry(13, "adb_usb"), 70_000, wifiOnly);
            expect(fx.count("publish") == 1, "published to a Nano without the type");
        });

        run("handoff_waits_10_s", () -> {
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(14, "adb_wifi"), 1000, HANDOFF);
            m.tick(10_999, HANDOFF);
            expect(fx.count("finish") == 0 && fx.count("publish") == 0, "waits");
            m.tick(11_000, HANDOFF);
            expect(fx.last().equals("finish 14 NANO_LOST"), fx.last());
            m.submit(entry(15, "adb_wifi"), 20_000, HANDOFF);
            m.tick(25_000, NANO2);
            expect(fx.has("publish 15.1 to 200"), "the new overlay shows it: " + fx.events);
        });

        run("nano_lost", () -> {
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(16, "adb_usb"), 1000, NANO);
            m.reply(reply("16.1|-|shown|1100"), 1200, NANO);
            m.tick(5000, ThimsyPromptPolicy.Nano.NONE);
            expect(fx.count("finish") == 0, "USB kept");
            m.tick(6000, NANO2);
            expect(fx.has("publish 16.2 to 200"), "shown again by the new Nano: " + fx.events);
            m.reply(reply("16.1|" + NONCE + "|answer|1100|allow|1800|always=0"), 6100, NANO2);
            expect(fx.count("finish") == 0, "an answer for the old seq");
            m.tick(61_000, NANO2);
            expect(fx.last().equals("finish 16 TIMED_OUT"), "the original timeout: " + fx.last());
            m.submit(entry(17, "adb_wifi"), 70_000, NANO);
            m.reply(reply("17.1|-|shown|70100"), 70_200, NANO);
            m.tick(71_000, NANO2);
            expect(fx.last().equals("finish 17 NANO_LOST"), "Wi-Fi denied: " + fx.last());
        });

        run("newer_requests", () -> {
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(18, "adb_wifi"), 1000, NANO);
            m.submit(entry(19, "adb_wifi"), 2000, NANO);
            expect(fx.has("withdraw 18.1") && fx.has("finish 18 SUPERSEDED") && fx.last().equals("publish 19.1 to 100"),
                    "a newer Wi-Fi request: " + fx.events);
            m.submit(entry(20, "adb_usb"), 3000, NANO);
            expect(m.isCurrent(19) && fx.count("publish") == 2, "another type waits its turn");
            m.reply(reply("19.1|" + NONCE + "|answer|1100|deny|2500|always=0"), 3100, NANO);
            expect(fx.has("finish 19 DENIED") && fx.last().equals("publish 20.1 to 100"), fx.events.toString());
            m.submit(entry(21, "adb_usb"), 4000, NANO);
            expect(fx.has("finish 20 SUPERSEDED") && fx.last().equals("publish 21.1 to 100"), "a newer key");
            m.cancel(21, 5000, NANO, ThimsyPromptPolicy.Outcome.CANCELLED);
            expect(fx.has("withdraw 21.1") && fx.last().equals("finish 21 CANCELLED") && m.idle(), "cancel");
        });

        run("time_left", () -> {
            // Each publish gives Nano what is left of the 60 s, not a new 60 s; at least 1 s.
            final Fx fx = new Fx();
            final ThimsyPromptPolicy.Machine m = new ThimsyPromptPolicy.Machine(fx);
            m.submit(entry(22, "adb_usb"), 1000, NANO);
            expect(ThimsyPromptPolicy.timeLeftMs(m.active()) == 60_000, "first: " + ThimsyPromptPolicy.timeLeftMs(m.active()));
            m.reply(reply("22.1|-|busy|0"), 1100, NANO);
            m.tick(31_000, NANO);
            expect(fx.has("publish 22.2 to 100") && ThimsyPromptPolicy.timeLeftMs(m.active()) == 30_000,
                    "again after 30 s: " + ThimsyPromptPolicy.timeLeftMs(m.active()));
            m.reply(reply("22.2|-|busy|0"), 31_100, NANO);
            m.tick(60_500, NANO);
            expect(fx.has("publish 22.3 to 100") && ThimsyPromptPolicy.timeLeftMs(m.active()) == 1000,
                    "at least 1 s: " + ThimsyPromptPolicy.timeLeftMs(m.active()));
            m.tick(61_000, NANO);
            expect(fx.last().equals("finish 22 TIMED_OUT"), fx.last());
        });

        System.out.println(sFails.isEmpty() ? "ALL PASSED" : sFails.size() + " FAILED");
        if (!sFails.isEmpty()) System.exit(1);
    }
}
