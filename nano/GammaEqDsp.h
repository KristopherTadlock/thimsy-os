// GammaEQ's sound chain (Settings > EQ): five bands, Crystalizer, Bass Limiter, Mid Protector and Stereo
// Widener, on interleaved stereo float samples.
//
// This file is the source of the chain for both builds. Linux compiles it in thimsy-eq (linux/src/thimsy-eq).
// Android's AudioFlinger must run the same bytes, as frameworks/av/services/audioflinger/ThimsyEqDsp.h: a
// change here belongs in that copy too. The gate (Enable EQ, Speaker Only, the route, the jack) and the moment
// to load the settings are the caller's. linux/src/thimsy-eq/tests/gen_golden.py works the same steps out in
// Python; the tests compare the two.
//
// The order, once for all of them:
//     headroom and Preamp, the five bands, Crystalizer, Bass Limiter, Mid Protector, Stereo Widener, Postgain,
//     the last limiter; then, while a change fades in, the mix of the old and the new sound.
//
// Rules the chain keeps:
//   - A stage that is off, a band at 0 dB, and a limiter with nothing to hold leave every sample as it was.
//   - Coefficients never move inside a running filter. A change loads a second copy of the chain, and 20 ms of
//     fade lead from the old copy to the new one: no click, for a slider, a switch, or the whole EQ.
//   - Nothing here waits, allocates or reads a file. Settings are read only in loadParams().
#pragma once
#include <cutils/properties.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace gammaeq {

// ---- The settings -----------------------------------------------------------------------------------

constexpr int kBands = 5;

// Every setting the sound depends on. Floats only, the switches too (0 or 1), so two of them compare as a
// whole. All 0 is the plain input.
struct Params {
    float preampDb = 0.f, postgainDb = 0.f;
    float band[kBands] = {};   // dB: Bass, Low Mids, Mids, High Mids, Treble
    float cryst = 0.f, crystAmount = 0.f, crystMix = 0.f, crystHz = 0.f, crystPreDb = 0.f, crystPostDb = 0.f;
    float bass = 0.f, bassThr = 0.f, bassAtkMs = 0.f, bassRelMs = 0.f, bassHz = 0.f;
    float mid = 0.f, midThr = 0.f, midAtkMs = 0.f, midRelMs = 0.f, midLowHz = 0.f, midHighHz = 0.f;
    float wide = 0.f, wideAmount = 0.f, wideMix = 0.f, widePre = 0.f, wideLimit = 0.f, wideHz = 0.f;
};
static_assert(sizeof(Params) == 30 * sizeof(float), "Params is compared byte for byte");

inline bool sameParams(const Params& a, const Params& b) { return memcmp(&a, &b, sizeof(Params)) == 0; }

inline float propFloat(const char* key, float d) {
    char v[PROPERTY_VALUE_MAX] = {};
    if (property_get(key, v, nullptr) <= 0) return d;
    const float f = static_cast<float>(atof(v));
    return std::isnan(f) ? d : f;   // "nan" is a number to atof
}

inline float propSwitch(const char* key) { return property_get_bool(key, false) ? 1.f : 0.f; }

