// grid_replay: replays a pixel-grid recording (ThimsyGridRecord.h) through the grid code it's built
// with, as ThimsySurfaceScaler's worker runs it, and checks the result against the locks the device
// recorded.
//
//   grid_replay FILE.tgr [--states] [--quiet]
//       Replays FILE, Pass A's readbacks and the line pass's in the order the worker had them. Prints
//       the frames, generations, lock changes (recorded and replayed) and every frame whose replayed
//       locks differ from the recorded ones. --states also prints each change. A lock is printed as
//       count/scale@origin/type: a grid that only moved is a change too.
//       A recording switched on while the layer was already analysed starts with a tracker (and a
//       border's reader) that has history: its frames are replayed (to warm up) but not compared,
//       until the tracker starts over with the border the recording has, and from nothing or a grid
//       both had.
//       Built against another copy of the grid code (a prototype), it shows what that code would have
//       locked on the same frames; the "differ" count is then the change in behaviour.
//   grid_replay FILE.tgr --border [--states] [--quiet]
//       Replays the line pass's readbacks (BRD1 records: an emulator's border ring) through the border's
//       reader and checks the border it has after each against the recorded one, from the first line
//       readback of a generation on.
//   grid_replay synth OUT.tgr N [--region LEFT,TOP,RIGHT,BOTTOM] FRAME.rgba...
//       Makes a recording from 720x720 RGBA captures, cycled for N frames, the way the device makes it
//       (the lines the border's reader asks for, Pass A's profiles of the region packed as half
//       floats, the raw lines read only when the tracker wants them, 60 fps times), for testing the
//       format and the replay without a device.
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
#include <iterator>
#include <map>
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
// The device takes the time of a composition's two readbacks one after the other, the lines' first.
// Compositions are 8 ms apart or more.
constexpr int64_t kSameFrameNs = 5'000'000;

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

// One axis's lock with everything sameLock compares, to more digits than it allows to differ
// (formatState leaves out the origin and rounds the scale).
std::string axisText(const AxisLock& l) {
    if (!l.locked) return l.bob ? "unlocked(bob)" : "unlocked";
    const Grid& g = l.grid;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%d/%.7f@%.7f/", g.n, g.s, g.origin);
    std::string text = buf;
    text += g.type == GridType::Plateau ? "plateau" : g.type == GridType::Sharp ? "sharp" : "bilinear";
    if (g.type == GridType::Sharp || g.ramp != 0.0 || g.smooth) {
        std::snprintf(buf, sizeof(buf), "(%.7f%s)", g.ramp, g.smooth ? ",smooth" : "");
        text += buf;
    }
    return l.bob ? text + "(bob)" : text;
}

std::string stateOf(const AxisLock& x, const AxisLock& y) {
    return "x=" + axisText(x) + " y=" + axisText(y);
}

// The locks last listed, to tell a change by.
struct Listed {
    bool any = false;
    AxisLock x, y;
    bool changed(const AxisLock& nowX, const AxisLock& nowY) {
        if (any && sameLock(x, nowX) && sameLock(y, nowY)) return false;
        any = true;
        x = nowX;
        y = nowY;
        return true;
    }
};

#ifndef HAVE_BORDER
// Grid code from before the border's reader: the worker had the tracker alone, started over with each
// generation, and where the recording (of a newer build) says that a ring was gone.
struct LayerBuffer {
    uint32_t generation = 0;
    bool turned = false;
};
class LayerGrids {
public:
    struct Analysed {
        bool used = false;
        bool reset = false;
    };
    void restart() { mStale = true; }
    Analysed pushProfiles(const LayerBuffer& b, uint32_t /*frame*/, const AxisProfile& x,
                          const AxisProfile& y, int64_t timeNs) {
        Analysed result;
        result.used = true;
        result.reset = mStale || b.generation != mGeneration;
        if (result.reset) {
            mTracker.setTurned(b.turned);
            mTracker.reset();
        }
        mStale = false;
        mGeneration = b.generation;
        mTracker.push(x, y, timeNs);
        return result;
    }
    const PixelGridTracker& tracker() const { return mTracker; }

private:
    PixelGridTracker mTracker;
    uint32_t mGeneration = 0;
    bool mStale = true;
};
#endif

