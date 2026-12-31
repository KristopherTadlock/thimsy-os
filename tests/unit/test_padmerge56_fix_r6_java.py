"""padmerge56 round 6 fixes, Java framework (PhoneWindowManager).

R2B-1: the RetroArch Back Button Override (Back held + another key = Select + that key) is player 1's,
like every other chord. PhoneWindowManager has no host build, so the override's condition, the player test and
the Back release are lifted from the patch as they ship, compiled with the real ThimsyDeviceKeys against small
stand-ins for the Android classes, and run. The rest of the override (its body and the sendevent helpers) is
the AOSP base's own code, which the patch does not carry: the harness has a copy.
"""
import pathlib
import re
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.padmerge56_tier import slow_tier

ROOT = pathlib.Path(__file__).resolve().parents[2]
POLICY = "frameworks/base/services/core/java/com/android/server/policy/"

# Lifted from PhoneWindowManager into the harness, by the declaration each starts with.
PWM_METHODS = (
    "private ThimsyDeviceKeys.PlayerOneSnapshot nanoPlayerOneSnapshot()",
    "private ThimsyDeviceKeys.PlayerOneSnapshot nanoBuildPlayerOneSnapshot(long now)",
    "private ThimsyDeviceKeys.Device nanoKeyDevice(boolean gammapadRunning, InputDevice dev)",
    "private boolean nanoPlayerOneKey(KeyEvent event)",
    "private void gammaBackReleased()",
)
# The override's condition: the patch's line, or the base's own when the patch leaves it alone.
OVERRIDE_CONDITION = re.compile(r"\n +if \((keyCode != KeyEvent\.KEYCODE_BACK && mBackPressed\b[^\n]*)\) \{\n"
                                r" +// With BACK physically down, synthesize a single SELECT-down")
BASE_CONDITION = "keyCode != KeyEvent.KEYCODE_BACK && mBackPressed"

