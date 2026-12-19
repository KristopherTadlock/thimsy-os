"""The owner's Cube on 2026-12-16 (dock53): three faults from one unplug while asleep, and the wiring of their fixes.

A. The screen stayed dark after the monitor was pulled while the Cube slept (it was the main screen). The vendor
   composer never reported the unplug and dockghost52's removal waited 20 s (its confirm wait restarts after each
   sleep), so a power-button wake inside that window turned on only the gone monitor. Now LocalDisplayAdapter hears
   the USB-C port's detach from UsbManager (ACTION_USB_PORT_CHANGED, read off the display lock) and removes the
   monitor DETACH_MS later; and a monitor asked to go from off to on is removed instead when the port reads
   detached (the wake gate), so the wake lights the panel.
B. The 1440p monitor started at 1080p: the composer gives no DeviceProductInfo, so Auto's native step and the
   per-model memory were skipped. Now the EDID gives the native size and the key (GammaosEdid.forMonitor, .key).
C. A kernel panic 13 minutes later, when a game opened DisplayPort audio on the powered-down controller: the
   monitor's audio device had stayed registered on stale kernel evidence. Now the evidence does not stand for a
   monitor removed as gone (GammaosMonitorAudio.present); the kernel side is scripts/sprd_drm.py fix G
   (test_sprd_drm_dpgone.py).

The decisions run on the host (GammaosDockGhostCheck, GammaosScreenArrangementCheck, GammaosMonitorAudioCheck); this
file compiles and runs the audio check and pins the wiring a host build cannot run. Linux: TODO.md has the
follow-ups (no monitor-as-main there).
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_dockghost52 as ghost52
from tests.unit import test_dual_screen as dual
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

REL_ADAPTER = ghost52.REL_ADAPTER
REL_GHOST = ghost52.REL_GHOST
REL_EDID = arrangement.REL_DISPLAY + "/GammaosEdid.java"
REL_DMS = arrangement.REL_DISPLAY + "/DisplayManagerService.java"
REL_AUDIO = "frameworks/base/services/core/java/com/android/server/audio/"
REL_BROKER = REL_AUDIO + "AudioDeviceBroker.java"
REL_MONAUDIO = REL_AUDIO + "GammaosMonitorAudio.java"
REL_AUDIO_CHECK = dual.NANO + "test/java/GammaosMonitorAudioCheck.java"
method = ghost52.method


class DockWake53(dual.Sections):
    def test_the_port_is_watched_from_the_first_monitor_and_read_off_the_display_lock(self):
        ad = self.left(REL_ADAPTER)
        connected = method(ad, "    private void gammaosDockConnectedLocked(LocalDisplayDevice device) {")
        self.assertRegex(connected, r"mGammaosDockWatches\.put\(id, new GammaosDockGhost\.Watch\(\)\);\n\s*"
                                    r"gammaosWatchUsbLocked\(\);")
        watch = method(ad, "    private void gammaosWatchUsbLocked() {")
        self.assertIn("if (mGammaosUsbWatched) return;", watch)
        self.assertIn("getHandler().post(() -> {", watch)
        self.assertIn("android.hardware.usb.UsbManager.ACTION_USB_PORT_CHANGED", watch)
        self.assertIn("null, getHandler(), Context.RECEIVER_EXPORTED);", watch)
        # A failed registration (too early in boot: a monitor attached at boot is added before
        # ActivityManagerService is published) is tried again later, by itself (review53).
        self.assertIn("mGammaosUsbWatched = false;", watch)
        self.assertIn("getHandler().postDelayed(mGammaosUsbWatchRetry, delay);", watch)
        self.assertIn("mGammaosUsbWatchTries = 0;", watch)
        retry = ad[ad.index("    private final Runnable mGammaosUsbWatchRetry = () -> {"):]
        retry = retry[:retry.index("};") + 2]
        self.assertIn("if (mGammaosDockWatches.size() > 0) gammaosWatchUsbLocked();", retry)
        read = method(ad, "    private Boolean gammaosReadPorts() {")
        self.assertIn("usb.getPorts()", read)
        self.assertIn("status.isConnected()", read)
        self.assertIn("GammaosDockGhost.portState(ports, connected)", read)
        self.assertNotIn("synchronized", read)
        # The ports are read before the display lock is taken, in both the change and the check.
        for sig in ("    private void gammaosUsbPortChanged() {", "    private void gammaosDetachCheck() {"):
            body = method(ad, sig)
            self.assertLess(body.index("gammaosReadPorts()"), body.index("synchronized (getSyncRoot())"), sig)

    def test_a_detach_removes_the_monitor_after_detach_ms(self):
        ad = self.left(REL_ADAPTER)
        changed = method(ad, "    private void gammaosUsbPortChanged() {")
        self.assertIn("GammaosDockGhost.detachCheckWanted(before, connected)", changed)
        self.assertIn("getHandler().postDelayed(mGammaosDetachCheck, GammaosDockGhost.DETACH_MS);", changed)
        check = method(ad, "    private void gammaosDetachCheck() {")
        self.assertIn("watch.detach(connected, device != null) == GammaosDockGhost.Action.REMOVE", check)
        self.assertIn("gammaosDockRemoveLocked(id, device, watch,", check)

    def test_the_wake_gate_comes_before_the_state_change(self):
        ad = self.left(REL_ADAPTER)
        request = ad[ad.index("// GammaOS (dock53): a monitor whose dock went while it was off is removed at the"):]
        request = request[:request.index("final boolean stateChanged = (mState != state);")]
        self.assertIn("if (mState == Display.STATE_OFF && state != Display.STATE_OFF\n"
                      "                    && gammaosDockGoneAtWakeLocked(this)) {\n"
                      "                return null;", request)
        self.assertIn("mGammaosOffSinceMs = SystemClock.elapsedRealtime();", request)
        gate = method(ad, "    private boolean gammaosDockGoneAtWakeLocked(LocalDisplayDevice device) {")
        self.assertIn("final Boolean port = mGammaosPortConnected;", gate)
        self.assertIn("watch.wake(reading, now, device.mGammaosOffSinceMs, port, true)", gate)
        # No USB call under the display lock: the gate uses the state kept from the last port change.
        self.assertNotIn("gammaosReadPorts", gate)
        self.assertNotIn("getPorts", gate)

    def test_the_wake_gate_removal_is_posted_not_done_in_a_display_walk(self):
        """Review dock53: the gate runs inside DisplayManagerService's walks over the logical displays
        (gammaosWithMirrorsLocked for a mirroring monitor; LogicalDisplayMapper's event loop through
        updateLogicalDisplayState). A removal there deleted a logical display under the walk (an
        ArrayIndexOutOfBoundsException in system_server). The removal is posted, re-checked when it runs,
        and the mirror walk collects first and updates after."""
        ad = self.left(REL_ADAPTER)
        gate = method(ad, "    private boolean gammaosDockGoneAtWakeLocked(LocalDisplayDevice device) {")
        posted = gate[gate.index("getHandler().post(() -> {"):]
        self.assertNotIn("gammaosDockRemoveLocked", gate[:gate.index("getHandler().post(() -> {")])
        self.assertIn("synchronized (getSyncRoot()) {", posted)
        self.assertLess(posted.index("if (mGammaosDockWatches.get(id) != watch || mDevices.get(id) != device\n"
                                     "                            || watch.removed) {"),
                        posted.index("gammaosDockRemoveLocked(id, device, watch, why);"))
        self.assertIn("if (!watch.wakeRemovalPosted) {", gate)
        self.assertIn("watch.wakeRemovalPosted = false;", posted)
        self.assertIn("boolean wakeRemovalPosted;", self.left(REL_GHOST))
        dms = self.left(REL_DMS)
        mirrors = method(dms, "    private Runnable gammaosWithMirrorsLocked(Runnable display0) {")
        walk = mirrors[mirrors.index("mLogicalDisplayMapper.forEachLocked("):]
        walk = walk[:walk.index("}, /* includeDisabled= */ true);")]
        self.assertNotIn("updateDisplayStateLocked", walk)
        self.assertIn("mirrors.add(display.getPrimaryDisplayDeviceLocked());", walk)
        after = mirrors[mirrors.index("}, /* includeDisabled= */ true);"):]
        self.assertIn("for (DisplayDevice device : mirrors) {", after)
        self.assertIn("mLogicalDisplayMapper.getDisplayLocked(device) == null) continue;", after)
        self.assertIn("updateDisplayStateLocked(device);", after)

    def test_the_port_counts_only_once_seen_attached_with_the_monitor(self):
        """Review dock53: a cable whose USB HAL never reports the port attached while DisplayPort works must
        not lose its monitor at the first port read or at every wake (GammaosDockGhost.Watch.portSeen)."""
        ad = self.left(REL_ADAPTER)
        changed = method(ad, "    private void gammaosUsbPortChanged() {")
        self.assertLess(changed.index(".port(connected,"), changed.index("detachCheckWanted(before, connected)"))
        self.assertIn("watched |= w.altSeen && w.portSeen", changed)
        check = method(ad, "    private void gammaosDetachCheck() {")
        self.assertLess(check.index("watch.port(connected, device != null);"), check.index("watch.detach("))
        dock = method(ad, "    private void gammaosDockCheckLocked() {")
        self.assertIn("watch.port(mGammaosPortConnected, device != null);", dock)

    def test_auto_never_starts_above_1080p_from_the_edid_alone(self):
        """Review dock53 (blocker): 1440p on the EDID1440 timing failed on the owner's Cube; from the EDID
        alone Auto keeps 1080p first until the owner opts in (GammaosEdid.EDID_NATIVE_PROP), read at a
        display change, never per frame. The listed native size and the key stay."""
        ad = self.left(REL_ADAPTER)
        props = ad[ad.index("        public boolean updateDisplayPropertiesLocked("):]
        props = props[:props.index("changed |= updateDisplayModesLocked(")]
        self.assertIn("final int[] autoNative = GammaosEdid.autoNative(nativeSize,\n"
                      "                    staticInfo.deviceProductInfo != null,\n"
                      "                    SystemProperties.getBoolean(GammaosEdid.EDID_NATIVE_PROP, false));", props)
        self.assertIn("mGammaosAutoNative = autoNative;", props)
        self.assertIn("return mGammaosNoNative ? null : mGammaosAutoNative;", ad)
        # "list" still shows the EDID's native size (gammaosMonitorNativeLocked, not the Auto one).
        self.assertIn("((LocalDisplayDevice) device).gammaosNativeSizeLocked() : null;", ad)
        edid = self.left(REL_EDID)
        self.assertIn('static final String EDID_NATIVE_PROP = "persist.sys.gammaos.monitor.edidnative";', edid)
        self.assertIn("EDID_NATIVE_PROP", util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True))

    def test_the_edid_gives_the_native_size_and_the_key_without_product_info(self):
        ad = self.left(REL_ADAPTER)
        props = ad[ad.index("final boolean keepEdid = mGammaosListsMonitorModes && GammaosEdid.keepFirst("):]
        props = props[:props.index("changed |= updateDisplayModesLocked(")]
        self.assertIn("gammaosMonitorEdid(\n                    staticInfo.deviceProductInfo, dynamicInfo.supportedDisplayModes)",
                      props)
        self.assertIn("mGammaosListsMonitorModes && !keepEdid ? gammaosMonitorEdid(", props)
        self.assertIn(": edid == null || staticInfo.deviceProductInfo != null ? null : edid.key();", props)
        self.assertIn("final String edidKey = keepEdid ? mGammaosEdidKey", props)
        self.assertIn("mGammaosEdidKey = edidKey;", props)
        pick = method(ad, "    private static GammaosEdid gammaosMonitorEdid(")
        self.assertIn("GammaosEdid.forMonitor(edid,", pick)
        self.assertNotIn("if (product == null) return null;", ad)
        dms = self.left(REL_DMS)
        key = dms[dms.index("    private static String gammaosMonitorKey(DisplayDevice device) {"):]
        key = key[:key.index("\n    }\n")]
        self.assertIn("if (product == null) return LocalDisplayAdapter.gammaosMonitorEdidKeyLocked(device);", key)
        edid = self.left(REL_EDID)
        self.assertIn("return GammaosScreenArrangement.monitorKey(pnpId, Integer.toString(productId), modelYear,", edid)

    def test_audio_drops_a_monitor_removed_as_gone(self):
        broker = self.left(REL_BROKER)
        evidence = method(broker, "    private boolean hasUnisocHdmiAudioEvidence() {")
        self.assertIn("SystemProperties.get(GammaosMonitorAudio.GHOST_PROP, \"\")", evidence)
        self.assertIn("GammaosMonitorAudio.present(kernel, ghost)", evidence)
        # Its toggle still goes through the Audio Output setting, and runs at the removal (a display event).
        self.assertIn("gammaMonitorAudio(hasUnisocHdmiAudioEvidence());", broker)
        self.assertIn("public void onDisplayRemoved(int displayId){ sendMsgNoDelay(MSG_TOGGLE_HDMI, SENDMSG_QUEUE); }",
                      broker)
        ghost = self.left(REL_GHOST)
        self.assertEqual(monaudio.java_constant(self.left(REL_MONAUDIO), "GHOST_PROP"),
                         monaudio.java_constant(ghost, "GHOST_PROP"))

    def test_audio_check_passes(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        work = tempfile.mkdtemp(prefix="thimsy-dockwake53-")
        try:
            sources = []
            for rel in (REL_MONAUDIO, REL_AUDIO_CHECK):
                sources.append(os.path.join(work, os.path.basename(rel)))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(self.left(rel))
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes] + sources, timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "com.android.server.audio.GammaosMonitorAudioCheck"]))
            self.assertIn("all passed", proc.stdout)
            self.assertIn("present(", self.left(REL_AUDIO_CHECK))
        finally:
            util.rmtree(work)

    def test_docs_and_records(self):
        decisions = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("dock53", decisions)
        self.assertRegex(todo, r"dock53[^\n]*\n(?:[^\n]*\n)*?[^\n]*unplug[^\n]*asleep")
        self.assertRegex(todo, re.compile(r"Linux.*dock53|dock53.*Linux", re.S))
