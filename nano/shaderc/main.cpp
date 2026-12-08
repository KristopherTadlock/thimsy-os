// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// thimsy-shaderc: one RetroArch preset (.slangp or .glslp) to one cached format-2 bundle
// (docs/linux/slang-global-shaders.md 4.2):
//
//   thimsy-shaderc --preset <path> --cache <dir> --meta <GammaShader>/.shader_param_meta
//                  [--status <file>] [--root <dir>]... [--builtin-dir <dir>] [--panel <w>x<h>]
//                  [--max-mem <MB>] [--sksl] [--spirv] [--dry-run] [--version]
//   or --preset-from-property in place of --preset (the Android init service, which reads
//   persist.gammaos.shader.custom.preset itself)
//
// Exit status: 0 ok, 1 parse_fail, 2 compile_fail, 64 usage. The status file (4.11) says the same,
// with the messages; without --status it goes to stderr. Who runs it, as which user, with which
// limits, is the launch policy's (ShadeCompile.h and the session's request on Linux, SHADER-CUSTOM):
// shaderc only refuses its own work past --max-mem. What differs between the builds is in
// Platform.h, cut at link time.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "Cache.h"
#include "Compiler.h"
#include "Platform.h"
#include "Version.h"

using namespace thimsy::shaderc;

namespace {

// The preset browser's roots (nano/NanoMenuPS3Menu.cpp kShaderRoots, 4.3). On Linux they resolve
// through the path links; the launcher adds RetroArch's own shader folder (OA-75 Q7) and a moved
// RetroArch config folder with --root. There is no default --builtin-dir: thimsy_builtin is
// refused unless the caller names the image's built-in folder (11.1).
const char* const kDefaultRoots[] = {
    "/data/media/0/GammaShader",
    "/data/data/com.retroarch.aarch64/shaders",
    "/data/media/0/RetroArch/config",
};

const size_t kMaxSourceBytes = 64u << 20;  // a single source or LUT file

int usage(const char* why) {
    fprintf(stderr,
            "thimsy-shaderc: %s\n"
            "usage: thimsy-shaderc --preset <path> --cache <dir> --meta <file> [--status <file>] [--root <dir>]...\n"
            "                      [--builtin-dir <dir>] [--panel <w>x<h>] [--max-mem <MB>] [--sksl] [--spirv]\n"
            "                      [--dry-run] [--version]\n",
            why);
    return 64;
}

}  // namespace

int main(int argc, char** argv) {
    CompileOptions o;
    std::string statusPath;
    bool fromProperty = false;
    long maxMemMb = 0;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto value = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                usage((std::string(name) + " needs a value").c_str());
                exit(64);
            }
            return argv[++i];
        };
        if (a == "--preset") o.preset = value("--preset");
        else if (a == "--preset-from-property") fromProperty = true;
        else if (a == "--cache") o.cache = value("--cache");
        else if (a == "--meta") o.meta = value("--meta");
        else if (a == "--status") statusPath = value("--status");
        else if (a == "--root") o.roots.push_back(value("--root"));
        else if (a == "--builtin-dir") o.builtinDir = value("--builtin-dir");
        else if (a == "--panel") {
            const std::string v = value("--panel");
            int w = 0, h = 0;
            if (sscanf(v.c_str(), "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0) return usage("--panel takes <w>x<h>");
            o.env.panelWidth = w;
            o.env.panelHeight = h;
        } else if (a == "--max-mem") {
            maxMemMb = strtol(value("--max-mem").c_str(), nullptr, 10);
            if (maxMemMb <= 0) return usage("--max-mem takes a size in MB");
        } else if (a == "--sksl") o.sksl = true;
        else if (a == "--spirv") o.spirv = true;
        else if (a == "--dry-run") o.dryRun = true;
        else if (a == "--version") {
            printf("%s\n", compilerLine().c_str());
            return 0;
        } else return usage(("unknown option " + a).c_str());
    }
    if (fromProperty && !platform::presetFromProperty(&o.preset)) return usage("--preset-from-property is for the Android service");
    o.preset = platform::mapStoragePath(o.preset);
    if (o.preset.empty()) return usage("no preset");
    if (o.cache.empty() && !o.dryRun) return usage("no --cache");
    if (o.roots.empty())
        for (const char* r : kDefaultRoots) o.roots.push_back(r);
    platform::limitMemory(maxMemMb);

    DiskFs fs(kMaxSourceBytes);
    CompileOutcome out;
    {
        SlangBackend slang;
        out = compilePreset(fs, slang, o);
    }
    const std::string status = statusFileText(out);
    if (o.dryRun) {
        // One line for the corpus list (12.2): the result, then whether every pass has ES 1.00.
        printf("%s\tes100=%d\t%s\n", status.substr(0, status.find('\n')).c_str(), out.everyPassEs100 ? 1 : 0,
               out.messages.empty() ? "" : out.messages[0].c_str());
    }
    if (!statusPath.empty()) {
        try {
            writeFileAtomic(statusPath, status);
        } catch (const std::exception& e) {
            fprintf(stderr, "thimsy-shaderc: %s\n", e.what());
        }
    } else if (out.status != GS_STATUS_OK || !out.messages.empty()) {
        fputs(status.c_str(), stderr);
    }
    switch (out.status) {
        case GS_STATUS_OK: return 0;
        case GS_STATUS_PARSE_FAIL: return 1;
        default: return 2;
    }
}
