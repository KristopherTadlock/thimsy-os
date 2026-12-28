package com.android.server.policy;

import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;

/**
 * Drives ThimsyBackHold from the command line (tests/unit/test_back_hold.py):
 *   plan main=<pkg|-> panel=<pkg|-> launched=<0|1> launch=<pkg|-> keep=<a,b|->
 *   never <pkg|->     escapp <pkg>     up <seq> <ack|->     fallback <failed>     delay <0|1>
 *   endshold <scan code>
 *   esccheck <startAtHold|-> <startNow|->     (plan also takes drawn=<pkg|-> start=<ms> now=<ms>
 *   escsent=<pkg|->)     recover <pkg|-> <saving a,b|-> <keep a,b|->
 *   launchsaving <launched 0|1> <launchApp|-> <saving a,b|->     escofhold <sentMs> <downMs> <nowMs>
 *   record <newerLaunch 0|1> <running 0|1> <answered 0|1> <coldHome 0|1> <sentMs> <nowMs>
 */
public final class BackHoldCheck {
    private static String val(String s) {
        return s.equals("-") ? null : s;
    }

    private static java.util.List<String> list(String s) {
        return s.equals("-") ? java.util.Collections.<String>emptyList() : Arrays.asList(s.split(","));
    }

    public static void main(String[] args) {
        switch (args[0]) {
            case "plan": {
                final ThimsyBackHold.State s = new ThimsyBackHold.State();
                Set<String> keep = new HashSet<>();
                for (int i = 1; i < args.length; i++) {
                    final String k = args[i].substring(0, args[i].indexOf('='));
                    final String v = args[i].substring(args[i].indexOf('=') + 1);
                    switch (k) {
                        case "main": s.mainPkg = val(v); break;
                        case "panel": s.panelPkg = val(v); break;
                        case "launched": s.appLaunched = v.equals("1"); break;
                        case "launch": s.launchApp = v.equals("-") ? "" : v; break;
                        case "drawn": s.drawnPkg = v.equals("-") ? "" : v; break;
                        case "escsent": s.escSentPkg = v.equals("-") ? "" : v; break;
                        case "start": s.launchStartMs = Long.parseLong(v); break;
                        case "now": s.nowMs = Long.parseLong(v); break;
                        case "keep": if (!v.equals("-")) keep.addAll(Arrays.asList(v.split(","))); break;
                        default: throw new IllegalArgumentException(k);
                    }
                }
                final ThimsyBackHold.Plan p = ThimsyBackHold.plan(s, keep::contains);
                System.out.println("esc=" + p.escPkg
                        + " stop=" + String.join(",", p.stop) + " keep=" + String.join(",", p.keep)
                        + " saving=" + String.join(",", p.saving)
                        + " steps=" + p.steps.toString().replace(" ", ""));
                break;
            }
            case "esccheck": System.out.println(ThimsyBackHold.escCheckStillCurrent(val(args[1]), val(args[2]))); break;
            case "recover":
                System.out.println(ThimsyBackHold.recoverStops(val(args[1]), list(args[2]), list(args[3])::contains));
                break;
            case "launchsaving":
                System.out.println(ThimsyBackHold.launchIsSaving(args[1].equals("1"), val(args[2]), list(args[3])));
                break;
            case "escofhold":
                System.out.println(ThimsyBackHold.escOfThisHold(Long.parseLong(args[1]), Long.parseLong(args[2]),
                        Long.parseLong(args[3])));
                break;
            case "record":
                System.out.println(ThimsyBackHold.recordStep(args[1].equals("1"), args[2].equals("1"),
                        args[3].equals("1"), args[4].equals("1"), Long.parseLong(args[5]), Long.parseLong(args[6])));
                break;
            case "never": System.out.println(ThimsyBackHold.isNever(val(args[1]))); break;
            case "escapp": System.out.println(ThimsyBackHold.isEscApp(args[1])); break;
            case "up": System.out.println(ThimsyBackHold.nanoUp(Long.parseLong(args[1]), val(args[2]))); break;
            case "fallback": System.out.println(ThimsyBackHold.fallbackFor(Integer.parseInt(args[1]))); break;
            case "endshold": System.out.println(ThimsyBackHold.endsHold(Integer.parseInt(args[1]))); break;
            case "delay": System.out.println(ThimsyBackHold.guaranteeDelayMs(args[1].equals("1"))); break;
            default: throw new IllegalArgumentException(args[0]);
        }
    }
}
