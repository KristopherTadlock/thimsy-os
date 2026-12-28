// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
#include "Preset.h"

#include <cstdlib>
#include <set>

namespace thimsy {
namespace shaderc {

namespace {

const int kMaxReferenceDepth = 16;   // RetroArch's SHADER_MAX_REFERENCE_DEPTH (2.1)
const int kMaxReferenceFiles = 256;  // files that each name several others end somewhere

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\f' || c == '\v'; }

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && isSpace(s[b])) b++;
    while (e > b && isSpace(s[e - 1])) e--;
    return s.substr(b, e - b);
}

// The text between the quotes, without what follows them (a note); s itself when it is not quoted.
std::string unquote(const std::string& s) {
    if (s.empty() || s[0] != '"') return s;
    const size_t close = s.find('"', 1);
    return close == std::string::npos ? s.substr(1) : s.substr(1, close - 1);
}

bool isIdent(const std::string& s) {
    if (s.empty()) return false;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        const bool alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
        if (!alpha && !(i > 0 && c >= '0' && c <= '9')) return false;
    }
    return true;
}

bool parseLong(const std::string& v, long* out) {
    if (v.empty()) return false;
    char* end = nullptr;
    const long n = strtol(v.c_str(), &end, 10);
    if (end == v.c_str() || *end != '\0') return false;
    *out = n;
    return true;
}

bool parseFloat(const std::string& v, float* out) {
    if (v.empty()) return false;
    char* end = nullptr;
    const float f = strtof(v.c_str(), &end);
    if (end == v.c_str() || *end != '\0' || !gs_finite(f)) return false;
    *out = f;
    return true;
}

std::string where(const ConfValue& v, const std::string& presetDir) {
    return relativeTo(v.file, presetDir) + ":" + std::to_string(v.line);
}

void replaceAll(std::string* s, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = s->find(from, pos)) != std::string::npos) {
        s->replace(pos, from.size(), to);
        pos += to.size();
    }
}

bool parseScaleType(const std::string& v, sb_scale_type* out) {
    if (v == "source") *out = SB_SCALE_SOURCE;
    else if (v == "viewport") *out = SB_SCALE_VIEWPORT;
    else if (v == "absolute") *out = SB_SCALE_ABSOLUTE;
    else if (v == "original") *out = SB_SCALE_ORIGINAL;
    else return false;
    return true;
}

// RetroArch's wrap_str_to_mode: an unknown value is the default, border, with a warning.
sb_wrap parseWrap(const ConfValue& v, const std::string& presetDir, Diagnostics& diag) {
    if (v.value == "clamp_to_border") return SB_WRAP_BORDER;
    if (v.value == "clamp_to_edge") return SB_WRAP_EDGE;
    if (v.value == "repeat") return SB_WRAP_REPEAT;
    if (v.value == "mirrored_repeat") return SB_WRAP_MIRROR;
    diag.warn(where(v, presetDir) + ": unknown wrap mode " + v.value + ", clamp_to_border used");
    return SB_WRAP_BORDER;
}

const ConfValue* find(const std::map<std::string, ConfValue>& keys, const std::string& key) {
    auto it = keys.find(key);
    return it == keys.end() ? nullptr : &it->second;
}

bool getBool(const std::map<std::string, ConfValue>& keys, const std::string& key, bool def, const std::string& presetDir,
             Diagnostics& diag) {
    const ConfValue* v = find(keys, key);
    if (v == nullptr) return def;
    bool b = def;
    if (!parseConfBool(v->value, &b)) {
        diag.warn(where(*v, presetDir) + ": " + key + " is not true or false, ignored");
        return def;
    }
    return b;
}

}  // namespace

bool parseConfBool(const std::string& v, bool* out) {
    if (v == "true" || v == "1") *out = true;
    else if (v == "false" || v == "0") *out = false;
    else return false;
    return true;
}

