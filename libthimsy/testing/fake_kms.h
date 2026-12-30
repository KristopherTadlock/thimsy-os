// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A fake DRM card for thimsy/kms.h's IoctlFn: the listing ioctls (with the kernel's two-call counts),
// the plane "type" property, master, and leases. Header-only, for libthimsy's kms test and
// thimsy-session's DualScreen test. It follows the kernel's documented behaviour (drm_mode_config.c,
// drm_connector.c, drm_plane.c, drm_lease.c) as far as kms.h uses it:
//   - without DRM_CLIENT_CAP_UNIVERSAL_PLANES only overlay planes are listed;
//   - GETCONNECTOR with count_modes 0 probes the connector (counted in `probes`), which replaces its
//     list with what `probeFinds` holds for it (nothing there: the list stays);
//   - SET_MASTER is refused while another holder has it (`masterHeldElsewhere`), the ioctls that
//     need master (CREATE_LEASE, REVOKE_LEASE) are refused without it;
//   - a lease needs a connector, a CRTC and, with universal planes, a plane, takes no object another
//     lease holds, and gives a real descriptor (/dev/null here) that the caller closes;
//   - a connector lists its `modes` (none unless a test gives some); SETCRTC lights or turns off a
//     CRTC (GETCRTC says which), PAGE_FLIP queues one flip per CRTC without an event and refuses the
//     next with EBUSY until vblank() lands it, RMFB removes a framebuffer that `fbs` holds,
//     and GETRESOURCES lists `fbs` as the calling file's own;
//   - a plane listed in `rotation` has that property, which SETCRTC leaves alone. An atomic commit needs
//     the client cap and master; `keepsPrimary` is a driver that refuses to take a lit CRTC's primary off;
//   - GETPLANE says which CRTC a plane in `planeCrtc` is on, SETPLANE without a framebuffer takes it off.
#pragma once

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "thimsy/kms.h"

namespace thimsy {
namespace testing {

class FakeKms {
 public:
    struct Conn {
        uint32_t id;
        uint32_t type;     // DRM_MODE_CONNECTOR_*
        uint32_t typeId;
        bool connected;
        std::vector<uint32_t> encoders;
        std::vector<struct drm_mode_modeinfo> modes;
    };
    struct Enc {
        uint32_t id;
        uint32_t possibleCrtcs;   // bit i: crtcs[i]
    };
    struct Pl {
        uint32_t id;
        uint64_t type;            // 0 overlay, 1 primary, 2 cursor
        uint32_t possibleCrtcs;
    };

    std::vector<uint32_t> crtcs;
    std::vector<Conn> conns;
    std::vector<Enc> encs;
    std::vector<Pl> planes;

    bool masterHeldElsewhere = false;   // another file (Nano) is master: SET_MASTER fails EBUSY
    bool refuseLeases = false;          // a kernel without leases: CREATE_LEASE fails EINVAL
    int leaseError = 0;                 // CREATE_LEASE fails with this errno, whatever is asked
    bool master = false;
    bool universal = false;
    int probes = 0;
    std::map<uint32_t, std::vector<struct drm_mode_modeinfo>> probeFinds;   // connector id -> its modes
    std::map<uint32_t, std::vector<uint32_t>> leases;   // lessee id -> its objects
    std::vector<std::string> calls;                      // "set_master", "lease 31,41,51", "revoke 1" ...
    // The lighting calls: what each CRTC shows (0: off) and the flip it has queued (0: none).
    struct CrtcState {
        uint32_t fb = 0;
        uint32_t connector = 0;
        uint16_t width = 0;
        uint16_t height = 0;
        uint32_t pendingFb = 0;
    };
    std::map<uint32_t, CrtcState> crtcState;
    std::vector<uint32_t> fbs;          // framebuffers that exist (a test adds them; RMFB removes)
    bool refuseAtomic = false;               // a driver without atomic calls: the client cap is refused
    bool keepsPrimary = false;
    bool atomic = false;
    std::map<uint32_t, uint64_t> rotation;   // plane id -> its `rotation` property's value
    std::map<uint32_t, uint32_t> planeCrtc;  // plane id -> the CRTC it is on (none: off)
    std::vector<std::string> kmsCalls;  // "setcrtc 85 fb 7 conn 172 1920x1080", "off 85", "flip 85 fb 8", "rmfb 7", "atomic 57 fb 0 crtc 0 rotation 1"

