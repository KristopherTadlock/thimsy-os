// GammaOS Nano - ES-DE theme parser (see NanoEsdeTheme.h, docs/THEME_ENGINE.md).
//
// Mirrors es-core/src/ThemeData: capabilities.xml is the validity gate; the system
// theme file is parsed into a view -> (type+name) -> element -> typed property model,
// resolving includes, ${variables}, and the base < variant < aspectRatio layering.
#define LOG_TAG "GammaOSNano"

#include "NanoEsdeTheme.h"
#include "NanoJson.h"   // njson::nonFinite

#include <tinyxml2.h>

#include <log/log.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits.h>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

using tinyxml2::XMLDocument;
using tinyxml2::XMLElement;

namespace nanoesde {

// ------------------------------------------------------------------ element table

// Element type -> (property -> type). Mirrors ThemeData::sElementMap (MVP-relevant
// properties). Unknown elements/properties are skipped gracefully at parse time.
const std::map<std::string, PropType>* elementPropertyMap(const std::string& type) {
    static const std::map<std::string, std::map<std::string, PropType>> kMap = {
        {"image", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"gameselector", PT_STRING},
            {"maxSize", PT_NORMALIZED_PAIR}, {"cropSize", PT_NORMALIZED_PAIR},
            {"cropPos", PT_NORMALIZED_PAIR}, {"origin", PT_NORMALIZED_PAIR},
            {"rotation", PT_FLOAT}, {"rotationOrigin", PT_NORMALIZED_PAIR},
            {"path", PT_PATH}, {"default", PT_PATH}, {"imageType", PT_STRING},
            {"tile", PT_BOOL}, {"tileSize", PT_NORMALIZED_PAIR},
            {"color", PT_COLOR}, {"colorEnd", PT_COLOR}, {"gradientType", PT_STRING},
            {"cornerRadius", PT_FLOAT}, {"brightness", PT_FLOAT}, {"opacity", PT_FLOAT},
            {"saturation", PT_FLOAT}, {"visible", PT_BOOL}, {"zIndex", PT_FLOAT},
            {"interpolation", PT_STRING},
            {"metadataElement", PT_BOOL}, {"flipHorizontal", PT_BOOL}, {"flipVertical", PT_BOOL},
        }},
        {"video", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"maxSize", PT_NORMALIZED_PAIR}, {"origin", PT_NORMALIZED_PAIR},
            {"imageMaxSize", PT_NORMALIZED_PAIR}, {"cropSize", PT_NORMALIZED_PAIR},
            {"cropPos", PT_NORMALIZED_PAIR},
            {"path", PT_PATH}, {"default", PT_PATH}, {"defaultImage", PT_PATH},
            {"imageType", PT_STRING}, {"gameselector", PT_STRING}, {"delay", PT_FLOAT},
            {"audio", PT_BOOL}, {"pillarboxes", PT_BOOL},
            {"color", PT_COLOR}, {"opacity", PT_FLOAT}, {"visible", PT_BOOL},
            {"zIndex", PT_FLOAT}, {"cornerRadius", PT_FLOAT}, {"videoCornerRadius", PT_FLOAT},
            {"imageCornerRadius", PT_FLOAT}, {"brightness", PT_FLOAT}, {"saturation", PT_FLOAT},
            {"interpolation", PT_STRING},
        }},
        {"animation", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"maxSize", PT_NORMALIZED_PAIR}, {"origin", PT_NORMALIZED_PAIR},
            {"rotation", PT_FLOAT}, {"rotationOrigin", PT_NORMALIZED_PAIR},
            {"scaleFactor", PT_FLOAT}, {"stationary", PT_STRING},
            {"metadataElement", PT_BOOL}, {"iterationCount", PT_UINT},
            {"interpolation", PT_STRING}, {"cornerRadius", PT_FLOAT},
            {"color", PT_COLOR}, {"colorEnd", PT_COLOR}, {"gradientType", PT_STRING},
            {"brightness", PT_FLOAT}, {"saturation", PT_FLOAT},
            {"path", PT_PATH}, {"speed", PT_FLOAT}, {"direction", PT_STRING},
            {"opacity", PT_FLOAT}, {"visible", PT_BOOL}, {"zIndex", PT_FLOAT},
        }},
        {"badges", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"horizontalAlignment", PT_STRING},
            {"direction", PT_STRING}, {"lines", PT_UINT}, {"itemsPerLine", PT_UINT},
            {"itemMargin", PT_NORMALIZED_PAIR}, {"slots", PT_STRING},
            {"badgeIconColor", PT_COLOR}, {"badgeIconColorEnd", PT_COLOR},
            {"controllerSize", PT_FLOAT}, {"folderLinkSize", PT_FLOAT},
            {"controllerIconColor", PT_COLOR}, {"folderLinkIconColor", PT_COLOR},
            {"opacity", PT_FLOAT}, {"visible", PT_BOOL}, {"zIndex", PT_FLOAT},
        }},
        {"text", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"rotation", PT_FLOAT},
            {"rotationOrigin", PT_NORMALIZED_PAIR},
            {"text", PT_STRING}, {"systemdata", PT_STRING}, {"metadata", PT_STRING},
            {"defaultValue", PT_STRING}, {"container", PT_BOOL}, {"containerType", PT_STRING},
            {"containerScrollSpeed", PT_FLOAT}, {"containerStartDelay", PT_FLOAT},
            {"containerResetDelay", PT_FLOAT}, {"containerScrollGap", PT_FLOAT},
            {"fontPath", PT_PATH}, {"fontSize", PT_FLOAT},
            {"horizontalAlignment", PT_STRING}, {"verticalAlignment", PT_STRING},
            {"color", PT_COLOR}, {"backgroundColor", PT_COLOR},
            {"backgroundMargins", PT_NORMALIZED_PAIR}, {"backgroundCornerRadius", PT_FLOAT},
            {"letterCase", PT_STRING}, {"lineSpacing", PT_FLOAT},
            {"opacity", PT_FLOAT}, {"visible", PT_BOOL}, {"zIndex", PT_FLOAT},
            {"systemNameSuffix", PT_BOOL}, {"metadataElement", PT_BOOL},
        }},
        {"datetime", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"metadata", PT_STRING},
            {"defaultValue", PT_STRING}, {"fontPath", PT_PATH}, {"fontSize", PT_FLOAT},
            {"horizontalAlignment", PT_STRING}, {"verticalAlignment", PT_STRING},
            {"color", PT_COLOR}, {"backgroundColor", PT_COLOR}, {"letterCase", PT_STRING},
            {"lineSpacing", PT_FLOAT}, {"format", PT_STRING}, {"displayRelative", PT_BOOL},
            {"opacity", PT_FLOAT}, {"visible", PT_BOOL}, {"zIndex", PT_FLOAT},
        }},
        {"gamelistinfo", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"fontPath", PT_PATH}, {"fontSize", PT_FLOAT},
            {"horizontalAlignment", PT_STRING}, {"verticalAlignment", PT_STRING},
            {"color", PT_COLOR}, {"backgroundColor", PT_COLOR},
            {"opacity", PT_FLOAT}, {"visible", PT_BOOL}, {"zIndex", PT_FLOAT},
        }},
        {"rating", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"rotation", PT_FLOAT},
            {"hideIfZero", PT_BOOL}, {"color", PT_COLOR},
            {"filledPath", PT_PATH}, {"unfilledPath", PT_PATH}, {"overlay", PT_BOOL},
            {"opacity", PT_FLOAT}, {"visible", PT_BOOL}, {"zIndex", PT_FLOAT},
        }},
        {"carousel", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"type", PT_STRING},
            {"staticImage", PT_PATH}, {"imageType", PT_STRING},
            {"defaultImage", PT_PATH}, {"defaultFolderImage", PT_PATH},
            {"maxItemCount", PT_FLOAT}, {"itemsBeforeCenter", PT_UINT},
            {"itemsAfterCenter", PT_UINT}, {"itemSize", PT_NORMALIZED_PAIR},
            {"itemScale", PT_FLOAT}, {"itemRotation", PT_FLOAT},
            {"itemRotationOrigin", PT_NORMALIZED_PAIR},
            {"horizontalOffset", PT_FLOAT}, {"verticalOffset", PT_FLOAT},
            {"selectedItemMargins", PT_NORMALIZED_PAIR},
            {"selectedItemOffset", PT_NORMALIZED_PAIR},
            {"imageInterpolation", PT_STRING},
            {"itemHorizontalAlignment", PT_STRING}, {"itemVerticalAlignment", PT_STRING},
            {"wheelHorizontalAlignment", PT_STRING}, {"wheelVerticalAlignment", PT_STRING},
            {"itemAxisHorizontal", PT_BOOL},
            {"unfocusedItemOpacity", PT_FLOAT}, {"unfocusedItemDimming", PT_FLOAT},
            {"imageSaturation", PT_FLOAT}, {"unfocusedItemSaturation", PT_FLOAT},
            {"imageCornerRadius", PT_FLOAT},
            {"color", PT_COLOR}, {"colorEnd", PT_COLOR}, {"gradientType", PT_STRING},
            {"text", PT_STRING}, {"textColor", PT_COLOR}, {"textBackgroundColor", PT_COLOR},
            {"textSelectedColor", PT_COLOR}, {"fontPath", PT_PATH}, {"fontSize", PT_FLOAT},
            {"letterCase", PT_STRING}, {"imageFit", PT_STRING}, {"imageCropPos", PT_NORMALIZED_PAIR},
            {"imageColor", PT_COLOR}, {"imageSelectedColor", PT_COLOR}, {"zIndex", PT_FLOAT},
            {"lineSpacing", PT_FLOAT}, {"textRelativeScale", PT_FLOAT},
        }},
        {"grid", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"staticImage", PT_PATH}, {"imageType", PT_STRING},
            {"defaultImage", PT_PATH}, {"defaultFolderImage", PT_PATH},
            {"itemSize", PT_NORMALIZED_PAIR}, {"itemScale", PT_FLOAT},
            {"itemSpacing", PT_NORMALIZED_PAIR}, {"scaleInwards", PT_BOOL},
            {"fractionalRows", PT_BOOL},
            // image (cover) cell
            {"imageFit", PT_STRING}, {"imageCropPos", PT_NORMALIZED_PAIR}, {"imageRelativeScale", PT_FLOAT},
            {"imageCornerRadius", PT_FLOAT}, {"imageColor", PT_COLOR},
            {"imageColorEnd", PT_COLOR}, {"imageSelectedColor", PT_COLOR},
            {"imageBrightness", PT_FLOAT}, {"imageSaturation", PT_FLOAT},
            {"imageInterpolation", PT_STRING},
            // background plate
            {"backgroundImage", PT_PATH}, {"backgroundColor", PT_COLOR},
            {"backgroundColorEnd", PT_COLOR}, {"backgroundRelativeScale", PT_FLOAT},
            {"backgroundCornerRadius", PT_FLOAT},
            // selector (focused cell)
            {"selectorImage", PT_PATH}, {"selectorColor", PT_COLOR},
            {"selectorColorEnd", PT_COLOR}, {"selectorRelativeScale", PT_FLOAT},
            {"selectorCornerRadius", PT_FLOAT}, {"selectorLayer", PT_STRING},
            // text label + its plate
            {"text", PT_STRING}, {"textColor", PT_COLOR}, {"textSelectedColor", PT_COLOR},
            {"textRelativeScale", PT_FLOAT}, {"textBackgroundColor", PT_COLOR},
            {"textBackgroundCornerRadius", PT_FLOAT}, {"textHorizontalScrolling", PT_BOOL},
            // focus dimming/opacity + transitions
            {"unfocusedItemOpacity", PT_FLOAT}, {"unfocusedItemSaturation", PT_FLOAT},
            {"unfocusedItemDimming", PT_FLOAT}, {"itemTransitions", PT_STRING},
            {"interpolation", PT_STRING},
            {"rowTransitions", PT_STRING},
            {"fontPath", PT_PATH}, {"fontSize", PT_FLOAT}, {"lineSpacing", PT_FLOAT},
            {"letterCase", PT_STRING}, {"systemNameSuffix", PT_BOOL},
            {"visible", PT_BOOL}, {"zIndex", PT_FLOAT},
        }},
        {"textlist", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"selectorWidth", PT_FLOAT},
            {"selectorHeight", PT_FLOAT}, {"selectorHorizontalOffset", PT_FLOAT},
            {"selectorVerticalOffset", PT_FLOAT}, {"selectorColor", PT_COLOR},
            {"selectorColorEnd", PT_COLOR}, {"selectorGradientType", PT_STRING},
            {"selectorImagePath", PT_PATH}, {"selectorImageTile", PT_BOOL},
            {"primaryColor", PT_COLOR}, {"secondaryColor", PT_COLOR},
            {"selectedColor", PT_COLOR}, {"selectedSecondaryColor", PT_COLOR},
            {"selectedBackgroundColor", PT_COLOR},
            {"selectedBackgroundCornerRadius", PT_FLOAT},
            {"selectedBackgroundMargins", PT_NORMALIZED_PAIR}, {"fontPath", PT_PATH},
            {"fontSize", PT_FLOAT}, {"horizontalAlignment", PT_STRING},
            {"horizontalMargin", PT_FLOAT}, {"letterCase", PT_STRING},
            {"lineSpacing", PT_FLOAT}, {"indicators", PT_STRING}, {"zIndex", PT_FLOAT},
            {"textHorizontalScrolling", PT_BOOL}, {"textHorizontalScrollSpeed", PT_FLOAT},
            {"textHorizontalScrollDelay", PT_FLOAT}, {"textHorizontalScrollGap", PT_FLOAT},
        }},
        {"gameselector", {
            {"selection", PT_STRING}, {"gameCount", PT_UINT}, {"allowDuplicates", PT_BOOL},
        }},
        {"helpsystem", {
            {"pos", PT_NORMALIZED_PAIR}, {"origin", PT_NORMALIZED_PAIR},
            {"textColor", PT_COLOR}, {"textColorDimmed", PT_COLOR},
            {"iconColor", PT_COLOR}, {"iconColorDimmed", PT_COLOR},
            {"fontPath", PT_PATH}, {"fontSize", PT_FLOAT}, {"entrySpacing", PT_FLOAT},
            {"iconTextSpacing", PT_FLOAT}, {"letterCase", PT_STRING},
            {"entryRelativeScale", PT_FLOAT}, {"scope", PT_STRING},
            {"entries", PT_STRING},
            {"backgroundColor", PT_COLOR}, {"backgroundCornerRadius", PT_FLOAT},
            {"backgroundHorizontalPadding", PT_NORMALIZED_PAIR},
            {"backgroundVerticalPadding", PT_NORMALIZED_PAIR}, {"opacity", PT_FLOAT},
        }},
        {"systemstatus", {
            {"pos", PT_NORMALIZED_PAIR}, {"height", PT_FLOAT}, {"origin", PT_NORMALIZED_PAIR},
            {"fontPath", PT_PATH}, {"scope", PT_STRING},
            {"color", PT_COLOR}, {"backgroundColor", PT_COLOR},
            {"backgroundHorizontalPadding", PT_NORMALIZED_PAIR},
            {"backgroundVerticalPadding", PT_NORMALIZED_PAIR},
            {"backgroundCornerRadius", PT_FLOAT}, {"entrySpacing", PT_FLOAT},
            {"entries", PT_STRING}, {"textRelativeScale", PT_FLOAT}, {"opacity", PT_FLOAT},
        }},
        {"clock", {
            {"pos", PT_NORMALIZED_PAIR}, {"size", PT_NORMALIZED_PAIR},
            {"origin", PT_NORMALIZED_PAIR}, {"fontPath", PT_PATH}, {"fontSize", PT_FLOAT},
            {"horizontalAlignment", PT_STRING}, {"verticalAlignment", PT_STRING},
            {"scope", PT_STRING},
            {"color", PT_COLOR}, {"backgroundColor", PT_COLOR},
            {"backgroundHorizontalPadding", PT_NORMALIZED_PAIR},
            {"backgroundVerticalPadding", PT_NORMALIZED_PAIR},
            {"backgroundCornerRadius", PT_FLOAT}, {"format", PT_STRING}, {"opacity", PT_FLOAT},
        }},
        {"sound", {{"path", PT_PATH}}},
    };
    auto it = kMap.find(type);
    return it == kMap.end() ? nullptr : &it->second;
}

