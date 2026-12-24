package com.android.server.gammaos;

import java.util.ArrayList;
import java.util.List;

/** Host checks of ThimsyCleanClose for tests/unit/test_clean_close.py: "PASS name" per check. */
public final class CleanCloseCheck {
    private static final List<String> sFails = new ArrayList<>();
    private static String sCheck;

    interface Body { void run() throws Exception; }

    private static void expect(boolean ok, String what) {
        if (!ok) sFails.add(sCheck + ": " + what);
    }

    private static void run(String name, Body r) {
        sCheck = name;
        final int before = sFails.size();
        try {
            r.run();
        } catch (Exception e) {
            sFails.add(name + ": " + e);
        }
        System.out.println(sFails.size() == before ? "PASS " + name : "FAIL " + sFails.get(before));
    }

    /** An app whose activities go goneAtMs after they are asked to; frozen until thawed. */
    private static final class App implements ThimsyCleanClose.Host {
        long now = 5000;
        long askedAt = -1;
        long goneAfterMs;
        int activities;
        boolean frozen;
        int lateActivityAtAsk = -1;
        int asks, sleeps;
        long worksForMs;   // it uses the processor this long after it was asked
        final StringBuilder log = new StringBuilder();

        App(int activities, long goneAfterMs) {
            this.activities = activities;
            this.goneAfterMs = goneAfterMs;
        }

        @Override public int destroyActivities() {
            log.append('d');
            asks++;
            if (asks == lateActivityAtAsk) {
                activities = 1;
                askedAt = -1;
            }
            if (activities == 0) return 0;
            if (askedAt < 0) askedAt = now;
            if (!frozen && now - askedAt >= goneAfterMs) activities = 0;
            return activities;
        }

        @Override public long work() {
            return askedAt < 0 ? 0 : Math.min(now - askedAt, worksForMs);
        }

        @Override public void thaw() {
            log.append('t');
            frozen = false;
        }

        @Override public long nowMs() { return now; }

        @Override public void sleepMs(long ms) {
            sleeps++;
            now += ms;
        }
    }

