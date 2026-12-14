// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A fake DRM card for thimsy/kms.h's IoctlFn: the listing ioctls (with the kernel's two-call counts),
// the plane "type" property, master, and leases. Header-only, for libthimsy's kms test and
// thimsy-session's DualScreen test. It follows the kernel's documented behaviour (drm_mode_config.c,
// drm_connector.c, drm_plane.c, drm_lease.c) as far as kms.h uses it:
//   - without DRM_CLIENT_CAP_UNIVERSAL_PLANES only overlay planes are listed;
//   - GETCONNECTOR with count_modes 0 probes the connector (counted in `probes`);
//   - SET_MASTER is refused while another holder has it (`masterHeldElsewhere`), the ioctls that
//     need master (CREATE_LEASE, REVOKE_LEASE) are refused without it;
//   - a lease needs a connector, a CRTC and, with universal planes, a plane, takes no object another
//     lease holds, and gives a real descriptor (/dev/null here) that the caller closes.
#pragma once

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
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
    bool master = false;
    bool universal = false;
    int probes = 0;
    std::map<uint32_t, std::vector<uint32_t>> leases;   // lessee id -> its objects
    std::vector<std::string> calls;                      // "set_master", "lease 31,41,51", "revoke 1" ...

    // An RK3566 handheld's card, as the VOP2 driver lists it on these boards: a DSI panel on video
    // port 1 and HDMI on port 0, each port a CRTC, a primary ("Esmart") and an overlay ("Cluster")
    // plane that can go on either port, and a cursor plane on port 0.
    static FakeKms handheld() {
        FakeKms k;
        k.crtcs = {68, 85};
        k.conns = {{170, DRM_MODE_CONNECTOR_DSI, 1, true, {169}}, {172, DRM_MODE_CONNECTOR_HDMIA, 1, true, {171}}};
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
                r->count_fbs = 0;
                return 0;
            }
            case DRM_IOCTL_MODE_GETCONNECTOR: {
                auto* c = static_cast<struct drm_mode_get_connector*>(arg);
                const Conn* conn = findConn(c->connector_id);
                if (!conn) return err(ENOENT);
                if (c->count_modes == 0) probes++;
                c->connector_type = conn->type;
                c->connector_type_id = conn->typeId;
                c->connection = conn->connected ? 1 : 2;
                copyOut(c->encoders_ptr, &c->count_encoders, conn->encoders);
                c->count_modes = 0;   // the fake has no modes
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
                return 0;
            }
            case DRM_IOCTL_MODE_OBJ_GETPROPERTIES: {
                auto* p = static_cast<struct drm_mode_obj_get_properties*>(arg);
                if (p->obj_type != DRM_MODE_OBJECT_PLANE) return err(EINVAL);
                const Pl* pl = findPlane(p->obj_id);
                if (!pl) return err(ENOENT);
                // Two properties, so the lookup has to find "type" by name: a dummy, then "type".
                const std::vector<uint32_t> ids = {kDummyProp, kTypeProp};
                const std::vector<uint64_t> values = {7, pl->type};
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
                } else {
                    return err(ENOENT);
                }
                return 0;
            }
            case DRM_IOCTL_MODE_CREATE_LEASE: {
                auto* cl = static_cast<struct drm_mode_create_lease*>(arg);
                if (refuseLeases) return err(EINVAL);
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
            default:
                return err(ENOTTY);
        }
    }

 private:
    static constexpr uint32_t kTypeProp = 900;
    static constexpr uint32_t kDummyProp = 901;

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
