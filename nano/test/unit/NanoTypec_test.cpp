#include <gtest/gtest.h>

#include "NanoTypec.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace android;

namespace {

typec::View view(bool partner, const char* role, const char* pd, const char* type = "dual", bool plugged = true,
                 bool dp = false) {
    typec::View v;
    v.plugged = plugged || partner;
    v.partner = partner;
    v.powerRole = role;
    // The roles go together until a dock swaps the data role: source and host, sink and device.
    v.dataRole = v.powerRole == "sink" ? "device" : v.powerRole == "source" ? "host" : "";
    v.pd = pd;
    v.portType = type;
    v.displayPort = dp;
    v.dpCapable = true;
    v.partnerForMs = partner ? typec::kHostWaitMs : 0;   // past the wait for a computer to enumerate
    return v;
}

}  // namespace

TEST(Typec, CurrentChoiceIsTheBracketedOne) {
    EXPECT_EQ(typec::current("source [sink]"), "sink");
    EXPECT_EQ(typec::current("[dual] source sink"), "dual");
    EXPECT_EQ(typec::current("[source] sink"), "source");
    EXPECT_EQ(typec::current("source sink"), "");
    EXPECT_EQ(typec::current(""), "");
}

TEST(Typec, PicksThePortThatNegotiates) {
    // The RG Cube: the PMIC's port (sees the plug, cannot negotiate or be set) and the PD port.
    EXPECT_EQ(typec::pdPort({{"port0", false, "0.0"}, {"port1", true, "3.0"}}), "port1");
    EXPECT_EQ(typec::pdPort({{"port1", true, "3.0"}, {"port0", false, "0.0"}}), "port1");
    EXPECT_EQ(typec::pdPort({{"port0", true, "0.0"}}), "");   // settable but no PD: nothing to negotiate with
    EXPECT_EQ(typec::pdPort({{"port0", false, "2.0"}}), "");  // read-only
    EXPECT_EQ(typec::pdPort({}), "");
    EXPECT_EQ(typec::pdPort({{"port0", true, "0"}, {"port1", true, "3"}}), "port1");   // older kernels: "%d"
}

TEST(Typec, OffersPowerToAPartnerThatDidNotNegotiate) {
    const typec::Step s = typec::step(view(true, "sink", "no"), "", 1000, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "source");
    EXPECT_EQ(s.state, "flip:1000");
}

TEST(Typec, LeavesEverythingElseAlone) {
    EXPECT_EQ(typec::step(view(true, "sink", "yes"), "", 1000, 0).write, nullptr);    // a PD charger
    EXPECT_EQ(typec::step(view(true, "sink", ""), "", 1000, 0).write, nullptr);       // PD unknown
    EXPECT_EQ(typec::step(view(true, "source", "no"), "", 1000, 0).write, nullptr);   // the Cube supplies already
    EXPECT_EQ(typec::step(view(false, "sink", ""), "", 1000, 0).write, nullptr);      // still negotiating
    EXPECT_EQ(typec::step(view(true, "sink", "no", "sink"), "", 1000, 0).write, nullptr);   // not dual role
    typec::View pc = view(true, "sink", "no");
    pc.host = true;   // a computer is connected: file transfer is not interrupted
    EXPECT_EQ(typec::step(pc, "", 1000, 0).write, nullptr);
    typec::View applying = view(true, "sink", "no");
    applying.hold = true;   // the USB mode is being applied: wait
    EXPECT_EQ(typec::step(applying, "", 1000, 0).write, nullptr);
    EXPECT_EQ(typec::step(applying, "", 1000, 0).state, "");
    typec::View low = view(true, "sink", "no");
    low.batteryLow = true;
    EXPECT_EQ(typec::step(low, "", 1000, 0).write, nullptr);
    typec::View other = view(true, "sink", "no");
    other.dpCapable = false;   // a device with no picture over USB-C
    EXPECT_EQ(typec::step(other, "", 1000, 0).write, nullptr);
}

TEST(Typec, KeepsTheSourceRoleWithAMonitor) {
    EXPECT_EQ(typec::step(view(false, "source", ""), "flip:1000", 2000, 0).write, nullptr);   // re-attaching
    EXPECT_EQ(typec::step(view(true, "sink", "no", "source"), "flip:1000", 1200, 0).write, nullptr);
    // Negotiated, the DisplayPort mode not shown yet: waits.
    EXPECT_EQ(typec::step(view(true, "source", "yes", "source"), "flip:1000", 8000, 0).write, nullptr);
    EXPECT_EQ(typec::step(view(true, "source", "", "source"), "flip:1000", 8000, 0).write, nullptr);
    const typec::Step s = typec::step(view(true, "source", "yes", "source", true, true), "flip:1000", 8500, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "dual");
    EXPECT_EQ(s.state, "kept:8500");
}

TEST(Typec, GivesTheSourceRoleBackToWhatIsNoMonitor) {
    // Took power without negotiating (a cheap power bank): at once.
    typec::Step s = typec::step(view(true, "source", "no", "source"), "flip:1000", 2500, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "sink");
    EXPECT_EQ(s.state, "sink:2500");
    // Negotiated but never showed DisplayPort (a phone): at the deadline.
    s = typec::step(view(true, "source", "yes", "source"), "flip:1000", 1000 + typec::kFlipSinkMs, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "sink");
    EXPECT_EQ(typec::step(view(false, "", "", "sink"), "sink:2500", 3000, 0).write, nullptr);
    s = typec::step(view(true, "sink", "no", "sink"), "sink:2500", 4000, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "dual");
    EXPECT_EQ(s.state, "tried:4000");
    s = typec::step(view(false, "", "", "sink"), "sink:2500", 2500 + typec::kSinkWaitMs, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "dual");
}

TEST(Typec, WaitsLongerWhileSomethingIsAttached) {
    // Something attached to the source-only port takes up to ~7 s to settle as a sink.
    EXPECT_EQ(typec::step(view(false, "source", "", "source", true), "flip:1000", 1000 + typec::kFlipWaitMs, 0).write,
              nullptr);
    EXPECT_STREQ(typec::step(view(false, "source", "", "source", true), "flip:1000", 1000 + typec::kFlipSinkMs, 0).write,
                 "dual");
}

