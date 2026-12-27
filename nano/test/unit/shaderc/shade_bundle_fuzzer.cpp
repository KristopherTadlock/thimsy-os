// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// libFuzzer target for the readers of nano/shade/ShadeBundle.h and the shared model's file readers
// (docs/linux/slang-global-shaders.md 12.3): the manifest parser (both formats), the deps file, the
// file list, the published sys.thimsy.shader.bundle value, .shader_target and .shader_param_meta.
// They read files from storage inside games and SurfaceFlinger, so a crash there is the worst
// failure. A parse that succeeds must also write back to text that parses to the same result.
//
// The long run is make fuzz in nano/shaderc, by hand: SL1 is done when it has run for an hour clean.
// What runs with every make check is ShadeBundle_test.cpp's ReadersSurviveDamagedText, which calls
// this function with a few thousand damaged copies of real files.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "shade/ShadeBundle.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const char* text = reinterpret_cast<const char*>(data);
    static std::vector<sb_param> params(SB_MAX_PARAMS);
    static std::vector<sb_bind> binds(SB_MAX_BINDS);
    static std::unique_ptr<sb_manifest> m(new sb_manifest);
    sb_manifest_init(m.get(), params.data(), SB_MAX_PARAMS, binds.data(), SB_MAX_BINDS);
    char err[256];
    if (sb_manifest_parse(text, size, m.get(), err, sizeof(err)) == SB_PARSE_OK) {
        std::vector<char> out(sb_manifest_write(m.get(), nullptr, 0) + 1);
        sb_manifest_write(m.get(), out.data(), out.size());
        static std::vector<sb_param> p2(SB_MAX_PARAMS);
        static std::vector<sb_bind> b2(SB_MAX_BINDS);
        static std::unique_ptr<sb_manifest> again(new sb_manifest);
        sb_manifest_init(again.get(), p2.data(), SB_MAX_PARAMS, b2.data(), SB_MAX_BINDS);
        if (sb_manifest_parse(out.data(), out.size() - 1, again.get(), err, sizeof(err)) != SB_PARSE_OK) abort();
        std::vector<char> out2(sb_manifest_write(again.get(), nullptr, 0) + 1);
        sb_manifest_write(again.get(), out2.data(), out2.size());
        if (out != out2) abort();
    }

    size_t pos = 0;
    int bad = 0;
    sb_dep d;
    while (sb_dep_next(text, size, &pos, &d, &bad)) {
    }
    sb_files_ok(text, size, [](void*, const char*, long long) { return 1; }, nullptr);

    const std::string s(text, size);  // NUL-terminated copy for the string readers
    gs_target_choice t;
    char key[SB_KEY_HEX + 1];
    sb_published_parse(s.c_str(), &t, key);
    gs_target_resolved r;
    gs_shader_target_parse(text, size, &r);
    size_t lpos = 0;
    while (lpos < size) {
        size_t e = lpos;
        while (e < size && text[e] != '\n') e++;
        gs_param_meta meta;
        gs_param_meta_parse(text + lpos, e - lpos, &meta);
        lpos = e + 1;
    }
    return 0;
}
