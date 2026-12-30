// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "thimsy/kms.h"

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>

#include <algorithm>
#include <functional>

namespace thimsy {
namespace kms {

namespace {

// The plane "type" property's values (the kernel's enum drm_plane_type, which uapi does not name).
constexpr uint64_t kTypeOverlay = 0;
constexpr uint64_t kTypePrimary = 1;
constexpr uint64_t kTypeCursor = 2;

template <class T>
uint64_t ptr(T* p) {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p));
}

bool fail(std::string* err, const std::string& what) {
    if (err) *err = what + ": " + strerror(errno);
    return false;
}

bool contains(const std::vector<uint32_t>& v, uint32_t x) { return std::find(v.begin(), v.end(), x) != v.end(); }

// A possible_crtcs mask (bit i: the i-th CRTC of the resources) as ids.
std::vector<uint32_t> crtcsOfMask(uint32_t mask, const std::vector<uint32_t>& crtcs) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < crtcs.size() && i < 32; ++i) {
        if (mask & (1u << i)) out.push_back(crtcs[i]);
    }
    return out;
}

// The two-call pattern every listing ioctl uses: the counts, then the lists at those counts. The
// counts can grow between the calls (a connector hot-added): asked again, a few times.
bool readResources(int fd, const IoctlFn& io, std::vector<uint32_t>* crtcs, std::vector<uint32_t>* connectors,
                   std::vector<uint32_t>* encoders, std::string* err) {
    for (int tries = 0; tries < 4; ++tries) {
        struct drm_mode_card_res res;
        memset(&res, 0, sizeof(res));
        if (io(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0) return fail(err, "GETRESOURCES");
        crtcs->assign(res.count_crtcs, 0);
        connectors->assign(res.count_connectors, 0);
        encoders->assign(res.count_encoders, 0);
        struct drm_mode_card_res got;
        memset(&got, 0, sizeof(got));
        got.count_crtcs = res.count_crtcs;
        got.count_connectors = res.count_connectors;
        got.count_encoders = res.count_encoders;
        got.crtc_id_ptr = ptr(crtcs->data());
        got.connector_id_ptr = ptr(connectors->data());
        got.encoder_id_ptr = ptr(encoders->data());
        if (io(fd, DRM_IOCTL_MODE_GETRESOURCES, &got) != 0) return fail(err, "GETRESOURCES");
        if (got.count_crtcs <= res.count_crtcs && got.count_connectors <= res.count_connectors &&
            got.count_encoders <= res.count_encoders) {
            crtcs->resize(got.count_crtcs);
            connectors->resize(got.count_connectors);
            encoders->resize(got.count_encoders);
            return true;
        }
    }
    errno = EAGAIN;
    return fail(err, "GETRESOURCES kept changing");
}

bool readConnector(int fd, const IoctlFn& io, uint32_t id, const std::vector<uint32_t>& crtcs, Connector* out,
                   std::string* err) {
    for (int tries = 0; tries < 4; ++tries) {
        // One mode asked for in both calls: the kernel probes a connector only when count_modes is 0.
        struct drm_mode_modeinfo mode;
        struct drm_mode_get_connector c;
        memset(&c, 0, sizeof(c));
        c.connector_id = id;
        c.count_modes = 1;
        c.modes_ptr = ptr(&mode);
        if (io(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) != 0) return fail(err, "GETCONNECTOR " + std::to_string(id));
        std::vector<uint32_t> encoders(c.count_encoders, 0);
        const uint32_t asked = c.count_encoders;
        struct drm_mode_get_connector g;
        memset(&g, 0, sizeof(g));
        g.connector_id = id;
        g.count_modes = 1;
        g.modes_ptr = ptr(&mode);
        g.count_encoders = asked;
        g.encoders_ptr = ptr(encoders.data());
        if (io(fd, DRM_IOCTL_MODE_GETCONNECTOR, &g) != 0) return fail(err, "GETCONNECTOR " + std::to_string(id));
        if (g.count_encoders > asked) continue;
        encoders.resize(g.count_encoders);
        out->id = id;
        out->name = connectorName(g.connector_type, g.connector_type_id);
        out->connected = g.connection == 1;   // DRM_MODE_CONNECTED
        out->crtcs.clear();
        uint32_t mask = 0;
        for (uint32_t e : encoders) {
            struct drm_mode_get_encoder enc;
            memset(&enc, 0, sizeof(enc));
            enc.encoder_id = e;
            if (io(fd, DRM_IOCTL_MODE_GETENCODER, &enc) != 0) return fail(err, "GETENCODER " + std::to_string(e));
            mask |= enc.possible_crtcs;
        }
        out->crtcs = crtcsOfMask(mask, crtcs);
        return true;
    }
    errno = EAGAIN;
    return fail(err, "GETCONNECTOR " + std::to_string(id) + " kept changing");
}

// The plane's properties, in the kernel's order, until see (name, id, value) returns false.
bool eachPlaneProp(int fd, const IoctlFn& io, uint32_t plane,
                   const std::function<bool(const std::string&, uint32_t, uint64_t)>& see, std::string* err) {
    for (int tries = 0; tries < 4; ++tries) {
        struct drm_mode_obj_get_properties p;
        memset(&p, 0, sizeof(p));
        p.obj_id = plane;
        p.obj_type = DRM_MODE_OBJECT_PLANE;
        if (io(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &p) != 0) {
            return fail(err, "OBJ_GETPROPERTIES " + std::to_string(plane));
        }
        const uint32_t asked = p.count_props;
        std::vector<uint32_t> ids(asked, 0);
        std::vector<uint64_t> values(asked, 0);
        struct drm_mode_obj_get_properties g;
        memset(&g, 0, sizeof(g));
        g.obj_id = plane;
        g.obj_type = DRM_MODE_OBJECT_PLANE;
        g.count_props = asked;
        g.props_ptr = ptr(ids.data());
        g.prop_values_ptr = ptr(values.data());
        if (io(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &g) != 0) {
            return fail(err, "OBJ_GETPROPERTIES " + std::to_string(plane));
        }
        if (g.count_props > asked) continue;
        for (uint32_t i = 0; i < g.count_props; ++i) {
            struct drm_mode_get_property prop;
            memset(&prop, 0, sizeof(prop));
            prop.prop_id = ids[i];
            if (io(fd, DRM_IOCTL_MODE_GETPROPERTY, &prop) != 0) {
                return fail(err, "GETPROPERTY " + std::to_string(ids[i]));
            }
            if (!see(std::string(prop.name, strnlen(prop.name, sizeof(prop.name))), ids[i], values[i])) return true;
        }
        return true;
    }
    errno = EAGAIN;
    return fail(err, "OBJ_GETPROPERTIES " + std::to_string(plane) + " kept changing");
}

// The plane's "type" property, by name.
bool readPlaneType(int fd, const IoctlFn& io, uint32_t plane, PlaneType* out, std::string* err) {
    *out = PlaneType::Overlay;   // a driver without the property: an overlay, as the kernel's default
    return eachPlaneProp(fd, io, plane, [out](const std::string& name, uint32_t, uint64_t value) {
        if (name != "type") return true;
        *out = value == kTypePrimary ? PlaneType::Primary : value == kTypeCursor ? PlaneType::Cursor : PlaneType::Overlay;
        return false;
    }, err);
}

bool planeIds(int fd, const IoctlFn& io, std::vector<uint32_t>* out, std::string* err) {
    std::vector<uint32_t> ids;
    bool listed = false;
    for (int tries = 0; tries < 4 && !listed; ++tries) {
        struct drm_mode_get_plane_res r;
        memset(&r, 0, sizeof(r));
        if (io(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &r) != 0) return fail(err, "GETPLANERESOURCES");
        ids.assign(r.count_planes, 0);
        struct drm_mode_get_plane_res g;
        memset(&g, 0, sizeof(g));
        g.count_planes = r.count_planes;
        g.plane_id_ptr = ptr(ids.data());
        if (io(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &g) != 0) return fail(err, "GETPLANERESOURCES");
        if (g.count_planes <= r.count_planes) {
            ids.resize(g.count_planes);
            listed = true;
        }
    }
    if (!listed) {
        errno = EAGAIN;
        return fail(err, "GETPLANERESOURCES kept changing");
    }
    *out = ids;
    return true;
}

bool readPlanes(int fd, const IoctlFn& io, const std::vector<uint32_t>& crtcs, std::vector<Plane>* out,
                std::string* err) {
    std::vector<uint32_t> ids;
    if (!planeIds(fd, io, &ids, err)) return false;
    out->clear();
    for (uint32_t id : ids) {
        struct drm_mode_get_plane p;
        memset(&p, 0, sizeof(p));
        p.plane_id = id;   // count_format_types 0: the formats are not asked for
        if (io(fd, DRM_IOCTL_MODE_GETPLANE, &p) != 0) return fail(err, "GETPLANE " + std::to_string(id));
        Plane plane;
        plane.id = id;
        plane.crtcs = crtcsOfMask(p.possible_crtcs, crtcs);
        if (!readPlaneType(fd, io, id, &plane.type, err)) return false;
        out->push_back(plane);
    }
    return true;
}

}  // namespace

