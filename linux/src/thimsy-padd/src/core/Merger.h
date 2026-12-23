// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The merger: source events in, the virtual pad's events out. Pure: no I/O, no clock.
//
// Each source's events are held until its SYN_REPORT, then applied together, and the output is
// the difference between what the pad should now show and what it last showed, in a fixed order
// (keys by code, then axes by code), followed by one SYN_REPORT per device that changed.
//
// Intercept (sys.thimsy.padd.intercept): turning it on releases every held output and centres
// every axis on the pad within one batch; from then on the pad gets nothing and the same events
// go to the tap (Dev::Tap) instead, for Nano's menu. Turning it off does the same the other way.
// On either switch the inputs held at that moment are suppressed until they are released, so a
// hotkey held while the menu opens never reaches the menu as a press, and a button held when it
// closes never reaches the game; axes resume at their current position.
//
// The same rules as every other padd device (docs/linux/controls.md 5 and 6):
//   - ABXY Swap (setSwap) exchanges BTN_SOUTH with BTN_EAST and BTN_NORTH with BTN_WEST on the
//     output, pad and tap alike;
//   - the face-button source tag (setFaceTag): EV_MSC MSC_SERIAL before every face button event,
//     so Nano reads the pad by its print (nano/NanoAbxy.h);
//   - the hotkey layer (setKeyHook) sees every key edge of the pad's buttons, after device.json's
//     remap and before the swap, and may keep a press from the pad (withholding); a withheld
//     press's release is withheld too. The d-pad is not a key here: it reaches games as the hat,
//     as on Android, where PhoneWindowManager never sees it either.
//
// Merge Controllers (docs/linux/controls.md 4.11, OA-76 Q1, OA-77; nano/NanoPadMerge.h): with merge room
// (the daemon's merger always has it), one external pad can be fed into the pad as one more source,
// mergedSource(), the index after device.json's sources. Its buttons, sticks, triggers and hat go
// to Thimsy Gamepad's by position (mergedRoutes), so a game sees one player-1 pad driven by both the
// built-in controls and that pad, as gammapad merges them into its one virtual pad on Android. Its
// face buttons carry the external tag (2) and the built-in pad's carry its own, as gammapad's
// VirtualGamepad tags each source. Because uinput cannot add capabilities later, merge room makes
// the pad declare the standard set from the start (computeLayout): every gamepad button, both
// sticks, the hat and FF_RUMBLE.
//
// The pad settings (docs/linux/controls.md 11.8, P-47 to P-49; core/Xform.h): the user calibration
// (cal_axis0, 1, 3 and 4) rescales the built-in sticks right after device.json's calibration, not a
// merged pad's (P-47: external pads keep their own ranges); then, after ABXY Swap and the hotkey
// layer's withholding, one output stage applies gammapad's transforms, remaps, combos, axis-to-button,
// button-to-axis and blacklist to what the pad, or the tap, would show. The standard set declared for
// merge room is every target Nano's pickers offer except the trigger axes, which go to BTN_TL2 and
// BTN_TR2 on a pad without them (nano/NanoPadTransform.h, step 9), so nothing is declared later and
// the layout games see does not change. While Nano's calibration wizard is open
// (sys.gammaos.gamepad.calibrating) both are left out, so the wizard measures the sticks as they are.
// With every setting at its default the stage is skipped: no cost per event.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "NanoPadStandard.h"
#include "NanoPadTransform.h"
#include "NanoTriggerGate.h"
#include "core/Calibrate.h"
#include "core/PadSpec.h"
#include "core/Xform.h"