    public static void main(String[] args) {
        run("flycast_closes_itself_first", () ->
                expect(ThimsyCleanClose.applies("com.flycast.emulator"), "Flycast"));
        run("every_other_app_is_stopped_as_before", () -> {
            for (String p : new String[] {"com.retroarch.aarch64", "org.dolphinemu.dolphinemu",
                    "com.flycast.emulator.other", "com.flycast", "", null}) {
                expect(!ThimsyCleanClose.applies(p), String.valueOf(p));
            }
        });
        run("waits_until_the_app_ended_its_activity", () -> {
            final App a = new App(1, 300);
            expect(ThimsyCleanClose.close(a) == ThimsyCleanClose.CLOSED, "closed");
            expect(a.now - 5000 >= 300 && a.now - 5000 <= 340, "took " + (a.now - 5000));
        });
        run("an_app_with_nothing_on_is_not_waited_for", () -> {
            final App a = new App(0, 0);
            expect(ThimsyCleanClose.close(a) == ThimsyCleanClose.NOTHING, "nothing");
            expect(a.sleeps == 0, "slept " + a.sleeps);
        });
        run("a_hung_app_is_given_up_on_in_time", () -> {
            final App a = new App(1, Long.MAX_VALUE);
            expect(ThimsyCleanClose.close(a) == ThimsyCleanClose.TIMED_OUT, "timed out");
            expect(a.now - 5000 >= 1500 && a.now - 5000 <= 1540, "took " + (a.now - 5000));
        });
        run("an_app_that_still_writes_gets_more_time", () -> {
            // Flycast's own Auto Save State: two save states before the memory card.
            final App a = new App(1, 4000);
            a.worksForMs = 3900;
            expect(ThimsyCleanClose.close(a) == ThimsyCleanClose.CLOSED, "closed");
            expect(a.now - 5000 >= 4000 && a.now - 5000 <= 4040, "took " + (a.now - 5000));
        });
        run("an_app_that_stops_working_is_given_up_on", () -> {
            final App a = new App(1, Long.MAX_VALUE);
            a.worksForMs = 1000;
            expect(ThimsyCleanClose.close(a) == ThimsyCleanClose.TIMED_OUT, "timed out");
            expect(a.now - 5000 >= 2500 && a.now - 5000 <= 2560, "took " + (a.now - 5000));
        });
        run("a_busy_app_that_never_ends_is_given_up_on_too", () -> {
            final App a = new App(1, Long.MAX_VALUE);
            a.worksForMs = Long.MAX_VALUE;
            expect(ThimsyCleanClose.close(a) == ThimsyCleanClose.TIMED_OUT, "timed out");
            expect(a.now - 5000 >= 6000 && a.now - 5000 <= 6040, "took " + (a.now - 5000));
        });
        run("an_activity_counts_until_the_app_reports_it", () -> {
            final ThimsyCleanClose.Asked asked = new ThimsyCleanClose.Asked();
            asked.add("game", "process");
            asked.add("game", null);   // asked about again after its task was removed: still that process
            expect(asked.left(p -> true) == 1, "still ending");
            asked.ended("another");
            expect(asked.left(p -> "process".equals(p)) == 1, "another app's report");
            asked.ended("game");
            expect(asked.left(p -> true) == 0, "ended");
        });
        run("an_activity_of_a_dead_process_counts_no_more", () -> {
            final ThimsyCleanClose.Asked asked = new ThimsyCleanClose.Asked();
            asked.add("game", "dead");
            asked.add("menu", "alive");
            expect(asked.left(p -> "alive".equals(p)) == 1, "the living one");
        });
        run("a_frozen_app_is_thawed_before_it_is_asked", () -> {
            final App a = new App(1, 100);
            a.frozen = true;
            expect(ThimsyCleanClose.close(a) == ThimsyCleanClose.CLOSED, "closed");
            expect(a.log.toString().startsWith("td"), a.log.toString());
        });
        run("an_activity_started_meanwhile_ends_too", () -> {
            final App a = new App(1, 100);
            a.lateActivityAtAsk = 4;
            expect(ThimsyCleanClose.close(a) == ThimsyCleanClose.CLOSED, "closed");
            expect(a.now - 5000 >= 160, "took " + (a.now - 5000));
        });
        run("a_lock_holder_leaves_a_closing_app_alone", () -> {
            final ThimsyCleanClose.InProgress p = new ThimsyCleanClose.InProgress();
            expect(p.begin("a.b", true) == ThimsyCleanClose.InProgress.MINE, "mine");
            expect(p.closing("a.b"), "closing");
            expect(p.begin("a.b", false) == ThimsyCleanClose.InProgress.LEAVE_IT, "left alone");
            p.end("a.b");
            expect(!p.closing("a.b"), "ended");
        });
        run("a_lock_holder_never_waits", () -> {
            final ThimsyCleanClose.InProgress p = new ThimsyCleanClose.InProgress();
            expect(p.begin("a.b", false) == ThimsyCleanClose.InProgress.STOP_NOW, "stops it");
            expect(!p.closing("a.b"), "registers nothing");
            p.begin("c.d", true);
            expect(p.begin("a.b", false) == ThimsyCleanClose.InProgress.STOP_NOW, "another app closing");
        });
        run("a_second_close_waits_for_the_first", () -> {
            final ThimsyCleanClose.InProgress p = new ThimsyCleanClose.InProgress();
            p.begin("a.b", true);
            final boolean[] ended = {false};
            final Thread t = new Thread(() -> {
                try {
                    Thread.sleep(150);
                } catch (InterruptedException e) {
                    return;
                }
                synchronized (ended) {
                    ended[0] = true;
                }
                p.end("a.b");
            });
            t.start();
            expect(p.begin("a.b", true) == ThimsyCleanClose.InProgress.DONE_BY_OTHER, "by the other");
            synchronized (ended) {
                expect(ended[0], "returned before the first had ended");
            }
            t.join();
        });
        run("a_second_close_never_waits_for_good", () -> {
            final ThimsyCleanClose.InProgress p = new ThimsyCleanClose.InProgress();
            p.begin("a.b", true);
            final long t0 = System.nanoTime();
            expect(p.begin("a.b", true) == ThimsyCleanClose.InProgress.DONE_BY_OTHER, "goes on");
            final long ms = (System.nanoTime() - t0) / 1_000_000L;
            expect(ms >= 6000 && ms < 15000, "waited " + ms);
        });
        if (sFails.isEmpty()) {
            System.out.println("ALL PASSED");
        } else {
            for (String f : sFails) System.out.println(f);
        }
    }
}
