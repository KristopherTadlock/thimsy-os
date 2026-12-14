// gammapad gives apps the face buttons by position, as on an Xbox pad: a Nintendo-layout pad's (the
// built-in pad, which reports them by print) are swapped, and ABXY Swap
// (persist.gammaos.gamepad.abxy_swap) then swaps every pad's. Nano's menus and drastic-nano's overlay read
// each pad's by its print (A confirms), so they undo that on gammapad's virtual pad (unswap); their game
// players take what apps get, by position (gameCode). gammapad says which
// layout each face button comes from with an EV_MSC MSC_SERIAL event before it
// (VirtualGamepad::writeEvent): 1 Nintendo, 2 Xbox.
// On Linux thimsy-padd does the same on every device it makes (Thimsy Gamepad and each external pad's
// mirror, docs/linux/controls.md 5.4), all with a phys starting "thimsy-padd/"; no Android device has
// that phys, so nothing changes on Android.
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
// gammapad's virtual pad is the XInput family (Generic.kl reads it so), so the built-in pad reads as it
// did on Android; an external pad gammapad passes through as its driver sends it is read with the
// virtual pad's family until gammapad gives every pad in that family (TODO.md, the AOSP job).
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

// The virtual pad (gammapad's VirtualGamepad.cpp kPhysId), or a thimsy-padd device on Linux.
inline bool isGammapadPad(int fd) {
    char phys[64] = {};
    return fd >= 0 && ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys) >= 0 &&
           (strcmp(phys, "gammapad-virtual") == 0 || strncmp(phys, "thimsy-padd/", 12) == 0);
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
// device sends gamepad.rst codes (Thimsy Gamepad) or the pad's own family (a mirror), so the key is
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
inline void unswap(int fd, input_event& ev) { unswapWith(fd, ev, isGammapadPad, swapOn, codesOf); }

// Linux's intercept tap (nano/platform/linux/InputPolicy.h): the events of one thimsy-padd device,
// keyed by tapKey(player) instead of an fd, so each pad's tags, held buttons and code family (setCodes
// from the pad record) are its own.
constexpr int kTapKeyBase = 1023;
inline int tapKey(int player) { return kTapKeyBase - (player > 0 && player < 64 ? player : 63); }
inline void unswapTagged(int key, input_event& ev) {
    unswapAs(key, ev, [](int) { return true; });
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
