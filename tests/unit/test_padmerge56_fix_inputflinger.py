"""padmerge56 fix round, cluster inputflinger + sepolicy + build (FINDINGS Nm4, Nm7, NB1).

What the AOSP patch ships for EventHub's player slots, the SELinux side of the slot
properties and slots file, and the Controller Enable product default:

- EventHub and gammapad parse a slot out of the phys the same way (differential
  host test over the two real headers: what gammapad writes, EventHub numbers).
- EventHub's own slot functions (closeStaleThimsySlotLocked, the numbering and its
  release) are cut out of the patch text and run on the host against a stub of
  EventHub's members: a stale slot device is closed and its number freed, a raw pad
  never frees a slot's number, a slot never frees a raw pad's.
- The SELinux rules: every new slot property has a context and a declared type, and
  exactly the domains that must write it do (Nano = bootanim for commands, gammapad
  for its answers), gammapad may rename its slots file.
- No source file outside Nano and gammapad names a slot
  property.
"""
import hashlib
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

from tests.unit.test_padmerge56 import GAMMAPAD, NANO, PATCH
from tests.unit.test_screen_arrangement import new_file
from tests.unit.padmerge56_tier import slow_tier

IF = "frameworks/native/services/inputflinger"
READER = f"{IF}/reader"
EVENTHUB_CPP = f"{READER}/EventHub.cpp"
EVENTHUB_H = f"{READER}/include/EventHub.h"
SLOT_H = f"{READER}/include/ThimsySlot.h"
SEPOLICY = "system/sepolicy/private"

CMD_PROPS = ("assign", "identify", "vibrate", "session")
STATE_PROPS = ("slots_gen", "pressed", "vibrated")


def section(patch, rel):
    """The postimage (context + added lines) of REL's section, hunks joined by a blank line;
    None when the patch has no section for REL."""
    out = None
    inside = False
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            if out is not None:
                break
            if line == f"diff --git a/{rel} b/{rel}":
                out = []
            continue
        if out is None:
            continue
        if line.startswith("@@ "):
            inside = True
            out.append("")
        elif inside and line[:1] in "+ ":
            out.append(line[1:])
    return None if out is None else "\n".join(out)


def function_text(text, signature):
    """The definition of SIGNATURE (a line that starts a top-level function) up to its closing
    brace at column 0."""
    lines = text.split("\n")
    start = next((i for i, line in enumerate(lines) if line.startswith(signature)), None)
    if start is None:
        raise AssertionError("no function " + signature)
    for end in range(start + 1, len(lines)):
        if lines[end] == "}":
            return "\n".join(lines[start:end + 1])
    raise AssertionError("function " + signature + " is not whole in the patch")


