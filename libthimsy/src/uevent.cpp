// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The header's functions over rust/crates/thimsy-base/src/uevent.rs.
#include "thimsy/uevent.h"

#include <utility>

#include "ffi.h"

namespace thimsy {
namespace {

struct Result {
    Uevent event;
    std::string* err;
};

void takeEvent(void* context, const ThimsyUevent* e) {
    Uevent& event = static_cast<Result*>(context)->event;
    event.action = ffi::view(e->action);
    event.devpath = ffi::view(e->devpath);
    event.major = e->major;
    event.minor = e->minor;
    event.seqnum = e->seqnum;
}

void takePair(void* context, ThimsyText key, ThimsyText value) {
    static_cast<Result*>(context)->event.env.emplace(ffi::view(key), ffi::view(value));
}

void takeError(void* context, ThimsyText why) { ffi::assign(static_cast<Result*>(context)->err, why); }

}  // namespace

std::string Uevent::get(std::string_view key, std::string_view def) const {
    auto it = env.find(std::string(key));
    return it == env.end() ? std::string(def) : it->second;
}

bool parseUevent(const char* buf, size_t len, Uevent* out, std::string* err) {
    Result r{{}, err};
    if (!thimsy_uevent_parse({buf, buf ? len : 0}, takeEvent, takePair, takeError, &r)) return false;
    r.event.subsystem = r.event.get("SUBSYSTEM");
    r.event.devname = r.event.get("DEVNAME");
    r.event.devtype = r.event.get("DEVTYPE");
    *out = std::move(r.event);
    return true;
}

}  // namespace thimsy