namespace padd {

class TriggerGate;  // core/TriggerGate.h

struct SourceEvent {
    int source = -1;  // index into PadSpec::sources; anything else is ignored
    uint16_t type = 0;
    uint16_t code = 0;
    int32_t value = 0;
    int64_t timeNs = 0;
};

// Pad: the device itself (Thimsy Gamepad, or a Mirror's own device); Keys: Thimsy Keys; Tap: the
// intercept tap; Mouse: Thimsy Virtual Mouse, while Mouse Mode is on (core/MouseMode.h).
enum class Dev : uint8_t { Pad, Keys, Tap, Mouse };

struct OutEvent {
    Dev dev = Dev::Pad;
    uint16_t type = 0;
    uint16_t code = 0;
    int32_t value = 0;
    bool operator==(const OutEvent& o) const {
        return dev == o.dev && type == o.type && code == o.code && value == o.value;
    }
};

// What the virtual devices declare. The pad always has ABS_X and ABS_Y (centred and still when
// the device has no stick), because libudev-zero and SDL's evdev fallback only call a device
// with both a joystick. keysKeys empty means there is no "Thimsy Keys" device.
struct Layout {
    std::set<uint16_t> padKeys;
    std::map<uint16_t, AbsInfo> padAbs;  // min, max, fuzz, flat of each output axis
    std::set<uint16_t> keysKeys;
    bool ff = false;
    bool msc = false;  // EV_MSC MSC_SERIAL: the face-button source tag (Merger::setFaceTag)
};

// A key of a padd device going down or up, before ABXY Swap and before withholding: the hotkey
// layer's input (core/Chords.h).
struct KeyEdge {
    uint16_t code = 0;
    bool down = false;
    bool operator==(const KeyEdge& o) const { return code == o.code && down == o.down; }
};
// Called with one batch's key edges (releases first, then presses, each by code); returns the
// codes among the presses to keep from the device. Their releases are then kept too.
using KeyHook = std::function<std::set<uint16_t>(const std::vector<KeyEdge>& edges)>;

// The face buttons ABXY Swap exchanges in pairs, and the source tag goes before.
bool isFaceButton(uint16_t code);
// code with ABXY Swap applied: SOUTH <-> EAST, NORTH <-> WEST; anything else unchanged.
uint16_t swappedFace(uint16_t code);

// The layout for a spec; caps[i] is source i's capabilities when known (pass-through uses them;
// when unknown, the standard gamepad buttons and the hat). mergeRoom: also the standard buttons
// (BTN_SOUTH to BTN_THUMBR), the left and right sticks, the hat and FF_RUMBLE, whatever the device
// has, so a merged external pad has somewhere to go.
Layout computeLayout(const PadSpec& spec, const std::vector<std::optional<SourceCaps>>& caps,
                     bool mergeRoom = false);

// An analog trigger of a merged pad on a layout with no analog trigger axis: a key, pressed at
// kTriggerPress of the travel and let go below kTriggerRelease (out of kTriggerMax).
constexpr int32_t kTriggerPress = nanotrig::pressPoint(kTriggerMin, kTriggerMax);      // 128
constexpr int32_t kTriggerRelease = nanotrig::releasePoint(kTriggerMin, kTriggerMax);  // 96
// The input code standing for such a trigger's key (kTriggerKeyBase + its ABS_ code): above KEY_MAX,
// so it is never a real key.
constexpr uint16_t kTriggerKeyBase = 0x300;

// How a merged external pad reaches Thimsy Gamepad, by position. Pure.
//   - keys: each of the pad's buttons goes to the gamepad.rst code of its position, by the pad's code
//     family (nano/NanoPadStandard.h, OA-76 Q10): an xpad pad's left button (307) to BTN_WEST, its
//     top (308) to BTN_NORTH; an Xbox One S pad's first Bluetooth firmware's 306 to BTN_WEST and 308
//     (its LB) to BTN_TL; an alternative code too (an Xbox Bluetooth pad's KEY_BACK and KEY_HOMEPAGE,
//     AOSP's 02fd layout, to BTN_SELECT and BTN_MODE, on any pad); BTN_DPAD_* go to the hat; anything
//     else (BTN_C, BTN_Z, extra paddles) goes nowhere;
//   - sticks: ABS_X and ABS_Y to the left stick; ABS_RX and ABS_RY to the right, or ABS_Z and ABS_RZ
//     when the pad has no ABS_RX (hid-microsoft's Bluetooth Xbox layout);
//   - triggers: ABS_Z and ABS_RZ when the pad has ABS_RX (xpad, hid-playstation), else ABS_BRAKE
//     (left) and ABS_GAS (right), to the layout's ABS_Z and ABS_RZ when it has them, else to the
//     BTN_TL2 and BTN_TR2 keys (kTriggerPress);
//   - the hat: ABS_HAT0X and ABS_HAT0Y.
// source: the merged source's index, written into each AxisMap.
struct MergedRoutes {
    std::vector<std::pair<uint16_t, Target>> buttons;
    std::vector<AxisMap> axes;
    std::vector<std::pair<uint16_t, uint16_t>> triggerKeys;  // the pad's ABS_ trigger -> a pad key
    bool hat = false;
};
MergedRoutes mergedRoutes(const SourceCaps& caps, const Layout& layout, int source,
                          android::bmap::PadCodes codes = android::bmap::PadCodes::Standard);

class Merger {
 public:
    // mergeRoom: the layout has room for a merged external pad, and attachMerged works.
    Merger(const PadSpec& spec, const std::vector<std::optional<SourceCaps>>& caps, bool mergeRoom = false);
    ~Merger();  // gate_ is a TriggerGate, complete only in Merger.cpp

    const Layout& layout() const { return layout_; }