@slow_tier
class SlotParsing(unittest.TestCase):
    """EventHub numbers a slot from the phys exactly as gammapad writes it."""

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.slot_h = new_file(cls.patch, SLOT_H)
        cls.pad_slots_h = new_file(cls.patch, f"{GAMMAPAD}/PadSlots.h")
        cls.work = pathlib.Path(tempfile.mkdtemp(prefix="pm56-if-"))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def compile_run(self, name, source):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        self.assertIsNotNone(self.slot_h)
        self.assertIsNotNone(self.pad_slots_h)
        (self.work / "ThimsySlot.h").write_text(self.slot_h)
        (self.work / "PadSlots.h").write_text(self.pad_slots_h)
        cpp = self.work / (name + ".cpp")
        cpp.write_text(source)
        exe = self.work / name
        built = subprocess.run(["g++", "-std=c++17", "-fno-exceptions", "-Wall", "-Wextra", "-Werror",
                                "-I", str(self.work), str(cpp), "-o", str(exe)],
                               capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe)], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        return ran.stdout

    def test_eventhub_numbers_what_gammapad_writes(self):
        out = self.compile_run("agree", r'''
#include <cstdio>
#include <string>
#include <vector>
#include "ThimsySlot.h"
#include "PadSlots.h"
namespace th = android::thimsy;
namespace ps = android::padslots;
int main() {
    int bad = 0;
    // What gammapad writes for a slot is what EventHub reads back: slot N, id thimsy-player-N.
    for (int n = 0; n <= 20; ++n) {
        const int want = (n >= 1 && n <= 16) ? n : 0;
        if (th::thimsySlotFromPhys(ps::slotPhys(n), ps::kVendor, ps::kProduct) != want) {
            std::printf("PHYS %d\n", n); ++bad;
        }
        if (n >= 1 && n <= 16) {
            if (th::thimsySlotUniqueId(n) != "thimsy-player-" + std::to_string(n)) ++bad;
            // gammapad ships the descriptor table; EventHub hashes this raw string.
            std::printf("DESC %d %s %s\n", n, ps::slotDescriptor(n),
                        th::thimsySlotDescriptorRaw(n).c_str());
        }
    }
    if (th::kMaxPlayers != ps::kMaxPlayers || th::kSlotVendor != ps::kVendor ||
        th::kSlotProduct != ps::kProduct) { std::printf("CONSTANTS\n"); ++bad; }
    // Both parsers answer the same on every phys, good or bad, for the slot identity and others.
    const std::vector<std::string> physes = {
        "", "gammapad-virtual", "gammapad-virtual:", "gammapad-virtual:p", "gammapad-virtual:p0",
        "gammapad-virtual:p1", "gammapad-virtual:p01", "gammapad-virtual:p9", "gammapad-virtual:p10",
        "gammapad-virtual:p16", "gammapad-virtual:p17", "gammapad-virtual:p99", "gammapad-virtual:p100",
        "gammapad-virtual:p-1", "gammapad-virtual:p+1", "gammapad-virtual:p1 ", "gammapad-virtual:P1",
        "gammapad-virtual:p1x", "gammapad-virtual:q1", "xgammapad-virtual:p1", "usb-xhci/input0"};
    const uint16_t ids[][2] = {{0x045e, 0x0b13}, {0x045e, 0x0b20}, {0x045e, 0x02fd},
                               {0x054c, 0x0b13}, {0, 0}};
    for (const auto& phys : physes) {
        for (const auto& id : ids) {
            if (th::thimsySlotFromPhys(phys, id[0], id[1]) != ps::slotFromPhys(phys, id[0], id[1])) {
                std::printf("DIFF '%s' %04x:%04x\n", phys.c_str(), id[0], id[1]); ++bad;
            }
        }
    }
    std::printf("BAD %d\n", bad);
    return bad == 0 ? 0 : 1;
}
''')
        self.assertIn("BAD 0", out)
        descs = re.findall(r"^DESC (\d+) (\w+) (\S+)$", out, re.M)
        self.assertEqual(len(descs), 16)
        for n, shipped, raw in descs:
            self.assertEqual(raw, f":045e:0b13:uniqueId:thimsy-player-{n}")
            # The shipped constant is the sha1 EventHub's generateDescriptor computes.
            self.assertEqual(hashlib.sha1(raw.encode()).hexdigest(), shipped, n)

    def test_gammapad_sets_the_slot_phys_once_and_nothing_overwrites_it(self):
        """The gammapad side of the identity, from the patch text: the phys is set from the
        slot (mPhys) and the old fixed phys is gone (FINDINGS NB1: a later UI_SET_PHYS with
        'gammapad-virtual' made every slot look like no slot to EventHub). The behaviour is
        gammapad's cluster; this pins the contract EventHub relies on."""
        cpp = section(self.patch, f"{GAMMAPAD}/VirtualGamepad.cpp")
        self.assertIsNotNone(cpp)
        self.assertNotIn("UI_SET_PHYS, kPhysId", cpp)
        self.assertRegex(cpp, r"ioctl\(mFd, UI_SET_PHYS, mPhys\.c_str\(\)\)")