int sysIoctl(int fd, unsigned long request, void* arg) {
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}

const char* connectorTypeName(uint32_t type) {
    // drm_connector.c's drm_connector_enum_list, by DRM_MODE_CONNECTOR_* value.
    static const char* const kNames[] = {
        "Unknown",    // 0
        "VGA",        // DRM_MODE_CONNECTOR_VGA
        "DVI-I",      // DVII
        "DVI-D",      // DVID
        "DVI-A",      // DVIA
        "Composite",  // Composite
        "SVIDEO",     // SVIDEO
        "LVDS",       // LVDS
        "Component",  // Component
        "DIN",        // 9PinDIN
        "DP",         // DisplayPort
        "HDMI-A",     // HDMIA
        "HDMI-B",     // HDMIB
        "TV",         // TV
        "eDP",        // eDP
        "Virtual",    // VIRTUAL
        "DSI",        // DSI
        "DPI",        // DPI
        "Writeback",  // WRITEBACK
        "SPI",        // SPI
        "USB",        // USB
    };
    return type < sizeof(kNames) / sizeof(kNames[0]) ? kNames[type] : "Unknown";
}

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
    struct drm_set_client_cap cap;
    memset(&cap, 0, sizeof(cap));
    cap.capability = DRM_CLIENT_CAP_UNIVERSAL_PLANES;
    cap.value = 1;
    if (io(fd, DRM_IOCTL_SET_CLIENT_CAP, &cap) != 0) return fail(err, "SET_CLIENT_CAP universal planes");
    Card card;
    std::vector<uint32_t> connectors, encoders;
    if (!readResources(fd, io, &card.crtcs, &connectors, &encoders, err)) return false;
    for (uint32_t id : connectors) {
        Connector c;
        if (!readConnector(fd, io, id, card.crtcs, &c, err)) return false;
        card.connectors.push_back(c);
    }
    if (!readPlanes(fd, io, card.crtcs, &card.planes, err)) return false;
    *out = card;
    return true;
}

