// grid_replay: replays a pixel-grid recording (ThimsyGridRecord.h) through the grid code it's built
// with, as ThimsySurfaceScaler's worker runs it, and checks the result against the locks the device
// recorded.
//
//   grid_replay FILE.tgr [--states] [--quiet]
//       Replays FILE. Prints the frames, generations, lock changes (recorded and replayed) and every
//       frame whose replayed locks differ from the recorded ones. --states also prints each change.
//       A recording switched on while the layer was already analysed starts with a tracker that has
//       history: its frames before the first one with the reset flag are replayed (to warm up) but
//       not compared.
//       Built against another copy of the grid code (a prototype), it shows what that code would have
//       locked on the same frames; the "differ" count is then the change in behaviour.
//   grid_replay FILE.tgr --border [--states] [--quiet]
//       Replays the line pass's readbacks (BRD1 records: an emulator's border ring) through the border's
//       reader and checks the border it has after each against the recorded one, from the first line
//       readback of a generation on.
//   grid_replay synth OUT.tgr N FRAME.rgba...
//       Makes a recording from 720x720 RGBA captures, cycled for N frames, the way the device makes it
//       (Pass A's profiles packed as half floats, the raw lines read only when the tracker wants
//       them, 60 fps times), for testing the format and the replay without a device.
//
// Build (host): g++ -std=c++17 -O2 -ffp-contract=off -iquote FILTERS -I FILTERS grid_replay.cpp
//               FILTERS/ThimsyPixelGrid.cpp FILTERS/ThimsyBorderGrid.cpp
//               FILTERS/ThimsyGridBorder.c
// where FILTERS is frameworks/native/libs/renderengine/skia/filters of the tree to test; a tree from
// before the border's reader has only the first file, and no --border.
// -ffp-contract=off matches the Android build (no fused multiply-add). The device is arm64 and
// bionic's cos/sin may differ from the host's in the last bit, so a replay can in rare cases decide
// a threshold differently; the "differ" count says when it did.

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ThimsyGridRecord.h"
#include "ThimsyPixelGrid.h"
#if __has_include("ThimsyBorderGrid.h")
#include "ThimsyBorderGrid.h"
#define HAVE_BORDER 1
#endif

using namespace android::renderengine::skia::pixelgrid;