// The nearest value the menu's slider has.
inline float inRange(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Reads the 30 keys of the sound. Each default is the menu's (NanoMenuPS3Menu.cpp), and so is each range:
// Android's GammaEQ app writes some of these keys too, and older builds had wider sliders.
inline Params loadParams() {
    Params p;
    p.preampDb = inRange(propFloat("persist.sys.gammaeq.preamp_db", 0.f), -24.f, 6.f);
    p.postgainDb = inRange(propFloat("persist.sys.gammaeq.postgain_db", 0.f), -12.f, 12.f);

    p.band[0] = inRange(propFloat("persist.sys.spk.eq.bass", 0.f), -12.f, 12.f);
    p.band[1] = inRange(propFloat("persist.sys.spk.eq.low_mid", 0.f), -12.f, 12.f);
    p.band[2] = inRange(propFloat("persist.sys.spk.eq.mid", 0.f), -12.f, 12.f);
    p.band[3] = inRange(propFloat("persist.sys.spk.eq.high_mid", 0.f), -12.f, 12.f);
    p.band[4] = inRange(propFloat("persist.sys.spk.eq.treble", 0.f), -12.f, 12.f);

    p.cryst = propSwitch("persist.sys.spk.cryst");
    p.crystAmount = inRange(propFloat("persist.sys.spk.cryst.amount", 4.0f), 0.f, 4.f);
    p.crystMix = inRange(propFloat("persist.sys.spk.cryst.mix", 0.95f), 0.f, 1.f);
    p.crystHz = inRange(propFloat("persist.sys.spk.cryst.hz", 9000.f), 2000.f, 20000.f);
    p.crystPreDb = inRange(propFloat("persist.sys.spk.cryst.pregain_db", -8.f), -24.f, 6.f);
    p.crystPostDb = inRange(propFloat("persist.sys.spk.cryst.postgain_db", 0.f), -12.f, 12.f);

    p.bass = propSwitch("persist.sys.spk.lbp");
    p.bassThr = inRange(propFloat("persist.sys.spk.lbp.thr", 0.50f), 0.05f, 1.f);
    p.bassAtkMs = inRange(propFloat("persist.sys.spk.lbp.atk", 4.f), 1.f, 50.f);
    p.bassRelMs = inRange(propFloat("persist.sys.spk.lbp.rel", 100.f), 10.f, 500.f);
    p.bassHz = inRange(propFloat("persist.sys.spk.lbp.fc", 200.f), 40.f, 400.f);

    p.mid = propSwitch("persist.sys.spk.mp");
    p.midThr = inRange(propFloat("persist.sys.spk.mp.thr", 0.60f), 0.05f, 1.f);
    p.midAtkMs = inRange(propFloat("persist.sys.spk.mp.atk", 3.f), 1.f, 50.f);
    p.midRelMs = inRange(propFloat("persist.sys.spk.mp.rel", 80.f), 10.f, 500.f);
    p.midLowHz = inRange(propFloat("persist.sys.spk.mp.hpf", 200.f), 100.f, 1000.f);
    p.midHighHz = inRange(propFloat("persist.sys.spk.mp.lpf", 6000.f), 2000.f, 16000.f);

    p.wide = propSwitch("persist.sys.spk.wide");
    p.wideAmount = inRange(propFloat("persist.sys.spk.wide.amount", 1.0f), 0.f, 2.f);
    p.wideMix = inRange(propFloat("persist.sys.spk.wide.mix", 0.35f), 0.f, 1.f);
    p.widePre = inRange(propFloat("persist.sys.spk.wide.pre", 1.00f), 0.1f, 2.f);
    p.wideLimit = inRange(propFloat("persist.sys.spk.wide.limit", 1.00f), 0.f, 1.f);
    p.wideHz = inRange(propFloat("persist.sys.spk.wide.hpf", 2500.f), 500.f, 16000.f);
    return p;
}

// ---- The coefficients -------------------------------------------------------------------------------

constexpr double kPi = 3.14159265358979323846;

// A corner or centre at or above this share of the rate is out of reach of the filters here.
constexpr double kTopShare = 0.45;

inline float db2lin(float db) { return powf(10.f, db * (1.f / 20.f)); }

struct Shape {
    double b0, b1, b2, a1, a2;
};

// The five bands. A handheld's speaker plays little under about 300 Hz, so the lowest band is a shelf that
// starts well above the usual 60 Hz, and Treble starts where older consoles still have sound.
constexpr double kBandHz[kBands] = {180.0, 500.0, 1200.0, 3000.0, 7000.0};

// Band i at db decibels: a low shelf, three peaks, a high shelf (Robert Bristow-Johnson's Audio EQ Cookbook).
// A shelf gives half of db at its frequency and all of it beyond.
inline Shape bandShape(int i, double db, double rate) {
    const bool peak = i > 0 && i < kBands - 1;
    const double A = pow(10.0, db / 40.0);
    const double w = 2.0 * kPi * kBandHz[i] / rate;
    const double c = cos(w);
    const double al = sin(w) / (2.0 * (peak ? 0.9 : 0.7071));
    double b0, b1, b2, a0, a1, a2;
    if (peak) {
        b0 = 1.0 + al * A;
        b1 = -2.0 * c;
        b2 = 1.0 - al * A;
        a0 = 1.0 + al / A;
        a1 = -2.0 * c;
        a2 = 1.0 - al / A;
    } else {
        const double r = 2.0 * sqrt(A) * al;
        const double m = i == 0 ? 1.0 : -1.0;   // the high shelf is the low one mirrored
        const double s = m * c;
        b0 = A * ((A + 1.0) - (A - 1.0) * s + r);
        b1 = m * 2.0 * A * ((A - 1.0) - (A + 1.0) * s);
        b2 = A * ((A + 1.0) - (A - 1.0) * s - r);
        a0 = (A + 1.0) + (A - 1.0) * s + r;
        a1 = m * -2.0 * ((A - 1.0) + (A + 1.0) * s);
        a2 = (A + 1.0) + (A - 1.0) * s - r;
    }
    return Shape{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

inline bool bandRuns(int i, float db, double rate) { return db != 0.f && kBandHz[i] < kTopShare * rate; }

// How many dB louder the bands make pink noise (24 third-octave points, 63 Hz to 12.5 kHz); 0 when they make
// it quieter. The chain lowers its input by this much, so a raised band changes the tone and hardly the volume,
// and the last limiter has little to do.
inline double headroomDb(const Params& p, double rate) {
    static constexpr double kPoints[] = {63,   80,   100,  125,  160,  200,  250,  315,  400,  500,  630,   800,
                                         1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500};
    Shape shapes[kBands] = {};
    int n = 0;
    for (int i = 0; i < kBands; i++) {
        if (bandRuns(i, p.band[i], rate)) shapes[n++] = bandShape(i, p.band[i], rate);
    }
    if (n == 0) return 0.0;
    double sum = 0.0;
    int points = 0;
    for (const double f : kPoints) {
        if (f >= kTopShare * rate) break;
        const double c1 = cos(2.0 * kPi * f / rate);
        const double c2 = cos(4.0 * kPi * f / rate);
        double power = 1.0;
        for (int i = 0; i < n; i++) {
            const Shape& q = shapes[i];
            const double top = q.b0 * q.b0 + q.b1 * q.b1 + q.b2 * q.b2 + 2.0 * (q.b0 * q.b1 + q.b1 * q.b2) * c1 +
                               2.0 * q.b0 * q.b2 * c2;
            const double bottom =
                    1.0 + q.a1 * q.a1 + q.a2 * q.a2 + 2.0 * (q.a1 + q.a1 * q.a2) * c1 + 2.0 * q.a2 * c2;
            power *= top / bottom;
        }
        sum += power;
        points++;
    }
    return std::max(0.0, 10.0 * log10(sum / points));
}

struct Biquad {
    float b0 = 1.f, b1 = 0.f, b2 = 0.f, a1 = 0.f, a2 = 0.f;
};

// One pole at hz: b is the input's share, a the memory's.
struct OnePole {
    float a = 0.f, b = 0.f;
};

inline OnePole onePole(float hz, float rate) {
    const float f = std::min(hz, rate * 0.45f);
    OnePole o;
    o.a = expf(-2.f * static_cast<float>(kPi) * f / rate);
    o.b = 1.f - o.a;
    return o;
}

// A state-variable filter (Andrew Simper's trapezoidal form). Its low part v2, k times its band part v1, and
// the rest always add up to the input.
struct Split {
    float k = 0.f, a1 = 0.f, a2 = 0.f, a3 = 0.f;
};

inline Split splitOf(double g, double k) {
    const double a1 = 1.0 / (1.0 + g * (g + k));
    const double a2 = g * a1;
    Split s;
    s.k = static_cast<float>(k);
    s.a1 = static_cast<float>(a1);
    s.a2 = static_cast<float>(a2);
    s.a3 = static_cast<float>(g * a2);
    return s;
}

// v2 is the bass below hz, 3 dB down there.
inline Split bassSplit(double hz, double rate) { return splitOf(tan(kPi * hz / rate), sqrt(2.0)); }

// k * v1 is the band from low to high: whole in the middle, 3 dB down at both ends.
inline Split midSplit(double low, double high, double rate) {
    const double l = tan(kPi * low / rate);
    const double h = tan(kPi * std::min(high, kTopShare * rate) / rate);
    const double g = sqrt(l * h);
    return splitOf(g, (h - l) / g);
}

// How a limiter follows the level: the peak is held and falls with the release time, and the level moves
// towards it with the attack time. So a wave's own ups and downs hardly count, and the two sliders decide
// when the limiter acts, not how much.
struct Follower {
    float atk = 0.f, oneAtk = 0.f, rel = 0.f;
};

inline float msDecay(float ms, float rate) { return expf(-1.f / (ms * 0.001f * rate)); }

inline Follower followerOf(float atkMs, float relMs, float rate) {
    Follower f;
    f.atk = msDecay(atkMs, rate);
    f.oneAtk = 1.f - f.atk;
    f.rel = msDecay(relMs, rate);
    return f;
}

// ---- The stages -------------------------------------------------------------------------------------
//
// Each works in place and keeps its memory in z. No fused multiply-adds (clang makes them by itself on
// Android): the samples are then the ones the golden vectors have.

inline void runGain(float g, float* x, size_t frames) {
    if (g == 1.f) return;
    for (size_t i = 0; i < 2 * frames; i++) x[i] *= g;
}

inline void runBiquad(const Biquad& q, float* z, float* x, size_t frames) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    const float b0 = q.b0, b1 = q.b1, b2 = q.b2, a1 = q.a1, a2 = q.a2;
    float z1L = z[0], z2L = z[1], z1R = z[2], z2R = z[3];
    for (size_t i = 0; i < frames; i++) {
        const float xl = x[2 * i], xr = x[2 * i + 1];
        const float yl = b0 * xl + z1L;
        const float yr = b0 * xr + z1R;
        z1L = b1 * xl - a1 * yl + z2L;
        z1R = b1 * xr - a1 * yr + z2R;
        z2L = b2 * xl - a2 * yl;
        z2R = b2 * xr - a2 * yr;
        x[2 * i] = yl;
        x[2 * i + 1] = yr;
    }
    z[0] = z1L;
    z[1] = z2L;
    z[2] = z1R;
    z[3] = z2R;
}

// Crystalizer: adds a softly bent copy of what lies above the corner.
inline void runCrystalizer(const OnePole& pole, float amount, float mix, float pre, float post, float* z, float* x,
                           size_t frames) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    const float a = pole.a, b = pole.b, dry = 1.f - mix;
    float lpL = z[0], lpR = z[1];
    for (size_t i = 0; i < frames; i++) {
        const float L = x[2 * i] * pre;
        const float R = x[2 * i + 1] * pre;
        lpL = b * L + a * lpL;
        lpR = b * R + a * lpR;
        const float eL = (L - lpL) * amount;
        const float eR = (R - lpR) * amount;
        const float nL = eL / (1.f + fabsf(eL));
        const float nR = eR / (1.f + fabsf(eR));
        x[2 * i] = (dry * L + mix * (L + nL)) * post;
        x[2 * i + 1] = (dry * R + mix * (R + nR)) * post;
    }
    z[0] = lpL;
    z[1] = lpR;
}

// Bass Limiter: when the bass of the louder channel passes thr, both channels' bass goes down by the same
// amount, as a low shelf would take it down; what lies above stays.
inline void runBassLimiter(const Split& s, const Follower& fo, float thr, float* z, float* level, float* x,
                           size_t frames) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    const float k = s.k, a1 = s.a1, a2 = s.a2, a3 = s.a3;
    const float atk = fo.atk, oneAtk = fo.oneAtk, rel = fo.rel;
    float s1L = z[0], s2L = z[1], s1R = z[2], s2R = z[3];
    float peak = level[0], e = level[1];
    for (size_t i = 0; i < frames; i++) {
        const float xl = x[2 * i], xr = x[2 * i + 1];
        const float v3L = xl - s2L;
        const float v3R = xr - s2R;
        const float v1L = a1 * s1L + a2 * v3L;
        const float v1R = a1 * s1R + a2 * v3R;
        const float v2L = s2L + a2 * s1L + a3 * v3L;
        const float v2R = s2R + a2 * s1R + a3 * v3R;
        s1L = 2.f * v1L - s1L;
        s1R = 2.f * v1R - s1R;
        s2L = 2.f * v2L - s2L;
        s2R = 2.f * v2R - s2R;
        peak = std::max(std::max(fabsf(v2L), fabsf(v2R)), rel * peak);
        e = atk * e + oneAtk * peak;
        if (e > thr) {
            const float g = thr / e;
            const float band = k * (sqrtf(g) - 1.f);
            const float low = g - 1.f;
            x[2 * i] = xl + (band * v1L + low * v2L);
            x[2 * i + 1] = xr + (band * v1R + low * v2R);
        }
    }
    z[0] = s1L;
    z[1] = s2L;
    z[2] = s1R;
    z[3] = s2R;
    level[0] = peak;
    level[1] = e;
}