    // One source event. Output appears on its source's SYN_REPORT.
    void process(const SourceEvent& ev, std::vector<OutEvent>* out);

    // After SYN_DROPPED the source's events are ignored up to its next SYN_REPORT; then
    // needsSync() is true until syncSource() gives its whole state (EVIOCGKEY, EVIOCGABS).
    bool needsSync(int source) const;
    // Replaces the source's state: keysDown are the codes pressed, abs the axes' values. Also
    // used when a node is (re)opened. adopt: the source just took this place (the merged pad
    // attached): the keys held now are suppressed until released, as at an intercept switch, and
    // the key hook never hears them (neither their press nor their release); axes go on as they are.
    void syncSource(int source, const std::set<uint16_t>& keysDown,
                    const std::map<uint16_t, int32_t>& abs, std::vector<OutEvent>* out, bool adopt = false);
    // Gives the axis ranges of a node opened after the merger was made.
    void attachSource(int source, const SourceCaps& caps);
    // The node went away: everything it held is released, its axes return to rest. With gone, the
    // key hook is not told of the pad keys this leaves unheld (a removal, not the player letting
    // go): they are added to *gone instead, for the caller to tell the hotkey layer to forget.
    void dropSource(int source, std::vector<OutEvent>* out, std::set<uint16_t>* gone = nullptr);

    // ---- Merge Controllers ----

    // The merged pad's source index (process, syncSource and dropSource take it), -1 without merge
    // room.
    int mergedSource() const { return mergeRoom_ ? static_cast<int>(spec_.sources.size()) : -1; }
    // An external pad merged in (a pad merged before is let go first): its routes come from
    // mergedRoutes with its code family (core/PadClass.h's padCodesOf); faceTag goes before its face
    // buttons (core/PadClass.h's faceTagForExternal). Nothing is output until its state comes
    // (syncSource) or its events. False without merge room.
    bool attachMerged(const SourceCaps& caps, int faceTag, android::bmap::PadCodes codes, std::vector<OutEvent>* out);
    bool attachMerged(const SourceCaps& caps, int faceTag, std::vector<OutEvent>* out) {
        return attachMerged(caps, faceTag, android::bmap::PadCodes::Standard, out);
    }
    // The merged pad taken out: what it held is released, its axes return to rest, its routes go.
    // gone: as dropSource's (the Router always passes it: the pad left, or it moves to its mirror).
    void detachMerged(std::vector<OutEvent>* out, std::set<uint16_t>* gone = nullptr);
    bool hasMerged() const { return merged_; }

    void setIntercept(bool on, std::vector<OutEvent>* out);
    bool intercept() const { return intercept_; }
    // A parked game coming back to the pad (Keep Running, parity item 19), as after a sleep's thaw:
    // the stream in use lets go of every key and centres every axis in one batch, then shows the axes
    // where they are; the inputs held now are suppressed until released (as at an intercept switch),
    // so the press that resumed it never reaches the game, and its evdev backlog ends released.
    void releaseHeld(std::vector<OutEvent>* out);

    // ABXY Swap. A change shows at once, in one batch: a face button held then is released on its
    // old code and pressed on its new one, so nothing is ever released on the wrong code.
    void setSwap(bool on, std::vector<OutEvent>* out);
    bool swap() const { return swap_; }
    // A hotkey chord that takes the triggers started or ended (core/Chords.h's triggerChord,
    // through the Router): an ABS_Z/ABS_RZ output it takes goes to rest, or comes back, in
    // one batch (core/TriggerGate.h). With no trigger axes in the layout (both ARCs, where a
    // merged pad's triggers are the BTN_TL2/BTN_TR2 keys the hook already withholds) the gate
    // has no sides and this costs one branch.
    void setTriggerChord(bool on, std::vector<OutEvent>* out);
    // The face-button source tag (core/PadClass.h: 1 Nintendo print, 2 Xbox); 0 sends none. Sets
    // layout().msc, so call it before the device is created.
    void setFaceTag(int tag);
    int faceTag() const { return faceTag_; }
    // The hotkey layer's hook; none withholds nothing.
    void setKeyHook(KeyHook hook) { hook_ = std::move(hook); }
    // The pad keys withheld now (tests; a resync keeps them out).
    const std::set<uint16_t>& withheld() const { return withheld_; }

    // ---- the pad settings (core/Xform.h) ----

    // The transform settings and the user calibration (core/Xform.h's xformConfigFrom). A change shows
    // at once, in one batch: a key held then is released on its old target and pressed on its new one.
    void setXform(const android::padxform::Config& c, std::vector<OutEvent>* out);
    const android::padxform::Config& xform() const { return xform_.config(); }
    // Nano's calibration wizard is open: the user calibration and the output stage are left out.
    void setCalibrating(bool on, std::vector<OutEvent>* out);
    bool calibrating() const { return calibrating_; }

