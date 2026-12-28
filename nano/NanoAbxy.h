// gammapad gives apps the face buttons by position, as on an Xbox pad: a Nintendo-layout pad's (the
// built-in pad, which reports them by print) are swapped, and ABXY Swap
// (persist.gammaos.gamepad.abxy_swap) then swaps player 1's (padmerge56: players 2..16 always get
// their buttons by position). Nano's menus read
// each pad's by its print (A confirms), so they undo that on gammapad's virtual pad (unswap); their game
// players take what apps get, by position (gameCode). gammapad says which
// layout each face button comes from with an EV_MSC MSC_SERIAL event before it
// (VirtualGamepad::writeEvent): 1 Nintendo, 2 Xbox.
// On Linux thimsy-padd does the same on its players' devices ("Thimsy Gamepad" for player 1, "Thimsy
// Player <N>" for 2 to 16; docs/linux/controls.md 4.2 and 5.4), whose phys is "thimsy-padd/p<N>"; no
// Android device has that phys, so nothing changes on Android.
//
// The codes first (OA-76 Q10, controls.md 5.4): drivers do not agree on the top and left buttons. xpad
// and the Xbox Bluetooth pads send the left one as 307 and the top as 308, gamepad.rst's pads the other
// way round (NanoPadStandard.h's code families). Every key read from a device is first turned into the
// gamepad.rst code for its position (bmap::toStandard with the device's family: its phys, ids and
// kernel driver, read once per open fd; on Linux's tap, the family padd sends in each pad record). So
// after unswap the top button is BTN_NORTH and the left BTN_WEST on every pad, as Nano's menus, prompts
// and pad model name them, and the bottom and right buttons are read by their print as before:
//   - Swap off, an Xbox print (tag 2): as given. A Nintendo print (tag 1, the built-in pad): bottom and
//     right exchanged back to the print (printed A confirms), top and left left at their positions.
//   - Swap on: every pad's face buttons swapped back (bottom with right, top with left), so the print
//     of a Nintendo pad is as given and an Xbox pad's is swapped back.
// gammapad's slot devices are the XInput family (Generic.kl reads them so), so the built-in pad reads as it
// did on Android, and so does an external pad: gammapad reads each one through Android's key layout for
// it (KeyLayoutParser), whose codes are that family's.
#pragma once

#include <atomic>
#include <cutils/properties.h>
#include <limits.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include "NanoPadStandard.h"

namespace nanoabxy {

using PadCodes = android::bmap::PadCodes;

inline int swapped(int code) {
    switch (code) {
        case BTN_A: return BTN_B;
        case BTN_B: return BTN_A;
        case BTN_X: return BTN_Y;
        case BTN_Y: return BTN_X;
        default: return code;
    }
}

// Bottom with right only (the pair a Nintendo print names the other way round from an Xbox print).
inline int swappedAB(int code) {
    switch (code) {
        case BTN_A: return BTN_B;
        case BTN_B: return BTN_A;
        default: return code;
    }
}

inline bool swapOn() {
    return property_get_int32("persist.gammaos.gamepad.abxy_swap", 0) != 0;
}

// A slot device's phys is "gammapad-virtual:p<N>" (player_slots_plan.md section 6.1); the
// pre-slots virtual pad was plain "gammapad-virtual". slotFromPhys is pure (host-tested):
// N for a well-formed slot phys (1..16, no leading zero), else 0. On Linux thimsy-padd's is
// "thimsy-padd/p<N>" (thimsy/padd_protocol.h's kPhysPrefix): the same players.
inline constexpr char kSlotPhys[] = "gammapad-virtual:p";
inline constexpr char kPaddPhys[] = "thimsy-padd/";
inline constexpr char kPaddSlotPhys[] = "thimsy-padd/p";
inline int slotFromPhys(const char* phys) {
    if (!phys) return 0;
    const char* s = nullptr;
    if (strncmp(phys, kSlotPhys, sizeof(kSlotPhys) - 1) == 0) s = phys + sizeof(kSlotPhys) - 1;
    else if (strncmp(phys, kPaddSlotPhys, sizeof(kPaddSlotPhys) - 1) == 0) s = phys + sizeof(kPaddSlotPhys) - 1;
    else return 0;
    if (*s < '1' || *s > '9') return 0;
    int n = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return 0;
        n = n * 10 + (*s - '0');
        if (n > 16) return 0;
    }
    return n;
}