    // A mode for a connector's list.
    static struct drm_mode_modeinfo mode(uint16_t w, uint16_t h, uint32_t hz, bool preferred) {
        struct drm_mode_modeinfo m;
        memset(&m, 0, sizeof(m));
        m.hdisplay = w;
        m.vdisplay = h;
        m.vrefresh = hz;
        m.type = preferred ? DRM_MODE_TYPE_PREFERRED : 0;
        snprintf(m.name, sizeof(m.name), "%ux%u", w, h);
        return m;
    }

    // The vertical blank: every queued flip lands.
    void vblank() {
        for (auto& kv : crtcState) {
            if (kv.second.pendingFb != 0) {
                kv.second.fb = kv.second.pendingFb;
                kv.second.pendingFb = 0;
            }
        }
    }

    // An RK3566 handheld's card, as the VOP2 driver lists it on these boards: a DSI panel on video
    // port 1 and HDMI on port 0, each port a CRTC, a primary ("Esmart") and an overlay ("Cluster")
    // plane that can go on either port, and a cursor plane on port 0.
    static FakeKms handheld() {
        FakeKms k;
        k.crtcs = {68, 85};
        k.conns = {{170, DRM_MODE_CONNECTOR_DSI, 1, true, {169}, {}}, {172, DRM_MODE_CONNECTOR_HDMIA, 1, true, {171}, {}}};
        k.encs = {{169, 0x3}, {171, 0x3}};
        k.planes = {{50, 1, 0x1}, {57, 1, 0x2}, {64, 0, 0x3}, {80, 2, 0x1}};
        return k;
    }

    kms::IoctlFn fn() {
        return [this](int fd, unsigned long req, void* arg) { return ioctl(fd, req, arg); };
    }

    bool leased(uint32_t id) const {
        for (const auto& kv : leases) {
            if (std::find(kv.second.begin(), kv.second.end(), id) != kv.second.end()) return true;
        }
        return false;
    }