@slow_tier
class EventHubFunctions(unittest.TestCase):
    """The real EventHub slot functions, cut out of the patch, run against stub members."""

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.cpp = section(cls.patch, EVENTHUB_CPP)
        cls.header = section(cls.patch, EVENTHUB_H)
        cls.slot_h = new_file(cls.patch, SLOT_H)
        cls.work = pathlib.Path(tempfile.mkdtemp(prefix="pm56-if-"))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def test_patch_has_the_sections(self):
        self.assertIsNotNone(self.cpp)
        self.assertIsNotNone(self.header)
        self.assertIsNotNone(self.slot_h)

    def functions(self):
        return "\n\n".join(function_text(self.cpp, sig) for sig in (
            "int32_t EventHub::getNextControllerNumberLocked(",
            "void EventHub::releaseControllerNumberLocked(",
            "void EventHub::closeStaleThimsySlotLocked("))

    def run_harness(self, scenario):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        (self.work / "ThimsySlot.h").write_text(self.slot_h)
        source = r'''
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "ThimsySlot.h"

// Stubs for what EventHub.cpp gets from Android: logging, properties, mLock annotations.
// The log macros check their format strings against the arguments, as Android's do.
__attribute__((format(printf, 1, 2))) static void alog(const char*, ...) {}
#define ALOGI(...) alog(__VA_ARGS__)
#define ALOGE(...) alog(__VA_ARGS__)
#define ALOGE_IF(cond, ...) do { if (cond) alog(__VA_ARGS__); } while (0)
#define REQUIRES(x)
#define PROP_VALUE_MAX 92
static std::string gEnable;  // persist.gammaos.gamepad.enable, "" = unset
static int gPropertyReads = 0;
static int property_get(const char* key, char* value, const char* def) {
    ++gPropertyReads;
    if (std::strcmp(key, "persist.gammaos.gamepad.enable") != 0 || gEnable.empty()) {
        std::strcpy(value, def);
    } else {
        std::strcpy(value, gEnable.c_str());
    }
    return static_cast<int>(std::strlen(value));
}

namespace android {
using status_t = int;
struct EventHub {
    struct Device {
        int id = 0;
        struct { std::string name; } identifier;
        int controllerNumber = 0;
        int32_t thimsySlot = 0;
        bool fdOpen = true;
        void close() { fdOpen = false; }
    };
    thimsy::ControllerNumbers mControllerNumbers;
    std::unordered_map<int, std::unique_ptr<Device>> mDevices;
    std::vector<std::unique_ptr<Device>> mOpeningDevices;
    std::vector<std::unique_ptr<Device>> mClosingDevices;
    int mNextId = 1;
    int unregistered = 0;

    int32_t getNextControllerNumberLocked(const std::string& name);
    void releaseControllerNumberLocked(const Device& device);
    void closeStaleThimsySlotLocked(int32_t slot);
    status_t unregisterDeviceFromEpollLocked(Device&) { ++unregistered; return 0; }
    // EventHub::closeDeviceLocked's number handling (its other lines are not slot related);
    // the wiring (the call to releaseControllerNumberLocked) is pinned on the patch text.
    void closeDeviceLocked(Device& device) {
        releaseControllerNumberLocked(device);
        device.controllerNumber = 0;
        device.thimsySlot = 0;
        device.close();
        mClosingDevices.push_back(std::move(mDevices[device.id]));
        mDevices.erase(device.id);
    }
    // openDeviceLocked's slot lines: close the stale, make the device, number it.
    Device* open(const std::string& name, int slot, bool opening) {
        if (slot != 0) closeStaleThimsySlotLocked(slot);
        auto device = std::make_unique<Device>();
        device->id = mNextId++;
        device->identifier.name = name;
        device->thimsySlot = slot;
        if (device->thimsySlot != 0) {
            mControllerNumbers.markSlot(device->thimsySlot);
            device->controllerNumber = device->thimsySlot;
        } else {
            device->controllerNumber = getNextControllerNumberLocked(name);
        }
        Device* raw = device.get();
        if (opening) {
            mOpeningDevices.push_back(std::move(device));
        } else {
            mDevices[raw->id] = std::move(device);
        }
        return raw;
    }
    int numberOf(int id) { return mDevices.count(id) ? mDevices[id]->controllerNumber : -1; }
};

''' + self.functions() + r'''

}  // namespace android

using android::EventHub;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main() {
''' + scenario + r'''
    std::printf("FAILURES %d\n", failures);
    return failures == 0 ? 0 : 1;
}
'''
        cpp = self.work / "hub.cpp"
        cpp.write_text(source)
        exe = self.work / "hub"
        built = subprocess.run(["g++", "-std=c++17", "-fno-exceptions", "-Wall", "-Wextra", "-Werror",
                                "-I", str(self.work), str(cpp), "-o", str(exe)],
                               capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe)], capture_output=True, text=True)
        self.assertIn("FAILURES 0", ran.stdout + ran.stderr, ran.stdout + ran.stderr)

    def test_slot_numbers_and_enable(self):
        self.run_harness(r'''
    EventHub hub;
    // Controller Enable on: the raw built-in pad at boot takes 17, a slot takes its own number.
    gEnable = "1";
    auto* builtIn = hub.open("retrogame_joypad", 0, false);
    CHECK(builtIn->controllerNumber == 17);
    auto* p1 = hub.open("Thimsy Player 1", 1, false);
    auto* p2 = hub.open("Thimsy Player 2", 2, false);
    CHECK(p1->controllerNumber == 1 && p2->controllerNumber == 2);
    auto* usb = hub.open("Xbox Wireless Controller", 0, false);
    CHECK(usb->controllerNumber == 18);
    // Enable off / unset / "false": stock numbering from 1.
    for (const char* v : {"0", "false", ""}) {
        EventHub stock;
        gEnable = v;
        CHECK(stock.open("pad a", 0, false)->controllerNumber == 1);
        CHECK(stock.open("pad b", 0, false)->controllerNumber == 2);
    }
    // The property is read once per ordinary gamepad opened, never for a slot.
    gEnable = "1";
    EventHub counted;
    gPropertyReads = 0;
    counted.open("Thimsy Player 3", 3, false);
    CHECK(gPropertyReads == 0);
    counted.open("pad", 0, false);
    CHECK(gPropertyReads == 1);
''')

    def test_raw_pad_never_frees_a_slot_number_nor_the_reverse(self):
        self.run_harness(r'''
    EventHub hub;
    // Runtime switch-on (the known limit): a pad opened with enable off holds number 1.
    gEnable = "";
    auto* raw = hub.open("Xbox Wireless Controller", 0, false);
    CHECK(raw->controllerNumber == 1);
    gEnable = "1";
    auto* p1 = hub.open("Thimsy Player 1", 1, false);
    CHECK(p1->controllerNumber == 1);          // both report 1 until the raw pad is re-plugged
    // The raw pad closes: its number frees, the slot's bit stays.
    hub.closeDeviceLocked(*raw);
    CHECK(hub.mControllerNumbers.rawMask == 0u);
    CHECK(hub.mControllerNumbers.slotTaken(1));
    // The slot closes: slot mask empty; a raw pad opened later is 17+, not 1.
    int p1Id = p1->id;
    hub.closeDeviceLocked(*hub.mDevices[p1Id]);
    CHECK(hub.mControllerNumbers.slotMask == 0u);
    CHECK(hub.open("pad", 0, false)->controllerNumber == 17);
    // A raw pad holding number 1 is not freed by a slot 1 closing.
    EventHub other;
    gEnable = "";
    auto* r2 = other.open("pad", 0, false);
    gEnable = "1";
    auto* s1 = other.open("Thimsy Player 1", 1, false);
    other.closeDeviceLocked(*s1);
    CHECK(other.mControllerNumbers.rawMask == 1u);
    CHECK(other.numberOf(r2->id) == 1);
''')

    def test_stale_slot_device_is_closed_first_and_its_number_freed(self):
        self.run_harness(r'''
    EventHub hub;
    gEnable = "1";
    auto* old3 = hub.open("Thimsy Player 3", 3, false);
    const int oldId = old3->id;
    hub.open("Thimsy Player 2", 2, false);
    hub.unregistered = 0;
    // The same slot opens again before the old one went away (gammapad re-created it).
    auto* new3 = hub.open("Thimsy Player 3", 3, false);
    CHECK(hub.mDevices.count(oldId) == 0);                 // the stale device is gone
    CHECK(hub.mClosingDevices.size() == 1);                // reported as removed, not silently
    CHECK(hub.mClosingDevices[0]->id == oldId);
    CHECK(hub.mClosingDevices[0]->thimsySlot == 0);
    CHECK(hub.mDevices.count(new3->id) == 1);
    CHECK(new3->controllerNumber == 3);
    // One bit per slot, nobody else's disturbed: slots 2 and 3 are taken, nothing else.
    CHECK(hub.mControllerNumbers.slotMask == ((1u << 1) | (1u << 2)));
    CHECK(hub.mControllerNumbers.rawMask == 0u);
    // A device of another slot is never touched.
    CHECK(hub.mDevices.size() == 2);
''')

    def test_stale_slot_still_opening_is_dropped_silently(self):
        self.run_harness(r'''
    EventHub hub;
    gEnable = "1";
    hub.open("Thimsy Player 5", 5, true);       // opened, not yet reported as added
    hub.open("pad", 0, true);                   // an unrelated opening pad stays
    CHECK(hub.mOpeningDevices.size() == 2);
    hub.unregistered = 0;
    auto* again = hub.open("Thimsy Player 5", 5, false);
    CHECK(hub.mOpeningDevices.size() == 1);     // the stale opening one is dropped
    CHECK(hub.mOpeningDevices[0]->thimsySlot == 0);
    CHECK(hub.mClosingDevices.empty());         // never reported, so never reported removed
    CHECK(hub.unregistered == 1);
    CHECK(again->controllerNumber == 5);
    CHECK(hub.mControllerNumbers.slotMask == (1u << 4));   // its bit freed, then marked once
    // The replacement can still be dropped before it is numbered (not a gamepad after all):
    // the stale one's bit must not stay taken for good.
    EventHub dropped;
    dropped.open("Thimsy Player 7", 7, true);
    CHECK(dropped.mControllerNumbers.slotTaken(7));
    dropped.closeStaleThimsySlotLocked(7);
    CHECK(dropped.mOpeningDevices.empty());
    CHECK(dropped.mControllerNumbers.slotMask == 0u);
''')

    def test_numbers_fill_up_to_32_and_then_zero(self):
        self.run_harness(r'''
    EventHub hub;
    gEnable = "1";
    for (int n = 17; n <= 32; ++n) CHECK(hub.open("pad", 0, false)->controllerNumber == n);
    CHECK(hub.open("pad", 0, false)->controllerNumber == 0);
    // A pad with number 0 gives nothing back (and takes nothing from a slot).
    auto* p4 = hub.open("Thimsy Player 4", 4, false);
    hub.closeDeviceLocked(*hub.mDevices[hub.mNextId - 2]);   // the number-0 pad
    CHECK(hub.mControllerNumbers.slotTaken(4) && p4->controllerNumber == 4);
    CHECK(hub.mControllerNumbers.rawMask == 0xffff0000u);
''')

    def test_wiring_in_the_patch(self):
        """What cannot run on the host: EventHub calls the helpers at the right places."""
        cpp, header = self.cpp, self.header
        for needle in (
                # identity before the descriptor, stale closed before the nonce could apply
                "thimsy::thimsySlotFromPhys(identifier.location, identifier.vendor, identifier.product);",
                "closeStaleThimsySlotLocked(thimsySlot);",
                "identifier.uniqueId = thimsy::thimsySlotUniqueId(thimsySlot);",
                "device->thimsySlot = thimsySlot;",
                # numbering by slot, the raw path through the one property read
                "mControllerNumbers.markSlot(device->thimsySlot);",
                "device->controllerNumber = device->thimsySlot;",
                "mControllerNumbers.nextRaw(thimsy::thimsyControllerEnableOn(enable))",
                'property_get("persist.gammaos.gamepad.enable", enable, "");',
                # release by slot or number, on close and when the open is abandoned
                "mControllerNumbers.release(device.thimsySlot, device.controllerNumber);",
                "releaseControllerNumberLocked(device);",
                "releaseControllerNumberLocked(*device);",
        ):
            self.assertIn(needle, cpp, needle)
        # the unread mask and the second copy of the rules are gone
        for gone in ("mSlotNumbers", "isFull()", "markFirstUnmarkedBit", "clearBit("):
            self.assertNotIn(gone, cpp, gone)
            self.assertNotIn(gone, header, gone)
        self.assertIn("thimsy::ControllerNumbers mControllerNumbers;", header)
        self.assertIn("int32_t thimsySlot = 0;", header)
        self.assertIn('#include "ThimsySlot.h"', header)
        # Order inside openDeviceLocked: the slot identity is set before the descriptor.
        self.assertLess(cpp.index("closeStaleThimsySlotLocked(thimsySlot);"),
                        cpp.index("assignDescriptorLocked(identifier);"))
        # The property read is once per ordinary gamepad opened: it sits in the numbering
        # function only, never in a per-event path.
        self.assertEqual(cpp.count("property_get("), 1)

    def test_android_bp_lists_the_test(self):
        bp = section(self.patch, f"{IF}/tests/Android.bp")
        self.assertIsNotNone(bp)
        self.assertIn('"ThimsySlot_test.cpp",', bp)