// The fixed ES-DE aspect-ratio identifiers -> aspect float (width/height).
static const std::map<std::string, float>& aspectRatioMap() {
    // Values copied verbatim from ES-DE ThemeData.cpp sAspectRatioMap so automatic
    // detection picks the same identifier ES-DE would on every panel.
    static const std::map<std::string, float> m = {
        {"16:9", 1.7777f}, {"16:9_vertical", 0.5625f},
        {"16:10", 1.6f}, {"16:10_vertical", 0.625f},
        {"3:2", 1.5f}, {"3:2_vertical", 0.6667f},
        {"4:3", 1.3333f}, {"4:3_vertical", 0.75f},
        {"5:3", 1.6667f}, {"5:3_vertical", 0.6f},
        {"5:4", 1.25f}, {"5:4_vertical", 0.8f},
        {"8:7", 1.1429f}, {"8:7_vertical", 0.875f},
        {"19.5:9", 2.1667f}, {"19.5:9_vertical", 0.4615f},
        {"20:9", 2.2222f}, {"20:9_vertical", 0.45f},
        {"21:9", 2.3703f}, {"21:9_vertical", 0.4219f},
        {"32:9", 3.5555f}, {"32:9_vertical", 0.2813f},
        {"1:1", 1.0f},
    };
    return m;
}

