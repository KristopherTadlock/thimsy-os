"""Several Bluetooth controllers at once (owner's Cube, test 57, 2026-12-23): a seventh one, input lag of more
than 250 ms on the 8BitDo pads, and Connect in the Quick Menu.

game_link_check (tests/fixtures/bt_pads) runs the report-descriptor check on the host; the rest checks the
Bluetooth module's limits and wiring in the patch, and the helper's and Nano's side of Connect.
"""
import json
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_nano_app_control as control
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement

BT = "packages/modules/Bluetooth/system"
NET = "frameworks/base/cmds/gammaos-net/src/com/gammaos/net/BtSubcommand.java"
CONNECTING = "Connecting...\nIf the device is off, switch it on now."
NOT_CONNECTED = ("The device did not connect.\nSwitch it on with its own button and select Connect again.\n"
                 "If it was put in pairing mode since, delete it here and pair it again.")


def body(text, start, end="\n}\n"):
    i = text.index(start)
    return text[i:text.index(end, i)]


class Patched(util.TestCase):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.patch = util.thimsy_patch(text=True)

    def side(self, rel):
        return units.section_new_side(self.patch, rel)


class GameLink(Patched):
    def test_only_game_controllers_get_it_and_each_its_own_interval(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        with tempfile.TemporaryDirectory(prefix="thimsy-btpads-") as work:
            for rel in ("bta/hh/bta_hh_game_link.h", "stack/l2cap/l2c_game_link.h"):
                header = arrangement.new_file(self.patch, f"{BT}/{rel}")
                self.assertIsNotNone(header, f"the patch doesn't create {rel}")
                with open(os.path.join(work, os.path.basename(rel)), "w", encoding="utf-8") as f:
                    f.write(header)
            exe = os.path.join(work, "check")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                                    "-I", work, "-o", exe,
                                    os.path.join(util.TESTS, "fixtures", "bt_pads", "game_link_check.cpp")], timeout=300))
            out = self.assertOk(util.run([exe], timeout=60)).stdout
        self.assertEqual(out.count("PASS "), 14, out)
        self.assertNotIn("FAIL", out)

    def test_every_connection_of_a_pad_gets_it(self):
        le = self.side(f"{BT}/bta/hh/bta_hh_le.cc")
        opened = body(le, "static void bta_hh_le_open_cmpl(tBTA_HH_DEV_CB* p_cb) {")
        self.assertLess(opened.index("if (bta_hh_le_is_game_controller(p_cb)) {"),
                        opened.index("L2CA_SetGameLink(p_cb->link_spec.addrt.bda);"))

    def test_a_pad_paired_before_a_restart_gets_it_too(self):
        """rpt_map is only set by a service discovery; a stored pairing's descriptor is in descriptor.dsc_list."""
        le = self.side(f"{BT}/bta/hh/bta_hh_le.cc")
        check = body(le, "static bool bta_hh_le_is_game_controller(const tBTA_HH_DEV_CB* p_cb) {")
        self.assertIn("return bta_hh_is_game_controller(p_cb->hid_srvc.descriptor.dsc_list,", check)

    def test_the_pads_preferred_timing_no_longer_slows_it(self):
        le = self.side(f"{BT}/bta/hh/bta_hh_le.cc")
        self.assertIn("if (bta_hh_le_is_game_controller((tBTA_HH_DEV_CB*)data)) return;\n\n"
                      "  // TODO(jpawlowski): this should be done by GAP profile", le)

    def test_no_two_pads_share_an_interval_and_each_keeps_its_own(self):
        """With one interval for all, the Cube's radio gave one pad 127 reports a second and four others 39."""
        params = self.side(f"{BT}/stack/l2cap/l2c_ble_conn_params.cc")
        link = body(params, "void L2CA_SetGameLink(const RawAddress& rem_bda) {")
        self.assertIn("if (p_lcb == nullptr || p_lcb->game_link) return;", link)
        self.assertIn("&other != p_lcb && other.in_use && other.game_link &&\n"
                      "              other.min_interval == value", link)
        self.assertRegex(link, r"interval, interval, 0, kGameLinkTimeout,\s+kGameLinkEvent, kGameLinkEvent\);")
        # The pad's own requests are refused (review58-1, 2): gd answers the link layer's itself and accepted
        # every one, so gd refuses a game link's; an l2cap request is refused, not accepted and left.
        self.assertIn("bluetooth::hci::acl_manager::ThimsySetGameLinkHandle(p_lcb->Handle(),\n"
                      "                                                       p_lcb->game_link);", link)
        gd = self.side(f"{BT}/gd/hci/acl_manager/le_impl.h")
        rc = gd[gd.index("    auto handle = request_view.GetConnectionHandle();\n    if (ThimsyIsGameLinkHandle(handle)) {"):]
        self.assertLess(rc.index("if (ThimsyIsGameLinkHandle(handle)) {"), rc.index("connections.execute(handle"))
        self.assertIn("LeRemoteConnectionParameterRequestNegativeReplyBuilder::Create(\n"
                      "              handle, ErrorCode::UNACCEPTABLE_CONNECTION_PARAMETERS)", rc)
        handles = self.side(f"{BT}/gd/hci/acl_manager/thimsy_game_link.h")
        self.assertIn("inline std::atomic<bool> thimsy_game_link_handles[kThimsyHandleCount];", handles)
        ble = self.side(f"{BT}/stack/l2cap/l2c_ble.cc")
        self.assertIn("} else if (p_lcb->game_link) {", ble)
        self.assertLess(ble.index("} else if (p_lcb->game_link) {"),
                        ble.index("l2cu_send_peer_ble_par_rsp(p_lcb, L2CAP_CFG_UNACCEPTABLE_PARAMS, id);\n        } else {"))
        # One that comes another way is put back, a few times at most; a refused update ends the game link
        # and frees its interval (review58-3).
        self.assertIn("p_lcb->game_link && p_lcb->game_link_restores < 3 &&", params)
        upd = params[params.index('  if (status != HCI_SUCCESS) {\n    log::warn("Error status: {}", status);'):]
        failed = upd[:upd.index("  } else if (p_lcb->game_link")]
        self.assertIn("    if (p_lcb->game_link) {\n", failed)
        self.assertIn("      p_lcb->game_link = false;\n"
                      "      bluetooth::hci::acl_manager::ThimsySetGameLinkHandle(handle, false);", failed)
        # A new connection starts without it, and a released one gives its handle back.
        self.assertIn("p_lcb->min_ce_len = p_lcb->max_ce_len = 0;\n  p_lcb->game_link = false;", ble)
        self.assertIn("  bluetooth::hci::acl_manager::ThimsySetGameLinkHandle(handle, false);\n", ble)
        utils = self.side(f"{BT}/stack/l2cap/l2c_utils.cc")
        rel = utils[utils.index("void l2cu_release_lcb(tL2C_LCB* p_lcb) {"):]
        self.assertLess(rel.index("ThimsySetGameLinkHandle(p_lcb->Handle(), false);"), rel.index("p_lcb->in_use = false;"))