    // The value the active stream last showed for an output (tests).
    int32_t shown(uint16_t type, uint16_t code) const;

 private:
    struct Slot {
        Dev dev;  // Pad or Keys
        uint16_t type;
        uint16_t code;
        int32_t neutral;
    };
    struct Axis {
        AxisMap map;
        AxisRange range;
        std::optional<int32_t> raw;
    };
    using Input = std::pair<int, uint16_t>;  // source, code

    struct TriggerKey {
        uint16_t abs = 0;  // the merged pad's ABS_ trigger
        AxisRange range;
        bool down = false;
    };

    void apply(const SourceEvent& ev);
    bool routed(const Input& in) const;
    std::vector<Target> routesOf(const Input& in) const;
    // What the pad should show now; tags, when given: the source tag each face button slot that is
    // pressed carries (0: the pad's own).
    std::vector<int32_t> desired(std::vector<int>* tags = nullptr) const;
    void flush(std::vector<OutEvent>* out);
    void emitTo(const std::vector<int32_t>& target, const std::vector<int>* tags, bool tap,
                std::vector<OutEvent>* out);
    void rebuildAxisRoutes();
    bool validSource(int source) const { return source >= 0 && source < sourceCount_; }
    void suppressHeld();
    // The gate over the ABS_Z/ABS_RZ outputs, fed from a raw desired() state; and its block
    // applied to one, which also holds an output at rest while the hook keeps that side's
    // BTN_TL2/BTN_TR2 (withheld_). The gate's synthetic keys join physicalKeys(), so a
    // trigger axis with no key driving it still fires the L2/R2 hotkeys, and a real BTN_TL2
    // held at the same time is one press to the hook, let go when both are.
    void gateUpdate(const std::vector<int32_t>& raw);
    void gateApply(std::vector<int32_t>* target) const;
    std::set<uint16_t> physicalKeys() const;
    void noteEdges();
    std::vector<int32_t> neutral() const;
    // The output stage on a desired() state (pad slots only), the face buttons' tags following their
    // keys through a remap or a combo.
    void transform(std::vector<int32_t>* v, std::vector<int>* tags);

    PadSpec spec_;
    Layout layout_;
    std::vector<Slot> slots_;
    std::map<std::pair<uint16_t, uint16_t>, size_t> slotIndex_;  // (type, code) -> slot
    std::map<Input, std::vector<Target>> buttonRoutes_;
    std::vector<Axis> axes_;
    std::map<std::pair<int, uint16_t>, std::vector<size_t>> axisRoutes_;  // (source, ABS_) -> axes_
    int passSource_ = -1;  // the kernel-joypad source when passing through
    bool mergeRoom_ = false;
    int sourceCount_ = 0;  // device.json's sources, plus the merged pad's slot with merge room
    bool merged_ = false;
    int mergedTag_ = 0;
    std::map<uint16_t, int32_t> mergedHat_;  // the merged pad's ABS_HAT0X/Y
    bool mergedHatRouted_ = false;
    std::vector<TriggerKey> triggerKeys_;  // the merged pad's analog triggers played as keys

    std::set<Input> held_;
    std::set<Input> suppressed_;
    std::set<Input> adopted_;  // held when their source was adopted (syncSource's adopt): unseen by the hook
    std::map<uint16_t, int32_t> passHat_;  // ABS_HAT0X/Y passed through from passSource_

    std::vector<std::vector<SourceEvent>> pending_;
    std::vector<bool> dropping_;
    std::vector<bool> needsSync_;

    bool intercept_ = false;
    std::vector<int32_t> shownLive_;
    std::vector<int32_t> shownTap_;
    // The tag each face button slot went down with, per stream, so its release carries the same.
    std::vector<int> pressTagLive_;
    std::vector<int> pressTagTap_;

    bool swap_ = false;
    int faceTag_ = 0;
    KeyHook hook_;
    std::set<uint16_t> physical_;  // pad key targets held, suppressed or not (the hook's view)
    std::set<uint16_t> withheld_;  // pad key targets the hook keeps from the pad until released

    std::unique_ptr<TriggerGate> gate_;  // over the layout's ABS_Z/ABS_RZ, when it has them
    bool gateAdopt_[2] = {false, false};  // a merged pad attaching with a trigger held

    XformStage xform_;
    std::map<int, android::padxform::UserCal> userCal_;  // by output ABS_ code (kCalAxes)
    bool calibrating_ = false;
    int64_t nowNs_ = 0;  // the time of the last batch (SYN_REPORT), for the combo window
};

}  // namespace padd