// ------------------------------------------------------------------ helpers

static std::string dirOf(const std::string& path) {
    size_t s = path.find_last_of('/');
    return s == std::string::npos ? std::string(".") : path.substr(0, s);
}

// Resolve a theme-relative path (leading "./" or bare) against baseDir -> absolute.
// Collapse "." and ".." segments in a path, preserving a leading "/" and any ${...} segments
// (which never contain a slash and so pass through as ordinary segments). This lets a theme path
// authored relative to a subdirectory file - e.g. gameOS's ./../assets from variants/default.xml -
// resolve correctly once its defining directory is prepended (theme/variants/../assets -> theme/assets).
static std::string normalizeDots(const std::string& in) {
    if (in.empty()) return in;
    bool abs = in[0] == '/';
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < in.size()) {
        size_t s = in.find('/', i);
        std::string seg = (s == std::string::npos) ? in.substr(i) : in.substr(i, s - i);
        if (seg == "..") {
            if (!parts.empty() && parts.back() != "..") parts.pop_back();
            else if (!abs) parts.push_back("..");   // keep leading ".." on a relative path
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(seg);
        }
        if (s == std::string::npos) break;
        i = s + 1;
    }
    std::string out = abs ? "/" : "";
    for (size_t k = 0; k < parts.size(); k++) { if (k) out += "/"; out += parts[k]; }
    return out;
}

static std::string resolvePath(const std::string& p, const std::string& baseDir) {
    if (p.empty() || p[0] == '/') return normalizeDots(p);
    std::string rel = p;
    if (rel.size() >= 2 && rel[0] == '.' && rel[1] == '/') rel = rel.substr(2);
    return normalizeDots(baseDir + "/" + rel);
}

// A variable value that begins with "./" or "../" is a theme file path, and in ES-DE it resolves
// relative to the file that DEFINES the variable, not the element that later references it. gameOS
// defines <sysBackground> as ./../assets/... in variants/default.xml and ./assets/... in
// variables.xml; both point at <theme>/assets from their own file. nano stores variables globally and
// resolves paths at the element site (theme root), so the ./../ form would escape the theme dir and
// the system-view fanart would silently draw nothing. Absolutise such values at their definition site.
static bool looksLikeRelPath(const std::string& v) {
    return (v.size() >= 2 && v[0] == '.' && v[1] == '/') ||
           (v.size() >= 3 && v[0] == '.' && v[1] == '.' && v[2] == '/');
}

static bool fileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

static std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) a++;
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