TEST(Typec, BackToDualWhenNothingTakesPower) {
    EXPECT_EQ(typec::step(view(false, "source", "", "dual", false), "flip:1000", 1000 + typec::kFlipWaitMs - 1, 1100)
                  .write,
              nullptr);
    const typec::Step s =
        typec::step(view(false, "source", "", "dual", false), "flip:1000", 1000 + typec::kFlipWaitMs, 1100);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "dual");
    EXPECT_EQ(s.state, "tried:" + std::to_string(1000 + typec::kFlipWaitMs));
    // A time from later (another clock) or a garbled property does not keep the port one-role.
    EXPECT_STREQ(typec::step(view(false, "source", ""), "flip:9000", 1000, 0).write, "dual");
    EXPECT_STREQ(typec::step(view(false, "source", ""), "flip:", 1000, 0).write, "dual");
    EXPECT_STREQ(typec::step(view(false, "", ""), "sink:x", 1000, 0).write, "dual");
}

TEST(Typec, OnceUntilAnUnplug) {
    // The charger is back as the source after the try: not tried again.
    EXPECT_EQ(typec::step(view(true, "sink", "no"), "tried:6000", 9000, 0).write, nullptr);
    EXPECT_EQ(typec::step(view(true, "sink", "no"), "tried:6000", 9000, 0).state, "tried:6000");
    // Out briefly is not an unplug; out kUnplugMs (after the try has settled) is.
    const int64_t out = 6000 + typec::kSettleMs + 1000;
    EXPECT_EQ(typec::step(view(false, "", "", "dual", false), "tried:6000", out + typec::kUnplugMs - 1, out).state,
              "tried:6000");
    EXPECT_EQ(typec::step(view(false, "", "", "dual", false), "tried:6000", out + typec::kUnplugMs, out).state, "");
    // Out since before the try ended counts only from when it settled.
    EXPECT_EQ(typec::step(view(false, "", "", "dual", false), "tried:6000", 6000 + typec::kSettleMs, 5000).state,
              "tried:6000");
}

TEST(Typec, AChargerIsTriedOnceNotOverAndOver) {
    // A non-PD charger: the PD port's partner appears only once its hard resets end (~6 s), the flip
    // finds nothing, and the plug is out during the flip itself. The time out during the flip must not
    // count as an unplug after it.
    int64_t now = 10000;
    std::string state;
    typec::Step s = typec::step(view(true, "sink", "no"), state, now, 0);
    ASSERT_STREQ(s.write, "source");
    state = s.state;
    const int64_t outSince = now + 100;   // the charger cannot attach to a source-only port
    now += typec::kFlipWaitMs;
    s = typec::step(view(false, "", "", "source", false), state, now, outSince);
    ASSERT_STREQ(s.write, "dual");
    state = s.state;
    // The plug is seen again within a second of dual role; the PD partner some 6 s later.
    s = typec::step(view(false, "", "", "dual", false), state, now + 900, outSince);
    EXPECT_EQ(s.state, state);
    for (int64_t t = now + 1000; t < now + 7000; t += 500) {
        s = typec::step(view(t >= now + 6000, "sink", "no", "dual", true), state, t, 0);
        EXPECT_EQ(s.write, nullptr) << t;
        EXPECT_EQ(s.state, state) << t;
    }
}

TEST(Typec, AComputerSeenOnceIsLeftAloneAllPlugInLong) {
    typec::View pc = view(false, "", "", "dual", true);
    pc.host = true;   // seen before the PD port's partner settles
    typec::Step s = typec::step(pc, "", 1000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "tried:1000");
    // Later its link is down (MTP set up again, the computer asleep): still left alone.
    s = typec::step(view(true, "sink", "no"), s.state, 7000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "tried:1000");
}

TEST(Typec, AMonitorReseatedAtOnceIsTriedAgain) {
    std::string state = "kept:5000";
    EXPECT_EQ(typec::step(view(true, "source", "yes", "dual", true, true), state, 6000, 0).state, state);
    // Its PD partner gone, however briefly, once settled: the next plug-in is tried.
    EXPECT_EQ(typec::step(view(false, "", "", "dual", true), state, 5000 + typec::kSettleMs - 1, 0).state, state);
    EXPECT_EQ(typec::step(view(false, "", "", "dual", true), state, 5000 + typec::kSettleMs, 0).state, "");
}

TEST(Typec, AMonitorPluggedInAgainIsTriedAgain) {
    std::string state = "tried:5000";
    typec::Step s = typec::step(view(true, "source", "yes", "dual", true, true), state, 20000, 0);   // working
    EXPECT_EQ(s.state, state);
    s = typec::step(view(false, "", "", "dual", false), state, 30000 + typec::kUnplugMs, 30000);   // unplugged
    EXPECT_EQ(s.state, "");
    s = typec::step(view(true, "sink", "no"), "", 40000, 0);   // plugged in again, the monitor supplying
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "source");
}

TEST(Typec, FindsThePdPortByWhatItCanDo) {
    // The dock device tree's c2c mode: the PMIC registers no port, so the PD port alone, as port0.
    EXPECT_EQ(typec::pdPort({{"port0", true, "3.0"}}), "port0");
    EXPECT_EQ(typec::pdPort({{"port2", true, "2.0"}}), "port2");
    // The data role file reads like the power role's.
    EXPECT_EQ(typec::current("host [device]"), "device");
    EXPECT_EQ(typec::current("[host] device"), "host");
}

TEST(Typec, LeavesDocksAlone) {
    typec::View dock = view(true, "sink", "yes");
    dock.dataRole = "host";   // a PD dock that powers the Cube and made it the USB host
    typec::Step s = typec::step(dock, "", 1000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "tried:1000");
    // A dock that powers the Cube as a host without PD: never made source-only.
    typec::View plain = view(true, "sink", "no");
    plain.dataRole = "host";
    s = typec::step(plain, "", 1000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "tried:1000");
    // A PD charger (the Cube a USB device): left alone too, once per plug-in.
    typec::View charger = view(true, "sink", "yes");
    charger.dataRole = "device";
    s = typec::step(charger, "", 1000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "tried:1000");
    EXPECT_EQ(typec::step(charger, s.state, 9000, 0).state, "tried:1000");
    // Something that powers the Cube as a device without PD is still offered power.
    typec::View monitor = view(true, "sink", "no");
    monitor.dataRole = "device";
    s = typec::step(monitor, "", 1000, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "source");
    // Not settled yet (no partner on the PD port): nothing decided.
    typec::View early = view(false, "sink", "");
    early.dataRole = "host";
    EXPECT_EQ(typec::step(early, "", 1000, 0).state, "");
}