BACK_SELECT_HARNESS = r"""
package com.android.server.policy;
import java.util.*;
import java.util.concurrent.atomic.AtomicInteger;
public class BackSelectCheck {
    static final String TAG = "t";
    static final Map<String, String> props = new HashMap<>();
    static final List<String> sent = new ArrayList<>();
    static long clock = 10000;
    static final class SystemProperties {
        static String get(String k, String d) { return props.getOrDefault(k, d); }
        static int getInt(String k, int d) { return Integer.parseInt(props.getOrDefault(k, "" + d)); }
    }
    static final class SystemClock { static long uptimeMillis() { return clock; } }
    static final class Slog { static void w(String t, String m) {} }
    static final class KeyEvent {
        static final int KEYCODE_BACK = 4, KEYCODE_BUTTON_R1 = 103, KEYCODE_BUTTON_THUMBL = 106,
                KEYCODE_BUTTON_THUMBR = 107;
        final int device;
        KeyEvent(int device) { this.device = device; }
        int getDeviceId() { return device; }
    }
    static final class InputDevice {
        static final int SOURCE_GAMEPAD = 0x401;
        final String name; final int vendor, product, sources, number; final boolean external;
        InputDevice(String n, int v, int p, int s, int c, boolean e) {
            name = n; vendor = v; product = p; sources = s; number = c; external = e;
        }
        String getName() { return name; }
        int getVendorId() { return vendor; }
        int getProductId() { return product; }
        int getSources() { return sources; }
        int getControllerNumber() { return number; }
        boolean isExternal() { return external; }
        boolean supportsSource(int s) { return (sources & s) == s; }
        boolean[] hasKeys(int... keys) { return new boolean[] { true, true }; }   // with stick clicks
    }
    static final class InputManager {
        final TreeMap<Integer, InputDevice> devices = new TreeMap<>();
        int[] getInputDeviceIds() { return devices.keySet().stream().mapToInt(i -> i).toArray(); }
        InputDevice getInputDevice(int id) { return devices.get(id); }
    }
    static final long NANO_PLAYER_ONE_MAX_AGE_MS = 1000;
    final InputManager mInputManager = new InputManager();
    volatile ThimsyDeviceKeys.PlayerOneSnapshot mNanoPlayerOne;
    final AtomicInteger mNanoSlotWarned = new AtomicInteger();
    final ThimsyDeviceKeys.FirstPad mNanoFirstPad = new ThimsyDeviceKeys.FirstPad();
    boolean mBackPressed, mBackLongPressActivated, mBackBrightnessMode, mRetroarchBlockOverride;
    boolean mRetroarchSelectDown;
    String mRetroarchSelectDevicePath;
    volatile boolean mNanoPadNoSticks;
    int mBackDeviceId = -1, mRetroarchComboDeviceId = -1;
    String foreground = "com.retroarch.aarch64";
    String getForegroundAppPackageName() { return foreground; }
    String getDevicePathForDeviceId(int id) {
        return mInputManager.devices.containsKey(id) ? "/dev/input/event" + id : null;
    }

    void overrideBlock(int keyCode, KeyEvent event) {
        if (SystemProperties.getInt("persist.gammaos.retroarchoverride.backbutton", 0) == 1) {
            String fgApp = getForegroundAppPackageName();
            if (fgApp != null && fgApp.toLowerCase().contains("retroarch")) {
                if (@CONDITION@) {
                    if (!mRetroarchSelectDown) {
                    if (event.getDeviceId() != mBackDeviceId) {
                        mRetroarchComboDeviceId = event.getDeviceId();
                    }
                    int targetDeviceId = (mRetroarchComboDeviceId != -1) ? mRetroarchComboDeviceId : mBackDeviceId;
                    String devicePath = getDevicePathForDeviceId(targetDeviceId);
                    sendBtnSelectDown(devicePath);
                    }
                }
            }
        }
    }
    void sendBtnSelectDown(String devicePath) {
        if (devicePath == null) return;
        if (mRetroarchSelectDown && devicePath.equals(mRetroarchSelectDevicePath)) return;
        sent.add(devicePath + " 314 1");
        mRetroarchSelectDown = true;
        mRetroarchSelectDevicePath = devicePath;
    }
    void sendBtnSelectUp(String devicePath) {
        if (devicePath != null) sent.add(devicePath + " 314 0");
    }
@METHODS@

    static final int PAD = 0x01000611;   // SOURCE_GAMEPAD | SOURCE_JOYSTICK | SOURCE_DPAD
    static final int GPIO = 1, P1 = 11, P2 = 12, RAW = 20;
    static int fails = 0;
    static void check(boolean cond, String what) {
        if (!cond) { System.out.println("FAIL " + what + " " + sent); fails++; }
    }
    static BackSelectCheck policy(boolean gammapad) {
        props.clear();
        sent.clear();
        props.put("persist.gammaos.retroarchoverride.backbutton", "1");
        props.put("init.svc.gammapad", gammapad ? "running" : "stopped");
        final BackSelectCheck p = new BackSelectCheck();
        p.mInputManager.devices.put(GPIO, new InputDevice("gpio-keys", 1, 1, 0x101, 0, false));
        if (gammapad) {
            p.mInputManager.devices.put(P1, new InputDevice("Thimsy Player 1", 0x045e, 0x0b13, PAD, 1, true));
            p.mInputManager.devices.put(P2, new InputDevice("Thimsy Player 2", 0x045e, 0x0b13, PAD, 2, true));
        } else {
            p.mInputManager.devices.put(RAW, new InputDevice("Some Pad", 0x1234, 0x5678, PAD, 1, true));
        }
        return p;
    }
    void key(int device) { overrideBlock(KeyEvent.KEYCODE_BUTTON_R1, new KeyEvent(device)); }

    public static void main(String[] a) {
        // Player 1 holds Back on the pad. backDevice -1 is the state while Back is held back over an
        // app: interceptKeyBeforeQueueing set mBackPressed, and the dispatcher never saw the key.
        for (int backDevice : new int[] { P1, GPIO, -1 }) {
            final BackSelectCheck p = policy(true);
            p.mBackPressed = true;
            p.mBackDeviceId = backDevice;
            p.key(P2);
            p.key(P2);
            check(sent.isEmpty(), "player 2's key sends no Select, Back on " + backDevice);
            check(!p.mRetroarchSelectDown, "player 2's key leaves the combo unused");
            check(p.mRetroarchComboDeviceId == -1, "player 2's pad is not the combo device");
            p.key(P1);
            p.key(P1);
            p.key(P2);
            check(sent.equals(List.of("/dev/input/event11 314 1")),
                    "player 1's key still sends one Select, on player 1's pad, Back on " + backDevice);
            sent.clear();
            p.gammaBackReleased();
            check(sent.equals(List.of("/dev/input/event11 314 0")), "Select goes up with Back");
            check(!p.mRetroarchSelectDown && !p.mBackPressed, "released");
        }
        // Not held, or not RetroArch: nothing, for either player.
        BackSelectCheck p = policy(true);
        p.key(P1);
        p.key(P2);
        p.mBackPressed = true;
        p.foreground = "org.example.game";
        p.key(P1);
        check(sent.isEmpty(), "only while Back is held in RetroArch");
        // Controller Enable Off with no built-in pad to tell player 1 by: any controller's key is the combo.
        p = policy(false);
        p.mBackPressed = true;
        p.mBackDeviceId = GPIO;
        p.key(RAW);
        check(sent.equals(List.of("/dev/input/event20 314 1")), "gammapad off: every controller");
        // Beside a handheld's own pad only the first controller is player 1's.
        for (int key : new int[] { RAW, RAW + 1 }) {
            p = policy(false);
            p.mInputManager.devices.put(P1, new InputDevice("retrogame_joypad", 0x484b, 0x1101, PAD, 1, false));
            p.mInputManager.devices.put(RAW, new InputDevice("Some Pad", 0x1234, 0x5678, PAD, 2, true));
            p.mInputManager.devices.put(RAW + 1, new InputDevice("Another Pad", 0x1234, 0x9abc, PAD, 3, true));
            p.mBackPressed = true;
            p.key(key);
            check(sent.isEmpty() == (key != RAW), "gammapad off, a handheld: controller " + key);
        }
        System.out.println(fails + " failed");
        if (fails != 0) System.exit(1);
    }
}
"""