namespace {

constexpr int kSize = 720;
constexpr int64_t kFrameNs = 16'666'667;

bool sameLock(const AxisLock& a, const AxisLock& b) {
    if (a.locked != b.locked || a.bob != b.bob) return false;
    if (!a.locked) return true;
    const Grid& g = a.grid;
    const Grid& h = b.grid;
    // The device is arm64, the host x86-64: allow the last bits of a double to differ.
    auto near = [](double x, double y) { return std::fabs(x - y) <= 1e-6 * std::max(1.0, std::fabs(x)); };
    return g.n == h.n && g.type == h.type && g.smooth == h.smooth && near(g.s, h.s) &&
            near(g.origin, h.origin) && near(g.ramp, h.ramp);
}

std::string stateOf(const AxisLock& x, const AxisLock& y) {
    return formatState(x, y, false, false);
}

// Pass A's readback for one frame: rows 0/1 the horizontal profile (e, f, range / maxR, maxG, maxB),
// rows 2/3 the vertical one, then rawLines rows of raw lines per axis (unpackProfiles' layout).
std::vector<uint8_t> packReadback(const AxisProfile& x, const AxisProfile& y, int rawLines,
                                  int* rowsOut, size_t* rowBytesOut) {
    const int len = std::max(x.size(), y.size());
    const int rows = 4 + 2 * rawLines;
    const size_t rowBytes = static_cast<size_t>(len) * 4 * sizeof(uint16_t);
    std::vector<uint8_t> out(rowBytes * rows, 0);
    auto at = [&](int r, int j, int c) {
        return reinterpret_cast<uint16_t*>(out.data() + r * rowBytes) + 4 * j + c;
    };
    for (int axis = 0; axis < 2; axis++) {
        const AxisProfile& p = axis == 0 ? x : y;
        for (int j = 0; j < p.size(); j++) {
            *at(2 * axis, j, 0) = floatToHalf(p.e[j]);
            *at(2 * axis, j, 1) = floatToHalf(p.f[j]);
            *at(2 * axis, j, 2) = floatToHalf(p.range[j]);
            *at(2 * axis + 1, j, 0) = floatToHalf(p.maxR[j]);
            *at(2 * axis + 1, j, 1) = floatToHalf(p.maxG[j]);
            *at(2 * axis + 1, j, 2) = floatToHalf(p.maxB[j]);
        }
        const int have = p.lineCount();
        for (int l = 0; l < rawLines && l < have; l++)
            for (int c = 0; c < 3; c++)
                for (int j = 0; j < p.size(); j++)
                    *at(4 + axis * rawLines + l, j, c) =
                            floatToHalf(p.lines[(static_cast<size_t>(l) * 3 + c) * p.size() + j]);
    }
    *rowsOut = rows;
    *rowBytesOut = rowBytes;
    return out;
}

int synth(const char* outPath, int frames, const std::vector<std::string>& files) {
    std::vector<std::vector<uint8_t>> images;
    for (const std::string& f : files) {
        std::FILE* fp = std::fopen(f.c_str(), "rb");
        if (!fp) { std::fprintf(stderr, "can't read %s\n", f.c_str()); return 2; }
        std::vector<uint8_t> px(static_cast<size_t>(kSize) * kSize * 4);
        const size_t got = std::fread(px.data(), 1, px.size(), fp);
        std::fclose(fp);
        if (got != px.size()) { std::fprintf(stderr, "%s is not 720x720 RGBA\n", f.c_str()); return 2; }
        images.push_back(std::move(px));
    }
    record::Writer w;
    if (!w.open(outPath, 1)) { std::fprintf(stderr, "can't write %s\n", outPath); return 2; }
    // As the device: the tracker's wantsLines() decides whether the next frame's readback has them.
    PixelGridTracker tracker;
    int wantLines = kAskedAll;
    for (int i = 0; i < frames; i++) {
        AxisProfile x, y;
        const std::vector<uint8_t>& px = images[i % images.size()];
        computeProfiles(px.data(), kSize * 4, 0, 0, kSize, kSize, Tuning(), &x, &y);
        record::Frame f;
        f.timeNs = i * kFrameNs;
        f.generation = 1;
        f.reset = i == 0;
        f.width = kSize;
        f.height = kSize;
        size_t rowBytes = 0;
        f.pixels = packReadback(x, y, wantLines ? kExactLines : 0, &f.rows, &rowBytes);
        f.rowBytes = static_cast<uint32_t>(rowBytes);
        f.asked = wantLines;
        // The live run below uses the unpacked half floats, as the device's worker does.
        AxisProfile ux, uy;
        f.unpacked = unpackProfiles(reinterpret_cast<const uint16_t*>(f.pixels.data()), rowBytes,
                                    f.width, f.height, &ux, &uy, (f.rows - 4) / 2);
        ux.asked = uy.asked = f.asked;
        if (f.unpacked) tracker.push(ux, uy, f.timeNs);
        wantLines = tracker.wantsLines();
        f.x = tracker.horizontal();
        f.y = tracker.vertical();
        if (!w.write(f)) { std::fprintf(stderr, "write failed\n"); return 2; }
    }
    w.close();
    std::printf("wrote %d frames from %zu captures to %s\n", frames, images.size(), outPath);
    return 0;
}

int replay(const char* path, bool states, bool quiet) {
    std::FILE* fp = std::fopen(path, "rb");
    if (!fp) { std::fprintf(stderr, "can't read %s\n", path); return 2; }
    record::Reader r(fp);
    int32_t layer = 0;
    uint32_t version = 0;
    if (!r.readHeader(&layer, &version) || version != record::kVersion) {
        std::fprintf(stderr, "%s is not a grid recording (version %u)\n", path, version);
        std::fclose(fp);
        return 2;
    }
    PixelGridTracker tracker;
    uint32_t trackerGeneration = 0;
    bool haveGeneration = false;
    record::Frame f;
    long frames = 0, withLines = 0, notUnpacked = 0, differ = 0, generations = 0, warmup = 0;
    bool compared = false;  // from the first frame with the reset flag on
    long changesRecorded = 0, changesReplayed = 0;
    int64_t t0 = 0, tLast = 0;
    std::string lastRecorded, lastReplayed;
    while (r.readFrame(&f)) {
        if (frames == 0) t0 = f.timeNs;
        tLast = f.timeNs;
        frames++;
        if (f.rows > 4) withLines++;
        // A frame the record can't hold (a corrupt file) ends the replay before unpackProfiles,
        // which reads rows x rowBytes bytes.
        if (f.rows < 4 || f.width <= 0 || f.height <= 0 ||
            f.rowBytes < 8u * static_cast<uint32_t>(std::max(f.width, f.height)) ||
            f.pixels.size() < static_cast<size_t>(f.rowBytes) * static_cast<size_t>(f.rows)) {
            std::fprintf(stderr, "frame %ld: inconsistent sizes, stopping\n", frames - 1);
            break;
        }
        if (f.reset) compared = true;
        AxisProfile x, y;
        const bool unpacked = unpackProfiles(reinterpret_cast<const uint16_t*>(f.pixels.data()),
                                             f.rowBytes, f.width, f.height, &x, &y, (f.rows - 4) / 2);
        if (!unpacked) notUnpacked++;
        if (unpacked) {
            // ThimsySurfaceScaler's worker, step for step. The tracker also starts over inside a
            // generation, when a border ring that gave the grid is gone.
            const bool newGeneration = !haveGeneration || f.generation != trackerGeneration;
            if (newGeneration || f.reset) {
                tracker.setTurned(f.turned);
                tracker.reset();
            }
            if (newGeneration) {
                trackerGeneration = f.generation;
                haveGeneration = true;
                generations++;
            }
            x.asked = y.asked = f.asked;
            tracker.push(x, y, f.timeNs);
        }
        const AxisLock rx = tracker.horizontal(), ry = tracker.vertical();
        const std::string recorded = stateOf(f.x, f.y), replayed = stateOf(rx, ry);
        if (recorded != lastRecorded) { changesRecorded++; lastRecorded = recorded; }
        const bool replayChanged = replayed != lastReplayed;
        if (replayChanged) { changesReplayed++; lastReplayed = replayed; }
        const bool same = !compared ||
                (unpacked == f.unpacked && sameLock(rx, f.x) && sameLock(ry, f.y));
        if (!compared) warmup++;
        if (!same) {
            differ++;
            if (!quiet && differ <= 20) {
                std::printf("frame %ld (%.3f s): recorded %s, replayed %s\n", frames - 1,
                            (f.timeNs - t0) / 1e9, recorded.c_str(), replayed.c_str());
            }
        }
        if (states && replayChanged) {
            const std::string note = same ? "" : "   (recorded: " + recorded + ")";
            std::printf("%8.3f s  frame %6ld  %s%s\n", (f.timeNs - t0) / 1e9, frames - 1,
                        replayed.c_str(), note.c_str());
        }
    }
    std::fclose(fp);
    std::printf("%s: layer %d, %ld frames over %.1f s, %ld with the raw lines, %ld generation(s), "
                "%ld not unpacked\n",
                path, layer, frames, (tLast - t0) / 1e9, withLines, generations, notUnpacked);
    std::printf("lock changes: %ld recorded, %ld replayed; frames whose replayed locks differ: %ld\n",
                changesRecorded, changesReplayed, differ);
    if (warmup > 0) {
        std::printf("started mid-session: the first %ld frame(s), before the first reset, were "
                    "replayed but not compared%s\n",
                    warmup, compared ? "" : " (no reset at all: nothing compared)");
    }
    return differ == 0 ? 0 : 1;
}

#ifdef HAVE_BORDER
int replayBorder(const char* path, bool states, bool quiet) {
    std::FILE* fp = std::fopen(path, "rb");
    if (!fp) { std::fprintf(stderr, "can't read %s\n", path); return 2; }
    record::Reader r(fp);
    int32_t layer = 0;
    uint32_t version = 0;
    if (!r.readHeader(&layer, &version) || version != record::kVersion) {
        std::fprintf(stderr, "%s is not a grid recording (version %u)\n", path, version);
        std::fclose(fp);
        return 2;
    }
    LayerGrids grids;
    record::Lines l;
    long reads = 0, compared = 0, differ = 0, changes = 0;
    uint64_t bytes = 0;
    uint32_t generation = 0;
    bool whole = false;  // this generation from its first read on, so its reader has no other history
    int64_t t0 = 0;
    std::string last = "none";
    for (record::Reader::Kind kind; (kind = r.next(nullptr, &l)) != record::Reader::Kind::End;) {
        if (kind != record::Reader::Kind::Lines) continue;
        if (reads++ == 0) t0 = l.timeNs;
        bytes += l.pixels.size();
        if (l.buffer.generation != generation) {
            generation = l.buffer.generation;
            whole = l.frame == 1;
        }
        grids.pushLines(l.buffer, l.frame, l.custom, l.plan, l.pixels.data(), l.rowBytes);
        auto say = [](const tgb_border& b) { return b.valid ? formatBorder(b) : std::string("none"); };
        const std::string recorded = say(l.border), replayed = say(grids.view().border);
        const double at = (l.timeNs - t0) / 1e9;
        if (replayed != last) {
            changes++;
            last = replayed;
            if (states) std::printf("%8.3f s  frame %6u  %s\n", at, l.frame, replayed.c_str());
        }
        if (!whole) continue;
        compared++;
        if (recorded != replayed && ++differ <= 20 && !quiet) {
            std::printf("frame %u (%.3f s): recorded %s, replayed %s\n", l.frame, at, recorded.c_str(),
                        replayed.c_str());
        }
    }
    std::fclose(fp);
    std::printf("%s: layer %d, %ld line readbacks, %.0f bytes each, %ld border changes; %ld compared, "
                "%ld differ\n",
                path, layer, reads, reads ? static_cast<double>(bytes) / reads : 0.0, changes, compared,
                differ);
    return differ == 0 ? 0 : 1;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 5 && std::strcmp(argv[1], "synth") == 0) {
        std::vector<std::string> files(argv + 4, argv + argc);
        return synth(argv[2], std::atoi(argv[3]), files);
    }
    if (argc >= 2) {
        bool states = false, quiet = false, border = false;
        for (int i = 2; i < argc; i++) {
            if (std::strcmp(argv[i], "--states") == 0) states = true;
            if (std::strcmp(argv[i], "--quiet") == 0) quiet = true;
            if (std::strcmp(argv[i], "--border") == 0) border = true;
        }
        if (border) {
#ifdef HAVE_BORDER
            return replayBorder(argv[1], states, quiet);
#else
            std::fprintf(stderr, "built against grid code without the border's reader\n");
            return 2;
#endif
        }
        return replay(argv[1], states, quiet);
    }
    std::fprintf(stderr,
                 "usage: grid_replay FILE.tgr [--border] [--states] [--quiet]\n"
                 "       grid_replay synth OUT.tgr N FRAME.rgba...\n");
    return 2;
}
