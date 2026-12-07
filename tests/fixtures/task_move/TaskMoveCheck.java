package com.android.server.wm;

import java.util.ArrayList;
import java.util.List;

/**
 * Runs GammaosTaskMove's rules on the host (tests/unit/test_dual_screen.py), and a model of two
 * screens' task stacks moved as GammaosTaskMover moves them: the topmost root task of the package
 * on the screen it leaves goes on top of the other screen, the swap partner comes back, and the
 * input mode then gives the controller to the main screen's top app. Prints a FAIL line per failed
 * check, then "N checks, M failed".
 */
public final class TaskMoveCheck {
    static int checks = 0;
    static int failures = 0;

    static void check(String name, Object got, Object want) {
        checks++;
        if (!String.valueOf(got).equals(String.valueOf(want))) {
            failures++;
            System.out.println("FAIL " + name + ": got " + got + ", want " + want);
        }
    }

    static final int MAIN = GammaosInputMode.MAIN_DISPLAY;
    static final int SECOND = 3;   // the panel beside a monitor (not fixed at 2)

    /** A root task: its package, its kind, and an id that a restart would change. */
    static final class Task {
        static int sNextId = 1;
        final String pkg;
        final boolean home;
        final boolean game;
        final boolean pinned;
        final boolean secondOk;   // canBeLaunchedOnDisplay(SECOND)
        final int id = sNextId++;

        Task(String pkg, boolean home, boolean game, boolean pinned, boolean secondOk) {
            this.pkg = pkg;
            this.home = home;
            this.game = game;
            this.pinned = pinned;
            this.secondOk = secondOk;
        }

        static Task app(String pkg) {
            return new Task(pkg, false, false, false, true);
        }

        @Override
        public String toString() {
            return pkg + "#" + id;
        }
    }

    /** Two screens' task display areas, top of each list last, and a presentation on either. */
    static final class Screens {
        GammaosInputMode mode = GammaosInputMode.of(SECOND, "");
        final List<Task> main = new ArrayList<>();
        final List<Task> second = new ArrayList<>();
        boolean presentationOnSecond;
        /** The swap partner's move back fails (GammaosTaskMover reports "ok unswapped"). */
        boolean partnerStuck;

        List<Task> tda(int display) {
            return display == MAIN ? main : display == SECOND ? second : null;
        }

        static Task rootTaskOf(List<Task> tda, String pkg) {
            for (int i = tda.size() - 1; i >= 0; i--) {
                if (tda.get(i).pkg.equals(pkg)) return tda.get(i);
            }
            return null;
        }

        static GammaosTaskMove.Facts facts(Task t, int to) {
            if (t == null) return GammaosTaskMove.Facts.NONE;
            return new GammaosTaskMove.Facts(true, !t.home, t.pinned, t.game,
                    to == MAIN || t.secondOk);
        }

        /** GammaosTaskMover.moveLocked, on the model; the line the command prints. */
        String move(String... args) {
            final GammaosTaskMove.Request req = GammaosTaskMove.parse(args);
            if (req == null) return GammaosTaskMove.reply(GammaosTaskMove.USAGE, null);
            final String dw = GammaosTaskMove.displayRefusal(mode, req.from, req.to);
            if (dw != null) return GammaosTaskMove.reply(dw, null);
            final List<Task> from = tda(req.from);
            final List<Task> to = tda(req.to);
            final Task task = rootTaskOf(from, req.pkg);
            final Task partner = req.swapPkg != null ? rootTaskOf(to, req.swapPkg) : null;
            final Task top = to.isEmpty() ? null : to.get(to.size() - 1);
            final boolean toMain = req.to == mode.mainDisplayId;
            final boolean covered = toMain && !req.overHome && top != null && top != partner
                    && !top.home && top.game;
            final String why = GammaosTaskMove.refusal(facts(task, req.to),
                    req.swapPkg != null ? facts(partner, req.from) : null, toMain,
                    req.to == SECOND && presentationOnSecond, covered);
            if (why != null) return GammaosTaskMove.reply(why, null);
            from.remove(task);
            to.add(task);
            boolean swapped = false;
            if (partner != null && !partnerStuck) {
                to.remove(partner);
                from.add(partner);
                swapped = true;
            }
            return GammaosTaskMove.reply(null, partner != null ? req.swapPkg : null, swapped);
        }

