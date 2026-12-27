// GammaOS Nano: the USB-C port's power role, put right for an external monitor.
//
// The RG Cube's port is dual role, and so is a monitor's. Which of the two supplies power decides
// which is the USB host, and only the host can start DisplayPort over the cable. When the Cube
// supplies power it is the host, negotiates (USB PD) and the monitor's picture comes up. When the
// monitor supplies power the Cube waits for its offer, which the monitors seen never make: after
// two hard resets the Cube stays a powered device with no picture, plug-in after plug-in, until a
// reboot happens to change the order.
//
// So when the Cube takes power from something that did not negotiate, the PD port is made
// source-only for a moment. A dual-role partner then takes power from the Cube instead. A monitor
// (it shows a DisplayPort alternate mode, or the picture comes up) keeps it, and the port goes back
// to dual role; anything else that took power (a phone, a cheap power bank) is given the source role
// back (sink-only, then dual role). A charger or a computer port cannot take power: after
// kFlipWaitMs the port goes back to dual role and charging resumes. Once per plug-in.
//
// A computer is never cut off: a source-only port drops its USB link for up to kFlipSinkMs, and a
// file transfer with it. One that enumerated the Cube (MTP up included) is left alone all plug-in
// long. A new partner gets kHostWaitMs to do that first (the charger type is detected before the
// link comes up). And while Nano sets the USB mode up for a cable typed a computer's port (usbHold),
// the try waits: before that the Cube has no gadget for a computer to enumerate, and Nano sets it up
// only once the port has been a USB device for a few seconds (NanoUsbGuard's DeviceRole). Only the
// link tells a computer: a USB-A port's default current and type are what a monitor's port can show
// too, so those alone never stop a try.
//
// Nothing is tried while the screen is off: no picture is wanted then, and the try waits until the
// screen is on. With the battery full, a charger the charger manager typed a wall charger is left
// alone: cutting it gains nothing, and a charger or power bank that stops at a full battery's small
// current drops out and comes back, each time a new plug-in.
//
// A dock is left alone: what powers the Cube and negotiated, or made the Cube the USB host, has
// settled the roles its hub and DisplayPort need. A data role that cannot be read may be a dock's, so
// nothing is tried until it reads: a try cuts what is on the dock, a drive being written too. Only the
// port's port_type (and, for the swap below, its power_role) is ever written, never the USB controller's
// own mode in debugfs: reading or writing that file while the controller is suspended panics the kernel.
//
// Android's USB HAL also writes dual role to a port with no partner, on every Type-C uevent; it runs
// as system and port_type is root's, so today it cannot (its "Cannot open file to switch back to
// drp" errors). Were it given the file, it would undo these writes at once.
//
// The power-role swap (build 43, swapStep). A dock that went on the Cube before its charger did
// stays powered by the Cube: the Cube drains its battery and never charges (dongle_power_in.md). The
// vendor's swap is off unless the device tree has use-pdhub-c2c on the PD controller (build.sh
// PR_SWAP=1, off by default); swapStep is used only then. With it, once per plug-in, Nano asks a dock
// the Cube powers to take the source role: one "sink" written to the PD port's power_role, which
// sends one PR_Swap. A dock with its own charger accepts and powers the Cube, which stays its USB
// host. One without a charger refuses, or does not answer, and the vendor's tcpm keeps the Cube the
// source, with VBUS, the contract and the picture as they were. Asked only when:
// - the partner is a USB hub or an alternate mode adapter (its id_header), that the Cube has powered
//   under a PD contract for kSwapAfterMs (the dock's discovery and DisplayPort have settled), as
//   the USB host, with the port dual role (not during the monitor fix's own try);
// - no computer is on the USB link and no adb connection runs over the network (adbd restarts at a
//   role change), the screen is on, and Nano saw the boot complete kBootQuietMs ago or more.
// It is never asked again in that plug-in, nor within kSwapQuietMs of the last ask; out for less than
// kSwapUnplugMs (a hard reset's re-attach) is no unplug. A dock that drops out after the ask (a failed
// swap ends in a hard reset, which can leave the port blind until a replug) turns the swap off until
// the next restart. Without a PD contract (a dock whose charger was replugged and
// that answers no offer) power_role cannot be written, and nothing is asked.
//
// The dock notices (build 43, noticeStep). The multi-function dock's HDMI side needs more power than
// the Cube's boost gives (900 mA offered, 1 A rated): powered by the Cube, it enters DisplayPort
// alternate mode and is configured, but never raises hot-plug, so no picture comes (dp_dock_findings.md
// DK2, DK3). With its charger in first it powers the Cube and the picture comes up about 7 s after it
// is configured (DK1). No code can fix that, so Nano says what to do, once per plug-in each:
// - "The dock needs its own charger": the Cube powers the partner, a USB hub is behind the port (a
//   dock: a plain HDMI adapter has no charger port to name), DisplayPort is configured, and no
//   DisplayPort connector is connected kNoticeHpdMs later. A dock without a monitor on its HDMI port
//   shows it too: the words hold for it as well.
// - "Plug the dock in again": a dock (a hub or alternate mode adapter) the Cube powered under a PD
//   contract has had none for kNoticeContractMs while still on the Cube. That is the dock whose
//   charger came later and that now answers no offer ("Dock charger replug"), which the power-role
//   swap cannot reach (it needs a contract), or a dock whose PD link with the Cube failed. In both, a
//   replug with the charger in the dock first is the way out.
// Nothing while the monitor fix tries or keeps a monitor (flip:, sink:, kept:), nor during a swap's
// ask. A notice due with the screen off waits until it is on. An unplug of kNoticeUnplugMs (longer than
// a hard reset's re-attach) starts the next plug-in over. Only the typec class, the DRM connectors and
// the USB devices are read; the tcpm logs are not (the vendor's ring reaches the kernel log late, in
// batches), and nothing is written.
// A notice shown stays on the Cube's own screen until it is closed, or until it is no longer true
// (noticeHolds): the dock is out for kNoticeGoneMs, the dock powers the Cube, the picture came (the
// charger notice) or the PD contract came back (the plug-in-again notice). Build 44: a message of 300
// frames was gone in about 5 s, or was drawn on a monitor that showed nothing.