def method(text, signature):
    """The method of TEXT declared by SIGNATURE, whole, to its closing line."""
    return arrangement.block(text, "    " + signature + " {", "\n    }\n") + "\n    }\n"


@slow_tier
class RetroArchBackOverride(util.TestCase):
    """R2B-1: with player 1 holding Back, player 2's buttons are only player 2's buttons."""

    def test_only_player_one_makes_the_select_chord(self):
        from tests.unit.test_padmerge56_phase4 import ORG_JSON_STUBS
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac/java (set JAVA_HOME)")
        patch = util.thimsy_patch(text=True)
        pwm = arrangement.section_post(patch, POLICY + "PhoneWindowManager.java")
        keys = arrangement.new_file(patch, POLICY + "ThimsyDeviceKeys.java")
        self.assertIsNotNone(pwm)
        self.assertIsNotNone(keys)
        condition = OVERRIDE_CONDITION.search(pwm)
        harness = (BACK_SELECT_HARNESS
                   .replace("@CONDITION@", condition.group(1) if condition else BASE_CONDITION)
                   .replace("@METHODS@", "\n".join(method(pwm, m) for m in PWM_METHODS)))
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-r6-"))
        try:
            src = work / "src"
            for rel, text in ORG_JSON_STUBS.items():
                path = src / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text)
            policy = src / "com/android/server/policy"
            policy.mkdir(parents=True)
            (policy / "ThimsyDeviceKeys.java").write_text(keys, encoding="utf-8")
            (policy / "BackSelectCheck.java").write_text(harness, encoding="utf-8")
            classes = work / "classes"
            classes.mkdir()
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", str(classes)]
                                   + [str(p) for p in src.rglob("*.java")], timeout=300))
            proc = self.assertOk(util.run([java, "-cp", str(classes),
                                           "com.android.server.policy.BackSelectCheck"]))
            self.assertIn("0 failed", proc.stdout)
        finally:
            util.rmtree(str(work))
