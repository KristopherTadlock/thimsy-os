// GammaOS Nano - ES-DE theme parser (see NanoEsdeTheme.h, docs/THEME_ENGINE.md), which is Rust:
// rust/crates/nano-core/src/esde_theme.rs. Here its answer becomes the model that the renderer reads.
#define LOG_TAG "GammaOSNano"

#include "NanoEsdeTheme.h"

#include <log/log.h>

#include <optional>
#include <tuple>

#include "NanoFfiCall.h"

namespace nanoesde {

namespace nanoffi = android::nanoffi;

template <class W> void wire(W& w, Capability& c) {
    w(c.name, c.label, c.selectable, c.triggerNoVideos, c.triggerNoMedia, c.triggerNoMediaTypes);
}
template <class W> void wire(W& w, TransitionProfile& p) {
    w(p.name, p.systemToSystem, p.systemToGamelist, p.gamelistToGamelist, p.gamelistToSystem);
}
template <class W> void wire(W& w, LoadStats& s) {
    w(s.files, s.bytes, s.vars, s.longestValue, s.expanded, s.values);
}

static void wire(nanoffi::In& in, Capabilities& c) {
    in(c.themeName, c.variants, c.colorSchemes, c.fontSizes, c.aspectRatios, c.languages, c.transitions);
    c.valid = true;
}

// Its type's number and what is in it.
static void wire(nanoffi::In& in, Prop& p) {
    p.type = in.take<PropType>();
    switch (p.type) {
        case PT_NORMALIZED_RECT: in(p.v[0], p.v[1], p.v[2], p.v[3]); break;
        case PT_NORMALIZED_PAIR: in(p.v[0], p.v[1]); break;
        case PT_PATH:
        case PT_STRING: in(p.s); break;
        case PT_COLOR:
            in(p.rgba);
            for (int i = 0; i < 4; i++) p.v[i] = ((p.rgba >> (24 - 8 * i)) & 0xFF) / 255.0f;
            break;
        case PT_UINT: in(p.u); break;
        case PT_FLOAT: in(p.f); break;
        case PT_BOOL: in(p.b); break;
    }
}

// The elements in their keys' order, then their places in draw order.
static void wire(nanoffi::In& in, View& v) {
    std::vector<const Element*> all(in.list());
    for (const Element*& at : all) {
        Element e;
        in(e.type, e.name);
        for (size_t n = in.list(); n > 0; n--) e.props.insert(e.props.end(), in.take<std::pair<std::string, Prop>>());
        std::string key = e.type + "\x1f" + e.name;
        at = &v.elements.emplace_hint(v.elements.end(), std::move(key), std::move(e))->second;
    }
    for (uint32_t at : in.take<std::vector<uint32_t>>()) v.drawOrder.push_back(all[at]);
}

namespace {

struct Loaded {
    std::string error;
    std::optional<Capabilities> caps;
    std::string aspect;
    XsAnim toGamelist, toSystem;
    LoadStats stats;
    std::vector<std::pair<std::string, View>> views;
};
void wire(nanoffi::In& in, Loaded& l) { in(l.error, l.caps, l.aspect, l.toGamelist, l.toSystem, l.stats, l.views); }

}  // namespace

std::string variantForMedia(const std::string& selected, const std::vector<Capability>& variants,
                            const std::function<bool(const std::vector<std::string>&)>& hasMedia) {
    const nanoffi::Host host([&](uint32_t, nanoffi::In& in, nanoffi::Out& out) {
        out(hasMedia(in.take<std::vector<std::string>>()));
    });
    return nanoffi::call<std::string>(nano_ffi_esde_theme_variant_for_media, host, selected, variants);
}

Capabilities Theme::parseCapabilities(const std::string& themeSetDir) {
    return nanoffi::call<std::optional<Capabilities>>(nano_ffi_esde_theme_capabilities, themeSetDir)
        .value_or(Capabilities());
}

const Element* Theme::element(const std::string& view, const std::string& type,
                              const std::string& name) const {
    auto v = mViews.find(view);
    if (v == mViews.end()) return nullptr;
    auto e = v->second.elements.find(type + "\x1f" + name);
    return e == v->second.elements.end() ? nullptr : &e->second;
}

bool Theme::load(const std::string& themeSetDir, const std::string& systemName,
                 const std::string& selectedVariant, const std::string& selectedColorScheme,
                 const std::string& selectedAspectRatio, const std::string& selectedFontSize,
                 float screenAspect, const std::map<std::string, std::string>& sysVars) {
    const nanoffi::Host host([](uint32_t, nanoffi::In& in, nanoffi::Out&) {
        const std::string line = in.take<std::string>();   // read whether it is logged or not
        ALOGW("esde: %s", line.c_str());
    }, mCancel);
    Loaded got = nanoffi::call<Loaded>(
        nano_ffi_esde_theme_load, host, themeSetDir, systemName, selectedVariant, selectedColorScheme,
        selectedAspectRatio, selectedFontSize, screenAspect, mLocale,
        std::vector<std::pair<std::string, std::string>>(sysVars.begin(), sysVars.end()));
    mRootDir = themeSetDir;
    mError = std::move(got.error);
    mValid = mError.empty();
    mCaps = got.caps ? std::move(*got.caps) : Capabilities();
    mSelAspect = std::move(got.aspect);
    mXsSysToGl = got.toGamelist;
    mXsGlToSys = got.toSystem;
    mStats = got.stats;
    mViews.clear();
    for (auto& v : got.views) mViews.insert(std::move(v));
    return mValid;
}

}  // namespace nanoesde