// Mid Protector: the same between two corners.
inline void runMidProtector(const Split& s, const Follower& fo, float thr, float* z, float* level, float* x,
                            size_t frames) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    const float k = s.k, a1 = s.a1, a2 = s.a2, a3 = s.a3;
    const float atk = fo.atk, oneAtk = fo.oneAtk, rel = fo.rel;
    float s1L = z[0], s2L = z[1], s1R = z[2], s2R = z[3];
    float peak = level[0], e = level[1];
    for (size_t i = 0; i < frames; i++) {
        const float xl = x[2 * i], xr = x[2 * i + 1];
        const float v3L = xl - s2L;
        const float v3R = xr - s2R;
        const float v1L = a1 * s1L + a2 * v3L;
        const float v1R = a1 * s1R + a2 * v3R;
        const float v2L = s2L + a2 * s1L + a3 * v3L;
        const float v2R = s2R + a2 * s1R + a3 * v3R;
        s1L = 2.f * v1L - s1L;
        s1R = 2.f * v1R - s1R;
        s2L = 2.f * v2L - s2L;
        s2R = 2.f * v2R - s2R;
        const float bandL = k * v1L;
        const float bandR = k * v1R;
        peak = std::max(std::max(fabsf(bandL), fabsf(bandR)), rel * peak);
        e = atk * e + oneAtk * peak;
        if (e > thr) {
            const float down = thr / e - 1.f;
            x[2 * i] = xl + down * bandL;
            x[2 * i + 1] = xr + down * bandR;
        }
    }
    z[0] = s1L;
    z[1] = s2L;
    z[2] = s1R;
    z[3] = s2R;
    level[0] = peak;
    level[1] = e;
}

