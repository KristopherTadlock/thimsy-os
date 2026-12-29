// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The header's functions over rust/crates/thimsy-base/src/kms.rs.
#include "thimsy/kms.h"

#include <errno.h>

#include <utility>

#include "ffi.h"

namespace thimsy {
namespace kms {
namespace {

int callIoctl(void* context, int fd, unsigned long request, void* arg) {
    return (*static_cast<const IoctlFn*>(context))(fd, request, arg);
}

ThimsyKmsCalls calls(int fd, const IoctlFn& io, std::string* err) {
    return {fd, callIoctl, const_cast<IoctlFn*>(&io), ffi::assign, err};
}

// The callers read errno after a false.
bool done(int32_t e) {
    if (e != 0) errno = e;
    return e == 0;
}

ThimsyIds ids(const std::vector<uint32_t>& v) { return {v.data(), v.size()}; }
std::vector<uint32_t> list(ThimsyIds i) { return {i.data, i.data + i.count}; }

void takeIds(void* context, ThimsyIds i) {
    if (context) *static_cast<std::vector<uint32_t>*>(context) = list(i);
}

// A Card as Rust reads it. It borrows from the card.
struct CardView {
    explicit CardView(const Card& card) {
        for (const Connector& c : card.connectors) connectors.push_back({c.id, c.connected, ffi::text(c.name), ids(c.crtcs)});
        for (const Plane& p : card.planes) planes.push_back({p.id, static_cast<uint32_t>(p.type), ids(p.crtcs)});
        view = {ids(card.crtcs), connectors.data(), connectors.size(), planes.data(), planes.size()};
    }
    std::vector<ThimsyKmsConnector> connectors;
    std::vector<ThimsyKmsPlane> planes;
    ThimsyKmsCard view;
};

void takeCard(void* context, const ThimsyKmsCard* c) {
    Card card;
    card.crtcs = list(c->crtcs);
    for (size_t i = 0; i < c->connectorCount; ++i) {
        const ThimsyKmsConnector& from = c->connectors[i];
        card.connectors.push_back({from.id, std::string(ffi::view(from.name)), from.connected, list(from.crtcs)});
    }
    for (size_t i = 0; i < c->planeCount; ++i) {
        const ThimsyKmsPlane& from = c->planes[i];
        card.planes.push_back({from.id, static_cast<PlaneType>(from.type), list(from.crtcs)});
    }
    *static_cast<Card*>(context) = std::move(card);
}

}  // namespace

int sysIoctl(int fd, unsigned long request, void* arg) { return thimsy_kms_ioctl(fd, request, arg); }

const char* connectorTypeName(uint32_t type) { return thimsy_kms_connector_type_name(type); }

std::string connectorName(uint32_t type, uint32_t typeId) {
    return std::string(connectorTypeName(type)) + "-" + std::to_string(typeId);
}

const Connector* Card::connector(const std::string& name) const {
    for (const Connector& c : connectors) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

bool readCard(int fd, const IoctlFn& io, Card* out, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_read_card(&c, takeCard, out));
}

std::vector<uint32_t> LeaseSet::objects() const {
    std::vector<uint32_t> v = {connectorId, crtcId};
    v.insert(v.end(), planes.begin(), planes.end());
    return v;
}

bool planLeases(const Card& card, const std::vector<std::string>& connectors, std::vector<LeaseSet>* out,
                std::string* why) {
    const CardView view(card);
    std::vector<ThimsyText> names;
    for (const std::string& name : connectors) names.push_back(ffi::text(name));
    std::vector<LeaseSet> sets;
    if (!thimsy_kms_plan_leases(&view.view, names.data(), names.size(), [](void* context, const ThimsyKmsLease* l) {
            static_cast<std::vector<LeaseSet>*>(context)->push_back(
                {std::string(ffi::view(l->connector)), l->connectorId, l->crtcId, list(l->planes)});
        }, &sets, ffi::assign, why)) {
        return false;
    }
    *out = std::move(sets);
    return true;
}

bool readModes(int fd, const IoctlFn& io, uint32_t connectorId, bool probe, std::vector<Mode>* out, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    std::vector<Mode> modes;
    if (!done(thimsy_kms_read_modes(&c, connectorId, probe, [](void* context, const ThimsyKmsMode* m) {
            Mode mode;
            mode.width = m->width;
            mode.height = m->height;
            mode.refreshHz = m->refreshHz;
            mode.preferred = m->preferred;
            mode.interlaced = m->interlaced;
            mode.info.assign(m->info.data, m->info.data + m->info.size);
            static_cast<std::vector<Mode>*>(context)->push_back(std::move(mode));
        }, &modes))) {
        return false;
    }
    *out = std::move(modes);
    return true;
}

bool crtcLit(int fd, const IoctlFn& io, uint32_t crtcId, bool* lit, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_crtc_lit(&c, crtcId, lit));
}

uint32_t freeCrtc(const Card& card, const std::string& connector, const std::vector<uint32_t>& taken, std::string* why) {
    const CardView view(card);
    return thimsy_kms_free_crtc(&view.view, ffi::text(connector), ids(taken), ffi::assign, why);
}

bool setCrtc(int fd, const IoctlFn& io, uint32_t crtcId, uint32_t connectorId, uint32_t fbId, const Mode& mode,
             std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    const ThimsyText info = {reinterpret_cast<const char*>(mode.info.data()), mode.info.size()};
    return done(thimsy_kms_set_crtc(&c, crtcId, connectorId, fbId, info));
}

bool crtcOff(int fd, const IoctlFn& io, uint32_t crtcId, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_crtc_off(&c, crtcId));
}

int pageFlip(int fd, const IoctlFn& io, uint32_t crtcId, uint32_t fbId) {
    const ThimsyKmsCalls c = calls(fd, io, nullptr);
    return thimsy_kms_page_flip(&c, crtcId, fbId);
}

bool removeFb(int fd, const IoctlFn& io, uint32_t fbId, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_remove_fb(&c, fbId));
}

bool setMaster(int fd, const IoctlFn& io, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_set_master(&c));
}

bool dropMaster(int fd, const IoctlFn& io, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_drop_master(&c));
}

bool uprightPlanes(int fd, const IoctlFn& io, std::vector<uint32_t>* planes, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_upright_planes(&c, takeIds, planes));
}

bool overlayPlanesOff(int fd, const IoctlFn& io, std::vector<uint32_t>* planes, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_overlay_planes_off(&c, takeIds, planes));
}

int createLease(int fd, const IoctlFn& io, const std::vector<uint32_t>& objects, uint32_t* lessee, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    int lease = -1;
    uint32_t id = 0;
    if (!done(thimsy_kms_create_lease(&c, ids(objects), &lease, &id))) return -1;
    if (lessee) *lessee = id;
    return lease;
}

bool revokeLease(int fd, const IoctlFn& io, uint32_t lessee, std::string* err) {
    const ThimsyKmsCalls c = calls(fd, io, err);
    return done(thimsy_kms_revoke_lease(&c, lessee));
}

}  // namespace kms
}  // namespace thimsy
