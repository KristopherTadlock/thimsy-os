// The thimsy-border shaders' encoder (border_encoder.inc: format 5's GLSL, only `out vec4` written
// `vec4&`, compiled as C++ in 32-bit floats) against ThimsyGridBorder's tgb_encode_digit, for every
// ring pixel of many frame and viewport sizes, the window-edge rings and quarter turns included
// (tests/unit/test_thimsy_pixel_grid.py).
#include "ThimsyGridBorder.h"

#include <cmath>
#include <cstdio>
#include <initializer_list>

struct vec2 {
    float x, y;
    vec2(float a = 0, float b = 0) : x(a), y(b) {}
};
struct vec4 {
    float x, y, z, w;
    vec4(float a = 0, float b = 0, float c = 0, float d = 0) : x(a), y(b), z(c), w(d) {}
};
static inline float floor(float v) { return std::floor(v); }
#include "border_encoder.inc"

static int encodeDigit(int fw, int fh, int vw, int vh, int edge, int i, int len, int inset = 0) {
    return tgb_encode_digit(fw, fh, vw, vh, edge, i, len, inset);
}

int main() {
    long pixels = 0, bad = 0, combos = 0;
    const int frames[][2] = {{256, 240}, {320, 224}, {160, 144}, {224, 144}, {160, 152}, {640, 480}, {512, 448},
                             {1280, 1056}, {480, 272}, {256, 192}, {4095, 4095}, {1, 1}, {384, 224}, {16383, 16383},
                             {7680, 6336}, {15360, 8640}};
    const int views[][2] = {{720, 593}, {720, 540}, {584, 480}, {720, 720}, {640, 720}, {160, 144}, {720, 463},
                            {720, 684}, {1920, 1080}, {2560, 1440}, {41, 41}, {4095, 4095}, {512, 448},
                            {3840, 2160}, {7680, 4320}, {15360, 8640}, {16383, 16383}, {47, 47}};
    for (auto& fr : frames) for (auto& vw : views) {
        combos++;
        const int W = vw[0], H = vw[1];
        for (int y = 0; y < H; y++) {
            const bool edgeRow = y == 0 || y == H - 1;
            for (int x = 0; x < W; x += edgeRow ? 1 : (W - 1 > 0 ? W - 1 : 1)) {
                vec4 c;
                // Window position well inside the window: the viewport's own ring.
                const bool ring = tb_ring(vec2(float(x), float(y)), vec2(float(W), float(H)),
                                          vec2(float(fr[0]), float(fr[1])), vec2(100.5f, 100.5f), false, c);
                int want;
                if (edgeRow) want = encodeDigit(fr[0], fr[1], W, H, y == 0 ? 0 : 1, x, W);
                else want = encodeDigit(fr[0], fr[1], W, H, x == 0 ? 2 : 3, y - 1, H - 2);
                const int got = ring ? static_cast<int>(std::lround(c.x * 255.0f)) - 1 : -1;
                const bool colourOk = ring && std::lround(c.y * 255.0f) == 0 && std::lround(c.z * 255.0f) == 1;
                pixels++;
                if (got != want || !colourOk) {
                    if (bad < 10) std::printf("frame %dx%d view %dx%d at %d,%d: shader %d, reference %d\n", fr[0], fr[1], W, H, x, y, got, want);
                    bad++;
                }
                if (W == 1) break;
            }
        }
        // An inner pixel isn't on the ring.
        if (W > 2 && H > 2) {
            vec4 c;
            if (tb_ring(vec2(1, 1), vec2(float(W), float(H)), vec2(float(fr[0]), float(fr[1])), vec2(100.5f, 100.5f), false, c)) { bad++; std::printf("inner pixel on the ring\n"); }
        }
    }
    // The window's first row and column inside a viewport that runs past them: every inset side.
    long insetPixels = 0;
    for (auto& fr : frames) {
        const int W = 1440, H = 1080;
        for (int inset : {1, 7, 299, 539}) {
            for (int x = 1; x < W - 1; x++) {
                // Window row 0 at viewport row `inset` (its top off the screen) and at H-1-inset
                // (GL: the bottom off the screen).
                for (int side = 0; side < 2; side++) {
                    const int y = side == 0 ? inset : H - 1 - inset;
                    vec4 c;
                    const bool ring = tb_ring(vec2(float(x), float(y)), vec2(float(W), float(H)),
                                              vec2(float(fr[0]), float(fr[1])), vec2(float(x) + 0.5f + 50.0f, 0.5f), false, c);
                    const int want = encodeDigit(fr[0], fr[1], W, H, side, x, W, inset);
                    const int got = ring ? static_cast<int>(std::lround(c.x * 255.0f)) - 1 : -1;
                    insetPixels++;
                    if (got != want) { if (bad < 10) std::printf("inset row %d side %d x %d: %d vs %d\n", inset, side, x, got, want); bad++; }
                }
            }
            for (int y = 2; y < H - 2; y++) {
                for (int side = 0; side < 2; side++) {
                    const int x = side == 0 ? inset : W - 1 - inset;
                    vec4 c;
                    const bool ring = tb_ring(vec2(float(x), float(y)), vec2(float(W), float(H)),
                                              vec2(float(fr[0]), float(fr[1])), vec2(0.5f, float(y) + 50.5f), false, c);
                    const int want = encodeDigit(fr[0], fr[1], W, H, 2 + side, y - 1, H - 2, inset);
                    const int got = ring ? static_cast<int>(std::lround(c.x * 255.0f)) - 1 : -1;
                    insetPixels++;
                    if (got != want) { if (bad < 10) std::printf("inset column %d side %d y %d: %d vs %d\n", inset, side, y, got, want); bad++; }
                }
            }
        }
    }
    // Turned a quarter (RetroArch's rotation): the window's first column runs along a viewport row and
    // its first row along a viewport column. They stand in for the edge they run along, and on the
    // viewport's own ring they change nothing.
    long turnedPixels = 0;
    for (auto& fr : frames) {
        const int W = 1440, H = 1080;
        for (int inset : {1, 299}) {
            for (int x = 1; x < W - 1; x++) for (int side = 0; side < 2; side++) {
                const int y = side == 0 ? inset : H - 1 - inset;
                vec4 c;
                const bool ring = tb_ring(vec2(float(x), float(y)), vec2(float(W), float(H)),
                                          vec2(float(fr[0]), float(fr[1])), vec2(0.5f, float(x) + 50.5f), true, c);
                const int want = encodeDigit(fr[0], fr[1], W, H, side, x, W, inset);
                const int got = ring ? static_cast<int>(std::lround(c.x * 255.0f)) - 1 : -1;
                turnedPixels++;
                if (got != want) { if (bad < 10) std::printf("turned row %d side %d x %d: %d vs %d\n", inset, side, x, got, want); bad++; }
            }
            for (int y = 2; y < H - 2; y++) for (int side = 0; side < 2; side++) {
                const int x = side == 0 ? inset : W - 1 - inset;
                vec4 c;
                const bool ring = tb_ring(vec2(float(x), float(y)), vec2(float(W), float(H)),
                                          vec2(float(fr[0]), float(fr[1])), vec2(float(y) + 50.5f, 0.5f), true, c);
                const int want = encodeDigit(fr[0], fr[1], W, H, 2 + side, y - 1, H - 2, inset);
                const int got = ring ? static_cast<int>(std::lround(c.x * 255.0f)) - 1 : -1;
                turnedPixels++;
                if (got != want) { if (bad < 10) std::printf("turned column %d side %d y %d: %d vs %d\n", inset, side, y, got, want); bad++; }
            }
        }
        // The window's first row on the viewport's own left or right column (Blades of Steel in GL):
        // that column's ring, unchanged, and the window's first column on the top or bottom row.
        for (int y = 1; y < H - 1; y++) for (int side = 0; side < 2; side++) {
            const int x = side == 0 ? 0 : W - 1;
            vec4 c;
            const bool ring = tb_ring(vec2(float(x), float(y)), vec2(float(W), float(H)),
                                      vec2(float(fr[0]), float(fr[1])), vec2(float(y) + 0.5f, 0.5f), true, c);
            const int want = encodeDigit(fr[0], fr[1], W, H, 2 + side, y - 1, H - 2);
            const int got = ring ? static_cast<int>(std::lround(c.x * 255.0f)) - 1 : -1;
            turnedPixels++;
            if (got != want) { if (bad < 10) std::printf("turned own column side %d y %d: %d vs %d\n", side, y, got, want); bad++; }
        }
        for (int x = 0; x < W; x++) for (int side = 0; side < 2; side++) {
            const int y = side == 0 ? 0 : H - 1;
            vec4 c;
            const bool ring = tb_ring(vec2(float(x), float(y)), vec2(float(W), float(H)),
                                      vec2(float(fr[0]), float(fr[1])), vec2(0.5f, float(x) + 0.5f), true, c);
            const int want = encodeDigit(fr[0], fr[1], W, H, side, x, W);
            const int got = ring ? static_cast<int>(std::lround(c.x * 255.0f)) - 1 : -1;
            turnedPixels++;
            if (got != want) { if (bad < 10) std::printf("turned own row side %d x %d: %d vs %d\n", side, x, got, want); bad++; }
        }
    }
    insetPixels += turnedPixels;
    pixels += insetPixels;
    std::printf("%ld combos, %ld ring pixels compared (%ld inset, %ld turned), %ld differ\n", combos, pixels, insetPixels, turnedPixels, bad);
    return bad ? 1 : 0;
}
