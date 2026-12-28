// tests/unit/test_chord_release.py: PhoneWindowManager's chords, its own text (the @...@ marks) in a
// stand-in for the class, with keys sent as the input reader sends them. What the app gets, what is given
// back to it and what each hotkey does go into one list in the order they happen.
package com.android.server.policy;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

final class Slog {
    static void i(String t, String m) {}
    static void d(String t, String m) {}
}

final class SystemClock {
    static long now = 1000;
    static long uptimeMillis() { return now; }
}

final class SystemProperties {
    static final Map<String, String> P = new HashMap<>();
    static String get(String k, String d) { return P.getOrDefault(k, d); }
    static String get(String k) { return get(k, ""); }
    static long getLong(String k, long d) { return P.containsKey(k) ? Long.parseLong(P.get(k)) : d; }
    static boolean getBoolean(String k, boolean d) { return P.containsKey(k) ? P.get(k).equals("1") : d; }
    static void set(String k, String v) {
        P.put(k, v);
        PhoneWindowManager.log.add(k.substring(k.lastIndexOf('.') + 1) + "=" + (k.endsWith("screen_swap") ? "" : v));
    }
}

final class SingleKeyGestureDetector { static final long sDefaultLongPressTimeout = 500; }

/** Delayed work on the test's own clock. */
final class Handler {
    private static final class Post {
        final Runnable run;
        final long at;
        Post(Runnable run, long at) { this.run = run; this.at = at; }
    }
    private final List<Post> mPosts = new ArrayList<>();
    void post(Runnable r) { postDelayed(r, 0); }
    void postDelayed(Runnable r, long ms) { mPosts.add(new Post(r, SystemClock.now + ms)); }
    void removeCallbacks(Runnable r) { mPosts.removeIf(p -> p.run == r); }
    void runDue() {
        for (int i = 0; i < mPosts.size(); i++) {
            final Post p = mPosts.get(i);
            if (p.at > SystemClock.now) continue;
            mPosts.remove(i);
            i = -1;
            p.run.run();
        }
    }
}

final class ThimsyHotkeyController {
    static final String QUIT = "quit", SAVE_STATE = "save", LOAD_STATE = "load", FAST_FORWARD = "ff",
            REWIND = "rewind", DISC_NEXT = "disc", MENU = "menu";
    void onAction(String a) { PhoneWindowManager.log.add(a); }
    boolean hasMenu(String pkg) { return pkg.startsWith("emulator with a menu"); }
    int menuButton(String pkg) {   // one opens its menu at Select's press by itself
        return pkg.endsWith("on select") ? KeyEvent.KEYCODE_BUTTON_SELECT : KeyEvent.KEYCODE_UNKNOWN;
    }
}

public final class PhoneWindowManager {
    static final String TAG = "check";
    public static final List<String> log = new ArrayList<>();
    static final int PAD = 7;   // Thimsy Player 1's device

    // The keys the app has down. HAS: one that heeds the cancelled releases the dispatcher sends as a key of the
    // pad is kept from it; IGNORES: one that does not (YabaSanshiro 2).
    private static final Set<Integer> HAS = new HashSet<>();
    private static final Set<Integer> IGNORES = new HashSet<>();

    /** A key the app gets. Over an emulator with a menu it never has the four of the menu together. */
    public static void toApp(KeyEvent e, String how) {
        final boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        final int code = e.getKeyCode();
        log.add((down ? "+" : "-") + nameOf(code) + how);
        for (Set<Integer> app : List.of(HAS, IGNORES)) {
            if (down) app.add(code); else app.remove(code);
            if (down && !SystemProperties.get("app", "").isEmpty() && SystemProperties.getBoolean(
                    "persist.gammaos.hotkeys.enable", true) && SystemProperties.getBoolean(
                    "sys.gammaos.bindings.enabled", true) && app.containsAll(List.of(
                    KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_SELECT,
                    KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1))) {
                log.add("the app has all four");
            }
        }
    }

    private final Handler mHandler = new Handler();
    private final Object mInputManagerInternal = new Object();
    private final Object mNanoBackLock = new Object();
    private boolean mNanoBackDown;
    private long mNanoBackDownMs;
    private boolean mNanoBackUsed;
    private final Runnable mNanoBackLongPress = () -> { };
    private boolean mRetroarchSelectDown;
    private boolean mNanoChordArmed;
    private int mNanoChordKeyCode;
    private boolean mNanoChordHome;
    private boolean mNanoChordUsed;
    private boolean mNanoFnHoldOwnedByNano;
    private boolean mNanoFnHoldHome;
    private long mNanoChordDownMs;
    private volatile boolean mNanoChordResetPending;
    private boolean mNanoHoldHome;
    private static final long NANO_HOLD_QUIT_MS = ThimsyDeviceKeys.FUNCTION_HOLD_MS;
    private final Runnable mNanoHoldQuit = () -> log.add("hold to quit");
    private final ThimsyHotkeyController mHotkeys = new ThimsyHotkeyController();
    private final Runnable mNanoQuitHold = () -> nanoHotkeys().onAction(ThimsyHotkeyController.QUIT);
    private final ThimsyDeviceKeys.ComboState mNanoCombo = new ThimsyDeviceKeys.ComboState();
    private final ThimsyDeviceKeys.ComboState mNanoMenuCombo = new ThimsyDeviceKeys.ComboState();
@FIELDS@
    private ThimsyHotkeyController nanoHotkeys() { return mHotkeys; }

