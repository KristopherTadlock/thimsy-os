// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// The launch policy of thimsy-shaderc (docs/linux/slang-global-shaders.md 4.10, OA-73): when a
// custom preset is compiled, how a cached bundle is found without hashing (the index and the deps
// check, 4.9), the limits a compile runs under, and how shaderc's exit and status file become the
// published properties and the files Nano shows (4.11, 10). Written once, here, beside
// GlobalShaderModel.h, and run by Nano on every build that can compile. Only the spawning and the
// sandbox differ, behind ShadeIo::spawn (nanoplat's spawnShaderCompiler: on Linux a request to
// thimsy-session, SHADER-CUSTOM; on Android the init service, phase SA1).
//
//   the moments    a preset picked, a custom type enabled, boot with one already set (each looks the
//                  bundle up, and reuses it or compiles), and an Apply To change (republishes the same
//                  key with the new effective target, and compiles nothing, 9.7). A preset that was
//                  not there (its card or drive not in yet) is looked up as at boot once it is
//   the lookup     <cache>/index/<sb_path_name(preset)> names the key; the bundle is reused when its
//                  manifest is there and every deps line still matches the file's size, mtime and
//                  ctime, or still finds nothing where the compile found nothing (a file of values
//                  the preset names, an optional include). A file whose mtime is within kCoarseNs
//                  of the deps file's own mtime is unproven (FAT keeps mtime to 2 s, as git's
//                  index treats racy entries): compiled again, and a rerun whose hash matches only
//                  rewrites deps. One dated later than that (copied from a PC whose clock is
//                  ahead, or a device that starts with its clock behind) is proven: an edit would
//                  give it the time of the edit. A bundle another
//                  compiler made (its manifest's compiler line is not the installed one's,
//                  ShadeConfig::compiler: a system update changed shaderc, glslang or SPIRV-Cross)
//                  is compiled again too: the key holds the compiler, so the rerun makes a new one.
//                  So is a bundle with a file missing or cut short (a card that lost data): its
//                  file list says what a compile wrote (ShadeBundle.h's sb_files_ok), and without
//                  this check the runner would refuse the same bundle at every start.
//   one at a time  a moment while a compile runs is kept, and acted on when it ends; a result for a
//                  preset that is no longer the one on is not published.
//   the result     ok: the bundle's key with the effective target; a failure: no bundle. The
//                  status file's message lines (or why the process died, and its stderr) go to
//                  GammaShader/.shader_error, whose first line Nano's Custom Shader row shows.
//
// shaderc is the cache's only writer: it keeps the index, stamps use and evicts (CU-SHADERC-6). This
// policy only reads the cache. On a reuse it copies the bundle's param_meta and target into
// GammaShader, as shaderc would have, so the Parameters rows belong to the preset that is on.
//
// C++17, header-only, no global state and no platform headers: every file, property and process
// goes through ShadeIo, so the tests drive it with a fake (nano/test/unit/ShadeCompile_test.cpp).
// Nano includes it; thimsy-session includes it for the linuxsession contract alone (its ShaderCompile
// module, CU-W40-D6-2); the runners read the published values (libthimsy-shade's settings.c).
#ifndef THIMSY_SHADE_COMPILE_H
#define THIMSY_SHADE_COMPILE_H

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "GlobalShaderModel.h"
#include "ShadeBundle.h"