TEST(Typec, ADockBackDuringTheTryEndsIt) {
    // The port is source-only, yet the partner comes back powering the Cube as its USB host.
    typec::View dock = view(true, "sink", "yes", "source");
    dock.dataRole = "host";
    typec::Step s = typec::step(dock, "flip:1000", 3000, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "dual");
    EXPECT_EQ(s.state, "tried:3000");
    ASSERT_NE(s.log, nullptr);
    EXPECT_NE(std::string(s.log).find("a dock powers the Cube"), std::string::npos);
    // Then left alone until an unplug.
    dock.portType = "dual";
    EXPECT_EQ(typec::step(dock, s.state, 8000, 0).write, nullptr);
    EXPECT_EQ(typec::step(dock, s.state, 8000, 0).state, "tried:3000");
    // A sink as a USB device during the try is the try's own re-attach: it waits as before.
    typec::View device = view(true, "sink", "no", "source");
    device.dataRole = "device";
    EXPECT_EQ(typec::step(device, "flip:1000", 1200, 0).write, nullptr);
    EXPECT_EQ(typec::step(device, "flip:1000", 1200, 0).state, "flip:1000");
}

TEST(Typec, ANewPartnerGetsTimeToEnumerateFirst) {
    // A computer on a USB-A to C cable: no PD, so it looks like a monitor until it enumerates the Cube.
    typec::View pc = view(true, "sink", "no");
    pc.partnerForMs = 500;
    typec::Step s = typec::step(pc, "", 1500, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "");
    pc.partnerForMs = typec::kHostWaitMs - 1;
    EXPECT_EQ(typec::step(pc, "", 5000, 0).write, nullptr);
    // It did, within the wait: left alone all plug-in long.
    pc.host = true;
    s = typec::step(pc, "", 5000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "tried:5000");
    pc.host = false;   // its link down later (MTP set up again): still left alone
    pc.partnerForMs = 60000;
    EXPECT_EQ(typec::step(pc, s.state, 61000, 0).write, nullptr);
    // A monitor is tried once the wait is over.
    typec::View monitor = view(true, "sink", "no");
    monitor.partnerForMs = typec::kHostWaitMs;
    EXPECT_STREQ(typec::step(monitor, "", 5000, 0).write, "source");
}

TEST(Typec, AComputerWaitsForTheUsbMode) {
    // A computer's USB-C port without PD (Type-C current, so it looks like a monitor), first plug-in
    // after boot with USB debugging off: the Cube has no gadget until Nano sets the USB mode up, and
    // Nano does that only once the port has been a USB device for 3 s, about 5 s after the plug-in.
    // The try waits for it, so the computer enumerates the Cube first and is never cut.
    typec::View pc = view(true, "sink", "no");
    pc.opMode = "1.5A";
    pc.usbOnline = true;
    for (int64_t t = typec::kHostWaitMs; t < 5000; t += 500) {
        pc.partnerForMs = t;
        pc.hold = typec::usbHold(false, -1, true, t);   // typed a computer's port, mode not applied yet
        const typec::Step s = typec::step(pc, "", 1000 + t, 0);
        EXPECT_EQ(s.write, nullptr) << t;
        EXPECT_EQ(s.state, "") << t;
    }
    // Applied at 5 s: held 3 s more, while the computer enumerates the Cube.
    pc.partnerForMs = 6500;
    pc.hold = typec::usbHold(false, 1500, false, pc.partnerForMs);
    EXPECT_EQ(typec::step(pc, "", 7500, 0).write, nullptr);
    pc.partnerForMs = 7000;
    pc.host = true;   // it did: left alone all plug-in long
    pc.hold = typec::usbHold(false, 2000, false, pc.partnerForMs);
    const typec::Step s = typec::step(pc, "", 8000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "tried:8000");
    // A monitor with the same current and type, once its USB mode is set up, is tried: the current
    // and the type alone never stop a try (a USB-A port's default current included).
    for (const char* mode : {"default", "1.5A", "3.0A", ""}) {
        typec::View monitor = view(true, "sink", "no");
        monitor.opMode = mode;
        monitor.usbOnline = true;
        monitor.partnerForMs = 9000;
        monitor.hold = typec::usbHold(false, 4000, false, monitor.partnerForMs);
        EXPECT_STREQ(typec::step(monitor, "", 9000, 0).write, "source") << mode;
    }
}

TEST(Typec, TheUsbModeHoldsTheTryBack) {
    EXPECT_TRUE(typec::usbHold(true, -1, false, 1000));    // an apply runs
    EXPECT_TRUE(typec::usbHold(false, -1, true, 1000));    // typed a computer's port, not applied yet
    EXPECT_TRUE(typec::usbHold(false, typec::kHoldAppliedMs - 1, false, 1000));
    EXPECT_FALSE(typec::usbHold(false, typec::kHoldAppliedMs, false, 1000));
    EXPECT_FALSE(typec::usbHold(false, -1, false, 1000));
    EXPECT_TRUE(typec::usbHold(true, 0, true, 0));         // no partner yet
    // Never past kHoldMaxMs from the plug-in: a monitor is tried even if the mode never gets applied.
    EXPECT_FALSE(typec::usbHold(true, 0, true, typec::kHoldMaxMs));
    typec::View monitor = view(true, "sink", "no");
    monitor.partnerForMs = typec::kHoldMaxMs;
    monitor.hold = typec::usbHold(false, -1, true, monitor.partnerForMs);
    EXPECT_STREQ(typec::step(monitor, "", 20000, 0).write, "source");
}

TEST(Typec, NothingIsTriedWhileAsleep) {
    // The screen off (Nano's sleep, or Android's): a charger that did not negotiate is not cut, and
    // nothing is decided, so the plug-in is tried once the screen is on.
    typec::View off = view(true, "sink", "no");
    off.asleep = true;
    typec::Step s = typec::step(off, "", 9000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "");
    off.partnerForMs = 600000;
    EXPECT_EQ(typec::step(off, "", 600000, 0).write, nullptr);
    off.asleep = false;   // the screen on again
    s = typec::step(off, "", 601000, 0);
    ASSERT_NE(s.write, nullptr);
    EXPECT_STREQ(s.write, "source");
    // A try already running ends as before with the screen off.
    typec::View gone = view(false, "source", "", "dual", false);
    gone.asleep = true;
    EXPECT_STREQ(typec::step(gone, "flip:1000", 1000 + typec::kFlipWaitMs, 1100).write, "dual");
}

