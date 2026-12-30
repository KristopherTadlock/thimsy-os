#ifndef LOG_TAG
#define LOG_TAG "GammaOSNano"   // before log.h, which else sets none
#endif

#include "NanoNdsBanner.h"

#include <optional>
#include <tuple>
#include <utility>

#include <log/log.h>

// The parser, the records and the book are Rust, rust/crates/nano-core/src/nds_banner.rs. Here is the log.

namespace nanoffi = android::nanoffi;

template <class W>
static void wire(W& w, NdsBannerInfo& i) { w(i.title, i.rgba); }
template <class W>
static void wire(W& w, NdsBannerJob& j) { w(j.rom, j.known, j.ident, j.wantIcon); }
template <class W>
static void wire(W& w, NdsBannerLoaded& l) { w(l.from, l.info, l.ident, l.retryMs); }
template <class W>
static void wire(W& w, NdsBannerBook::News& n) { w(n.names, n.stale, n.repaint); }

static void logLine(uint32_t which, nanoffi::In& in, nanoffi::Out&) {
    const std::string line = in.take<std::string>();
    if (which == 1) ALOGW("%s", line.c_str());
    else ALOGD("%s", line.c_str());
}

bool ndsReadBanner(const std::string& path, NdsBannerInfo& out, bool* unread) {
    const nanoffi::Host host(logLine);
    auto [banner, failed] =
        nanoffi::call<std::pair<std::optional<NdsBannerInfo>, bool>>(nano_ffi_nds_banner_read, host, path);
    const bool ok = banner.has_value();
    out = ok ? std::move(*banner) : NdsBannerInfo{};
    if (unread) *unread = failed;
    return ok;
}

NdsBannerLoaded ndsBannerLoad(const std::string& dir, const NdsBannerJob& job) {
    const nanoffi::Host host(logLine);
    return nanoffi::call<NdsBannerLoaded>(nano_ffi_nds_banner_load, host, dir, job);
}

NdsBannerBook::NdsBannerBook() : mBook(nano_ffi_nds_book_new, nano_ffi_nds_book_free, nullptr) {}

bool NdsBannerBook::look(const std::string& rom, int64_t nowMs) {
    return mBook.call<bool>(nano_ffi_nds_book_look, rom, nowMs);
}

NdsBannerBook::Icon NdsBannerBook::icon(const std::string& rom, int64_t nowMs, std::vector<uint8_t>* px, bool* queued) {
    auto [icon, pixels, asked] = mBook.call<std::tuple<Icon, std::vector<uint8_t>, bool>>(nano_ffi_nds_book_icon, rom, nowMs);
    if (icon == Icon::Pixels) *px = std::move(pixels);
    *queued = asked;
    return icon;
}

bool NdsBannerBook::next(NdsBannerJob* job) {
    auto next = mBook.call<std::optional<NdsBannerJob>>(nano_ffi_nds_book_next);
    if (next) *job = std::move(*next);
    return next.has_value();
}

NdsBannerBook::News NdsBannerBook::land(const std::string& rom, NdsBannerLoaded got, int64_t nowMs) {
    return mBook.call<News>(nano_ffi_nds_book_land, rom, got, nowMs);
}

bool NdsBannerBook::queued() const { return mBook.call<bool>(nano_ffi_nds_book_queued); }

std::string NdsBannerBook::title(const std::string& rom) const {
    return mBook.call<std::string>(nano_ffi_nds_book_title, rom);
}

std::vector<std::string> NdsBannerBook::takeStale() {
    return mBook.call<std::vector<std::string>>(nano_ffi_nds_book_take_stale);
}

size_t NdsBannerBook::iconsHeld() const { return mBook.call<size_t>(nano_ffi_nds_book_icons_held); }