namespace thimsy {
namespace shade {

// ---- The keys and files (4.11, 6.3) ------------------------------------------------------------

constexpr const char kPresetKey[] = "persist.gammaos.shader.custom.preset";
constexpr const char kMenuTargetKey[] = "persist.gammaos.shader.custom.target";
constexpr const char kBundleKey[] = "sys.thimsy.shader.bundle";
constexpr const char kCompileKey[] = "sys.thimsy.shader.compile";
constexpr const char kTargetNowKey[] = "sys.gammaos.shader.custom.target_now";
constexpr const char kErrorFile[] = ".shader_error";
// The longest value a property holds (PROPERTY_VALUE_MAX less its NUL).
constexpr size_t kPropertyBytes = 91;

// ---- The limits (4.10) -------------------------------------------------------------------------

constexpr int kTimeoutMs = 60000;                         // wall time, then killed
constexpr int kNice = 10;                                 // and SCHED_IDLE while a game runs
constexpr long long kCoarseNs = 2000000000LL;             // FAT's mtime resolution (4.9)
constexpr size_t kErrorTextMax = 4096;                    // .shader_error, as the status file
constexpr size_t kStderrTailMax = 2048;                   // what a dead process leaves in it
constexpr unsigned long long kBigRamBytes = 1536ULL << 20;  // above 1.5 GiB: the larger limit

// memory.max (Linux) or memcg.limit_in_bytes (Android) for one compile: 256 MB on a device with more
// than 1.5 GiB of RAM, else 128 MB (4.10's guesses, measured in check SL-8). 0 RAM (unknown): 128.
inline int memoryLimitMb(unsigned long long ramBytes) { return ramBytes > kBigRamBytes ? 256 : 128; }

// ---- The seam ----------------------------------------------------------------------------------

struct FileStat {
    long long size = 0;
    long long mtimeNs = 0;
    long long ctimeNs = 0;
};

// One compile, as the spawner runs it (shadercArgs). The spawner applies the limits itself; the
// arguments only name the work.
struct CompileJob {
    std::string binary;          // thimsy-shaderc
    std::string preset;          // canonical
    std::string cacheDir;
    std::string metaPath;        // GammaShader/.shader_param_meta (shaderc writes .shader_target beside it)
    std::string statusPath;
    std::vector<std::string> roots;
    std::string builtinDir;      // "" when the image has no built-in bundles
    int panelW = 0, panelH = 0;  // 0: not passed
    int memoryMb = 128;
    int timeoutMs = kTimeoutMs;
    int nice = kNice;
};

// How a spawned compile ended (the spawner's report).
enum class Ended {
    Exited,       // code is the exit status
    Signalled,    // a crash (code is the signal)
    TimedOut,     // killed at timeoutMs
    OutOfMemory,  // killed by the memory limit
    NotStarted,   // the spawner could not run it (no binary, the session refused)
};

struct CompileEnd {
    Ended how = Ended::Exited;
    int code = 0;
    std::string stderrTail;  // the last kStderrTailMax bytes, for a process that died
};

class ShadeIo {
 public:
    virtual ~ShadeIo() = default;
    // false when the file cannot be read.
    virtual bool readFile(const std::string& path, std::string* out) = 0;
    virtual bool statFile(const std::string& path, FileStat* out) = 0;
    // Whether anything is at path, a folder included (statFile says no to one): an override
    // file's place held by a folder is a bad file, not a missing one to migrate into.
    virtual bool exists(const std::string& path) {
        FileStat st;
        return statFile(path, &st);
    }
    // Atomic (a temporary name, then rename). false on an I/O error.
    virtual bool writeFile(const std::string& path, const std::string& data) = 0;
    virtual void removeFile(const std::string& path) = 0;
    // Makes a folder writeFile then writes into (GammaShader/.params, the override files' home,
    // 9.6); one that is there already is fine.
    virtual void makeDir(const std::string& path) { (void)path; }
    // realpath(3); "" when the path does not resolve.
    virtual std::string canonical(const std::string& path) = 0;
    virtual std::string getProperty(const char* key) = 0;
    virtual void setProperty(const char* key, const std::string& value) = 0;
    // Starts the compile; its end comes back through ShadeLauncher::ended. false: not started (the
    // launcher then treats it as Ended::NotStarted at once).
    virtual bool spawn(const CompileJob& job) = 0;
    // A spawner that learns of the end by looking (Linux: the session's result key) reports it
    // here, once: true with *out set when the compile spawn started has ended. ShadeDriver asks on
    // each tick while one runs. A spawner that calls ShadeLauncher::ended itself keeps the default.
    virtual bool pollEnd(CompileEnd* out) {
        (void)out;
        return false;
    }
};

// Where things are on this build, and what the device is.
struct ShadeConfig {
    std::string binary = "/usr/bin/thimsy-shaderc";
    std::string cacheDir;                 // Linux /storage/.cache/thimsy/shaders; Android /data/misc/thimsy/shaders
    std::string userDir;                  // GammaShader
    std::string statusPath;               // where shaderc writes its status file
    // The preset browser's roots on this build, as Nano names them. Each compile passes those that
    // resolve then (canonical), so a folder that appears after Nano started is searched.
    std::vector<std::string> roots;
    std::string builtinDir;
    // The installed compiler's line, as `thimsy-shaderc --version` prints it and as it writes it to
    // a manifest's compiler line (shaderc's compilerLine()). "": this build cannot tell, and no
    // cached bundle is refused for its compiler.
    std::string compiler;
    int panelW = 0, panelH = 0;
    unsigned long long ramBytes = 0;
};

// ---- Pure parts, tested one by one -------------------------------------------------------------

enum class Need { Reuse, Compile, NoPreset };

struct Lookup {
    Need need = Need::NoPreset;
    std::string key;  // with Reuse, else ""
    std::string why;  // with Compile, for the log: "no index", "changed: <path>", ...
};

// shaderc's argument list, without the binary (4.2): --preset, --cache, --meta, --status, each
// --root, then --builtin-dir and --panel when set, and --max-mem (shaderc's own refusal; the
// spawner's cgroup is the real limit).
inline std::vector<std::string> shadercArgs(const CompileJob& j) {
    std::vector<std::string> a = {"--preset", j.preset, "--cache", j.cacheDir, "--meta", j.metaPath};
    if (!j.statusPath.empty()) {
        a.push_back("--status");
        a.push_back(j.statusPath);
    }
    for (const std::string& r : j.roots) {
        a.push_back("--root");
        a.push_back(r);
    }
    if (!j.builtinDir.empty()) {
        a.push_back("--builtin-dir");
        a.push_back(j.builtinDir);
    }
    if (j.panelW > 0 && j.panelH > 0) {
        a.push_back("--panel");
        a.push_back(std::to_string(j.panelW) + "x" + std::to_string(j.panelH));
    }
    a.push_back("--max-mem");
    a.push_back(std::to_string(j.memoryMb));
    return a;
}

inline std::string joinPath_(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    return dir.back() == '/' ? dir + name : dir + "/" + name;
}

// The key the index names for a canonical preset path; "" when there is none or it is not a key.
inline std::string indexKey(ShadeIo& io, const std::string& cacheDir, const std::string& presetCanonical) {
    char name[SB_KEY_HEX + 1];
    sb_path_name(presetCanonical.c_str(), name);
    std::string text;
    if (!io.readFile(joinPath_(joinPath_(cacheDir, "index"), name), &text)) return "";
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    return sb_is_key_(text.c_str(), text.size()) ? text : "";
}

// A manifest's compiler line (5.2: "compiler <shaderc version> glslang=<ver> spirv-cross=<ver>"),
// without the word; "" when it has none.
inline std::string manifestCompiler(const std::string& manifest) {
    size_t s = 0;
    while (s < manifest.size()) {
        size_t e = manifest.find('\n', s);
        if (e == std::string::npos) e = manifest.size();
        if (manifest.compare(s, 9, "compiler ") == 0) {
            std::string text = manifest.substr(s + 9, e - s - 9);
            while (!text.empty() && (text.back() == '\r' || text.back() == ' ')) text.pop_back();
            return text;
        }
        s = e + 1;
    }
    return std::string();
}

// The first of a bundle's files that is not what its file list says, the list itself when that is
// missing or cut short, or "" for a whole bundle. One stat a file.
inline std::string damagedFile(ShadeIo& io, const std::string& dir) {
    struct Check {
        ShadeIo* io;
        const std::string* dir;
        std::string bad;
    } check = {&io, &dir, SB_FILES_NAME};
    std::string text;
    if (!io.readFile(joinPath_(dir, SB_FILES_NAME), &text)) return check.bad;
    const sb_file_check has = [](void* ctx, const char* name, long long size) -> int {
        Check* c = static_cast<Check*>(ctx);
        FileStat st;
        if (c->io->statFile(joinPath_(*c->dir, name), &st) && st.size == size) return 1;
        c->bad = name;
        return 0;
    };
    return sb_files_ok(text.data(), text.size(), has, &check) ? std::string() : check.bad;
}

// Whether the cached bundle for presetCanonical can be used as it is (4.9). compiler: the installed
// compiler's line (ShadeConfig::compiler); "" leaves the bundle's own unchecked. The index names the
// key the compiler that wrote it worked out, and only a rerun works out another, so without this
// check a bundle would outlive the compiler that made it for as long as its sources stay the same.
inline Lookup lookup(ShadeIo& io, const std::string& cacheDir, const std::string& presetCanonical,
                     const std::string& compiler = std::string()) {
    Lookup l;
    if (presetCanonical.empty()) return l;
    l.need = Need::Compile;
    const std::string key = indexKey(io, cacheDir, presetCanonical);
    if (key.empty()) {
        l.why = "no index";
        return l;
    }
    const std::string dir = joinPath_(cacheDir, key);
    FileStat st;
    if (!io.statFile(joinPath_(dir, "manifest"), &st)) {
        l.why = "no bundle " + key;
        return l;
    }
    if (!compiler.empty()) {
        std::string manifest;
        if (!io.readFile(joinPath_(dir, "manifest"), &manifest)) {
            l.why = "no bundle " + key;
            return l;
        }
        const std::string by = manifestCompiler(manifest);
        if (by != compiler) {
            l.why = "compiler changed: " + (by.empty() ? std::string("none named") : by);
            return l;
        }
    }
    const std::string damaged = damagedFile(io, dir);
    if (!damaged.empty()) {
        l.why = "damaged: " + damaged;
        return l;
    }
    FileStat depsSt;
    std::string deps;
    if (!io.statFile(joinPath_(dir, "deps"), &depsSt) || !io.readFile(joinPath_(dir, "deps"), &deps)) {
        l.why = "no deps";
        return l;
    }
    size_t pos = 0;
    int bad = 0, lines = 0;
    sb_dep d;
    while (sb_dep_next(deps.data(), deps.size(), &pos, &d, &bad)) {
        lines++;
        FileStat now;
        const bool there = io.statFile(d.path, &now);
        if (sb_dep_absent(&d)) {
            if (!there) continue;
            l.why = std::string("appeared: ") + d.path;
            return l;
        }
        if (!there) {
            l.why = std::string("gone: ") + d.path;
            return l;
        }
        if (now.size != d.size || now.mtimeNs != d.mtime_ns || now.ctimeNs != d.ctime_ns) {
            l.why = std::string("changed: ") + d.path;
            return l;
        }
        if (d.mtime_ns > depsSt.mtimeNs - kCoarseNs && d.mtime_ns < depsSt.mtimeNs + kCoarseNs) {
            l.why = std::string("unproven: ") + d.path;
            return l;
        }
    }
    if (bad || lines == 0) {
        l.why = "bad deps";
        return l;
    }
    l.need = Need::Reuse;
    l.key = key;
    l.why.clear();
    return l;
}

// The preset's own target from a manifest's target and target-from lines (5.2). false when either
// is missing or bad.
inline bool manifestTarget(const std::string& manifest, gs_target_resolved* out) {
    bool haveTarget = false, haveFrom = false;
    gs_target_resolved r;
    r.target = GS_TARGET_SURFACE;
    r.origin = GS_ORIGIN_DEFAULT;
    size_t s = 0;
    while (s < manifest.size()) {
        size_t e = manifest.find('\n', s);
        if (e == std::string::npos) e = manifest.size();
        std::string line = manifest.substr(s, e - s);
        s = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 7, "target ") == 0) {
            haveTarget = gs_target_parse_strict(line.c_str() + 7, line.size() - 7, &r.target) != 0;
        } else if (line.compare(0, 12, "target-from ") == 0) {
            haveFrom = gs_target_origin_parse(line.c_str() + 12, line.size() - 12, &r.origin) != 0 &&
                       r.origin != GS_ORIGIN_MENU;
        }
    }
    if (!haveTarget || !haveFrom) return false;
    *out = r;
    return true;
}