    /** Back, and "shared_back=1" where it doubles as the function button (no function button then). */
    private static final class NanoKeys {
        final int[] back = {KeyEvent.KEYCODE_BACK};
        final int[] emergency = back;
        final boolean sharedBack = "1".equals(SystemProperties.get("shared_back", ""));
        boolean isBack(int keyCode) { return contains(back, keyCode); }
        static boolean contains(int[] a, int keyCode) {
            for (int c : a) if (c == keyCode) return true;
            return false;
        }
    }
    private NanoKeys nanoKeys() { return new NanoKeys(); }
    private volatile boolean mNanoBackHoldPending;
    private volatile long mNanoBackHoldDownMs;
    private volatile List<String> mNanoBackHoldLeft = java.util.Collections.emptyList();
    private Handler nanoBackHoldHandler() { return mHandler; }
    private void nanoBackHoldGoHome() {
        mNanoBackUsed = true;
        log.add("home");
    }
    private void nanoEmergencyHoldKey(boolean down) { }
    private boolean hasLongPressOnBackBehavior() { return false; }
@BACKHOLD@

    // What the class asks of the rest of system_server.
    private String getForegroundAppPackageName() { return SystemProperties.get("app", "").replace('_', ' '); }
    private final Set<Integer> mHeld = new HashSet<>();
    private boolean nanoOverApp(int policyFlags) { return !"1".equals(SystemProperties.get("show_overlay", "0")); }
    private boolean nanoFunctionOverApp(int policyFlags, boolean home) { return nanoOverApp(policyFlags); }
    private boolean nanoComboOverApp(int policyFlags) {
        return !"0".equals(SystemProperties.get("sys.gammaos.bindings.enabled", "")) && nanoOverApp(policyFlags);
    }
    private boolean nanoAnbernicOverApp(int policyFlags) { return nanoOverApp(policyFlags); }
    private boolean nanoKeyPhysicallyHeld(int keyCode) { return mHeld.contains(keyCode); }
    private boolean nanoAnyPhysicallyHeld(int[] keyCodes) {
        for (int code : keyCodes) if (mHeld.contains(code)) return true;
        return false;
    }
    private boolean nanoAnbernicPhysicallyHeld() {
        return mHeld.contains(nanoKeys().sharedBack ? KeyEvent.KEYCODE_BACK : KeyEvent.KEYCODE_F10);
    }
    private boolean gammaAnbernicPhysicallyHeld() { return nanoAnbernicPhysicallyHeld(); }
    private int nanoComboController(KeyEvent event) { return event.getDeviceId(); }
    private int nanoPadDeviceFor(int deviceId) { return PAD; }
    private boolean nanoDualScreenPanelOn() { return true; }
    private boolean nanoOtherPadButtonHeld(int[] combo) {
        for (int k : ThimsyDeviceKeys.comboOtherButtons(combo)) {
            if (mHeld.contains(k)) return true;
        }
        return false;
    }
    private int[] nanoCombo() {
        return ThimsyDeviceKeys.hotkeyCombo(SystemProperties.get("combo", ""), "", true);
    }
    private boolean nanoIsDiscButton(KeyEvent e) { return e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_X; }
    private boolean nanoIsButtonMapButton(KeyEvent e) { return e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_A; }
    private boolean nanoIsPositionButton(KeyEvent e, String prop, String def) {
        return e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_Y;
    }
    private void nanoInjectBack() { log.add("back"); }
    private void gammaBackReleased() { }
    private void nanoSummonQuickMenu(String why) { log.add("quick menu"); }
    private void nanoSummonApplications() { log.add("applications"); }
    private void nanoSummonButtonMap(int deviceId) { log.add("button map of " + deviceId); }
    private static void nanoToggleShader() { log.add("shader"); }
@METHODS@
    // The part of interceptKeyBeforeQueueingImpl the chords are. 1: on to the app, 0: kept from it.
    private int intercept(KeyEvent event, boolean nanoTrigger) {
        final int policyFlags = 0;
        final int keyCode = event.getKeyCode();
        final boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
        final boolean nanoChordKey = true;
        final NanoKeys nanoKeys = nanoKeys();
@HOLD@
        final boolean sharedBackKey = nanoKeys.sharedBack && nanoKeys.isBack(keyCode);
        final boolean homeFunctionKey = false;
        final boolean anbernicKey = keyCode == KeyEvent.KEYCODE_F10 || sharedBackKey;
        if (anbernicKey) {
            final boolean fresh = down && event.getEventTime() == event.getDownTime();
            mNanoFnHoldOwnedByNano = ThimsyDeviceKeys.functionHoldOwnedByNano(mNanoFnHoldOwnedByNano,
                    down, fresh, fresh && !nanoOverApp(policyFlags));
        }
@RESET@
@CHORDS@
        return nanoTrigger ? 0 : 1;
    }