std::vector<uint32_t> LeaseSet::objects() const {
    std::vector<uint32_t> v = {connectorId, crtcId};
    v.insert(v.end(), planes.begin(), planes.end());
    return v;
}

namespace {

// The first primary plane that can be on crtc and is not taken: one that can be on that CRTC alone
// first, so a primary another CRTC could also use is left for it.
const Plane* primaryFor(const Card& card, uint32_t crtc, const std::vector<uint32_t>& taken) {
    const Plane* any = nullptr;
    for (const Plane& p : card.planes) {
        if (p.type != PlaneType::Primary || !contains(p.crtcs, crtc) || contains(taken, p.id)) continue;
        if (p.crtcs.size() == 1) return &p;
        if (!any) any = &p;
    }
    return any;
}

// Gives connector i a CRTC and a primary plane, then the next ones: depth first, in the card's
// order, so the first connector keeps its first choice when the rest can still be served.
bool assign(const Card& card, const std::vector<const Connector*>& conns, size_t i, std::vector<uint32_t>* crtcs,
            std::vector<uint32_t>* primaries) {
    if (i == conns.size()) return true;
    for (uint32_t crtc : conns[i]->crtcs) {
        if (contains(*crtcs, crtc) || !contains(card.crtcs, crtc)) continue;
        const Plane* primary = primaryFor(card, crtc, *primaries);
        if (!primary) continue;
        crtcs->push_back(crtc);
        primaries->push_back(primary->id);
        if (assign(card, conns, i + 1, crtcs, primaries)) return true;
        crtcs->pop_back();
        primaries->pop_back();
    }
    return false;
}

}  // namespace