// What the Custom Shader row and the runners are told after a compile (4.11, 10).
struct Outcome {
    gs_status status = GS_STATUS_COMPILE_FAIL;  // ok, parse_fail or compile_fail
    std::string errorText;                      // GammaShader/.shader_error ("" removes it)
};

inline void capText_(std::string* t, size_t max) {
    if (t->size() <= max) return;
    size_t cut = max > 0 ? t->rfind('\n', max - 1) : std::string::npos;
    t->resize(cut == std::string::npos || cut == 0 ? max : cut + 1);
}

// From how shaderc ended and its status file (empty when it wrote none). A clean exit whose status
// file is missing or disagrees is compile_fail: the policy never publishes a bundle it cannot vouch
// for. A process that died is compile_fail with the reason first ("timed out", "out of memory",
// "crashed", "could not start"), then its stderr.
inline Outcome interpret(const CompileEnd& end, const std::string& statusText) {
    Outcome o;
    std::string first, rest;
    const size_t nl = statusText.find('\n');
    first = statusText.substr(0, nl);
    if (!first.empty() && first.back() == '\r') first.pop_back();
    rest = nl == std::string::npos ? std::string() : statusText.substr(nl + 1);
    const char* reason = nullptr;
    switch (end.how) {
        case Ended::TimedOut: reason = "timed out"; break;
        case Ended::OutOfMemory: reason = "out of memory"; break;
        case Ended::Signalled: reason = "crashed"; break;
        case Ended::NotStarted: reason = "could not start the shader compiler"; break;
        case Ended::Exited: break;
    }
    if (reason == nullptr) {
        const gs_status said = statusText.empty() ? GS_STATUS_OTHER : gs_status_parse(first.c_str());
        const gs_status byCode = end.code == 0   ? GS_STATUS_OK
                                 : end.code == 1 ? GS_STATUS_PARSE_FAIL
                                 : end.code == 2 ? GS_STATUS_COMPILE_FAIL
                                                 : GS_STATUS_OTHER;
        if (byCode != GS_STATUS_OTHER && said == byCode && (first == "ok" || first == "parse_fail" || first == "compile_fail")) {
            o.status = byCode;
            o.errorText = rest;
        } else if (end.code == 64) {
            o.status = GS_STATUS_COMPILE_FAIL;
            o.errorText = "the shader compiler refused its arguments\n" + end.stderrTail;
        } else {
            o.status = GS_STATUS_COMPILE_FAIL;
            o.errorText = "the shader compiler ended with " + std::to_string(end.code) + " and no matching status\n" + rest;
        }
    } else {
        o.status = GS_STATUS_COMPILE_FAIL;
        o.errorText = std::string(reason) + "\n";
        std::string tail = end.stderrTail;
        if (tail.size() > kStderrTailMax) tail = tail.substr(tail.size() - kStderrTailMax);
        o.errorText += tail;
        if (!o.errorText.empty() && o.errorText.back() != '\n') o.errorText += '\n';
    }
    capText_(&o.errorText, kErrorTextMax);
    return o;
}

// The effective target from the menu's choice (persist.gammaos.shader.custom.target) and the
// bundle's own target.
inline gs_target_resolved effectiveTarget(const std::string& menuText, gs_target_resolved own) {
    return gs_target_resolve_own(gs_custom_target_parse(menuText.c_str()), own);
}

// ---- Linux: the spawn's contract with thimsy-session (linux/docs/session.md "Shader compiles") ----
//
// Nano's Linux nanoplat writes kJobFile (jobText) and asks the session for the verb kVerb. The
// session reads the job, adds what it alone decides (the cache, the user files, the status file and
// every limit: linuxJob), runs shaderc in its own cgroup as Nano's user with its stderr in
// kStderrFile, answers the request at the start, and at the end writes kResultKey (resultValue). The job's id ties the
// result to the job, so an old result is never read as a new one. Both sides include this header,
// so the paths and the formats are written once.
namespace linuxsession {

constexpr const char kVerb[] = "shaderc";
constexpr const char kRunDir[] = "/run/thimsy/shaderc";
constexpr const char kJobFile[] = "/run/thimsy/shaderc/job";
constexpr const char kStatusFile[] = "/run/thimsy/shaderc/status";
constexpr const char kStderrFile[] = "/run/thimsy/shaderc/stderr";
constexpr const char kResultKey[] = "sys.thimsy.shaderc.result";
constexpr const char kCacheDir[] = "/storage/.cache/thimsy/shaders";
// GammaShader as Nano names it (the path links resolve it on Linux).
constexpr const char kUserDir[] = "/data/media/0/GammaShader";
constexpr const char kBinary[] = "/usr/bin/thimsy-shaderc";
constexpr size_t kMaxRoots = 16;

inline bool cleanPath_(const std::string& p) {
    return !p.empty() && p[0] == '/' && p.find('\n') == std::string::npos && p.find('\0') == std::string::npos &&
           p.size() < SB_PATH_MAX;
}

// The job file: "id <n>", "preset <path>", one "root <path>" each, then "builtin-dir <path>" and
// "panel <w>x<h>" when set. Only what Nano chooses; "" when a path is not absolute or holds a
// newline.
inline std::string jobText(const CompileJob& j, unsigned long id) {
    if (!cleanPath_(j.preset)) return "";
    std::string t = "id " + std::to_string(id) + "\npreset " + j.preset + "\n";
    for (const std::string& r : j.roots) {
        if (!cleanPath_(r)) return "";
        t += "root " + r + "\n";
    }
    if (!j.builtinDir.empty()) {
        if (!cleanPath_(j.builtinDir)) return "";
        t += "builtin-dir " + j.builtinDir + "\n";
    }
    if (j.panelW > 0 && j.panelH > 0) t += "panel " + std::to_string(j.panelW) + "x" + std::to_string(j.panelH) + "\n";
    return t;
}

inline bool number_(const std::string& t, unsigned long* out) {
    if (t.empty() || t.size() > 9) return false;
    unsigned long v = 0;
    for (char c : t) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (unsigned long)(c - '0');
    }
    *out = v;
    return true;
}