// Stereo Widener: what differs between the channels, above the corner, made louder and blended in.
inline void runWidener(const OnePole& pole, const Params& p, float* z, float* x, size_t frames) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
    const float b = pole.b, pre = p.widePre, amount = p.wideAmount, limit = p.wideLimit;
    const float wet = p.wideMix, dry = 1.f - wet;
    float lp = z[0];
    for (size_t i = 0; i < frames; i++) {
        const float L = x[2 * i] * pre;
        const float R = x[2 * i + 1] * pre;
        const float M = 0.5f * (L + R);
        const float S = 0.5f * (L - R);
        lp += (S - lp) * b;
        float side = (S - lp) * amount;
        if (limit < 1.f) side = std::min(std::max(side, -limit), limit);
        x[2 * i] = dry * L + wet * (M + side);
        x[2 * i + 1] = dry * R + wet * (M - side);
    }
    z[0] = lp;
}

// The last limiter: full scale is the ceiling, for both channels together so the image stays put. No delay;
// it lets go over 200 ms. Up to full scale it changes nothing.
inline void runLastLimiter(float rel, float* z, float* x, size_t frames) {
    float e = z[0];
    for (size_t i = 0; i < frames; i++) {
        e = std::max(std::max(fabsf(x[2 * i]), fabsf(x[2 * i + 1])), e * rel);
        if (e > 1.f) {
            const float g = 1.f / e;
            x[2 * i] *= g;
            x[2 * i + 1] *= g;
        }
    }
    z[0] = e;
}