TEST(Typec, AFullBatteryLeavesAChargerAlone) {
    // A wall charger (typed one by the charger manager) with the battery full: never cut.
    typec::View charger = view(true, "sink", "no");
    charger.opMode = "3.0A";
    charger.acOnline = true;
    charger.batteryFull = true;
    typec::Step s = typec::step(charger, "", 9000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "tried:9000");
    ASSERT_NE(s.log, nullptr);
    EXPECT_NE(std::string(s.log).find("the battery is full"), std::string::npos);
    // Left alone for the rest of the plug-in, and the same while asleep.
    EXPECT_EQ(typec::step(charger, s.state, 30000, 0).write, nullptr);
    charger.asleep = true;
    EXPECT_EQ(typec::step(charger, "", 9000, 0).state, "tried:9000");
    // A USB-A charger (only the default USB current) once typed a wall charger; not before, as a
    // monitor's port may give only the default current too.
    typec::View brick = view(true, "sink", "no");
    brick.opMode = "default";
    brick.batteryFull = true;
    EXPECT_STREQ(typec::step(brick, "", 9000, 0).write, "source");
    brick.acOnline = true;
    EXPECT_EQ(typec::step(brick, "", 9000, 0).write, nullptr);
    EXPECT_EQ(typec::step(brick, "", 9000, 0).state, "tried:9000");
    typec::View defaultMonitor = view(true, "sink", "no");
    defaultMonitor.opMode = "default";
    defaultMonitor.usbOnline = true;
    defaultMonitor.batteryFull = true;
    EXPECT_STREQ(typec::step(defaultMonitor, "", 9000, 0).write, "source");
    // Below full: tried as before (normal charging is unchanged).
    typec::View charging = view(true, "sink", "no");
    charging.opMode = "3.0A";
    charging.acOnline = true;
    EXPECT_STREQ(typec::step(charging, "", 9000, 0).write, "source");
    // Full, but what powers the Cube offers Type-C current and is no wall charger (a monitor): tried,
    // so its picture still comes up.
    typec::View monitor = view(true, "sink", "no");
    monitor.opMode = "1.5A";
    monitor.batteryFull = true;
    EXPECT_STREQ(typec::step(monitor, "", 9000, 0).write, "source");
    monitor.usbOnline = true;
    EXPECT_STREQ(typec::step(monitor, "", 9000, 0).write, "source");
    // Full and negotiated (a PD charger): left alone as always.
    typec::View pd = view(true, "sink", "yes");
    pd.acOnline = true;
    pd.batteryFull = true;
    EXPECT_EQ(typec::step(pd, "", 9000, 0).write, nullptr);
}

namespace {

// A dock the Cube powers under a PD contract, as the USB host, past every wait: the swap is asked.
typec::SwapView dock() {
    typec::SwapView w;
    w.enabled = true;
    w.plugged = w.partner = true;
    w.powerRole = "source";
    w.dataRole = "host";
    w.portType = "dual";
    w.opMode = "usb_power_delivery";
    w.pd = "yes";
    w.productType = typec::kAmaType;   // the multi-function dock reports an alternate mode adapter
    w.contractForMs = typec::kSwapAfterMs;
    w.upForMs = typec::kBootQuietMs;
    return w;
}

typec::SwapView unplugged() {
    typec::SwapView w = dock();
    w.plugged = w.partner = false;
    w.powerRole = w.dataRole = w.opMode = w.pd = "";
    w.productType = -1;
    w.contractForMs = 0;
    return w;
}

}  // namespace

TEST(Typec, SwapAsksAPoweredDockOnce) {
    typec::SwapStep s = typec::swapStep(dock(), "", 50000, 0);
    EXPECT_TRUE(s.ask);
    EXPECT_EQ(s.state, "ask:50000");
    ASSERT_NE(s.log, nullptr);
    // A hub too. Asked once: the next steps only wait for the answer.
    typec::SwapView hub = dock();
    hub.productType = typec::kHubType;
    EXPECT_TRUE(typec::swapStep(hub, "", 50000, 0).ask);
    s = typec::swapStep(dock(), s.state, 50500, 0);
    EXPECT_FALSE(s.ask);
    EXPECT_EQ(s.state, "ask:50000");
}

TEST(Typec, SwapIsNotAskedOtherwise) {
    std::vector<std::pair<std::string, typec::SwapView>> cases;
    auto with = [&cases](const char* what, const std::function<void(typec::SwapView&)>& f) {
        typec::SwapView w = dock();
        f(w);
        cases.emplace_back(what, w);
    };
    with("no stage 1c", [](typec::SwapView& w) { w.enabled = false; });
    with("just booted", [](typec::SwapView& w) { w.upForMs = typec::kBootQuietMs - 1; });
    with("a computer", [](typec::SwapView& w) { w.host = true; });
    with("adb over the network", [](typec::SwapView& w) { w.adb = true; });
    with("asleep", [](typec::SwapView& w) { w.asleep = true; });
    with("the monitor fix's try", [](typec::SwapView& w) { w.typecState = "flip:1000"; });
    with("the monitor fix gives power back", [](typec::SwapView& w) { w.typecState = "sink:1000"; });
    with("a monitor kept", [](typec::SwapView& w) { w.typecState = "kept:1000"; });
    with("no partner", [](typec::SwapView& w) { w.partner = false; });
    with("the Cube takes power", [](typec::SwapView& w) { w.powerRole = "sink"; });
    with("the Cube a USB device", [](typec::SwapView& w) { w.dataRole = "device"; });
    with("source-only port", [](typec::SwapView& w) { w.portType = "source"; });
    with("no PD", [](typec::SwapView& w) { w.pd = "no"; });
    with("no contract (a replugged dock charger)", [](typec::SwapView& w) { w.opMode = "default"; });
    with("Type-C current only", [](typec::SwapView& w) { w.opMode = "3.0A"; });
    with("contract too new", [](typec::SwapView& w) { w.contractForMs = typec::kSwapAfterMs - 1; });
    with("a peripheral (a phone)", [](typec::SwapView& w) { w.productType = 2; });
    with("an unknown identity", [](typec::SwapView& w) { w.productType = -1; });
    with("undefined type", [](typec::SwapView& w) { w.productType = 0; });
    for (const auto& c : cases) {
        const typec::SwapStep s = typec::swapStep(c.second, "", 50000, 0);
        EXPECT_FALSE(s.ask) << c.first;
        EXPECT_EQ(s.state, "") << c.first;   // nothing decided: asked once that changes
    }
    // The monitor fix done for the plug-in (tried:) does not stop the swap: that state only ends its own tries.
    typec::SwapView w = dock();
    w.typecState = "tried:1000";
    EXPECT_TRUE(typec::swapStep(w, "", 50000, 0).ask);
}

