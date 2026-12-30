"""padmerge56 review fixes, gammapad cluster (findings NB1, NM1-NM5, Nm1, Nm2, Nm6, Nm7).

The behaviour that can run on the host runs there: PadSlots_test.cpp (the gate rule, the merger, axis owners,
the slots file's atomic write and trusted read, the gate decision) through test_padmerge56, and
SlotTransformer_test.cpp (one transformer per member: the slot's rules through the real InputTransformer)
through test_gammapad. What cannot run here is GamepadManager itself (it needs /dev/input, uinput and
epoll), so these tests read its postimage from the patch and hold the wiring the fixes put there: each one
names the finding and fails when the old shape comes back. They read function bodies, not prose.
These are WIRING tests only: they prove a statement is there, and in what order, never that it is reachable or
that a lock is held (player_slots_plan.md section 20 says so); the behaviour lives in the two host programs above.
"""
import pathlib
import re

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.padmerge56_tier import slow_tier

GP = "frameworks/native/services/gammapad"
MANAGER = f"{GP}/GamepadManager.cpp"
NANO = "frameworks/base/cmds/gammaos-nano"
ROOT = pathlib.Path(__file__).resolve().parents[2]


def code_only(text):
    """C++ text without comments and string/char literals: what a scan for a keyword must see."""
    return re.sub(r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", " ", text, flags=re.S)


@slow_tier
class Wiring(dual.Sections):
    """The patch's section of a file that exists in AOSP holds only the hunks, so a function that was changed
    in place is whole only in the file as shipped: that is read from a synced tree whose blob matches the
    patch (shipped_text), as the other gammapad wiring tests do, else from the hunks, and a function that
    the hunks do not show whole skips its test (a new function is always whole)."""

    def text(self, rel):
        shipped = arrangement.shipped_text(util.thimsy_patch(text=True), rel)
        return shipped if shipped is not None else self.left(rel)

    def body(self, text, signature):
        try:
            return dual.function(text, signature)
        except ValueError:
            self.skipTest(f"{signature} is not whole in the patch (needs an AOSP tree synced to it)")

    def seq(self, text, *needles):
        """Each needle occurs, and each after the one before it: the order of statements in a function that
        the hunks may show only in part."""
        at = 0
        for needle in needles:
            found = text.find(needle, at)
            self.assertGreaterEqual(found, 0, f"{needle!r} after {at}")
            at = found + len(needle)

    def manager(self):
        return self.text(MANAGER)

    def test_nb1_a_slot_has_one_phys_and_it_is_its_own(self):
        """Both createDevice overloads used to set the slot phys and then the old shared 'gammapad-virtual':
        the last UI_SET_PHYS before UI_DEV_CREATE stands, so every slot ended with the same phys."""
        vg = self.text(f"{GP}/VirtualGamepad.cpp")
        self.assertNotIn("kPhysId", vg)
        self.assertEqual(1, len(re.findall(r"ioctl\(mFd, UI_SET_PHYS", vg)), "one ioctl sets the phys")
        self.assertIn("ioctl(mFd, UI_SET_PHYS, mPhys.c_str())", self.body(vg, "bool VirtualGamepad::setupSourceTag() {"))
        # Both creates fail rather than make a device with no slot phys, and only after the tag was set.
        self.assertEqual(2, vg.count("if (!setupSourceTag()) {"))
        self.assertEqual(2, len(re.findall(r"if \(!setupSourceTag\(\)\) \{[^}]*\}[^}]*\}[\s\S]*?UI_DEV_SETUP", vg)))
        self.seq(vg, "if (!setupSourceTag()) {", "UI_DEV_SETUP", "if (!setupSourceTag()) {", "UI_DEV_SETUP")
        header = self.text(f"{GP}/VirtualGamepad.h")
        self.assertIn('std::string mPhys = "gammapad-virtual:p1";', header)
        self.assertIn("void setIdentity(const std::string& name, const std::string& phys) {", header)
        # Every slot device is named and phys'd from its number.
        ensure = self.body(self.manager(), "void GamepadManager::ensureSlotDevice(int slot) {")
        self.assertIn("pad->setIdentity(android::padslots::slotName(slot), android::padslots::slotPhys(slot));", ensure)

    def test_nm1_the_first_plan_is_made_after_the_scan(self):
        """slotInit planned before scanDevices, so planPendingMembers found nothing, marked the init done, and
        every pad was then numbered one by one in readdir order (§5.8 boot sort and the restart restore
        bypassed; a false 'no built-in pad' error)."""
        manager = self.manager()
        self.seq(manager, "    slotInit();\n", "mPlanDeferred = true;\n    scanDevices();\n    mPlanDeferred = false;\n"
                 "    slotStart();")
        slot_init = self.body(manager, "void GamepadManager::slotInit() {")
        self.assertNotIn("planPendingMembers();", slot_init)
        self.assertNotIn("mSlotInitDone = true;", slot_init)
        start = self.body(manager, "void GamepadManager::slotStart() {")
        self.assertLess(start.index("planPendingMembers();"), start.index("mSlotInitDone = true;"))
        # The error about a missing built-in pad is judged after the whole set was planned.
        self.assertLess(start.index("planPendingMembers();"), start.index("no built-in pad for profile"))
        # A grab plans on its own only after that, and never inside a batch.
        self.seq(manager, "registerMemberNode(fd);", "if (mSlotInitDone && !mPlanDeferred) {", "planPendingMembers();")
        # A full reload is a batch too: all leave, all are planned together, and no slot closes meanwhile.
        self.seq(manager, "mReloading = true;", "mPlanDeferred = true;", "releaseAllDevices();", "loadConfig();",
                 "scanDevices();", "mPlanDeferred = false;", "planPendingMembers();", "mReloading = false;",
                 "settleSlots();")
        plan = self.body(manager, "void GamepadManager::planPendingMembers() {")
        self.assertIn("mPlan.arriveBoot(std::move(arrivals))", plan)
        self.assertIn("mPlan.restore(m)", plan)

    def test_nm2_a_hotplug_re_creates_no_slot(self):
        """applyTriggerMode ran on every hotplug and re-created every live slot (§7.9: a slot is re-created only
        by a trigger-mode change, a gammapad restart and gammapad_restore)."""
        manager = self.manager()
        self.assertNotIn("syncSlotDevices", manager)
        apply = self.body(self.added(MANAGER) + "\n}\n", "void GamepadManager::applyTriggerMode() {")
        self.assertNotIn("destroySlotDevice", apply)
        self.assertIn("refreshSlotCaps();", apply)
        refresh = self.body(manager, "void GamepadManager::refreshSlotCaps() {")
        # Only a different capability set re-creates the slots, each destroyed before it is made again.
        self.assertLess(refresh.index("if (caps == mSlotCaps) return;"), refresh.index("destroySlotDevice(slot"))
        self.assertLess(refresh.index("destroySlotDevice(slot"), refresh.index("ensureSlotDevice(slot);"))
        # Slots 2..16 are created from that one set, not from what is plugged in.
        ensure = self.body(manager, "void GamepadManager::ensureSlotDevice(int slot) {")
        self.assertIn("pad->create(mSlotCaps, identityAxes(kIdentityPid))", ensure)
        # Player 1's device is made from the same function as the slots' (GP-3), so a hotplug that changes
        # nothing leaves it as it is, and what a pad advertises is no part of it.
        create = self.body(manager, "void GamepadManager::createVirtualGamepadFromDiscovery() {")
        self.seq(create, "const std::set<int> buttons = slot1ButtonSet();",
                 "const std::set<int> axes = identityAxes(kIdentityPid);",
                 "const std::string caps = slot1Signature(buttons, axes);",
                 "if (mVirtualGamepad->isValid() && caps == mSlot1Caps) {", "return;\n    }",
                 "mVirtualGamepad->destroy();")
        for gone in ("mDiscoveredKeys.begin()", "mPerAppActionKeyCodes", "getButtonRemaps", "mFixedButtons"):
            self.assertNotIn(gone, create)
        start = create.index("if (mVirtualGamepad->isValid() && caps == mSlot1Caps) {")
        skip = create[start:create.index("return;\n    }", start)]
        self.assertNotIn("applyTriggerMode();", skip)   # the gate describes the device, which stays
        # The set is the trigger mode's, the blacklist's and the user's stored pad-side targets: no foreground
        # app's merge (the per-app profiles' own targets come from the stored profiles).
        buttons = self.body(manager, "std::set<int> GamepadManager::slotButtonSet() const {")
        self.assertIn("stripDigitalTriggers(buttons, mTriggerAxesOnly);", buttons)
        self.assertIn("fixedSlotButtons(targets)", buttons)
        for member in ("mGlobalRemapTargets", "mPerAppRemapTargets", "mPerAppComboCodes", "mPerAppActionKeyCodes"):
            self.assertIn(member, buttons)
        capture = self.body(manager, "void GamepadManager::captureGlobalRemaps() {")
        for source in ("getButtonRemaps()", "getComboEmitCodes()", "getAxisButtonCodes()", "getActionKeyCodes()"):
            self.assertIn(source, capture)
        self.assertIn("if (isGamepadButton(code)) mGlobalRemapTargets.insert(code);", capture)
        # Captured where the stored config is read (start-up, a full or lightweight reload), never when a
        # foreground app's overrides have been merged in.
        self.assertEqual(3, manager.count("captureGlobalRemaps();"))

    def test_gp3_init_and_discovery_make_player_ones_device_once(self):
        """Init created slot 1 with one set and the discovery computed another (the discovered keys, the
        blacklist), so slot 1 was made twice at every boot; and a pad that advertised another button re-created
        it on hotplug. Init, discovery and a reload all use slotButtonSet() and identityAxes() and the same
        signature function."""
        manager = self.manager()
        init = self.body(manager, "bool GamepadManager::init() {")
        self.seq(init, "auto [reqButtons, reqAxes] = computeRequiredCodes();",
                 "mVirtualGamepad->create(reqButtons, reqAxes)", "mSlot1Caps = slot1Signature(reqButtons, reqAxes);")
        required = self.body(manager, "std::pair<std::set<int>, std::set<int>> GamepadManager::computeRequiredCodes() const {")
        self.assertIn("return {slot1ButtonSet(), identityAxes(kIdentityPid)};", required)
        recreate = self.body(manager, "bool GamepadManager::recreateVirtualGamepad(")
        self.assertIn("mSlot1Caps = slot1Signature(buttons, axes);", recreate)
        # slot 1 follows a changed set on a lightweight reload too (not only slots 2..16).
        check = self.body(manager, "void GamepadManager::checkConfigChange() {")
        self.assertIn("if (slot1Signature(reqButtons, reqAxes) != mSlot1Caps) recreateVirtualGamepad(reqButtons, reqAxes);",
                      check)
        # The per-app profiles' own pad-side targets are collected where the profiles are read.
        load = self.body(manager, "void GamepadManager::loadPerAppProfiles() {")
        self.assertIn("mPerAppRemapTargets.clear();", load)
        self.assertIn("if (isGamepadButton(to)) mPerAppRemapTargets.insert(to);", load)

    def test_nm3_every_member_has_its_own_source_stage(self):
        """One InputTransformer served every member: chords, held buttons, hats and axis buttons crossed between
        players, and combos fired for any slot."""
        manager = self.manager()
        self.assertIn("std::unique_ptr<InputTransformer> source;", self.text(f"{GP}/GamepadManager.h"))
        register = self.body(manager, "void GamepadManager::registerMemberNode(int fd) {")
        self.assertIn("member.source = std::make_unique<InputTransformer>();", register)
        self.assertIn("member.source->setBuiltInSource(member.builtIn);", register)
        handle = self.body(manager, "void GamepadManager::handleInputEvent(int fd) {")
        self.assertIn("InputTransformer& source = *member.source;", handle)
        self.assertNotIn("mTransformer", handle)
        self.assertIn("source.setSlot(slot);", handle)
        # Only slot 1's events meet the gate, the modes and the Trigger Keys.
        self.assertIn("(slot != 1 || gateEvent(ev))", handle)
        self.assertIn("slot == 1 && mouseEvent(memberId, ev, nintendo)", handle)
        self.assertIn("if (slot == 1) flushTriggerKeys();", handle)
        # The calibration is the built-in member's.
        self.assertIn("member.source->setBuiltInSource(member.builtIn)", register)
        # The configuration reaches every member, cheaply and only when it changed.
        sync = self.body(manager, "void GamepadManager::syncSources() {")
        self.assertIn("member.source->adoptConfig(*mTransformer);", sync)
        self.seq(manager, "applyPerAppProfile(mCurrentFgPkg);", "syncSources();")
        self.seq(manager, "applyPerAppProfile(fgPkg);", "syncSources();")
        self.seq(manager, "mTransformer->setAnalogTriggers(mTriggerAxesOnly, mTriggerLt, mTriggerRt);", "syncSources();",
                 "refreshSlotCaps();")
        # Long-press timers are every member's.
        self.assertIn("int at = nextActionTimeoutMs();", manager)
        self.assertIn("        checkActionTimeouts();\n", manager)
        # A move starts clean; a lone transformer keeps calibrating (the default), only members opt out.
        plan = self.body(manager, "void GamepadManager::applyPlanChanges(")
        self.assertIn("member->source->resetHeldState(true);", plan)
        header = self.text(f"{GP}/InputTransformer.h")
        self.assertIn("bool mBuiltInSource = true;", header)

    def test_nm4_nothing_polls_for_companions(self):
        """slotTick scanned every /dev/input node (open, ioctls, readlink of /proc/self/fd) every second, and put
        slot-1 companions in epoll, so their events woke the loop for an EVIOCGKEY pass."""
        manager = self.manager()
        tick = self.body(manager, "void GamepadManager::slotTick() {")
        self.assertNotIn("scanCompanions", tick)
        self.assertNotIn("readlink", manager)
        self.assertNotIn("/proc/self/fd", manager)
        # Looked for when an external pad is planned and when a node appears; nowhere else.
        calls = [m.start() for m in re.finditer(r"\bscanCompanions\(\);", manager)]
        plan = self.body(manager, "void GamepadManager::planPendingMembers() {")
        self.assertIn("if (newExternal) scanCompanions();", plan)
        self.assertEqual(1, len(calls), "one call site")
        self.assertIn("} else if (considerCompanionPath(path)) {", manager)
        # With no external member there is nothing to look at: the first thing it does.
        consider = self.body(manager, "bool GamepadManager::considerCompanionPath(const std::string& path) {")
        self.assertLess(consider.index("if (!anyExternal) return false;"), consider.index("open(path.c_str()"))
        # A node is held open and in epoll only while its member is not player 1.
        grabs = self.body(manager, "void GamepadManager::applyCompanionGrabs() {")
        self.assertIn("companionGrabbed(member.slot)", grabs)
        self.assertIn("epoll_ctl(mEpollFd, EPOLL_CTL_ADD, fd, &ev)", grabs)
        self.assertNotIn("EPOLL_CTL_ADD", consider)   # finding a node opens it for a moment, never for good
        # A companion's fd is answered before the device lookup (it is not in mDevices).
        handle = self.body(manager, "void GamepadManager::handleInputEvent(int fd) {")
        self.assertLess(handle.index("mCompanionOwner.count(fd)"), handle.index("mDevices.find(fd)"))
        # The retry for a node with a key down runs only when one is waiting.
        self.assertIn("if (mCompanionRetry) applyCompanionGrabs();", tick)

    def test_nm5_calibration_defaults_on_for_a_lone_transformer(self):
        """applyCalibration gated on mBuiltInSource (default false) silently turned calibration off for every
        user of the class; only the manager's external members opt out."""
        header = self.text(f"{GP}/InputTransformer.h")
        self.assertIn("bool mBuiltInSource = true;", header)
        cpp = self.text(f"{GP}/InputTransformer.cpp")
        self.assertRegex(cpp, r"int InputTransformer::applyCalibration\(int axis, int value\) \{\n"
                              r"    if \(!mBuiltInSource\) return value;")
        # It once landed in loadConfig (a void function returning a value): that line and the comparison of rules
        # (D-pad Direction, rulesChanged) are the only uses.
        self.assertEqual(1, cpp.count("(mBuiltInSource && mSlot == 1 && mDpadAxis != src.mDpadAxis)"))
        self.assertEqual(2, cpp.count("mBuiltInSource"))

    def test_nm_the_rules_come_from_the_tested_helpers(self):
        """Nm7: the transformer applies the same ABXY and View rules PadSlots.h tests, and the daemon applies the
        gate through keyAllowedOnSlot."""
        cpp = self.text(f"{GP}/InputTransformer.cpp")
        self.assertIn("ev.code = android::padslots::sourceKeyForSlot(ev.code, mSlot);", cpp)
        self.assertIn("if (android::padslots::abxySwapped(mSourceNintendo, mAbxySwap, mSlot)) {", cpp)
        self.assertNotIn("KEY_BACK && mSlot", cpp)
        write = self.body(self.manager(), "bool GamepadManager::slotWrite(int slot, int memberId,")
        self.assertIn("android::padslots::keyAllowedOnSlot(slot, ev.code, mF9Function,", write)
        self.assertNotIn("playerOneOnlyKey", write)
        gate = self.body(self.manager(), "void GamepadManager::updateGate() {")
        self.assertIn("android::padslots::decideGate(mPlayers, in)", gate)
        self.assertIn("android::padslots::slotPassesGate(slot, ctx)", gate)
        identify = self.body(self.manager(), "void GamepadManager::identifyReport(")
        for helper in ("countedKeyPress", "hatDirection", "countedHat", "scaleTrigger", "triggerCrossed"):
            self.assertIn(f"android::padslots::{helper}(", identify)
        header = self.text(f"{GP}/PadSlots.h")
        self.assertIn("inline bool keyAllowedOnSlot(int slot, int code, bool f9Function, bool keyboardRouted) {", header)

    def test_nm1_a_leaver_centres_what_it_moved_last(self):
        """Nm1: releaseMemberSlot released keys but left the leaver's stick where it was."""
        release = self.body(self.manager(), "void GamepadManager::releaseMemberSlot(int slot, int memberId) {")
        self.assertIn("mAxisOwners[slot].release(memberId)", release)
        self.assertIn("ev.type = EV_ABS;", release)
        self.assertIn("ev.value = mAxisOwners[slot].shown(axis);", release)   # 0, or another member's
        self.assertIn("mForceFeedback->clearDeviceEffects(fd, dit->second, /*keepVibrate=*/true);", release)
        write = self.body(self.manager(), "bool GamepadManager::slotWrite(int slot, int memberId,")
        self.assertIn("if (!mAxisOwners[slot].moved(ev.code, memberId, ev.value)) return false;", write)
        self.assertIn("axis.value = mAxisOwners[slot].shown(ev.code);", write)
        # What is written past the members (a mode's flush, the trigger gate) is nobody's until it moves again.
        self.assertIn("mAxisOwners[1].forget(ev.code);",
                      self.body(self.manager(), "void GamepadManager::writeSlot1Direct("))
        self.assertIn("if (synth.type == EV_ABS) mAxisOwners[1].forget(synth.code);", self.manager())

    def test_nm2_the_event_path_reads_no_property_and_allocates_nothing(self):
        """Nm2: slotWrite read ro.gammaos.device for every key edge and SlotOutput::onKey allocated a set node
        for it; the property thread looked up twelve names on every property set anywhere and ran detached
        with a pointer to the manager."""
        manager = self.manager()
        write = self.body(manager, "bool GamepadManager::slotWrite(int slot, int memberId,")
        for banned in ("GetProperty", "GetIntProperty", "SetProperty", "std::string", "std::vector", "std::set",
                       "std::map", "make_unique", " new "):
            self.assertNotIn(banned, write, banned)
        # F9 is read once, when the gate is configured.
        apply = self.body(self.added(MANAGER) + "\n}\n", "void GamepadManager::applyTriggerMode() {")
        self.assertIn("mF9Function = c.f9Function;", apply)
        # Identify is one flag per event, worked out at the tick.
        handle = self.body(manager, "void GamepadManager::handleInputEvent(int fd) {")
        self.assertIn("if (mIdentifyActive) identifyReport(member, ev, dev);", handle)
        # The merger and the gate hold bit sets, not node-based sets.
        header = self.text(f"{GP}/PadSlots.h")
        self.assertIn("KeyBits mSent;", header)
        self.assertNotIn("std::set<int> mSent;", header)
        self.assertNotIn("std::set<std::pair<int, int>>", header)
        self.assertIn("std::map<int, KeyBits> mHeld;", header)
        # The property thread: prop_info pointers cached, a timeout so it can stop, joined, never detached.
        thread = self.body(manager, "void GamepadManager::startPropThread() {")
        self.assertIn("if (!infos[i]) infos[i] = __system_property_find(kWatchedProps[i]);", thread)
        self.assertIn("__system_property_wait(nullptr, globalSerial, &next, &timeout)", thread)
        self.assertIn("__system_property_area_serial()", thread)
        self.assertNotIn("detach", manager)
        stop = self.body(manager, "void GamepadManager::stopPropThread() {")
        self.assertIn("mPropThread.join();", stop)
        destructor = self.body(manager, "GamepadManager::~GamepadManager() {")
        self.assertLess(destructor.index("stopPropThread();"), destructor.index("close(mPropWakeFd)"))

    def test_the_slots_file_is_trusted_and_replaced_atomically(self):
        """The slots file's directory is world-writable (gammapad.rc): a restart reads it back only when it is a
        regular file owned by us that nobody else can write, and every write is a fresh temporary renamed over
        the file, never through a name someone else planted."""
        manager = self.manager()
        init = self.body(manager, "void GamepadManager::slotInit() {")
        self.assertIn("android::padslots::readTrustedFile(kSlotsPath, kSlotsFileMax, &saved)", init)
        self.assertNotIn("std::ifstream", init)
        publish = self.body(manager, "void GamepadManager::publishSlots() {")
        self.assertIn("android::padslots::atomicWriteFile(kSlotsPath, android::padslots::formatSlotsFile(file))",
                      publish)
        self.assertNotIn("std::ofstream", publish)
        self.assertNotIn("rename(", publish)
        # Only after a good write: slots_gen moves and the file counts as published.
        self.assertLess(publish.index("atomicWriteFile"), publish.index("slots_gen"))
        self.assertLess(publish.index("atomicWriteFile"), publish.index("mSlotsDirty = false;"))
        header = self.text(f"{GP}/PadSlots.h")
        write = self.body(header, "inline bool atomicWriteFile(")
        for needle in ("O_CREAT | O_EXCL | O_NOFOLLOW", "::unlink(tmp.c_str());", "::fchmod(fd, mode)",
                       "::rename(tmp.c_str(), path.c_str())"):
            self.assertIn(needle, write)
        read = self.body(header, "inline bool readTrustedFile(")
        for needle in ("O_NOFOLLOW", "S_ISREG(st.st_mode)", "st.st_uid == ::geteuid()", "S_IWGRP | S_IWOTH"):
            self.assertIn(needle, read)
        # A winding-down daemon leaves the file as it ran, so the next start can restore it.
        self.seq(manager, "// Winding down: the slots file stays as the daemon last published it", "mPublishEnabled = false;",
                 "releaseAllDevices();")
        self.assertIn("if (!mPublishEnabled) return;", publish)

    def test_the_old_identity_is_not_read_and_a_02fd_user_is_migrated(self):
        """§6.3: gammapad stops reading device_name/vid/pid. The one reader left is the one-time migration, which
        also clears the retired pid so a leftover 0x02fd cannot mislead a reader outside the daemon (BrowserMode no longer reads
        it: test_padmerge56_fix_outside.BrowserModeLayout)."""
        manager = self.manager()
        for name in ("device_vid", "device_name"):
            self.assertNotIn(f"persist.gammaos.gamepad.{name}", manager)
        users = [m.start() for m in re.finditer(r"persist\.gammaos\.gamepad\.device_pid", manager)]
        migrate = self.body(manager, "void GamepadManager::migrateSlots56Pad() {")
        self.assertEqual(len(users), migrate.count("persist.gammaos.gamepad.device_pid"))
        self.assertIn('SetProperty("persist.gammaos.gamepad.device_pid", "")', migrate)
        self.assertLess(migrate.index("cal_axis"), migrate.index('SetProperty("persist.gammaos.gamepad.device_pid", "")'))
        # Every place that used the stored pid now uses the constant.
        self.assertIn("const int presetPid = kIdentityPid;", manager)                       # rebuildGlobalMaps
        self.assertIn("const int vid = kIdentityVid;\n    const int pid = kIdentityPid;", manager)   # readTriggerMode
        self.assertIn("const int pid = kIdentityPid;\n    bool ok = true;", manager)              # stick calibrations

    def test_the_gate_is_not_fooled_by_a_stale_session_or_a_shade(self):
        """Nm6 in the daemon: the session follows the app in front (any origin, but a runner's), a system shade
        or dialog neither starts nor ends one."""
        tick = self.body(self.manager(), "void GamepadManager::slotTick() {")
        self.assertIn("appHasFocus(false, fg, /*overlayRunning=*/true, /*coldBootHome=*/false)", tick)
        self.assertIn('mSessionPkg.rfind("runner:", 0) != 0', tick)
        self.assertIn("startSlotSession(fg, true);", tick)

    def test_slots_destroy_before_create_and_keep_what_they_held(self):
        """§6.4 step 4, §7.4: a re-created slot is destroyed first and sends again what it had down."""
        manager = self.manager()
        ensure = self.body(manager, "void GamepadManager::ensureSlotDevice(int slot) {")
        self.assertIn("resendHeld(slot);", ensure)
        destroy = self.body(manager, "void GamepadManager::destroySlotDevice(int slot, bool forgetOutput) {")
        self.assertLess(destroy.index("EPOLL_CTL_DEL"), destroy.index("destroy();"))
        self.assertIn("if (forgetOutput) {", destroy)
        gated = self.body(manager, "void GamepadManager::setSlotGated(int slot, bool gated) {")
        # An unchanged gate writes nothing (updateGate runs at every tick and plan change).
        self.assertTrue(gated.splitlines()[1].strip().startswith("if (mSlotOut[slot].gated() == gated) return;"))

    # ---- round 3 (review findings GP-1 .. GP-10, X3/NM-2, X7, IF-4) ----

    def test_gp1_no_exception_machinery_anywhere_aosp_builds_with_fno_exceptions(self):
        """jsonmini::parse had try/catch around std::stod: every AOSP module is built with -fno-exceptions
        (build/soong/cc/config/global.go), so every translation unit that included PadSlots.h failed to
        compile, and the host checks (exceptions on) did not notice. Every C++ file of the branch under
        gammapad, Nano and inputflinger is scanned, comments and strings left out; the
        std::sto* family (which aborts under -fno-exceptions when it fails) is also banned in gammapad and
        the shared Nano headers. Nano's folder also holds what Soong never compiles (compat/, the Linux and host
        builds' stand-ins for Android's libraries, and shaderc/, a program of its own with its tests): those
        build with exceptions and are left out."""
        machinery = re.compile(r"\b(try|catch|throw|dynamic_cast|typeid)\b")
        sto = re.compile(r"\bstd::(stoi|stol|stoll|stoul|stoull|stof|stod|stold)\b")
        shared = {"NanoSlots.h", "NanoPadMerge.h", "NanoExtPads.h", "NanoAbxy.h", "NanoPadAxes.h",
                  "ExternalPads.h", "ExternalPads.cpp"}   # platform/firmware's
        outside = tuple(f"{NANO}/{d}/" for d in ("compat", "shaderc", "test/unit/shaderc"))
        bp = (ROOT / "nano/Android.bp").read_text(encoding="utf-8")
        for d in outside:   # and Soong still compiles none of it
            self.assertNotRegex(bp, r'"%s/[^"]*\.(c|cpp|cc)"' % re.escape(d[len(NANO) + 1:-1]))
        roots = (f"{GP}/", f"{NANO}/",
                 "frameworks/native/services/inputflinger/")
        scanned = []
        for rel in sorted(self.sections):
            if not rel.endswith((".h", ".cpp")) or not rel.startswith(roots) or rel.startswith(outside):
                continue
            scanned.append(rel)
            code = code_only(self.added(rel))
            found = machinery.search(code)
            self.assertIsNone(found, f"{rel}: '{found and found.group(0)}' (compiled with -fno-exceptions)")
            if "/test/" not in rel and (rel.startswith(f"{GP}/") or rel.rsplit("/", 1)[-1] in shared):
                found = sto.search(code)
                self.assertIsNone(found, f"{rel}: {found and found.group(0)} (use strtol/strtod)")
        for rel in (f"{GP}/PadSlots.h", MANAGER, f"{NANO}/NanoSlots.h", f"{NANO}/NanoPadMerge.h",
                    f"{NANO}/platform/firmware/ExternalPads.cpp"):
            self.assertIn(rel, scanned)
        # And the scan itself catches what it is for.
        self.assertIsNotNone(machinery.search(code_only("try { x(); } catch (...) {}")))
        self.assertIsNone(machinery.search(code_only('// try again\nlog("catch me");  /* throw */ int retry = 1;')))

    def test_gp2_the_serial_functions_are_declared_where_bionic_does_not(self):
        """__system_property_serial and __system_property_area_serial are exported by libc but declared only in
        the internal <sys/_system_properties.h> (an #error without _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_):
        the property-wait thread cannot call them undeclared. Forward-declared as Nano does; the host stand-in
        header now splits like bionic's, so a missing declaration fails the host compile too
        (test_gammapad: BionicPropertyHeaders)."""
        manager = self.manager()
        self.seq(manager, "#include <sys/system_properties.h>", 'extern "C" uint32_t __system_property_serial(const prop_info* pi);',
                 'extern "C" uint32_t __system_property_area_serial(void);', "namespace gammapad {")
        self.assertNotIn("#include <sys/_system_properties.h>", manager)

    def test_gp4_a_key_only_node_off_usb_and_bluetooth_is_the_handhelds(self):
        manager = self.manager()
        self.assertIn("(!hasAbs && android::padslots::isBuiltInKeyNode(\n"
                      "                              nameStr, dev.bus == BUS_USB || dev.bus == BUS_BLUETOOTH));", manager)

    def test_gp5_a_companion_is_forgotten_with_its_node_and_checked_before_it_is_grabbed(self):
        manager = self.manager()
        inotify = self.body(manager, "void GamepadManager::handleInotifyEvent() {")
        self.seq(inotify, "} else if (event->mask & IN_DELETE) {", "if (!tracked) forgetCompanionPath(path);")
        forget = self.body(manager, "void GamepadManager::forgetCompanionPath(const std::string& path) {")
        self.assertLess(forget.index("if (it->path == path) {"), forget.index("closeCompanion(*it);"))
        grabs = self.body(manager, "void GamepadManager::applyCompanionGrabs() {")
        # Opened, then its identity checked against the member's nodes, and only then grabbed.
        self.seq(grabs, "open(it->path.c_str()", "ioctl(fd, EVIOCGID, &id)", "!companionMatches(member,",
                 "it = member.companions.erase(it);", "ioctl(fd, EVIOCGRAB, 1)")
        match = self.body(manager, "bool GamepadManager::companionMatches(")
        self.assertIn("android::padslots::isCompanionNode(vid, pid, uniq, phys,", match)
        # considerCompanionPath uses the same test, not a second copy.
        consider = self.body(manager, "bool GamepadManager::considerCompanionPath(const std::string& path) {")
        self.assertIn("companionMatches(member, id.vendor, id.product, uniq, phys)", consider)
        self.assertNotIn("isCompanionNode", consider)

    def test_gp6_the_property_thread_never_takes_a_termination_signal(self):
        """main.cpp's SIGTERM handler restores the nodes and calls shutdown(): it has to run on the loop thread
        (which epoll_wait it interrupts), not on the helper that appeared with the property wait."""
        manager = self.manager()
        thread = self.body(manager, "void GamepadManager::startPropThread() {")
        self.seq(thread, "sigaddset(&blocked, SIGTERM);", "sigaddset(&blocked, SIGINT);",
                 "pthread_sigmask(SIG_BLOCK, &blocked, &previous);", "mPropThread = std::thread(",
                 "pthread_sigmask(SIG_SETMASK, &previous, nullptr);")
        header = self.text(f"{GP}/GamepadManager.h")
        self.assertIn("std::atomic<bool> mRunning;", header)   # written from the handler, read by the loop

    def test_gp8_our_own_slot_nodes_take_no_settle_wait(self):
        """Each slot made (up to 15) stalled every pad's input ~100 ms on its own IN_CREATE."""
        inotify = self.body(self.manager(), "void GamepadManager::handleInotifyEvent() {")
        self.seq(inotify, "if (trackedFd < 0 && android::padslots::isOwnInputNode(event->name)) {",
                 "} else if (trackedFd < 0) {", "usleep(HOTPLUG_SETTLE_MS * 1000);", "grabDevice(path)")

    def test_gp9_only_player_ones_nodes_reset_player_ones_state(self):
        """A player 3 pad unplugged dropped player 1's chord, browser drag and policy key."""
        release = self.body(self.manager(), "void GamepadManager::releaseDevice(int fd) {")
        self.seq(release, "wasPlayerOne = mit != mMembers.end() && mit->second.slot == 1;", "unregisterMemberNode(fd);",
                 "if (wasPlayerOne) playerOneInputLost(droveTrigger);")
        lost = self.body(self.manager(), "void GamepadManager::playerOneInputLost(bool droveTrigger) {")
        self.seq(lost, "mBrowserMode->inputLost();", "mTriggerGate.releasePolicyKeys(", "resetTriggerGate();")

    def test_gp10_a_restart_in_a_runner_session_keeps_the_session(self):
        manager = self.manager()
        init = self.body(manager, "void GamepadManager::slotInit() {")
        self.seq(init, "mSessionSeqTracker.initFrom(standingSession);", "standingPkg.rfind(\"runner:\", 0) == 0",
                 'GetProperty("init.svc.gammaos-nano", "") == "running"', "mStandingRunner = standingPkg;")
        start = self.body(manager, "void GamepadManager::slotStart() {")
        self.seq(start, "mSlotInitDone = true;", "startSlotSession(mStandingRunner, false);", "updateGate();",
                 "settleSlots();")

    def test_x3_the_players_taken_notice_is_nanos_and_translated(self):
        """gammapad sent "All 16 players are taken..." in English over the bridge; the 21 catalogue entries were
        dead. Nano now shows it (waitingPadsPoll, from the slots file's waiting pad) and gammapad sends none."""
        manager = self.manager()
        self.assertNotIn("All 16 players are taken", code_only(manager))
        self.assertNotIn("waitingToast", manager)
        change = self.body(manager, "void GamepadManager::applyPlanChanges(")
        self.assertNotIn("sendToast", change)
        prompt = self.text(f"{NANO}/NanoMenuPrompt.cpp")
        poll = self.body(prompt, "void NanoMenu::waitingPadsPoll(int64_t now) {")
        self.seq(poll, "propEdge(mWaitingEdge)", "nanoplat::get().pads->read(&pads)", "mWaitingAnnouncer.update(pads)",
                 'trDyn("All 16 players are taken. This controller waits for a free player.")', "mBanner.offer(b, now)")
        self.assertIn("    bannerPoll(now);\n    waitingPadsPoll(now);\n    dpadAxisPoll(now);\n}", prompt)
        header = self.text(f"{NANO}/NanoExtPads.h")
        self.assertEqual(1, header.count('"All 16 players are taken. This controller waits for a free player.",'))

    def test_x7_the_slots_file_says_its_format(self):
        slots = self.text(f"{GP}/PadSlots.h")
        self.assertIn("inline constexpr int kSlotsFormat = 1;", slots)
        fmt = self.body(slots, "inline std::string formatSlotsFile(const SlotsFile& f) {")
        self.seq(fmt, '"boot "', '"format " + std::to_string(kSlotsFormat)', '"session "')
        nano = self.text(f"{NANO}/NanoSlots.h")
        self.assertIn("inline constexpr int kSlotsFormat = 1;", nano)
        self.assertIn("if (out.format > kSlotsFormat) out.ok = false;", nano)

    def test_if4_the_planner_include_is_one_default_taken_by_the_daemon_and_the_host_tests(self):
        bp = self.text(f"{GP}/Android.bp")
        self.assertEqual(1, bp.count('include_dirs: ["frameworks/base/cmds/gammaos-nano"]'))
        self.assertRegex(bp, r'cc_defaults \{\s*name: "gammapad_planner_defaults",\s*'
                             r'include_dirs: \["frameworks/base/cmds/gammaos-nano"\],\s*\}')
        for module, kind in (("gammapad", "cc_binary"), ("gammapad_unit_tests", "cc_test_host")):
            self.assertRegex(bp, kind + r' \{\s*name: "' + module + r'",\s*defaults: \["gammapad_planner_defaults"\],')
        # The host test target really includes it (a build that could not find the header would fail there).
        self.assertIn("#include <NanoPadMerge.h>", self.added(f"{GP}/test/PlannerLink_test.cpp"))