// ---- One copy of the chain --------------------------------------------------------------------------

inline bool allFinite(const float* v, size_t n) {
    uint32_t top = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t bits = 0;
        memcpy(&bits, &v[i], sizeof(bits));
        top = std::max(top, bits & 0x7fffffffu);
    }
    return top < 0x7f800000u;
}

class Copy {
 public:
    // Works out everything p needs at this rate. The filters start from the memory of `from`, the copy that
    // plays now, where they are the same filters, and from silence elsewhere; nullptr: all from silence. A
    // limiter that was on keeps its memory whatever its corners are now: one that measured the level afresh
    // would let the sound jump up for as long as its attack.
    void load(const Params& p, uint32_t sampleRate, const Copy* from) {
        const float rate = static_cast<float>(sampleRate);
        p_ = p;
        std::fill(z_, z_ + kMemory, 0.f);
        const bool keep = from != nullptr && from->on_;

        const double headroom = headroomDb(p, rate);
        inGain_ = db2lin(p.preampDb);
        if (headroom > 0.0) inGain_ *= static_cast<float>(pow(10.0, -headroom / 20.0));
        outGain_ = db2lin(p.postgainDb);
        on_ = inGain_ != 1.f || outGain_ != 1.f;

        for (int i = 0; i < kBands; i++) {
            bandOn_[i] = bandRuns(i, p.band[i], rate);
            if (!bandOn_[i]) continue;
            on_ = true;
            const Shape s = bandShape(i, p.band[i], rate);
            band_[i].b0 = static_cast<float>(s.b0);
            band_[i].b1 = static_cast<float>(s.b1);
            band_[i].b2 = static_cast<float>(s.b2);
            band_[i].a1 = static_cast<float>(s.a1);
            band_[i].a2 = static_cast<float>(s.a2);
            if (keep && from->p_.band[i] == p.band[i]) take(*from, kBand + 4 * i, 4);
        }
        if (p.cryst != 0.f) {
            on_ = true;
            crystPole_ = onePole(p.crystHz, rate);
            crystPre_ = db2lin(p.crystPreDb);
            crystPost_ = db2lin(p.crystPostDb);
            if (keep && from->p_.cryst != 0.f && from->p_.crystHz == p.crystHz) take(*from, kCryst, 2);
        }
        if (p.bass != 0.f) {
            on_ = true;
            bassSplit_ = bassSplit(p.bassHz, rate);
            bassLevel_ = followerOf(p.bassAtkMs, p.bassRelMs, rate);
            if (keep && from->p_.bass != 0.f) take(*from, kBass, 6);
        }
        if (p.mid != 0.f) {
            on_ = true;
            midSplit_ = midSplit(p.midLowHz, p.midHighHz, rate);
            midLevel_ = followerOf(p.midAtkMs, p.midRelMs, rate);
            if (keep && from->p_.mid != 0.f) take(*from, kMid, 6);
        }
        if (p.wide != 0.f) {
            on_ = true;
            widePole_ = onePole(p.wideHz, rate);
            if (keep && from->p_.wide != 0.f && from->p_.wideHz == p.wideHz) take(*from, kWide, 1);
        }
        lastRel_ = msDecay(200.f, rate);
        if (keep && on_) take(*from, kLast, 1);
    }