TEST(Typec, SwapEndsInTheRoles) {
    // Accepted: the Cube takes power from the dock.
    typec::SwapView sink = dock();
    sink.powerRole = "sink";
    typec::SwapStep s = typec::swapStep(sink, "ask:50000", 52000, 0);
    EXPECT_EQ(s.state, "done:50000");
    ASSERT_NE(s.log, nullptr);
    EXPECT_NE(std::string(s.log).find("took the source role"), std::string::npos);
    // Refused, or no answer: the Cube still the source when the wait is over.
    EXPECT_EQ(typec::swapStep(dock(), "ask:50000", 50000 + typec::kSwapWaitMs - 1, 0).state, "ask:50000");
    s = typec::swapStep(dock(), "ask:50000", 50000 + typec::kSwapWaitMs, 0);
    EXPECT_EQ(s.state, "done:50000");
    ASSERT_NE(s.log, nullptr);
    EXPECT_NE(std::string(s.log).find("kept the Cube"), std::string::npos);
    // Dropped out (a hard reset, a blind port), however briefly: the swap goes off at once.
    s = typec::swapStep(unplugged(), "ask:50000", 51000, 51000);
    EXPECT_EQ(s.state, "off:50000");
    EXPECT_FALSE(s.ask);
    ASSERT_NE(s.log, nullptr);
    EXPECT_NE(std::string(s.log).find("no more swaps until a restart"), std::string::npos);
    // A time from later or a garbled one: done from now, never asked at once.
    EXPECT_EQ(typec::swapStep(dock(), "ask:90000", 50000, 0).state, "done:50000");
    EXPECT_EQ(typec::swapStep(dock(), "ask:x", 50000, 0).state, "done:50000");
    EXPECT_EQ(typec::swapStep(dock(), "what", 50000, 0).state, "done:50000");
}

TEST(Typec, SwapOffUntilARestart) {
    const std::string off = "off:50000";
    for (int64_t t = 60000; t < 2000000; t += 100000) {
        EXPECT_EQ(typec::swapStep(unplugged(), off, t, 55000).state, off) << t;
        const typec::SwapStep s = typec::swapStep(dock(), off, t, 0);
        EXPECT_FALSE(s.ask) << t;
        EXPECT_EQ(s.state, off) << t;
    }
}

TEST(Typec, SwapOncePerPlugInAndNotTooOften) {
    const std::string done = "done:50000";
    // Still plugged (the dock's charger pulled: the Cube is its source again at once): not asked again.
    EXPECT_FALSE(typec::swapStep(dock(), done, 50000 + 2 * typec::kSwapQuietMs, 0).ask);
    EXPECT_EQ(typec::swapStep(dock(), done, 50000 + 2 * typec::kSwapQuietMs, 0).state, done);
    // Unplugged soon after: still done until kSwapQuietMs from the ask.
    const int64_t out = 50000 + typec::kSwapWaitMs + 5000;
    EXPECT_EQ(typec::swapStep(unplugged(), done, 50000 + typec::kSwapQuietMs - 1, out).state, done);
    EXPECT_EQ(typec::swapStep(unplugged(), done, 50000 + typec::kSwapQuietMs, out).state, "");
    EXPECT_EQ(typec::swapStep(unplugged(), done, out + typec::kSwapUnplugMs - 1, out).state, done);
    // Out only briefly (a hard reset's re-attach), past the quiet time: not an unplug.
    const int64_t late = 50000 + typec::kSwapQuietMs + 10000;
    EXPECT_EQ(typec::swapStep(unplugged(), done, late + typec::kSwapUnplugMs - 1, late).state, done);
    EXPECT_EQ(typec::swapStep(unplugged(), done, late + typec::kSwapUnplugMs, late).state, "");
    // Plugged in again after that: asked again, once.
    EXPECT_TRUE(typec::swapStep(dock(), "", late + 20000, 0).ask);
}

TEST(Typec, SwapNeverLoopsWithADockThatFails) {
    // A dock that drops out for 3 s every 40 s (hard resets and re-attaches), the Cube its source
    // whenever it is there. Played for an hour, twice a second: one ask in all.
    std::string state;
    int asks = 0;
    int64_t unpluggedSince = 0;
    for (int64_t t = 40000; t < 40000 + 3600000; t += 500) {
        const bool gone = (t / 1000) % 40 < 3;   // 3 s gone every 40 s
        if (gone && unpluggedSince == 0) unpluggedSince = t;
        if (!gone) unpluggedSince = 0;
        const typec::SwapStep s = typec::swapStep(gone ? unplugged() : dock(), state, t, unpluggedSince);
        if (s.ask) asks++;
        state = s.state;
    }
    EXPECT_EQ(asks, 1);
    // One that drops out right after the ask: off, and never asked again.
    state.clear();
    asks = 0;
    for (int64_t t = 40000; t < 40000 + 3600000; t += 500) {
        const bool gone = t >= 43000 && (t / 1000) % 60 < 10;   // 10 s gone every minute after the ask
        const typec::SwapStep s = typec::swapStep(gone ? unplugged() : dock(), state, t, gone ? 43000 : 0);
        if (s.ask) asks++;
        state = s.state;
    }
    EXPECT_EQ(asks, 1);
    EXPECT_EQ(state, "off:40000");
    // A dock that always refuses, plugged in for an hour: one ask.
    state.clear();
    asks = 0;
    for (int64_t t = 40000; t < 40000 + 3600000; t += 500) {
        const typec::SwapStep s = typec::swapStep(dock(), state, t, 0);
        if (s.ask) asks++;
        state = s.state;
    }
    EXPECT_EQ(asks, 1);
    EXPECT_EQ(state, "done:40000");
}