static void parseColor(const std::string& in, Prop& out) {
    std::string h = trim(in);
    if (!h.empty() && h[0] == '#') h = h.substr(1);
    if (h.size() == 6) h += "FF";
    if (h.size() != 8) { out.rgba = 0xFFFFFFFF; out.v[0]=out.v[1]=out.v[2]=out.v[3]=1.0f; return; }
    unsigned long val = strtoul(h.c_str(), nullptr, 16);
    out.rgba = (uint32_t)val;
    out.v[0] = ((val >> 24) & 0xFF) / 255.0f;
    out.v[1] = ((val >> 16) & 0xFF) / 255.0f;
    out.v[2] = ((val >> 8) & 0xFF) / 255.0f;
    out.v[3] = (val & 0xFF) / 255.0f;
}

// A theme's number: not "nan" or "inf" (0), and within +-10000, far past any position, size or time.
static float themeNumber(float f) {
    if (android::njson::nonFinite(f)) return 0.0f;
    return f < -10000.0f ? -10000.0f : f > 10000.0f ? 10000.0f : f;
}

static int splitFloats(const std::string& in, float* out, int max) {
    int n = 0;
    const char* p = in.c_str();
    while (*p && n < max) {
        while (*p && std::isspace((unsigned char)*p)) p++;
        if (!*p) break;
        char* end = nullptr;
        float f = strtof(p, &end);
        if (end == p) break;
        out[n++] = themeNumber(f);
        p = end;
    }
    return n;
}

// Split a list of names at commas and white space, each name once: a block is read again for every
// name that matches it.
static std::vector<std::string> splitNames(const char* in) {
    std::vector<std::string> out;
    if (!in) return out;
    static const char kDelims[] = ", \t\r\n";
    const std::string s = in;
    std::set<std::string> seen;
    size_t i = s.find_first_not_of(kDelims);
    while (i != std::string::npos) {
        const size_t j = s.find_first_of(kDelims, i);
        const std::string one = s.substr(i, j == std::string::npos ? j : j - i);
        if (seen.insert(one).second) out.push_back(one);
        i = s.find_first_not_of(kDelims, j);
    }
    return out;
}