class Selinux(unittest.TestCase):
    """The slot properties' contexts, types and grants (FINDINGS Nm4)."""

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.files = {name: section(cls.patch, f"{SEPOLICY}/{name}")
                     for name in ("property_contexts", "property.te", "bootanim.te",
                                  "gammapad.te", "system_server.te")}

    def test_sections_exist_and_are_ascii(self):
        for name, text in self.files.items():
            self.assertIsNotNone(text, name)
            # Policy files go through m4 and python tools: keep them ASCII.
            self.assertTrue(text.isascii(), name)

    def types(self):
        contexts = {}
        for m in re.finditer(r"(?m)^(sys\.gammaos\.gamepad\.\w+)\s+u:object_r:(\w+):s0\s+(exact|prefix)$",
                             self.files["property_contexts"]):
            contexts[m.group(1)] = (m.group(2), m.group(3))
        return contexts

    def test_every_slot_property_has_an_exact_context_of_a_declared_type(self):
        contexts = self.types()
        declared = set(re.findall(r"(?m)^type (\w+), property_type;", self.files["property.te"]))
        want = {f"sys.gammaos.gamepad.{p}": "gammaos_gamepad_cmd_prop" for p in CMD_PROPS}
        want.update({f"sys.gammaos.gamepad.{p}": "gammaos_gamepad_state_prop" for p in STATE_PROPS})
        self.assertEqual({k: v[0] for k, v in contexts.items()}, want)
        for prop, (typ, mode) in contexts.items():
            self.assertEqual(mode, "exact", prop)   # a prefix would label other keys too
            self.assertIn(typ, declared, prop)

    def grants(self):
        """(macro, type) -> the domains the patch grants it to, from the three domain files."""
        found = {}
        for name in ("bootanim.te", "gammapad.te", "system_server.te"):
            domain = name[:-3]
            for macro, dom, typ in re.findall(r"(?m)^(set_prop|get_prop)\((\w+), (\w+)\)$",
                                              self.files[name]):
                if dom == domain:
                    found.setdefault((macro, typ), set()).add(dom)
        return found

    def test_exactly_the_right_domains_write_and_read(self):
        found = self.grants()
        cmd, state = "gammaos_gamepad_cmd_prop", "gammaos_gamepad_state_prop"
        # Nano (bootanim, which also runs drastic-nano) sets commands; gammapad reads them.
        self.assertEqual(found[("set_prop", cmd)], {"bootanim"})
        self.assertEqual(found[("get_prop", cmd)], {"gammapad"})
        # gammapad sets its answers; Nano reads them. system_server reads none (IF-1): PhoneWindowManager
        # decides by device name, controller number and init.svc.gammapad, so it has no grant.
        self.assertEqual(found[("set_prop", state)], {"gammapad"})
        self.assertEqual(found[("get_prop", state)], {"bootanim"})

    def test_neverallows_state_who_sets(self):
        text = self.files["property.te"]
        self.assertIn("neverallow { domain -init -vendor_init -bootanim } "
                      "gammaos_gamepad_cmd_prop:property_service set;", text)
        self.assertIn("neverallow { domain -init -vendor_init -gammapad } "
                      "gammaos_gamepad_state_prop:property_service set;", text)

    def test_gammapad_may_write_and_rename_the_slots_file(self):
        te = self.files["gammapad.te"]
        grants = " ".join(re.findall(r"allow gammapad system_data_file:file \{([^}]*)\};", te)).split()
        # open + write the temp file, chmod it 0644, rename over the old file (unlinking it)
        for perm in ("create", "write", "open", "read", "unlink", "getattr", "rename", "setattr"):
            self.assertIn(perm, grants, perm)
        dirs = " ".join(re.findall(r"allow gammapad system_data_file:dir \{([^}]*)\};", te)).split()
        for perm in ("write", "add_name", "remove_name", "search"):
            self.assertIn(perm, dirs, perm)

    def test_only_the_granted_domains_sources_touch_a_slot_property(self):
        """Every file the patch adds that names a slot property belongs to a domain that has the
        grant: commands are Nano's (bootanim) and gammapad's; answers are gammapad's and Nano's
        (system_server has no grant, IF-1). Tests and docs excepted."""
        touching = {}
        current = None
        for line in self.patch.split("\n"):
            if line.startswith("+++ b/"):
                current = line[6:]
            elif line.startswith("+") and current:
                for prop in CMD_PROPS + STATE_PROPS:
                    if f"sys.gammaos.gamepad.{prop}" in line:
                        touching.setdefault(prop, set()).add(current)
        self.assertEqual(set(touching), set(CMD_PROPS + STATE_PROPS))
        def allowed(prop, path):
            if "/test/" in path or path.startswith(SEPOLICY) or path.endswith(".md"):
                return True
            return path.startswith(f"{NANO}/") or path.startswith(f"{GAMMAPAD}/")
        for prop, paths in touching.items():
            for path in paths:
                self.assertTrue(allowed(prop, path), (prop, path))


class ProductDefault(unittest.TestCase):
    def test_controller_enable_is_on_by_default_in_the_product_properties(self):
        text = section(PATCH.read_text(errors="replace"), "device/phh/treble/base.mk")
        self.assertIsNotNone(text)
        block = text.split("PRODUCT_PRODUCT_PROPERTIES += \\", 1)[1]
        self.assertIn("persist.gammaos.gamepad.enable=1 \\", block)
        # A persist property in a product file is only the default: a stored value wins, so the
        # user's Off is kept (owner decision Q2). Never an ro. property.
        self.assertNotIn("ro.gammaos.gamepad.enable", text)


if __name__ == "__main__":
    unittest.main()
