// NanoDvbSub.h's functions, which are Rust: rust/crates/nano-core/src/dvb_sub.rs.

#include "NanoDvbSub.h"

#include "NanoFfiCall.h"

#include <cstring>
#include <utility>

using android::nanoffi::Host;
using android::nanoffi::Object;

template <class W>
static void wire(W& w, NanoDvbSub::Track& t) { w(t.pid, t.pages[0], t.pages[1], t.lang); }

static void wire(android::nanoffi::In& in, NanoDvbSub::Region& r) {
    in(r.startSec, r.endSec, r.x, r.y, r.w, r.h, r.canvasW, r.canvasH);
    const auto palette = in.take<std::vector<uint8_t>>();
    r.palette.resize(palette.size() / 4);
    if (!palette.empty()) memcpy(r.palette.data(), palette.data(), r.palette.size() * 4);
    in(r.runs);
}

NanoDvbSub::~NanoDvbSub() { close(); }

void NanoDvbSub::Region::paint(std::vector<uint8_t>& rgba) const {
    rgba.resize((size_t)w * (size_t)h * 4);
    const std::string_view colours = android::nanoffi::bytes(palette.data(), palette.size() * 4);
    android::nanoffi::fill(nano_ffi_dvb_paint, rgba.data(), rgba.size(), colours, runs);
}

void NanoDvbSub::close() {
    mRegions.clear();
    mRegions.shrink_to_fit();
    mOpen = false;
}

std::vector<NanoDvbSub::Track> NanoDvbSub::probe(const std::string& path) {
    return android::nanoffi::call<std::vector<Track>>(nano_ffi_dvb_probe, path);
}

bool NanoDvbSub::open(const std::string& path, const Track& track, const std::atomic<bool>* abort, Zero zero) {
    close();
    const Host host(abort);
    const Object found(nano_ffi_dvb_new, nano_ffi_dvb_free, &host, path, track, zero);
    for (;;) {
        std::vector<Region> some = found.call<std::vector<Region>>(nano_ffi_dvb_take);
        if (some.empty()) break;
        for (Region& r : some) mRegions.push_back(std::move(r));
    }
    mOpen = !mRegions.empty();
    return mOpen;
}