class SeventhPad(Patched):
    def limit(self, rel, name):
        m = re.search(rf"^#define {name}\s+(\w+)", self.side(f"{BT}/{rel}"), re.M)
        self.assertIsNotNone(m, name)
        return m[1]

    def test_fifteen_controllers_find_a_place(self):
        """btif_hh_connect: "exceeded the maximum supported HID device number 8" with six pads on and two old pairings."""
        classic = int(self.limit("internal_include/bt_target.h", "HID_HOST_MAX_DEVICES"))
        le = int(self.limit("internal_include/bt_target.h", "GATT_MAX_PHY_CHANNEL"))
        self.assertGreaterEqual(le, 14)
        self.assertGreaterEqual(classic, 14)
        self.assertLessEqual(classic, 15)     # a classic handle is below 16; an LE one is its index << 4
        self.assertLessEqual(le, 15)          # 0xf0 is the highest LE handle
        self.assertEqual(self.limit("btif/include/btif_hh.h", "BTIF_HH_MAX_HID"), "BTA_HH_MAX_DEVICE")
        self.assertGreaterEqual(int(self.limit("bta/dm/bta_dm_int.h", "BTA_DM_NUM_PEER_DEVICE")), 16)
        self.assertGreaterEqual(int(self.limit("stack/include/gatt_api.h", "GATT_CL_MAX_LCB")), le)


