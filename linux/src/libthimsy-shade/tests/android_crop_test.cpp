// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Android's own crop factors held to tests/fixtures/crop_scale_cases.txt (make check-crop). The
// Makefile extracts frameworks/native/libs/renderengine/include/renderengine/ThimsySurfaceFilter.h
// and the ThimsyShaderTarget.h it includes from the Thimsy patch series (patches/thimsy/series; header-only; they
// need only the standard library and android-base/properties.h, stubbed in tests/android_stub/) and
// compiles this file against them, so gammaCropScale itself, not a transcription, must give each
// row. The shared nano/shade pg_crop_scale, which the pixel grid's planning uses on Linux
// (libthimsy-shade's grid.c), must give each row too, and the same floats as Android's function.
// nano-144 replaced gammaCropProjection with gammaCropScale; this test followed it (CU-GRID-4).
//
// Written, not yet compiled (OA-36). THIMSY_SHADE_FIXTURES names the fixtures folder.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <renderengine/ThimsySurfaceFilter.h>

#include "PixelGrid.h"

using android::renderengine::GammaCrop;
using android::renderengine::gammaCropScale;

namespace {

int gTests = 0;
int gFailed = 0;

void check(bool ok, int line, const std::string& what) {
    ++gTests;
    if (ok) return;
    ++gFailed;
    std::fprintf(stderr, "FAIL crop_scale_cases.txt:%d: %s\n", line, what.c_str());
}

bool near(float a, float b) { return std::fabs(a - b) <= 1e-6f * (1.0f + std::fabs(b)); }

bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }

}  // namespace

int main() {
    const char* dir = std::getenv("THIMSY_SHADE_FIXTURES");
    const std::string path = std::string(dir && *dir ? dir : "tests/fixtures") + "/crop_scale_cases.txt";
    std::ifstream in(path);
    if (!in) {
        std::fprintf(stderr, "android_crop_test: cannot read %s\n", path.c_str());
        return 1;
    }
    std::string line;
    int n = 0;
    int rows = 0;
    while (std::getline(in, line)) {
        ++n;
        std::istringstream s(line);
        std::string kind, crop, arrow, first;
        float dw = 0.f, dh = 0.f;
        if (!(s >> kind) || kind[0] == '#' || kind != "scale") continue;
        s >> crop >> dw >> dh >> arrow >> first;
        ++rows;
        const GammaCrop gc = crop == "8x7" ? GammaCrop::k8x7 : crop == "none" ? GammaCrop::kNone : GammaCrop::k4x3;
        const pg_crop pc = crop == "8x7" ? PG_CROP_8X7 : crop == "none" ? PG_CROP_NONE : PG_CROP_4X3;
        const auto a = gammaCropScale(gc, dw, dh);
        float sx = 0.f, sy = 0.f;
        const bool ok = pg_crop_scale(pc, dw, dh, &sx, &sy) != 0;
        check(a.has_value() == ok, n, "pg_crop_scale and Android disagree on whether there are factors");
        if (first == "none") {
            check(!a.has_value(), n, "Android gives factors where the table says none");
            check(!ok, n, "pg_crop_scale gives factors where the table says none");
            continue;
        }
        float want_y = 0.f;
        s >> want_y;
        const float want_x = std::strtof(first.c_str(), nullptr);
        check(a.has_value(), n, "Android gives no factors");
        if (!a) continue;
        check(near(a->sx, want_x) || std::fabs(a->sx - want_x) <= 1e-6f, n,
              "Android's sx is " + std::to_string(a->sx) + ", not " + std::to_string(want_x));
        check(near(a->sy, want_y) || std::fabs(a->sy - want_y) <= 1e-6f, n,
              "Android's sy is " + std::to_string(a->sy) + ", not " + std::to_string(want_y));
        check(ok && sameBits(sx, a->sx) && sameBits(sy, a->sy), n,
              "pg_crop_scale gives " + std::to_string(sx) + " " + std::to_string(sy) + ", not Android's floats");
    }
    check(rows >= 8, 0, "fewer than 8 scale rows");
    std::printf("android_crop_test: %d checks, %d failed\n", gTests, gFailed);
    return gFailed ? 1 : 0;
}
