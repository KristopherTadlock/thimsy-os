"""Thimsy's patch 0109 to the RK3566's USB PHY driver: the driver's own charger detection and OTG
functions, taken from the patched source and built for the host with registers, works and extcon
stubbed (CU-MTP-GAME).

Needs gcc, GNU patch and THIMSY_KERNEL_TARBALL (linux-7.3.5.tar.xz); skipped without them.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
PATCH = (LINUX / "gpl" / "board" / "rk3566" / "linux" / "patches"
         / "0109-phy-rockchip-inno-usb2-a-second-run-keeps-charger-detection.patch")
SOURCE = "drivers/phy/rockchip/phy-rockchip-inno-usb2.c"
TARBALL = os.environ.get("THIMSY_KERNEL_TARBALL", "")
CC = shutil.which("gcc")

FUNCTIONS = ["rockchip_usb2phy_exit", "rockchip_usb2phy_otg_sm_work", "rockchip_chg_enable_dcd",
             "rockchip_chg_enable_primary_det", "rockchip_chg_enable_secondary_det",
             "rockchip_chg_detect_abort", "rockchip_chg_detect_work"]

STUBS = r"""
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#define HZ 250
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define dev_dbg(...) do { } while (0)
#define OTG_SCHEDULE_DELAY HZ
#define fallthrough __attribute__((__fallthrough__))

enum power_supply_type { POWER_SUPPLY_TYPE_UNKNOWN, POWER_SUPPLY_TYPE_USB,
                         POWER_SUPPLY_TYPE_USB_DCP, POWER_SUPPLY_TYPE_USB_CDP };
enum usb_dr_mode { USB_DR_MODE_UNKNOWN, USB_DR_MODE_HOST, USB_DR_MODE_PERIPHERAL,
                   USB_DR_MODE_OTG };
enum { OTG_STATE_UNDEFINED, OTG_STATE_B_IDLE, OTG_STATE_B_PERIPHERAL, OTG_STATE_A_HOST };
enum { USB2PHY_PORT_OTG, USB2PHY_PORT_HOST };
enum { EXTCON_USB, EXTCON_USB_HOST, EXTCON_CHG_USB_SDP, EXTCON_CHG_USB_CDP,
       EXTCON_CHG_USB_DCP, EXTCON_COUNT };

struct work_struct { bool pending; };
struct delayed_work { struct work_struct work; };
struct device { void *data; struct device *parent; };
struct phy { struct device dev; void *data; };

/* A register field is one bool, named by the pointer the driver passes. */
struct usb2phy_reg { bool on; };
struct chg_det { struct usb2phy_reg opmode, cp_det, dcp_det, dp_det, idm_sink_en,
                 idp_sink_en, idp_src_en, rdm_pdwn_en, vdm_src_en, vdp_src_en; };
struct phy_cfg { struct chg_det chg_det; };
struct port_cfg { struct usb2phy_reg utmi_bvalid; };
"""

HARNESS_TYPES = r"""
struct rockchip_usb2phy_port {
    struct phy *phy;
    unsigned int port_id;
    bool suspended, vbus_attached;
    struct port_cfg *port_cfg;
    struct delayed_work chg_work, otg_sm_work, sm_work;
    enum usb_dr_mode mode;
    int state;
};
struct rockchip_usb2phy {
    void *grf, *edev;
    enum usb_chg_state chg_state;
    enum power_supply_type chg_type;
    unsigned char dcd_retries;
    struct phy_cfg *phy_cfg;
};

static int extcon[EXTCON_COUNT];
static void *dev_get_drvdata(struct device *d) { return d->data; }
static void *phy_get_drvdata(struct phy *p) { return p->data; }
static bool property_enabled(void *g, struct usb2phy_reg *r) { return r->on; }
static int property_enable(void *g, struct usb2phy_reg *r, bool en) { r->on = en; return 0; }
static void schedule_delayed_work(struct delayed_work *w, unsigned long d) { w->work.pending = true; }
static void cancel_delayed_work_sync(struct delayed_work *w) { w->work.pending = false; }
static int extcon_get_state(void *e, int id) { return extcon[id]; }
static void extcon_set_state_sync(void *e, int id, bool on) { extcon[id] = on; }
static int rockchip_usb2phy_power_on(struct phy *p)
{ ((struct rockchip_usb2phy_port *)p->data)->suspended = false; return 0; }
static int rockchip_usb2phy_power_off(struct phy *p)
{ ((struct rockchip_usb2phy_port *)p->data)->suspended = true; return 0; }
static const char *chg_to_string(enum power_supply_type t) { return ""; }
"""

MAIN = r"""
static struct phy_cfg cfg;
static struct port_cfg pcfg;
static struct rockchip_usb2phy rphy = { .edev = &rphy, .phy_cfg = &cfg };
static struct device parent = { .data = &rphy };
static struct phy phy;
static struct rockchip_usb2phy_port port = {
    .phy = &phy, .port_cfg = &pcfg, .mode = USB_DR_MODE_PERIPHERAL, .suspended = true,
};

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "failed: %s (line %d)\n", #c, __LINE__); \
                      exit(1); } } while (0)