class Connect(Patched):
    def test_ok_means_connected(self):
        java = self.side(NET)
        con = java[java.index("need = Boolean.TRUE.equals(isConnected.invoke(dev)) ? 12 : 3;"):]
        self.assertLess(con.index("if (up >= need) {"), con.index('System.out.println("OK");'))
        self.assertIn('System.err.println("gammaos-net bt: no connection");\n            return 6;', con)
        # The LE attempt's 30 s and the link holding after it, within Nano's 50 s (review58-4).
        self.assertIn("for (int i = 0; i < 72; i++) {\n                Thread.sleep(500);", con)

    def test_linux_waits_as_long(self):
        """The same player, the same page: Linux's wait is the helper's (CU-REVIEW58-3)."""
        java = self.side(NET)
        looks, step = re.search(r"for \(int i = 0; i < (\d+); i\+\+\) \{\n                Thread\.sleep\((\d+)\);\n"
                                r"                up = ", java).groups()
        linux = util.slurp(os.path.join(util.ROOT, "nano", "platform", "linux", "actions", "Network.cpp"), text=True)
        self.assertEqual(int(looks) * int(step), int(re.search(r"kBtConnectWaitMs = (\d+);", linux)[1]))
        self.assertEqual(int(step), int(re.search(r"kPollStepMs = (\d+);", linux)[1]))

    def test_the_waits_never_hold_the_helper_lock(self):
        # The firmware's side of the net seam (CU-SYNC58-2); the wizard itself is shared.
        net = self.side(f"{control.NANO}/platform/firmware/Network.cpp")
        self.assertIn('runCmdUnlocked("gammaos-net bt connect " + shellQuote(a), 50)', net)
        self.assertIn('runCmdUnlocked("gammaos-net bt disconnect " + shellQuote(a), 25)', net)
        cpp = self.side(f"{control.NANO}/NanoMenuSettings.cpp")
        # Each operation ends only its own job: scan, pair, inbound, connect, disconnect, unpair.
        self.assertEqual(cpp.count("const int job = btWizJobBegin();"), 6)
        self.assertEqual(cpp.count("btWizJobEnd(job, "), 6)
        self.assertIn("if (mBtWizJob != job) return;", body(cpp, "void NanoMenu::btWizJobEnd(int job, bool ok) {"))

    def test_an_abandoned_scan_or_pairing_does_not_spoil_the_next(self):
        """Back during a scan, then a new one: the first must not end the second's discovery. A pairing whose
        wizard was closed ends before a new registration, which would otherwise fail without being tried."""
        scan = body(self.side(f"{control.NANO}/NanoMenuSettings.cpp"), "void NanoMenu::btWizScanAsync() {")
        self.assertIn("auto going = [this, job]() { return mBtWizJob == job && mBtWizBusy; };", scan)
        self.assertIn("pass < 16 && going(); pass++", scan)
        self.assertIn('if (scan == job) (void)nanoNetBridgeCmd("bt_scan_stop", "");', scan)
        enter = self.side(f"{control.NANO}/NanoMenuPS3Menu.cpp")
        cancel = enter.index('if (id == WS_BT_SCANNING && mBtWizPairRunning) { mBtWizAskVariant = -1; btWizPairReply("cancel"); }')
        self.assertLess(cancel, enter.index("if (id == WS_BT_SCANNING)      btWizScanAsync();"))

    def test_an_abandoned_connect_does_not_turn_bluetooth_back_on(self):
        """Cancel during Connect, then Bluetooth off: the helper gives up to 32 s later, and `bt list-bonded`,
        which its worker runs next, turns the radio on."""
        cpp = self.side(f"{control.NANO}/NanoMenuSettings.cpp")
        read = body(cpp, "bool NanoMenu::btWizReadBonded(const std::string& addr) {")
        self.assertLess(read.index("if (!nanoplat::get().net->btRadioOn() || mBtWizToggling) return false;"),
                        read.index("net->bondedBt()"))
        # The operations read the list through it only; the two others look at the radio themselves.
        self.assertEqual(cpp.count("net->bondedBt()"), 3)

    def test_a_failed_connect_says_so_in_every_language(self):
        cpp = self.side(f"{control.NANO}/NanoMenuPS3Menu.cpp")
        self.assertIn("if (mPs3WizId == WS_BT_CONNECTING && !mBtWizOpOk) nx = WS_BT_CONNECT_FAILED;", cpp)
        for text in (CONNECTING, NOT_CONNECTED):
            self.assertIn(json.dumps(text), cpp)
            for lang in ("de", "ja", "ar", "zh-tw"):
                self.assertIn(json.dumps(text) + ": ", self.side(f"{control.NANO}/ps3xmb/i18n/{lang}.json"))

    def test_the_list_keeps_paired_devices(self):
        cpp = self.side(f"{control.NANO}/NanoMenuPS3Menu.cpp")
        self.assertIn("for (size_t i : nanobt::chooserOrder(mBtWizBonded)) mPs3DlgBtDevs.push_back(mBtWizBonded[i]);", cpp)

    def test_a_pad_that_was_off_can_come_back_by_itself(self):
        le = self.side(f"{BT}/bta/hh/bta_hh_le.cc")
        self.assertIn("if (p_cb->is_le_device && p_cb->app_id != 0 && !p_cb->in_bg_conn) {\n"
                      "      bta_hh_le_add_dev_bg_conn(p_cb);", le)