// gammapad's own pad device: a slot device, or the pre-slots virtual pad.
inline bool isGammapadPadPhys(const char* phys) {
    return phys && (strcmp(phys, "gammapad-virtual") == 0 || slotFromPhys(phys) != 0);
}

inline bool readPhys(int fd, char* phys, size_t size) {
    if (fd < 0 || size == 0) return false;
    phys[0] = '\0';
    return ioctl(fd, EVIOCGPHYS(size - 1), phys) >= 0;
}

// The virtual pad (gammapad's VirtualGamepad.cpp kPhysId: a slot device), or a thimsy-padd device on Linux.
inline bool isGammapadPad(int fd) {
    char phys[64] = {};
    return readPhys(fd, phys, sizeof(phys)) &&
           (isGammapadPadPhys(phys) || strncmp(phys, kPaddPhys, sizeof(kPaddPhys) - 1) == 0);
}

// Thimsy's own devices that are no player: gammapad's Trigger Keys and companion keyboard, padd's Thimsy
// Keys and mouse.
inline bool isThimsyKeysPhys(const char* phys) {
    return phys && slotFromPhys(phys) == 0 &&
           (strncmp(phys, "gammapad-", 9) == 0 || strncmp(phys, kPaddPhys, sizeof(kPaddPhys) - 1) == 0);
}

// The slot an fd is (1..16), or 0 when it is no slot device. Read once per fd at open and
// cached by the caller (mFdPlayer); this reads the phys each call, for the rare paths.
inline int slotOf(int fd) {
    char phys[64] = {};
    return readPhys(fd, phys, sizeof(phys)) ? slotFromPhys(phys) : 0;
}

// Which player an evdev node belongs to, for the menu/hotkey filters (sections 8.2, 11):
// N (1..16) for a slot device, -1 for a raw gamepad node (EV_ABS with ABS_X or a hat, and a
// key in BTN_JOYSTICK..BTN_THUMBR), 0 for everything else (touch, power, volume, keyboards,
// gpio-keys, gammapad's Trigger Keys and companion keyboard). Pure: the caller reads the bits.
inline int classifyPlayer(const char* phys, bool hasAbs, bool hasPadKey) {
    const int slot = slotFromPhys(phys);
    if (slot != 0) return slot;
    if (isThimsyKeysPhys(phys)) return 0;
    // Section 8.2: a raw pad has BOTH an axis (ABS_X or a hat) and a pad key. A node with only
    // keys is not one: BTN_SELECT/BTN_START/BTN_MODE sit inside BTN_JOYSTICK..BTN_THUMBR, so a
    // gpio-keys or companion node that reports them would otherwise be dropped from the menus
    // while slots exist.
    return hasAbs && hasPadKey ? -1 : 0;
}

// Whether an event from a node of this class may drive a menu: player 1
// and non-gamepad nodes always; slots 2..16 never; a raw pad only while no slot device
// exists (Controller Enable off: every controller drives the menus, Q18). Thimsy's hotkeys
// need this too, and are player 1's also with Controller Enable off (NanoFirstPad.h).
inline bool menuEventAllowed(int player, bool anySlot) {
    if (player >= 2) return false;
    if (player == -1) return !anySlot;
    return true;
}

// playerOfFd: classifyPlayer from the fd itself (phys, key and axis bits), at open.
inline int playerOfFd(int fd) {
    if (fd < 0) return 0;
    char phys[64] = {};
    readPhys(fd, phys, sizeof(phys));
    const int slot = slotFromPhys(phys);
    if (slot != 0) return slot;
    if (isThimsyKeysPhys(phys)) return 0;
    unsigned long absBits[(ABS_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))] = {};
    unsigned long keyBits[(KEY_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))] = {};
    auto has = [](const unsigned long* bits, int code) {
        return ((bits[code / (8 * sizeof(unsigned long))] >> (code % (8 * sizeof(unsigned long)))) & 1UL) != 0;
    };
    const bool hasAbs = ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absBits)), absBits) >= 0 &&
                        (has(absBits, ABS_X) || has(absBits, ABS_HAT0X) || has(absBits, ABS_HAT0Y));
    bool hasPadKey = false;
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits) >= 0) {
        for (int code = BTN_JOYSTICK; code <= BTN_THUMBR && !hasPadKey; code++)
            hasPadKey = has(keyBits, code);
    }
    return classifyPlayer(phys, hasAbs, hasPadKey);
}