ConfFile parseConf(const std::string& text, const std::string& file, const std::string& shown, Diagnostics& diag) {
    ConfFile conf;
    size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;  // the mark some Windows editors put first
    int line = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string l = text.substr(pos, end - pos);
        pos = end + 1;
        line++;
        if (!l.empty() && l[l.size() - 1] == '\r') l.erase(l.size() - 1);
        size_t i = 0;
        while (i < l.size() && isSpace(l[i])) i++;
        if (i == l.size()) continue;
        if (l[i] == '#') {
            const std::string rest = l.substr(i);
            if (rest.compare(0, 10, "#reference") == 0 && (rest.size() == 10 || isSpace(rest[10]))) {
                ConfReference ref;
                ref.path = unquote(trim(rest.substr(10)));
                ref.line = line;
                if (ref.path.empty()) parseFail(shown + ":" + std::to_string(line) + ": #reference needs a path");
                conf.references.push_back(ref);
            } else if (rest.compare(0, 8, "#include") == 0 && (rest.size() == 8 || isSpace(rest[8]))) {
                diag.warn(shown + ":" + std::to_string(line) + ": #include in a preset is not read");
            }
            continue;  // a comment
        }
        size_t k = i;
        while (k < l.size() && !isSpace(l[k]) && l[k] != '=') k++;
        const std::string key = l.substr(i, k - i);
        while (k < l.size() && isSpace(l[k])) k++;
        if (key.empty() || k >= l.size() || l[k] != '=') continue;  // RetroArch skips a line without '='
        k++;
        while (k < l.size() && isSpace(l[k])) k++;
        std::string value;
        if (k < l.size() && l[k] == '"') {
            const size_t close = l.find('"', k + 1);
            value = close == std::string::npos ? l.substr(k + 1) : l.substr(k + 1, close - k - 1);
        } else {
            size_t e = k;
            while (e < l.size() && !isSpace(l[e])) e++;
            value = l.substr(k, e - k);
        }
        ConfValue v;
        v.value = value;
        v.file = file;
        v.line = line;
        conf.keys.emplace(key, v);  // of two lines with one key RetroArch keeps the first
    }
    return conf;
}

std::string applyWildcards(const Reader& reader, const std::string& fromDir, const std::string& path,
                           const std::string& presetPath, const WildcardEnv& env) {
    if (path.find('$') == std::string::npos) return path;
    // RetroArch's spellings (video_shader_parse.c, video_shader_replace_wildcards) at rotation 0:
    // the chain runs in the picture's logical orientation (7.4). *(Unverified against 1.22.2's
    // exact values; the corpus compile, 12.2, lists the presets that use them.)*
    const bool vertical = env.panelWidth > 0 && env.panelHeight > env.panelWidth;
    std::string out = path;
    replaceAll(&out, "$VID-DRV-SHADER-EXT$", "slang");
    replaceAll(&out, "$VID-DRV-PRESET-EXT$", "slangp");
    replaceAll(&out, "$VID-DRV$", "glcore");
    replaceAll(&out, "$CORE-REQ-ROT$", "CORE-REQ-ROT-0");
    replaceAll(&out, "$VID-ALLOW-CORE-ROT$", "VID-ALLOW-CORE-ROT-OFF");
    replaceAll(&out, "$VID-USER-ROT$", "VID-USER-ROT-0");
    replaceAll(&out, "$VID-FINAL-ROT$", "VID-FINAL-ROT-0");
    replaceAll(&out, "$SCREEN-ORIENT$", "SCREEN-ORIENT-0");
    replaceAll(&out, "$VIEW-ASPECT-ORIENT$", vertical ? "VIEW-ASPECT-ORIENT-VERT" : "VIEW-ASPECT-ORIENT-HORZ");
    replaceAll(&out, "$PRESET-DIR$", baseName(dirName(presetPath)));
    replaceAll(&out, "$PRESET$", stemName(presetPath));
    if (out != path && reader.exists(fromDir, out)) return out;
    return path;
}

