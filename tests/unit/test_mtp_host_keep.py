"""MTP stopping about an hour after it came up, adb over USB going with it (test 43, 2026-12-01):
ActivityManager's freezer froze android.process.media, the process that runs com.android.mtp's
MtpServer. MtpReceiver starts MtpService with a plain startService(), which keeps the process
important for only 30 minutes after the start, and Nano's minimal boot skips the persistent apps
GammaOS counted on. UsbDeviceManager now keeps MtpService bound while a computer uses MTP or PTP
(MtpHostKeep), which holds the process well above the freezer's cutoff for the session and no
longer.

Runs MtpHostKeepCheck on the host, compiled from the files the Thimsy patch creates;
runs the code the patch adds to UsbDeviceManager's UsbHandler against small stand-ins for Context
and the rest (bind and unbind order, a failed or refused bind, MtpService's process ending, a binding
that died, a user switch); and checks where the hook sits, the bind flags, and that no wakelock
comes with it.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

USB = "frameworks/base/services/usb/java/com/android/server/usb/"
REL_JAVA = USB + "MtpHostKeep.java"
REL_UDM = USB + "UsbDeviceManager.java"
REL_CHECK = "frameworks/base/cmds/gammaos-nano/test/java/MtpHostKeepCheck.java"
REL_README = "frameworks/base/cmds/gammaos-nano/test/README.md"

# Stand-ins for the Android classes the added UsbHandler code uses, just enough to run it.
STUBS = {
    "android/content/Context.java": """
package android.content;
public abstract class Context {
    public static final int BIND_AUTO_CREATE = 0x0001;
    public static final int BIND_IMPORTANT = 0x0040;
    public static final int BIND_FOREGROUND_SERVICE = 0x04000000;
    public abstract boolean bindServiceAsUser(Intent service, ServiceConnection conn, int flags,
            android.os.Handler handler, android.os.UserHandle user);
    public abstract void unbindService(ServiceConnection conn);
}
""",
    "android/content/ServiceConnection.java": """
package android.content;
public interface ServiceConnection {
    void onServiceConnected(ComponentName name, android.os.IBinder service);
    void onServiceDisconnected(ComponentName name);
    default void onBindingDied(ComponentName name) {}
    default void onNullBinding(ComponentName name) {}
}
""",
    "android/content/ComponentName.java": """
package android.content;
public final class ComponentName {
    private final String mPackage, mClass;
    public ComponentName(String pkg, String cls) { mPackage = pkg; mClass = cls; }
    public String flattenToShortString() {
        return mPackage + "/" + (mClass.startsWith(mPackage + ".")
                ? mClass.substring(mPackage.length()) : mClass);
    }
    @Override public String toString() { return "ComponentInfo{" + mPackage + "/" + mClass + "}"; }
}
""",
    "android/content/Intent.java": """
package android.content;
public class Intent {
    private ComponentName mComponent;
    public Intent setComponent(ComponentName c) { mComponent = c; return this; }
    public ComponentName getComponent() { return mComponent; }
}
""",
    "android/os/Handler.java": "package android.os;\npublic class Handler {}\n",
    "android/os/IBinder.java": "package android.os;\npublic interface IBinder {}\n",
    "android/os/UserHandle.java": """
package android.os;
public final class UserHandle {
    public static final int USER_NULL = -10000;
    private final int mId;
    private UserHandle(int id) { mId = id; }
    public static UserHandle of(int id) { return new UserHandle(id); }
    public int getIdentifier() { return mId; }
}
""",
    "android/util/Slog.java": """
package android.util;
public final class Slog {
    public static final java.util.List<String> LINES = new java.util.ArrayList<>();
    public static int i(String tag, String msg) { LINES.add("I " + msg); return 0; }
    public static int d(String tag, String msg) { LINES.add("D " + msg); return 0; }
    public static int w(String tag, String msg) { LINES.add("W " + msg); return 0; }
    public static int w(String tag, String msg, Throwable t) { LINES.add("W " + msg); return 0; }
}
""",
    "android/hardware/usb/UsbManager.java": """