bool planLeases(const Card& card, const std::vector<std::string>& connectors, std::vector<LeaseSet>* out,
                std::string* why) {
    std::vector<const Connector*> conns;
    for (const std::string& name : connectors) {
        const Connector* c = card.connector(name);
        if (!c) {
            if (why) *why = name + " is not on the card";
            return false;
        }
        for (const Connector* other : conns) {
            if (other == c) {
                if (why) *why = name + " is named twice";
                return false;
            }
        }
        conns.push_back(c);
    }
    if (conns.empty()) {
        if (why) *why = "no connector named";
        return false;
    }
    std::vector<uint32_t> crtcs, primaries;
    if (!assign(card, conns, 0, &crtcs, &primaries)) {
        if (why) *why = "the card has no CRTC and primary plane of its own for each of the outputs";
        return false;
    }
    std::vector<LeaseSet> sets(conns.size());
    for (size_t i = 0; i < conns.size(); ++i) {
        sets[i].connector = conns[i]->name;
        sets[i].connectorId = conns[i]->id;
        sets[i].crtcId = crtcs[i];
        sets[i].planes.push_back(primaries[i]);
    }
    for (const Plane& p : card.planes) {
        if (contains(primaries, p.id)) continue;
        for (LeaseSet& s : sets) {
            if (contains(p.crtcs, s.crtcId)) {
                s.planes.push_back(p.id);
                break;
            }
        }
    }
    *out = sets;
    return true;
}

bool readModes(int fd, const IoctlFn& io, uint32_t connectorId, bool probe, std::vector<Mode>* out,
               std::string* err) {
    // One mode asked for in the first call, so the kernel does not probe (as readConnector), then the
    // list at its count; asked again if it grew between the calls.
    std::vector<struct drm_mode_modeinfo> modes(1);
    if (probe) {
        struct drm_mode_get_connector c;
        memset(&c, 0, sizeof(c));
        c.connector_id = connectorId;   // count_modes 0: the kernel reads the connector anew
        if (io(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) != 0) {
            return fail(err, "GETCONNECTOR " + std::to_string(connectorId));
        }
        if (c.count_modes > 1) modes.assign(c.count_modes, drm_mode_modeinfo());
    }
    for (int tries = 0; tries < 4; ++tries) {
        const uint32_t asked = static_cast<uint32_t>(modes.size());
        struct drm_mode_get_connector c;
        memset(&c, 0, sizeof(c));
        c.connector_id = connectorId;
        c.count_modes = asked;
        c.modes_ptr = ptr(modes.data());
        if (io(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) != 0) {
            return fail(err, "GETCONNECTOR " + std::to_string(connectorId));
        }
        if (c.count_modes > asked) {
            modes.assign(c.count_modes, drm_mode_modeinfo());
            continue;
        }
        out->clear();
        for (uint32_t i = 0; i < c.count_modes; ++i) {
            const struct drm_mode_modeinfo& m = modes[i];
            Mode mode;
            mode.width = m.hdisplay;
            mode.height = m.vdisplay;
            mode.refreshHz = m.vrefresh;
            mode.preferred = (m.type & DRM_MODE_TYPE_PREFERRED) != 0;
            mode.interlaced = (m.flags & (DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_DBLSCAN)) != 0;
            const uint8_t* raw = reinterpret_cast<const uint8_t*>(&m);
            mode.info.assign(raw, raw + sizeof(m));
            out->push_back(mode);
        }
        return true;
    }
    errno = EAGAIN;
    return fail(err, "GETCONNECTOR " + std::to_string(connectorId) + " kept changing");
}