// A job's id has nine digits at most: what number_ reads on both sides, and what an unsigned long
// holds on a 32-bit unit. Nano takes it from its monotonic clock's milliseconds, so a Nano that
// starts again does not reuse an id whose result may still be in the key. The clock itself passes
// nine digits after 11.6 days of uptime (and the session then refused every job as "bad id"), so
// the id is the clock modulo 10^9, never 0. nowMs is the clock, last the id of the job before (0:
// none): the same millisecond as the last job, or a clock a little behind it, gives the id after
// the last; a last id far above is the clock having passed 10^9, and the new id stands.
constexpr unsigned long kJobIdMax = 999999999UL;
inline unsigned long jobId(long long nowMs, unsigned long last) {
    unsigned long id = (unsigned long)((unsigned long long)(nowMs < 0 ? 0 : nowMs) % (kJobIdMax + 1ULL));
    if (id == 0) id = 1;
    if (id <= last && last - id < kJobIdMax / 2) id = last >= kJobIdMax ? 1 : last + 1;
    return id;
}

// Reads a job file into *j (preset, roots, builtinDir, panel; the rest untouched) and *id. false with
// *why for anything else: an unknown or repeated line, a relative path, no id or no preset, more
// than kMaxRoots roots, a bad panel.
inline bool jobParse(const std::string& text, CompileJob* j, unsigned long* id, std::string* why) {
    bool haveId = false, havePreset = false, haveBuiltin = false, havePanel = false;
    auto fail = [why](const std::string& text) {
        *why = text;
        return false;
    };
    size_t s = 0;
    std::vector<std::string> roots;
    while (s < text.size()) {
        size_t e = text.find('\n', s);
        if (e == std::string::npos) e = text.size();
        const std::string line = text.substr(s, e - s);
        s = e + 1;
        if (line.empty()) continue;
        const size_t sp = line.find(' ');
        const std::string word = line.substr(0, sp);
        const std::string value = sp == std::string::npos ? std::string() : line.substr(sp + 1);
        if (word == "id" && !haveId) {
            if (!number_(value, id)) return fail("bad id");
            haveId = true;
        } else if (word == "preset" && !havePreset) {
            if (!cleanPath_(value)) return fail("bad preset path");
            j->preset = value;
            havePreset = true;
        } else if (word == "root") {
            if (!cleanPath_(value)) return fail("bad root");
            if (roots.size() >= kMaxRoots) return fail("too many roots");
            roots.push_back(value);
        } else if (word == "builtin-dir" && !haveBuiltin) {
            if (!cleanPath_(value)) return fail("bad builtin-dir");
            j->builtinDir = value;
            haveBuiltin = true;
        } else if (word == "panel" && !havePanel) {
            const size_t x = value.find('x');
            unsigned long w = 0, h = 0;
            if (x == std::string::npos || !number_(value.substr(0, x), &w) || !number_(value.substr(x + 1), &h) ||
                w == 0 || h == 0 || w > 16384 || h > 16384)
                return fail("bad panel");
            j->panelW = (int)w;
            j->panelH = (int)h;
            havePanel = true;
        } else {
            return fail("unknown line: " + word);
        }
    }
    if (!haveId) return fail("no id");
    if (!havePreset) return fail("no preset");
    j->roots = roots;
    return true;
}

// The whole job the session runs: Nano's choices from the job file, the rest fixed here.
inline CompileJob linuxJob(const CompileJob& fromNano, const std::string& binary, unsigned long long ramBytes) {
    CompileJob j;
    j.binary = binary;
    j.preset = fromNano.preset;
    j.roots = fromNano.roots;
    j.builtinDir = fromNano.builtinDir;
    j.panelW = fromNano.panelW;
    j.panelH = fromNano.panelH;
    j.cacheDir = kCacheDir;
    j.metaPath = std::string(kUserDir) + "/" GS_PARAM_META_FILE;
    j.statusPath = kStatusFile;
    j.memoryMb = memoryLimitMb(ramBytes);
    j.timeoutMs = kTimeoutMs;
    j.nice = kNice;
    return j;
}

inline const char* endedName_(Ended how) {
    switch (how) {
        case Ended::Exited: return "exited";
        case Ended::Signalled: return "signalled";
        case Ended::TimedOut: return "timed_out";
        case Ended::OutOfMemory: return "out_of_memory";
        case Ended::NotStarted: return "not_started";
    }
    return "not_started";
}

// sys.thimsy.shaderc.result: "<id> <exited|signalled|timed_out|out_of_memory|not_started> <code>".
inline std::string resultValue(unsigned long id, const CompileEnd& e) {
    return std::to_string(id) + " " + endedName_(e.how) + " " + std::to_string(e.code < 0 ? 0 : e.code);
}

// The id and how it ended (stderrTail untouched); false for anything else.
inline bool resultParse(const std::string& v, unsigned long* id, CompileEnd* e) {
    const size_t a = v.find(' ');
    if (a == std::string::npos) return false;
    const size_t b = v.find(' ', a + 1);
    if (b == std::string::npos) return false;
    unsigned long code = 0;
    if (!number_(v.substr(0, a), id) || !number_(v.substr(b + 1), &code)) return false;
    const std::string how = v.substr(a + 1, b - a - 1);
    const Ended all[] = {Ended::Exited, Ended::Signalled, Ended::TimedOut, Ended::OutOfMemory, Ended::NotStarted};
    for (Ended x : all) {
        if (how == endedName_(x)) {
            e->how = x;
            e->code = (int)code;
            return true;
        }
    }
    return false;
}

}  // namespace linuxsession

// ---- The one-time migration (9.6) -------------------------------------------------------------

// The one-time migration's override file (9.6): .shader_params (values) taken over the preset's
// own parameters (meta, .shader_param_meta's lines) for the preset at canonical. Returns how many
// values differ from the preset's own, with *out the file's text: 0 means nothing to save, so no
// file is written and .shader_params is emptied (both callers' rule: nothing is left to migrate
// again); above 0 with *out empty, nothing could be written (a preset path a preset line cannot
// hold), and .shader_params is left as it is so nothing is lost. The caller has established that
// values are this preset's (GS_PARAM_VALUES_PRESET_FILE) and that it has no override file. One
// copy for both callers: the launch policy (applyOverrides, below) and the menu's migration where
// no driver runs (Android) and for a preset being picked away from.
inline int overrideMigrateText(const std::string& meta, const std::string& values, const std::string& canonical,
                               std::string* out) {
    out->clear();
    std::vector<gs_override_entry> entries;
    size_t s = 0;
    while (s < meta.size()) {
        size_t e = meta.find('\n', s);
        if (e == std::string::npos) e = meta.size();
        gs_param_meta m;
        if (gs_param_meta_parse(meta.data() + s, e - s, &m)) {
            gs_override_entry entry{};
            std::copy(m.id, m.id + sizeof(entry.id), entry.id);
            entry.initial = entry.value = m.initial;
            entry.decimals = m.decimals;
            entries.push_back(entry);
        }
        s = e + 1;
    }
    const int n = static_cast<int>(entries.size());
    const int differing = gs_override_migrate(values.data(), values.size(), entries.data(), n);
    if (differing == 0) return 0;
    const int need = gs_override_format(entries.data(), n, canonical.c_str(), nullptr, 0);
    if (need <= 0) return differing;
    out->assign(static_cast<size_t>(need) + 1, '\0');
    gs_override_format(entries.data(), n, canonical.c_str(), &(*out)[0], out->size());
    out->resize(static_cast<size_t>(need));
    return differing;
}