    int ioctl(int /*fd*/, unsigned long req, void* arg) {
        switch (req) {
            case DRM_IOCTL_SET_CLIENT_CAP: {
                auto* c = static_cast<struct drm_set_client_cap*>(arg);
                if (c->capability == DRM_CLIENT_CAP_UNIVERSAL_PLANES) universal = c->value != 0;
                if (c->capability == DRM_CLIENT_CAP_ATOMIC) {
                    if (refuseAtomic) return err(EOPNOTSUPP);
                    atomic = c->value != 0;
                }
                return 0;
            }
            case DRM_IOCTL_SET_MASTER:
                calls.push_back("set_master");
                if (masterHeldElsewhere) return err(EBUSY);
                master = true;
                return 0;
            case DRM_IOCTL_DROP_MASTER:
                calls.push_back("drop_master");
                if (!master) return err(EINVAL);
                master = false;
                return 0;
            case DRM_IOCTL_MODE_GETRESOURCES: {
                auto* r = static_cast<struct drm_mode_card_res*>(arg);
                std::vector<uint32_t> connIds, encIds;
                for (const Conn& c : conns) connIds.push_back(c.id);
                for (const Enc& e : encs) encIds.push_back(e.id);
                copyOut(r->crtc_id_ptr, &r->count_crtcs, crtcs);
                copyOut(r->connector_id_ptr, &r->count_connectors, connIds);
                copyOut(r->encoder_id_ptr, &r->count_encoders, encIds);
                copyOut(r->fb_id_ptr, &r->count_fbs, fbs);   // the calling file's own: here every one
                return 0;
            }
            case DRM_IOCTL_MODE_GETCONNECTOR: {
                auto* c = static_cast<struct drm_mode_get_connector*>(arg);
                const Conn* conn = findConn(c->connector_id);
                if (!conn) return err(ENOENT);
                if (c->count_modes == 0) {
                    probes++;
                    const auto found = probeFinds.find(c->connector_id);
                    for (Conn& x : conns) {
                        if (found != probeFinds.end() && x.id == found->first) x.modes = found->second;
                    }
                }
                c->connector_type = conn->type;
                c->connector_type_id = conn->typeId;
                c->connection = conn->connected ? 1 : 2;
                copyOut(c->encoders_ptr, &c->count_encoders, conn->encoders);
                copyOut(c->modes_ptr, &c->count_modes, conn->modes);
                c->count_props = 0;
                return 0;
            }
            case DRM_IOCTL_MODE_GETENCODER: {
                auto* e = static_cast<struct drm_mode_get_encoder*>(arg);
                for (const Enc& x : encs) {
                    if (x.id == e->encoder_id) {
                        e->possible_crtcs = x.possibleCrtcs;
                        return 0;
                    }
                }
                return err(ENOENT);
            }
            case DRM_IOCTL_MODE_GETPLANERESOURCES: {
                auto* r = static_cast<struct drm_mode_get_plane_res*>(arg);
                std::vector<uint32_t> ids;
                for (const Pl& p : planes) {
                    if (universal || p.type == 0) ids.push_back(p.id);
                }
                copyOut(r->plane_id_ptr, &r->count_planes, ids);
                return 0;
            }
            case DRM_IOCTL_MODE_GETPLANE: {
                auto* p = static_cast<struct drm_mode_get_plane*>(arg);
                const Pl* pl = findPlane(p->plane_id);
                if (!pl) return err(ENOENT);
                p->possible_crtcs = pl->possibleCrtcs;
                p->count_format_types = 0;
                const auto on = planeCrtc.find(pl->id);
                p->crtc_id = on == planeCrtc.end() ? 0 : on->second;
                p->fb_id = on == planeCrtc.end() ? 0 : 1;
                return 0;
            }
            case DRM_IOCTL_MODE_SETPLANE: {   // off is all kms.h sends
                auto* p = static_cast<struct drm_mode_set_plane*>(arg);
                if (!master) return err(EACCES);
                if (!findPlane(p->plane_id)) return err(ENOENT);
                if (p->fb_id != 0) return err(EINVAL);
                planeCrtc.erase(p->plane_id);
                kmsCalls.push_back("plane " + std::to_string(p->plane_id) + " off");
                return 0;
            }
            case DRM_IOCTL_MODE_OBJ_GETPROPERTIES: {
                auto* p = static_cast<struct drm_mode_obj_get_properties*>(arg);
                if (p->obj_type != DRM_MODE_OBJECT_PLANE) return err(EINVAL);
                const Pl* pl = findPlane(p->obj_id);
                if (!pl) return err(ENOENT);
                // Not "type" alone, so the lookup has to find it by name: a dummy, then "type".
                std::vector<uint32_t> ids = {kDummyProp, kTypeProp};
                std::vector<uint64_t> values = {7, pl->type};
                if (atomic) {   // atomic clients alone are shown these two
                    const auto on = planeCrtc.find(pl->id);
                    ids.insert(ids.end(), {kFbProp, kCrtcProp});
                    values.insert(values.end(), {on == planeCrtc.end() ? 0u : 1u, on == planeCrtc.end() ? 0u : on->second});
                }
                if (rotation.count(pl->id)) {
                    ids.push_back(kRotationProp);
                    values.push_back(rotation[pl->id]);
                }
                const uint32_t asked = p->count_props;
                if (asked >= ids.size()) {
                    memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(p->props_ptr)), ids.data(), ids.size() * 4);
                    memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(p->prop_values_ptr)), values.data(),
                           values.size() * 8);
                }
                p->count_props = static_cast<uint32_t>(ids.size());
                return 0;
            }
            case DRM_IOCTL_MODE_GETPROPERTY: {
                auto* p = static_cast<struct drm_mode_get_property*>(arg);
                memset(p->name, 0, sizeof(p->name));
                if (p->prop_id == kTypeProp) {
                    strcpy(p->name, "type");
                } else if (p->prop_id == kDummyProp) {
                    strcpy(p->name, "zpos");
                } else if (p->prop_id == kFbProp) {
                    strcpy(p->name, "FB_ID");
                } else if (p->prop_id == kCrtcProp) {
                    strcpy(p->name, "CRTC_ID");
                } else if (p->prop_id == kRotationProp) {
                    strcpy(p->name, "rotation");
                } else {
                    return err(ENOENT);
                }
                return 0;
            }
            case DRM_IOCTL_MODE_ATOMIC: {
                auto* a = static_cast<struct drm_mode_atomic*>(arg);
                if (!atomic) return err(EINVAL);
                if (!master) return err(EACCES);
                if (a->count_objs != 1) return err(EINVAL);   // one plane at a time is all kms.h sends
                const uint32_t id = *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(a->objs_ptr));
                const uint32_t n = *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(a->count_props_ptr));
                const uint32_t* props = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(a->props_ptr));
                const uint64_t* values = reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(a->prop_values_ptr));
                const Pl* pl = findPlane(id);
                if (!pl) return err(ENOENT);
                std::string text = "atomic " + std::to_string(id);
                bool off = false;
                uint64_t turn = rotation.count(id) ? rotation[id] : 0;
                for (uint32_t i = 0; i < n; ++i) {
                    if (props[i] == kFbProp) {
                        off = values[i] == 0;
                        text += " fb " + std::to_string(values[i]);
                    } else if (props[i] == kCrtcProp) {
                        text += " crtc " + std::to_string(values[i]);
                    } else if (props[i] == kRotationProp && rotation.count(id)) {
                        turn = values[i];
                        text += " rotation " + std::to_string(values[i]);
                    } else {
                        return err(ENOENT);
                    }
                }
                if (off && keepsPrimary && pl->type == 1 && planeCrtc.count(id)) {
                    kmsCalls.push_back("refused " + text);
                    return err(EINVAL);
                }
                if (off) planeCrtc.erase(id);
                if (rotation.count(id)) rotation[id] = turn;
                kmsCalls.push_back(text);
                return 0;
            }
            case DRM_IOCTL_MODE_CREATE_LEASE: {
                auto* cl = static_cast<struct drm_mode_create_lease*>(arg);
                if (refuseLeases) return err(EINVAL);
                if (leaseError != 0) return err(leaseError);
                if (!master) return err(EACCES);
                if (cl->flags & ~static_cast<uint32_t>(O_CLOEXEC | O_NONBLOCK)) return err(EINVAL);
                const uint32_t* ids = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(cl->object_ids));
                std::vector<uint32_t> objs(ids, ids + cl->object_count);
                bool conn = false, crtc = false, plane = false;
                std::string text;
                for (uint32_t id : objs) {
                    if (leased(id)) return err(EBUSY);
                    if (findConn(id)) conn = true;
                    if (std::find(crtcs.begin(), crtcs.end(), id) != crtcs.end()) crtc = true;
                    if (findPlane(id)) plane = true;
                    if (!findConn(id) && !findPlane(id) && std::find(crtcs.begin(), crtcs.end(), id) == crtcs.end()) {
                        return err(ENOENT);
                    }
                    text += (text.empty() ? "" : ",") + std::to_string(id);
                }
                if (!conn || !crtc || (universal && !plane)) return err(EINVAL);
                const int fd = ::open("/dev/null", O_RDWR | O_CLOEXEC);
                if (fd < 0) return -1;
                const uint32_t lessee = nextLessee_++;
                leases[lessee] = objs;
                cl->lessee_id = lessee;
                cl->fd = static_cast<uint32_t>(fd);
                calls.push_back("lease " + text);
                return 0;
            }
            case DRM_IOCTL_MODE_REVOKE_LEASE: {
                auto* rl = static_cast<struct drm_mode_revoke_lease*>(arg);
                if (!master) return err(EACCES);
                if (!leases.erase(rl->lessee_id)) return err(ENOENT);
                calls.push_back("revoke " + std::to_string(rl->lessee_id));
                return 0;
            }
            case DRM_IOCTL_MODE_GETCRTC: {
                auto* c = static_cast<struct drm_mode_crtc*>(arg);
                if (std::find(crtcs.begin(), crtcs.end(), c->crtc_id) == crtcs.end()) return err(ENOENT);
                const CrtcState& st = crtcState[c->crtc_id];
                c->fb_id = st.fb;
                c->mode_valid = st.fb != 0 ? 1 : 0;
                c->mode.hdisplay = st.width;
                c->mode.vdisplay = st.height;
                return 0;
            }
            case DRM_IOCTL_MODE_SETCRTC: {
                auto* c = static_cast<struct drm_mode_crtc*>(arg);
                if (std::find(crtcs.begin(), crtcs.end(), c->crtc_id) == crtcs.end()) return err(ENOENT);
                CrtcState& st = crtcState[c->crtc_id];
                if (c->fb_id == 0) {
                    st = CrtcState();
                    for (auto it = planeCrtc.begin(); it != planeCrtc.end();) {
                        it = it->second == c->crtc_id ? planeCrtc.erase(it) : std::next(it);
                    }
                    kmsCalls.push_back("off " + std::to_string(c->crtc_id));
                    return 0;
                }
                if (!hasFb(c->fb_id) || !c->mode_valid || c->count_connectors != 1) return err(EINVAL);
                const uint32_t conn = *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(c->set_connectors_ptr));
                if (!findConn(conn)) return err(ENOENT);
                st.fb = c->fb_id;
                st.connector = conn;
                st.width = c->mode.hdisplay;
                st.height = c->mode.vdisplay;
                st.pendingFb = 0;
                kmsCalls.push_back("setcrtc " + std::to_string(c->crtc_id) + " fb " + std::to_string(c->fb_id) +
                                   " conn " + std::to_string(conn) + " " + std::to_string(st.width) + "x" +
                                   std::to_string(st.height));
                return 0;
            }
            case DRM_IOCTL_MODE_PAGE_FLIP: {
                auto* f = static_cast<struct drm_mode_crtc_page_flip*>(arg);
                auto it = crtcState.find(f->crtc_id);
                if (it == crtcState.end() || it->second.fb == 0 || !hasFb(f->fb_id)) return err(EINVAL);
                if (it->second.pendingFb != 0) return err(EBUSY);
                it->second.pendingFb = f->fb_id;
                kmsCalls.push_back("flip " + std::to_string(f->crtc_id) + " fb " + std::to_string(f->fb_id) +
                                   (f->flags != 0 ? " event" : ""));
                return 0;
            }
            case DRM_IOCTL_MODE_RMFB: {
                const uint32_t id = *static_cast<uint32_t*>(arg);
                auto it = std::find(fbs.begin(), fbs.end(), id);
                if (it == fbs.end()) return err(ENOENT);
                fbs.erase(it);
                kmsCalls.push_back("rmfb " + std::to_string(id));
                return 0;
            }
            default:
                return err(ENOTTY);
        }
    }

 private:
    static constexpr uint32_t kTypeProp = 900;
    static constexpr uint32_t kDummyProp = 901;
    static constexpr uint32_t kFbProp = 902;
    static constexpr uint32_t kCrtcProp = 903;
    static constexpr uint32_t kRotationProp = 904;

    static int err(int e) {
        errno = e;
        return -1;
    }
    template <class T>
    static void copyOut(uint64_t to, uint32_t* count, const std::vector<T>& from) {
        if (*count >= from.size() && to != 0 && !from.empty()) {
            memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(to)), from.data(), from.size() * sizeof(T));
        }
        *count = static_cast<uint32_t>(from.size());
    }
    const Conn* findConn(uint32_t id) const {
        for (const Conn& c : conns) {
            if (c.id == id) return &c;
        }
        return nullptr;
    }
    bool hasFb(uint32_t id) const { return std::find(fbs.begin(), fbs.end(), id) != fbs.end(); }
    const Pl* findPlane(uint32_t id) const {
        for (const Pl& p : planes) {
            if (p.id == id) return &p;
        }
        return nullptr;
    }

    uint32_t nextLessee_ = 1;
};

}  // namespace testing
}  // namespace thimsy