package android.hardware.usb;
public class UsbManager {
    public static final long FUNCTION_NONE = 0;
    public static final long FUNCTION_ADB = 1;
    public static final long FUNCTION_ACCESSORY = 1 << 1;
    public static final long FUNCTION_MTP = 1 << 2;
    public static final long FUNCTION_MIDI = 1 << 3;
    public static final long FUNCTION_PTP = 1 << 4;
    public static final long FUNCTION_RNDIS = 1 << 5;
}
""",
}

# The harness: UsbHandler's state and the code the patch adds to it, pasted in from the patch
# (@FIELDS@, @HOOK@, @METHODS@), then driven through a session with a fake Context.
HARNESS = """
package com.android.server.usb;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.hardware.usb.UsbManager;
import android.os.Handler;
import android.os.IBinder;
import android.os.UserHandle;
import android.util.Slog;

import java.util.ArrayList;
import java.util.List;

public final class MtpHostHarness {
    private static final String TAG = "UsbDeviceManager";
    private static final boolean DEBUG = false;
    private static int sFailures;

    private static void check(String what, Object expected, Object actual) {
        if (!String.valueOf(expected).equals(String.valueOf(actual))) {
            System.out.println("FAIL " + what + ": expected " + expected + ", got " + actual);
            sFailures++;
        }
    }

    static final class FakeContext extends Context {
        final List<String> calls = new ArrayList<>();
        final List<ServiceConnection> live = new ArrayList<>();
        ServiceConnection lastConn;
        Handler lastHandler;
        boolean answer = true;
        boolean refuse;

        @Override
        public boolean bindServiceAsUser(Intent service, ServiceConnection conn, int flags,
                Handler handler, UserHandle user) {
            calls.add("bind " + service.getComponent().flattenToShortString() + " flags=0x"
                    + Integer.toHexString(flags) + " user=" + user.getIdentifier());
            lastConn = conn;
            lastHandler = handler;
            if (refuse) {
                throw new SecurityException("Not allowed to bind to service");
            }
            if (answer) {
                live.add(conn);
            }
            return answer;
        }

        @Override
        public void unbindService(ServiceConnection conn) {
            calls.add("unbind " + (conn == lastConn ? "last" : "other"));
            if (!live.remove(conn)) {
                throw new IllegalArgumentException("Service not registered: " + conn);
            }
        }
    }

    static class UsbHandler extends Handler {
        private final Context mContext;
        protected boolean mConnected;
        protected boolean mConfigured;
        protected int mCurrentUser;

        UsbHandler(Context context) {
            mContext = context;
        }

@FIELDS@

        void update(boolean connected, boolean configured, long functions) {
            mConnected = connected;
            mConfigured = configured;
            updateUsbStateBroadcastIfNeeded(functions);
        }

        protected void updateUsbStateBroadcastIfNeeded(long functions) {
@HOOK@
        }

@METHODS@
    }

    private static String take(FakeContext c) {
        String s = String.join("; ", c.calls);
        c.calls.clear();
        return s;
    }

    private static String logs() {
        String s = String.join("; ", Slog.LINES);
        Slog.LINES.clear();
        return s;
    }