// A recording on its way through the grid code: next() reads one record and hands it to the same
// LayerGrids ThimsySurfaceScaler's worker has, which decides itself when the tracker starts over and
// takes the border's ring out of the profiles.
class Session {
public:
    enum class Step { End, Profiles, Lines };

    explicit Session(const char* path) : mPath(path), mReader(nullptr) {}
    ~Session() {
        if (mFile) std::fclose(mFile);
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // False, and says why, when it can't be read.
    bool open() {
        mFile = std::fopen(mPath, "rb");
        if (!mFile) {
            std::fprintf(stderr, "can't read %s\n", mPath);
            return false;
        }
        mReader = record::Reader(mFile);
        uint32_t version = 0;
        if (!mReader.readHeader(&layer, &version) || version != record::kVersion) {
            std::fprintf(stderr, "%s is not a grid recording (version %u)\n", mPath, version);
            return false;
        }
#ifdef HAVE_BORDER
        // A profiles' record has neither the image's size and the region's place on it nor the frame's
        // number, and may come before the first lines of its generation: from the lines' records first.
        for (record::Reader::Kind kind; (kind = mReader.next(nullptr, &l)) != record::Reader::Kind::End;) {
            if (kind != record::Reader::Kind::Lines) continue;
            Generation& g = mGenerations[l.buffer.generation];
            if (g.reads.empty()) g.buffer = l.buffer;
            g.reads.push_back({l.timeNs, l.frame, l.plan.still != 0});
        }
        std::rewind(mFile);
        mReader.readHeader(&layer, &version);
#endif
        return true;
    }

    Step next() {
        newGeneration = false;
#ifdef HAVE_BORDER
        const record::Reader::Kind kind = mReader.next(&f, &l);
        if (kind == record::Reader::Kind::End) return Step::End;
        if (kind == record::Reader::Kind::Lines) {
            begin(l.buffer.generation);
            grids.pushLines(l.buffer, l.frame, l.custom, l.plan, l.pixels.data(), l.rowBytes);
            return Step::Lines;
        }
#else
        if (!mReader.readFrame(&f)) return Step::End;
#endif
        return pushProfiles() ? Step::Profiles : Step::End;
    }

    int32_t layer = 0;
    LayerGrids grids;
    record::Frame f;                // the last Step::Profiles' record,
    bool unpacked = false;          // whether its profiles could be unpacked,
    LayerGrids::Analysed analysed;  // what the grid code did with them,
    uint32_t number = 0;            // and their frame in the generation, as frameNumber() has it
#ifdef HAVE_BORDER
    record::Lines l;  // the last Step::Lines' record
#endif
    long generations = 0;
    bool newGeneration = false;  // the last record was its generation's first
    // The recording has the generation from its start, so the replay has the history the device had.
    bool whole = false;

private:
    void begin(uint32_t generation) {
        if (generations > 0 && generation == mGeneration) return;
        mGeneration = generation;
        number = 0;
        newGeneration = true;
        generations++;
        whole = true;
#ifdef HAVE_BORDER
        // Only the recording's first can have begun before it. Without any lines there is no ring, and
        // the first frame with the reset flag has all the history there is.
        const auto g = mGenerations.find(generation);
        if (generations == 1 && g != mGenerations.end()) whole = g->second.reads.front().frame == 1;
#endif
    }

    // False at a frame the record can't hold (a corrupt file), before unpackProfiles, which reads
    // rows x rowBytes bytes.
    bool pushProfiles() {
        LayerBuffer buffer;
        bool fits = true;
#ifdef HAVE_BORDER
        const auto g = mGenerations.find(f.generation);
        if (g != mGenerations.end()) {
            buffer = g->second.buffer;
            fits = buffer.region.width() == f.width && buffer.region.height() == f.height;
        } else {
            buffer.imageW = buffer.region.right = f.width;
            buffer.imageH = buffer.region.bottom = f.height;
        }
#endif
        buffer.generation = f.generation;
        buffer.turned = f.turned;
        if (!fits || f.rows < 4 || f.width <= 0 || f.height <= 0 ||
            f.rowBytes < 8u * static_cast<uint32_t>(std::max(f.width, f.height)) ||
            f.pixels.size() < static_cast<size_t>(f.rowBytes) * static_cast<size_t>(f.rows)) {
            std::fprintf(stderr, "frame %ld: inconsistent sizes, stopping\n", mProfiles);
            return false;
        }
        mProfiles++;
        AxisProfile x, y;
        unpacked = unpackProfiles(reinterpret_cast<const uint16_t*>(f.pixels.data()), f.rowBytes,
                                  f.width, f.height, &x, &y, (f.rows - 4) / 2);
        analysed = LayerGrids::Analysed();
        if (!unpacked) return true;
        begin(f.generation);
        x.asked = y.asked = f.asked;
#ifndef HAVE_BORDER
        if (f.reset) grids.restart();
#endif
        analysed = grids.pushProfiles(buffer, number = frameNumber(), x, y, f.timeNs);
        return true;
    }

    // A number for f among its generation's frames. LayerGrids only asks which of two frames came
    // first, so any that keeps the order among the profiles and with the lines' frames will do: that
    // of the lines read in the same composition, or one more than the last before it, but no more than
    // the next lines allow: a composition reads its lines first, so profiles from before those of a new
    // frame are an older frame's.
    uint32_t frameNumber() const {
        uint32_t n = number + 1;
#ifdef HAVE_BORDER
        const auto g = mGenerations.find(f.generation);
        if (g != mGenerations.end()) {
            const std::vector<Read>& reads = g->second.reads;
            const auto next = std::upper_bound(reads.begin(), reads.end(), f.timeNs,
                                               [](int64_t t, const Read& r) { return t < r.timeNs; });
            if (next != reads.begin()) {
                const Read& read = *std::prev(next);
                if (n <= read.frame) n = read.frame + (f.timeNs - read.timeNs < kSameFrameNs ? 0 : 1);
            }
            if (next != reads.end()) n = std::min(n, next->still ? next->frame : next->frame - 1);
        }
#endif
        return n;
    }

#ifdef HAVE_BORDER
    struct Read {
        int64_t timeNs;
        uint32_t frame;
        bool still;  // on a composition without a new frame (planFrame clears it on one with)
    };
    struct Generation {
        LayerBuffer buffer;
        std::vector<Read> reads;  // the line pass's, in the order they were issued
    };
    std::map<uint32_t, Generation> mGenerations;  // those with lines
#endif
    const char* mPath;
    std::FILE* mFile = nullptr;
    record::Reader mReader;
    uint32_t mGeneration = 0;
    long mProfiles = 0;
};

#ifdef HAVE_BORDER
std::string borderText(const tgb_border& b) {
    return b.valid ? formatBorder(b) : std::string("none");
}

bool holdsMultiple(const tgb_border& b) {
    return b.valid && (b.mx.factor > 1 || b.my.factor > 1);
}

// The line pass's readback of `plan` from a 720x720 RGBA capture: its lines one after the other.
std::vector<uint8_t> readLines(const std::vector<uint8_t>& px, const tgb_plan& plan) {
    std::vector<uint8_t> out;
    for (int r = 0; r < plan.run_count; r++) {
        const tgb_run& run = plan.run[r];
        for (int k = 0; k < run.count; k++) {
            const int at = run.first + k * run.step;
            for (int i = 0; i < kSize; i++) {
                const int texel = run.columns ? i * kSize + at : at * kSize + i;
                const uint8_t* p = px.data() + 4 * static_cast<size_t>(texel);
                out.insert(out.end(), p, p + 4);
            }
        }
    }
    return out;
}
#endif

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

// The part of the capture that the layer shows.
struct Region {
    int left = 0, top = 0, right = kSize, bottom = kSize;
};

int synth(const char* outPath, int frames, const Region& region, const std::vector<std::string>& files) {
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
    // As the device, with every readback answered at once: what the worker published after the last
    // frame decides what is read of the next one.
    LayerGrids grids;
    LayerBuffer buffer;
    buffer.generation = 1;
#ifdef HAVE_BORDER
    buffer.imageW = buffer.imageH = kSize;
    buffer.region = {region.left, region.top, region.right, region.bottom};
    tgb_pace pace{};
#endif
    for (int i = 0; i < frames; i++) {
        const std::vector<uint8_t>& px = images[i % images.size()];
        const uint32_t number = static_cast<uint32_t>(i) + 1;
#ifdef HAVE_BORDER
        const int wantLines = grids.view().wantLines;
        const FramePlan plan = planFrame(grids.view(), buffer, false, true, true, 0, false, &pace);
        if (plan.lines) {
            record::Lines l;
            l.timeNs = i * kFrameNs;
            l.buffer = buffer;
            l.frame = number;
            l.plan = plan.plan;
            l.rowBytes = kSize * 4;
            l.pixels = readLines(px, plan.plan);
            grids.pushLines(buffer, number, false, plan.plan, l.pixels.data(), l.rowBytes);
            l.state = grids.readerState();
            l.border = grids.view().border;
            if (!w.write(l)) { std::fprintf(stderr, "write failed\n"); return 2; }
        }
        if (!plan.detector) continue;
#else
        const int wantLines = i == 0 ? kAskedAll : grids.tracker().wantsLines();
#endif
        AxisProfile x, y;
        record::Frame f;
        f.timeNs = i * kFrameNs + 1'000'000;  // after the lines
        f.generation = 1;
        f.width = region.right - region.left;
        f.height = region.bottom - region.top;
        computeProfiles(px.data(), kSize * 4, region.left, region.top, f.width, f.height, Tuning(), &x, &y);
        size_t rowBytes = 0;
        f.pixels = packReadback(x, y, wantLines ? kExactLines : 0, &f.rows, &rowBytes);
        f.rowBytes = static_cast<uint32_t>(rowBytes);
        f.asked = wantLines;
        // The live run below uses the unpacked half floats, as the device's worker does.
        AxisProfile ux, uy;
        f.unpacked = unpackProfiles(reinterpret_cast<const uint16_t*>(f.pixels.data()), rowBytes,
                                    f.width, f.height, &ux, &uy, (f.rows - 4) / 2);
        ux.asked = uy.asked = f.asked;
        if (f.unpacked) {
            const LayerGrids::Analysed analysed = grids.pushProfiles(buffer, number, ux, uy, f.timeNs);
            if (!analysed.used) continue;  // the lines just read gave the grid: late, not recorded
            f.reset = analysed.reset;
        }
        f.x = grids.tracker().horizontal();
        f.y = grids.tracker().vertical();
        if (!w.write(f)) { std::fprintf(stderr, "write failed\n"); return 2; }
    }
    w.close();
    std::printf("wrote %d frames from %zu captures to %s\n", frames, images.size(), outPath);
    return 0;
}

int replay(const char* path, bool states, bool quiet) {
    Session s(path);
    if (!s.open()) return 2;
    const record::Frame& f = s.f;
    long frames = 0, withLines = 0, notUnpacked = 0, differ = 0, uncompared = 0;
    bool compared = false;
    bool sameRing = false;  // after the last lines the replay had the border the device had
    // A tracker that starts over does so from nothing, or from the grid of a multiple the border held
    // until then: whether that is the same for both.
    bool sameStart = false;
    long changesRecorded = 0, changesReplayed = 0;
    int64_t t0 = 0, tLast = 0;
    Listed lastRecorded, lastReplayed;
    for (Session::Step step; (step = s.next()) != Session::Step::End;) {
        // Only the first generation can have a history from before the recording.
        if (s.newGeneration && s.generations > 1) compared = true;
#ifdef HAVE_BORDER
        if (step == Session::Step::Lines) {
            const GridView& view = s.grids.view();
            sameRing = borderText(s.l.border) == borderText(view.border);
            if (sameRing && !view.plan.detector) {
                sameStart = true;  // the border gives the grid: nothing older is left in either
            } else if (!sameRing && (holdsMultiple(s.l.border) || holdsMultiple(view.border))) {
                sameStart = false;
            }
            if (!s.whole && !sameRing) compared = false;
            continue;
        }
#endif
        if (frames == 0) t0 = f.timeNs;
        tLast = f.timeNs;
        frames++;
        if (f.rows > 4) withLines++;
        if (!s.unpacked) notUnpacked++;
        if (s.whole) {
            if (f.reset) compared = true;
        } else if (f.reset || s.analysed.reset) {
            // The border no longer gives the grid: both trackers start alike here, if the replay had
            // that border too.
            compared = f.reset && s.analysed.reset && sameRing && sameStart;
        }
        const AxisLock rx = s.grids.tracker().horizontal(), ry = s.grids.tracker().vertical();
        if (lastRecorded.changed(f.x, f.y)) changesRecorded++;
        const bool replayChanged = lastReplayed.changed(rx, ry);
        if (replayChanged) changesReplayed++;
        // Every unpacked frame in a recording was the device's tracker's. One the replay has no use
        // for (the border gives it the grid) differs, whatever its tracker held last.
        const bool used = s.unpacked && s.analysed.used;
        const bool same = !compared || (used == f.unpacked && sameLock(rx, f.x) && sameLock(ry, f.y));
        if (!compared) uncompared++;
        std::string recorded = stateOf(f.x, f.y), replayed = stateOf(rx, ry);
        if (used && !f.unpacked) recorded += " (not unpacked)";
        if (!used && f.unpacked) {
            replayed += s.unpacked ? " (not used: the border gives the grid)" : " (not unpacked)";
        }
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
    std::printf("%s: layer %d, %ld frames over %.1f s, %ld with the raw lines, %ld generation(s), "
                "%ld not unpacked\n",
                path, s.layer, frames, (tLast - t0) / 1e9, withLines, s.generations, notUnpacked);
    std::printf("lock changes: %ld recorded, %ld replayed; frames whose replayed locks differ: %ld\n",
                changesRecorded, changesReplayed, differ);
    if (uncompared > 0) {
        std::printf("started mid-session: %ld frame(s) that depend on what came before the recording "
                    "were replayed but not compared%s\n",
                    uncompared, uncompared == frames ? " (nothing compared)" : "");
    }
    return differ == 0 ? 0 : 1;
}

#ifdef HAVE_BORDER
int replayBorder(const char* path, bool states, bool quiet) {
    Session s(path);
    if (!s.open()) return 2;
    const record::Lines& l = s.l;
    long reads = 0, compared = 0, differ = 0, changes = 0;
    uint64_t bytes = 0;
    int64_t t0 = 0;
    std::string last = "none";
    // Pass A's readbacks are replayed too: a lock the tracker makes asks the reader for a check of the
    // ring, and a grid handed to the tracker is the ring's again when it drops it.
    for (Session::Step step; (step = s.next()) != Session::Step::End;) {
        if (step != Session::Step::Lines) continue;
        if (reads++ == 0) t0 = l.timeNs;
        bytes += l.pixels.size();
        const std::string recorded = borderText(l.border), replayed = borderText(s.grids.view().border);
        const double at = (l.timeNs - t0) / 1e9;
        if (replayed != last) {
            changes++;
            last = replayed;
            if (states) std::printf("%8.3f s  frame %6u  %s\n", at, l.frame, replayed.c_str());
        }
        if (!s.whole) continue;
        compared++;
        if (recorded != replayed && ++differ <= 20 && !quiet) {
            std::printf("frame %u (%.3f s): recorded %s, replayed %s\n", l.frame, at, recorded.c_str(),
                        replayed.c_str());
        }
    }
    std::printf("%s: layer %d, %ld line readbacks, %.0f bytes each, %ld border changes; %ld compared, "
                "%ld differ\n",
                path, s.layer, reads, reads ? static_cast<double>(bytes) / reads : 0.0, changes, compared,
                differ);
    return differ == 0 ? 0 : 1;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 5 && std::strcmp(argv[1], "synth") == 0) {
        Region region;
        int first = 4;
        if (argc >= 7 && std::strcmp(argv[4], "--region") == 0) {
            if (std::sscanf(argv[5], "%d,%d,%d,%d", &region.left, &region.top, &region.right,
                            &region.bottom) != 4 ||
                region.left < 0 || region.top < 0 || region.right > kSize || region.bottom > kSize ||
                region.left >= region.right || region.top >= region.bottom) {
                std::fprintf(stderr, "not a region of a 720x720 capture: %s\n", argv[5]);
                return 2;
            }
            first = 6;
        }
        std::vector<std::string> files(argv + first, argv + argc);
        return synth(argv[2], std::atoi(argv[3]), region, files);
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
                 "       grid_replay synth OUT.tgr N [--region LEFT,TOP,RIGHT,BOTTOM] FRAME.rgba...\n");
    return 2;
}