// Whether a raw node's ABS_X and ABS_Y are a stick, from its class (classifyPlayer) and what else it is. A
// touch panel, a tablet and a pad's motion sensors report the same two axes for a finger, a pen or gravity.
inline bool isRawStick(int player, bool touchKey, bool directOrPointer, bool motionSensor) {
    return player == -1 && !touchKey && !directOrPointer && !motionSensor;
}

// Whether fd's ABS_X and ABS_Y may move a menu: Thimsy's own pads', and a raw pad's (isRawStick). Reads
// the device's bits: once per fd, cached by the caller.
inline bool isStickFd(int fd) {
    if (fd < 0) return false;
    if (isGammapadPad(fd)) return true;
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
    unsigned long props[(INPUT_PROP_CNT + kBits - 1) / kBits] = {};
    auto has = [](const unsigned long* bits, int b) { return ((bits[b / kBits] >> (b % kBits)) & 1UL) != 0; };
    const bool touchKey = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 && has(keys, BTN_TOUCH);
    const bool known = ioctl(fd, EVIOCGPROP(sizeof(props)), props) >= 0;
    return isRawStick(playerOfFd(fd), touchKey,
                      known && (has(props, INPUT_PROP_DIRECT) || has(props, INPUT_PROP_POINTER)),
                      known && has(props, INPUT_PROP_ACCELEROMETER));
}

// held: per face button held (BTN_A..BTN_Y order), the code it was given, plus kFlip when it came from
// an Xbox-layout pad (for modelCode) and kGameSwap when ABXY Swap applied to it (for gameCode).
constexpr unsigned short kFlip = 0x8000, kGameSwap = 0x4000, kCodeMask = 0x3fff;

struct FdState {
    std::atomic<unsigned char> tag{0};   // last tag: 0 none yet (taken as Nintendo), 1 Nintendo, 2 Xbox
    std::atomic<bool> flip{false};       // the face button last decoded came from an Xbox-layout pad
    std::atomic<bool> gameSwap{false};   // ABXY Swap applies to the face button last decoded
    std::atomic<unsigned short> held[4] = {};
    std::atomic<signed char> codes{-1};  // the device's code family (PadCodes); -1: not read yet
};

inline FdState& stateOf(int fd) {
    static FdState sStates[1024];
    return sStates[(unsigned)fd % 1024u];
}

inline int faceIndex(int code) {
    switch (code) {
        case BTN_A: return 0;
        case BTN_B: return 1;
        case BTN_X: return 2;
        case BTN_Y: return 3;
        default: return -1;
    }
}

// Drops what fd's held face buttons were given, and its code family (read again at its next key): its
// events were discarded unread, or it is a newly opened device that may reuse a closed one's number.
inline void forget(int fd) {
    if (fd < 0) return;
    for (auto& h : stateOf(fd).held) h.store(0, std::memory_order_relaxed);
    stateOf(fd).codes.store(-1, std::memory_order_relaxed);
}

// An event of fd discarded unread (the overlay's raise drops what queued while it was hidden): only the
// source tag is kept, so the pad that pressed the chord which raised it is known (sourceTag). The last tag
// says nothing about a code, so no event is decoded with it: each face button brings its own.
inline void observeTag(int fd, const input_event& ev) {
    if (fd >= 0 && ev.type == EV_MSC && ev.code == MSC_SERIAL && (ev.value == 1 || ev.value == 2))
        stateOf(fd).tag.store((unsigned char)ev.value, std::memory_order_relaxed);
}

// The code family of fd (or of Linux's tap key) given by the caller: the tap's pad record, a test.
inline void setCodes(int fd, PadCodes codes) {
    if (fd < 0) return;
    stateOf(fd).codes.store((signed char)codes, std::memory_order_relaxed);
}

// The family set for fd; Standard (codes as gamepad.rst says, unchanged) when none was.
inline PadCodes storedCodes(int fd) {
    const signed char c = fd >= 0 ? stateOf(fd).codes.load(std::memory_order_relaxed) : -1;
    return c < 0 ? PadCodes::Standard : android::bmap::padCodesFromNumber(c);
}

