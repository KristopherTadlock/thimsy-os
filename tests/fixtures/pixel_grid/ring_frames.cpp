// Writes 720x720 RGBA captures of emulators that draw Thimsy's border ring into the current folder, for
// grid_replay's synth (tests/unit/test_thimsy_pixel_grid.py). border_grid_body.cpp is
// ThimsyBorderGrid_test.cpp with its tests turned into unused functions: only its generator is used, on
// pictures whose behaviour those tests check.
#include "border_grid_body.cpp"

#include <fstream>

namespace android::renderengine::skia::pixelgrid {
namespace {

void write(const std::string& name, const Image& image) {
    std::ofstream(name, std::ios::binary)
            .write(reinterpret_cast<const char*>(image.px.data()),
                   static_cast<std::streamsize>(image.px.size()));
}

void write(const std::string& name, const std::vector<Image>& images) {
    for (size_t i = 0; i < images.size(); i++) write(name + std::to_string(i) + ".rgba", images[i]);
}

TEST(RingFrames, Write) {
    // border=same-size: the emulator scaled the picture itself (TheRingsLinesAreNoEdgesToTheDetector).
    std::vector<Image> same;
    for (uint32_t i = 0; i < 4; i++) {
        const Image a = art(480, 270, 500 + i);
        Image f(640, 360);
        for (int y = 0; y < f.h; y++) {
            for (int x = 0; x < f.w; x++) std::memcpy(f.at(x, y), a.at(x * 3 / 4, y * 3 / 4), 3);
        }
        same.push_back(shot(f, {40, 180, 640, 360}));
    }
    write("same", same);
    // border=detail: a PS2 game (TheDetectorsLockTakesTheRingsGrid).
    write("detail", shotsOf(512, 448, {0, 90, 720, 540}, 180));
    // border=held, then the shader switched off (AVanishedRingGivesTheDetectorBack).
    Placed bare{40, 120, 640, 480};
    bare.ring = false;
    write("held", shotsOf(256, 224, {0, 90, 720, 540}, 90));
    write("bare", shotsOf(320, 240, bare, 95));
    // A doubled picture in a frame of the viewport's size, border=held (720x544 in
    // AMessageAtOneScreenPixelAPixelKeepsTheGrid), then one of the frame's own detail.
    const Placed bars{0, 88, 720, 544};
    std::vector<Image> doubled;
    for (uint32_t i = 0; i < 4; i++) {
        doubled.push_back(shot(enlarged(art(360, 272, 450 + i), 720, 544, 2, 0, 2, 0), bars));
    }
    write("doubled", doubled);
    write("full", shotsOf(720, 544, bars, 470));
}

}  // namespace
}  // namespace android::renderengine::skia::pixelgrid