    // ---- the test ----

    private final Map<Integer, Long> mDownAt = new HashMap<>();
    private static final Map<String, Integer> KEYS = new HashMap<>();
    static {
        KEYS.put("fn", KeyEvent.KEYCODE_F10);
        KEYS.put("back", KeyEvent.KEYCODE_BACK);
        KEYS.put("vol", KeyEvent.KEYCODE_VOLUME_UP);
        KEYS.put("menu2", KeyEvent.KEYCODE_UNKNOWN);   // scan code 0x100 (the KeyEvent stand-in)
        KEYS.put("start", KeyEvent.KEYCODE_BUTTON_START);
        KEYS.put("select", KeyEvent.KEYCODE_BUTTON_SELECT);
        KEYS.put("l1", KeyEvent.KEYCODE_BUTTON_L1);
        KEYS.put("r1", KeyEvent.KEYCODE_BUTTON_R1);
        KEYS.put("l2", KeyEvent.KEYCODE_BUTTON_L2);
        KEYS.put("r2", KeyEvent.KEYCODE_BUTTON_R2);
        KEYS.put("l3", KeyEvent.KEYCODE_BUTTON_THUMBL);
        KEYS.put("r3", KeyEvent.KEYCODE_BUTTON_THUMBR);
        KEYS.put("a", KeyEvent.KEYCODE_BUTTON_A);
        KEYS.put("x", KeyEvent.KEYCODE_BUTTON_X);
        KEYS.put("y", KeyEvent.KEYCODE_BUTTON_Y);
    }
    public static String nameOf(int code) {
        for (Map.Entry<String, Integer> e : KEYS.entrySet()) {
            if (e.getValue() == code) return e.getKey();
        }
        return "?" + code;
    }

    private void key(String word) {
        final boolean cancelled = word.startsWith("!");
        final boolean down = word.charAt(cancelled ? 1 : 0) == '+';
        final int code = KEYS.get(word.substring(cancelled ? 2 : 1));
        final boolean trigger = code == KeyEvent.KEYCODE_BUTTON_L2 || code == KeyEvent.KEYCODE_BUTTON_R2;
        SystemClock.now += 20;
        if (down) {
            mHeld.add(code);
            mDownAt.put(code, SystemClock.now);
        } else {
            mHeld.remove(code);
        }
        final KeyEvent e = new KeyEvent(mDownAt.get(code), SystemClock.now, down ? 0 : 1, code,
                trigger ? 9 : PAD, cancelled);
        // drop_input: the dispatcher drops the key before the policy sees it.
        if ("1".equals(SystemProperties.get("sys.gammaos.nano.drop_input", "0"))) {
            HAS.remove(code);
            IGNORES.remove(code);
            return;
        }
        if (intercept(e, trigger) != 0) {
            toApp(e, "");
        } else if (!trigger) {
            HAS.clear();
        }
        mHandler.runDue();
    }

    /** WORDS: +key, -key, !-key (a cancelled release), a number (ms go by), name=value (a property),
     *  "reset" (the app stopped), "menu" (Nano's menu comes and goes, holding the keys meanwhile). */
    static List<String> play(String words) {
        log.clear();
        HAS.clear();
        IGNORES.clear();
        SystemProperties.P.clear();
        final PhoneWindowManager p = new PhoneWindowManager();
        for (String w : words.trim().split("\\s+")) {
            if (w.matches("\\d+")) {
                for (int i = Integer.parseInt(w); i > 0; i -= 10) {
                    SystemClock.now += 10;
                    p.mHandler.runDue();
                }
            } else if (w.contains("=")) {
                final int eq = w.indexOf('=');
                SystemProperties.P.put(w.substring(0, eq), w.substring(eq + 1));
            } else if (w.equals("reset")) {
                p.mNanoChordResetPending = true;
            } else if (w.equals("menu")) {
                SystemClock.now += 500;
                SystemProperties.P.put("sys.gammaos.nano.drop_fence_ns", Long.toString(SystemClock.now * 1000000L));
            } else {
                p.key(w);
            }
        }
        p.mHandler.runDue();
        for (int code : IGNORES) {
            if (!p.mHeld.contains(code)) log.add(nameOf(code) + " stuck");
        }
        return new ArrayList<>(log);
    }

    public static void main(String[] args) throws Exception {
        for (String line : java.nio.file.Files.readAllLines(java.nio.file.Paths.get(args[0]))) {
            System.out.println(String.join(" | ", play(line)));
        }
    }
}
