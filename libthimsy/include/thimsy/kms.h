// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A DRM card's display objects and DRM leases (DUAL-1; DECISIONS.md CU-DUAL), on the kernel's uapi
// ioctls (<drm/drm.h>, <drm/drm_mode.h>: no libdrm). Shared by thimsy-session, which leases one
// output to a game and another to the overlay while the screens are arranged as Dual Screen, and
// any other Linux side that reads a card's connectors.
//
// Every call goes through an IoctlFn, so the tests drive them with a fake card
// (testing/fake_kms.h) and the real code passes kms::sysIoctl.
//
// A lease (the kernel's drm_lease.c) hands a set of objects, at least one connector and one CRTC,
// and with universal planes at least one plane, to a new file descriptor. Its holder is DRM master
// of those objects alone: it sees no others, sets modes and flips on them, and needs no master of
// the card. Only the card's master can make one (the lessor); a lessee can make none. Revoking a
// lease, or the lessor closing its descriptor, takes the objects back: the lessee's descriptor
// stays open but every call on them fails.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace thimsy {
namespace kms {

// How a lease reaches the program that draws on it: inherited as descriptor kLeaseFdNumber, with
// kLeaseFdEnv set to that number. thimsy-session hands the game its lease so, and thimsy-stage the
// overlay its own; libthimsy-plane's open() (core/lease.h, which repeats these in C) gives that
// descriptor in place of /dev/dri/card*, so a game's own KMS code draws on its lease unchanged.
constexpr int kLeaseFdNumber = 9;
constexpr const char kLeaseFdEnv[] = "THIMSY_DRM_LEASE_FD";
// The card the session leases from, and the one path libthimsy-plane's open() answers with the lease.
constexpr const char kLeaseCardPath[] = "/dev/dri/card0";

// ioctl(2)'s shape. Returns 0 or -1 with errno set, as ioctl does.
using IoctlFn = std::function<int(int fd, unsigned long request, void* arg)>;
// The real one: ioctl, retried on EINTR and EAGAIN as libdrm's drmIoctl does.
int sysIoctl(int fd, unsigned long request, void* arg);

// The kernel's name of a connector type (drm_connector.c's drm_connector_enum_list): "HDMI-A",
// "DSI", "DP" ...; "Unknown" for a type it does not list.
const char* connectorTypeName(uint32_t type);
// A connector's name as sysfs and the session name it: "<type name>-<type id>", e.g. "HDMI-A-1".
std::string connectorName(uint32_t type, uint32_t typeId);

enum class PlaneType { Overlay, Primary, Cursor };

struct Connector {
    uint32_t id = 0;
    std::string name;             // "HDMI-A-1"
    bool connected = false;       // DRM_MODE_CONNECTED, as the kernel last saw it (no probe)
    std::vector<uint32_t> crtcs;  // the CRTCs its encoders can drive, by id
};

struct Plane {
    uint32_t id = 0;
    PlaneType type = PlaneType::Overlay;
    std::vector<uint32_t> crtcs;  // the CRTCs it can be on, by id
};

// What a card has, in the kernel's order.
struct Card {
    std::vector<uint32_t> crtcs;
    std::vector<Connector> connectors;
    std::vector<Plane> planes;

    const Connector* connector(const std::string& name) const;
};

// Reads the card: asks for universal planes (so primary and cursor planes are listed), then the
// resources, each connector without probing it (no EDID read: one mode asked for, as Nano's
// findConnector does), its encoders' CRTCs, and each plane with its "type" property. False with
// *err when a call fails.
bool readCard(int fd, const IoctlFn& io, Card* out, std::string* err);

// One lease's objects: an output, the CRTC that drives it and the planes it gets.
struct LeaseSet {
    std::string connector;
    uint32_t connectorId = 0;
    uint32_t crtcId = 0;
    std::vector<uint32_t> planes;   // its primary plane first