    const Params& params() const { return p_; }
    // False: run() leaves the samples as they are.
    bool on() const { return on_; }

    void run(float* x, size_t frames) {
        if (!on_) return;
        runGain(inGain_, x, frames);
        for (int i = 0; i < kBands; i++) {
            if (bandOn_[i]) runBiquad(band_[i], z_ + kBand + 4 * i, x, frames);
        }
        if (p_.cryst != 0.f)
            runCrystalizer(crystPole_, p_.crystAmount, p_.crystMix, crystPre_, crystPost_, z_ + kCryst, x, frames);
        if (p_.bass != 0.f) runBassLimiter(bassSplit_, bassLevel_, p_.bassThr, z_ + kBass, z_ + kBass + 4, x, frames);
        if (p_.mid != 0.f) runMidProtector(midSplit_, midLevel_, p_.midThr, z_ + kMid, z_ + kMid + 4, x, frames);
        if (p_.wide != 0.f) runWidener(widePole_, p_, z_ + kWide, x, frames);
        runGain(outGain_, x, frames);
        runLastLimiter(lastRel_, z_ + kLast, x, frames);
        // An app on Android may send a sample that is no number. It would stay in the filters for good: this
        // piece becomes silence instead, and the filters start again.
        if (!allFinite(x, 2 * frames) || !allFinite(z_, kMemory)) {
            std::fill(x, x + 2 * frames, 0.f);
            std::fill(z_, z_ + kMemory, 0.f);
        }
        // After the sound stops, the memories fade towards numbers some processors are slow with.
        for (float& z : z_) {
            if (fabsf(z) < 1e-15f) z = 0.f;
        }
    }