        /** The controller's owner: the main screen's top app (the input mode's main screen). */
        String controller() {
            return main.isEmpty() ? "none" : main.get(main.size() - 1).toString();
        }

        String top(int display) {
            final List<Task> t = tda(display);
            return t.isEmpty() ? "none" : t.get(t.size() - 1).toString();
        }
    }

    static void parsing() {
        check("parse plain", GammaosTaskMove.parse(new String[] {"0", "3", "com.brave.browser"}) != null, true);
        final GammaosTaskMove.Request r = GammaosTaskMove.parse(
                new String[] {"3", "0", "com.brave.browser", "swap", "org.mozilla.firefox"});
        check("parse swap from", r.from, 3);
        check("parse swap to", r.to, 0);
        check("parse swap pkg", r.pkg, "com.brave.browser");
        check("parse swap partner", r.swapPkg, "org.mozilla.firefox");
        check("parse no swap partner", GammaosTaskMove.parse(new String[] {"0", "3", "a.b"}).swapPkg, null);
        check("parse not over home", GammaosTaskMove.parse(new String[] {"0", "3", "a.b"}).overHome, false);
        check("parse swap not over home", r.overHome, false);
        final GammaosTaskMove.Request h = GammaosTaskMove.parse(new String[] {"3", "0", "a.b", "over-home"});
        check("parse over home", h.overHome, true);
        check("parse over home pkg", h.pkg, "a.b");
        check("parse over home no partner", h.swapPkg, null);
        final GammaosTaskMove.Request hs = GammaosTaskMove.parse(
                new String[] {"3", "0", "a.b", "swap", "c.d", "over-home"});
        check("parse swap over home", hs.overHome, true);
        check("parse swap over home partner", hs.swapPkg, "c.d");
        final String[][] bad = {
            null, {}, {"0", "3"}, {"0", "x", "a.b"}, {"0", "3", "brave"}, {"0", "3", "a.b;reboot"},
            {"0", "3", "a.b", "swap"}, {"0", "3", "a.b", "with", "c.d"}, {"0", "3", "a.b", "swap", "a.b"},
            {"0", "3", "a.b", "swap", "c d"}, {"0", "3", "a.b", "c.d"},
            {"0", "3", "over-home"}, {"0", "3", "a.b", "over-home", "swap", "c.d"},
            {"0", "3", "a.b", "swap", "c.d", "over-home", "x"}, {"0", "3", "a.b", "home"},
        };
        for (String[] a : bad) {
            check("parse refuses " + (a == null ? "null" : String.join(" ", a)),
                    GammaosTaskMove.parse(a), null);
        }
        check("package 2 parts", GammaosTaskMove.isPackageName("com.brave.browser"), true);
        check("package digit start", GammaosTaskMove.isPackageName("com.2x"), false);
        check("package one part", GammaosTaskMove.isPackageName("brave"), false);
    }

    static void displays() {
        final GammaosInputMode dual = GammaosInputMode.of(SECOND, "");
        check("main to second", GammaosTaskMove.displayRefusal(dual, MAIN, SECOND), null);
        check("second to main", GammaosTaskMove.displayRefusal(dual, SECOND, MAIN), null);
        check("same screen", GammaosTaskMove.displayRefusal(dual, MAIN, MAIN), GammaosTaskMove.BAD_DISPLAY);
        check("another display", GammaosTaskMove.displayRefusal(dual, MAIN, 5), GammaosTaskMove.BAD_DISPLAY);
        check("from another display", GammaosTaskMove.displayRefusal(dual, 5, MAIN), GammaosTaskMove.BAD_DISPLAY);
        check("regular mode", GammaosTaskMove.displayRefusal(GammaosInputMode.REGULAR_MODE, MAIN, SECOND),
                GammaosTaskMove.NOT_DUAL);
        check("no mode", GammaosTaskMove.displayRefusal(null, MAIN, SECOND), GammaosTaskMove.NOT_DUAL);
        // Controller Focus on the second screen changes nothing about the move's displays.
        check("controller focus", GammaosTaskMove.displayRefusal(GammaosInputMode.of(SECOND, "3"), SECOND, MAIN),
                null);
    }

