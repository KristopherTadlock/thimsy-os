// Dumps test frames and ThimsyPixelGrid's C++ reference for Passes A, B and C into the current
// folder, for verify_sksl.py (tests/unit/test_thimsy_pixel_grid.py) and Linux's grid_gl_test.c
// (linux/src/libthimsy-shade/tests; its kCases names these cases). pixel_grid_body.cpp is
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
    // Three distinct frames lock the tracker (a doubtful grid needs three); the last is dumped.
    PixelGridTracker t;
    Frame f;
    for (int i = 0; i < 3; i++) {
        f = blank(720, 720);
        draw(f, pixelArt(nw, nh, 7000 + nw + i), m, 0, 90, 720, 540);
        const Profiles p = profilesOf(f);
        t.push(p.x, p.y, i * kFrameNs);
    }
    writeBin(dir + "/frame.bin", f.rgba);
    const Profiles pr = profilesOf(f);
    std::vector<float> prof;
    for (const AxisProfile* a : {&pr.x, &pr.y})
        for (const std::vector<float>* v : {&a->e, &a->f, &a->range, &a->maxR, &a->maxG, &a->maxB})
            prof.insert(prof.end(), v->begin(), v->end());
    writeBin(dir + "/profiles.bin", prof);
    // The raw lines: per axis kExactLines lines of red, green and blue.
    std::vector<float> lines;
    for (const AxisProfile* a : {&pr.x, &pr.y}) lines.insert(lines.end(), a->lines.begin(), a->lines.end());
    writeBin(dir + "/lines.bin", lines);
    ResamplePlan p;
    planResample(Affine(), Affine(), Rect{0, 0, 720, 720}, kPanel, k43, crop43, 720, 720,
                 t.horizontal(), t.vertical(), true, true, &p);
    // Pass B on the CPU, as the SkSL computes it: its own taps (two per axis at most), or, when an
    // axis is a bilinear grid under exactBelow (mode 3), both axes' packed tables: the taps along x
    // times the taps along y, divided by the stored weights' sums.
    const bool tables = p.reconX.mode == 3 || p.reconY.mode == 3;
    const int w = p.reconX.size, h = p.reconY.size;
    std::vector<float> recon(static_cast<size_t>(w) * h * 4);
    int countX = 0, countY = 0;
    if (tables) {
        const std::vector<TapRun> runsX = axisTaps(p.reconX), runsY = axisTaps(p.reconY);
        countX = tapCount(runsX);
        countY = tapCount(runsY);
        const std::vector<uint16_t> tapsX = packTaps(runsX), tapsY = packTaps(runsY);
        writeBin(dir + "/tapsX.bin", tapsX);
        writeBin(dir + "/tapsY.bin", tapsY);
        auto weight = [](const std::vector<uint16_t>& t, int width, int k, int i) {
            return halfToFloat(i < 4 ? t[k * 4 + i] : t[(width + k) * 4 + i - 4]);
        };
        auto first = [](const std::vector<uint16_t>& t, int width, int k) {
            const uint16_t* row1 = &t[(width + k) * 4];
            return static_cast<int>(64.f * halfToFloat(row1[2]) + halfToFloat(row1[3]));
        };
        for (int l = 0; l < h; l++)
            for (int k = 0; k < w; k++)
                for (int c = 0; c < 4; c++) {
                    double v = 0.0, sx = 0.0, sy = 0.0;
                    for (int i = 0; i < kMaxTaps; i++) sx += weight(tapsX, w, k, i);
                    for (int j = 0; j < kMaxTaps; j++) sy += weight(tapsY, h, l, j);
                    for (int j = 0; j < countY; j++) {
                        double row = 0.0;
                        for (int i = 0; i < countX; i++) {
                            const int x = std::clamp(first(tapsX, w, k) + i, 0, 719);
                            const int y = std::clamp(first(tapsY, h, l) + j, 0, 719);
                            row += weight(tapsX, w, k, i) * (c == 3 ? 1.0 : f.get(x, y, c));
                        }
                        v += weight(tapsY, h, l, j) * row;
                    }
                    recon[(static_cast<size_t>(l) * w + k) * 4 + c] =
                            static_cast<float>(std::clamp(v / (sx * sy), 0.0, 1.0));
                }
    } else {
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
        for (int l = 0; l < h; l++) {
            const Taps ty = taps(p.reconY, l);
            for (int k = 0; k < w; k++) {
                const Taps tx = taps(p.reconX, k);
                for (int c = 0; c < 4; c++) {
                    double v = 0;
                    for (int a = 0; a < 2; a++)
                        for (int b = 0; b < 2; b++)
                            v += tx.weight[a] * ty.weight[b] *
                                 (c == 3 ? 1.0 : f.get(tx.index[a], ty.index[b], c));
                    recon[(static_cast<size_t>(l) * w + k) * 4 + c] =
                            static_cast<float>(std::clamp(v, 0.0, 1.0));
                }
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
       << ",\"tables\":" << (tables ? "true" : "false") << ",\"tapCount\":[" << countX << ","
       << countY << "]"
       << ",\"reconW\":" << p.reconX.size << ",\"reconH\":" << p.reconY.size << ",\"dst\":["
       << p.dst.left << "," << p.dst.top << "," << p.dst.right << "," << p.dst.bottom << "]";
    // The locks the plan was made on: locked, type, s, origin, n, ramp, smooth.
    auto lock = [&](const char* key, const AxisLock& l) {
        js << ",\"" << key << "\":[" << l.locked << "," << static_cast<int>(l.grid.type) << ","
           << l.grid.s << "," << l.grid.origin << "," << l.grid.n << "," << l.grid.ramp << ","
           << l.grid.smooth << "]";
    };
    lock("lockX", t.horizontal());
    lock("lockY", t.vertical());
    js << "}\n";
}
TEST(Dump, Cases) {
    std::system("mkdir -p case_bilinear case_nearest case_fine case_mixed case_vonly");
    dumpCase("case_bilinear", Scale::Bilinear, 256, 224, 4.0 / 3.0);
    dumpCase("case_nearest", Scale::Nearest, 320, 240, 4.0 / 3.0);
    // Under 1.5 texels per pixel on both axes: the tap tables (mode 3).
    dumpCase("case_fine", Scale::Bilinear, 512, 448, 4.0 / 3.0);
    // Under 1.5 along x only: the tap tables, y's two taps from a table too.
    dumpCase("case_mixed", Scale::Bilinear, 512, 224, 4.0 / 3.0);
    // 680 wide is under sMin, unlockable: the texel axis (mode 0) in Pass B.
    dumpCase("case_vonly", Scale::Bilinear, 680, 240, k43);
}
}  // namespace
}  // namespace android::renderengine::skia::pixelgrid