TEST(Typec, SwapReadsTheIdentityAndTheAdbLink) {
    EXPECT_EQ(typec::productType("0x28000000"), typec::kAmaType);
    EXPECT_EQ(typec::productType("0xec0004b4"), typec::kAmaType);   // host and device capable, modal, AMA
    EXPECT_EQ(typec::productType("0x08000000"), typec::kHubType);
    EXPECT_EQ(typec::productType("0x10000000"), 2);   // a peripheral
    EXPECT_EQ(typec::productType("0x0"), 0);
    EXPECT_EQ(typec::productType(""), -1);
    EXPECT_EQ(typec::productType("zz"), -1);
    EXPECT_EQ(typec::productType("0x28000000 "), -1);
    const std::string tcp =
        "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
        "   0: 00000000:15B3 00000000:0000 0A 00000000:00000000 00:00000000 00000000     0        0 1 1\n"
        "   1: 0100007F:1F90 0100007F:D2F4 01 00000000:00000000 00:00000000 00000000     0        0 2 1\n";
    EXPECT_FALSE(typec::adbConnected(tcp, 5555));   // listening only
    EXPECT_TRUE(typec::adbConnected(tcp, 8080));
    const std::string tcp6 =
        "  sl  local_address                         remote_address                        st\n"
        "   0: 0000000000000000FFFF00000100007F:15B3 0000000000000000FFFF00000100007F:C350 01 0\n";
    EXPECT_TRUE(typec::adbConnected(tcp6, 5555));
    EXPECT_FALSE(typec::adbConnected(tcp6, 5556));
    EXPECT_FALSE(typec::adbConnected("", 5555));
    EXPECT_FALSE(typec::adbConnected("header only\n", 5555));
}

namespace {

// The dock without its charger, as on the Cube (dp_dock_findings.md DK2, DK3): the Cube powers it under
// a 900 mA contract, its USB hub is up, DisplayPort is configured, and hot-plug never comes.
typec::NoticeView unpowered(int64_t dpForMs = typec::kNoticeHpdMs) {
    typec::NoticeView w;
    w.plugged = w.partner = true;
    w.powerRole = "source";
    w.opMode = "usb_power_delivery";
    w.pd = "yes";
    w.productType = typec::kAmaType;
    w.dpConfigured = true;
    w.usbHub = true;
    w.dpForMs = dpForMs;
    return w;
}

typec::NoticeView gone() { return typec::NoticeView(); }

}  // namespace

TEST(Typec, NoticeReadsTheDisplayPortMode) {
    EXPECT_TRUE(typec::dpModeConfigured("yes", "USB [sink]"));   // DK3's sysfs: configured, the dock as UFP_D
    EXPECT_TRUE(typec::dpModeConfigured("yes", "USB [source] sink"));
    EXPECT_TRUE(typec::dpModeConfigured("yes", ""));               // no displayport group: entered is enough
    EXPECT_FALSE(typec::dpModeConfigured("yes", "[USB] source sink"));   // entered, not configured yet
    EXPECT_FALSE(typec::dpModeConfigured("yes", "USB source sink"));     // no current choice
    EXPECT_FALSE(typec::dpModeConfigured("no", "USB [sink]"));
    EXPECT_FALSE(typec::dpModeConfigured("", ""));
}

TEST(Typec, NoticeTheDockNeedsItsCharger) {
    // Hot-plug can come about 7 s after the configure with the charger in (DK1): nothing before kNoticeHpdMs.
    typec::NoticeStep s = typec::noticeStep(unpowered(typec::kNoticeHpdMs - 1), "", 30000, 0);
    EXPECT_EQ(s.notice, 0);
    EXPECT_EQ(s.state, "d");   // a dock under a contract, the Cube its source
    s = typec::noticeStep(unpowered(), s.state, 30500, 0);
    EXPECT_EQ(s.notice, typec::kNoticeCharger);
    EXPECT_EQ(s.state, "dc");
    ASSERT_NE(s.log, nullptr);
    EXPECT_NE(std::string(s.log).find("needs its own charger"), std::string::npos);
    // Once per plug-in.
    s = typec::noticeStep(unpowered(100000), s.state, 130000, 0);
    EXPECT_EQ(s.notice, 0);
    EXPECT_EQ(s.state, "dc");
    // The monitor fix done for the plug-in (tried:) and a swap that ended do not hold it back.
    typec::NoticeView w = unpowered();
    w.typecState = "tried:1000";
    w.swapState = "done:1000";
    EXPECT_EQ(typec::noticeStep(w, "", 30000, 0).notice, typec::kNoticeCharger);
    // Configured without a contract (no identity read): the hub and DisplayPort are enough.
    w = unpowered();
    w.opMode = "default";
    w.productType = -1;
    s = typec::noticeStep(w, "", 30000, 0);
    EXPECT_EQ(s.notice, typec::kNoticeCharger);
    EXPECT_EQ(s.state, "c");
}

TEST(Typec, NoticeNotShownOtherwise) {
    std::vector<std::pair<std::string, typec::NoticeView>> cases;
    auto with = [&cases](const char* what, const std::function<void(typec::NoticeView&)>& f) {
        typec::NoticeView w = unpowered();
        f(w);
        cases.emplace_back(what, w);
    };
    with("the picture is up", [](typec::NoticeView& w) { w.hotPlug = true; });
    with("an HDMI adapter (no USB hub)", [](typec::NoticeView& w) { w.usbHub = false; });
    with("DisplayPort not configured", [](typec::NoticeView& w) { w.dpConfigured = false; });
    with("a dock with its charger powers the Cube", [](typec::NoticeView& w) { w.powerRole = "sink"; });
    with("the role unreadable", [](typec::NoticeView& w) { w.powerRole = ""; });
    with("no partner (a hard reset)", [](typec::NoticeView& w) { w.partner = false; });
    with("the monitor fix's try", [](typec::NoticeView& w) { w.typecState = "flip:1000"; });
    with("the monitor fix gives power back", [](typec::NoticeView& w) { w.typecState = "sink:1000"; });
    with("a monitor the Cube powers", [](typec::NoticeView& w) { w.typecState = "kept:1000"; });
    with("a swap asked", [](typec::NoticeView& w) { w.swapState = "ask:1000"; });
    for (const auto& c : cases) {
        const typec::NoticeStep s = typec::noticeStep(c.second, "", 30000, 0);
        EXPECT_EQ(s.notice, 0) << c.first;
        EXPECT_EQ(s.log, nullptr) << c.first;
    }
}

