// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
#include "Preprocess.h"

#include <cstdlib>
#include <map>

namespace thimsy {
namespace shaderc {

namespace {

const int kMaxIncludeDepth = 16;  // as the Vulkan chain (4.3)

bool isWs(char c) { return c == ' ' || c == '\t'; }
bool isWordChar(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

void skipWs(const std::string& s, size_t* i) {
    while (*i < s.size() && isWs(s[*i])) (*i)++;
}

std::string readWord(const std::string& s, size_t* i) {
    const size_t b = *i;
    while (*i < s.size() && isWordChar(s[*i])) (*i)++;
    return s.substr(b, *i - b);
}

std::string trimmed(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && isWs(s[b])) b++;
    while (e > b && isWs(s[e - 1])) e--;
    return s.substr(b, e - b);
}

bool isIdent(const std::string& s) {
    if (s.empty() || (s[0] >= '0' && s[0] <= '9')) return false;
    for (char c : s)
        if (!isWordChar(c)) return false;
    return true;
}

// "#pragma <word>": the word and where the rest starts; "" when the line is not a pragma.
std::string pragmaWord(const std::string& line, size_t* rest) {
    size_t i = 0;
    skipWs(line, &i);
    if (i >= line.size() || line[i] != '#') return "";
    i++;
    skipWs(line, &i);
    if (line.compare(i, 6, "pragma") != 0) return "";
    i += 6;
    if (i >= line.size() || !isWs(line[i])) return "";
    skipWs(line, &i);
    const std::string w = readWord(line, &i);
    *rest = i;
    return w;
}

// "#<directive>" at the start of a line (after spaces): the directive's word, else "".
std::string directiveWord(const std::string& line, size_t* rest) {
    size_t i = 0;
    skipWs(line, &i);
    if (i >= line.size() || line[i] != '#') return "";
    i++;
    skipWs(line, &i);
    const std::string w = readWord(line, &i);
    *rest = i;
    return w;
}

// #include "file" or #pragma include_optional "file". Returns false when the line is neither; a
// malformed one is parse_fail.
bool parseInclude(const std::string& line, const std::string& at, bool* optional, std::string* path) {
    size_t i = 0;
    const std::string d = directiveWord(line, &i);
    if (d == "include") {
        *optional = false;
    } else if (d == "pragma") {
        skipWs(line, &i);
        if (readWord(line, &i) != "include_optional") return false;
        *optional = true;
    } else {
        return false;
    }
    skipWs(line, &i);
    if (i >= line.size() || line[i] != '"') parseFail(at + ": #include needs a path in quotes");
    const size_t close = line.find('"', i + 1);
    if (close == std::string::npos) parseFail(at + ": #include needs a path in quotes");
    *path = line.substr(i + 1, close - i - 1);
    if (path->empty()) parseFail(at + ": #include needs a path in quotes");
    return true;
}

// #pragma parameter ID "description" initial minimum maximum [step] (RetroArch's glslang_parse_meta).
ParamDecl parseParameter(const std::string& line, size_t i, const std::string& at) {
    const std::string bad = at + ": #pragma parameter: expected ID \"description\" initial minimum maximum [step]";
    ParamDecl p;
    if (i >= line.size() || !isWs(line[i])) parseFail(bad);
    skipWs(line, &i);
    const size_t idStart = i;
    while (i < line.size() && !isWs(line[i])) i++;
    p.id = line.substr(idStart, i - idStart);
    if (!isIdent(p.id)) parseFail(bad);
    skipWs(line, &i);
    if (i >= line.size() || line[i] != '"') parseFail(bad);
    const size_t close = line.find('"', i + 1);
    if (close == std::string::npos) parseFail(bad);
    p.desc = line.substr(i + 1, close - i - 1);
    i = close + 1;
    float v[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int n = 0;
    while (n < 4) {  // what follows the step is not read, as in RetroArch (its sscanf ends there)
        skipWs(line, &i);
        if (i >= line.size()) break;
        const size_t b = i;
        while (i < line.size() && !isWs(line[i])) i++;
        const std::string tok = line.substr(b, i - b);
        if (tok.compare(0, 2, "//") == 0) break;  // a trailing comment
        char* end = nullptr;
        const float f = strtof(tok.c_str(), &end);
        const bool comment = end[0] == '/' && end[1] == '/';  // "0.1//note"
        if (end == tok.c_str() || (*end != '\0' && !comment) || !gs_finite(f)) parseFail(bad);
        v[n++] = f;
        if (comment) break;
    }
    if (n < 3) parseFail(bad);
    p.initial = v[0];
    p.min = v[1];
    p.max = v[2];
    // RetroArch: a missing step is a tenth of the range. *(Unverified against 1.22.2's
    // glslang_parse_meta; the corpus compile, 12.2, shows it.)*
    p.step = n == 4 ? v[3] : 0.1f * (p.max - p.min);
    return p;
}

std::string blank(const std::string& s) { return std::string(s.size(), ' '); }

struct Expander {
    Reader& reader;
    PassText& t;
    std::string presetDir;
    std::vector<std::string> stack;
    std::map<std::string, int> ids;

    int idOf(const std::string& path) {
        auto it = ids.find(path);
        if (it != ids.end()) return it->second;
        const int id = static_cast<int>(t.files.size());
        t.files.push_back(path);
        t.shown.push_back(relativeTo(path, presetDir));
        ids[path] = id;
        return id;
    }

    void expand(const std::string& path, int id, int depth) {
        const std::string data = reader.read(path, t.shown[id]).data;
        size_t pos = 0;
        int line = 0;
        while (pos < data.size()) {
            size_t end = data.find('\n', pos);
            if (end == std::string::npos) end = data.size();
            std::string text = data.substr(pos, end - pos);
            pos = end + 1;
            line++;
            if (!text.empty() && text[text.size() - 1] == '\r') text.erase(text.size() - 1);
            const std::string at = t.shown[id] + ":" + std::to_string(line);
            bool optional = false;
            std::string inc;
            if (!parseInclude(text, at, &optional, &inc)) {
                SourceLine l;
                l.text = text;
                l.fileId = id;
                l.line = line;
                t.lines.push_back(l);
                continue;
            }
            if (inc[0] == '/') parseFail(at + ": #include: absolute paths are refused");
            const std::string dir = dirName(path);
            const std::string child = reader.resolve(dir, inc, relativeTo(normalizePath(joinPath(dir, inc)), presetDir));
            if (child.empty()) {
                if (!optional) parseFail(at + ": #include: cannot find " + inc);
                SourceLine l;  // keeps the numbering
                l.fileId = id;
                l.line = line;
                t.lines.push_back(l);
                continue;
            }
            for (const std::string& s : stack)
                if (s == child) parseFail(at + ": #include cycle through " + inc);
            if (depth + 1 > kMaxIncludeDepth) parseFail(at + ": #include nested deeper than 16");
            const int childId = idOf(child);
            SourceLine open;
            open.text = "#line 1 " + std::to_string(childId);
            open.directive = true;
            open.fileId = childId;
            t.lines.push_back(open);
            stack.push_back(child);
            expand(child, childId, depth + 1);
            stack.pop_back();
            SourceLine back;
            back.text = "#line " + std::to_string(line + 1) + " " + std::to_string(id);
            back.directive = true;
            back.fileId = id;
            t.lines.push_back(back);
        }
    }
};

}  // namespace

int matchTargetPragma(const std::string& line, gs_target_choice* value) {
    size_t i = 0;
    if (pragmaWord(line, &i) != "thimsy_target") return 0;
    // ws+ value ws* comment? EOL (3.1); any other text is an error, not another pragma.
    if (i >= line.size() || !isWs(line[i])) return -1;
    skipWs(line, &i);
    const std::string v = readWord(line, &i);
    if (!gs_target_parse_strict(v.c_str(), v.size(), value)) return -1;
    skipWs(line, &i);
    if (i == line.size()) return 1;
    if (line.compare(i, 2, "//") == 0) return 1;
    return -1;
}

PassText preprocess(Reader& reader, const std::string& path, const std::string& presetDir, SourceKind kind) {
    PassText t;
    t.kind = kind;
    Expander ex{reader, t, presetDir, {path}, {}};
    const int root = ex.idOf(path);
    ex.expand(path, root, 0);

    if (kind == SourceKind::Slang) {
        // RetroArch: the first line of the shader must be its #version (glslang_util).
        size_t r = 0;
        if (t.lines.empty() || t.lines[0].directive || directiveWord(t.lines[0].text, &r) != "version")
            parseFail(t.shown[0] + ":1: the first line must be #version");
    }

    SourceLine::Stage stage = SourceLine::Shared;
    bool sawVersion = false;
    for (SourceLine& l : t.lines) {
        if (l.directive) continue;
        const std::string at = t.shown[static_cast<size_t>(l.fileId)] + ":" + std::to_string(l.line);
        l.stage = stage;
        gs_target_choice tv = GS_TARGET_PRESET;
        const int m = matchTargetPragma(l.text, &tv);
        if (m < 0) parseFail(at + ": thimsy_target: expected surface or composition");
        if (m > 0) {
            TargetDecl d;
            d.value = tv;
            d.file = t.shown[static_cast<size_t>(l.fileId)];
            d.line = l.line;
            t.targets.push_back(d);
            l.text = blank(l.text);  // stripped, the line kept (3.2 rule 2)
            continue;
        }
        size_t rest = 0;
        const std::string w = pragmaWord(l.text, &rest);
        if (w == "parameter") {
            ParamDecl p = parseParameter(l.text, rest, at);
            p.file = t.shown[static_cast<size_t>(l.fileId)];
            p.line = l.line;
            t.params.push_back(p);
            l.text = blank(l.text);
            continue;
        }
        if (kind == SourceKind::Slang && (w == "stage" || w == "name" || w == "format")) {
            const std::string v = trimmed(l.text.substr(rest, l.text.find("//", rest) - rest));  // without a trailing comment
            if (w == "stage") {
                if (v == "vertex") {
                    stage = SourceLine::Vertex;
                    t.hasVertex = true;
                } else if (v == "fragment") {
                    stage = SourceLine::Fragment;
                    t.hasFragment = true;
                } else {
                    parseFail(at + ": #pragma stage: expected vertex or fragment");
                }
                l.stage = SourceLine::Shared;
            } else if (w == "name") {
                if (!t.name.empty()) parseFail(at + ": a second #pragma name");
                if (!isIdent(v)) parseFail(at + ": #pragma name: not a name: " + v);
                t.name = v;
            } else {
                if (!t.format.empty()) parseFail(at + ": a second #pragma format");
                if (!isIdent(v)) parseFail(at + ": #pragma format: not a format: " + v);
                t.format = v;
            }
            l.text = blank(l.text);  // removed from each stage, as RetroArch removes them
            continue;
        }
        if (kind == SourceKind::Glsl) {
            size_t vr = 0;
            if (directiveWord(l.text, &vr) == "version") {
                if (!sawVersion) {
                    std::string v = trimmed(l.text.substr(vr));
                    size_t k = 0;
                    while (k < v.size() && v[k] >= '0' && v[k] <= '9') k++;
                    t.glslVersion = k > 0 ? atoi(v.substr(0, k).c_str()) : 0;
                    t.glslProfile = trimmed(v.substr(k));
                    sawVersion = true;
                }
                l.text = blank(l.text);  // the runner writes #version (the bare preamble, 4.5.1)
            }
        }
    }
    if (kind == SourceKind::Slang && (!t.hasVertex || !t.hasFragment))
        parseFail(t.shown[0] + ": needs #pragma stage vertex and #pragma stage fragment");
    return t;
}

std::string slangStageText(const PassText& t, SourceLine::Stage stage) {
    if (t.lines.empty()) parseFail(t.shown.empty() ? "pass: empty" : t.shown[0] + ": empty");
    std::string out = t.lines[0].text;
    out += "\n#extension GL_GOOGLE_cpp_style_line_directive : require\n";
    out += "#define _HAS_ORIGINALASPECT_UNIFORMS\n#define _HAS_FRAMETIME_UNIFORMS\n#line 2 0\n";
    for (size_t i = 1; i < t.lines.size(); i++) {
        const SourceLine& l = t.lines[i];
        if (l.directive || l.stage == SourceLine::Shared || l.stage == stage) out += l.text;
        out += "\n";
    }
    return out;
}

std::string mapCompilerLog(const PassText& t, const std::string& log) {
    std::string out;
    size_t pos = 0;
    while (pos < log.size()) {
        size_t end = log.find('\n', pos);
        if (end == std::string::npos) end = log.size();
        std::string l = log.substr(pos, end - pos);
        pos = end + 1;
        if (l.empty()) continue;
        // "ERROR: 3:41: 'x' : undeclared identifier" -> "crt/inc.h:41: 'x' : undeclared identifier"
        size_t colon = l.find(": ");
        std::string mapped = l;
        if (colon != std::string::npos && (l.compare(0, colon, "ERROR") == 0 || l.compare(0, colon, "WARNING") == 0)) {
            size_t i = colon + 2, b = i;
            while (i < l.size() && l[i] >= '0' && l[i] <= '9') i++;
            if (i > b && i < l.size() && l[i] == ':') {
                const int id = atoi(l.substr(b, i - b).c_str());
                size_t j = i + 1, lb = j;
                while (j < l.size() && l[j] >= '0' && l[j] <= '9') j++;
                if (j > lb && j < l.size() && l[j] == ':' && id >= 0 && static_cast<size_t>(id) < t.shown.size()) {
                    const std::string prefix = l.compare(0, colon, "WARNING") == 0 ? "warning: " : "";
                    mapped = prefix + t.shown[static_cast<size_t>(id)] + ":" + l.substr(lb, j - lb) + ":" + l.substr(j + 1);
                }
            } else if (l.find("compilation errors") != std::string::npos || l.find("No code generated") != std::string::npos) {
                continue;
            }
        }
        out += mapped;
        out += "\n";
    }
    return out;
}

}  // namespace shaderc
}  // namespace thimsy
