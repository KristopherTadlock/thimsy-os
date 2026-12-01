// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Android's own crop projection held to tests/fixtures/crop_cases.txt (make check-android-crop).
// The Makefile extracts frameworks/native/libs/renderengine/include/renderengine/ThimsySurfaceFilter.h
// from patches/thimsy/0001-thimsy.patch (it is header-only and needs only the standard library and
// android-base/properties.h, stubbed in tests/android_stub/) and compiles this file against it, so
// gammaCropProjection itself, not a transcription, must give each "proj ... android" row. The
// "output" rows are question Q2's rule, which Android does not have yet; the "unif" rows need
// ThimsySurfaceScaler (Skia), so core_test.c checks those against libthimsy-shade's port only.
//
// Written, not yet compiled (OA-36). THIMSY_SHADE_FIXTURES names the fixtures folder.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <renderengine/ThimsySurfaceFilter.h>

using android::renderengine::GammaCrop;
using android::renderengine::gammaCropProjection;

namespace {

int gTests = 0;
int gFailed = 0;

void check(bool ok, int line, const std::string& what) {
    ++gTests;
    if (ok) return;
    ++gFailed;
    std::fprintf(stderr, "FAIL crop_cases.txt:%d: %s\n", line, what.c_str());
}

bool near(float a, float b) { return std::fabs(a - b) <= 1e-3f * (1.0f + std::fabs(b)); }

}  // namespace

int main() {
    const char* dir = std::getenv("THIMSY_SHADE_FIXTURES");
    const std::string path = std::string(dir && *dir ? dir : "tests/fixtures") + "/crop_cases.txt";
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
        std::string kind, crop, size;
        if (!(s >> kind) || kind[0] == '#' || kind != "proj") continue;
        s >> crop >> size;
        if (size != "android") continue;
        float pw, ph, dw, dh;
        std::string arrow;
        s >> pw >> ph >> dw >> dh >> arrow;
        const auto p = gammaCropProjection(crop == "8x7" ? GammaCrop::k8x7 : GammaCrop::k4x3, pw, ph, dw, dh);
        std::string first;
        s >> first;
        ++rows;
        if (first == "none") {
            check(!p, n, "Android projects what the table says it does not");
            continue;
        }
        std::vector<float> want{std::strtof(first.c_str(), nullptr)};
        float v;
        while (s >> v) want.push_back(v);
        check(p.has_value() && want.size() == 6, n, "Android gives no projection, or the row is malformed");
        if (!p || want.size() != 6) continue;
        const float got[6] = {p->gameX, p->gameY, p->gameW, p->gameH, p->width, p->height};
        for (int i = 0; i < 6; ++i)
            check(near(got[i], want[i]), n,
                  "field " + std::to_string(i) + " is " + std::to_string(got[i]) + ", not " + std::to_string(want[i]));
    }
    check(rows >= 8, 0, "fewer than 8 android proj rows");
    std::printf("android_crop_test: %d checks, %d failed\n", gTests, gFailed);
    return gFailed ? 1 : 0;
}