TEST(Typec, NoticeWaitsForTheScreen) {
    typec::NoticeView w = unpowered();
    w.asleep = true;
    typec::NoticeStep s = typec::noticeStep(w, "", 30000, 0);
    EXPECT_EQ(s.notice, 0);
    EXPECT_EQ(s.state, "d");
    s = typec::noticeStep(unpowered(), s.state, 60000, 0);
    EXPECT_EQ(s.notice, typec::kNoticeCharger);
}

TEST(Typec, NoticePlugTheDockInAgain) {
    // Under a contract first (the dock seen), then its charger plugged in: it re-attaches and answers no
    // offer ("Dock charger replug"), the Cube still its source, with no contract.
    typec::NoticeView w = unpowered(0);
    typec::NoticeStep s = typec::noticeStep(w, "", 30000, 0);
    EXPECT_EQ(s.state, "d");
    w.opMode = "3.0A";
    w.productType = -1;   // no identity without a contract
    w.dpConfigured = false;
    w.noContractForMs = typec::kNoticeContractMs - 1;
    s = typec::noticeStep(w, s.state, 40000, 0);
    EXPECT_EQ(s.notice, 0);
    w.noContractForMs = typec::kNoticeContractMs;
    s = typec::noticeStep(w, s.state, 40500, 0);
    EXPECT_EQ(s.notice, typec::kNoticeReplug);
    EXPECT_EQ(s.state, "dr");
    ASSERT_NE(s.log, nullptr);
    EXPECT_NE(std::string(s.log).find("plugged in again"), std::string::npos);
    s = typec::noticeStep(w, s.state, 90000, 0);
    EXPECT_EQ(s.notice, 0);
    // After the charger notice too: each notice once.
    EXPECT_EQ(typec::noticeStep(w, "dc", 40500, 0).notice, typec::kNoticeReplug);
    EXPECT_EQ(typec::noticeStep(w, "dc", 40500, 0).state, "dcr");
    // Asleep: it waits for the screen too.
    typec::NoticeView dark = w;
    dark.asleep = true;
    EXPECT_EQ(typec::noticeStep(dark, "d", 40500, 0).notice, 0);
    // No dock seen in this plug-in (a USB stick, a keyboard: no PD at all): nothing.
    typec::NoticeView stick = w;
    stick.pd = "no";
    stick.opMode = "default";
    s = typec::noticeStep(stick, "", 40500, 0);
    EXPECT_EQ(s.notice, 0);
    EXPECT_EQ(s.state, "");
    // A phone (a peripheral) under a contract is no dock.
    typec::NoticeView phone = unpowered(0);
    phone.productType = 2;
    EXPECT_EQ(typec::noticeStep(phone, "", 30000, 0).state, "");
}

TEST(Typec, NoticeOncePerPlugIn) {
    // Out for less than kNoticeUnplugMs (a hard reset's re-attach, the charger pulled): the same plug-in.
    EXPECT_EQ(typec::noticeStep(gone(), "dc", 50000 + typec::kNoticeUnplugMs - 1, 50000).state, "dc");
    EXPECT_EQ(typec::noticeStep(gone(), "dc", 50000 + typec::kNoticeUnplugMs, 50000).state, "");
    EXPECT_EQ(typec::noticeStep(gone(), "dc", 60000, 0).state, "dc");   // no unplug time yet
    // Garbled: as if both were shown (the dock still counts as seen).
    typec::NoticeStep s = typec::noticeStep(unpowered(), "what", 30000, 0);
    EXPECT_EQ(s.notice, 0);
    EXPECT_EQ(s.state, "dcr");
    EXPECT_EQ(typec::noticeStep(gone(), "what", 30000, 0).state, "cr");
    // The unpowered dock on the Cube for an hour, twice a second, out 3 s every 40 s (hard resets): one
    // notice. Out 10 s each minute (a new plug-in each time): one notice each time.
    for (const int outSec : {3, 10}) {
        const int every = outSec == 3 ? 40 : 60;
        const int64_t span = outSec == 3 ? 3600000 : 570000;   // the second: 10 plug-ins of 15 s or more
        std::string state;
        int notices = 0;
        int64_t since = 0, unpluggedSince = 0;
        for (int64_t t = 30000; t < 30000 + span; t += 500) {
            const bool out = (t / 1000) % every < outSec;
            if (out && unpluggedSince == 0) unpluggedSince = t;
            if (!out) unpluggedSince = 0;
            if (out) since = 0;
            else if (since == 0) since = t;
            const typec::NoticeStep r =
                    typec::noticeStep(out ? gone() : unpowered(t - since), state, t, unpluggedSince);
            if (r.notice) notices++;
            state = r.state;
        }
        EXPECT_EQ(notices, outSec == 3 ? 1 : 10) << outSec;
    }
}

TEST(Typec, NoticeStaysWhileTrue) {
    // Build 44: the notice stays on screen while the dock without power is still on the Cube.
    // The plug-in-again notice: the Cube its source with no PD contract.
    typec::NoticeView lost = unpowered();
    lost.opMode = "3.0A";
    EXPECT_TRUE(typec::noticeHolds(typec::kNoticeCharger, unpowered(), 30000, 0));
    EXPECT_TRUE(typec::noticeHolds(typec::kNoticeReplug, lost, 30000, 0));
    // No partner for a moment while the plug is still in (a hard reset): still true.
    typec::NoticeView w = unpowered();
    w.partner = false;
    w.powerRole = "";
    EXPECT_TRUE(typec::noticeHolds(typec::kNoticeCharger, w, 30000, 0));
    // Out for less than kNoticeGoneMs (the unplug that ends the plug-in): still true; this long: it goes.
    // No unplug time yet: still true.
    EXPECT_EQ(typec::kNoticeGoneMs, typec::kNoticeUnplugMs);
    EXPECT_TRUE(typec::noticeHolds(typec::kNoticeCharger, gone(), 50000 + typec::kNoticeGoneMs - 1, 50000));
    EXPECT_FALSE(typec::noticeHolds(typec::kNoticeCharger, gone(), 50000 + typec::kNoticeGoneMs, 50000));
    EXPECT_FALSE(typec::noticeHolds(typec::kNoticeReplug, gone(), 50000 + typec::kNoticeGoneMs, 50000));
    EXPECT_TRUE(typec::noticeHolds(typec::kNoticeCharger, gone(), 60000, 0));
    // The dock got power: it powers the Cube. Each notice goes.
    w = unpowered();
    w.powerRole = "sink";
    EXPECT_FALSE(typec::noticeHolds(typec::kNoticeCharger, w, 30000, 0));
    w.opMode = "3.0A";
    EXPECT_FALSE(typec::noticeHolds(typec::kNoticeReplug, w, 30000, 0));
    // The picture came: the charger notice goes. The plug-in-again notice is about the lost contract,
    // so it stays, until the contract is back.
    w = lost;
    w.hotPlug = true;
    EXPECT_FALSE(typec::noticeHolds(typec::kNoticeCharger, w, 30000, 0));
    EXPECT_TRUE(typec::noticeHolds(typec::kNoticeReplug, w, 30000, 0));
    w.opMode = "usb_power_delivery";
    EXPECT_FALSE(typec::noticeHolds(typec::kNoticeReplug, w, 30000, 0));
    w.pd = "no";   // a contract needs the partner to speak PD
    EXPECT_TRUE(typec::noticeHolds(typec::kNoticeReplug, w, 30000, 0));
    // A contract with the charger notice: it stays (the Cube powers the dock under one).
    EXPECT_TRUE(typec::noticeHolds(typec::kNoticeCharger, unpowered(), 30000, 0));
    // No notice, or an unknown one: nothing to keep.
    EXPECT_FALSE(typec::noticeHolds(0, unpowered(), 30000, 0));
    EXPECT_FALSE(typec::noticeHolds(7, unpowered(), 30000, 0));
}