namespace {

// The canonical path of a file the preset names in a file of fromDir, "" when nothing is there, and
// the name messages show for it. A path written with backslashes (a preset made on Windows) is looked
// for with slashes when nothing has the name as written.
std::string findFile(const Reader& reader, const std::string& fromDir, const std::string& written, const Preset& p,
                     const WildcardEnv& env, std::string* shown) {
    std::string path = applyWildcards(reader, fromDir, written, p.path, env);
    if (path.find('\\') != std::string::npos && !reader.exists(fromDir, path)) {
        std::string slashes = written;
        replaceAll(&slashes, "\\", "/");
        path = applyWildcards(reader, fromDir, slashes, p.path, env);
    }
    *shown = relativeTo(normalizePath(joinPath(fromDir, path)), p.dir);
    return reader.resolve(fromDir, path, *shown);
}

struct ReferenceWalk {
    std::set<std::string> open;  // the file being read and those that led to it
    int files = 0;               // read so far; one named twice counts twice
    ConfFile root;
};

// Reads one file of the preset into p.merged, the files it references before it, in their order.
// toRoot: only first #reference lines led here from the picked file, so this file or its first
// reference leads to the root.
void readReferences(Reader& reader, const std::string& path, bool toRoot, const WildcardEnv& env, ReferenceWalk& walk,
                    Preset& p, Diagnostics& diag) {
    const std::string shown = relativeTo(path, p.dir);
    if (++walk.files > kMaxReferenceFiles) parseFail(shown + ": more than 256 files through #reference");
    const ConfFile conf = parseConf(reader.read(path, shown).data, path, shown, diag);
    walk.open.insert(path);
    for (size_t i = 0; i < conf.references.size(); i++) {
        const ConfReference& ref = conf.references[i];
        const std::string at = shown + ":" + std::to_string(ref.line) + ": #reference";
        const bool leads = toRoot && i == 0;
        if (static_cast<int>(walk.open.size()) > kMaxReferenceDepth) parseFail(at + " deeper than 16");
        std::string nextShown;
        const std::string next = findFile(reader, dirName(path), ref.path, p, env, &nextShown);
        if (next.empty()) {
            const std::string missing = at + ": cannot find " + ref.path;
            if (leads) parseFail(missing);
            diag.warn(missing + ", its values are not used");
            continue;
        }
        if (walk.open.count(next)) parseFail(at + " cycle");
        if (leads && extLower(next) != extLower(p.path)) parseFail(at + " names a ." + extLower(next) + " file");
        readReferences(reader, next, leads, env, walk, p, diag);
    }
    walk.open.erase(path);
    for (const auto& kv : conf.keys) p.merged[kv.first] = kv.second;
    if (toRoot && conf.references.empty()) {
        p.rootPath = path;
        walk.root = conf;
    } else if (const ConfValue* s = find(conf.keys, "shaders")) {
        diag.warn(where(*s, p.dir) + ": shaders is read only from the referenced preset, ignored here");
    }
}

}  // namespace