// ---- A preset's saved values (9.6) -------------------------------------------------------------
//
// The files, all in GammaShader (userDir):
//
//   .shader_params          the values the screen draws with (GS_PARAM_VALUES_FILE)
//   .shader_params.preset   whose they are: a preset's canonical path (GS_PARAM_VALUES_PRESET_FILE)
//   .params/<name>.ovr      what a preset saved: only the values that differ from its own; <name> is
//                           the cache index's name for the preset's canonical path
//
// One copy for everything that writes them: the launch policy (ShadeLauncher, where Nano launches
// the compile) and the menu on every build (NanoMenuPS3Menu.cpp: the pick, a slider's confirm,
// Reset, and Android, where no launch policy runs). canonical is the preset's canonical path; the
// menu passes "" for a preset that is gone.

// The preset's override file.
inline std::string overridePath(const std::string& userDir, const std::string& canonical) {
    char name[SB_KEY_HEX + 1];
    sb_path_name(canonical.c_str(), name);
    return joinPath_(joinPath_(userDir, GS_OVERRIDE_DIR), name) + GS_OVERRIDE_EXT;
}

// Whose values .shader_params holds.
enum class ValuesOwner {
    NoName,      // no name file: from before the override file existed
    Mine,        // this preset's
    Other,       // another preset's
    Unreadable,  // a name file that cannot be read: whose they are cannot be told
};
inline ValuesOwner valuesOwner(ShadeIo& io, const std::string& userDir, const std::string& canonical) {
    const std::string path = joinPath_(userDir, GS_PARAM_VALUES_PRESET_FILE);
    std::string owner;
    if (io.readFile(path, &owner))
        return gs_param_values_preset_is(owner.data(), owner.size(), canonical.c_str()) ? ValuesOwner::Mine
                                                                                        : ValuesOwner::Other;
    return io.exists(path) ? ValuesOwner::Unreadable : ValuesOwner::NoName;
}

// A file of GammaShader's, made with its folder when that is not there yet.
inline bool writeUserFile(ShadeIo& io, const std::string& userDir, const char* name, const std::string& text) {
    const std::string path = joinPath_(userDir, name);
    if (io.writeFile(path, text)) return true;
    io.makeDir(userDir);
    return io.writeFile(path, text);
}

// Names .shader_params as the preset's. Written only when that changes, so a slider's step does not
// rewrite it.
inline void nameValues(ShadeIo& io, const std::string& userDir, const std::string& canonical) {
    if (canonical.empty() || valuesOwner(io, userDir, canonical) == ValuesOwner::Mine) return;
    writeUserFile(io, userDir, GS_PARAM_VALUES_PRESET_FILE, canonical + "\n");
}

// .shader_params and whose they are: the values first, so a stop between the two leaves the old
// name on new values, which the migration then refuses, rather than the new name on the old
// preset's values. false when the values cannot be written (a full card): then nothing is named.
inline bool writeValues(ShadeIo& io, const std::string& userDir, const std::string& canonical,
                        const std::string& values) {
    if (!writeUserFile(io, userDir, GS_PARAM_VALUES_FILE, values)) return false;
    nameValues(io, userDir, canonical);
    return true;
}

// .shader_params from the preset's override file: its saved values, or none (the preset's own
// stand) when it has no file, when the file is bad, or when the preset is gone. It needs no
// parameter list and migrates nothing. When they cannot be written, another preset's values are
// removed rather than drawn with this one.
inline void loadSavedValues(ShadeIo& io, const std::string& userDir, const std::string& canonical) {
    std::string text, values;
    if (!canonical.empty() && io.readFile(overridePath(userDir, canonical), &text)) {
        values.assign(text.size() + 1, '\0');
        const int n = gs_override_values_text(text.data(), text.size(), canonical.c_str(), &values[0], values.size());
        values.resize(n > 0 ? static_cast<size_t>(n) : 0);
    }
    if (!writeValues(io, userDir, canonical, values) && valuesOwner(io, userDir, canonical) != ValuesOwner::Mine)
        io.removeFile(joinPath_(userDir, GS_PARAM_VALUES_FILE));
}

// A file of .params', made with its folders when they are not there yet.
inline bool writeParamsFile_(ShadeIo& io, const std::string& userDir, const std::string& path, const std::string& text) {
    const std::string dir = joinPath_(userDir, GS_OVERRIDE_DIR);
    io.makeDir(dir);
    if (io.writeFile(path, text)) return true;
    io.makeDir(userDir);   // no GammaShader folder yet
    io.makeDir(dir);
    return io.writeFile(path, text);
}

// The preset's override file, whole; "" (nothing differs from the preset's own) removes it.
inline bool writeOverrides(ShadeIo& io, const std::string& userDir, const std::string& canonical,
                           const std::string& text) {
    const std::string path = overridePath(userDir, canonical);
    if (text.empty()) {
        io.removeFile(path);
        return true;
    }
    return writeParamsFile_(io, userDir, path, text);
}

// ---- The preset the setting names (gs_preset_value_is_file) ------------------------------------

inline std::string presetPathFile_(const std::string& userDir, const std::string& path) {
    char name[SB_KEY_HEX + 1];
    sb_path_name(path.c_str(), name);
    return joinPath_(joinPath_(userDir, GS_OVERRIDE_DIR), name) + GS_PRESET_PATH_EXT;
}

// The path of the preset that a value of kPresetKey stands for: the value itself, or the line of the
// file it names. "" when that file is gone or is not the one that was written (its name is its
// line's), which every reader treats as a preset that is gone.
inline std::string presetPathOf(ShadeIo& io, const std::string& value) {
    if (!gs_preset_value_is_file(value.c_str())) return value;
    std::string text;
    if (!io.readFile(value, &text) || text.size() < 2 || text.back() != '\n') return std::string();
    text.pop_back();
    char name[SB_KEY_HEX + 1];
    sb_path_name(text.c_str(), name);
    const size_t at = value.size() - (sizeof(GS_PRESET_PATH_EXT) - 1) - SB_KEY_HEX;
    if (text[0] != '/' || value.compare(at, SB_KEY_HEX, name) != 0) return std::string();
    return text;
}

// The value of kPresetKey for the preset at path. One that fits is stored as it is; for a longer one
// the file is written first, so the setting never names a file that is not there. The file is kept
// when another preset is picked: it is a line, and a saved setting may name it. false: it cannot be
// stored (a full card, a path no line can hold), and the setting is to be left as it is.
inline bool presetValueFor(ShadeIo& io, const std::string& userDir, const std::string& path, std::string* value) {
    if (path.size() <= kPropertyBytes) {
        *value = path;
        return true;
    }
    if (path[0] != '/' || path.find('\n') != std::string::npos) return false;
    const std::string file = presetPathFile_(userDir, path);
    if (file.size() > kPropertyBytes) return false;
    if (presetPathOf(io, file) != path && !writeParamsFile_(io, userDir, file, path + "\n")) return false;
    *value = file;
    return true;
}