#define LOG_TAG "GammaOSNano"

#include "NanoTypec.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace android {
namespace typec {

std::string pdPort(const std::vector<PortInfo>& ports) {
    for (const auto& p : ports)
        if (p.typeWritable && atof(p.pdRevision.c_str()) > 0.0) return p.name;
    return std::string();
}

std::string current(const std::string& roleFile) {
    const size_t a = roleFile.find('[');
    const size_t b = a == std::string::npos ? std::string::npos : roleFile.find(']', a);
    return b == std::string::npos ? std::string() : roleFile.substr(a + 1, b - a - 1);
}

// The time in a state ("flip:<ms>"), -1 when it is garbled.
static int64_t since(const std::string& state, size_t prefix) {
    const char* t = state.c_str() + prefix;
    char* end = nullptr;
    const long long v = strtoll(t, &end, 10);
    return end == t || *end != 0 || v < 0 ? -1 : v;
}

Step step(const View& v, const std::string& state, int64_t nowMs, int64_t unpluggedSinceMs) {
    Step s;
    s.state = state;
    const std::string tried = "tried:" + std::to_string(nowMs);
    if (state.compare(0, 5, "flip:") == 0) {
        const int64_t t = since(state, 5);
        const bool taken = v.partner && v.powerRole == "source";
        const bool late = t < 0 || nowMs < t || nowMs - t >= (v.plugged ? kFlipSinkMs : kFlipWaitMs);
        if (v.partner && v.powerRole == "sink" && v.dataRole == "host") {
            // Back as a powered USB host despite the source-only port: a dock that supplies power and
            // takes the device role. It is left as it is, dual role, for the rest of the plug-in.
            s.state = tried;
            s.write = "dual";
            s.log = "a dock powers the Cube; the port is dual role again";
        } else if (taken && v.displayPort) {
            s.state = "kept:" + std::to_string(nowMs);
            s.write = "dual";
            s.log = "a monitor takes power from the Cube; the port is dual role again";
        } else if (taken && (v.pd == "no" || late)) {
            s.state = "sink:" + std::to_string(nowMs);
            s.write = "sink";
            s.log = "what took power from the Cube is no monitor; giving it the source role back";
        } else if (late) {
            s.state = tried;
            s.write = "dual";
            s.log = "nothing took power from the Cube; the port is dual role again";
        }
        return s;
    }
    if (state.compare(0, 5, "sink:") == 0) {
        const int64_t t = since(state, 5);
        if ((v.partner && v.powerRole == "sink") || t < 0 || nowMs < t || nowMs - t >= kSinkWaitMs) {
            s.state = tried;
            s.write = "dual";
            s.log = "the port is dual role again";
        }
        return s;
    }
    if (state.compare(0, 5, "kept:") == 0) {
        // The monitor gone from the PD port once settled (unplugged, re-seated, switched off): the
        // next plug-in is tried, however soon.
        const int64_t t = since(state, 5);
        if ((!v.partner && nowMs - t >= kSettleMs) || t < 0 || nowMs < t) s.state.clear();
        return s;
    }
    if (state.compare(0, 6, "tried:") == 0) {
        // Unplugged after the try has settled (not the try's own detach and re-attach): the next
        // plug-in is tried.
        const int64_t t = since(state, 6);
        if (t < 0 || nowMs < t) {   // before any sum with it: a garbled time can be as large as int64_t goes
            s.state.clear();
            return s;
        }
        const int64_t settled = t + kSettleMs;
        const int64_t from = unpluggedSinceMs > settled ? unpluggedSinceMs : settled;
        if (!v.plugged && unpluggedSinceMs > 0 && nowMs - from >= kUnplugMs) s.state.clear();
        return s;
    }
    if (!state.empty()) s.state.clear();   // garbled: start over
    if (v.host) {   // a computer: left alone for the whole plug-in, even while its link is down later
        s.state = tried;
        return s;
    }
    if (v.partner && v.powerRole == "sink" && (v.pd == "yes" || v.dataRole == "host")) {
        // What powers the Cube negotiated, or made it the USB host: a charger or a dock, whose USB and
        // DisplayPort need the roles they settled on. Left alone for the whole plug-in.
        s.state = tried;
        return s;
    }
    if (v.partner && v.powerRole == "sink" && v.pd == "no" && v.batteryFull && v.acOnline) {
        // The battery full and a wall charger (the charger manager typed one): not cut for the rest
        // of the plug-in. Its current alone says nothing: a monitor's port may give only the default.
        s.state = tried;
        s.log = "the battery is full and a charger powers the Cube; it is left alone";
        return s;
    }
    if (v.dpCapable && !v.hold && !v.batteryLow && !v.asleep && v.partner && v.partnerForMs >= kHostWaitMs &&
        v.powerRole == "sink" && v.dataRole == "device" && v.pd == "no" && v.portType == "dual") {
        s.state = "flip:" + std::to_string(nowMs);
        s.write = "source";
        s.log = "taking power from a partner that did not negotiate; offering power instead";
    }
    return s;
}

bool usbHold(bool applying, int64_t sinceAppliedMs, bool pending, int64_t partnerForMs) {
    if (partnerForMs >= kHoldMaxMs) return false;
    return applying || pending || (sinceAppliedMs >= 0 && sinceAppliedMs < kHoldAppliedMs);
}

int productType(const std::string& idHeader) {
    const char* t = idHeader.c_str();
    char* end = nullptr;
    const unsigned long v = strtoul(t, &end, 16);
    if (end == t || *end != 0) return -1;
    return static_cast<int>((v >> 27) & 7);
}

bool adbConnected(const std::string& table, int port) {
    size_t at = table.find('\n');   // past the header line
    while (at != std::string::npos && at + 1 < table.size()) {
        const size_t end = table.find('\n', at + 1);
        const std::string line = table.substr(at + 1, end == std::string::npos ? std::string::npos : end - at - 1);
        at = end;
        // "   0: 0100007F:15B3 0200A8C0:D2F4 01 ...": slot, local, remote, state (01 established).
        char local[80] = {}, remote[80] = {}, st[8] = {};
        if (sscanf(line.c_str(), " %*[^:]: %79s %79s %7s", local, remote, st) != 3) continue;
        const char* colon = strrchr(local, ':');
        if (colon && strtol(colon + 1, nullptr, 16) == port && strcmp(st, "01") == 0) return true;
    }
    return false;
}

SwapStep swapStep(const SwapView& v, const std::string& state, int64_t nowMs, int64_t unpluggedSinceMs) {
    SwapStep s;
    s.state = state;
    const std::string now = std::to_string(nowMs);
    if (state.compare(0, 4, "off:") == 0) return s;   // until a restart clears the property
    if (state.compare(0, 4, "ask:") == 0) {
        const int64_t t = since(state, 4);
        if (t < 0 || nowMs < t) {   // garbled, or another clock: done, from now
            s.state = "done:" + now;
            return s;
        }
        if (!v.partner) {
            // Gone, however briefly (a hard reset, a blind port): whatever comes next, never again.
            s.state = "off:" + std::to_string(t);
            s.log = "the dock dropped out after the swap was asked; no more swaps until a restart";
        } else if (v.powerRole == "sink") {
            s.state = "done:" + std::to_string(t);
            s.log = "the dock took the source role; the Cube takes power from it";
        } else if (nowMs - t >= kSwapWaitMs) {
            s.state = "done:" + std::to_string(t);
            s.log = "the dock kept the Cube as its power source (no charger, or it refused)";
        }
        return s;
    }
    if (state.compare(0, 5, "done:") == 0) {
        // An unplug (out kSwapUnplugMs, longer than a hard reset's re-attach) once the ask has settled,
        // and kSwapQuietMs since it: the next plug-in may ask.
        const int64_t t = since(state, 5);
        if (t < 0 || nowMs < t) {
            s.state = "done:" + now;
            return s;
        }
        const int64_t settled = t + kSwapWaitMs;
        const int64_t from = unpluggedSinceMs > settled ? unpluggedSinceMs : settled;
        if (!v.plugged && unpluggedSinceMs > 0 && nowMs - from >= kSwapUnplugMs && nowMs - t >= kSwapQuietMs)
            s.state.clear();
        return s;
    }
    if (!state.empty()) {   // garbled: as if asked now, so nothing is asked for a while
        s.state = "done:" + now;
        return s;
    }
    const std::string& m = v.typecState;
    const bool monitorFix = m.compare(0, 5, "flip:") == 0 || m.compare(0, 5, "sink:") == 0 ||
                            m.compare(0, 5, "kept:") == 0;
    if (v.enabled && v.upForMs >= kBootQuietMs && !v.host && !v.adb && !v.asleep && !monitorFix && v.partner &&
        v.powerRole == "source" && v.dataRole == "host" && v.portType == "dual" && v.pd == "yes" &&
        v.opMode == "usb_power_delivery" && v.contractForMs >= kSwapAfterMs &&
        (v.productType == kHubType || v.productType == kAmaType)) {
        s.state = "ask:" + now;
        s.ask = true;
        s.log = "the Cube powers a dock; asking it to take the source role, once";
    }
    return s;
}

bool dpModeConfigured(const std::string& active, const std::string& configuration) {
    if (active != "yes") return false;
    if (configuration.empty()) return true;   // no displayport group: entered is all that shows
    const std::string c = current(configuration);
    return !c.empty() && c != "USB";
}

NoticeStep noticeStep(const NoticeView& v, const std::string& state, int64_t nowMs, int64_t unpluggedSinceMs) {
    NoticeStep s;
    // Garbled: as if both were shown, so nothing shows until an unplug.
    const bool garbled = state.find_first_not_of("dcr") != std::string::npos;
    bool dock = !garbled && state.find('d') != std::string::npos;
    bool charger = garbled || state.find('c') != std::string::npos;
    bool replug = garbled || state.find('r') != std::string::npos;
    const auto keep = [&] { s.state = std::string(dock ? "d" : "") + (charger ? "c" : "") + (replug ? "r" : ""); };
    if (!v.plugged && unpluggedSinceMs > 0 && nowMs - unpluggedSinceMs >= kNoticeUnplugMs) {
        s.state.clear();   // unplugged: the next plug-in starts over
        return s;
    }
    keep();
    if (!v.partner || v.powerRole != "source") return s;   // gone for a moment, or the Cube takes power
    const std::string& m = v.typecState;
    if (m.compare(0, 5, "flip:") == 0 || m.compare(0, 5, "sink:") == 0 || m.compare(0, 5, "kept:") == 0)
        return s;   // the monitor fix's try, or a monitor it keeps
    if (v.swapState.compare(0, 4, "ask:") == 0) return s;   // the roles are changing
    const bool contract = v.pd == "yes" && v.opMode == "usb_power_delivery";
    if (contract && (v.productType == kHubType || v.productType == kAmaType)) dock = true;
    // With the screen off a notice waits: it shows once the screen is on.
    if (!v.asleep && !charger && v.dpConfigured && !v.hotPlug && v.usbHub && v.dpForMs >= kNoticeHpdMs) {
        charger = true;
        s.notice = kNoticeCharger;
        s.log = "the Cube powers a dock that set up DisplayPort but gives no picture; it needs its own charger";
    } else if (!v.asleep && !replug && dock && !contract && v.noContractForMs >= kNoticeContractMs) {
        replug = true;
        s.notice = kNoticeReplug;
        s.log = "a dock the Cube powered lost its PD contract; it is to be plugged in again, its charger first";
    }
    keep();
    return s;
}

bool noticeHolds(int notice, const NoticeView& v, int64_t nowMs, int64_t unpluggedSinceMs) {
    if (notice != kNoticeCharger && notice != kNoticeReplug) return false;
    if (!v.plugged) return unpluggedSinceMs <= 0 || nowMs - unpluggedSinceMs < kNoticeGoneMs;
    if (v.partner && v.powerRole == "sink") return false;   // the dock has power: it powers the Cube
    if (notice == kNoticeCharger && v.hotPlug) return false;   // the picture came
    if (notice == kNoticeReplug && v.partner && v.powerRole == "source" && v.pd == "yes" &&
        v.opMode == "usb_power_delivery")
        return false;   // the contract it lost is back
    return true;
}

}  // namespace typec
}  // namespace android