TEST(Typec, NoticeLastsUntilTheDockChanges) {
    // The dock without its charger, twice a second for 10 minutes: shown once, on screen all the time.
    // Then the dock out for 4 s (a hard reset, a slow re-attach): still on screen. Then out for good:
    // gone kNoticeGoneMs later.
    std::string state;
    int up = 0, notices = 0;
    int64_t t = 30000;
    for (; t < 630000; t += 500) {
        const typec::NoticeStep r = typec::noticeStep(unpowered(t - 30000), state, t, 0);
        state = r.state;
        if (r.notice) { up = r.notice; notices++; }
        else if (up && !typec::noticeHolds(up, unpowered(t - 30000), t, 0)) up = 0;
        if (t >= 30000 + typec::kNoticeHpdMs) {
            EXPECT_EQ(up, typec::kNoticeCharger) << t;
        }
    }
    EXPECT_EQ(notices, 1);
    const int64_t out = t;
    for (; t < out + 4000; t += 500) {
        EXPECT_TRUE(typec::noticeHolds(up, gone(), t, out)) << t;
    }
    EXPECT_FALSE(typec::noticeHolds(up, gone(), out + typec::kNoticeGoneMs, out));
}

TEST(Typec, NothingIsTriedWhileTheDataRoleIsUnknown) {
    // What powers the Cube may be a dock with a drive on it: a try would cut the drive off.
    typec::View v = view(true, "sink", "no");
    v.dataRole = "";
    typec::Step s = typec::step(v, "", 1000, 0);
    EXPECT_EQ(s.write, nullptr);
    EXPECT_EQ(s.state, "");   // nothing decided: the next look asks again
    v.dataRole = "host";      // it was one
    EXPECT_EQ(typec::step(v, "", 1500, 0).state, "tried:1500");
    v.dataRole = "device";    // it was none
    EXPECT_EQ(typec::step(v, "", 1500, 0).state, "flip:1500");
}

TEST(Typec, ATimeTooLargeIsNotAddedTo) {
    // More digits than fit read as the largest number: one from later, as any other clock's.
    const std::string huge = "99999999999999999999";
    EXPECT_EQ(typec::step(view(true, "sink", "no"), "tried:" + huge, 50000, 0).state, "");
    EXPECT_EQ(typec::step(view(false, "", "", "dual", false), "kept:" + huge, 50000, 40000).state, "");
    EXPECT_STREQ(typec::step(view(false, "source", "", "source"), "flip:" + huge, 50000, 0).write, "dual");
    EXPECT_STREQ(typec::step(view(false, "", "", "sink"), "sink:" + huge, 50000, 0).write, "dual");
    EXPECT_EQ(typec::swapStep(dock(), "ask:" + huge, 50000, 0).state, "done:50000");
    EXPECT_EQ(typec::swapStep(unplugged(), "done:" + huge, 50000, 40000).state, "done:50000");
}

TEST(Typec, TheTimesAreTheOnesChosenForTheCube) {
    // The other tests count in these constants, so a slip in one would pass them. A change here needs a
    // new reason, and most need the Cube. fix-*: OWNER_DECISIONS_43.md, where the reasons are.
    EXPECT_EQ(typec::kFlipWaitMs, 5000);      // README, External Display: a charger is cut for 5 s
    EXPECT_EQ(typec::kFlipSinkMs, 12000);     // a monitor takes about 7 s to show DisplayPort (NanoTypec.h)
    EXPECT_EQ(typec::kHostWaitMs, 4000);      // a computer enumerates the Cube first (fix-mtp-6)
    EXPECT_EQ(typec::kHoldMaxMs, 15000);      // fix-review1-1
    EXPECT_EQ(typec::kHoldAppliedMs, 3000);   // fix-review1-1
    EXPECT_EQ(typec::kFullPercent, 95);       // fix-plugwake-3; GammaosPlugWake.java's FULL_LEVEL too
    EXPECT_EQ(typec::kNoticeHpdMs, 15000);    // the picture came 7 s after the configure (DK1; fix-docknotice-1)
    EXPECT_EQ(typec::kNoticeContractMs, 5000);   // fix-docknotice-3
    EXPECT_EQ(typec::kNoticeUnplugMs, 5000);     // a hard reset re-attaches sooner (fix-docknotice-1)
    EXPECT_EQ(typec::kSwapAfterMs, 10000);       // fix-prswap-4
    EXPECT_EQ(typec::kSwapQuietMs, 300000);      // fix-prswap-5
    EXPECT_EQ(typec::kSwapUnplugMs, 5000);       // fix-prswap-5
    EXPECT_EQ(typec::kBootQuietMs, 30000);       // fix-prswap-5
    // nano-typec-guard.sh takes a state that lasts 25 s for a Nano that died: each ends well before.
    EXPECT_LT(typec::kFlipSinkMs, 25000);
    EXPECT_LT(typec::kSinkWaitMs, 25000);
}