// The one-time migration (9.6), and what a preset being picked away from keeps: with no override
// file for it, and .shader_params its own (or not named at all), the values there that differ from
// the preset's own (.shader_param_meta) are saved into its file, so nothing the user set is lost.
// .shader_params is left as it is then, and emptied when nothing in it differs, so it is not
// migrated again. Another preset's values, or ones whose owner cannot be told, are never touched.
inline void migrateOverrides(ShadeIo& io, const std::string& userDir, const std::string& canonical) {
    if (canonical.empty()) return;
    const ValuesOwner owner = valuesOwner(io, userDir, canonical);
    if (owner == ValuesOwner::Other || owner == ValuesOwner::Unreadable) return;
    nameValues(io, userDir, canonical);   // this preset's from here on, parameter list or none yet
    if (io.exists(overridePath(userDir, canonical))) return;   // saved already (a bad file is not migrated over)
    std::string meta, values;
    if (!io.readFile(joinPath_(userDir, GS_PARAM_VALUES_FILE), &values) || values.empty()) return;
    if (!io.readFile(joinPath_(userDir, GS_PARAM_META_FILE), &meta)) return;   // cannot judge yet
    std::string out;
    if (overrideMigrateText(meta, values, canonical, &out) == 0) {
        writeValues(io, userDir, canonical, "");
        return;
    }
    if (!out.empty()) writeOverrides(io, userDir, canonical, out);   // else the values stay where they are
}

// The preset is about to draw, its parameter list just written: .shader_params holds its saved
// values. A bad override file counts as none, so .shader_params is emptied. With no override file,
// the migration, but only of values that are this preset's to migrate: a preset changed by a route
// that wrote no values (the Settings tree's row, a restored backup) finds the previous preset's
// name there, so it gets none, and the previous preset's are never saved into its file.
inline void applyOverrides(ShadeIo& io, const std::string& userDir, const std::string& canonical) {
    const ValuesOwner owner = valuesOwner(io, userDir, canonical);
    std::string values;
    if (io.exists(overridePath(userDir, canonical)) || owner == ValuesOwner::Other ||
        owner == ValuesOwner::Unreadable ||
        !io.readFile(joinPath_(userDir, GS_PARAM_VALUES_FILE), &values) || values.empty()) {
        loadSavedValues(io, userDir, canonical);
        return;
    }
    migrateOverrides(io, userDir, canonical);
}

// Where no launch policy runs (Android: SurfaceFlinger compiles the preset itself), the menu keeps
// .shader_params the current preset's by looking at the preset: once at its start, then whenever
// the preset has changed since it last looked. The menu's own pick has written the values before
// the preset changes, so it finds them named and nothing is written twice.
//
// At the start, values with no name are the current preset's (they are from before the name file).
// customOn (a custom type is on): .shader_param_meta is this preset's, so they can be migrated.
inline void presetAtStart(ShadeIo& io, const std::string& userDir, const std::string& canonical, bool customOn) {
    if (canonical.empty()) return;
    switch (valuesOwner(io, userDir, canonical)) {
        case ValuesOwner::NoName: {
            std::string values;
            if (!io.readFile(joinPath_(userDir, GS_PARAM_VALUES_FILE), &values)) return;   // none yet
            nameValues(io, userDir, canonical);
            break;
        }
        case ValuesOwner::Mine: break;
        case ValuesOwner::Other:
        case ValuesOwner::Unreadable: loadSavedValues(io, userDir, canonical); return;
    }
    if (customOn) migrateOverrides(io, userDir, canonical);
}

// A change seen while running: values that are not named as the new preset's are the previous
// one's, a missing name included, so its own saved ones are put in place. Never a migration.
inline void presetChanged(ShadeIo& io, const std::string& userDir, const std::string& canonical) {
    if (canonical.empty() || valuesOwner(io, userDir, canonical) == ValuesOwner::Mine) return;
    loadSavedValues(io, userDir, canonical);
}

// ---- The launcher: the moments, one compile at a time ------------------------------------------

enum class Moment {
    PresetPicked,   // Nano wrote a new persist.gammaos.shader.custom.preset
    TypeEnabled,    // a custom type was turned on (a deps mismatch is found here)
    Boot,           // Nano started with a custom type on
    TargetChanged,  // the Apply To row: republish, never compile (9.7)
    TypeDisabled,   // the shader is off or built-in: nothing is published for a custom preset
};

class ShadeLauncher {
 public:
    ShadeLauncher(ShadeIo& io, ShadeConfig cfg) : io_(io), cfg_(std::move(cfg)) {}

    // Acts on a moment. customOn: the type that is on is a custom one (gs_type_is_custom).
    void moment(Moment m, bool customOn) {
        if (m == Moment::TypeDisabled || !customOn) {
            pending_ = false;
            gone_ = false;
            if (!running_) clearPublished();
            return;
        }
        if (m == Moment::TargetChanged) {
            republish();
            return;
        }
        // A new preset by any route (the menu's pick removes these itself; the Settings tree's
        // row and a restored backup do not): the previous preset's parameters and target are not
        // this one's, even while its compile still runs and this one waits, or this one fails
        // before shaderc writes its own. The Parameters rows show
        // "Loading parameters..." until the reuse or shaderc writes this preset's, so no slider
        // confirm saves this preset's values from the previous one's list (9.6).
        if (m == Moment::PresetPicked) forgetPresetFiles();
        if (running_) {  // acted on when the compile ends
            pending_ = true;
            return;
        }
        start();
    }

    // The spawned compile ended (the spawner's report, on Nano's loop).
    void ended(const CompileEnd& end) {
        if (!running_) return;
        running_ = false;
        std::string statusText;
        if (end.how == Ended::Exited) io_.readFile(job_.statusPath, &statusText);
        if (!customOn_()) {  // turned off meanwhile
            pending_ = false;
            clearPublished();
            return;
        }
        if (pending_ || currentPreset() != job_.preset) {  // a moment came meanwhile: look again
            pending_ = false;
            start();
            return;
        }
        const Outcome o = interpret(end, statusText);
        writeError(o.errorText);
        if (o.status == GS_STATUS_OK) {
            const std::string key = indexKey(io_, cfg_.cacheDir, job_.preset);
            // The preset's saved values are in .shader_params before its bundle is published
            // (9.6), so the runner adopts the two together.
            if (!key.empty()) applyOverrides(job_.preset);
            if (!key.empty() && publishKey(key)) {
                io_.setProperty(kCompileKey, "ok");
                return;
            }
            writeError("the shader compiler finished without a bundle\n");
            io_.setProperty(kBundleKey, "");
            io_.setProperty(kCompileKey, "compile_fail");
            return;
        }
        io_.setProperty(kBundleKey, "");
        char text[32];
        gs_status_format(o.status, 0, 0, text, sizeof(text));
        io_.setProperty(kCompileKey, text);
    }

    // A preset picked while another one's compile runs waits for its end, and shaderc writes the
    // list and target of the one it compiles as soon as it has parsed it, which can be after the
    // pick removed them: removed again, for as long as the new preset waits.
    void keepListClear() {
        if (running_ && pending_ && currentPreset() != job_.preset) forgetPresetFiles();
    }

