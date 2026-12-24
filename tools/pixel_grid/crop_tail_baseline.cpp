// Baseline: the measured fit on frames whose native count is cropped (same frame extent, fewer native pixels).
namespace android::renderengine::skia::pixelgrid {
namespace {
TEST(CropBaseline, Run) {
    struct Case { const char* name; int w, h; Scale m; };
    const Case cases[] = {
        {"NES 256x240 nearest", 256, 240, Scale::Nearest}, {"NES 256x240 bilinear", 256, 240, Scale::Bilinear},
        {"SNES 256x224 bilinear", 256, 224, Scale::Bilinear}, {"PS1 320x240 bilinear", 320, 240, Scale::Bilinear},
        {"PS2 512x448 bilinear", 512, 448, Scale::Bilinear}, {"PS2 640x448 sharp", 640, 448, Scale::Sharp},
    };
    for (const Case& c : cases) {
        for (int axis = 0; axis < 2; axis++) {
            std::printf("%-24s crop %s:", c.name, axis ? "height" : "width ");
            for (int C : {0, 8, 16, 32, 64}) {
                const int nw = c.w - (axis ? 0 : C), nh = c.h - (axis ? C : 0);
                if (nw < 64 || nh < 64) { std::printf("  C=%2d n/a                  ", C); continue; }
                Game g = game(nw, nh, c.m);
                PixelGridTracker t;
                const int used = runUntilLocked(t, g, 40, 30, !axis, axis != 0);
                const AxisLock& L = axis ? t.vertical() : t.horizontal();
                const int want = axis ? nh : nw;
                if (!L.locked) { std::printf("  C=%2d unlocked(%2d fr)      ", C, used - 1); continue; }
                std::printf("  C=%2d n=%d%s %2dfr s=%.4f ", C, L.grid.n, L.grid.n == want ? " ok " : " BAD", used, L.grid.s);
            }
            std::printf("\n");
        }
    }
}
} // namespace
} // namespace android::renderengine::skia::pixelgrid
#undef main
int main() {
    for (const auto& t : ::testing::registry())
        if (std::string(t.name).find("CropBaseline") != std::string::npos) t.body();
    return 0;
}