bool crtcLit(int fd, const IoctlFn& io, uint32_t crtcId, bool* lit, std::string* err) {
    struct drm_mode_crtc c;
    memset(&c, 0, sizeof(c));
    c.crtc_id = crtcId;
    if (io(fd, DRM_IOCTL_MODE_GETCRTC, &c) != 0) return fail(err, "GETCRTC " + std::to_string(crtcId));
    *lit = c.mode_valid != 0;
    return true;
}

uint32_t freeCrtc(const Card& card, const std::string& connector, const std::vector<uint32_t>& taken,
                  std::string* why) {
    const Connector* c = card.connector(connector);
    if (!c) {
        if (why) *why = connector + " is not on the card";
        return 0;
    }
    for (uint32_t crtc : c->crtcs) {
        if (!contains(taken, crtc) && contains(card.crtcs, crtc)) return crtc;
    }
    if (why) *why = "every CRTC " + connector + " can use is lit";
    return 0;
}

bool setCrtc(int fd, const IoctlFn& io, uint32_t crtcId, uint32_t connectorId, uint32_t fbId, const Mode& mode,
             std::string* err) {
    struct drm_mode_crtc c;
    memset(&c, 0, sizeof(c));
    if (mode.info.size() != sizeof(c.mode)) {
        errno = EINVAL;
        return fail(err, "SETCRTC " + std::to_string(crtcId) + " with no mode");
    }
    uint32_t conn = connectorId;
    c.crtc_id = crtcId;
    c.fb_id = fbId;
    c.set_connectors_ptr = ptr(&conn);
    c.count_connectors = 1;
    memcpy(&c.mode, mode.info.data(), sizeof(c.mode));
    c.mode_valid = 1;
    if (io(fd, DRM_IOCTL_MODE_SETCRTC, &c) != 0) return fail(err, "SETCRTC " + std::to_string(crtcId));
    return true;
}

bool crtcOff(int fd, const IoctlFn& io, uint32_t crtcId, std::string* err) {
    struct drm_mode_crtc c;
    memset(&c, 0, sizeof(c));
    c.crtc_id = crtcId;
    if (io(fd, DRM_IOCTL_MODE_SETCRTC, &c) != 0) return fail(err, "SETCRTC " + std::to_string(crtcId) + " off");
    return true;
}

int pageFlip(int fd, const IoctlFn& io, uint32_t crtcId, uint32_t fbId) {
    struct drm_mode_crtc_page_flip f;
    memset(&f, 0, sizeof(f));
    f.crtc_id = crtcId;
    f.fb_id = fbId;
    if (io(fd, DRM_IOCTL_MODE_PAGE_FLIP, &f) != 0) return errno != 0 ? errno : EIO;
    return 0;
}

bool removeFb(int fd, const IoctlFn& io, uint32_t fbId, std::string* err) {
    uint32_t id = fbId;
    if (io(fd, DRM_IOCTL_MODE_RMFB, &id) != 0) return fail(err, "RMFB " + std::to_string(fbId));
    return true;
}

bool uprightPlanes(int fd, const IoctlFn& io, std::vector<uint32_t>* planes, std::string* err) {
    if (planes) planes->clear();
    for (const uint64_t capability : {DRM_CLIENT_CAP_UNIVERSAL_PLANES, DRM_CLIENT_CAP_ATOMIC}) {
        struct drm_set_client_cap cap;
        memset(&cap, 0, sizeof(cap));
        cap.capability = capability;
        cap.value = 1;
        if (io(fd, DRM_IOCTL_SET_CLIENT_CAP, &cap) != 0) return true;   // no atomic driver: nothing was turned
    }
    std::vector<uint32_t> ids;
    if (!planeIds(fd, io, &ids, err)) return false;
    bool ok = true;
    for (uint32_t id : ids) {
        uint32_t fbProp = 0, crtcProp = 0, rotationProp = 0;
        uint64_t rotation = DRM_MODE_ROTATE_0, crtc = 0;
        if (!eachPlaneProp(fd, io, id, [&](const std::string& name, uint32_t prop, uint64_t value) {
                if (name == "FB_ID") fbProp = prop;
                if (name == "CRTC_ID") {
                    crtcProp = prop;
                    crtc = value;
                }
                if (name == "rotation") {
                    rotationProp = prop;
                    rotation = value;
                }
                return true;
            }, err)) {
            ok = false;
            continue;
        }
        if (rotationProp == 0 || rotation == DRM_MODE_ROTATE_0) continue;
        uint32_t object = id, count = 3;
        uint32_t props[3] = {fbProp, crtcProp, rotationProp};
        uint64_t values[3] = {0, 0, DRM_MODE_ROTATE_0};
        struct drm_mode_atomic a;
        memset(&a, 0, sizeof(a));
        a.count_objs = 1;
        a.objs_ptr = ptr(&object);
        a.count_props_ptr = ptr(&count);
        a.props_ptr = ptr(props);
        a.prop_values_ptr = ptr(values);
        if (io(fd, DRM_IOCTL_MODE_ATOMIC, &a) != 0 &&
            (errno != EINVAL || crtc == 0 || !crtcOff(fd, io, static_cast<uint32_t>(crtc), nullptr) || io(fd, DRM_IOCTL_MODE_ATOMIC, &a) != 0)) {
            ok = fail(err, "ATOMIC: plane " + std::to_string(id) + " stays turned");
            continue;
        }
        if (planes) planes->push_back(id);
    }
    return ok;
}