    // The last look found no file at the preset's path, and there is one now: the card or games
    // drive it is on was put in, or mounted, after Nano started. Costs one realpath a call, and only
    // while a preset is gone.
    bool presetBack() { return gone_ && !currentPreset().empty(); }

    bool running() const { return running_; }
    const CompileJob& job() const { return job_; }
    // The browser's roots changed (a RetroArch Folder moved): the next compile's list.
    void setRoots(std::vector<std::string> roots) { cfg_.roots = std::move(roots); }
    // Why the last lookup compiled ("" after a reuse), for the log.
    const std::string& lastWhy() const { return lastWhy_; }

 private:
    std::string currentPreset() { return io_.canonical(presetPathOf(io_, io_.getProperty(kPresetKey))); }
    bool customOn_() {
        return gs_type_is_custom(gs_current_type(io_.getProperty("persist.gammaos.shader.enable").c_str(),
                                                 io_.getProperty("persist.gammaos.shader.type").c_str())) != 0;
    }
    std::string userFile(const char* name) const { return joinPath_(cfg_.userDir, name); }

    // A file of GammaShader's that speaks for the preset that is on. When it cannot be written (a
    // full card), what an earlier preset left there is removed rather than taken for this one's.
    void writeOwn(const char* name, const std::string& text) {
        const std::string path = userFile(name);
        std::string there;
        if (io_.writeFile(path, text) || (io_.readFile(path, &there) && there == text)) return;
        io_.removeFile(path);
    }

    void writeError(const std::string& text) {
        if (text.empty()) io_.removeFile(userFile(kErrorFile));
        else writeOwn(kErrorFile, text);
    }

    void clearPublished() {
        io_.setProperty(kBundleKey, "");
        io_.setProperty(kCompileKey, "");
    }

    // The files shaderc (or a reuse) writes for the preset it is given: removed before another
    // writes them, so what is on disk is the preset's that is being looked up or none.
    void forgetPresetFiles() {
        io_.removeFile(userFile(GS_PARAM_META_FILE));
        io_.removeFile(userFile(GS_TARGET_FILE));
    }

    void start() {
        const std::string raw = io_.getProperty(kPresetKey);
        const std::string path = presetPathOf(io_, raw);
        const std::string preset = io_.canonical(path);
        gone_ = preset.empty() && !raw.empty();
        if (preset.empty()) {
            clearPublished();
            writeError(raw.empty() ? std::string() : "the preset is gone: " + (path.empty() ? raw : path) + "\n");
            if (!raw.empty()) io_.setProperty(kCompileKey, "parse_fail");
            return;
        }
        const Lookup l = lookup(io_, cfg_.cacheDir, preset, cfg_.compiler);
        lastWhy_ = l.why;
        if (l.need == Need::Reuse) {
            reuse(l.key, preset);
            return;
        }
        // A bundle that is on and is damaged, or evicted (by a compile an earlier Nano process
        // left running), is taken off: the compile may publish the same key, and a runner that
        // gave up on it looks again only when the value changes.
        gs_target_choice onTarget;
        char onKey[SB_KEY_HEX + 1];
        if (sb_published_parse(io_.getProperty(kBundleKey).c_str(), &onTarget, onKey) &&
            !damagedFile(io_, joinPath_(cfg_.cacheDir, onKey)).empty())
            io_.setProperty(kBundleKey, "");
        job_ = CompileJob();
        job_.binary = cfg_.binary;
        job_.preset = preset;
        job_.cacheDir = cfg_.cacheDir;
        job_.metaPath = userFile(GS_PARAM_META_FILE);
        job_.statusPath = cfg_.statusPath;
        // The roots as they resolve now, not as they did when Nano started: a games drive mounted
        // since, or a folder RetroArch made since, is searched by this compile.
        for (const std::string& r : cfg_.roots) {
            const std::string c = io_.canonical(r);
            if (c.empty() || job_.roots.size() >= linuxsession::kMaxRoots) continue;
            if (std::find(job_.roots.begin(), job_.roots.end(), c) == job_.roots.end()) job_.roots.push_back(c);
        }
        job_.builtinDir = cfg_.builtinDir;
        job_.panelW = cfg_.panelW;
        job_.panelH = cfg_.panelH;
        job_.memoryMb = memoryLimitMb(cfg_.ramBytes);
        if (!job_.statusPath.empty()) io_.removeFile(job_.statusPath);
        // shaderc writes them again for this preset once it is parsed; one that fails first must
        // not leave another preset's there (a preset changed while a compile ran, a type turned
        // on after the preset changed while it was off).
        forgetPresetFiles();
        io_.setProperty(kCompileKey, "compiling");
        running_ = true;
        if (!io_.spawn(job_)) {
            CompileEnd e;
            e.how = Ended::NotStarted;
            ended(e);
        }
    }

    // A cached bundle: what shaderc would have written to GammaShader, then the key.
    void reuse(const std::string& key, const std::string& preset) {
        const std::string dir = joinPath_(cfg_.cacheDir, key);
        std::string meta;
        if (io_.readFile(joinPath_(dir, "param_meta"), &meta)) writeOwn(GS_PARAM_META_FILE, meta);
        else io_.removeFile(userFile(GS_PARAM_META_FILE));  // never another preset's list
        std::string manifest;
        gs_target_resolved own;
        if (io_.readFile(joinPath_(dir, "manifest"), &manifest) && manifestTarget(manifest, &own)) {
            char line[64];
            gs_shader_target_format(own, line, sizeof(line));
            writeOwn(GS_TARGET_FILE, line);
        } else {
            io_.removeFile(userFile(GS_TARGET_FILE));
        }
        applyOverrides(preset);  // the saved values, before the bundle is published (9.6)
        if (publishKey(key)) {
            writeError("");
            io_.setProperty(kCompileKey, "ok");
        } else {
            writeError("the cached bundle has no target\n");
            io_.setProperty(kBundleKey, "");
            io_.setProperty(kCompileKey, "compile_fail");
        }
    }

    // The preset's saved values (9.6), put in .shader_params before its bundle is published, at
    // boot, on a pick and when a custom type is turned on.
    void applyOverrides(const std::string& preset) { shade::applyOverrides(io_, cfg_.userDir, preset); }

    // <effective target>:<key> and target_now, from the bundle's own target. false when the
    // manifest cannot say it.
    bool publishKey(const std::string& key) {
        std::string manifest;
        gs_target_resolved own;
        if (!io_.readFile(joinPath_(joinPath_(cfg_.cacheDir, key), "manifest"), &manifest) || !manifestTarget(manifest, &own))
            return false;
        const gs_target_resolved eff = effectiveTarget(io_.getProperty(kMenuTargetKey), own);
        char value[96];
        if (sb_published_format(eff.target, key.c_str(), value, sizeof(value)) < 0) return false;
        io_.setProperty(kBundleKey, value);
        io_.setProperty(kTargetNowKey, gs_target_name(eff.target));
        return true;
    }

    // Apply To: the published key again, with the new effective target. Nothing when none is
    // published (a compile that ends publishes with the target as it is then). A bundle that is no
    // longer there to publish is looked up again, so the choice is not lost without a word.
    void republish() {
        gs_target_choice t;
        char key[SB_KEY_HEX + 1];
        const std::string cur = io_.getProperty(kBundleKey);
        if (!sb_published_parse(cur.c_str(), &t, key)) return;
        if (!publishKey(key) && !running_) start();
    }