static void otg(void) { rockchip_usb2phy_otg_sm_work(&port.otg_sm_work.work); }
static void chg_step(void)
{
    port.chg_work.work.pending = false;
    rockchip_chg_detect_work(&port.chg_work.work);
}
static void chg_finish(void)
{
    for (int i = 0; i < 20 && port.chg_work.work.pending; i++)
        chg_step();
    CHECK(!port.chg_work.work.pending);
}
static bool sources_off(void)
{
    struct chg_det *c = &cfg.chg_det;
    return !(c->idm_sink_en.on || c->idp_sink_en.on || c->idp_src_en.on ||
             c->rdm_pdwn_en.on || c->vdm_src_en.on || c->vdp_src_en.on);
}
static void check_computer(void)
{
    CHECK(extcon[EXTCON_CHG_USB_SDP] && extcon[EXTCON_USB]);
    CHECK(port.vbus_attached && port.state == OTG_STATE_B_PERIPHERAL);
}

int main(int argc, char **argv)
{
    int test = atoi(argv[1]);
    phy.dev.parent = &parent;
    phy.data = &port;
    pcfg.utmi_bvalid.on = true;
    cfg.chg_det.dp_det.on = true;       /* a computer: data contact, no charger answer */

    otg();                              /* VBUS: detection is asked for */
    CHECK(port.chg_work.work.pending);
    chg_step();                         /* detection is running */

    if (test == 1) {                    /* a second run, then the detection ends */
        otg();
        CHECK(!port.vbus_attached);
        chg_finish();
        check_computer();
    } else if (test == 2) {             /* phy exit during the detection, then init */
        rockchip_usb2phy_exit(&phy);
        CHECK(sources_off() && cfg.chg_det.opmode.on);
        CHECK(rphy.chg_state == USB_CHG_STATE_UNDEFINED);
        otg();
        chg_finish();
        check_computer();
    } else if (test == 3) {             /* phy exit after the detection keeps its result */
        chg_finish();
        rockchip_usb2phy_exit(&phy);
        CHECK(rphy.chg_state == USB_CHG_STATE_DETECTED);
        check_computer();
    } else if (test == 4) {             /* the cable is pulled during the detection */
        pcfg.utmi_bvalid.on = false;
        otg();
        chg_finish();
        CHECK(!port.vbus_attached && !extcon[EXTCON_USB] && !extcon[EXTCON_CHG_USB_SDP]);
        CHECK(rphy.chg_state == USB_CHG_STATE_UNDEFINED);
        pcfg.utmi_bvalid.on = true;     /* and put back */
        otg();
        chg_finish();
        check_computer();
    }
    return 0;
}
"""


def block(source: str, start: str) -> str:
    """The definition that begins with a line matching `start`, to its closing brace."""
    found = re.search(start + r".*?^}[^\n]*\n", source, re.M | re.S)
    if not found:
        raise AssertionError("not in the driver: " + start)
    return found.group(0)


@unittest.skipUnless(CC and shutil.which("patch") and os.path.isfile(TARBALL),
                     "needs gcc, patch and THIMSY_KERNEL_TARBALL")
class ChargerDetectionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        tmp = Path(cls.tmp.name)
        target = tmp / SOURCE
        target.parent.mkdir(parents=True)
        with tarfile.open(TARBALL) as tar:
            target.write_bytes(tar.extractfile("linux-7.3.5/" + SOURCE).read())
        subprocess.run(["patch", "-p1", "-F0", "-s", "-d", str(tmp), "-i", str(PATCH)], check=True)
        source = target.read_text(encoding="utf-8")
        parts = [STUBS, block(source, r"^enum usb_chg_state \{"), HARNESS_TYPES,
                 "".join(re.findall(r"^#define CHG_\w+\t.*\n", source, re.M))]
        parts += [block(source, r"^static (?:int|void) %s\([^;{]*\)\n\{" % name)
                  for name in FUNCTIONS[1:]]
        parts += [block(source, r"^static int %s\([^;{]*\)\n\{" % FUNCTIONS[0]), MAIN]
        unit = tmp / "harness.c"
        unit.write_text("\n".join(parts), encoding="utf-8")
        cls.exe = tmp / "harness"
        subprocess.run([CC, "-std=gnu11", "-o", str(cls.exe), str(unit)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_case(self, number):
        done = subprocess.run([str(self.exe), str(number)], capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)

    def test_a_second_run_during_detection_still_announces_the_computer(self):
        self.run_case(1)

    def test_phy_exit_during_detection_does_not_strand_it(self):
        self.run_case(2)

    def test_phy_exit_after_detection_keeps_the_result(self):
        self.run_case(3)

    def test_a_cable_pulled_during_detection_is_not_announced(self):
        self.run_case(4)


if __name__ == "__main__":
    unittest.main()