// The kernel driver bound to an open event node's HID device or USB interface: the basename of
// /sys/dev/char/<major>:<minor>/device/device/driver (the input device, then its parent); "" when it
// cannot be read. Nano runs as root on Android and reads sysfs on Linux.
inline void readDriver(int fd, char* out, size_t size) {
    out[0] = '\0';
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISCHR(st.st_mode)) return;
    char path[96];
    snprintf(path, sizeof(path), "/sys/dev/char/%u:%u/device/device/driver", major(st.st_rdev),
             minor(st.st_rdev));
    char link[PATH_MAX];
    const ssize_t n = readlink(path, link, sizeof(link) - 1);
    if (n <= 0) return;
    link[n] = '\0';
    const char* base = strrchr(link, '/');
    snprintf(out, size, "%s", base ? base + 1 : link);
}

// An open device's code family, from its phys, ids and driver (bmap::padCodesFor).
inline PadCodes readPadCodes(int fd) {
    struct input_id id {};
    if (fd < 0 || ioctl(fd, EVIOCGID, &id) < 0) return PadCodes::Standard;
    char phys[64] = {};
    if (ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys) < 0) phys[0] = '\0';
    char driver[64];
    readDriver(fd, driver, sizeof(driver));
    return android::bmap::padCodesFor(id.bustype, id.vendor, id.product, driver, phys);
}

// fd's family, read once and kept until forget(fd).
inline PadCodes codesOf(int fd) {
    if (fd < 0) return PadCodes::Standard;
    if (stateOf(fd).codes.load(std::memory_order_relaxed) < 0) setCodes(fd, readPadCodes(fd));
    return storedCodes(fd);
}

// A captured key in the code space Nano's editors store and gammapad and thimsy-padd read their rules
// in (NanoPadRemap.h): gammapad's virtual pad's own codes, where 307 is the left button and 308 the
// top, crossed against gamepad.rst (NanoPadTransform.h's ruleFromStandard does the same for padd).
// Custom Button Actions' "press a button" capture stores what it reads raw, before unswap. On Android
// that is the virtual pad's code already (the XInput family: unchanged here). On Linux a thimsy-padd
// device sends gamepad.rst codes, so the key is
// turned into the virtual pad's code for its position: stored raw, a rule on the left button would
// be read by padd as one on the top. Any other device (a keyboard, a raw node with gammapad off) is
// left as read, as before.
inline int ruleFromStandard(int code) { return code == BTN_NORTH ? BTN_WEST : code == BTN_WEST ? BTN_NORTH : code; }
template <typename IsPad, typename Codes>
inline int ruleCodeWith(int fd, int code, IsPad isPad, Codes codes) {
    if (fd < 0 || !isPad(fd)) return code;
    return ruleFromStandard(android::bmap::toStandard(codes(fd), code));
}
inline int ruleCode(int fd, int code) { return ruleCodeWith(fd, code, isGammapadPad, codesOf); }

// unswap's work for a source whose pad check is isPad(fd) (an open device, or Linux's intercept tap,
// which has no fd to ask and whose every batch is from a thimsy-padd device: unswapTagged), with ABXY
// Swap read by swap() (swapOn; the host tests give their own, test/unit/NanoAbxy_test.cpp) and the
// device's code family by codes(fd) (codesOf, storedCodes).
template <typename IsPad, typename SwapOn, typename Codes>
inline void unswapWith(int fd, input_event& ev, IsPad isPad, SwapOn swap, Codes codes) {
    if (fd < 0) return;
    if (ev.type == EV_MSC && ev.code == MSC_SERIAL && (ev.value == 1 || ev.value == 2)) {
        if (isPad(fd)) stateOf(fd).tag.store((unsigned char)ev.value, std::memory_order_relaxed);
        return;
    }
    if (ev.type != EV_KEY) return;
    // Every key at its gamepad.rst code first, so the top button is BTN_NORTH whatever the driver.
    ev.code = (unsigned short)android::bmap::toStandard(codes(fd), ev.code);
    const int i = faceIndex(ev.code);
    if (i < 0) return;
    FdState& st = stateOf(fd);
    const unsigned short given = ev.value == 1 ? 0 : st.held[i].load(std::memory_order_relaxed);
    if (given) {
        ev.code = given & kCodeMask;
        st.flip.store((given & kFlip) != 0, std::memory_order_relaxed);
        st.gameSwap.store((given & kGameSwap) != 0, std::memory_order_relaxed);
        if (ev.value == 0) st.held[i].store(0, std::memory_order_relaxed);
        return;
    }
    bool flip = false, gameSwap = false;
    if (isPad(fd)) {
        flip = st.tag.load(std::memory_order_relaxed) == 2;
        gameSwap = swap();
        // Bottom and right: a Nintendo print back to its print, ABXY Swap undone (the pair's swap when
        // exactly one of the two applies). Top and left: ABXY Swap undone; they stay at their positions.
        const bool topLeft = i >= 2;
        if (topLeft ? gameSwap : (!flip != gameSwap)) ev.code = swapped(ev.code);
    }
    st.flip.store(flip, std::memory_order_relaxed);
    st.gameSwap.store(gameSwap, std::memory_order_relaxed);
    if (ev.value != 0)
        st.held[i].store((unsigned short)(ev.code | (flip ? kFlip : 0) | (gameSwap ? kGameSwap : 0)),
                         std::memory_order_relaxed);
}

