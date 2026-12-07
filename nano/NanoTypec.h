// The USB-C port's power role, put right for an external monitor (NanoTypec.cpp has why).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace android {
namespace typec {

constexpr const char* kClass = "/sys/class/typec";
constexpr int64_t kFlipWaitMs = 5000;    // source-only with nothing attached this long: back to dual
constexpr int64_t kFlipSinkMs = 12000;   // source-only with something attached (it may take ~7 s to settle and
                                         // show DisplayPort): this long at most
constexpr int64_t kSinkWaitMs = 10000;   // sink-only this long at most, giving the source role back
constexpr int64_t kSettleMs = 2000;      // after a try, the plug re-attaching is not an unplug for this long
constexpr int64_t kUnplugMs = 1500;      // then nothing on the plug this long is an unplug: the next plug-in is tried
constexpr int64_t kHostWaitMs = 4000;    // a new partner is not tried before this: a computer enumerates the Cube first
constexpr int kFullPercent = 95;          // the battery this full or more: a wall charger is not cut for a try
constexpr int64_t kHoldMaxMs = 15000;     // the USB mode's set-up holds a try back this long at most from the plug-in
constexpr int64_t kHoldAppliedMs = 3000;  // and this long after it was applied: a computer enumerates the Cube then

// A port under kClass: its name (port0), whether its port_type can be written, and its
// usb_power_delivery_revision ("0.0", or "0" on older kernels, for a port that cannot negotiate).
struct PortInfo {
    std::string name;
    bool typeWritable = false;
    std::string pdRevision;
};
// The port that negotiates and whose role can be set (the RG Cube has two: the PMIC's, which sees the
// plug, and the PD one, which this is; with the dock device tree's c2c mode the PMIC registers no port,
// so the PD one's number changes); "" when there is none. Found by what a port can do, never by its
// number.
std::string pdPort(const std::vector<PortInfo>& ports);

// What the ports' sysfs files say. A role file lists the choices with the current one in brackets:
// "source [sink]", "[dual] source sink".
struct View {
    bool plugged = false;          // any port has a partner (the PMIC's port sees the plug at once)
    bool partner = false;          // the PD port has a partner: it has settled with what is plugged in
    bool displayPort = false;      // the partner has a DisplayPort alternate mode, or a DP connector is up
    bool dpCapable = false;        // the device can show a picture over USB-C at all (else nothing is tried)
    bool host = false;             // a computer is connected over USB (MTP up counts): never interrupted, all
                                   // plug-in long
    bool usbOnline = false;        // the charger manager typed the source a computer's port (power_supply usb online)
    bool hold = false;             // the USB mode is being set up (the gadget is down or not there yet): wait (usbHold)
    bool batteryLow = false;       // a charger's power is not cut for a try
    bool batteryFull = false;      // at kFullPercent or more: a wall charger's power is not cut either
    bool acOnline = false;         // the charger manager typed the source a wall charger (power_supply ac online)
    bool asleep = false;           // the screen is off (Nano's or Android's): nothing is tried until it is on
    std::string powerRole;         // the PD port's: "source", "sink", "" when unreadable
    std::string dataRole;          // the PD port's: "host", "device", "" when unreadable
    std::string pd;                // its partner's supports_usb_power_delivery: "yes", "no", "" unknown
    std::string portType;          // "dual", "source", "sink", ""
    std::string opMode;            // the PD port's power_operation_mode: "default" (USB current only, as a
                                   // USB-A port gives), "1.5A", "3.0A", "usb_power_delivery", "" unreadable
    int64_t partnerForMs = 0;      // how long the PD port's partner has been there (0 none)
};

// The state kept between steps, in a system property so a Nano process taking over from another
// carries on: "" nothing done for this plug-in; "flip:<ms>" source-only since then; "sink:<ms>"
// sink-only since then (a partner that took power but is no monitor gives it back); "kept:<ms>"
// a monitor took power then (it losing the PD port's partner is an unplug); "tried:<ms>" done for
// this plug-in, since then.
struct Step {
    std::string state;
    const char* write = nullptr;   // to write to the PD port's port_type: "source", "sink" or "dual"
    const char* log = nullptr;     // what happened, for the log
};

std::string current(const std::string& roleFile);   // the bracketed choice, "" when none
Step step(const View& v, const std::string& state, int64_t nowMs, int64_t unpluggedSinceMs);

// View::hold: the USB mode being set up holds the try back. Until it is applied the gadget is down or
// not there at all, so a computer has nothing to enumerate and looks absent. applying: an apply runs
// now; sinceAppliedMs: since the last one started (-1 none for this plug-in); pending: the cable is
// typed a computer's port and the USB mode is not applied yet; partnerForMs: as View's. Never past
// kHoldMaxMs from the plug-in: the mode is set up with a charger or a monitor too.
bool usbHold(bool applying, int64_t sinceAppliedMs, bool pending, int64_t partnerForMs);

// The power-role swap for a dock that has its own charger (build 43, NanoTypec.cpp has why). Only
// with the dock device tree's stage 1c (build.sh PR_SWAP=1): kSwapFlag on the PD controller's node.
// Without it nothing is read or asked.
constexpr const char* kSwapFlag = "use-pdhub-c2c";
constexpr int64_t kSwapAfterMs = 10000;    // the Cube powers the dock with a PD contract this long first
constexpr int64_t kSwapWaitMs = 20000;     // after the ask, this long for its end to show in the roles
constexpr int64_t kSwapQuietMs = 300000;   // no second ask this soon after the last one
constexpr int64_t kSwapUnplugMs = 5000;    // out this long is an unplug for the swap (a hard reset re-attaches sooner)
constexpr int64_t kBootQuietMs = 30000;    // none this soon after Nano saw the boot complete
constexpr int kHubType = 1, kAmaType = 5;  // the partner's id_header bits 29:27: a hub, an alternate mode adapter

struct SwapView {
    bool enabled = false;          // the device tree turns the vendor's power-role swap on
    bool plugged = false;          // as View's
    bool partner = false;
    std::string powerRole, dataRole, portType, opMode, pd;   // as View's
    int productType = -1;          // the partner's product type (productType()), -1 unknown
    int64_t contractForMs = 0;     // how long the Cube has powered this partner under a PD contract (0 not)
    int64_t upForMs = 0;           // how long since Nano saw the boot complete
    bool host = false;             // a computer on the USB link (as View's)
    bool adb = false;              // an adb connection over the network: adbd restarts at a role change
    bool asleep = false;           // as View's
    std::string typecState;        // the monitor fix's state (Step's)
};

// The state, in its own system property: "" nothing asked for this plug-in; "ask:<ms>" asked then;
// "done:<ms>" asked then and it ended (swapped or not), nothing more until an unplug at least
// kSwapQuietMs later; "off:<ms>" the dock dropped out after the ask, nothing more until a restart.
struct SwapStep {
    std::string state;
    bool ask = false;              // write "sink" to the PD port's power_role, once
    const char* log = nullptr;
};

int productType(const std::string& idHeader);   // bits 29:27 of an id_header ("0x2c..."), -1 when unreadable
// A /proc/net/tcp or tcp6 table has an established connection on local port.
bool adbConnected(const std::string& procNetTcp, int port);
SwapStep swapStep(const SwapView& v, const std::string& state, int64_t nowMs, int64_t unpluggedSinceMs);

// The dock notices (build 43, NanoTypec.cpp has why): Nano says in plain words why a dock gives no
// picture or no charge. Read-only: nothing is written to the port.
constexpr int64_t kNoticeHpdMs = 15000;      // DisplayPort set up this long with no hot-plug from the dock: no picture
constexpr int64_t kNoticeContractMs = 5000;  // a dock seen under a PD contract, then this long without one
constexpr int64_t kNoticeUnplugMs = 5000;    // out this long is an unplug: the next plug-in may show them again
constexpr int kNoticeCharger = 1;            // "The dock needs its own charger"
constexpr int kNoticeReplug = 2;             // "Plug the dock in again"

struct NoticeView {
    bool plugged = false;          // as View's
    bool partner = false;
    std::string powerRole, opMode, pd;   // as View's
    int productType = -1;          // as SwapView's
    bool dpConfigured = false;     // the partner's DisplayPort alternate mode is entered and configured
    bool hotPlug = false;          // a DisplayPort connector is connected (the dock raised hot-plug)
    bool usbHub = false;           // a USB hub is enumerated behind the port (a dock, not a plain HDMI adapter)
    bool asleep = false;           // as View's: a notice waits until the screen is on
    int64_t dpForMs = 0;           // how long the Cube has powered the partner with DisplayPort configured and no
                                   // hot-plug (0 not)
    int64_t noContractForMs = 0;   // how long the Cube has powered the partner without a PD contract (0 not)
    std::string typecState;        // the monitor fix's state (Step's)
    std::string swapState;         // the swap's state (SwapStep's)
};

// The state, in its own system property: the letters of what this plug-in has had. "d" a dock (a hub
// or an alternate mode adapter) under a PD contract, the Cube its source; "c" the charger notice shown;
// "r" the plug-in-again notice shown. "" nothing yet. Cleared by an unplug of kNoticeUnplugMs.
struct NoticeStep {
    std::string state;
    int notice = 0;                // kNoticeCharger or kNoticeReplug to show now, 0 none
    const char* log = nullptr;
};

// A DisplayPort alternate mode's active file ("yes") and its displayport/configuration ("USB [sink]",
// "" when there is none): entered, and set up for DisplayPort (not left at USB).
bool dpModeConfigured(const std::string& active, const std::string& configuration);
NoticeStep noticeStep(const NoticeView& v, const std::string& state, int64_t nowMs, int64_t unpluggedSinceMs);

// A notice stays on the screen until it is closed or is no longer true (build 44, item docknotice2). The
// one on screen is in its own system property: "1" kNoticeCharger, "2" kNoticeReplug, "" none. The USB-C
// thread sets it and clears it once it is no longer true; the home clears it when it is closed. So the
// Nano process that draws the home shows it, and a close sticks.
constexpr const char* kNoticeUpProp = "sys.gammaos.nano.docknotice_up";
// The dock out this long: the notice on screen goes. The same as the unplug that ends the plug-in, so
// a dock that drops out and comes back sooner (a hard reset, a role change) keeps its notice: the
// plug-in's state would not let it show again.
constexpr int64_t kNoticeGoneMs = kNoticeUnplugMs;

// Whether the notice on screen (kNoticeCharger or kNoticeReplug, else false) is still true: the dock is
// still on the Cube (out for less than kNoticeGoneMs counts as on), the Cube does not take power from it
// (a dock that has power powers the Cube), for the charger notice no picture has come (no hot-plug),
// and for the plug-in-again notice the Cube, still the source, has no PD contract again.
bool noticeHolds(int notice, const NoticeView& v, int64_t nowMs, int64_t unpluggedSinceMs);

}  // namespace typec
}  // namespace android