static bool endsWith(const std::string& s, const char* tail) {
    const size_t n = strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// What a ${system.*} variable that does not apply stands for: a property holding it is left out.
static const char kDoesNotApply = '\b';

static bool underDir(const std::string& path, const std::string& dir) {
    if (dir.empty()) return false;
    if (dir == "/") return path.size() > 1 && path[0] == '/';
    return path.size() > dir.size() && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/';
}

static std::string realPathOf(const std::string& p) {
    char buf[PATH_MAX];
    return realpath(p.c_str(), buf) ? std::string(buf) : std::string();
}

// ------------------------------------------------------------------ Theme

void Theme::overLimit(const char* why) const {
    if (mOverLimit) return;
    mOverLimit = true;
    mLimitWhy = why;
    ALOGW("esde: theme %s refused: %s", mRootDir.c_str(), why);
}

// Counts one more value read. false once the load is to stop: a file that repeats itself through long
// lists of names, or a cancel in the middle of a large file.
bool Theme::readOn() {
    if (stopped()) return false;
    if (++mStats.values <= kMaxThemeValues) return true;
    overLimit("more than 200000 values");
    return false;
}

std::unique_ptr<XMLDocument> Theme::loadThemeFile(const std::string& path, std::string* realPath) {
    if (stopped()) return nullptr;
    const std::string real = realPathOf(path);
    if (real.empty()) return nullptr;
    // Symlinks are followed, so the check is on the real path.
    if (!underDir(real, mRootReal)) {
        ALOGW("esde: include outside the theme folder ignored: %s", path.c_str());
        return nullptr;
    }
    struct stat st;
    if (stat(real.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return nullptr;
    if (mStats.files + 1 > kMaxThemeFiles) { overLimit("more than 512 theme files"); return nullptr; }
    if (mStats.bytes + (uint64_t)st.st_size > kMaxThemeBytes) { overLimit("theme files over 16 MB"); return nullptr; }
    mStats.files++;
    mStats.bytes += (size_t)st.st_size;
    auto doc = std::make_unique<XMLDocument>();
    if (doc->LoadFile(real.c_str()) != tinyxml2::XML_SUCCESS) {
        ALOGW("esde: XML parse failed: %s", path.c_str());
        return nullptr;
    }
    *realPath = real;
    return doc;
}

std::string Theme::confine(const std::string& abs) const {
    if (underDir(abs, mRootNorm)) return abs;
    if (mConfineWarnings++ < 8) ALOGW("esde: path outside the theme folder ignored: %s", abs.c_str());
    return std::string();
}

std::string Theme::subst(const std::string& in, bool keepSystem) const {
    if (mOverLimit) return std::string();
    if (in.size() > kMaxThemeValue) {
        overLimit("a value over 64 KB");
        return std::string();
    }
    if (in.find("${") == std::string::npos) return in;
    std::string s = in;
    for (int pass = 0; pass < 8; pass++) {
        bool any = false;
        size_t pos = s.find("${");
        while (pos != std::string::npos) {
            size_t end = s.find('}', pos);
            if (end == std::string::npos) break;
            std::string name = s.substr(pos + 2, end - pos - 2);
            std::string rep;
            if (name.rfind("system.", 0) == 0 &&
                (endsWith(name, ".autoCollections") || endsWith(name, ".customCollections"))) {
                rep = kDoesNotApply;   // Nano's systems are never ES-DE collections
            } else {
                if (name.rfind("system.", 0) == 0) {
                    static const char kNoCollections[] = ".noCollections";
                    if (endsWith(name, kNoCollections)) {   // so this is the plain variable
                        name.resize(name.size() - strlen(kNoCollections));
                        s.replace(pos + 2, end - pos - 2, name);
                        end = pos + 2 + name.size();
                    }
                    if (keepSystem) {
                        pos = s.find("${", end + 1);   // leave ${system.*} raw for the renderer
                        continue;
                    }
                }
                auto it = mVars.find(name);
                if (it != mVars.end()) rep = it->second;
            }
            if (s.size() - (end + 1 - pos) + rep.size() > kMaxThemeValue) {
                overLimit("a substituted value over 64 KB");
                return std::string();
            }
            mStats.expanded += rep.size();
            if (mStats.expanded > kMaxThemeExpanded) {
                overLimit("variable substitution over 16 MB");
                return std::string();
            }
            s.replace(pos, end + 1 - pos, rep);
            any = true;
            pos = s.find("${", pos + rep.size());
        }
        if (!any) break;
    }
    mStats.longestValue = std::max(mStats.longestValue, s.size());
    return s;
}

std::string variantForMedia(const std::string& selected, const std::vector<Capability>& variants,
                            const std::function<bool(const std::vector<std::string>&)>& hasMedia) {
    if (variants.empty()) return selected;
    const Capability* used = &variants.front();
    for (const auto& v : variants)
        if (v.name == selected) { used = &v; break; }
    std::string to;
    if (!used->triggerNoMedia.empty() && !hasMedia(used->triggerNoMediaTypes)) to = used->triggerNoMedia;
    else if (!used->triggerNoVideos.empty() && !hasMedia({"video"})) to = used->triggerNoVideos;
    return to.empty() || to == used->name ? selected : to;
}

// Pick the label to show for a <variant>/<colorScheme>. ES-DE allows one <label> per language and
// displays the one for the active UI language, defaulting to en_US (a theme like Art Book Next uses
// a single attribute-less <label> instead). nano's options menu is English, so prefer en_US, then
// en_GB, then an attribute-less label, then the first one seen. Returns "" if there is no label.
static std::string pickCapabilityLabel(XMLElement* node) {
    std::string enUS, enGB, noLang, first;
    for (XMLElement* l = node->FirstChildElement("label"); l;
         l = l->NextSiblingElement("label")) {
        if (!l->GetText()) continue;
        std::string txt = trim(l->GetText());
        if (first.empty()) first = txt;
        const char* lang = l->Attribute("language");
        if (!lang) { if (noLang.empty()) noLang = txt; }
        else if (std::string(lang) == "en_US" && enUS.empty()) enUS = txt;
        else if (std::string(lang) == "en_GB" && enGB.empty()) enGB = txt;
    }
    if (!enUS.empty()) return enUS;
    if (!enGB.empty()) return enGB;
    if (!noLang.empty()) return noLang;
    return first;
}

Capabilities Theme::parseCapabilities(const std::string& themeSetDir) {
    Capabilities caps;
    std::string path = themeSetDir + "/capabilities.xml";
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (1 << 20)) return caps;
    XMLDocument doc;
    if (doc.LoadFile(path.c_str()) != tinyxml2::XML_SUCCESS) return caps;
    XMLElement* root = doc.FirstChildElement("themeCapabilities");
    if (!root) return caps;
    for (XMLElement* c = root->FirstChildElement(); c; c = c->NextSiblingElement()) {
        std::string tag = c->Name();
        if (tag == "variant") {
            Capability cap;
            cap.name = c->Attribute("name") ? c->Attribute("name") : "";
            cap.label = pickCapabilityLabel(c);
            for (XMLElement* ch = c->FirstChildElement(); ch; ch = ch->NextSiblingElement()) {
                std::string t = ch->Name();
                if (t == "selectable") {   // ES-DE: yes, unless it starts as "0", "false" or "no" does
                    const std::string v = ch->GetText() ? trim(ch->GetText()) : "";
                    cap.selectable = v.empty() || !strchr("0fFnN", v[0]);
                } else if (t == "override") {
                    // ES-DE's <override> uses CHILD elements <trigger>/<mediaType>/<useVariant>
                    // (ThemeData::parseThemeCapabilities), NOT a trigger= attribute. Read them as
                    // children; an override with no useVariant is ignored, exactly as ES-DE does.
                    XMLElement* tg = ch->FirstChildElement("trigger");
                    XMLElement* uv = ch->FirstChildElement("useVariant");
                    std::string trig = (tg && tg->GetText()) ? trim(tg->GetText()) : "";
                    std::string use  = (uv && uv->GetText()) ? trim(uv->GetText()) : "";
                    if (!use.empty() && trig == "noVideos") {
                        cap.triggerNoVideos = use;
                    } else if (!use.empty() && trig == "noMedia") {
                        cap.triggerNoMedia = use;
                        // <mediaType> is a comma- or whitespace-separated list; ES-DE turns any
                        // whitespace into a separator then splits on comma. Match that.
                        XMLElement* mt = ch->FirstChildElement("mediaType");
                        if (mt && mt->GetText()) {
                            std::string csv = mt->GetText();
                            for (char& c : csv) if (isspace((unsigned char)c)) c = ',';
                            size_t start = 0;
                            while (start < csv.size()) {
                                size_t comma = csv.find(',', start);
                                std::string one = trim(csv.substr(
                                    start, comma == std::string::npos ? std::string::npos : comma - start));
                                if (!one.empty()) cap.triggerNoMediaTypes.push_back(one);
                                if (comma == std::string::npos) break;
                                start = comma + 1;
                            }
                        }
                        // ES-DE defaults an empty noMedia list to "miximage".
                        if (cap.triggerNoMediaTypes.empty())
                            cap.triggerNoMediaTypes.push_back("miximage");
                    }
                }
            }
            if (!cap.name.empty()) caps.variants.push_back(cap);
        } else if (tag == "colorScheme") {
            Capability cap;
            cap.name = c->Attribute("name") ? c->Attribute("name") : "";
            cap.label = pickCapabilityLabel(c);
            if (!cap.name.empty()) caps.colorSchemes.push_back(cap);
        } else if (tag == "themeName" && c->GetText()) {
            caps.themeName = trim(c->GetText());   // ES-DE display name (ThemeData.cpp:1228)
        } else if (tag == "fontSize" && c->GetText()) {
            caps.fontSizes.push_back(trim(c->GetText()));
        } else if (tag == "aspectRatio" && c->GetText()) {
            caps.aspectRatios.push_back(trim(c->GetText()));
        } else if (tag == "language" && c->GetText()) {
            caps.languages.push_back(trim(c->GetText()));
        } else if (tag == "transitions") {
            // A named view-transition profile: the per-view-change animation (slide / fade /
            // instant). ES-DE's setThemeTransitions applies the active profile's animations.
            auto parseXsAnim = [](const std::string& s) {
                if (s == "slide") return XsAnim::SLIDE;
                if (s == "fade")  return XsAnim::FADE;
                return XsAnim::INSTANT;
            };
            TransitionProfile prof;
            prof.name = c->Attribute("name") ? c->Attribute("name") : "";
            for (XMLElement* ch = c->FirstChildElement(); ch; ch = ch->NextSiblingElement()) {
                std::string t = ch->Name();
                const char* txt = ch->GetText();
                std::string v = txt ? trim(txt) : "";
                if (t == "systemToSystem")          prof.systemToSystem = parseXsAnim(v);
                else if (t == "systemToGamelist")   prof.systemToGamelist = parseXsAnim(v);
                else if (t == "gamelistToGamelist") prof.gamelistToGamelist = parseXsAnim(v);
                else if (t == "gamelistToSystem")   prof.gamelistToSystem = parseXsAnim(v);
            }
            if (!prof.name.empty()) caps.transitions.push_back(prof);
        }
    }
    caps.valid = true;
    return caps;
}

const Element* Theme::element(const std::string& view, const std::string& type,
                              const std::string& name) const {
    auto v = mViews.find(view);
    if (v == mViews.end()) return nullptr;
    auto e = v->second.elements.find(type + "\x1f" + name);
    return e == v->second.elements.end() ? nullptr : &e->second;
}

// A port of ES-DE's ThemeData parse order (loadFile / parseIncludes / parseVariants /
// parseColorSchemes / parseFontSizes / parseLanguages / parseAspectRatios / parseVariables /
// parseViews). ES-DE resolves each variable when it is defined and each element property when its
// view is parsed, using the variables current at that moment, in this fixed order: a file's own
// variables, its colour scheme / font size / language blocks, its includes (recursively, in the
// same order), its views, then its variant and aspect-ratio blocks. Which value a property ends up
// with depends on that order. nano used to collect every variable first, in document order, then
// parse the views in base < variant < aspect layers; a theme that overrides variables from an
// included file (Analogue 3D OS Menu sets its 4:3 tile positions inside aspect-ratios.xml, which
// theme.xml includes before its own views) then got the base values, so its tiles overlapped.
//
// ${system.*} stays raw in variables and path properties (keepSystem): nano loads one layout for
// every system and resolves those per system at draw time.
void Theme::parseFile(XMLElement* root, const std::string& baseDir, int depth) {
    if (!root || depth > 40 || stopped()) return;
    parseTransitions(root);
    parseVariables(root, baseDir);
    parseColorSchemes(root, baseDir, depth);
    parseFontSizes(root, baseDir, depth);
    parseLanguages(root, baseDir, depth);
    parseIncludes(root, baseDir, depth);
    parseViews(root, baseDir);
    parseVariants(root, baseDir, depth);
    parseAspectRatios(root, baseDir, depth);
}

void Theme::parseTransitions(XMLElement* node) {
    // <transitions>name</transitions> in a variant picks one of the capabilities' profiles instead of
    // the first (ES-DE's variant-defined transitions).
    XMLElement* t = node->FirstChildElement("transitions");
    if (!t || !t->GetText()) return;
    const std::string want = trim(t->GetText());
    for (const auto& p : mCaps.transitions) {
        if (p.name != want) continue;
        mXsSysToGl = p.systemToGamelist;
        mXsGlToSys = p.gamelistToSystem;
        return;
    }
}

void Theme::parseVariables(XMLElement* node, const std::string& baseDir) {
    for (XMLElement* c = node->FirstChildElement("variables"); c; c = c->NextSiblingElement("variables")) {
        for (XMLElement* v = c->FirstChildElement(); v; v = v->NextSiblingElement()) {
            if (!readOn()) return;
            // Resolved now, against the variables defined so far (ES-DE resolvePlaceholders).
            std::string vv = trim(subst(v->GetText() ? v->GetText() : "", /*keepSystem=*/true));
            if (vv.empty()) continue;   // ES-DE ignores an empty definition
            if (looksLikeRelPath(vv)) vv = resolvePath(vv, baseDir);
            mVars[v->Name()] = vv;
        }
    }
}

void Theme::parseIncludes(XMLElement* node, const std::string& baseDir, int depth) {
    for (XMLElement* c = node->FirstChildElement("include"); c; c = c->NextSiblingElement("include")) {
        const char* txt = c->GetText();
        if (!txt) continue;
        // Placeholders are resolved first, so per-system includes like ./${system.theme}/colors.xml
        // and ./_inc/systems/_coversize/${systemCoverSize}.xml load correctly.
        std::string inc = resolvePath(subst(trim(txt), /*keepSystem=*/false), baseDir);
        std::string real;
        const std::unique_ptr<XMLDocument> doc = loadThemeFile(inc, &real);   // gone once it is parsed
        XMLElement* iroot = doc ? doc->FirstChildElement("theme") : nullptr;
        if (!iroot) continue;
        // A file including itself, directly or through others, would recurse until the depth
        // cap, and two such includes per file double the work at every level.
        if (std::find(mIncludeStack.begin(), mIncludeStack.end(), real) != mIncludeStack.end()) {
            ALOGW("esde: include cycle ignored: %s", inc.c_str());
            continue;
        }
        mIncludeStack.push_back(real);
        parseFile(iroot, dirOf(inc), depth + 1);
        mIncludeStack.pop_back();
    }
}

void Theme::parseVariants(XMLElement* node, const std::string& baseDir, int depth) {
    for (XMLElement* c = node->FirstChildElement("variant"); c; c = c->NextSiblingElement("variant")) {
        for (auto& one : splitNames(c->Attribute("name"))) {
            if (one != mSelVariant && one != "all") continue;
            parseTransitions(c);
            parseVariables(c, baseDir);
            parseColorSchemes(c, baseDir, depth);
            parseFontSizes(c, baseDir, depth);
            parseLanguages(c, baseDir, depth);
            parseIncludes(c, baseDir, depth);
            parseViews(c, baseDir);
            parseAspectRatios(c, baseDir, depth);
        }
    }
}

void Theme::parseColorSchemes(XMLElement* node, const std::string& baseDir, int depth) {
    // name is a comma/space list. ES-DE has no "all"/"custom" wildcard for colorScheme (unlike
    // variant): "custom" is a real, selectable scheme name in themes like art-book-next.
    for (XMLElement* c = node->FirstChildElement("colorScheme"); c; c = c->NextSiblingElement("colorScheme")) {
        for (auto& one : splitNames(c->Attribute("name"))) {
            if (one != mSelColorScheme) continue;
            parseVariables(c, baseDir);
            parseIncludes(c, baseDir, depth);
        }
    }
}

void Theme::parseFontSizes(XMLElement* node, const std::string& baseDir, int depth) {
    for (XMLElement* c = node->FirstChildElement("fontSize"); c; c = c->NextSiblingElement("fontSize")) {
        for (auto& one : splitNames(c->Attribute("name"))) {
            if (one != mSelFontSize && one != "all") continue;
            parseVariables(c, baseDir);
            parseIncludes(c, baseDir, depth);
        }
    }
}

void Theme::parseLanguages(XMLElement* node, const std::string& baseDir, int depth) {
    // One language applies: mSelLanguage, chosen in load() the way ES-DE does.
    for (XMLElement* c = node->FirstChildElement("language"); c; c = c->NextSiblingElement("language")) {
        const char* nm = c->Attribute("name");
        bool sel = !nm;
        for (auto& one : splitNames(nm)) if (one == mSelLanguage) sel = true;
        if (!sel) continue;
        parseVariables(c, baseDir);
        parseIncludes(c, baseDir, depth);
    }
}

void Theme::parseAspectRatios(XMLElement* node, const std::string& baseDir, int depth) {
    // name is a comma/space list (e.g. "4:3,5:4"); match any listed token, as ES-DE does.
    for (XMLElement* c = node->FirstChildElement("aspectRatio"); c; c = c->NextSiblingElement("aspectRatio")) {
        for (auto& one : splitNames(c->Attribute("name"))) {
            if (one != mSelAspect) continue;
            parseVariables(c, baseDir);
            parseColorSchemes(c, baseDir, depth);
            parseFontSizes(c, baseDir, depth);
            parseLanguages(c, baseDir, depth);
            parseIncludes(c, baseDir, depth);
            parseViews(c, baseDir);
        }
    }
}

void Theme::parseViews(XMLElement* node, const std::string& baseDir) {
    for (XMLElement* c = node->FirstChildElement("view"); c; c = c->NextSiblingElement("view")) {
            for (auto& vnameRaw : splitNames(c->Attribute("name"))) {
                // ES-DE "all" is a wildcard applying the block to both real views.
                std::vector<std::string> targets;
                if (vnameRaw == "all") targets = {"system", "gamelist"};
                else if (vnameRaw == "system" || vnameRaw == "gamelist") targets = {vnameRaw};
                else continue;
                for (const auto& vname : targets) {
                View& view = mViews[vname];
                for (XMLElement* e = c->FirstChildElement(); e; e = e->NextSiblingElement()) {
                    std::string etype = e->Name();
                    const auto* pmap = elementPropertyMap(etype);
                    if (!pmap) continue;                       // unknown element type
                    auto enames = splitNames(e->Attribute("name"));
                    if (enames.empty()) continue;              // name is mandatory
                    for (auto& ename : enames) {
                        if (!readOn()) return;
                        const std::string ekey = etype + "\x1f" + ename;
                        if (view.elements.size() >= kMaxThemeElements && !view.elements.count(ekey)) continue;
                        Element& elem = view.elements[ekey];
                        elem.type = etype; elem.name = ename;
                        for (XMLElement* p = e->FirstChildElement(); p; p = p->NextSiblingElement()) {
                            if (!readOn()) return;
                            // Attribute-keyed custom icons (systemstatus customIcon,
                            // helpsystem customButtonIcon, badges customBadgeIcon): store each
                            // as a PATH prop keyed "<tag>:<attr>" so the renderer can look it up.
                            const char* pn = p->Name();
                            if (!strcmp(pn, "customIcon") || !strcmp(pn, "customButtonIcon") ||
                                !strcmp(pn, "customBadgeIcon")) {
                                const char* key = p->Attribute("icon");
                                if (!key) key = p->Attribute("button");
                                if (!key) key = p->Attribute("badge");
                                const char* raw = p->GetText();
                                if (key && raw && *raw) {
                                    const std::string val = trim(subst(raw, /*keepSystem=*/true));
                                    if (val.find(kDoesNotApply) != std::string::npos) continue;
                                    Prop pr; pr.type = PT_PATH;
                                    pr.s = confine(resolvePath(val, baseDir));
                                    if (!pr.s.empty()) elem.props[std::string(pn) + ":" + key] = pr;
                                }
                                continue;
                            }
                            auto pit = pmap->find(p->Name());
                            if (pit == pmap->end()) continue;  // unknown property
                            const char* raw = p->GetText();
                            // Paths keep ${system.*} raw so the renderer resolves them per
                            // system (slate uses a folder segment, Art Book Next a filename).
                            std::string val = trim(subst(raw ? raw : "",
                                                         /*keepSystem=*/pit->second == PT_PATH));
                            if (val.empty() || val.find(kDoesNotApply) != std::string::npos) continue;
                            Prop pr; pr.type = pit->second;
                            switch (pit->second) {
                                case PT_NORMALIZED_PAIR: {
                                    float f[4] = {0,0,0,0}; splitFloats(val, f, 2);
                                    pr.v[0]=f[0]; pr.v[1]=f[1]; break; }
                                case PT_NORMALIZED_RECT: {
                                    float f[4] = {0,0,0,0}; splitFloats(val, f, 4);
                                    for (int k=0;k<4;k++) pr.v[k]=f[k]; break; }
                                case PT_COLOR: parseColor(val, pr); break;
                                case PT_PATH:
                                    pr.s = confine(resolvePath(val, baseDir));
                                    if (pr.s.empty()) continue;
                                    break;
                                case PT_STRING: pr.s = val; break;
                                case PT_UINT: pr.u = (unsigned)strtoul(val.c_str(), nullptr, 10); break;
                                case PT_FLOAT: pr.f = themeNumber(strtof(val.c_str(), nullptr)); break;
                                // As ES-DE, by its first letter: "True", "yes" and "1" are all yes.
                                case PT_BOOL: pr.b = strchr("1tTyY", val[0]) != nullptr; break;
                            }
                            elem.props[p->Name()] = pr;
                        }
                    }
                }
                }
            }
    }
}

void Theme::finalize() {
    // ES-DE instantiates exactly ONE primary navigation component (carousel/grid/textlist) per
    // view (SystemView/GamelistView populate): it takes the first primary element in element-key
    // order as the component, applies EVERY same-type primary element's theme to that one component
    // in order (so props merge, later keys overriding), and SKIPS any primary of a different type.
    // A theme that shares one primary across both views with a combined name (ps5-menu's
    // "system-carousel,games-carousel" in view "system,gamelist") therefore leaves TWO carousel
    // elements in each view - the shared one plus the view-specific "system-carousel"/"games-carousel"
    // - which ES-DE collapses into a single merged carousel. nano stored each separately and drew
    // them all, so the propless leaked element (e.g. games-carousel in the system view) overdrew the
    // real one with a blank default band and no images. Collapse to one merged primary per view here.
    auto isPrimary = [](const std::string& t) {
        return t == "carousel" || t == "grid" || t == "textlist";
    };
    for (auto& kv : mViews) {
        View& v = kv.second;
        std::string canonKey, primType;
        for (auto& e : v.elements) {                       // std::map: iterated in key order
            if (isPrimary(e.second.type)) { canonKey = e.first; primType = e.second.type; break; }
        }
        if (canonKey.empty()) continue;
        std::vector<std::string> drop;
        for (auto& e : v.elements) {
            if (e.first == canonKey || !isPrimary(e.second.type)) continue;
            if (e.second.type == primType) {               // merge same-type props into the canonical
                Element& canon = v.elements[canonKey];     // (later key wins, matching ES-DE order)
                for (auto& p : e.second.props) canon.props[p.first] = p.second;
            }
            drop.push_back(e.first);                        // drop extra same-type + other-type primaries
        }
        for (auto& k : drop) v.elements.erase(k);
    }
    auto defZ = [](const std::string& t) -> float {
        if (t == "image" || t == "video") return 30.0f;
        if (t == "animation" || t == "badges") return 35.0f;
        if (t == "text" || t == "datetime") return 40.0f;
        if (t == "gamelistinfo" || t == "rating") return 45.0f;
        if (t == "carousel" || t == "grid" || t == "textlist") return 50.0f;
        if (t == "helpsystem" || t == "systemstatus" || t == "clock") return 1000.0f;
        return 40.0f;
    };
    for (auto& kv : mViews) {
        View& v = kv.second;
        v.drawOrder.clear();
        v.drawOrder.reserve(v.elements.size());
        for (auto& e : v.elements) v.drawOrder.push_back(&e.second);
        std::stable_sort(v.drawOrder.begin(), v.drawOrder.end(),
                         [&](const Element* a, const Element* b) {
                             return a->zIndex(defZ(a->type)) < b->zIndex(defZ(b->type));
                         });
    }
}

bool Theme::load(const std::string& themeSetDir, const std::string& systemName,
                 const std::string& selectedVariant, const std::string& selectedColorScheme,
                 const std::string& selectedAspectRatio, const std::string& selectedFontSize,
                 float screenAspect, const std::map<std::string, std::string>& sysVars) {
    mValid = false; mError.clear(); mViews.clear(); mVars.clear();
    mRootDir = themeSetDir;
    mRootNorm = normalizeDots(themeSetDir);
    mRootReal = realPathOf(themeSetDir);
    mStats = LoadStats();
    mOverLimit = false;
    mLimitWhy.clear();
    mIncludeStack.clear();
    mConfineWarnings = 0;

    mCaps = parseCapabilities(themeSetDir);
    if (!mCaps.valid) { mError = "missing or invalid capabilities.xml"; return false; }

    // Resolve the active view-transition animations (ES-DE ThemeData::setThemeTransitions with the
    // "automatic" setting: the first declared <transitions> profile, INSTANT when the theme declares
    // none). The renderer consumes these to slide / fade / cut between the system and gamelist views.
    mXsSysToGl = XsAnim::INSTANT; mXsGlToSys = XsAnim::INSTANT;
    if (!mCaps.transitions.empty()) {
        mXsSysToGl = mCaps.transitions.front().systemToGamelist;
        mXsGlToSys = mCaps.transitions.front().gamelistToSystem;
    }

    auto resolveOne = [](const std::string& want, const std::vector<Capability>& opts) {
        if (opts.empty()) return want;
        for (auto& o : opts) if (o.name == want) return want;
        return opts.front().name;
    };
    mSelVariant = resolveOne(selectedVariant, mCaps.variants);
    mSelColorScheme = resolveOne(selectedColorScheme, mCaps.colorSchemes);
    // ES-DE's default ThemeFontSize is "medium": ThemeData sorts a theme's declared sizes into the
    // canonical sSupportedFontSizes order (medium, large, small, x-large, x-small) and takes front(),
    // so the effective default is "medium" even when a theme's capabilities list them small-first
    // (art-book-next does). An unset/invalid selection must therefore fall back to "medium" when the
    // theme supports it - NOT the capabilities-file first entry, which would wrongly select the
    // <fontSize name="small"> blocks and their variables (e.g. helpGamelistViewEntries).
    mSelFontSize = selectedFontSize;
    bool fsOk = false;
    for (auto& f : mCaps.fontSizes) if (f == mSelFontSize) { fsOk = true; break; }
    if (!fsOk) {
        bool hasMedium = false;
        for (auto& f : mCaps.fontSizes) if (f == "medium") { hasMedium = true; break; }
        mSelFontSize = hasMedium || mCaps.fontSizes.empty() ? std::string("medium")
                                                            : mCaps.fontSizes.front();
    }
    // ES-DE (ThemeData.cpp) builds the effective aspect-ratio list as "automatic" followed by the
    // theme's declared ratios, then: if the requested ratio is declared it is used verbatim,
    // otherwise it falls back to the list front ("automatic"). Only a theme that declares at least
    // one ratio takes part; a theme with none gets no aspect include regardless of the request. A
    // request that names a ratio the theme does NOT declare must therefore auto-detect the closest
    // declared one, exactly as "automatic" does - not be kept literal (which would match no
    // <aspectRatio> block and silently render the base layout). This matters when a ratio persisted
    // from one theme is carried into another that lacks it.
    mSelAspect = selectedAspectRatio;
    if (!mCaps.aspectRatios.empty()) {
        bool declared = (mSelAspect == "automatic");
        for (auto& a : mCaps.aspectRatios) if (a == mSelAspect) { declared = true; break; }
        if (!declared) mSelAspect = "automatic";
        if (mSelAspect == "automatic") {
            // ES-DE seeds the selection AND the running best distance with "16:9", then replaces it
            // only with a declared ratio that is STRICTLY closer to the real screen aspect. So the
            // fallback stays 16:9 even when 16:9 is not declared: if every declared ratio is farther
            // from the screen than 16:9 is, ES-DE keeps "16:9" (no <aspectRatio> block matches -> the
            // base layout is used). Seeding best=inf instead (picking the nearest declared ratio
            // unconditionally) diverges on, e.g., a 16:9 panel with a theme that declares 16:10 but
            // not 16:9: ES-DE uses the base layout, we would wrongly apply the 16:10 include.
            std::string bestName = "16:9";
            auto it16 = aspectRatioMap().find("16:9");
            float best = (it16 != aspectRatioMap().end()) ? std::fabs(it16->second - screenAspect) : 1e9f;
            for (auto& a : mCaps.aspectRatios) {
                if (a == "automatic") continue;
                auto it = aspectRatioMap().find(a);
                if (it == aspectRatioMap().end()) continue;
                float d = std::fabs(it->second - screenAspect);
                if (d < best) { best = d; bestName = a; }
            }
            mSelAspect = bestName;
        }
    }

    // ES-DE ThemeLanguage "automatic": the locale if the theme declares it, else the first declared
    // language of the same language (en_US for en_GB), else en_US, which every theme with language
    // support must provide.
    mSelLanguage.clear();
    if (!mCaps.languages.empty()) {
        for (auto& l : mCaps.languages) if (l == mLocale) { mSelLanguage = l; break; }
        if (mSelLanguage.empty())
            for (auto& l : mCaps.languages)
                if (l.compare(0, 2, mLocale, 0, 2) == 0) { mSelLanguage = l; break; }
        if (mSelLanguage.empty()) mSelLanguage = "en_US";
    }

    mVars = sysVars;

    std::string themeFile = themeSetDir + "/" + systemName + "/theme.xml";
    if (!fileExists(themeFile)) themeFile = themeSetDir + "/theme.xml";
    if (!fileExists(themeFile)) { mError = "missing theme.xml"; return false; }

    std::string real;
    const std::unique_ptr<XMLDocument> doc = loadThemeFile(themeFile, &real);
    XMLElement* root = doc ? doc->FirstChildElement("theme") : nullptr;
    if (!root) {
        mError = cancelled() ? "cancelled" : mOverLimit ? mLimitWhy : "theme.xml parse error";
        return false;
    }
    std::string baseDir = dirOf(themeFile);

    mIncludeStack.push_back(real);
    parseFile(root, baseDir, 0);
    mIncludeStack.clear();
    mStats.vars = mVars.size();
    if (cancelled()) { mError = "cancelled"; return false; }
    if (mOverLimit) { mError = "theme too large: " + mLimitWhy; return false; }

    finalize();
    mValid = true;
    return true;
}

}  // namespace nanoesde