    static void rules() {
        final GammaosTaskMove.Facts app = new GammaosTaskMove.Facts(true, true, false, false, true);
        final GammaosTaskMove.Facts home = new GammaosTaskMove.Facts(true, false, false, false, true);
        final GammaosTaskMove.Facts game = new GammaosTaskMove.Facts(true, true, false, true, true);
        final GammaosTaskMove.Facts pinned = new GammaosTaskMove.Facts(true, true, true, false, true);
        final GammaosTaskMove.Facts refused = new GammaosTaskMove.Facts(true, true, false, false, false);
        // TO_MAIN false: the moved app leaves the main screen (and the partner comes to it).
        check("app", GammaosTaskMove.refusal(app, null, false, false, false), null);
        check("app to main", GammaosTaskMove.refusal(app, null, true, false, false), null);
        check("none", GammaosTaskMove.refusal(GammaosTaskMove.Facts.NONE, null, false, false, false),
                GammaosTaskMove.NO_TASK);
        check("home", GammaosTaskMove.refusal(home, null, false, false, false), GammaosTaskMove.HOME);
        check("home to main", GammaosTaskMove.refusal(home, null, true, false, false), GammaosTaskMove.HOME);
        check("home game", GammaosTaskMove.refusal(new GammaosTaskMove.Facts(true, false, false, true, true),
                null, false, false, false), GammaosTaskMove.HOME);
        check("game leaves main", GammaosTaskMove.refusal(game, null, false, false, false), GammaosTaskMove.GAME);
        // A game may come to the main screen, where the controller is.
        check("game to main", GammaosTaskMove.refusal(game, null, true, false, false), null);
        check("pinned", GammaosTaskMove.refusal(pinned, null, false, false, false), GammaosTaskMove.PINNED);
        check("refused", GammaosTaskMove.refusal(refused, null, false, false, false), GammaosTaskMove.REFUSED);
        check("presentation", GammaosTaskMove.refusal(app, null, false, true, false),
                GammaosTaskMove.PRESENTATION);
        check("covers a game", GammaosTaskMove.refusal(app, null, true, false, true), GammaosTaskMove.GAME);
        check("partner app", GammaosTaskMove.refusal(app, app, false, false, false), null);
        check("partner gone", GammaosTaskMove.refusal(app, GammaosTaskMove.Facts.NONE, false, false, false),
                null);
        // The partner moves the other way: a game partner leaving the main screen is refused, one
        // coming to it is not.
        check("partner game leaves main", GammaosTaskMove.refusal(app, game, true, false, false),
                GammaosTaskMove.GAME);
        check("partner game to main", GammaosTaskMove.refusal(app, game, false, false, false), null);
        check("partner home", GammaosTaskMove.refusal(app, home, false, false, false),
                GammaosTaskMove.HOME_PARTNER);
        check("partner home to main", GammaosTaskMove.refusal(app, home, true, false, false),
                GammaosTaskMove.HOME_PARTNER);
        check("partner refused", GammaosTaskMove.refusal(app, refused, false, false, false),
                GammaosTaskMove.REFUSED);
        check("moved first", GammaosTaskMove.refusal(game, home, false, true, true), GammaosTaskMove.GAME);
        check("moved home first", GammaosTaskMove.refusal(home, home, true, false, false), GammaosTaskMove.HOME);
        check("swaps", GammaosTaskMove.swaps(app), true);
        check("no swap gone", GammaosTaskMove.swaps(GammaosTaskMove.Facts.NONE), false);
        check("no swap named", GammaosTaskMove.swaps(null), false);
        check("reply ok", GammaosTaskMove.reply(null, null), "ok");
        check("reply swapped", GammaosTaskMove.reply(null, "a.b"), "ok swapped a.b");
        check("reply swapped 3", GammaosTaskMove.reply(null, "a.b", true), "ok swapped a.b");
        check("reply unswapped", GammaosTaskMove.reply(null, "a.b", false), "ok unswapped a.b");
        check("reply no partner", GammaosTaskMove.reply(null, null, false), "ok");
        check("reply error", GammaosTaskMove.reply(GammaosTaskMove.GAME, "a.b"), "Error: game");
        check("reply error 3", GammaosTaskMove.reply(GammaosTaskMove.HOME_PARTNER, "a.b", true),
                "Error: home-partner");
        check("exit ok", GammaosTaskMove.exitCode("ok swapped a.b"), 0);
        check("exit unswapped", GammaosTaskMove.exitCode("ok unswapped a.b"), 0);
        check("exit error", GammaosTaskMove.exitCode("Error: game"), 1);
        check("exit null", GammaosTaskMove.exitCode(null), 1);
    }