 private:
    // Where each stage's memory lies in z_.
    enum { kBand = 0, kCryst = 4 * kBands, kBass = kCryst + 2, kMid = kBass + 6, kWide = kMid + 6, kLast, kMemory };

    void take(const Copy& from, int at, int n) { std::copy(from.z_ + at, from.z_ + at + n, z_ + at); }

    Params p_;
    bool on_ = false;
    float inGain_ = 1.f, outGain_ = 1.f;
    bool bandOn_[kBands] = {};
    Biquad band_[kBands];
    OnePole crystPole_, widePole_;
    float crystPre_ = 1.f, crystPost_ = 1.f;
    Split bassSplit_, midSplit_;
    Follower bassLevel_, midLevel_;
    float lastRel_ = 0.f;
    float z_[kMemory] = {};
};

// ---- The chain --------------------------------------------------------------------------------------

// One per stream or mixer thread, with every call from that thread.
class Chain {
 public:
    // A stream opened, or its rate changed: p from the first sample on, no fade.
    void start(const Params& p, uint32_t rate) {
        rate_ = std::max<uint32_t>(rate, 8000);
        now_ = 0;
        left_ = 0;
        waiting_ = false;
        copy_[0].load(p, rate_, nullptr);
    }

    // The settings now. The same ones again: nothing happens. Others fade in over 20 ms; during a fade the
    // newest ones wait for its end.
    void set(const Params& p) {
        if (left_ > 0) {
            next_ = p;
            waiting_ = true;
        } else {
            change(p);
        }
    }

    // The gate closed: fades to the plain input.
    void bypass() { set(Params()); }

    // False: process() would leave the samples as they are, so the caller need not call it.
    bool busy() const { return left_ > 0 || copy_[now_].on(); }

    void process(float* x, size_t frames) {
#ifdef __clang__
#pragma clang fp contract(off)
#endif
        while (frames > 0) {
            size_t n = std::min(frames, kPiece);
            if (left_ == 0) {
                if (!copy_[now_].on()) return;
                copy_[now_].run(x, n);
            } else {
                n = std::min(n, left_);
                std::copy(x, x + 2 * n, fresh_);
                copy_[1 - now_].run(x, n);
                copy_[now_].run(fresh_, n);
                const size_t length = fadeFrames();
                const float step = 1.f / static_cast<float>(length);
                for (size_t i = 0; i < n; i++) {
                    const float w = static_cast<float>(length - left_ + i + 1) * step;
                    x[2 * i] += (fresh_[2 * i] - x[2 * i]) * w;
                    x[2 * i + 1] += (fresh_[2 * i + 1] - x[2 * i + 1]) * w;
                }
                left_ -= n;
                if (left_ == 0 && waiting_) {
                    waiting_ = false;
                    change(next_);
                }
            }
            x += 2 * n;
            frames -= n;
        }
    }

    size_t fadeFrames() const { return rate_ / 50; }

 private:
    static constexpr size_t kPiece = 256;

    void change(const Params& p) {
        const Copy& old = copy_[now_];
        if (sameParams(old.params(), p)) return;
        Copy& fresh = copy_[1 - now_];
        fresh.load(p, rate_, &old);
        if (old.on() || fresh.on()) left_ = fadeFrames();
        now_ = 1 - now_;
    }

    uint32_t rate_ = 48000;
    Copy copy_[2];
    int now_ = 0;          // the copy the sound comes from, or fades to
    size_t left_ = 0;      // frames of the fade still to play
    bool waiting_ = false;
    Params next_;
    float fresh_[2 * kPiece];
};

}  // namespace gammaeq