    ShadeIo& io_;
    ShadeConfig cfg_;
    CompileJob job_;
    bool running_ = false;
    bool pending_ = false;
    bool gone_ = false;  // the preset that is on was not there at the last look
    std::string lastWhy_;
};

// ---- The driver: the moments by observation (W40-D6c) -------------------------------------------

// The four keys a moment is read from. Nano has more than one writer of them (the Global Shaders
// rows, the Control Center, the Quick Menu's shader toggle, the settings tree, the in-game hotkey),
// and the overlay and the home are separate processes, so the moments are found by comparing two
// readings rather than by asking each writer to report one.
struct ShadeKeys {
    std::string enable;  // persist.gammaos.shader.enable
    std::string type;    // persist.gammaos.shader.type
    std::string preset;  // kPresetKey
    std::string target;  // kMenuTargetKey
    bool operator==(const ShadeKeys& o) const {
        return enable == o.enable && type == o.type && preset == o.preset && target == o.target;
    }
};

inline ShadeKeys readKeys(ShadeIo& io) {
    ShadeKeys k;
    k.enable = io.getProperty("persist.gammaos.shader.enable");
    k.type = io.getProperty("persist.gammaos.shader.type");
    k.preset = io.getProperty(kPresetKey);
    k.target = io.getProperty(kMenuTargetKey);
    return k;
}

inline gs_type keysType_(const ShadeKeys& k) { return gs_current_type(k.enable.c_str(), k.type.c_str()); }
inline bool keysCustomOn(const ShadeKeys& k) { return gs_type_is_custom(keysType_(k)) != 0; }

// The moment between two readings; before null: the first reading (the process started). false
// when nothing a compile depends on changed. One moment covers a reading where several keys
// changed: a new preset (whose target Nano clears at the same time) looks the bundle up and
// publishes with the target as it is then, so it covers a target change too.
//   first reading    custom on: Boot; off: TypeDisabled (clears a key an earlier Nano published)
//   on -> off        TypeDisabled
//   off -> on        TypeEnabled, and from one custom type to another (each takes its own preset
//                    extension, so the lookup is made again)
//   the preset       PresetPicked
//   the target alone TargetChanged
inline bool momentBetween(const ShadeKeys* before, const ShadeKeys& now, Moment* out) {
    const bool on = keysCustomOn(now);
    if (before == nullptr) {
        *out = on ? Moment::Boot : Moment::TypeDisabled;
        return true;
    }
    const bool wasOn = keysCustomOn(*before);
    if (!on) {
        if (!wasOn) return false;
        *out = Moment::TypeDisabled;
        return true;
    }
    if (!wasOn || keysType_(*before) != keysType_(now)) {
        *out = Moment::TypeEnabled;
        return true;
    }
    if (before->preset != now.preset) {
        *out = Moment::PresetPicked;
        return true;
    }
    if (before->target != now.target) {
        *out = Moment::TargetChanged;
        return true;
    }
    return false;
}

// What Nano's Custom Shader row shows from the launcher: the compile status while it is not ok,
// and with a failure the first line of .shader_error (slang design 10). "" status: no compile
// status (Nano then shows the runner's, sys.gammaos.shader.status).
struct ShadeShown {
    std::string compile;    // kCompileKey's value
    std::string errorLine;  // .shader_error's first line, at most kErrorLineMax bytes
    bool operator==(const ShadeShown& o) const { return compile == o.compile && errorLine == o.errorLine; }
};

constexpr size_t kErrorLineMax = 120;

inline std::string firstLine(const std::string& text, size_t max) {
    size_t n = text.find('\n');
    if (n == std::string::npos) n = text.size();
    std::string line = text.substr(0, n);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    if (line.size() > max) {
        line.resize(max);
        // A UTF-8 character the cut left incomplete goes too.
        size_t k = line.size();
        while (k > 0 && (static_cast<unsigned char>(line[k - 1]) & 0xC0) == 0x80) k--;
        if (k > 0) {
            const unsigned char lead = static_cast<unsigned char>(line[k - 1]);
            const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
            if (line.size() - (k - 1) < need) line.resize(k - 1);
        }
    }
    return line;
}

// Drives a ShadeLauncher from readings of the keys: Nano calls tick() at a low rate (Linux: every
// 500 ms, off Nano's render loop) from one process at a time. Single-threaded: tick() and shown()
// are called from the same thread.
class ShadeDriver {
 public:
    ShadeDriver(ShadeIo& io, ShadeConfig cfg) : io_(io), userDir_(cfg.userDir), launcher_(io, std::move(cfg)) {}

    // Acts on what changed since the last reading, then on a compile that ended. In that order a
    // preset picked in the tick that collects an end is looked up once: the other way round its
    // compile started from the end, and the pick then had it compiled again when it failed. true
    // when what Nano shows (shown()) changed.
    bool tick() {
        CompileEnd end;
        const bool ended = launcher_.running() && io_.pollEnd(&end);
        const ShadeKeys now = readKeys(io_);
        const bool on = keysCustomOn(now);
        Moment m;
        bool act = momentBetween(have_ ? &last_ : nullptr, now, &m);
        // A pick that changed no key, or only the target: still a preset picked (picked()).
        if (picked_ && on && (!act || m == Moment::TargetChanged)) {
            m = Moment::PresetPicked;
            act = true;
        }
        picked_ = false;
        if (!act && on && launcher_.presetBack()) {
            m = Moment::Boot;
            act = true;
        }
        if (act) launcher_.moment(m, on);
        if (ended) {
            launcher_.ended(end);
            ends_++;
        }
        launcher_.keepListClear();
        last_ = now;
        have_ = true;
        ShadeShown s;
        s.compile = io_.getProperty(kCompileKey);
        const gs_status st = gs_status_parse(s.compile.c_str());
        if (!s.compile.empty() && gs_status_is_failure(st)) {
            std::string text;
            if (io_.readFile(joinPath_(userDir_, kErrorFile), &text)) s.errorLine = firstLine(text, kErrorLineMax);
        }
        if (s == shown_) return false;
        shown_ = s;
        return true;
    }

    // Nano's menu picked a preset or chose a custom type, and removed .shader_param_meta for the
    // launcher to write again. The keys may read as before (the same preset or type again), which
    // is no moment by momentBetween, and the Parameters rows would stay gone: the next tick looks
    // the bundle up as for a preset picked, whatever the keys say.
    void picked() { picked_ = true; }
    void setRoots(std::vector<std::string> roots) { launcher_.setRoots(std::move(roots)); }

    const ShadeShown& shown() const { return shown_; }
    // Compiles that ended so far: Nano looks for the new preset's parameters again after one.
    unsigned long ends() const { return ends_; }
    ShadeLauncher& launcher() { return launcher_; }

 private:
    ShadeIo& io_;
    std::string userDir_;
    ShadeLauncher launcher_;
    ShadeKeys last_;
    bool have_ = false;
    bool picked_ = false;
    ShadeShown shown_;
    unsigned long ends_ = 0;
};

}  // namespace shade
}  // namespace thimsy

#endif  // THIMSY_SHADE_COMPILE_H