    static void scenarios() {
        // Brave on the Cube's screen beside the home: Move to Main Screen. It keeps its task (no
        // restart) and takes the controller; the second screen is empty.
        Screens s = new Screens();
        final Task home = new Task("org.thimsy.home", true, false, false, true);
        final Task brave = Task.app("com.brave.browser");
        s.main.add(home);
        s.second.add(brave);
        check("to main", s.move("3", "0", "com.brave.browser"), "ok");
        check("to main same task", s.top(MAIN), brave.toString());
        check("to main controller", s.controller(), brave.toString());
        check("to main second empty", s.top(SECOND), "none");
        // Back again: touch-only there, the same task; the home has the controller.
        check("back", s.move("0", "3", "com.brave.browser"), "ok");
        check("back same task", s.top(SECOND), brave.toString());
        check("back controller", s.controller(), home.toString());
        // The home itself never moves.
        check("home refused", s.move("0", "3", "org.thimsy.home"), "Error: home");
        check("home stays", s.top(MAIN), home.toString());

        // Firefox on the main screen, Brave on the Cube's screen: Move to Other Screen swaps them.
        s = new Screens();
        final Task firefox = Task.app("org.mozilla.firefox");
        s.main.add(home);
        s.main.add(firefox);
        s.second.add(brave);
        check("swap", s.move("0", "3", "org.mozilla.firefox", "swap", "com.brave.browser"),
                "ok swapped com.brave.browser");
        check("swap main", s.controller(), brave.toString());
        check("swap second", s.top(SECOND), firefox.toString());
        check("swap back", s.move("3", "0", "org.mozilla.firefox", "swap", "com.brave.browser"),
                "ok swapped com.brave.browser");
        check("swap back main", s.controller(), firefox.toString());
        check("swap back second", s.top(SECOND), brave.toString());

        // A game on the main screen: it neither moves nor swaps, nor is covered.
        s = new Screens();
        final Task game = new Task("org.ppsspp.ppsspp", false, true, false, true);
        s.main.add(home);
        s.main.add(game);
        s.second.add(brave);
        check("game moves", s.move("0", "3", "org.ppsspp.ppsspp"), "Error: game");
        check("game swaps", s.move("3", "0", "com.brave.browser", "swap", "org.ppsspp.ppsspp"), "Error: game");
        check("game covered", s.move("3", "0", "com.brave.browser"), "Error: game");
        check("game keeps the controller", s.controller(), game.toString());
        check("brave stays", s.top(SECOND), brave.toString());

        // Nothing there, a presentation on the Cube's screen, an app that refuses the display, out
        // of dual screen mode.
        s = new Screens();
        s.main.add(home);
        s.main.add(firefox);
        check("nothing", s.move("3", "0", "com.brave.browser"), "Error: no-task");
        s.presentationOnSecond = true;
        check("presentation", s.move("0", "3", "org.mozilla.firefox"), "Error: presentation");
        s.presentationOnSecond = false;
        final Task fixed = new Task("com.example.fixed", false, false, false, false);
        s.main.add(fixed);
        check("refused", s.move("0", "3", "com.example.fixed"), "Error: refused");
        s.mode = GammaosInputMode.REGULAR_MODE;
        check("not dual", s.move("0", "3", "org.mozilla.firefox"), "Error: not-dual");
        check("nothing moved", s.top(MAIN), fixed.toString());
        // A swap partner that left the screen: the app only moves.
        s = new Screens();
        s.main.add(home);
        s.main.add(firefox);
        check("partner gone", s.move("0", "3", "org.mozilla.firefox", "swap", "com.brave.browser"), "ok");
        check("partner gone controller", s.controller(), home.toString());

        // The first app the boot home started is in a home task: as a swap partner neither moves
        // (Nano says to close it first; it never restarts the other app over it).
        s = new Screens();
        final Task bootBrave = new Task("com.brave.browser", true, false, false, true);
        final Task settings = Task.app("com.android.settings");
        s.main.add(home);
        s.main.add(bootBrave);
        s.second.add(settings);
        check("home moved", s.move("0", "3", "com.brave.browser", "swap", "com.android.settings"),
                "Error: home");
        check("home partner", s.move("3", "0", "com.android.settings", "swap", "com.brave.browser"),
                "Error: home-partner");
        check("home partner main", s.top(MAIN), bootBrave.toString());
        check("home partner second", s.top(SECOND), settings.toString());

        // A game on the second screen (opened there while another game ran) comes to the main
        // screen and gets the controller; it doesn't go back.
        s = new Screens();
        final Task ppsspp = new Task("org.ppsspp.ppsspp", false, true, false, true);
        s.main.add(home);
        s.second.add(ppsspp);
        check("game to main", s.move("3", "0", "org.ppsspp.ppsspp", "over-home"), "ok");
        check("game to main controller", s.controller(), ppsspp.toString());
        check("game back refused", s.move("0", "3", "org.ppsspp.ppsspp"), "Error: game");
        // A game swapped onto the main screen in place of an app.
        s = new Screens();
        s.main.add(home);
        s.main.add(firefox);
        s.second.add(ppsspp);
        check("game swaps to main", s.move("0", "3", "org.mozilla.firefox", "swap", "org.ppsspp.ppsspp"),
                "ok swapped org.ppsspp.ppsspp");
        check("game swaps to main controller", s.controller(), ppsspp.toString());

        // A game kept running under Nano's home: at the home (over-home) it is not covered.
        s = new Screens();
        final Task kept = new Task("com.retroarch.aarch64", false, true, false, true);
        s.main.add(home);
        s.main.add(kept);
        s.second.add(brave);
        check("kept game covered", s.move("3", "0", "com.brave.browser"), "Error: game");
        check("kept game over home", s.move("3", "0", "com.brave.browser", "over-home"), "ok");
        check("kept game over home controller", s.controller(), brave.toString());

        // The partner's move back fails: the app moved, the partner stays (Nano keeps it running).
        s = new Screens();
        s.main.add(home);
        s.main.add(firefox);
        s.second.add(brave);
        s.partnerStuck = true;
        check("unswapped", s.move("0", "3", "org.mozilla.firefox", "swap", "com.brave.browser"),
                "ok unswapped com.brave.browser");
        check("unswapped second", s.top(SECOND), firefox.toString());
        check("unswapped main", s.controller(), home.toString());
    }

    public static void main(String[] args) {
        parsing();
        displays();
        rules();
        scenarios();
        System.out.println(checks + " checks, " + failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }
}
