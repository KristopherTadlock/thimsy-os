// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Display.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <string>
#include <vector>

namespace thimsy {
namespace charge {

namespace {

bool internalPanel(uint32_t type) {
    return type == DRM_MODE_CONNECTOR_DSI || type == DRM_MODE_CONNECTOR_eDP || type == DRM_MODE_CONNECTOR_LVDS ||
           type == DRM_MODE_CONNECTOR_DPI;
}

void sleepMs(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

// The CRTC an encoder of the connector can drive: its current one, else the first its encoders allow.
uint32_t crtcFor(int fd, const drmModeRes* res, const drmModeConnector* conn) {
    if (conn->encoder_id) {
        if (drmModeEncoder* enc = drmModeGetEncoder(fd, conn->encoder_id)) {
            const uint32_t crtc = enc->crtc_id;
            drmModeFreeEncoder(enc);
            if (crtc) return crtc;
        }
    }
    for (int e = 0; e < conn->count_encoders; ++e) {
        drmModeEncoder* enc = drmModeGetEncoder(fd, conn->encoders[e]);
        if (!enc) continue;
        for (int c = 0; c < res->count_crtcs; ++c) {
            if (enc->possible_crtcs & (1u << c)) {
                const uint32_t crtc = res->crtcs[c];
                drmModeFreeEncoder(enc);
                return crtc;
            }
        }
        drmModeFreeEncoder(enc);
    }
    return 0;
}

}  // namespace

std::unique_ptr<Display> Display::open(const std::string& root, const std::string& card, std::string* err) {
    std::vector<std::string> cards;
    if (!card.empty()) {
        cards.push_back(root + card);
    } else {
        for (int i = 0; i < 8; ++i) cards.push_back(root + "/dev/dri/card" + std::to_string(i));
    }
    std::string why = "no DRM card";
    for (const std::string& path : cards) {
        const int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmModeRes* res = drmModeGetResources(fd);
        if (!res) {
            why = path + " has no KMS resources";
            close(fd);
            continue;
        }
        drmModeConnector* chosen = nullptr;
        for (int pass = 0; pass < 2 && !chosen; ++pass) {
            for (int i = 0; i < res->count_connectors && !chosen; ++i) {
                drmModeConnector* conn = drmModeGetConnector(fd, res->connectors[i]);
                if (!conn) continue;
                const bool fits = conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0 &&
                                  (pass == 1 || internalPanel(conn->connector_type));
                if (fits) {
                    chosen = conn;
                } else {
                    drmModeFreeConnector(conn);
                }
            }
        }
        if (!chosen) {
            why = path + " has no connected screen";
            drmModeFreeResources(res);
            close(fd);
            continue;
        }
        std::unique_ptr<Display> d(new Display());
        d->fd_ = fd;
        d->name_ = path;
        d->connector_ = chosen->connector_id;
        d->mode_ = chosen->modes[0];
        for (int m = 0; m < chosen->count_modes; ++m) {
            if (chosen->modes[m].type & DRM_MODE_TYPE_PREFERRED) {
                d->mode_ = chosen->modes[m];
                break;
            }
        }
        d->crtc_ = crtcFor(fd, res, chosen);
        drmModeFreeConnector(chosen);
        drmModeFreeResources(res);
        if (!d->crtc_) {
            why = path + ": no CRTC for the screen";
            continue;   // ~Display closes fd
        }
        d->width_ = d->mode_.hdisplay;
        d->height_ = d->mode_.vdisplay;

        struct drm_mode_create_dumb create;
        memset(&create, 0, sizeof create);
        create.width = static_cast<uint32_t>(d->width_);
        create.height = static_cast<uint32_t>(d->height_);
        create.bpp = 32;
        if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) != 0) {
            why = path + ": no dumb buffer: " + strerror(errno);
            continue;
        }
        d->handle_ = create.handle;
        d->pitch_ = create.pitch;
        d->size_ = create.size;
        if (drmModeAddFB(fd, create.width, create.height, 24, 32, create.pitch, create.handle, &d->fb_) != 0) {
            why = path + ": no framebuffer: " + strerror(errno);
            continue;
        }
        struct drm_mode_map_dumb map;
        memset(&map, 0, sizeof map);
        map.handle = create.handle;
        if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map) != 0) {
            why = path + ": cannot map the buffer: " + strerror(errno);
            continue;
        }
        void* p = mmap(nullptr, static_cast<size_t>(create.size), PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                       static_cast<off_t>(map.offset));
        if (p == MAP_FAILED) {
            why = path + ": mmap: " + strerror(errno);
            continue;
        }
        d->map_ = p;
        memset(p, 0, static_cast<size_t>(create.size));
        return d;
    }
    if (err) *err = why;
    return nullptr;
}

Display::~Display() {
    if (map_) munmap(map_, static_cast<size_t>(size_));
    if (fd_ >= 0) {
        if (fb_) drmModeRmFB(fd_, fb_);
        if (handle_) {
            struct drm_mode_destroy_dumb destroy;
            memset(&destroy, 0, sizeof destroy);
            destroy.handle = handle_;
            drmIoctl(fd_, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
        }
        close(fd_);
    }
}

bool Display::on(std::string* err) {
    for (int attempt = 0;; ++attempt) {
        uint32_t conn = connector_;
        if (drmModeSetCrtc(fd_, crtc_, fb_, 0, 0, &conn, 1, &mode_) == 0) return true;
        const int e = errno;
        // Not the master yet: an earlier charge screen (or anything else) still has the display.
        if ((e == EACCES || e == EPERM) && attempt < 20) {
            if (attempt == 0) drmSetMaster(fd_);
            sleepMs(100);
            drmSetMaster(fd_);
            continue;
        }
        if (err) *err = std::string("drmModeSetCrtc: ") + strerror(e);
        return false;
    }
}

bool Display::off(std::string* err) {
    if (drmModeSetCrtc(fd_, crtc_, 0, 0, 0, nullptr, 0, nullptr) == 0) return true;
    if (err) *err = std::string("drmModeSetCrtc (off): ") + strerror(errno);
    return false;
}

}  // namespace charge
}  // namespace thimsy