Preset readPreset(Reader& reader, const std::string& path, const WildcardEnv& env, Diagnostics& diag) {
    Preset p;
    p.path = path;
    p.dir = dirName(path);
    const std::string ext = extLower(path);
    const std::string shownPreset = baseName(path);
    if (ext == "cgp") parseFail(shownPreset + ": Cg presets are not supported");
    if (ext == "slangp") p.kind = SourceKind::Slang;
    else if (ext == "glslp") p.kind = SourceKind::Glsl;
    else parseFail(shownPreset + ": not a .slangp or .glslp preset");
    const std::string presetExt = ext;

    ReferenceWalk walk;
    readReferences(reader, path, true, env, walk, p, diag);
    const ConfFile& root = walk.root;

    // The passes, from the root.
    const ConfValue* shaders = find(root.keys, "shaders");
    if (shaders == nullptr) parseFail(relativeTo(p.rootPath, p.dir) + ": no shaders key");
    long count = 0;
    if (!parseLong(shaders->value, &count) || count < 1) parseFail(where(*shaders, p.dir) + ": shaders: expected a pass count");
    if (count > SB_MAX_PASSES) parseFail(where(*shaders, p.dir) + ": more than 64 passes");
    const std::string rootDir = dirName(p.rootPath);
    std::set<std::string> aliases;
    for (long i = 0; i < count; i++) {
        const std::string n = std::to_string(i);
        PresetPass pass;
        const ConfValue* shader = find(root.keys, "shader" + n);
        if (shader == nullptr) parseFail(relativeTo(p.rootPath, p.dir) + ": shader" + n + " is missing");
        pass.path = findFile(reader, rootDir, shader->value, p, env, &pass.shown);
        if (pass.path.empty()) parseFail(where(*shader, p.dir) + ": shader" + n + ": cannot find " + shader->value);
        const std::string pe = extLower(pass.path);
        if (pe == "cg") parseFail(pass.shown + ": Cg presets are not supported");
        if ((p.kind == SourceKind::Slang && pe != "slang") || (p.kind == SourceKind::Glsl && pe != "glsl"))
            parseFail(where(*shader, p.dir) + ": a ." + presetExt + " preset's passes are ." +
                      (p.kind == SourceKind::Slang ? "slang" : "glsl") + " files");
        if (const ConfValue* a = find(root.keys, "alias" + n)) {
            if (!a->value.empty()) {
                if (!isIdent(a->value)) parseFail(where(*a, p.dir) + ": alias" + n + ": not a name: " + a->value);
                if (!aliases.insert(a->value).second) parseFail(where(*a, p.dir) + ": alias " + a->value + " used twice");
                pass.alias = a->value;
            }
        }
        if (const ConfValue* f = find(root.keys, "filter_linear" + n)) {
            bool b = true;
            if (parseConfBool(f->value, &b)) pass.filter = b ? SB_FILTER_LINEAR : SB_FILTER_NEAREST;
            else diag.warn(where(*f, p.dir) + ": filter_linear" + n + " is not true or false, ignored");
        }
        if (const ConfValue* w = find(root.keys, "wrap_mode" + n)) pass.wrap = parseWrap(*w, p.dir, diag);
        pass.mipmap = getBool(root.keys, "mipmap_input" + n, false, p.dir, diag);
        if (const ConfValue* m = find(root.keys, "frame_count_mod" + n)) {
            long mod = 0;
            if (!parseLong(m->value, &mod) || mod < 0 || mod > (1L << 30))
                parseFail(where(*m, p.dir) + ": frame_count_mod" + n + ": expected a count");
            pass.frameCountMod = static_cast<int>(mod);
        }
        pass.srgb = getBool(root.keys, "srgb_framebuffer" + n, false, p.dir, diag);
        pass.fp = getBool(root.keys, "float_framebuffer" + n, false, p.dir, diag);
        if (p.kind == SourceKind::Slang) pass.rgb10 = getBool(root.keys, "rgb10_framebuffer" + n, false, p.dir, diag);

        // Scale (video_shader_parse_pass): a type key makes the scale valid; scaleN sets both
        // factors and scale_xN / scale_yN one each, 1 when none is given.
        const ConfValue* t = find(root.keys, "scale_type" + n);
        const ConfValue* tx = find(root.keys, "scale_type_x" + n);
        const ConfValue* ty = find(root.keys, "scale_type_y" + n);
        const char* bad = ": expected source, viewport, absolute or original";
        if (t && !parseScaleType(t->value, &pass.typeX)) parseFail(where(*t, p.dir) + ": scale_type" + n + bad);
        if (t) pass.typeY = pass.typeX;
        if (tx && !parseScaleType(tx->value, &pass.typeX)) parseFail(where(*tx, p.dir) + ": scale_type_x" + n + bad);
        if (ty && !parseScaleType(ty->value, &pass.typeY)) parseFail(where(*ty, p.dir) + ": scale_type_y" + n + bad);
        // An axis with no key of its own keeps scale_typeN's type, or source without one.
        const ConfValue* s = find(root.keys, "scale" + n);
        const ConfValue* sx = find(root.keys, "scale_x" + n);
        const ConfValue* sy = find(root.keys, "scale_y" + n);
        if (t || tx || ty) {
            pass.scaleGiven = true;
            float f = 1.0f;
            if (s) {
                if (!parseFloat(s->value, &f) || !(f > 0.0f)) parseFail(where(*s, p.dir) + ": scale" + n + ": expected a positive number");
                pass.scaleX = pass.scaleY = f;
            }
            if (sx) {
                if (!parseFloat(sx->value, &f) || !(f > 0.0f)) parseFail(where(*sx, p.dir) + ": scale_x" + n + ": expected a positive number");
                pass.scaleX = f;
            }
            if (sy) {
                if (!parseFloat(sy->value, &f) || !(f > 0.0f)) parseFail(where(*sy, p.dir) + ": scale_y" + n + ": expected a positive number");
                pass.scaleY = f;
            }
            if (pass.typeX == SB_SCALE_ABSOLUTE && ((!s && !sx) || pass.scaleX > 65536.0f || pass.scaleX != static_cast<float>(static_cast<long>(pass.scaleX))))
                parseFail(relativeTo(p.rootPath, p.dir) + ": pass " + n + ": an absolute scale needs a whole size of at most 65536");
            if (pass.typeY == SB_SCALE_ABSOLUTE && ((!s && !sy) || pass.scaleY > 65536.0f || pass.scaleY != static_cast<float>(static_cast<long>(pass.scaleY))))
                parseFail(relativeTo(p.rootPath, p.dir) + ": pass " + n + ": an absolute scale needs a whole size of at most 65536");
        } else if (s || sx || sy) {
            diag.warn(relativeTo(p.rootPath, p.dir) + ": pass " + n + ": a scale with no scale_type is ignored");
        }
        p.passes.push_back(pass);
    }

    // Textures: the list from the root, each one's path and options from the merged chain.
    if (const ConfValue* tex = find(root.keys, "textures")) {
        std::string list = tex->value;
        size_t pos = 0;
        std::set<std::string> ids;
        while (pos <= list.size()) {
            size_t end = list.find(';', pos);
            if (end == std::string::npos) end = list.size();
            const std::string id = trim(list.substr(pos, end - pos));
            pos = end + 1;
            if (id.empty()) continue;
            if (!isIdent(id)) parseFail(where(*tex, p.dir) + ": textures: not a name: " + id);
            if (!ids.insert(id).second) parseFail(where(*tex, p.dir) + ": texture " + id + " listed twice");
            if (static_cast<int>(ids.size()) > SB_MAX_LUTS) parseFail(where(*tex, p.dir) + ": more than 64 textures");
            const ConfValue* v = find(p.merged, id);
            if (v == nullptr) parseFail(where(*tex, p.dir) + ": texture " + id + " has no path");
            PresetLut lut;
            lut.id = id;
            lut.path = findFile(reader, dirName(v->file), v->value, p, env, &lut.shown);
            if (lut.path.empty()) parseFail(where(*v, p.dir) + ": texture " + id + ": cannot find " + v->value);
            lut.linear = getBool(p.merged, id + "_linear", true, p.dir, diag);
            lut.mipmap = getBool(p.merged, id + "_mipmap", false, p.dir, diag);
            if (const ConfValue* w = find(p.merged, id + "_wrap_mode")) lut.wrap = parseWrap(*w, p.dir, diag);
            p.luts.push_back(lut);
        }
    }

    // Thimsy's keys and the rest, from the merged chain (the outermost file wins, 3.3).
    if (const ConfValue* tt = find(p.merged, "thimsy_target")) {
        if (!gs_target_parse_strict(tt->value.c_str(), tt->value.size(), &p.keyTarget))
            parseFail(where(*tt, p.dir) + ": thimsy_target: expected surface or composition");
        p.keyTargetWhere = where(*tt, p.dir);
    }
    if (const ConfValue* b = find(p.merged, "thimsy_builtin")) {
        p.builtin = b->value;
        if (p.builtin.empty()) parseFail(where(*b, p.dir) + ": thimsy_builtin: expected a built-in type");
    }
    if (const ConfValue* fb = find(p.merged, "feedback_pass")) {
        long v = -1;
        if (parseLong(fb->value, &v) && v >= 0 && v < count) p.feedbackPass = static_cast<int>(v);
        else diag.warn(where(*fb, p.dir) + ": feedback_pass is not a pass index, ignored");
    }
    return p;
}

}  // namespace shaderc
}  // namespace thimsy