// The same with the family set for fd (setCodes; Standard when none was): the host tests.
template <typename IsPad, typename SwapOn>
inline void unswapWith(int fd, input_event& ev, IsPad isPad, SwapOn swap) {
    unswapWith(fd, ev, isPad, swap, storedCodes);
}

template <typename IsPad>
inline void unswapAs(int fd, input_event& ev, IsPad isPad) {
    unswapWith(fd, ev, isPad, swapOn, storedCodes);
}

// A face button read from fd, as its print names it. Every event read from the fd goes through here,
// so the source tags are seen in order. A release gets the code its press got, whatever its tag: the
// pads share the virtual pad's key state, and gammapad's own releases carry the last pad's tag. The
// fd's code family is read at its first key (codesOf).
inline void unswap(int fd, input_event& ev) {
    // ABXY Swap is player 1's only (padmerge56 req 5): slot 1's, and the pre-slots pad's.
    unswapWith(fd, ev, isGammapadPad, [fd] { return swapOn() && slotOf(fd) <= 1; }, codesOf);
}

// Linux's intercept tap (nano/platform/linux/InputPolicy.h): the events of one thimsy-padd device,
// keyed by tapKey(player) instead of an fd, so each pad's tags, held buttons and code family (setCodes
// from the pad record) are its own.
constexpr int kTapKeyBase = 1023;
inline int tapKey(int player) { return kTapKeyBase - (player > 0 && player < 64 ? player : 63); }
inline void unswapTagged(int key, input_event& ev) {
    // ABXY Swap is player 1's only, as in unswap.
    unswapWith(key, ev, [](int) { return true; }, [key] { return key == tapKey(1) && swapOn(); }, storedCodes);
}

// The layout of the pad the event just read from fd came from, as the tags number them: 1 Nintendo (the
// built-in controls), 2 Xbox (any other pad), 0 when no tag was seen yet. A face button goes by what it was
// decoded as (a release keeps its press's pad), any other event by the last tag. code 0: the last tag.
inline int sourceTag(int fd, int code = 0) {
    if (fd < 0) return 0;
    const FdState& st = stateOf(fd);
    const int tag = st.tag.load(std::memory_order_relaxed);
    if (tag != 0 && faceIndex(code) >= 0) return st.flip.load(std::memory_order_relaxed) ? 2 : 1;
    return tag;
}

// The face button code just decoded from fd by unswap, as the built-in pad's model names that
// position (bmap::padModel for the virtual pad): an Xbox-layout pad's bottom button arrives as BTN_A
// but sits where the built-in pad's BTN_B does. Its top and left buttons are already the positions
// the model names (BTN_NORTH and BTN_WEST), so only bottom and right move.
inline int modelCode(int fd, int code) {
    return fd >= 0 && faceIndex(code) >= 0 && stateOf(fd).flip.load(std::memory_order_relaxed) ? swappedAB(code)
                                                                                               : code;
}

// The face button a game gets for the code just decoded from fd: the position as the built-in pad's
// print names it (modelCode), swapped by ABXY Swap as gammapad swaps it for apps.
inline int gameCode(int fd, int code) {
    const int m = modelCode(fd, code);
    return faceIndex(m) >= 0 && stateOf(fd).gameSwap.load(std::memory_order_relaxed) ? swapped(m) : m;
}

}  // namespace nanoabxy
