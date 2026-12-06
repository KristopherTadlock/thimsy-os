// Dumps test frames and ThimsyPixelGrid's C++ reference for Passes A, B and C into the current
// folder, for verify_sksl.py (tests/unit/test_thimsy_pixel_grid.py). pixel_grid_body.cpp is
// ThimsyPixelGrid_test.cpp with its tests turned into unused functions: only its generator is used.
#include "pixel_grid_body.cpp"
#include <fstream>
namespace android::renderengine::skia::pixelgrid {
namespace {
template <class T>
void writeBin(const std::string& path, const std::vector<T>& v) {
    std::ofstream(path, std::ios::binary)
            .write(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(T));
}
void dumpCase(const std::string& dir, Scale m, int nw, int nh, double crop43) {
    const Native n = pixelArt(nw, nh, 7000 + nw);
    Frame f = blank(720, 720);
    draw(f, n, m, 0, 90, 720, 540);
    writeBin(dir + "/frame.bin", f.rgba);
    const Profiles pr = profilesOf(f);
    std::vector<float> prof;
    for (const AxisProfile* a : {&pr.x, &pr.y})
        for (const std::vector<float>* v : {&a->e, &a->f, &a->range, &a->maxR, &a->maxG, &a->maxB})
            prof.insert(prof.end(), v->begin(), v->end());
    writeBin(dir + "/profiles.bin", prof);
    PixelGridTracker t;
    for (int i = 0; i < 2; i++) t.push(pr.x, pr.y, i * kFrameNs);
    ResamplePlan p;
    planResample(Affine(), Affine(), Rect{0, 0, 720, 720}, kPanel, k43, crop43, 720, 720,
                 t.horizontal(), t.vertical(), true, true, &p);
    // Pass B on the CPU
    std::vector<float> recon(static_cast<size_t>(p.reconX.size) * p.reconY.size * 4);
    auto taps = [](const ReconAxis& r, int k) {
        if (r.mode == 0) {
            Taps tp;
            tp.index[0] = tp.index[1] = r.lo + k;
            return tp;
        }
        return nativeTaps(
                Grid{r.s, r.origin, r.size, r.mode == 1 ? GridType::Plateau : GridType::Bilinear},
                k, r.lo, r.hi);
    };
    for (int l = 0; l < p.reconY.size; l++) {
        const Taps ty = taps(p.reconY, l);
        for (int k = 0; k < p.reconX.size; k++) {
            const Taps tx = taps(p.reconX, k);
            for (int c = 0; c < 4; c++) {
                double v = 0;
                for (int a = 0; a < 2; a++)
                    for (int b = 0; b < 2; b++)
                        v += tx.weight[a] * ty.weight[b] *
                             (c == 3 ? 1.0 : f.get(tx.index[a], ty.index[b], c));
                recon[(static_cast<size_t>(l) * p.reconX.size + k) * 4 + c] =
                        static_cast<float>(std::clamp(v, 0.0, 1.0));
            }
        }
    }
    writeBin(dir + "/recon.bin", recon);
    std::ofstream js(dir + "/plan.json");
    js.precision(17);
    const Affine& d = p.displayToTexel;
    js << "{\"nw\":" << nw << ",\"nh\":" << nh << ",\"lockedX\":" << t.horizontal().locked
       << ",\"lockedY\":" << t.vertical().locked << ",\"displayToTexel\":[" << d.sx << "," << d.kx
       << "," << d.tx << "," << d.ky << "," << d.sy << "," << d.ty << "]"
       << ",\"span\":[" << p.x.span0 << "," << p.y.span0 << "," << p.x.span1 << "," << p.y.span1
       << "]"
       << ",\"grid\":[" << p.x.period << "," << p.y.period << "," << p.x.origin << "," << p.y.origin
       << "]"
       << ",\"sharpK\":[" << p.x.sharpK << "," << p.y.sharpK << "]"
       << ",\"reconOffset\":[" << p.x.reconOffset << "," << p.y.reconOffset << "]"
       << ",\"reconClamp\":[" << p.x.reconLo << "," << p.y.reconLo << "," << p.x.reconHi << ","
       << p.y.reconHi << "]"
       << ",\"srcClamp\":[" << p.srcClamp.left << "," << p.srcClamp.top << "," << p.srcClamp.right
       << "," << p.srcClamp.bottom << "]"
       << ",\"axisX\":[" << p.reconX.mode << "," << p.reconX.s << "," << p.reconX.origin << ",0]"
       << ",\"axisY\":[" << p.reconY.mode << "," << p.reconY.s << "," << p.reconY.origin << ",0]"
       << ",\"range\":[" << p.reconX.lo << "," << p.reconY.lo << "," << p.reconX.hi << ","
       << p.reconY.hi << "]"
       << ",\"reconW\":" << p.reconX.size << ",\"reconH\":" << p.reconY.size << "}\n";
}
TEST(Dump, Cases) {
    std::system("mkdir -p case_bilinear case_nearest case_vonly");
    dumpCase("case_bilinear", Scale::Bilinear, 256, 224, 4.0 / 3.0);
    dumpCase("case_nearest", Scale::Nearest, 320, 240, 4.0 / 3.0);
    dumpCase("case_vonly", Scale::Bilinear, 640, 240,
             k43);  // horizontal unlockable: identity axis in Pass B
}
}  // namespace
}  // namespace android::renderengine::skia::pixelgrid