bool overlayPlanesOff(int fd, const IoctlFn& io, std::vector<uint32_t>* planes, std::string* err) {
    if (planes) planes->clear();
    std::vector<uint32_t> ids;
    if (!planeIds(fd, io, &ids, err)) return false;
    bool ok = true;
    for (uint32_t id : ids) {
        struct drm_mode_get_plane p;
        memset(&p, 0, sizeof(p));
        p.plane_id = id;
        PlaneType type = PlaneType::Overlay;
        if (io(fd, DRM_IOCTL_MODE_GETPLANE, &p) != 0) {
            ok = fail(err, "GETPLANE " + std::to_string(id));
            continue;
        }
        if (p.crtc_id == 0 || p.fb_id == 0) continue;
        if (!readPlaneType(fd, io, id, &type, err)) {
            ok = false;
            continue;
        }
        if (type != PlaneType::Overlay) continue;
        struct drm_mode_set_plane off;
        memset(&off, 0, sizeof(off));
        off.plane_id = id;
        if (io(fd, DRM_IOCTL_MODE_SETPLANE, &off) != 0) {
            ok = fail(err, "SETPLANE " + std::to_string(id) + " off");
            continue;
        }
        if (planes) planes->push_back(id);
    }
    return ok;
}

bool setMaster(int fd, const IoctlFn& io, std::string* err) {
    if (io(fd, DRM_IOCTL_SET_MASTER, nullptr) != 0) return fail(err, "SET_MASTER");
    return true;
}

bool dropMaster(int fd, const IoctlFn& io, std::string* err) {
    if (io(fd, DRM_IOCTL_DROP_MASTER, nullptr) != 0) return fail(err, "DROP_MASTER");
    return true;
}

int createLease(int fd, const IoctlFn& io, const std::vector<uint32_t>& objects, uint32_t* lessee, std::string* err,
                int* error) {
    if (error) *error = 0;
    std::vector<uint32_t> ids = objects;
    struct drm_mode_create_lease cl;
    memset(&cl, 0, sizeof(cl));
    cl.object_ids = ptr(ids.data());
    cl.object_count = static_cast<uint32_t>(ids.size());
    cl.flags = O_CLOEXEC;
    if (io(fd, DRM_IOCTL_MODE_CREATE_LEASE, &cl) != 0) {
        if (error) *error = errno;
        fail(err, "CREATE_LEASE");
        return -1;
    }
    if (lessee) *lessee = cl.lessee_id;
    return static_cast<int>(cl.fd);
}

bool revokeLease(int fd, const IoctlFn& io, uint32_t lessee, std::string* err) {
    struct drm_mode_revoke_lease rl;
    memset(&rl, 0, sizeof(rl));
    rl.lessee_id = lessee;
    if (io(fd, DRM_IOCTL_MODE_REVOKE_LEASE, &rl) != 0) return fail(err, "REVOKE_LEASE " + std::to_string(lessee));
    return true;
}

}  // namespace kms
}  // namespace thimsy