    public static void main(String[] args) {
        final long mtp = UsbManager.FUNCTION_MTP | UsbManager.FUNCTION_ADB;
        final long ptp = UsbManager.FUNCTION_PTP;
        final String bind0 = "bind com.android.mtp/.MtpService flags=0x4000001 user=0";
        FakeContext c = new FakeContext();
        UsbHandler h = new UsbHandler(c);

        // Cable in on charging functions, then MTP set: nothing until the host configures it.
        h.update(true, false, UsbManager.FUNCTION_NONE);
        h.update(true, false, mtp);
        check("before configured", "", take(c));
        // Configured: one bind, on this handler, with the log line the owner looks for.
        h.update(true, true, mtp);
        check("configured", bind0, take(c));
        check("callbacks on the handler", true, c.lastHandler == h);
        check("kept log", "I MTP host kept (MtpService bound, user 0)", logs());
        h.update(true, true, mtp);
        h.update(true, false, mtp);  // the computer suspends
        h.update(true, true, ptp);   // PTP instead
        check("no second bind in the session", "", take(c));
        // Charging only with USB debugging on (getAppliedFunctions(NONE) is ADB): released, and
        // nothing left bound.
        h.update(true, true, UsbManager.FUNCTION_ADB);
        check("charging only", "unbind last", take(c));
        check("released log", "I MTP host released", logs());
        check("nothing bound", 0, c.live.size());
        h.update(true, true, UsbManager.FUNCTION_RNDIS);
        check("RNDIS", "", take(c));
        // MTP again, then unplugged with MTP still set.
        h.update(true, true, mtp);
        h.update(false, false, mtp);
        check("replug and unplug", bind0 + "; unbind last", take(c));
        logs();

        // Charging only with USB debugging off ('usb none'): getAppliedFunctions(NONE) is
        // getChargingFunctions(), MTP alone with the data locked, and MtpReceiver still starts
        // MtpService. The binding stays (no unbind, no second bind) until the cable comes out.
        final long chargingNoAdb = UsbManager.FUNCTION_MTP;
        h.update(true, true, UsbManager.FUNCTION_MTP);
        h.update(true, true, chargingNoAdb);
        h.update(true, false, chargingNoAdb);
        h.update(true, true, chargingNoAdb);
        check("charging only, USB debugging off", bind0, take(c));
        check("still bound", 1, c.live.size());
        h.update(false, false, chargingNoAdb);
        check("cable out after charging only", "unbind last", take(c));
        logs();

        // Ten plug cycles leave nothing bound.
        for (int i = 0; i < 10; i++) {
            h.update(true, true, mtp);
            h.update(false, false, UsbManager.FUNCTION_NONE);
        }
        check("ten cycles", 0, c.live.size());
        take(c);
        logs();

        // A user switch while bound: unbind, then bind as the new user.
        h.update(true, true, mtp);
        h.mCurrentUser = 10;
        h.update(true, true, mtp);
        check("user switch", bind0 + "; unbind last; "
                + "bind com.android.mtp/.MtpService flags=0x4000001 user=10", take(c));
        h.mCurrentUser = 0;
        h.update(false, false, UsbManager.FUNCTION_NONE);
        take(c);
        logs();

        // Photo Transfer alone, from the plug-in on.
        h.update(true, true, ptp);
        check("PTP only", bind0, take(c));
        // MtpService's process ends (a crash, or memory running out while the Cube sleeps) and Android
        // starts it again for the binding: that is kept, or the new process would be frozen later on.
        c.lastConn.onServiceConnected(null, null);
        c.lastConn.onServiceDisconnected(null);
        c.lastConn.onServiceConnected(null, null);
        c.lastConn.onNullBinding(null);
        h.update(true, true, ptp);
        check("process ended and came back", "", take(c));
        check("still bound after it", 1, c.live.size());
        h.update(false, false, ptp);
        check("unplugged after it", "unbind last", take(c));
        logs();

        // The binding died (package replaced): dropped, and bound again while MTP is up.
        h.update(true, true, mtp);
        ServiceConnection first = c.lastConn;
        take(c);
        logs();
        first.onBindingDied(null);
        check("binding died", "unbind last; " + bind0, take(c));
        check("a new connection", true, c.lastConn != first);
        check("one binding after it", 1, c.live.size());
        // A late callback from the old connection does nothing.
        first.onBindingDied(null);
        check("stale died callback", "", take(c));
        // Died after the session ended: nothing to bind.
        ServiceConnection second = c.lastConn;
        h.update(false, false, UsbManager.FUNCTION_NONE);
        take(c);
        second.onBindingDied(null);
        check("died after the session", "", take(c));
        logs();

        // No com.android.mtp on the image: the bind fails, is undone, logged once per session,
        // and tried again in the next session.
        c.answer = false;
        h.update(true, true, mtp);
        check("failed bind", bind0 + "; unbind last", take(c));
        check("failed log", "W MTP host bind failed (com.android.mtp/.MtpService, user 0)", logs());
        h.update(true, true, mtp);
        h.update(true, false, mtp);
        h.update(true, true, mtp);
        check("no retry in the session", "", take(c));
        check("no second failure logged", "", logs());
        h.update(false, false, mtp);
        h.update(true, true, mtp);
        check("next session tries again", bind0 + "; unbind last", take(c));
        c.answer = true;
        h.update(false, false, mtp);
        h.update(true, true, mtp);
        check("works again", bind0, take(c));
        check("bound", 1, c.live.size());
        h.update(false, false, mtp);
        take(c);
        logs();

        // Android refuses the bind with an exception, which would restart the system if it got out:
        // treated as a failed bind.
        c.refuse = true;
        h.update(true, true, mtp);
        check("refused bind", bind0 + "; unbind last", take(c));
        check("refused log", "W MTP host bind refused; "
                + "W MTP host bind failed (com.android.mtp/.MtpService, user 0)", logs());
        h.update(true, true, mtp);
        check("no retry after a refusal", "", take(c));
        c.refuse = false;
        h.update(false, false, mtp);
        h.update(true, true, mtp);
        check("bound after a refusal", bind0, take(c));
        check("one binding", 1, c.live.size());

        if (sFailures > 0) {
            System.out.println("MtpHostHarness: " + sFailures + " failed");
            System.exit(1);
        }
        System.out.println("MtpHostHarness: all passed");
    }
}
"""


def hunks(section_lines):
    """[(header, [lines])] for each @@ hunk of a section."""
    out = []
    for line in section_lines:
        if line.startswith("@@ "):
            out.append((line, []))
        elif out:
            out[-1][1].append(line)
    return out


def added_block(section_lines, marker):
    """The added text of the one hunk whose added lines contain MARKER."""
    found = []
    for _header, lines in hunks(section_lines):
        text = "\n".join(l[1:] for l in lines if l.startswith("+"))
        if marker in text:
            found.append(text)
    assert len(found) == 1, (marker, len(found))
    return found[0]


class MtpHostKeep(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.sections = monaudio.sections(cls.patch)
        cls.udm = cls.sections.get(REL_UDM)

    def compile_and_run(self, sources, main):
        tools = monaudio.java_tools()
        if not tools:
            self.skipTest("javac isn't on PATH or in the AOSP tree's prebuilts")
        javac, java = tools
        work = tempfile.mkdtemp(prefix="thimsy-mtphostkeep-")
        try:
            paths = []
            for rel, text in sources.items():
                paths.append(os.path.join(work, "src", rel))
                os.makedirs(os.path.dirname(paths[-1]), exist_ok=True)
                with open(paths[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes]
                                   + paths, timeout=300))
            return self.assertOk(util.run([java, "-cp", classes, main]))
        finally:
            util.rmtree(work)

    def test_check_passes(self):
        sources = {}
        for rel in (REL_JAVA, REL_CHECK):
            text = arrangement.new_file(self.patch, rel)
            self.assertIsNotNone(text, f"the patch doesn't create {rel}")
            sources[os.path.basename(rel)] = text
        proc = self.compile_and_run(sources, "com.android.server.usb.MtpHostKeepCheck")
        self.assertIn("MtpHostKeepCheck: all passed", proc.stdout)

    def test_the_handler_code_runs(self):
        self.assertIsNotNone(self.udm, "the patch doesn't change UsbDeviceManager.java")
        harness = (HARNESS
                   .replace("@FIELDS@", added_block(self.udm, "static final ComponentName MTP_SERVICE"))
                   .replace("@HOOK@", added_block(self.udm, "updateMtpHostKeep(mConnected"))
                   .replace("@METHODS@", added_block(self.udm, "private void updateMtpHostKeep(")))
        sources = dict(STUBS)
        sources["MtpHostHarness.java"] = harness
        sources["MtpHostKeep.java"] = arrangement.new_file(self.patch, REL_JAVA)
        proc = self.compile_and_run(sources, "com.android.server.usb.MtpHostHarness")
        self.assertIn("MtpHostHarness: all passed", proc.stdout)

    def test_pure(self):
        java = arrangement.new_file(self.patch, REL_JAVA)
        self.assertIsNotNone(java)
        # Nothing from Android, so the check runs on the host.
        self.assertNotRegex(java, r"(?m)^import ")
        self.assertIn("final class MtpHostKeep {", java)

    def test_the_hook_comes_first(self):
        # The first statement of updateUsbStateBroadcastIfNeeded, so it runs before the broadcast's
        # "no change" return and on every caller (state updates, port changes, boot, functions set).
        for header, lines in hunks(self.udm):
            plus = [i for i, l in enumerate(lines) if l.startswith("+") and "updateMtpHostKeep(mConnected" in l]
            if not plus:
                continue
            before = [l for l in lines[:plus[0]] if not l.startswith("+")]
            self.assertEqual(before[-1], "         protected void updateUsbStateBroadcastIfNeeded(long functions) {")
            break
        else:
            self.fail("no hook in UsbDeviceManager")
        added = monaudio.added(self.udm)
        self.assertIn("updateMtpHostKeep(mConnected, mConfigured,\n"
                      "                    (functions & (UsbManager.FUNCTION_MTP | UsbManager.FUNCTION_PTP)) != 0);",
                      added)

    def test_the_binding(self):
        added = monaudio.added(self.udm)
        self.assertIn('new ComponentName("com.android.mtp", "com.android.mtp.MtpService");', added)
        m = re.search(r"static final int MTP_HOST_BIND_FLAGS =\s*([^;]*);", added)
        self.assertIsNotNone(m)
        self.assertEqual(re.sub(r"\s+", " ", m.group(1)),
                         "Context.BIND_AUTO_CREATE | Context.BIND_FOREGROUND_SERVICE")
        code = "\n".join(l for l in added.split("\n") if not l.strip().startswith(("*", "/*", "//")))
        for flag in ("BIND_WAIVE_PRIORITY", "BIND_ALLOW_OOM_MANAGEMENT", "BIND_NOT_VISIBLE",
                     "BIND_IMPORTANT", "BIND_NOT_FOREGROUND"):
            self.assertNotIn(flag, code)
        # As the current user, with callbacks on the handler's looper (no locks needed).
        self.assertIn("MTP_HOST_BIND_FLAGS, this, UserHandle.of(user));", added)
        # A failed bind is undone and remembered for the session.
        self.assertRegex(added, r"if \(!bound\) \{[^}]*unbindMtpHost\(conn\);[^}]*mMtpHostFailedUser = user;")

    def test_no_wakelock_and_nothing_else_changed(self):
        added = monaudio.added(self.udm)
        # Owner rule fix-mtp-2: a cable left in must still let the Cube sleep.
        self.assertNotRegex(added, r"WakeLock|newWakeLock|PowerManager")
        self.assertNotRegex(arrangement.new_file(self.patch, REL_JAVA), r"WakeLock|PowerManager")
        # Additions only: AOSP's own lines in UsbDeviceManager stay as they are.
        self.assertEqual([l for l in self.udm if l.startswith("-") and not l.startswith("---")], [])
        self.assertEqual(len(hunks(self.udm)), 5)

    def test_readme_has_the_command(self):
        readme = monaudio.added(self.sections[REL_README])
        self.assertIn("com.android.server.usb.MtpHostKeepCheck", readme)
        self.assertIn("tests/unit/test_mtp_host_keep.py", readme)
        self.assertTrue(re.search(r"MtpHostKeep\.java \\\n", readme))