    // Every object id, for createLease: the connector, the CRTC, the planes.
    std::vector<uint32_t> objects() const;
};

// Splits the card between the named connectors, one lease each, in their order: each gets a CRTC of
// its own that it can drive and that has a primary plane of its own, tried in the card's order (the
// first connector's choice first, so the first one, the main screen, keeps the CRTC it would get
// alone where the others allow it). Then every other plane goes to the first lease whose CRTC it can
// be on: a plane both can use goes to the first. False with *why when a connector is not on the
// card, or the CRTCs or primary planes do not go round.
bool planLeases(const Card& card, const std::vector<std::string>& connectors, std::vector<LeaseSet>* out,
                std::string* why);

// --- Lighting an output on a card one holds (DUAL-1b2: the home's second screen; CU-DUAL-9) --------
//
// The legacy modeset calls: a CRTC shows a framebuffer through its own primary plane, which the
// driver chose. The caller is the card's master, or holds a lease of the objects.

// One mode of a connector, as the kernel lists it.
struct Mode {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t refreshHz = 0;       // drm_mode_modeinfo.vrefresh
    bool preferred = false;       // DRM_MODE_TYPE_PREFERRED
    bool interlaced = false;      // DRM_MODE_FLAG_INTERLACE or DBLSCAN
    std::vector<uint8_t> info;    // the kernel's struct drm_mode_modeinfo, as listed: what setCrtc sets
};

// Connector connectorId's modes, in the kernel's order. Without probe: as it last listed them (no EDID
// read), as readCard. With probe the kernel asks the connector first, as for a monitor about to be lit:
// at a hotplug it notes only that one is there while a program is the card's master, so the list is
// still empty, or the last monitor's. The caller is the card's master then, or holds a lease of the
// connector. False with *err when a call fails.
bool readModes(int fd, const IoctlFn& io, uint32_t connectorId, bool probe, std::vector<Mode>* out,
               std::string* err);

// Whether the CRTC shows anything now (DRM_IOCTL_MODE_GETCRTC: a valid mode). False with *err when
// the call fails.
bool crtcLit(int fd, const IoctlFn& io, uint32_t crtcId, bool* lit, std::string* err);

// The first CRTC that connector can be driven by and that `taken` does not hold, in its order; 0
// with *why when there is none.
uint32_t freeCrtc(const Card& card, const std::string& connector, const std::vector<uint32_t>& taken,
                  std::string* why);

// DRM_IOCTL_MODE_SETCRTC: crtcId shows framebuffer fbId on connectorId at `mode`, synchronously.
bool setCrtc(int fd, const IoctlFn& io, uint32_t crtcId, uint32_t connectorId, uint32_t fbId, const Mode& mode,
             std::string* err);
// The CRTC turned off (SETCRTC with no framebuffer, no connector and no mode).
bool crtcOff(int fd, const IoctlFn& io, uint32_t crtcId, std::string* err);

// DRM_IOCTL_MODE_PAGE_FLIP of crtcId to fbId at the next vertical blank, without an event (flags 0):
// the caller reads none, so it never takes a reader's events from the descriptor (Nano's home
// drains its own flips' events on the same one). 0 when queued; else the errno: EBUSY while the
// last flip has not landed, so a queued flip also says the one before it is on the screen.
int pageFlip(int fd, const IoctlFn& io, uint32_t crtcId, uint32_t fbId);

// DRM_IOCTL_MODE_RMFB.
bool removeFb(int fd, const IoctlFn& io, uint32_t fbId, std::string* err);

// DRM_IOCTL_SET_MASTER and DROP_MASTER on fd. False with *err when refused (another file is master,
// or the caller may not be).
bool setMaster(int fd, const IoctlFn& io, std::string* err);
bool dropMaster(int fd, const IoctlFn& io, std::string* err);

// Every plane whose `rotation` a program left at anything but upright is taken off its CRTC and put
// upright, one commit each. The kernel keeps a plane's rotation when its program closes the card, is
// killed or loses its lease, and a plain mode set by whoever comes next (Nano, another game) names no
// rotation: its picture would be shown turned, or refused where the turned size does not fit
// (docs/linux/DECISIONS.md CU-TURN-11). Where the driver keeps a lit CRTC's primary plane, that CRTC is
// turned off first; the next program's mode set lights it. The caller is the card's master and nothing of
// the program's draws any more. *planes: the ids put right. A card whose driver has no atomic calls has
// no rotation to set: true with none. False with *err when a plane stays turned.
bool uprightPlanes(int fd, const IoctlFn& io, std::vector<uint32_t>* planes, std::string* err);

// Every overlay plane that still shows something is turned off. A framebuffer that was given up
// (DRM_IOCTL_MODE_CLOSEFB) stays on its plane when its program ends, and would lie over the next one's
// picture (CU-ARCD-19); a primary's goes at the next mode set. The caller is the card's master and nothing
// draws. *planes: the ids turned off. False with *err when one stays on.
bool overlayPlanesOff(int fd, const IoctlFn& io, std::vector<uint32_t>* planes, std::string* err);

// DRM_IOCTL_MODE_CREATE_LEASE: a new descriptor (close-on-exec, read-write) holding objects, and the
// lessee's id in *lessee. -1 with *err when refused (not master, an object already leased, a set
// the kernel will not take), and the errno in *error (0 when made).
int createLease(int fd, const IoctlFn& io, const std::vector<uint32_t>& objects, uint32_t* lessee,
                std::string* err, int* error = nullptr);
// DRM_IOCTL_MODE_REVOKE_LEASE.
bool revokeLease(int fd, const IoctlFn& io, uint32_t lessee, std::string* err);

}  // namespace kms
}  // namespace thimsy
