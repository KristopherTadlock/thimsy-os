/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The pixel-grid detector (PixelGrid.h): Android's ThimsyPixelGrid.cpp ported to C11 that also
 * compiles as C++. Each function keeps the C++'s name in its comment and its arithmetic in the same
 * order and precision (float where the C++ works in float), so both copies give the same locks on the
 * same profiles (the parity test). Where the C++ sorts, the order of equal keys is the one its
 * std::sort gives for up to 16 elements (stable), which is every case the estimator meets in
 * practice. The C++'s thread_local scratch and per-frame vectors are pg_workspace's arrays here; the
 * exact taps' map (exactAxisTaps) is the caller's pg_tap_cache.
 */
#include "PixelGrid.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double kTwoPi = 6.283185307179586476925286766559;
/* Tuning().exactBelow, which reconAxisOf compares with. */
static const double kExactBelowDefault = 1.5;

/* ---- Small helpers, as std::min, std::max and std::clamp compare ------------------------------ */

static double pg_maxd(double a, double b) { return a < b ? b : a; }
static double pg_mind(double a, double b) { return b < a ? b : a; }
static double pg_clampd(double v, double lo, double hi) { return v < lo ? lo : (hi < v ? hi : v); }
static float pg_maxf(float a, float b) { return a < b ? b : a; }
static float pg_minf(float a, float b) { return b < a ? b : a; }
static int pg_maxi(int a, int b) { return a < b ? b : a; }
static int pg_mini(int a, int b) { return b < a ? b : a; }
static int pg_clampi(int v, int lo, int hi) { return v < lo ? lo : (hi < v ? hi : v); }
static float pg_max3f(float a, float b, float c) {
    float m = a;
    if (m < b) m = b;
    if (m < c) m = c;
    return m;
}

static int span_length(pg_span s) { return s.end - s.start; }
static int span_empty(pg_span s) { return s.end <= s.start; }
static int span_equal(pg_span a, pg_span b) { return a.start == b.start && a.end == b.end; }
static pg_span make_span(int start, int end) {
    pg_span s;
    s.start = start;
    s.end = end;
    return s;
}

static pg_grid make_grid(double s, double origin, int n, pg_grid_type type) {
    pg_grid g;
    g.s = s;
    g.origin = origin;
    g.n = n;
    g.type = type;
    g.ramp = 0.0;
    g.smooth = 0;
    return g;
}

static pg_grid make_sharp_grid(double s, double origin, int n, double ramp, int smooth) {
    pg_grid g = make_grid(s, origin, n, PG_SHARP);
    g.ramp = ramp;
    g.smooth = smooth;
    return g;
}

static pg_grid grid_default(void) { return make_grid(0.0, 0.0, 0, PG_BILINEAR); }
static double grid_end(const pg_grid* g) { return g->origin + g->n * g->s; }

double pg_lock_reach(const pg_grid* g) { return g->type == PG_PLATEAU ? 1.0 : pg_maxd(1.0, 0.5 * g->s); }

int pg_content_outside_lock(const pg_grid* g, double start, double end) {
    const double reach = pg_lock_reach(g);
    return start < g->origin - reach || end > grid_end(g) + reach;
}
static double grid_centre(const pg_grid* g, int k) { return g->origin + (k + 0.5) * g->s; }

static int tuning_windows(const pg_tuning* t) { return pg_clampi(t->windows, 2, PG_MAX_WINDOWS); }

/* Complex numbers as the C++'s std::complex<double> computes them (GCC's lowering for finite
 * values): a product is (ac - bd, ad + bc), abs is hypot and arg is atan2. */
typedef struct {
    double re, im;
} pg_cplx;

static pg_cplx cplx(double re, double im) {
    pg_cplx z;
    z.re = re;
    z.im = im;
    return z;
}
static pg_cplx cplx_polar1(double theta) { return cplx(cos(theta), sin(theta)); }
static double cplx_abs(pg_cplx z) { return hypot(z.re, z.im); }
static double cplx_arg(pg_cplx z) { return atan2(z.im, z.re); }

/* Wraps a phase in cycles to [-1/2, 1/2). */
static double wrap(double cycles) { return cycles - floor(cycles + 0.5); }

/* floorInt(): floor() for the fits' inner loops. */
static int floor_int(double v) {
    const int i = (int)v;
    return i - ((double)i > v);
}

/* sharpTexel(): a sharp grid's texel at centre c (spacing s, origin o) shows (1 - q) n[k] + q n[k + 1]:
 * in the ramp across boundary k + 1, q is its position there (a smoothstep of it when smooth),
 * elsewhere k is its pixel and q 0. */
static void sharp_texel(double c, double s, double o, double ramp, int smooth, int* k, double* q) {
    const double u = (c - o) / s;
    const int b = floor_int(u + 0.5); /* the nearest boundary */
    const double d = (u - b) * s;
    if (2.0 * fabs(d) < ramp) {
        double a = d / ramp + 0.5;
        if (smooth) a = a * a * (3.0 - 2.0 * a);
        *k = b - 1;
        *q = a;
    } else {
        *k = floor_int(u);
        *q = 0.0;
    }
}

/* ---- Tuning ----------------------------------------------------------------------------------- */

void pg_tuning_default(pg_tuning* t) {
    t->sample_lines = 96;
    t->dead_zone2 = 2.5f / 255.f;
    t->dead_zone1 = 1.5f / 255.f;
    t->black_level = 1.f / 255.f;
    t->uniform_level = 2.f / 255.f;
    t->min_events = 8;
    t->min_energy = 0.5f / 96.f;
    t->windows = 4;
    t->window_min_share = 0.05f;
    t->min_windows = 3;
    t->s_min = 1.1;
    t->s_max = 8.0;
    t->exact_below = 1.5;
    t->exact_rms_max = 1.0 / 255.0;
    t->exact_contrast_min = 10.0;
    t->exact_spacing_contrast_min = 11.0;
    t->exact_rms_against = 3.0 / 255.0;
    t->rho_acquire = 0.60;
    t->rho_hold = 0.45;
    t->rho_decisive = 0.70;
    t->rho_against = 0.20;
    t->origin_tolerance = 0.12;
    t->hold_phase_tolerance = 0.15;
    t->fit_rms_max = 0.06;
    t->fit_rms_decisive = 0.03;
    t->off_grid_max = 0.10;
    t->duplicate_share = 0.02f;
    t->duplicate_level = 1.f / 255.f;
    t->lock_frames = 2;
    t->lock_frames_doubtful = 3;
    t->refine_frames = 2;
    t->span_change_frames = 2;
    t->bob_pairs = 4;
    t->bob_tolerance = 0.15;
    t->bob_hold_ns = 1000000000;
    t->snap_back_ns = 1000000000;
    t->verify_frames = 6;
}

/* ---- Events ----------------------------------------------------------------------------------- */

/* events(): second-difference energy at texel centres (bilinear knots), or first-difference energy
 * at texel boundaries (plateau steps). Indices next to the span's edges are left out: their
 * differences reach into the bars. */
static void events_of(const pg_profile* p, pg_span span, pg_grid_type type, pg_events* ev) {
    int j;
    ev->count = 0;
    ev->total = 0.0;
    if (type == PG_BILINEAR) {
        for (j = span.start + 1; j < span.end - 1; j++) {
            if (p->e[j] > 0.f) {
                ev->pos[ev->count] = j + 0.5;
                ev->weight[ev->count] = p->e[j];
                ev->count++;
                ev->total += p->e[j];
            }
        }
    } else {
        for (j = span.start; j < span.end - 1; j++) {
            if (p->f[j] > 0.f) {
                ev->pos[ev->count] = j + 1.0;
                ev->weight[ev->count] = p->f[j];
                ev->count++;
                ev->total += p->f[j];
            }
        }
    }
}

static pg_cplx comb(const pg_events* ev, double freq, int begin, int end) {
    pg_cplx z = cplx(0.0, 0.0);
    int i;
    for (i = begin; i < end; i++) {
        const double a = -kTwoPi * freq * ev->pos[i];
        const double w = ev->weight[i];
        z.re += w * cos(a);
        z.im += w * sin(a);
    }
    return z;
}

/* modelResponse(): the mean response of a perfect grid's events at its own frequency, relative to
 * the event positions. Its magnitude normalises coherence so a perfect grid gives 1, and its phase
 * is the measurement's bias. */
static pg_cplx model_response(pg_span span, pg_grid_type type, double s, double origin) {
    const double f = 1.0 / s;
    const double lo = span.start + 1.0;
    const double hi = span.end - 1.0;
    const double half = type == PG_BILINEAR ? 0.5 : 0.0;
    const int k0 = (int)ceil((lo - origin) / s - half);
    const int k1 = (int)floor((hi - origin) / s - half);
    int count, samples, i;
    pg_cplx sum = cplx(0.0, 0.0);
    if (k1 < k0) return sum;
    count = k1 - k0 + 1;
    samples = pg_mini(count, 64);
    for (i = 0; i < samples; i++) {
        const int k = k0 + (int)(((int64_t)i * count) / samples);
        if (type == PG_BILINEAR) {
            const double c = origin + (k + 0.5) * s;
            const double d = c - 0.5;
            const double tau = d - floor(d);
            const pg_cplx p1 = cplx_polar1(kTwoPi * f * tau);
            const pg_cplx p2 = cplx_polar1(-kTwoPi * f * (1.0 - tau));
            const double ar = (1.0 - tau) * p1.re, ai = (1.0 - tau) * p1.im;
            const double br = tau * p2.re, bi = tau * p2.im;
            sum.re += ar + br;
            sum.im += ai + bi;
        } else {
            /* The texel whose centre is on a boundary shows the pixel that starts there. */
            const double b = origin + k * s;
            const double e = ceil(b - 0.5);
            const pg_cplx p1 = cplx_polar1(-kTwoPi * f * (e - b));
            sum.re += p1.re;
            sum.im += p1.im;
        }
    }
    sum.re = sum.re / (double)samples;
    sum.im = sum.im / (double)samples;
    return sum;
}

/* originFrom(): the grid origin a comb sum implies, nearest to hint. */
static double origin_from(pg_cplx z, pg_cplx model, pg_grid_type type, double s, double hint) {
    double o = (cplx_arg(model) - cplx_arg(z)) / kTwoPi;
    if (type == PG_BILINEAR) o -= 0.5;
    o *= s;
    return hint + s * wrap((o - hint) / s);
}

/* offGridShare(): the share of the events' energy farther than a texel from the grid's event
 * positions. */
static double off_grid_share(const pg_events* ev, pg_grid_type type, double s, double origin) {
    const double tolerance = 1.0;
    double base, off = 0.0;
    int i;
    if (ev->total <= 0.0) return 1.0;
    base = origin + (type == PG_BILINEAR ? 0.5 * s : 0.0);
    for (i = 0; i < ev->count; i++) {
        const double x = ev->pos[i];
        const double nearest = base + s * round((x - base) / s);
        if (fabs(x - nearest) > tolerance + 1e-6) off += ev->weight[i];
    }
    return off / ev->total;
}

/* isDoubleBilinear(): a bilinear grid of exactly 2 texels per pixel puts every knot halfway between
 * two texel centres, so the comb cannot see it; pairCoherence measures it instead. */
static int is_double_bilinear(pg_grid_type type, double s) { return type == PG_BILINEAR && fabs(s - 2.0) <= 0.002; }

static pg_coherence coherence_default(void) {
    pg_coherence c;
    c.rho = 0.0;
    c.origin = 0.0;
    c.phase_error = 0.0;
    c.off_grid = 1.0;
    c.energy = 0.0;
    return c;
}

/* pairCoherence(). windows_agree says whether every window of the span picks the same pairs, mismatch
 * (may be NULL) the share of the pairs' energy by which their two halves differ; both are left as they
 * were when there is no energy on either parity. */
static pg_coherence pair_coherence(const pg_profile* p, pg_span span, double hint, const pg_tuning* t,
                                   int* windows_agree, double* mismatch) {
    pg_coherence c = coherence_default();
    const int w = tuning_windows(t);
    double diff[2 * PG_MAX_WINDOWS], sum[2 * PG_MAX_WINDOWS];
    double total = 0.0;
    double d[2] = {0.0, 0.0}, s2[2] = {0.0, 0.0};
    double sigma[2], other;
    int best, q, i, j, windows = 0, agreeing = 0;
    for (i = 0; i < 2 * w; i++) diff[i] = sum[i] = 0.0;
    for (j = span.start + 1; j + 1 < span.end - 1; j++) {
        const double a = p->e[j], b = p->e[j + 1];
        int win;
        if (a <= 0.0 && b <= 0.0) continue;
        q = j & 1;
        win = pg_mini(w - 1, (j - span.start) * w / span_length(span));
        diff[q * w + win] += fabs(a - b);
        sum[q * w + win] += a + b;
        total += a + b;
    }
    for (q = 0; q < 2; q++)
        for (i = 0; i < w; i++) {
            d[q] += diff[q * w + i];
            s2[q] += sum[q * w + i];
        }
    c.energy = total / 2.0;
    if (s2[0] <= 0.0 || s2[1] <= 0.0) return c;
    sigma[0] = 1.0 - d[0] / s2[0];
    sigma[1] = 1.0 - d[1] / s2[1];
    best = sigma[1] > sigma[0] ? 1 : 0;
    other = sigma[1 - best];
    if (mismatch) *mismatch = 1.0 - sigma[best];
    c.rho = other < 1.0 ? pg_clampd((sigma[best] - other) / (1.0 - other), 0.0, 1.0) : 0.0;
    /* Pairs (j, j + 1) with j of the best parity straddle the knot at j + 1 = origin + 2k + 1. */
    c.origin = best + 2.0 * round((hint - best) / 2.0);
    c.phase_error = wrap((c.origin - hint) / 2.0);
    c.off_grid = 0.0;
    for (i = 0; i < w; i++) {
        const double sb = sum[best * w + i], so = sum[(1 - best) * w + i];
        if (sb + so < 2.0 * t->window_min_share * total || sb <= 0.0 || so <= 0.0) continue;
        windows++;
        agreeing += 1.0 - diff[best * w + i] / sb > 1.0 - diff[(1 - best) * w + i] / so;
    }
    *windows_agree = windows >= t->min_windows && agreeing == windows;
    return c;
}

/* measureEvents(). */
static pg_coherence measure_events(const pg_events* ev, pg_span span, pg_grid_type type, double s, double hint) {
    pg_coherence c = coherence_default();
    pg_cplx z, model;
    double origin, m;
    int it;
    c.energy = ev->total;
    if (ev->total <= 0.0 || s <= 0.0) return c;
    z = comb(ev, 1.0 / s, 0, ev->count);
    origin = hint;
    model = model_response(span, type, s, origin);
    for (it = 0; it < 2; it++) {
        origin = origin_from(z, model, type, s, hint);
        model = model_response(span, type, s, origin);
    }
    m = cplx_abs(model);
    c.rho = m > 0.05 ? cplx_abs(z) / (ev->total * m) : 0.0;
    c.origin = origin;
    c.phase_error = wrap((origin - hint) / s);
    c.off_grid = off_grid_share(ev, type, s, origin);
    return c;
}

/* fft(): in place, radix 2, n a power of two. */
static void fft(double* re, double* im, int n) {
    int i, j, len, k;
    for (i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            double tr = re[i], ti = im[i];
            re[i] = re[j];
            im[i] = im[j];
            re[j] = tr;
            im[j] = ti;
        }
    }
    for (len = 2; len <= n; len <<= 1) {
        const pg_cplx w = cplx_polar1(-kTwoPi / (double)len);
        for (i = 0; i < n; i += len) {
            pg_cplx wk = cplx(1.0, 0.0);
            for (k = 0; k < len / 2; k++) {
                const int a = i + k, b = i + k + len / 2;
                const double ur = re[a], ui = im[a];
                const double vr = re[b] * wk.re - im[b] * wk.im;
                const double vi = re[b] * wk.im + im[b] * wk.re;
                const double wr = wk.re * w.re - wk.im * w.im;
                const double wi = wk.re * w.im + wk.im * w.re;
                re[a] = ur + vr;
                im[a] = ui + vi;
                re[b] = ur - vr;
                im[b] = ui - vi;
                wk.re = wr;
                wk.im = wi;
            }
        }
    }
}

#define PG_MAX_PEAKS 16

/* The events' spectrum (Spectrum): each bin's squared magnitude, up to the Nyquist bin, in one of the
 * workspace's power arrays. */
typedef struct {
    const double* power;
    int n;
    double total;
} pg_spectrum;

/* spectrum(). */
static pg_spectrum spectrum_of(const pg_events* ev, pg_span span, pg_workspace* ws, double* power) {
    pg_spectrum sp;
    int n = 256, i, m;
    double* re = ws->fft_re;
    double* im = ws->fft_im;
    sp.power = power;
    sp.n = 0;
    sp.total = ev->total;
    if (ev->total <= 0.0) return sp;
    while (n < 4 * pg_maxi(span_length(span), 1)) n <<= 1;
    if (n > 4 * PG_MAX_LEN) return sp; /* never: a span is at most PG_MAX_LEN long */
    for (i = 0; i < n; i++) re[i] = im[i] = 0.0;
    for (i = 0; i < ev->count; i++) {
        const size_t idx = (size_t)floor(ev->pos[i]) - (size_t)span.start;
        if (idx < (size_t)n) re[idx] += ev->weight[i];
    }
    fft(re, im, n);
    sp.n = n;
    /* std::norm: re * re + im * im. */
    for (m = 0; m <= n / 2; m++) power[m] = re[m] * re[m] + im[m] * im[m];
    return sp;
}

/* spectrumPeaks(): peaks of at least `share` of the events' energy between frequencies f_lo and f_hi
 * (cycles per texel, bins a little wider), strongest first, as magnitudes and frequencies; 16 at most
 * (a stable descending insert keeps the 16 strongest). Returns their count. */
static int spectrum_peaks(const pg_spectrum* sp, double f_lo, double f_hi, double share, double* mag_out,
                          double* freq_out) {
    int found = 0, m, i, lo, hi;
    double floor_power;
    const double* p = sp->power;
    if (sp->n == 0) return 0;
    lo = pg_maxi(2, (int)ceil(sp->n * f_lo) - 1);
    hi = pg_mini(sp->n / 2 - 2, (int)floor(sp->n * f_hi) + 1);
    floor_power = share * sp->total * share * sp->total;
    for (m = lo; m <= hi; m++) {
        double y0, y1, y2, den, delta, freq;
        int at;
        if (p[m] < p[m - 1] || p[m] < p[m + 1] || p[m] < floor_power) continue;
        y0 = sqrt(p[m - 1]);
        y1 = sqrt(p[m]);
        y2 = sqrt(p[m + 1]);
        den = y0 - 2.0 * y1 + y2;
        delta = den < 0.0 ? pg_clampd(0.5 * (y0 - y2) / den, -0.5, 0.5) : 0.0;
        freq = (m + delta) / (double)sp->n;
        at = found;
        while (at > 0 && mag_out[at - 1] < y1) at--;
        if (at >= PG_MAX_PEAKS) continue;
        for (i = pg_mini(found, PG_MAX_PEAKS - 1); i > at; i--) {
            mag_out[i] = mag_out[i - 1];
            freq_out[i] = freq_out[i - 1];
        }
        mag_out[at] = y1;
        freq_out[at] = freq;
        if (found < PG_MAX_PEAKS) found++;
    }
    return found;
}

/* gridPeaks(): frequencies where the spectrum peaks, strongest first, for grids of s_floor to s_max
 * texels per pixel. Returns their count. */
static int grid_peaks(const pg_spectrum* sp, const pg_tuning* t, double s_floor, double* out) {
    double mag[PG_MAX_PEAKS];
    return spectrum_peaks(sp, 1.0 / t->s_max, 1.0 / s_floor, 0.15, mag, out);
}

/* foldPeaks(): grids of s_min to exact_below texels per pixel, found through their mirror peaks (f and
 * 1 - f look the same to the spectrum), appended as (share of the events' energy, frequency): weaker
 * peaks count here, as the exact fit decides them. */
static int fold_peaks(const pg_spectrum* sp, const pg_tuning* t, double* strength, double* freq, int count) {
    double mag[PG_MAX_PEAKS], f[PG_MAX_PEAKS];
    int n, i;
    if (!(t->s_min < t->exact_below) || sp->total <= 0.0) return count;
    n = spectrum_peaks(sp, 1.0 - 1.02 / t->s_min, 1.0 - 1.0 / t->exact_below, 0.05, mag, f);
    for (i = 0; i < n; i++) {
        strength[count] = mag[i] / sp->total;
        freq[count] = 1.0 - f[i];
        count++;
    }
    return count;
}

/* How a grid's events split between the two texels (bilinear knots) or texel boundaries (steps)
 * around each event position (Split in the C++). */
typedef struct {
    double excess;
    double deficit;
    double origin;
    double widen; /* the ramp widening the split was scored with (sharp bilinear only) */
} pg_split;

static const double kSplitNoise = 0.02;
/* How much wider than one texel a sharp bilinear ramp may be, per side (kMaxRampWiden). */
static const double kMaxRampWiden = 0.08;
/* The deficit a split scored with a widened ramp may leave (kWidenedDeficitMax). */
static const double kWidenedDeficitMax = 0.02;
static const double kRampWidenStep = 0.02;

/* farShare(): the share of a step's energy on its farther texel boundary when the scaling ramps
 * linearly across 1 + 2 * widen texels centred on the native boundary. */
static double far_share(double tau, double widen) {
    double n, mid, prev, next, a, b;
    if (widen <= 0.0) return pg_mind(tau, 1.0 - tau);
    n = 1.0 + 2.0 * widen;
    mid = pg_clampd((1.0 + widen - tau) / n, 0.0, 1.0);
    prev = pg_maxd(0.0, widen - tau) / n;
    next = pg_mind(1.0, (2.0 + widen - tau) / n);
    a = mid - prev;
    b = next - mid;
    return pg_mind(a, b) / pg_maxd(a + b, 1e-9);
}

/* splitAt(). */
static pg_split split_at(const float* w, int lo, int hi, double first, double s, double widen) {
    pg_split r;
    double excess = 0.0, deficit = 0.0, total = 0.0;
    int k;
    r.excess = r.deficit = 0.0;
    r.origin = 0.0;
    r.widen = 0.0;
    for (k = 0;; k++) {
        const double x = first + k * s;
        const int j = (int)floor(x);
        double tau, a, b, farther, expected;
        if (j + 1 >= hi) break;
        if (j < lo) continue;
        tau = x - j;
        a = w[j];
        b = w[j + 1];
        farther = tau <= 0.5 ? b : a;
        expected = far_share(tau, widen) * (a + b);
        /* Rounding noise can tip an even split by a little. */
        excess += pg_maxd(0.0, farther - expected - kSplitNoise * (a + b));
        deficit += pg_maxd(0.0, expected - farther);
        total += a + b;
    }
    if (total > 0.0) {
        r.excess = excess / total;
        r.deficit = deficit / total;
    }
    return r;
}

/* bestSplit(): the split at the grid's origin, searched over +-0.15 texel, minimising excess
 * (bilinear) or excess + deficit (sharp bilinear, which also searches the ramp's width). */
static pg_split best_split(const pg_profile* p, pg_span span, const pg_grid* g, int with_deficit, int allow_widen) {
    pg_split best;
    double best_score = 1e9;
    const int widen_steps = g->type == PG_BILINEAR || !allow_widen ? 0 : (int)lround(kMaxRampWiden / kRampWidenStep);
    int i, wi;
    best.excess = 1.0;
    best.deficit = 1.0;
    best.origin = g->origin;
    best.widen = 0.0;
    for (i = -6; i <= 6; i++) {
        const double o = g->origin + 0.025 * i;
        for (wi = 0; wi <= widen_steps; wi++) {
            const double widen = kRampWidenStep * wi;
            const pg_split r = g->type == PG_BILINEAR
                                   ? split_at(p->e, span.start + 1, span.end - 1, o + 0.5 * g->s - 0.5, g->s, 0.0)
                                   : split_at(p->f, span.start, span.end - 1, o - 1.0, g->s, widen);
            /* A widened model is scored on both sides: it only lowers excess by raising deficit. */
            const double score = r.excess + (with_deficit || wi > 0 ? r.deficit : 0.0) + 1e-4 * abs(i) + 1e-4 * wi;
            if (score < best_score) {
                best_score = score;
                best = r;
                best.origin = o;
                best.widen = widen;
            }
        }
    }
    return best;
}

/* Nearest scaling moves native boundary b to texel boundary e = ceil(b - 1/2) (EdgeFit). */
typedef struct {
    double origin;
    double off;
} pg_edge_fit;

/* offEdgesAt(). */
static double off_edges_at(const pg_events* ev, double s, double origin) {
    double off = 0.0;
    int i;
    if (ev->total <= 0.0) return 1.0;
    for (i = 0; i < ev->count; i++) {
        const double e = ev->pos[i];
        const double k = round((e - origin) / s);
        const double b = origin + k * s;
        if (!(e - 0.5 - 1e-6 < b && b <= e + 0.5 + 1e-6)) off += ev->weight[i];
    }
    return off / ev->total;
}

/* The C++'s comparator: by position, then the larger weight first. Equal keys are equal entries. */
static int edge_end_cmp(const void* pa, const void* pb) {
    const pg_edge_end* a = (const pg_edge_end*)pa;
    const pg_edge_end* b = (const pg_edge_end*)pb;
    if (a->x < b->x) return -1;
    if (b->x < a->x) return 1;
    if (a->w > b->w) return -1;
    if (b->w > a->w) return 1;
    return 0;
}

/* fitEdges(). */
static pg_edge_fit fit_edges(const pg_events* ev, double s, double hint, pg_workspace* ws) {
    pg_edge_fit fit;
    pg_edge_end* ends = ws->ends;
    double cur = 0.0, best = 0.0;
    int i, count = 0;
    fit.origin = hint;
    fit.off = 1.0;
    if (ev->total <= 0.0) return fit;
    for (i = 0; i < ev->count; i++) {
        const double e = ev->pos[i];
        const double k = round((e - hint) / s);
        ends[count].x = e - 0.5 - k * s;
        ends[count].w = ev->weight[i];
        count++;
        ends[count].x = e + 0.5 - k * s + 1e-6;
        ends[count].w = -ev->weight[i];
        count++;
    }
    qsort(ends, (size_t)count, sizeof(ends[0]), edge_end_cmp);
    for (i = 0; i + 1 < count; i++) {
        cur += ends[i].w;
        if (ends[i].w > 0.0 && cur > best + 1e-12) {
            best = cur;
            fit.origin = 0.5 * (ends[i].x + ends[i + 1].x);
        }
    }
    fit.off = pg_maxd(0.0, 1.0 - best / ev->total);
    return fit;
}

typedef struct {
    int ok;
    double freq;
    double rms;
} pg_fit;

/* phaseFit(): windowed phase regression: the comb's phase in each window of the span, against
 * position. The slope corrects the frequency; the residual says whether one grid runs through the
 * whole span. */
static pg_fit phase_fit(const pg_events* ev, pg_span span, double freq, const pg_tuning* t) {
    pg_fit fit;
    const int w = tuning_windows(t);
    int iter;
    fit.ok = 0;
    fit.freq = 0.0;
    fit.rms = 1.0;
    for (iter = 0; iter < 3; iter++) {
        double xs[PG_MAX_WINDOWS], phis[PG_MAX_WINDOWS], wts[PG_MAX_WINDOWS];
        int count = 0, begin = 0, i;
        double sw = 0, sx = 0, sy = 0, mx, my, sxx = 0, sxy = 0, slope, res = 0.0;
        for (i = 0; i < w; i++) {
            const double edge = span.start + span_length(span) * (i + 1) / (double)w;
            int end = begin;
            double sum_w = 0.0, sum_x = 0.0;
            while (end < ev->count && (ev->pos[end] < edge || i == w - 1)) {
                sum_w += ev->weight[end];
                sum_x += ev->weight[end] * ev->pos[end];
                end++;
            }
            if (sum_w >= t->window_min_share * ev->total) {
                const pg_cplx z = comb(ev, freq, begin, end);
                if (cplx_abs(z) > 1e-12) {
                    xs[count] = sum_x / sum_w;
                    phis[count] = cplx_arg(z) / kTwoPi;
                    wts[count] = cplx_abs(z);
                    count++;
                }
            }
            begin = end;
        }
        if (count < t->min_windows) {
            fit.ok = 0;
            fit.freq = 0.0;
            fit.rms = 1.0;
            return fit;
        }
        for (i = 1; i < count; i++) phis[i] = phis[i - 1] + wrap(phis[i] - phis[i - 1]);
        for (i = 0; i < count; i++) {
            sw += wts[i];
            sx += wts[i] * xs[i];
            sy += wts[i] * phis[i];
        }
        mx = sx / sw;
        my = sy / sw;
        for (i = 0; i < count; i++) {
            sxx += wts[i] * (xs[i] - mx) * (xs[i] - mx);
            sxy += wts[i] * (xs[i] - mx) * (phis[i] - my);
        }
        slope = sxx > 0 ? sxy / sxx : 0.0; /* cycles per texel */
        for (i = 0; i < count; i++) {
            const double r = phis[i] - (my + slope * (xs[i] - mx));
            res += wts[i] * r * r;
        }
        fit.rms = sqrt(res / sw);
        /* phase(x) = c - (freq - true) x, in cycles */
        freq += slope;
        fit.freq = freq;
        fit.ok = 1;
        if (fabs(slope) * span_length(span) < 1e-4) break;
    }
    return fit;
}

typedef struct {
    pg_grid grid;
    double rho;
    double rms;
    double off_grid;
    /* A fine-stage try at 1 / fraction of a coarse grid's spacing that didn't confirm (1: the coarse
     * grid itself, under 2 texels per pixel, as a sharp grid only). */
    int fraction;
} pg_candidate;

/* placeOnSpan(): native pixel 0 starts at the span's start when the measured phase agrees with the
 * span's edges. Returns whether both edges agree. */
static int place_on_span(pg_grid* g, pg_span span, double tolerance) {
    const double ka = (span.start - g->origin) / g->s;
    const double kb = (span.end - g->origin) / g->s;
    const double k0 = round(ka), k1 = round(kb);
    const int agree = fabs(ka - k0) <= tolerance && fabs(kb - k1) <= tolerance;
    g->origin += k0 * g->s;
    g->n = (int)(k1 - k0);
    return agree;
}

/* ---- Profiles --------------------------------------------------------------------------------- */

int pg_profile_resize(pg_profile* p, int n) {
    if (n < 0 || n > PG_MAX_LEN) {
        p->n = 0;
        return 0;
    }
    p->n = n;
    memset(p->e, 0, sizeof(float) * (size_t)n);
    memset(p->f, 0, sizeof(float) * (size_t)n);
    memset(p->max_r, 0, sizeof(float) * (size_t)n);
    memset(p->max_g, 0, sizeof(float) * (size_t)n);
    memset(p->max_b, 0, sizeof(float) * (size_t)n);
    memset(p->range, 0, sizeof(float) * (size_t)n);
    p->line_count = 0;
    p->asked = 0;
    return 1;
}

/* Kept for the duplicate test, without the raw lines (it doesn't read them). */
static void profile_copy(pg_profile* dst, const pg_profile* src) {
    const size_t bytes = sizeof(float) * (size_t)src->n;
    dst->n = src->n;
    memcpy(dst->e, src->e, bytes);
    memcpy(dst->f, src->f, bytes);
    memcpy(dst->max_r, src->max_r, bytes);
    memcpy(dst->max_g, src->max_g, bytes);
    memcpy(dst->max_b, src->max_b, bytes);
    memcpy(dst->range, src->range, bytes);
    dst->lines = NULL;
    dst->line_count = 0;
    dst->asked = 0;
}

int pg_sample_line(int r, int lines, int across) {
    return pg_mini(across - 1, (int)floor((r + 0.5) * across / lines));
}

int pg_exact_line(int l, int lines, int across) { return pg_sample_line(l, lines, across); }

/* lineCount(). */
static int line_count_of(const pg_profile* p) { return p->n > 0 && p->lines != NULL ? p->line_count : 0; }

static float px_of(const uint8_t* rgba, size_t row_bytes, int left, int top, int x, int y, int c) {
    return rgba[(size_t)(top + y) * row_bytes + (size_t)((left + x) * 4 + c)] / 255.f;
}

int pg_compute_profiles(const uint8_t* rgba, size_t row_bytes, int left, int top, int width, int height,
                        const pg_tuning* t, pg_profile* horizontal, pg_profile* vertical, int raw_lines) {
    const int lines = t->sample_lines;
    int axis, ok = 1;
    if (raw_lines > PG_EXACT_LINES) return 0;
    for (axis = 0; axis < 2; axis++) {
        pg_profile* p = axis == 0 ? horizontal : vertical;
        const int len = axis == 0 ? width : height;
        const int across = axis == 0 ? height : width;
        int j;
        if (p == NULL) continue;
        if (!pg_profile_resize(p, len)) {
            ok = 0;
            continue;
        }
        for (j = 0; j < len; j++) {
            const int jm = pg_maxi(j - 1, 0), jp = pg_mini(j + 1, len - 1);
            float e = 0.f, f = 0.f;
            float mx[3] = {0.f, 0.f, 0.f}, mn[3] = {1.f, 1.f, 1.f};
            int r, c;
            for (r = 0; r < lines; r++) {
                const int q = pg_sample_line(r, lines, across);
                for (c = 0; c < 3; c++) {
                    const float a = axis == 0 ? px_of(rgba, row_bytes, left, top, jm, q, c)
                                              : px_of(rgba, row_bytes, left, top, q, jm, c);
                    const float b = axis == 0 ? px_of(rgba, row_bytes, left, top, j, q, c)
                                              : px_of(rgba, row_bytes, left, top, q, j, c);
                    const float d = axis == 0 ? px_of(rgba, row_bytes, left, top, jp, q, c)
                                              : px_of(rgba, row_bytes, left, top, q, jp, c);
                    e += pg_maxf(0.f, fabsf(a - 2.f * b + d) - t->dead_zone2);
                    f += pg_maxf(0.f, fabsf(d - b) - t->dead_zone1);
                    mx[c] = pg_maxf(mx[c], b);
                    mn[c] = pg_minf(mn[c], b);
                }
            }
            p->e[j] = e / lines;
            p->f[j] = f / lines;
            p->max_r[j] = mx[0];
            p->max_g[j] = mx[1];
            p->max_b[j] = mx[2];
            p->range[j] = pg_max3f(mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]);
        }
        if (p->lines != NULL && raw_lines > 0) {
            int l, c;
            for (l = 0; l < raw_lines; l++) {
                const int q = pg_exact_line(l, raw_lines, across);
                for (c = 0; c < 3; c++)
                    for (j = 0; j < len; j++)
                        p->lines[((size_t)l * 3 + (size_t)c) * (size_t)len + (size_t)j] =
                            axis == 0 ? px_of(rgba, row_bytes, left, top, j, q, c) : px_of(rgba, row_bytes, left, top, q, j, c);
            }
            p->line_count = raw_lines;
        }
    }
    return ok;
}

float pg_half_to_float(uint16_t h) {
    const uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    uint32_t ex = (h >> 10) & 0x1fu;
    uint32_t mant = h & 0x3ffu;
    uint32_t bits;
    float out;
    if (ex == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            ex = 127 - 15 + 1;
            while (!(mant & 0x400u)) {
                mant <<= 1;
                ex--;
            }
            mant &= 0x3ffu;
            bits = sign | (ex << 23) | (mant << 13);
        }
    } else if (ex == 31) {
        bits = sign | 0x7f800000u | (mant << 13);
    } else {
        bits = sign | ((ex - 15 + 127) << 23) | (mant << 13);
    }
    memcpy(&out, &bits, sizeof(out));
    return out;
}

uint16_t pg_float_to_half(float f) {
    uint32_t bits;
    uint16_t sign;
    float a, m;
    long mant;
    int ex, e;
    memcpy(&bits, &f, sizeof(bits));
    sign = (uint16_t)((bits >> 16) & 0x8000u);
    a = fabsf(f);
    if (!(a < 65520.f)) return (uint16_t)(sign | 0x7bffu); /* the largest finite half */
    if (a < 6.103515625e-05f) {                             /* subnormal: units of 2^-24 */
        return (uint16_t)(sign | (uint16_t)lrintf(a * 16777216.f));
    }
    m = frexpf(a, &ex); /* a = m * 2^ex, m in [0.5, 1) */
    mant = lrintf((m * 2.f - 1.f) * 1024.f);
    e = ex - 1 + 15;
    if (mant == 1024) {
        mant = 0;
        e++;
    }
    if (e >= 31) return (uint16_t)(sign | 0x7bffu);
    return (uint16_t)(sign | (uint16_t)((e << 10) | mant));
}

static float clean_half(uint16_t h) {
    const float v = pg_half_to_float(h);
    return isfinite(v) ? pg_maxf(v, 0.f) : 0.f;
}

int pg_unpack_profiles(const uint16_t* rgba_f16, size_t row_bytes, int width, int height, pg_profile* horizontal,
                       pg_profile* vertical, int raw_lines) {
    int axis;
    if (rgba_f16 == NULL || width <= 0 || height <= 0 || width > PG_MAX_LEN || height > PG_MAX_LEN ||
        raw_lines < 0 || raw_lines > PG_EXACT_LINES || row_bytes < 4 * sizeof(uint16_t) * (size_t)pg_maxi(width, height))
        return 0;
    if (raw_lines > 0 && (horizontal->lines == NULL || vertical->lines == NULL)) return 0;
    for (axis = 0; axis < 2; axis++) {
        pg_profile* p = axis == 0 ? horizontal : vertical;
        const int len = axis == 0 ? width : height;
        const uint16_t* main_row = (const uint16_t*)((const uint8_t*)rgba_f16 + (size_t)(2 * axis) * row_bytes);
        const uint16_t* low_row = (const uint16_t*)((const uint8_t*)rgba_f16 + (size_t)(2 * axis + 1) * row_bytes);
        int j;
        pg_profile_resize(p, len);
        for (j = 0; j < len; j++) {
            p->e[j] = clean_half(main_row[4 * j + 0]);
            p->f[j] = clean_half(main_row[4 * j + 1]);
            p->range[j] = clean_half(main_row[4 * j + 2]);
            p->max_r[j] = clean_half(low_row[4 * j + 0]);
            p->max_g[j] = clean_half(low_row[4 * j + 1]);
            p->max_b[j] = clean_half(low_row[4 * j + 2]);
        }
        if (raw_lines > 0) {
            int l, c;
            for (l = 0; l < raw_lines; l++) {
                const uint16_t* line =
                    (const uint16_t*)((const uint8_t*)rgba_f16 + (size_t)(4 + axis * raw_lines + l) * row_bytes);
                for (c = 0; c < 3; c++)
                    for (j = 0; j < len; j++)
                        p->lines[((size_t)l * 3 + (size_t)c) * (size_t)len + (size_t)j] = clean_half(line[4 * j + c]);
            }
            p->line_count = raw_lines;
        }
    }
    return 1;
}

/* ---- The exact fit of the raw lines (grids under exact_below) --------------------------------- */

/* The raw lines the exact fits read, prepared once per frame and axis (FitLines): each line's channel
 * average (linear in the native values, so the exact models hold for it as for each channel, at a
 * third of the cost), only the lines with content in the span (more than rounding noise between
 * neighbouring texels), the most detailed first. The values live in the workspace. */
typedef struct {
    const double* v[PG_EXACT_LINES];
    int count;
    int lo;
    int hi;
} pg_fit_lines;

/* prepareLines(). */
static pg_fit_lines prepare_lines(const pg_profile* p, pg_span span, pg_workspace* ws) {
    pg_fit_lines lines;
    double energy[PG_EXACT_LINES];
    int order[PG_EXACT_LINES];
    int found = 0, l, j, i;
    const int n = p->n;
    const int count = line_count_of(p);
    lines.count = 0;
    lines.lo = span.start + 1;
    lines.hi = span.end - 1;
    if (count == 0 || lines.lo < 0 || lines.hi > n || lines.hi - lines.lo < 8) return lines;
    for (l = 0; l < count && l < PG_EXACT_LINES; l++) {
        const float* r = &p->lines[(size_t)l * 3 * (size_t)n];
        double* v = ws->fit_values[l];
        double e = 0.0;
        for (j = 0; j < n; j++) v[j] = ((double)r[j] + r[n + j] + r[2 * n + j]) / 3.0;
        for (j = lines.lo; j + 1 < lines.hi; j++) e += (v[j + 1] - v[j]) * (v[j + 1] - v[j]);
        if (e / (lines.hi - lines.lo - 1) >= 1.0 / (255.0 * 255.0)) {
            /* A stable descending insert (std::stable_sort by energy). */
            int at = found;
            while (at > 0 && energy[at - 1] < e) at--;
            for (i = found; i > at; i--) {
                energy[i] = energy[i - 1];
                order[i] = order[i - 1];
            }
            energy[at] = e;
            order[at] = l;
            found++;
        }
    }
    for (i = 0; i < found; i++) lines.v[i] = ws->fit_values[order[i]];
    lines.count = found;
    return lines;
}

/* mainBlock(): the main block of a span of content, without a small detached island at either end (an
 * overlay icon drawn outside the picture, as ARMSX2's pause icon above it): content at most an eighth
 * of the rest's length, apart from it by a run of at least PG_ISLAND_GAP black indices. */
#define PG_ISLAND_GAP 16

static int main_block_black(const pg_profile* p, int j, const pg_tuning* t) {
    return pg_max3f(p->max_r[j], p->max_g[j], p->max_b[j]) <= t->black_level;
}

static pg_span main_block(const pg_profile* p, pg_span s, const pg_tuning* t) {
    int side;
    for (side = 0; side < 2; side++) {
        const int len = span_length(s);
        /* The first run of PG_ISLAND_GAP black indices within the island's longest reach. */
        int run = 0, i = 1, island;
        for (; i < len && (i - run) * 9 <= len && run < PG_ISLAND_GAP; i++)
            run = main_block_black(p, side == 0 ? s.start + i : s.end - 1 - i, t) ? run + 1 : 0;
        if (run < PG_ISLAND_GAP) continue;
        island = i - run;
        while (i < len && main_block_black(p, side == 0 ? s.start + i : s.end - 1 - i, t)) i++;
        if (i >= len || island * 8 > len - i) continue;
        if (side == 0)
            s.start += i;
        else
            s.end -= i;
    }
    return s;
}

typedef struct {
    double sse;
    double dof;
} pg_fitted;

/* fitBilinearLine(): least squares of v over texels [lo, hi) as linear interpolation between native
 * centres o + (k + 1/2) s: the normal equations are tridiagonal (the Thomas algorithm). */
static void fit_bilinear_line(const double* v, int lo, int hi, double s, double o, pg_fitted* f, pg_workspace* ws) {
    const double inv = 1.0 / s;
    const double u0 = (lo + 0.5 - o) * inv - 0.5;
    const int m = hi - lo;
    const int k0 = floor_int(u0);
    const int n = floor_int(u0 + (m - 1) * inv) + 2 - k0;
    double *off, *diag, *rhs, *inv_d, *qs, *x;
    int* ks;
    const double* y;
    double sse = 0.0;
    int i;
    /* Never with s > 1 (n is at most m + 3); a fit that would not fit the scratch counts as no fit. */
    if (m <= 0 || n <= 0 || 4 * (size_t)n + (size_t)m > sizeof(ws->fit_scratch) / sizeof(ws->fit_scratch[0]) ||
        m > PG_MAX_LEN)
        return;
    off = ws->fit_scratch; /* the off-diagonal (symmetric) */
    diag = off + n;
    rhs = diag + n;
    inv_d = rhs + n;
    qs = inv_d + n;
    ks = ws->fit_k;
    y = v + lo;
    for (i = 0; i < 4 * n + m; i++) off[i] = 0.0;
    for (i = 0; i < n; i++) diag[i] = 1e-9;
    for (i = 0; i < m; i++) {
        const double u = u0 + i * inv;
        const int fl = floor_int(u);
        const int k = fl - k0;
        const double q = u - fl, p = 1.0 - q;
        ks[i] = k;
        qs[i] = q;
        diag[k] += p * p;
        diag[k + 1] += q * q;
        off[k] += p * q; /* between k and k + 1 */
        rhs[k] += p * y[i];
        rhs[k + 1] += q * y[i];
    }
    inv_d[0] = 1.0 / diag[0];
    for (i = 1; i < n; i++) {
        const double r = off[i - 1] * inv_d[i - 1];
        diag[i] -= r * off[i - 1];
        rhs[i] -= r * rhs[i - 1];
        inv_d[i] = 1.0 / diag[i];
    }
    x = rhs; /* back substitution in place */
    x[n - 1] *= inv_d[n - 1];
    for (i = n - 2; i >= 0; i--) x[i] = (x[i] - off[i] * x[i + 1]) * inv_d[i];
    for (i = 0; i < m; i++) {
        const int k = ks[i];
        const double q = qs[i];
        const double d = y[i] - (x[k] + q * (x[k + 1] - x[k]));
        sse += d * d;
    }
    f->sse += sse;
    f->dof += m - n;
}

/* fitSharpLine(): least squares of v over texels [lo, hi) as a sharp grid (sharp_texel): like the
 * bilinear fit, each texel shows one native or two, so the normal equations are tridiagonal. */
static void fit_sharp_line(const double* v, int lo, int hi, double s, double o, double ramp, int smooth, pg_fitted* f,
                           pg_workspace* ws) {
    const int m = hi - lo;
    const int k0 = floor_int((lo + 0.5 - o) / s) - 1;
    const int n = floor_int((hi - 0.5 - o) / s) + 2 - k0;
    double *off, *diag, *rhs, *inv_d, *qs, *x;
    int* ks;
    const double* y;
    int first = n, last = -1; /* the natives the texels show */
    /* sharp_texel, with its divisions hoisted out of the loop. */
    const double inv = 1.0 / s, inv_ramp = 1.0 / ramp, half_ramp = 0.5 * ramp;
    const double u0 = (lo + 0.5 - o) * inv;
    double sse = 0.0;
    int i;
    /* n is at most m + 4 with s > 1; a fit that would not fit the scratch counts as no fit. */
    if (m <= 0 || n <= 1 || 4 * (size_t)n + (size_t)m > sizeof(ws->fit_scratch) / sizeof(ws->fit_scratch[0]) ||
        m > PG_MAX_LEN)
        return;
    off = ws->fit_scratch;
    diag = off + n;
    rhs = diag + n;
    inv_d = rhs + n;
    qs = inv_d + n;
    ks = ws->fit_k;
    y = v + lo;
    for (i = 0; i < 4 * n + m; i++) off[i] = 0.0;
    for (i = 0; i < n; i++) diag[i] = 1e-9;
    for (i = 0; i < m; i++) {
        const double u = u0 + i * inv;
        const int b = floor_int(u + 0.5);
        const double d = (u - b) * s;
        int kk, k;
        double q, p;
        if (fabs(d) < half_ramp) {
            q = d * inv_ramp + 0.5;
            if (smooth) q = q * q * (3.0 - 2.0 * q);
            kk = b - 1;
        } else {
            kk = floor_int(u);
            q = 0.0;
        }
        k = pg_clampi(kk - k0, 0, n - 2);
        p = 1.0 - q;
        ks[i] = k;
        qs[i] = q;
        first = pg_mini(first, q < 1.0 ? k : k + 1);
        last = pg_maxi(last, q > 0.0 ? k + 1 : k);
        diag[k] += p * p;
        diag[k + 1] += q * q;
        off[k] += p * q;
        rhs[k] += p * y[i];
        rhs[k + 1] += q * y[i];
    }
    inv_d[0] = 1.0 / diag[0];
    for (i = 1; i < n; i++) {
        const double r = off[i - 1] * inv_d[i - 1];
        diag[i] -= r * off[i - 1];
        rhs[i] -= r * rhs[i - 1];
        inv_d[i] = 1.0 / diag[i];
    }
    x = rhs;
    x[n - 1] *= inv_d[n - 1];
    for (i = n - 2; i >= 0; i--) x[i] = (x[i] - off[i] * x[i + 1]) * inv_d[i];
    for (i = 0; i < m; i++) {
        const int k = ks[i];
        const double q = qs[i];
        const double d = y[i] - (x[k] + q * (x[k + 1] - x[k]));
        sse += d * d;
    }
    f->sse += sse;
    f->dof += m - pg_maxi(0, last - first + 1);
}

/* Model: the model a fit uses, a grid's type and a sharp one's ramps (modelOf, kPlateau). */
typedef struct {
    pg_grid_type type;
    double ramp;
    int smooth;
} pg_model;

static pg_model model_of(const pg_grid* g) {
    pg_model m;
    m.type = g->type;
    m.ramp = g->ramp;
    m.smooth = g->smooth;
    return m;
}

static pg_model model_plain(pg_grid_type type) {
    pg_model m;
    m.type = type;
    m.ramp = 0.0;
    m.smooth = 0;
    return m;
}

/* fitPlateauLine(): flat cells, each native pixel the mean of the texels whose centres it covers. */
static void fit_plateau_line(const double* v, int lo, int hi, double s, double o, pg_fitted* f) {
    const double inv = 1.0 / s;
    const double c0 = (lo + 0.5 - o) * inv;
    int j = lo, cells = 0;
    double sse = 0.0;
    int cell = floor_int(c0);
    while (j < hi) {
        int e = j, count;
        double sum = 0.0, sq = 0.0;
        while (e < hi && floor_int(c0 + (e - lo) * inv) == cell) {
            sum += v[e];
            sq += v[e] * v[e];
            e++;
        }
        count = e - j;
        sse += pg_maxd(0.0, sq - sum * sum / count);
        cells++;
        j = e;
        cell++;
    }
    f->sse += sse;
    f->dof += (hi - lo) - cells;
}

/* The lines searches run on (the most detailed), and the ones a held lock is checked on. */
#define PG_SEARCH_LINES 3
#define PG_HOLD_LINES 4
/* The fine stage's candidates, its quick screen and its full fits (kFoldCandidates, kScreenLines,
 * kScreenHalf, kScreenRmsFactor, kScreenContrastMin, kMaxFullFits). */
#define PG_FOLD_CANDIDATES 3
#define PG_SCREEN_LINES 2
#define PG_SCREEN_HALF 48
static const double kScreenRmsFactor = 3.0;
static const double kScreenContrastMin = 3.0;
#define PG_MAX_FULL_FITS 2
/* kStepDetail: the screen residual above which a grid's plateau and bilinear models leave step
 * detail: smooth content fits either to 0.11 / 255 at most, sharp-bilinear steps leave 0.8 / 255 and
 * more, true bilinear frames mostly 0.15 to 0.26 (up to 0.46: such a screen still gets its full fit,
 * in the sharp round, unless a sharp one fits twice as well). */
static const double kStepDetail = 0.4 / 255.0;
/* kExplained: a screen residual at the level of the frame's rounding: the model explains the lines. */
static const double kExplained = 0.2 / 255.0;
/* kDecisiveScreenContrast: a screen that much better than half a pixel off is decisive: its full fit
 * runs at once. */
static const double kDecisiveScreenContrast = 30.0;
/* kFractionContrast: how much worse a coarse grid must fit than a fraction of it the exact fit found,
 * for the fraction to be the frame's grid. */
static const double kFractionContrast = 12.0;

/* One line's fit on texels [a, b) as `model`. */
static void fit_line(const double* v, const pg_model* model, double s, double o, int a, int b, pg_fitted* f,
                     pg_workspace* ws) {
    if (model->type == PG_PLATEAU)
        fit_plateau_line(v, a, b, s, o, f);
    else if (model->type == PG_SHARP)
        fit_sharp_line(v, a, b, s, o, model->ramp, model->smooth, f, ws);
    else
        fit_bilinear_line(v, a, b, s, o, f, ws);
}

/* lineRms(): one line's residual per degree of freedom on texels [a, b). */
static double line_rms(const double* v, const pg_model* model, double s, double o, int a, int b, pg_workspace* ws) {
    pg_fitted f;
    f.sse = 0.0;
    f.dof = 0.0;
    fit_line(v, model, s, o, a, b, &f, ws);
    return f.dof > 0.0 ? sqrt(f.sse / f.dof) : 1.0;
}

/* LineFits: the first lines' fits to one grid, the best first. */
typedef struct {
    double key[PG_EXACT_LINES];
    pg_fitted per[PG_EXACT_LINES];
    int count;
} pg_line_fits;

/* fitLinesTo(): fits the lines after those `fits` has, up to the first `count`. */
static void fit_lines_to(const pg_fit_lines* lines, int count, const pg_model* model, double s, double o, int a, int b,
                         pg_line_fits* fits, pg_workspace* ws) {
    int l, i;
    count = pg_mini(count, lines->count);
    for (l = fits->count; l < count; l++) {
        pg_fitted f;
        double k;
        int at;
        f.sse = 0.0;
        f.dof = 0.0;
        fit_line(lines->v[l], model, s, o, a, b, &f, ws);
        k = f.dof > 0.0 ? f.sse / f.dof : 1.0;
        /* std::sort of up to 8 entries is an insertion sort: stable, ascending. */
        at = l;
        while (at > 0 && k < fits->key[at - 1]) at--;
        for (i = l; i > at; i--) {
            fits->key[i] = fits->key[i - 1];
            fits->per[i] = fits->per[i - 1];
        }
        fits->key[at] = k;
        fits->per[at] = f;
        fits->count = l + 1;
    }
}

/* worstQuarter(): the lines a residual leaves out: 1 of 3 or 4, 2 of 6 or 8. */
static int worst_quarter(int count) { return (count + 2) / 4; }

/* fitsRms(): the residual per degree of freedom of the lines but the `leave_out` worst. */
static double fits_rms(const pg_line_fits* fits, int leave_out) {
    double sse = 0.0, dof = 0.0;
    int i;
    for (i = 0; i < fits->count - leave_out; i++) {
        sse += fits->per[i].sse;
        dof += fits->per[i].dof;
    }
    return dof > 0.0 ? sqrt(sse / dof) : 1.0;
}

/* rmsOver(): the residual per degree of freedom over the first `count` lines on texels [a, b),
 * leaving out the worst quarter (an overlay drawn at the display's resolution spoils the lines it
 * crosses for every grid). `all`: every line (comparing two grids, where detail on one line only one
 * of them explains counts). */
static double rms_over(const pg_fit_lines* lines, int count, const pg_model* model, double s, double o, int a, int b,
                       int all, pg_workspace* ws) {
    pg_line_fits fits;
    fits.count = 0;
    fit_lines_to(lines, count, model, s, o, a, b, &fits, ws);
    return fits_rms(&fits, all ? 0 : worst_quarter(fits.count));
}

/* edgeOrigin(): nearest scaling allows only a narrow range of origins, which a search in steps can
 * miss: its steps fix the range (fitEdges), and the origin is its middle. */
static double edge_origin(const pg_profile* p, int a, int b, double s, double hint, pg_workspace* ws) {
    events_of(p, make_span(a - 1, b + 1), PG_PLATEAU, &ws->scratch);
    return fit_edges(&ws->scratch, s, hint, ws).origin;
}

/* scanOrigin(): the best bilinear (or sharp: `model`) origin among from + i * step * s, |i| <= steps,
 * on texels [a, b), then between the steps by a parabola through the best and its neighbours. rms and
 * worst (may be NULL): the residuals at the best step and at the worst. */
static double scan_origin(const pg_fit_lines* lines, int count, double s, double from, int steps, double step, int a,
                          int b, double* rms, double* worst, const pg_model* model, pg_workspace* ws) {
    double e[13];
    int at = 0, high = 0, i;
    double offset = 0.0;
    if (steps > 6) steps = 6;
    for (i = -steps; i <= steps; i++) {
        e[i + steps] = rms_over(lines, count, model, s, from + step * i * s, a, b, 0, ws);
        if (e[i + steps] < e[at]) at = i + steps;
        if (e[i + steps] > e[high]) high = i + steps;
    }
    if (at > 0 && at < 2 * steps) {
        const double l = e[at - 1], m = e[at], r = e[at + 1];
        const double den = l - 2.0 * m + r;
        if (den > 1e-12) offset = pg_clampd(0.5 * (l - r) / den, -0.5, 0.5);
    }
    if (rms) *rms = e[at];
    if (worst) *worst = e[high];
    return from + step * (at - steps + offset) * s;
}

/* searchOrigin(): a whole period in steps of 0.08 of a pixel, then every 0.02 around the best. Returns
 * how much the texels say about the origin, for acquire_fit's line through the windows: more the worse
 * the worst step fits and the better the best one does. 0, without the second scan, for a flat or
 * smooth part of the picture (plain sky, the empty side of a menu): every origin fits it to the
 * frame's rounding. rms: the residual at the origin found. */
static double search_origin(const pg_fit_lines* lines, double s, double from, int a, int b, double floor_rms,
                            double* origin, double* rms, const pg_model* model, pg_workspace* ws) {
    double best = 0.0, worst = 0.0;
    const double coarse = scan_origin(lines, PG_SEARCH_LINES, s, from, 6, 0.08, a, b, &best, &worst, model, ws);
    if (worst <= kExplained || (best <= kStepDetail && worst <= 2.0 * best)) return 0.0;
    *origin = scan_origin(lines, PG_SEARCH_LINES, s, coarse, 2, 0.02, a, b, &best, NULL, model, ws);
    *rms = best;
    return worst * worst / (best * best + floor_rms * floor_rms);
}

/* screenLines(): of the windows of 2 * PG_SCREEN_HALF texels at a quarter, half and three quarters of
 * the span, the one where the lines have the most detail, and its PG_SCREEN_LINES most detailed
 * lines. */
static pg_fit_lines screen_lines(const pg_fit_lines* lines) {
    pg_fit_lines out;
    double best_detail = -1.0;
    int q;
    out.count = 0;
    out.lo = 0;
    out.hi = 0;
    if (lines->count == 0) return out;
    for (q = 1; q <= 3; q++) {
        const int middle = lines->lo + (lines->hi - lines->lo) * q / 4;
        const int a = pg_maxi(lines->lo, middle - PG_SCREEN_HALF);
        const int b = pg_mini(lines->hi, middle + PG_SCREEN_HALF);
        double detail[PG_EXACT_LINES];
        int idx[PG_EXACT_LINES];
        int l, j, i, n = 0;
        double total = 0.0;
        for (l = 0; l < lines->count; l++) {
            const double* v = lines->v[l];
            double e = 0.0;
            int at;
            for (j = a; j + 1 < b; j++) e += (v[j + 1] - v[j]) * (v[j + 1] - v[j]);
            at = n; /* stable, descending */
            while (at > 0 && detail[at - 1] < e) at--;
            for (i = n; i > at; i--) {
                detail[i] = detail[i - 1];
                idx[i] = idx[i - 1];
            }
            detail[at] = e;
            idx[at] = l;
            n++;
        }
        for (i = 0; i < PG_SCREEN_LINES && i < n; i++) total += detail[i];
        if (total <= best_detail) continue;
        best_detail = total;
        out.count = 0;
        out.lo = a;
        out.hi = b;
        for (i = 0; i < PG_SCREEN_LINES && i < n; i++) out.v[out.count++] = lines->v[idx[i]];
    }
    return out;
}

static pg_exact exact_default(void) {
    pg_exact r;
    r.ok = 0;
    r.measured = 0;
    r.rms = 1.0;
    r.contrast = 0.0;
    r.origin = 0.0;
    r.s = 0.0;
    r.spacing_contrast = 0.0;
    r.past_flat = 0;
    return r;
}

/* screenFit(): the quick screen, on screen_lines: the best origin and its residual, and how much
 * worse half a pixel off fits. */
static pg_exact screen_fit(const pg_profile* p, const pg_fit_lines* lines, const pg_grid* g, pg_workspace* ws) {
    pg_exact r = exact_default();
    const int a = lines->lo, b = lines->hi;
    int flat;
    pg_model model;
    r.s = g->s;
    r.origin = g->origin;
    if (lines->count < 1 || b - a < 8) return r;
    r.measured = 1;
    model = model_of(g);
    flat = g->type == PG_PLATEAU;
    r.origin = flat ? edge_origin(p, a, b, g->s, g->origin, ws)
                    : scan_origin(lines, PG_SCREEN_LINES, g->s, g->origin, 6, 0.08, a, b, NULL, NULL, &model, ws);
    r.rms = rms_over(lines, PG_SCREEN_LINES, &model, g->s, r.origin, a, b, 0, ws);
    r.contrast = rms_over(lines, PG_SCREEN_LINES, &model, g->s, r.origin + 0.5 * g->s, a, b, 0, ws) /
                 pg_maxd(r.rms, 0.05 / 255.0);
    return r;
}

/* WindowLine: the straight line through the best origins of acquire_fit's windows. */
typedef struct {
    double x, d;  /* its middle */
    double slope; /* the drift per texel */
} pg_window_line;

/* windowLine(): through the origins d at x, each counting by its weight. */
static pg_window_line window_line(const double* x, const double* d, const double* weights, int count) {
    pg_window_line r;
    double sw = 0, sx = 0, sd = 0, sxx = 0, sxd = 0;
    int i;
    r.x = r.d = r.slope = 0.0;
    if (count < 1) return r;
    for (i = 0; i < count; i++) {
        sw += weights[i];
        sx += weights[i] * x[i];
        sd += weights[i] * d[i];
    }
    r.x = sx / sw;
    r.d = sd / sw;
    for (i = 0; i < count; i++) {
        sxx += weights[i] * (x[i] - r.x) * (x[i] - r.x);
        sxd += weights[i] * (x[i] - r.x) * (d[i] - r.d);
    }
    if (sxx > 0.0) r.slope = sxd / sxx;
    return r;
}

/* linesApart(): how far two such lines are from each other at x. */
static double lines_apart(const pg_window_line* p, const pg_window_line* q, double x) {
    return fabs(p->d + p->slope * (x - p->x) - (q->d + q->slope * (x - q->x)));
}

/* kFlatPull: how far, in native pixels, weighing the windows by their residuals alone may move an end of
 * that line before the grid counts as found past a flat part. Pictures whose grid is found that way too
 * gave up to 0.016, the others 0.032 or more. */
static const double kFlatPull = 0.02;

/* acquireFit(): a grid on acquisition: the spacing and origin from the origins that fit best in
 * windows across the span, then the residual over every line, how much worse half a pixel off fits,
 * and how much worse a spacing a pixel off over the span fits. Each test only when the ones before it
 * pass. */
static pg_exact acquire_fit(const pg_profile* p, const pg_fit_lines* lines, const pg_grid* g, const pg_tuning* t,
                            pg_workspace* ws) {
    pg_exact r = exact_default();
    const int lo = lines->lo, hi = lines->hi;
    const double floor_rms = 0.05 / 255.0;
    int flat, windows;
    double s, origin, best, pivot, k, worse;
    int di;
    pg_model model;
    const pg_model plateau_model = model_plain(PG_PLATEAU);
    r.s = g->s;
    r.origin = g->origin;
    if (lines->count < 3 || !(g->s > 1.0)) return r;
    r.measured = 1;
    model = model_of(g);
    flat = g->type == PG_PLATEAU;
    s = g->s;
    origin = g->origin;
    /* Windows of at least 48 texels, four at most: their best origins against position give the
     * spacing (their drift) and the origin where they meet, in the middle. Each counts
     * by what it says about the origin, not by its residual alone, which is smallest where the picture
     * is flat. */
    windows = pg_clampi((hi - lo) / 48, 1, 4);
    if (windows >= 2) {
        double xs[4], ds[4], wts[4], by_rms[4];
        double at_pivot, kk;
        pg_window_line line, plain;
        int w, i, used = 0;
        for (w = 0; w < windows; w++) {
            const int a = lo + (hi - lo) * w / windows, b = lo + (hi - lo) * (w + 1) / windows;
            double o = origin, e = 0.0, weight;
            if (flat) {
                o = edge_origin(p, a, b, s, origin, ws);
                e = rms_over(lines, PG_SEARCH_LINES, &plateau_model, s, o, a, b, 0, ws);
                weight = 1.0 / (e * e + floor_rms * floor_rms);
            } else {
                weight = search_origin(lines, s, origin, a, b, floor_rms, &o, &e, &model, ws);
                if (weight <= 0.0) {
                    r.past_flat = 1;
                    continue;
                }
            }
            xs[used] = 0.5 * (a + b);
            ds[used] = s * wrap((o - origin) / s);
            wts[used] = weight;
            by_rms[used] = 1.0 / (e * e + floor_rms * floor_rms);
            used++;
        }
        for (i = 1; i < used; i++) ds[i] = ds[i - 1] + s * wrap((ds[i] - ds[i - 1]) / s);
        line = window_line(xs, ds, wts, used);
        /* A flat part with an edge, a bar or a few letters in its window says next to nothing, but not
         * nothing: it was left out all the same when the windows, each counting by its residual alone,
         * give another line. */
        plain = window_line(xs, ds, by_rms, used);
        if (pg_maxd(lines_apart(&line, &plain, lo), lines_apart(&line, &plain, hi)) > kFlatPull * s) r.past_flat = 1;
        pivot = 0.5 * (lo + hi);
        /* A boundary of the true grid near the pivot, and the spacing that drifts as measured. */
        at_pivot = origin + line.d + line.slope * (pivot - line.x);
        kk = floor((pivot - at_pivot) / s);
        if (fabs(line.slope) < 0.5) {
            const double s_new = s / (1.0 - line.slope);
            origin = at_pivot + kk * s - kk * s_new;
            s = s_new;
        } else {
            origin = at_pivot;
        }
    }
    if (flat)
        origin = edge_origin(p, lo, hi, s, origin, ws);
    else
        origin = scan_origin(lines, PG_SEARCH_LINES, s, origin, 2, 0.02, lo, hi, NULL, NULL, &model, ws);
    best = rms_over(lines, lines->count, &model, s, origin, lo, hi, 0, ws);
    r.s = s;
    r.origin = origin;
    r.rms = best;
    if (best > t->exact_rms_max) return r;
    r.contrast = rms_over(lines, lines->count, &model, s, origin + 0.5 * s, lo, hi, 0, ws) / pg_maxd(best, floor_rms);
    r.spacing_contrast = r.contrast;
    if (r.contrast < t->exact_contrast_min) return r;
    /* A spacing that drifts a pixel over the span, met at its middle. */
    pivot = 0.5 * (lo + hi);
    k = floor((pivot - origin) / s);
    worse = 1e9;
    for (di = 0; di < 2; di++) {
        const double d = di == 0 ? -1.0 : 1.0;
        const double s2 = s * (1.0 + d * s / (hi - lo));
        worse = pg_mind(worse, rms_over(lines, lines->count, &model, s2, origin + k * (s - s2), lo, hi, 0, ws));
    }
    r.spacing_contrast = worse / pg_maxd(best, floor_rms);
    r.ok = r.spacing_contrast >= t->exact_spacing_contrast_min;
    return r;
}

/* holdsOnAllLines(): whether a held grid that its most detailed lines (`fits`) refuse still explains the
 * frame when every line is asked and the worst quarter left out, as on acquisition: text drawn at the
 * display's resolution (a frame counter) that crosses two of the lines spoils both for every grid, and
 * makes them the most detailed. Half a pixel off must fit as much worse as on acquisition: smooth lines
 * fit any grid and say nothing against a new one that only the two show. The rest of the lines are only
 * read when all but two of the first fit. Adds them to `fits`. */
static int holds_on_all_lines(const pg_fit_lines* lines, const pg_model* model, const pg_grid* g, const pg_tuning* t,
                              pg_line_fits* fits, pg_workspace* ws) {
    const double limit = 1.5 * t->exact_rms_max;
    double on;
    if (worst_quarter(lines->count) < 2 || fits_rms(fits, 2) > limit) return 0;
    fit_lines_to(lines, lines->count, model, g->s, g->origin, lines->lo, lines->hi, fits, ws);
    on = fits_rms(fits, worst_quarter(fits->count));
    if (on > limit) return 0;
    return rms_over(lines, lines->count, model, g->s, g->origin + 0.5 * g->s, lines->lo, lines->hi, 0, ws) >=
           t->exact_contrast_min * pg_maxd(on, 0.05 / 255.0);
}

/* holdFit(): a held lock: the residual on its grid and half a pixel off, on the most detailed lines. */
static pg_exact hold_fit(const pg_fit_lines* lines, const pg_grid* g, pg_workspace* ws) {
    pg_exact r = exact_default();
    pg_model model;
    double on, off;
    r.s = g->s;
    r.origin = g->origin;
    if (lines->count < 3) return r;
    r.measured = 1;
    model = model_of(g);
    on = rms_over(lines, PG_HOLD_LINES, &model, g->s, g->origin, lines->lo, lines->hi, 0, ws);
    off = rms_over(lines, PG_HOLD_LINES, &model, g->s, g->origin + 0.5 * g->s, lines->lo, lines->hi, 0, ws);
    r.rms = pg_mind(on, off);
    if (off < on) r.origin = g->origin + 0.5 * g->s;
    r.contrast = pg_maxd(on, off) / pg_maxd(r.rms, 0.05 / 255.0);
    return r;
}

pg_exact pg_exact_fit(const pg_profile* p, pg_span span, const pg_grid* g, const pg_tuning* t, int search,
                      pg_workspace* ws) {
    const pg_fit_lines lines = prepare_lines(p, span, ws);
    pg_exact r;
    if (search > 0) return acquire_fit(p, &lines, g, t, ws);
    if (search < 0) {
        pg_fit_lines screen;
        if (lines.count < 3) return exact_default();
        screen = screen_lines(&lines);
        return screen_fit(p, &screen, g, ws);
    }
    r = hold_fit(&lines, g, ws);
    r.ok = r.measured && r.rms <= t->exact_rms_max && r.contrast >= t->exact_contrast_min;
    return r;
}

/* ---- Estimator -------------------------------------------------------------------------------- */

static int is_uniform(const pg_profile* p, int j, const pg_tuning* t) { return p->range[j] <= t->uniform_level; }

static int same_colour(const pg_profile* p, int j, int k, const pg_tuning* t) {
    return fabsf(p->max_r[j] - p->max_r[k]) <= t->uniform_level && fabsf(p->max_g[j] - p->max_g[k]) <= t->uniform_level &&
           fabsf(p->max_b[j] - p->max_b[k]) <= t->uniform_level;
}

static int is_bar(const pg_profile* p, int j, int edge, const pg_tuning* t) {
    if (pg_max3f(p->max_r[j], p->max_g[j], p->max_b[j]) <= t->black_level) return 1;
    return is_uniform(p, edge, t) && is_uniform(p, j, t) && same_colour(p, j, edge, t);
}

pg_span pg_find_span(const pg_profile* p, const pg_tuning* t) {
    const int n = p->n;
    int a = 0, b = n;
    if (n == 0) return make_span(0, 0);
    while (a < n && is_bar(p, a, 0, t)) a++;
    while (b > a && is_bar(p, b - 1, n - 1, t)) b--;
    return a < b ? make_span(a, b) : make_span(0, 0);
}

pg_span pg_mirror_span(pg_span s, int size) {
    int bar;
    if (span_empty(s)) return s;
    bar = pg_mini(s.start, size - s.end);
    return make_span(bar, size - bar);
}

int pg_is_duplicate(const pg_profile* cur, const pg_profile* prev, pg_span span, const pg_tuning* t) {
    double diff = 0.0, total = 0.0;
    int j;
    if (cur->n != prev->n || span_empty(span)) return 0;
    for (j = span.start; j < span.end; j++) {
        /* In float, as the C++ adds the two std::abs(float) before widening. */
        const float dj = fabsf(cur->e[j] - prev->e[j]) + fabsf(cur->f[j] - prev->f[j]);
        const float tj = cur->e[j] + cur->f[j];
        diff += dj;
        total += tj;
        if (fabsf(cur->max_r[j] - prev->max_r[j]) > t->duplicate_level ||
            fabsf(cur->max_g[j] - prev->max_g[j]) > t->duplicate_level ||
            fabsf(cur->max_b[j] - prev->max_b[j]) > t->duplicate_level ||
            fabsf(cur->range[j] - prev->range[j]) > t->duplicate_level)
            return 0;
    }
    return diff <= t->duplicate_share * total || (total == 0.0 && diff == 0.0);
}

int pg_has_evidence(const pg_profile* p, pg_span span, const pg_tuning* t) {
    const int w = tuning_windows(t);
    double share[PG_MAX_WINDOWS];
    double total = 0.0;
    int count = 0, windows = 0, i, j;
    if (span_length(span) < 8) return 0;
    for (i = 0; i < w; i++) share[i] = 0.0;
    for (j = span.start + 1; j < span.end - 1; j++) {
        const float vf = p->e[j] + p->f[j];
        const double v = vf;
        int win;
        if (v <= 0.0) continue;
        count++;
        total += v;
        win = pg_mini(w - 1, (j - span.start) * w / span_length(span));
        share[win] += v;
    }
    if (count < t->min_events || total < t->min_energy) return 0;
    for (i = 0; i < w; i++) windows += share[i] >= t->window_min_share * total;
    return windows >= t->min_windows;
}

pg_coherence pg_measure(const pg_profile* p, pg_span span, pg_grid_type type, double s, double origin,
                        const pg_tuning* t, pg_workspace* ws) {
    if (is_double_bilinear(type, s)) {
        int agree = 0;
        pg_coherence c = pair_coherence(p, span, origin, t, &agree, NULL);
        if (!agree) c.rho = pg_mind(c.rho, t->rho_hold * 0.99);
        return c;
    }
    events_of(p, span, type, &ws->scratch);
    return measure_events(&ws->scratch, span, type, s, origin);
}

int pg_same_grid(const pg_grid* a, const pg_grid* b, const pg_tuning* t) {
    int n;
    if (a->type != b->type || a->s <= 0.0 || b->s <= 0.0) return 0;
    if (a->type == PG_SHARP &&
        ((a->smooth != 0) != (b->smooth != 0) || fabs(a->ramp - b->ramp) > 0.02 * pg_maxd(a->ramp, b->ramp)))
        return 0;
    n = pg_maxi(a->n, b->n);
    if (fabs(a->s - b->s) * n > t->origin_tolerance * a->s) return 0;
    return fabs(wrap((a->origin - b->origin) / a->s)) <= t->origin_tolerance;
}

static void axis_frame_init(pg_axis_frame* f) {
    f->evidence = PG_EVIDENCE_NONE;
    f->duplicate = 0;
    f->span = make_span(0, 0);
    f->mirrored = 0;
    f->grid = grid_default();
    f->rho = 0.0;
    f->fit_rms = 1.0;
    f->off_grid = 1.0;
    f->confidence = PG_CONFIDENCE_NORMAL;
    f->edge_far = 0;
    f->fine_candidates = 0;
    f->pairs_dark = 0;
    f->past_flat = 0;
}

/* The refine lambda of estimate(): a peak's phase fit and coherence, for grids of s_lo to s_hi. Under
 * coarse_min every texel holds parts of two events and coherence means little: a phase that runs
 * straight through the span is enough to try, and the exact fit decides. In the coarse stage (ws's
 * phased list given) a grid whose phase runs straight through the span is kept there, confirmed or
 * not. */
static int refine_candidate(const pg_events* ev, pg_grid_type type, double f0, double s_lo, double s_hi,
                            double coarse_min, pg_span span, const pg_tuning* t, pg_candidate* c, pg_workspace* phased) {
    const pg_fit fit = phase_fit(ev, span, f0, t);
    double s;
    pg_coherence co;
    if (!fit.ok || fit.freq <= 0.0) return 0;
    s = 1.0 / fit.freq;
    if (s < s_lo * 0.98 || s > s_hi * 1.02) return 0;
    co = measure_events(ev, span, type, s, span.start);
    c->grid = make_grid(s, co.origin, 0, type);
    c->rho = co.rho;
    c->rms = fit.rms;
    c->off_grid = co.off_grid;
    if (s < coarse_min) return fit.rms <= t->fit_rms_max;
    if (fit.rms > t->fit_rms_max) return 0;
    if (phased && phased->phased_count < (int)(sizeof(phased->phased) / sizeof(phased->phased[0])))
        phased->phased[phased->phased_count++] = c->grid;
    return co.rho >= t->rho_acquire;
}

static pg_candidate candidate_default(void) {
    pg_candidate c;
    c.grid = grid_default();
    c.rho = 0.0;
    c.rms = 1.0;
    c.off_grid = 1.0;
    c.fraction = 0;
    return c;
}

/* The candidates lambda of estimate(): each peak as a plateau grid, else as a bilinear one whose steps
 * are incoherent (a plateau source's second differences are coherent too, half a pixel off). Appends
 * to accepted (which holds at least *count + nfreq) and returns the new count. */
static int candidates_of(const double* freqs, int nfreq, double s_lo, double s_hi, double coarse_min, pg_span span,
                         const pg_tuning* t, pg_workspace* ws, int coarse_stage, pg_candidate* accepted, int count) {
    pg_workspace* const phased = coarse_stage ? ws : NULL;
    int i;
    for (i = 0; i < nfreq; i++) {
        pg_candidate c = candidate_default();
        if (refine_candidate(&ws->plateau, PG_PLATEAU, freqs[i], s_lo, s_hi, coarse_min, span, t, &c, phased)) {
            accepted[count++] = c;
            continue;
        }
        if (refine_candidate(&ws->bilinear, PG_BILINEAR, freqs[i], s_lo, s_hi, coarse_min, span, t, &c, phased)) {
            const pg_coherence steps = measure_events(&ws->plateau, span, PG_PLATEAU, c.grid.s, span.start);
            if (steps.rho < t->rho_hold) accepted[count++] = c;
        }
    }
    return count;
}

#define PG_MAX_FREQS (4 * PG_MAX_PEAKS)
/* Hints: a coarse grid's finer one or its alias (one at most), and the phased grids' fractions
 * (PG_FOLD_CANDIDATES at most). */
#define PG_MAX_HINTS 8
#define PG_MAX_FINES (PG_MAX_HINTS + PG_FOLD_CANDIDATES * 2)

#if PG_MAX_FREQS > PG_MAX_GRID_FREQS
#error "pg_workspace.phased is too short"
#endif

/* The stable sort of the fine stage: coarsest first; a coarse grid tried as a sharp one last (the
 * coarse stage's own range). */
static int fine_before(const pg_candidate* a, const pg_candidate* b) {
    if ((a->fraction == 1) != (b->fraction == 1)) return b->fraction == 1;
    return a->grid.s > b->grid.s;
}

/* The foldCandidates lambda of estimate(): the strongest PG_FOLD_CANDIDATES mirror peaks no hint has,
 * each once (both event kinds can find it). Returns the count, into fs. */
static int fold_candidates(const pg_spectrum* ps, const pg_spectrum* bs, int coarse_candidates, const pg_tuning* t,
                           const pg_candidate* hints, int nhints, double* fs) {
    double strength[2 * PG_MAX_PEAKS], ffreq[2 * PG_MAX_PEAKS];
    int nfold = 0, order[2 * PG_MAX_PEAKS], k, j, nfs = 0;
    if (coarse_candidates) return 0;
    nfold = fold_peaks(ps, t, strength, ffreq, nfold);
    nfold = fold_peaks(bs, t, strength, ffreq, nfold);
    /* std::stable_sort by strength, descending. */
    for (k = 0; k < nfold; k++) {
        int at = k;
        while (at > 0 && strength[order[at - 1]] < strength[k]) {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = k;
    }
    for (k = 0; k < nfold; k++) {
        const double f = ffreq[order[k]];
        int known = 0;
        for (j = 0; j < nhints; j++) known |= fabs(1.0 / hints[j].grid.s - f) < 1e-3;
        for (j = 0; j < nfs; j++) known |= fabs(fs[j] - f) < 1e-3;
        if (!known) fs[nfs++] = f;
        if (nfs >= PG_FOLD_CANDIDATES) break;
    }
    return nfs;
}

/* The passes lambda of estimate(): a screen good enough for the full fit. */
static int screen_passes(const pg_exact* sc, const pg_tuning* t) {
    return sc->rms <= kScreenRmsFactor * t->exact_rms_max && sc->contrast >= kScreenContrastMin;
}

/* The fine stage's state that its acquire lambda changes. */
typedef struct {
    pg_candidate best;
    double exact_rms;
    double nearest_off;
    int past_flat;
    int full;
} pg_fine_state;

/* The acquire lambda of estimate(): the full fit of a grid that passed the screen, and whether it is
 * the frame's grid. */
static int fine_acquire(const pg_profile* p, const pg_fit_lines* lines, const pg_candidate* c, pg_grid g,
                        const pg_tuning* t, pg_workspace* ws, pg_fine_state* st) {
    const pg_exact ef = acquire_fit(p, lines, &g, t, ws);
    st->full++;
    if (!ef.ok) return 0;
    st->best = *c;
    g.s = ef.s;
    g.origin = ef.origin;
    g.n = 0;
    st->best.grid = g;
    st->exact_rms = ef.rms;
    st->past_flat = ef.past_flat;
    st->nearest_off = g.type == PG_PLATEAU ? fit_edges(&ws->plateau, ef.s, ef.origin, ws).off : 1.0;
    return 1;
}

/* The artGrid lambda of estimate(): the coarse grid the fine grid `b` is a fraction of, m of its pixels
 * from its origin shifted by j, as a sharp grid with ramps of b's pixels (or b's own ramps). */
static pg_grid art_grid(const pg_grid* b, int m, int j) {
    const int sharp = b->type == PG_SHARP;
    return make_sharp_grid(m * b->s, b->origin + j * b->s, 0, sharp ? b->ramp : b->s, sharp && b->smooth);
}

/* The doubledOnScreen lambda of estimate(): a grid not from a fraction is checked against twice it on
 * the screen's lines first: a frame with detail at its own resolution fails there. */
static int doubled_on_screen(const pg_fit_lines* screen, const pg_grid* b, pg_workspace* ws) {
    const pg_model fine_model = model_of(b);
    const double fs = rms_over(screen, PG_SCREEN_LINES, &fine_model, b->s, b->origin, screen->lo, screen->hi, 1, ws);
    int j;
    for (j = 0; j < 2; j++) {
        const pg_grid a = art_grid(b, 2, j);
        const pg_model am = model_of(&a);
        const double e = rms_over(screen, PG_SCREEN_LINES, &am, a.s, a.origin, screen->lo, screen->hi, 1, ws);
        if (e <= pg_maxd(1.5 * fs, fs + 0.2 / 255.0)) return 1;
    }
    return 0;
}

/* When a bilinear grid of 2 found by its pairs is refused (pair_alias): a score over kPairAliasMax, to
 * which an origin far from both edges of the span adds kPairFarShare. True grids of 2 score 0.03 in
 * the middle and up to 0.21, grids of 4/3 score 0.46 in the middle and from 0.23 up. Two kinds of true
 * 2 score as high and are left alone: dark pictures, where the rounding to 8 bits sets the halves
 * apart (the knots' energy per texel under kPairDarkEnergy), and pictures of half the resolution made
 * twice as large before (a beat over kPairHalfBeat with halves that differ by less than
 * kPairHalfMismatch). */
static const double kPairAliasMax = 0.26;
static const double kPairFarShare = 0.04;
static const double kPairDarkEnergy = 0.0025;
static const double kPairHalfBeat = 0.36;
static const double kPairHalfMismatch = 0.05;

/* pairsDark(): whether the knots are too weak for pair_alias to tell a grid of 2 from one of 4/3. */
static int pairs_dark(const pg_spectrum* knots, pg_span span) {
    return knots->n == 0 || knots->total < kPairDarkEnergy * span_length(span);
}

/* pairAlias(): whether the pairs `pc` come from a grid of 4/3 texels per pixel, whose detail falls the
 * same way on every fourth texel and so alternates like a grid of 2 (a PSP picture on 640 columns). At
 * 2 the halves of a pair are equal and only the picture's own detail repeats every four texels; at 4/3
 * the halves differ, the knots beat at a quarter of the texel frequency, and the pairs mostly sit one
 * texel off the picture's edge. Everything it reads is computed already. */
static int pair_alias(const pg_profile* p, pg_span span, const pg_coherence* pc, double mismatch,
                      const pg_spectrum* knots) {
    double beat, da, db;
    pg_span mirrored;
    if (pairs_dark(knots, span)) return 0;
    beat = sqrt(knots->power[knots->n / 4]) / knots->total;
    if (beat > kPairHalfBeat && mismatch < kPairHalfMismatch) return 0;
    mirrored = pg_mirror_span(span, p->n);
    da = fabs(wrap((pc->origin - span.start) / 2.0));
    db = fabs(wrap((pc->origin - mirrored.start) / 2.0));
    return beat + mismatch + (pg_mind(da, db) > 0.35 ? kPairFarShare : 0.0) > kPairAliasMax;
}

/* heldPairAlias(): pair_alias on a frame of a held grid of 2: 1 refused, 0 not, -1 for a frame too dark
 * to tell (which costs one look over the span). */
static int held_pair_alias(const pg_profile* p, pg_span span, const pg_tuning* t, pg_workspace* ws) {
    int agree = 0;
    double mismatch = 0.0;
    pg_coherence pc;
    pg_spectrum knots;
    events_of(p, span, PG_BILINEAR, &ws->scratch);
    if (ws->scratch.total < kPairDarkEnergy * span_length(span)) return -1;
    knots = spectrum_of(&ws->scratch, span, ws, ws->power_bilinear);
    pc = pair_coherence(p, span, span.start, t, &agree, &mismatch);
    return pair_alias(p, span, &pc, mismatch, &knots);
}

void pg_estimate(const pg_profile* p, pg_span span, const pg_tuning* t, int fine, pg_workspace* ws,
                 pg_axis_frame* out) {
    const pg_events* plateau = &ws->plateau;
    const pg_events* bilinear = &ws->bilinear;
    double freqs[PG_MAX_FREQS];
    pg_candidate accepted[PG_MAX_FREQS + 1];
    /* Grids under coarse_min that the coarse stage found a reason to try: a finer grid through a coarse
     * grid's events, or the grid a coarse one is the alias of. */
    pg_candidate hints[PG_MAX_HINTS];
    int nhints = 0;
    int coarse_candidates = 0;
    pg_candidate best = candidate_default();
    pg_spectrum plateau_spectrum, bilinear_spectrum;
    pg_fit_lines lines;
    double exact_rms = 0.0;
    int nfreq, nacc = 0, i, n0, agree, coarse = 0;
    double nearest_off = 1.0;
    double coarse_min, n_peaks[PG_MAX_PEAKS];
    int fine_range;
    pg_grid g;
    /* The span the events are measured and the grid placed on: `span` (the tracker's union of the spans
     * it has seen), except in the fine stage, which may move it to the frame's own content. */
    pg_span at = span;

    axis_frame_init(out);
    out->span = span;
    lines.count = 0;
    lines.lo = lines.hi = 0;
    ws->phased_count = 0;
    if (!pg_has_evidence(p, span, t)) return;
    out->evidence = PG_EVIDENCE_UNSTABLE;

    events_of(p, span, PG_PLATEAU, &ws->plateau);
    events_of(p, span, PG_BILINEAR, &ws->bilinear);
    /* From coarse_min up the profiles find and confirm a grid on their own; under it only the exact
     * fit of the raw lines confirms one, and only on frames the tracker gives it to (`fine`). */
    coarse_min = pg_maxd(t->s_min, t->exact_below);
    fine_range = t->s_min < coarse_min;

    /* Events sit on a lattice of texel centres or boundaries, so a frequency f and 1 - f look the
     * same to the spectrum: grids under 2 texels per pixel are found through their mirror. */
    plateau_spectrum = spectrum_of(plateau, span, ws, ws->power_plateau);
    bilinear_spectrum = spectrum_of(bilinear, span, ws, ws->power_bilinear);
    nfreq = grid_peaks(&plateau_spectrum, t, coarse_min, freqs);
    {
        const int nb = grid_peaks(&bilinear_spectrum, t, coarse_min, n_peaks);
        for (i = 0; i < nb; i++) freqs[nfreq++] = n_peaks[i];
    }
    n0 = nfreq;
    for (i = 0; i < n0; i++) {
        if (1.0 - freqs[i] <= 1.02 / coarse_min) freqs[nfreq++] = 1.0 - freqs[i];
    }

    /* Build 47's estimate, from coarse_min up (the coarse lambda: a break is its `return false`). The
     * coarse stage's grids whose phase runs straight through the span (strongest peaks first),
     * confirmed or not, go to ws->phased: when it finds no grid, their whole fractions under
     * coarse_min may be tried. */
    do {
        nacc = candidates_of(freqs, nfreq, coarse_min, t->s_max, coarse_min, at, t, ws, 1, accepted, 0);
        if (coarse_min <= 2.0 && t->s_max >= 2.0) {
            int pagree = 0;
            double mismatch = 0.0;
            const pg_coherence pc = pair_coherence(p, span, span.start, t, &pagree, &mismatch);
            if (pagree && pc.rho >= t->rho_acquire) {
                const pg_coherence steps = measure_events(plateau, span, PG_PLATEAU, 2.0, span.start);
                if (steps.rho < t->rho_acquire && !pair_alias(p, span, &pc, mismatch, &bilinear_spectrum)) {
                    pg_candidate c = candidate_default();
                    c.grid = make_grid(2.0, pc.origin, 0, PG_BILINEAR);
                    c.rho = pc.rho;
                    c.rms = 0.0;
                    c.off_grid = 0.0;
                    accepted[nacc++] = c;
                }
            }
        }
        if (nacc == 0) break;
        coarse_candidates = 1;

        /* The coarsest grid that explains the events: the frame's apparent resolution (the first of
         * the largest period, as a stable sort puts it first). */
        best = accepted[0];
        for (i = 1; i < nacc; i++)
            if (accepted[i].grid.s > best.grid.s) best = accepted[i];

        /* Energy off the grid: a finer grid that explains it, or detail finer than any grid that can
         * be rebuilt. */
        if (best.off_grid > t->off_grid_max) {
            int moved = 0, m;
            for (m = 2; m <= 4 && !moved; m++) {
                const double s = best.grid.s / m;
                const pg_events* ev;
                pg_coherence co;
                if (s < coarse_min) {
                    if (s >= t->s_min && nhints < PG_MAX_HINTS) {
                        pg_candidate h = best;
                        h.grid.s = s;
                        hints[nhints++] = h;
                    }
                    break;
                }
                ev = best.grid.type == PG_PLATEAU ? plateau : bilinear;
                co = measure_events(ev, span, best.grid.type, s, best.grid.origin);
                if (co.rho >= t->rho_acquire && co.off_grid <= t->off_grid_max) {
                    best.grid.s = s;
                    best.grid.origin = co.origin;
                    best.rho = co.rho;
                    best.off_grid = co.off_grid;
                    moved = 1;
                }
            }
            if (!moved) break;
        }

        /* Check the grid against its exact model where knots and steps do not share texels (s >= 2).
         * A grid that fails has energy it cannot account for: detail finer than it, or it is the alias
         * of a grid under 2 texels per pixel, of period s / (s - 1). */
        if (best.grid.s >= 2.0 - 1e-3 && !is_double_bilinear(best.grid.type, best.grid.s)) {
            int consistent = 1;
            /* The grid has energy where it predicts none (an alias's signature), not only too little
             * where it predicts some (a softer frame than its model). */
            int excess = 1;
            if (best.grid.type == PG_BILINEAR) {
                const pg_split sp = best_split(p, span, &best.grid, 0, 1);
                consistent = sp.excess <= 0.001;
                /* In the range where it can be an alias (up to 3 texels per pixel), a grid whose
                 * origin is far from both edges of the span may be one; such a frame still reports its
                 * grid, for the bob detector, but never locks. */
                if (consistent && best.grid.s <= 3.0 + 1e-3) {
                    const pg_span mirrored = pg_mirror_span(span, p->n);
                    const double da = fabs(wrap((sp.origin - span.start) / best.grid.s));
                    const double db = fabs(wrap((sp.origin - mirrored.start) / best.grid.s));
                    out->edge_far = pg_mind(da, db) > 0.35;
                }
                if (consistent) best.grid.origin = sp.origin;
            } else if (fit_edges(plateau, best.grid.s, best.grid.origin, ws).off > 0.03) {
                pg_split sp = best_split(p, span, &best.grid, 1, 1);
                /* A widened split that wins on score but fails its own tighter deficit cap must not
                 * reject a frame the one-texel ramp explains within the usual allowance. */
                if (sp.widen > 0.0 && !(sp.excess <= 0.010 && sp.deficit <= kWidenedDeficitMax))
                    sp = best_split(p, span, &best.grid, 1, 0);
                /* A widened ramp is only believed when it fits from both sides. */
                consistent = sp.excess <= 0.010 && sp.deficit <= (sp.widen > 0.0 ? kWidenedDeficitMax : 0.10);
                excess = sp.excess > 0.010;
                if (consistent) best.grid.origin = sp.origin;
            }
            if (!consistent) {
                double partner;
                const pg_events* ev;
                pg_coherence cp;
                int explains;
                if (best.grid.s <= 2.0 + 1e-3) break;
                partner = best.grid.s / (best.grid.s - 1.0);
                ev = best.grid.type == PG_PLATEAU ? plateau : bilinear;
                cp = measure_events(ev, span, best.grid.type, partner, best.grid.origin);
                explains = cp.rho >= t->rho_acquire &&
                           (best.grid.type == PG_BILINEAR || fit_edges(plateau, partner, cp.origin, ws).off <= 0.03);
                if (!explains) break;
                if (partner < coarse_min) {
                    /* Under coarse_min a fine grid fits a soft coarse frame trivially when its pixels
                     * line up with the coarse ones: only a coarse grid that cannot place the energy
                     * is taken for an alias there. */
                    if (partner >= t->s_min && excess && nhints < PG_MAX_HINTS) {
                        pg_candidate h = best;
                        h.grid.s = partner;
                        h.grid.origin = cp.origin;
                        h.rho = cp.rho;
                        h.off_grid = cp.off_grid;
                        hints[nhints++] = h;
                    }
                    break;
                }
                best.grid.s = partner;
                best.grid.origin = cp.origin;
                best.rho = cp.rho;
                best.off_grid = cp.off_grid;
            }
        }
        /* Nearest scaling leaves the origin a range wide: its middle, so every frame agrees. */
        if (best.grid.type == PG_PLATEAU) {
            const pg_edge_fit ef = fit_edges(plateau, best.grid.s, best.grid.origin, ws);
            nearest_off = ef.off;
            if (ef.off <= 0.03) best.grid.origin = ef.origin;
        }

        /* Under 2 texels per pixel nothing but the comb sees the grid, and the comb cannot tell it
         * from the alias of a coarser one, so it needs positive evidence. */
        if (best.grid.s < 2.0 - 1e-3) {
            if (best.grid.type == PG_PLATEAU) {
                if (nearest_off > 0.03) break;
            } else {
                const double partner = best.grid.s / (best.grid.s - 1.0);
                const pg_coherence cp = measure_events(bilinear, span, PG_BILINEAR, partner, best.grid.origin);
                const pg_grid pg2 = make_grid(partner, cp.origin, 0, PG_BILINEAR);
                const pg_split sp = best_split(p, span, &pg2, 0, 1);
                if (sp.excess <= 0.001) break;
            }
        }
        coarse = 1;
    } while (0);


    /* Under coarse_min every texel holds parts of two events, so the profiles cannot confirm a grid at
     * all: only the exact fit of the raw lines does, which also refuses smooth content and gives the
     * spacing and origin. A frame the coarse stage found no grid in tries the grids it hinted at, and
     * when it had no coarse candidate at all those of the mirror peaks too, coarsest first. Each is
     * screened first on the middle of the span, and the full fit runs PG_MAX_FULL_FITS times at most. */
    if (!coarse) {
        pg_candidate fines[PG_MAX_FINES];
        double fs[PG_FOLD_CANDIDATES];
        int nfines = 0, nfs = 0, found = 0, ntried = 0, fractions, m, twice;
        double tried[PG_MAX_FINES];
        /* Per grid tried: the residual the better of plateau and bilinear leaves on the screen, and a
         * screen that passed with that much left, kept for the sharp round to compare. */
        double leftover[PG_MAX_FINES], deferred_rms[PG_MAX_FINES];
        pg_grid deferred[PG_MAX_FINES];
        pg_fit_lines screen;
        pg_fine_state st;
        pg_span own;
        pg_model fine_model;
        if (!fine_range) return;
        /* When a coarse candidate failed (so the mirror peaks are not tried), the fractions under
         * coarse_min of the coarse stage's phased grids (PG_FOLD_CANDIDATES at most), like a confirmed
         * grid's finer ones; and a phased grid under 2 texels per pixel itself, where the coarse models
         * need positive evidence a sharp grid's ramps do not give. */
        fractions = coarse_candidates ? 0 : PG_FOLD_CANDIDATES;
        for (i = 0; i < ws->phased_count && fractions < PG_FOLD_CANDIDATES; i++) {
            for (m = 1; m <= 4 && fractions < PG_FOLD_CANDIDATES; m++) {
                const double s = ws->phased[i].s / m;
                int known = 0, j;
                pg_candidate h;
                if (m == 1 ? s >= 2.0 - 1e-3 : s >= coarse_min) continue;
                if (s < t->s_min) break;
                for (j = 0; j < nhints; j++) known |= fabs(hints[j].grid.s - s) <= 1e-3 * s;
                if (known) continue;
                if (nhints >= PG_MAX_HINTS) break;
                h = candidate_default();
                h.grid = make_grid(s, ws->phased[i].origin, 0, ws->phased[i].type);
                h.fraction = m;
                hints[nhints++] = h;
                fractions++;
            }
        }
        for (i = 0; i < nhints; i++) fines[nfines++] = hints[i];
        nfs = fold_candidates(&plateau_spectrum, &bilinear_spectrum, coarse_candidates, t, hints, nhints, fs);
        out->fine_candidates = nfines > 0 || nfs > 0;
        if (!fine || !out->fine_candidates) return;
        /* A span wider than the frame's content (the tracker's union, after a taller picture) has the
         * picture's own edges among its events, which no fine grid explains. So on the frames given to
         * the fine grids the stage runs on the frame's own content when it is narrower: its events,
         * mirror peaks, lines and placement (the coarse stage keeps `span`), without a small detached
         * island of content (an overlay icon outside the picture). */
        own = main_block(p, pg_find_span(p, t), t);
        if (!span_empty(own) && own.start >= span.start && own.end <= span.end && !span_equal(own, span) &&
            pg_has_evidence(p, own, t)) {
            at = own;
            events_of(p, at, PG_PLATEAU, &ws->plateau);
            events_of(p, at, PG_BILINEAR, &ws->bilinear);
            if (!coarse_candidates) {
                const pg_spectrum ps = spectrum_of(plateau, at, ws, ws->power_plateau);
                const pg_spectrum bs = spectrum_of(bilinear, at, ws, ws->power_bilinear);
                nfs = fold_candidates(&ps, &bs, coarse_candidates, t, hints, nhints, fs);
            }
            if (nfines == 0 && nfs == 0) return;
        }
        lines = prepare_lines(p, at, ws);
        if (lines.count < 3) return;
        nfines = candidates_of(fs, nfs, t->s_min, coarse_min, coarse_min, at, t, ws, 0, fines, nfines);
        /* std::stable_sort: coarsest first, a coarse grid tried as a sharp one last. */
        for (i = 1; i < nfines; i++) {
            const pg_candidate c = fines[i];
            int at_i = i;
            while (at_i > 0 && fine_before(&c, &fines[at_i - 1])) {
                fines[at_i] = fines[at_i - 1];
                at_i--;
            }
            fines[at_i] = c;
        }
        screen = screen_lines(&lines);
        st.best = best;
        st.exact_rms = exact_rms;
        st.nearest_off = nearest_off;
        st.past_flat = 0;
        st.full = 0;
        for (i = 0; i < nfines; i++) {
            leftover[i] = 1e9;
            deferred[i] = grid_default();
            deferred_rms[i] = 1e9;
        }
        for (i = 0; i < nfines && !found && st.full < PG_MAX_FULL_FITS; i++) {
            const pg_candidate c = fines[i];
            int seen = 0, j, ti;
            for (j = 0; j < ntried; j++) seen |= fabs(tried[j] - c.grid.s) <= 1e-3 * tried[j];
            if (seen) continue;
            tried[ntried++] = c.grid.s;
            if (c.fraction == 1) continue;
            /* Here a bilinear frame's steps are coherent too, so the comb cannot tell the scaling
             * either: the model that fits says. */
            for (ti = 0; ti < 2; ti++) {
                const pg_grid_type type =
                    ti == 0 ? c.grid.type : (c.grid.type == PG_PLATEAU ? PG_BILINEAR : PG_PLATEAU);
                pg_grid gg = c.grid;
                pg_exact sc;
                /* A fraction of a coarse grid is a picture prescaled with nearest then scaled with
                 * bilinear: the plateau model would be the coarse stage's own grid. */
                if (c.fraction >= 2 && type == PG_PLATEAU) continue;
                gg.type = type;
                sc = screen_fit(p, &screen, &gg, ws);
                leftover[i] = pg_mind(leftover[i], sc.rms);
                if (!screen_passes(&sc, t)) continue;
                gg.origin = sc.origin;
                /* Detail left over, but the screen is decisive: no need to compare the sharp models
                 * first. */
                if (sc.rms > kStepDetail && sc.contrast < kDecisiveScreenContrast) {
                    if (sc.rms < deferred_rms[i]) {
                        deferred_rms[i] = sc.rms;
                        deferred[i] = gg;
                    }
                    continue;
                }
                found = fine_acquire(p, &lines, &c, gg, t, ws, &st);
                if (found || st.full >= PG_MAX_FULL_FITS) break;
            }
        }
        /* Then sharp bilinear, for the grids whose screens left step detail: ramps one texel wide (area
         * coverage, or PPSSPP's smoothstep) or one pixel of a picture doubled first (PCSX2's prescale,
         * s / 2). The best screen, with a deferred plateau or bilinear one, gets the full fit. Smooth
         * content leaves nothing on any model's screen and tries none of them. */
        ntried = 0;
        for (i = 0; i < nfines && !found && st.full < PG_MAX_FULL_FITS; i++) {
            const pg_candidate c = fines[i];
            int seen = 0, j, r;
            pg_grid pick;
            double pick_rms;
            for (j = 0; j < ntried; j++) seen |= fabs(tried[j] - c.grid.s) <= 1e-3 * tried[j];
            if (seen) continue;
            tried[ntried++] = c.grid.s;
            if (c.fraction == 1) {
                /* A coarse grid: its bilinear screen says whether there is step detail. */
                pg_grid gg = c.grid;
                gg.type = PG_BILINEAR;
                leftover[i] = screen_fit(p, &screen, &gg, ws).rms;
            }
            if (leftover[i] <= kStepDetail && deferred_rms[i] >= 1e9) continue;
            /* A deferred plateau or bilinear screen keeps its turn unless a sharp one fits the screen's
             * lines at least twice as well. */
            pick = deferred[i];
            pick_rms = 0.5 * deferred_rms[i];
            for (r = 0; r < 3; r++) {
                const double ramp = r < 2 ? 1.0 : 0.5 * c.grid.s;
                const int smooth = r == 1;
                pg_grid gg;
                pg_exact sc;
                int more;
                /* A fraction of a coarse grid is an internal resolution scaled with bilinear; as a sharp
                 * grid it would fit a soft coarse frame's steps. */
                if (c.fraction >= 2) break;
                if (!(ramp < c.grid.s)) continue;
                gg = c.grid;
                gg.type = PG_SHARP;
                gg.ramp = ramp;
                gg.smooth = smooth;
                sc = screen_fit(p, &screen, &gg, ws);
                /* The others only when the one-texel ramp fits better than the deferred screen, and not
                 * to rounding noise. */
                more = (deferred_rms[i] >= 1e9 || sc.rms < deferred_rms[i]) &&
                       !(screen_passes(&sc, t) && sc.rms <= kExplained);
                if (screen_passes(&sc, t) && sc.rms < pick_rms) {
                    pick_rms = sc.rms;
                    pick = gg;
                    pick.origin = sc.origin;
                }
                if (!more) break;
            }
            if (pick.s > 0.0) found = fine_acquire(p, &lines, &c, pick, t, ws, &st);
        }
        best = st.best;
        exact_rms = st.exact_rms;
        nearest_off = st.nearest_off;
        if (!found) return;
        out->past_flat = st.past_flat;
        /* A bilinear grid may be an integer prescale of the picture with nearest then bilinear, whose
         * ramps are one prescaled pixel wide, and a sharp one the same with its own ramps: the coarse
         * grid it is a fraction of (the coarse stage's, or twice it). When that explains the lines as
         * well, as a sharp grid with those ramps, its pixels are the picture's. A fraction of the
         * coarse stage's grid is the frame's only when that fits it far worse (kFractionContrast). */
        fine_model = model_of(&best.grid);
        /* Only when the coarse stage saw a phase at twice the grid (a doubled picture's steps). */
        twice = 0;
        for (i = 0; i < ws->phased_count; i++)
            twice |= fabs(ws->phased[i].s - 2.0 * best.grid.s) <= 0.01 * ws->phased[i].s;
        if (best.fraction != 1 && best.grid.type != PG_PLATEAU && 2.0 * best.grid.s >= coarse_min &&
            (best.fraction >= 2 || (twice && doubled_on_screen(&screen, &best.grid, ws)))) {
            const int mm = best.fraction >= 2 ? best.fraction : 2;
            /* On every line: detail only the fine grid explains may be on a few of them. */
            const double fine_rms =
                rms_over(&lines, lines.count, &fine_model, best.grid.s, best.grid.origin, lines.lo, lines.hi, 1, ws);
            pg_grid art = grid_default();
            pg_model art_model;
            double art_rms = 1e9;
            int j, l, as_well;
            for (j = 0; j < mm; j++) {
                const pg_grid a = art_grid(&best.grid, mm, j);
                const pg_model am = model_of(&a);
                const double e = rms_over(&lines, lines.count, &am, a.s, a.origin, lines.lo, lines.hi, 1, ws);
                if (e < art_rms) {
                    art_rms = e;
                    art = a;
                }
            }
            art_model = model_of(&art);
            /* As well on every line: an overlay at the display's resolution across one spoils it for
             * both, a little more for the coarse grid. */
            as_well = art_rms <= pg_maxd(1.25 * fine_rms, fine_rms + 0.1 / 255.0);
            for (l = 0; l < lines.count && as_well; l++) {
                const double fl =
                    line_rms(lines.v[l], &fine_model, best.grid.s, best.grid.origin, lines.lo, lines.hi, ws);
                const double cl = line_rms(lines.v[l], &art_model, art.s, art.origin, lines.lo, lines.hi, ws);
                as_well = cl <= pg_maxd(1.25 * fl, fl + 0.1 / 255.0);
            }
            if (as_well) {
                best.grid = art;
                exact_rms = rms_over(&lines, lines.count, &art_model, art.s, art.origin, lines.lo, lines.hi, 0, ws);
            } else if (best.fraction >= 2 && art_rms < kFractionContrast * pg_maxd(fine_rms, 0.05 / 255.0)) {
                return;
            }
        }
    }

    /* Place it on the measured span, or on the mirrored one when that is the one its edges fit. */
    g = best.grid;
    agree = place_on_span(&g, at, t->origin_tolerance);
    out->span = at;
    if (best.grid.type == PG_PLATEAU && nearest_off <= 0.03) {
        /* A nearest grid agrees with an edge its range of origins includes. */
        pg_span spans[2];
        int si;
        spans[0] = at;
        spans[1] = pg_mirror_span(at, p->n);
        for (si = 0; si < 2; si++) {
            const pg_span sp = spans[si];
            const int n = (int)lround(span_length(sp) / best.grid.s);
            double se;
            if (n <= 0) continue;
            se = (double)span_length(sp) / n;
            if (fabs(se - best.grid.s) * n > t->origin_tolerance * se) continue;
            if (off_edges_at(plateau, se, sp.start) <= nearest_off + 0.005) {
                g = make_grid(se, (double)sp.start, n, PG_PLATEAU);
                agree = 1;
                out->span = sp;
                out->mirrored = !span_equal(sp, at);
                break;
            }
        }
    }
    if (!agree) {
        const pg_span mirrored = pg_mirror_span(at, p->n);
        if (!span_equal(mirrored, at)) {
            pg_grid gm = best.grid;
            if (place_on_span(&gm, mirrored, t->origin_tolerance)) {
                g = gm;
                agree = 1;
                out->span = mirrored;
                out->mirrored = 1;
            }
        }
    }
    if (g.n <= 0 || g.s < t->s_min - 1e-6 || g.s > t->s_max + 1e-6) return;

    /* An emulator's viewport usually has whole-texel edges: then the grid is exactly n pixels over the
     * span, when that explains the events (or, under coarse_min, the lines) as well as the measured
     * one. */
    if (agree) {
        const pg_span sp = out->span;
        pg_grid exact = make_grid((double)span_length(sp) / g.n, (double)sp.start, g.n, g.type);
        int ok;
        exact.ramp = g.ramp;
        exact.smooth = g.smooth;
        if (!coarse) {
            const pg_model gm = model_of(&g);
            const double e = rms_over(&lines, lines.count, &gm, exact.s, exact.origin, lines.lo, lines.hi, 0, ws);
            ok = e <= pg_maxd(1.25 * exact_rms, exact_rms + 0.1 / 255.0);
        } else if (g.type == PG_PLATEAU && nearest_off <= 0.03) {
            ok = off_edges_at(plateau, exact.s, exact.origin) <= nearest_off + 0.005;
        } else {
            const pg_coherence ce = pg_measure(p, span, g.type, exact.s, exact.origin, t, ws);
            ok = ce.rho >= 0.9 * best.rho && fabs(ce.phase_error) <= 0.03;
        }
        if (ok) g = exact;
    }

    out->evidence = PG_EVIDENCE_GRID;
    out->grid = g;
    out->rho = best.rho;
    out->fit_rms = best.rms;
    out->off_grid = best.off_grid;
    out->pairs_dark = is_double_bilinear(best.grid.type, best.grid.s) && pairs_dark(&bilinear_spectrum, span);
    if (!agree || out->edge_far || best.rho < t->rho_decisive)
        out->confidence = PG_CONFIDENCE_DOUBTFUL;
    else if (best.rms <= t->fit_rms_decisive)
        out->confidence = PG_CONFIDENCE_DECISIVE;
    else
        out->confidence = PG_CONFIDENCE_NORMAL;
}

/* ---- Tracker ---------------------------------------------------------------------------------- */

void pg_axis_lock_init(pg_axis_lock* l) {
    l->locked = 0;
    l->grid = grid_default();
    l->bob = 0;
    l->tap_lo = l->tap_hi = 0;
}

int pg_axis_lock_equal(const pg_axis_lock* a, const pg_axis_lock* b) {
    if ((a->locked != 0) != (b->locked != 0) || (a->bob != 0) != (b->bob != 0)) return 0;
    if (!a->locked) return 1;
    return a->grid.n == b->grid.n && a->grid.type == b->grid.type && a->grid.s == b->grid.s &&
           a->grid.origin == b->grid.origin && a->grid.ramp == b->grid.ramp &&
           (a->grid.smooth != 0) == (b->grid.smooth != 0) && a->tap_lo == b->tap_lo && a->tap_hi == b->tap_hi;
}

void pg_axis_tracker_init(pg_axis_tracker* a, int vertical, const pg_tuning* tuning) {
    int i;
    a->vertical = vertical;
    if (tuning)
        a->t = *tuning;
    else
        pg_tuning_default(&a->t);
    pg_axis_lock_init(&a->lock);
    axis_frame_init(&a->frame);
    a->prev.n = 0;
    a->prev.lines = NULL;
    a->prev.line_count = 0;
    a->prev.asked = 0;
    a->have_prev = 0;
    a->prev_scored = 0;
    a->distinct = 0;
    a->uni = make_span(0, 0);
    a->span_changes = 0;
    a->moved_fits = 0;
    a->moved_grid = grid_default();
    a->candidate = grid_default();
    a->candidate_frames = 0;
    a->candidate_doubtful = 0;
    a->candidate_decisive = 0;
    a->candidate_dark = 0;
    a->candidate_past_flat = 0;
    a->duplicate_used = 0;
    for (i = 0; i < 3; i++) {
        a->hold[i].good = 1;
        a->hold[i].against = 0;
    }
    a->hold_count = 0;
    a->last_against = 0;
    a->refine_factor = 0;
    a->refine_frames = 0;
    a->refine_grid = grid_default();
    a->phase_count = 0;
    a->bob_until = 0;
    a->fine_tries[0] = a->fine_tries[1] = 0;
    a->fine_wait[0] = a->fine_wait[1] = 0;
    a->fine_again = 0;
    a->lock_past_flat = 0;
    a->fine_recent = 1;
    a->shrink_since = -1;
    a->measured = make_span(0, 0);
    a->lock_span = make_span(0, 0);
    a->overlay = 0;
    a->suspect = 0;
    a->verify = 0;
    a->verify_frames = 0;
    a->verify_grid = grid_default();
    a->lock_rho = -1.0;
    a->pair_checks = 0;
}

void pg_axis_tracker_reset(pg_axis_tracker* a) {
    const pg_tuning t = a->t;
    pg_axis_tracker_init(a, a->vertical, &t);
}

/* linesGrid(): grids only the raw lines confirm, and that are checked on them: under exact_below, and
 * sharp ones. */
static int lines_grid(const pg_grid* g, const pg_tuning* t) { return g->s < t->exact_below || g->type == PG_SHARP; }

/* past_flat: the grid was found past a flat part of the picture (fine_tries). */
static void lock_to(pg_axis_tracker* a, pg_grid g, int past_flat) {
    a->lock.locked = 1;
    a->lock.grid = g;
    a->lock_span = a->measured;
    a->hold_count = 0;
    a->last_against = 0;
    a->candidate_frames = 0;
    a->candidate_doubtful = 0;
    a->candidate_decisive = 0;
    a->refine_factor = 0;
    a->refine_frames = 0;
    a->span_changes = 0;
    a->moved_fits = 0;
    a->shrink_since = -1;
    a->verify_frames = 0;
    a->lock_rho = -1.0;
    a->pair_checks = 0;
    a->lock_past_flat = past_flat;
    if (lines_grid(&g, &a->t)) {
        const int over = past_flat ? 1 : 0;
        if (!past_flat) {
            a->fine_tries[1] = a->fine_tries[0];
            a->fine_wait[1] = a->fine_wait[0];
        }
        a->fine_tries[over] = 0;
        a->fine_wait[over] = 0;
    }
}

/* lockToCandidate(). */
static void lock_to_candidate(pg_axis_tracker* a) {
    const int dark = a->candidate_dark;
    lock_to(a, a->candidate, a->candidate_past_flat);
    if (dark) a->pair_checks = a->t.verify_frames;
}

/* lockToMoved(): the lock's own grid with its bounds moved keeps the checks it is still owed. */
static void lock_to_moved(pg_axis_tracker* a) {
    const double rho = a->lock_rho;
    const int checks = a->pair_checks;
    lock_to(a, a->moved_grid, a->lock_past_flat);
    a->lock_rho = rho;
    a->pair_checks = checks;
}

static void unlock_axis(pg_axis_tracker* a) {
    a->lock.locked = 0;
    a->lock.grid = grid_default();
    a->hold_count = 0;
    a->last_against = 0;
    a->refine_factor = 0;
    a->refine_frames = 0;
    a->span_changes = 0;
    a->moved_fits = 0;
    a->shrink_since = -1;
}

static void push_phase(pg_axis_tracker* a, pg_grid g) {
    if (a->phase_count == PG_MAX_PHASES) { /* never: noteBob trims to bob_pairs + 1 every frame */
        memmove(&a->phases[0], &a->phases[1], sizeof(a->phases[0]) * (PG_MAX_PHASES - 1));
        a->phase_count--;
    }
    a->phases[a->phase_count++] = g;
}

/* noteLockRho(): a new lock's coherence on the frame it was made on (or its repeat). Not the next
 * distinct frame's: over a paused game that may be the first one without the menu. */
static void note_lock_rho(pg_axis_tracker* a, const pg_profile* p, pg_workspace* ws) {
    const pg_grid g = a->lock.grid;
    if (!a->lock.locked || a->lock_rho >= 0.0) return;
    if (g.type != PG_BILINEAR || g.s >= 2.0 - 1e-3 || lines_grid(&g, &a->t)) return;
    a->lock_rho = pg_measure(p, a->uni, g.type, g.s, g.origin, &a->t, ws).rho;
}

/* The grid's own texels in the span (evaluateLock, exactAgainst), or the span when they are none. */
static pg_span grid_own_span(pg_span span, const pg_grid* g) {
    const pg_span own =
        make_span(pg_maxi(span.start, (int)floor(g->origin)), pg_mini(span.end, (int)ceil(grid_end(g))));
    return span_empty(own) ? span : own;
}

/* exactAgainst(): whether a frame's lines (over the grid's own texels in the span) fit a grid
 * decisively badly, or fit it best half a pixel off (bob deinterlacing's other field). Not a frame
 * without the lines or without detail, nor one whose other lines show the grid (as for a held one). */
static int exact_against(const pg_profile* p, pg_span span, const pg_grid* g, const pg_tuning* t, pg_workspace* ws) {
    const pg_fit_lines lines = prepare_lines(p, grid_own_span(span, g), ws);
    const pg_model model = model_of(g);
    pg_line_fits fits;
    double on, off;
    if (lines.count < 3) return 0;
    fits.count = 0;
    fit_lines_to(&lines, PG_HOLD_LINES, &model, g->s, g->origin, lines.lo, lines.hi, &fits, ws);
    on = fits_rms(&fits, worst_quarter(fits.count));
    off = rms_over(&lines, PG_HOLD_LINES, &model, g->s, g->origin + 0.5 * g->s, lines.lo, lines.hi, 0, ws);
    if (on <= off && on <= t->exact_rms_against) return 0;
    return !holds_on_all_lines(&lines, &model, g, t, &fits, ws);
}

/* fineLock(). */
static int fine_lock(const pg_axis_tracker* a) { return a->lock.locked && lines_grid(&a->lock.grid, &a->t); }

/* fineDue(): what has a frame given to fine grids due: bit k for fine_wait[k], PG_ASKED_AGAIN for
 * fine_again; 0 for nothing. */
static int fine_due(const pg_axis_tracker* a) {
    return (a->fine_wait[0] == 0 ? 1 : 0) | (a->fine_wait[1] == 0 ? 2 : 0) | (a->fine_again > 0 ? PG_ASKED_AGAIN : 0);
}

int pg_axis_tracker_wants_lines(const pg_axis_tracker* a) {
    const int due = a->fine_recent ? fine_due(a) : 0;
    if (!fine_lock(a)) return due;
    return a->lock_past_flat ? due | 2 | PG_ASKED_AGAIN : PG_ASKED_ALL;
}

/* fineMissed(): counts a try on schedule k that found no grid of its own. */
static void fine_missed(pg_axis_tracker* a, int k) {
    a->fine_tries[k]++;
    a->fine_wait[k] = a->fine_tries[k] < PG_FINE_TRIES_BEFORE_SPACING   ? 0
                      : a->fine_tries[k] < PG_FINE_TRIES_BEFORE_BACKOFF ? PG_FINE_EVERY - 1
                                                                        : PG_FINE_BACKOFF_EVERY - 1;
}

/* fineTried(): counts a try on the schedules whose turn the frame was (turns: fine_due). over: the
 * schedule the grid it found starts over (1 past a flat part of the picture, else 0), -1 for none. */
static void fine_tried(pg_axis_tracker* a, int over, int turns) {
    int k;
    if (over >= 0)
        a->fine_again = PG_FINE_TRIES_BEFORE_SPACING;
    else if (a->fine_again > 0)
        a->fine_again--;
    for (k = 0; k < 2; k++) {
        if (!(turns & (1 << k))) continue;
        if (k == over) {
            a->fine_tries[k] = 0;
            a->fine_wait[k] = 0;
        } else {
            fine_missed(a, k);
        }
    }
}

/* fineWaited(): a frame brings the next try of the schedules whose turn it wasn't closer. */
static void fine_waited(pg_axis_tracker* a, int turns) {
    int k;
    for (k = 0; k < 2; k++)
        if (!(turns & (1 << k)) && a->fine_wait[k] > 0) a->fine_wait[k]--;
}

/* How much more coherent than when it was last checked a bilinear lock under 2 texels per pixel must
 * become to be checked again (kClearerRho). An alias of 2.25 went from 1.0 to 1.9 as the menu over it
 * closed; the same grid's own frames differ by 0.1. */
static const double kClearerRho = 0.25;

/* evaluateLock(). */
static int evaluate_lock(pg_axis_tracker* a, const pg_profile* p, pg_span span, int fine_turns, int* against,
                         pg_workspace* ws) {
    const pg_grid g = a->lock.grid;
    pg_coherence c;
    pg_grid measured;
    int m;
    double phase_tolerance;
    if (lines_grid(&g, &a->t)) {
        /* Under exact_below the profiles' coherence cannot judge the grid: the raw lines do, on its
         * origin. Smooth content fits any fine grid, so it holds the lock as no evidence would, and so
         * does a frame without the lines; detail the grid cannot explain is against it. A frame that
         * fits the grid half a pixel off instead does not hold it, but gives the bob detector its
         * phase. */
        pg_fit_lines lines;
        pg_line_fits fits;
        pg_model model;
        double on;
        *against = 0;
        a->frame.rho = 1.0;
        a->frame.off_grid = 0.0;
        a->refine_factor = 0;
        /* On the grid's own texels in the span: the union may hold content outside the picture (an
         * overlay icon above it) that no grid of the picture explains. */
        lines = prepare_lines(p, grid_own_span(span, &g), ws);
        if (lines.count < 3) return 1;
        model = model_of(&g);
        fits.count = 0;
        fit_lines_to(&lines, PG_HOLD_LINES, &model, g.s, g.origin, lines.lo, lines.hi, &fits, ws);
        on = fits_rms(&fits, worst_quarter(fits.count));
        if (on > 1.5 * a->t.exact_rms_max && holds_on_all_lines(&lines, &model, &g, &a->t, &fits, ws)) {
            on = fits_rms(&fits, worst_quarter(fits.count));
            /* Kept past text on some lines, as one made past a flat part is (fine_tries). */
            if (!a->lock_past_flat) {
                a->lock_past_flat = 1;
                a->fine_tries[1] = 0;
                a->fine_wait[1] = 0;
            }
        }
        *against = on > a->t.exact_rms_against;
        a->frame.rho = 1.0 - pg_mind(1.0, on / a->t.exact_rms_against);
        measured = g;
        if (on > 1.5 * a->t.exact_rms_max) {
            const double off =
                rms_over(&lines, PG_HOLD_LINES, &model, g.s, g.origin + 0.5 * g.s, lines.lo, lines.hi, 0, ws);
            if (off <= 1.5 * a->t.exact_rms_max) {
                measured.origin = g.origin + 0.5 * g.s;
                push_phase(a, measured);
            }
            return 0;
        }
        push_phase(a, measured);
        return 1;
    }
    c = pg_measure(p, span, g.type, g.s, g.origin, &a->t, ws);
    *against = c.rho < a->t.rho_against;
    a->frame.rho = c.rho;
    a->frame.off_grid = c.off_grid;
    /* Nearest steps sit on texel boundaries: at a scale such as 2.5 (256 on 640) every other one is
     * rounded half a texel the same way, which moves the measured phase by up to 0.5 / s cycles with
     * the content. The lock holds through that, and still drops a grid a texel off. */
    phase_tolerance =
        g.type == PG_PLATEAU ? pg_maxd(a->t.hold_phase_tolerance, 0.55 / g.s) : a->t.hold_phase_tolerance;
    if (c.rho < a->t.rho_hold || fabs(c.phase_error) > phase_tolerance) {
        a->refine_factor = 0;
        return 0;
    }
    /* A grid of 2 locked on frames too dark to tell it from one of 4/3 is checked on the first ones
     * that can: refused there, the frame does not hold it. */
    if (a->pair_checks > 0) {
        const int alias = held_pair_alias(p, span, &a->t, ws);
        if (alias >= 0) a->pair_checks--;
        if (alias > 0) {
            a->refine_factor = 0;
            return 0;
        }
    }
    /* A lock under 2 made while something covered the picture may be the alias of the coarser grid the
     * cover hid. Its coherence jumps when the cover goes: the lock is checked again then, not before. */
    if (g.type == PG_BILINEAR && g.s < 2.0 - 1e-3) {
        if (a->lock_rho >= 0.0 && c.rho > a->lock_rho + kClearerRho) {
            a->lock_rho = c.rho;
            a->verify = a->t.verify_frames;
        }
    }
    /* The measured phase, for the bob detector. */
    measured = g;
    measured.origin = c.origin;
    push_phase(a, measured);
    if (c.off_grid <= a->t.off_grid_max) {
        a->refine_factor = 0;
        return 1;
    }
    /* Finer detail: a finer grid through the same events, or detail no grid can rebuild. */
    for (m = 2; m <= 4; m++) {
        const double s = g.s / m;
        pg_coherence cf;
        double coarse_event, fine_event;
        pg_grid fine;
        if (s < a->t.s_min) break;
        cf = pg_measure(p, span, g.type, s, g.origin, &a->t, ws);
        if (cf.rho < a->t.rho_hold || cf.off_grid > a->t.off_grid_max) continue;
        if (s < a->t.exact_below) {
            /* Only on the frames given to fine grids, with the raw lines (wants_lines asks for them). */
            const pg_grid trial = make_grid(s, cf.origin, 0, g.type);
            pg_exact fit;
            a->fine_recent = 1;
            if (!fine_turns) continue;
            fit = pg_exact_fit(p, span, &trial, &a->t, 1, ws);
            fine_tried(a, !fit.ok ? -1 : fit.past_flat ? 1 : 0, fine_turns);
            if (!fit.ok) continue;
        }
        coarse_event = g.origin + (g.type == PG_BILINEAR ? 0.5 * g.s : 0.0);
        fine_event = cf.origin + (g.type == PG_BILINEAR ? 0.5 * s : 0.0);
        if (fabs(wrap((coarse_event - fine_event) / s)) > a->t.hold_phase_tolerance) continue;
        fine = make_grid(s, cf.origin, g.n * m, g.type);
        fine.origin += s * round((g.origin - fine.origin) / s);
        if (a->refine_factor == m && pg_same_grid(&fine, &a->refine_grid, &a->t)) {
            a->refine_frames++;
        } else {
            a->refine_factor = m;
            a->refine_frames = 1;
        }
        a->refine_grid = fine;
        return 1;
    }
    a->refine_factor = 0;
    return 0;
}

/* noteBob(). */
static void note_bob(pg_axis_tracker* a, int64_t now) {
    /* Trimmed on both axes: the history is kept for every distinct frame, and a horizontal axis that
     * never looks at it must not let it grow for the whole session. */
    const int keep = pg_mini(pg_maxi(a->t.bob_pairs, 0) + 1, PG_MAX_PHASES - 1);
    int i;
    if (a->phase_count > keep) {
        memmove(&a->phases[0], &a->phases[a->phase_count - keep], sizeof(a->phases[0]) * (size_t)keep);
        a->phase_count = keep;
    }
    if (!a->vertical || a->phase_count < keep) return;
    for (i = 1; i < a->phase_count; i++) {
        const pg_grid* pa = &a->phases[i - 1];
        const pg_grid* pb = &a->phases[i];
        double d;
        if (pa->type != pb->type || fabs(pa->s - pb->s) > 0.02 * pa->s) return;
        d = fabs(wrap((pb->origin - pa->origin) / pa->s));
        if (d < 0.5 - a->t.bob_tolerance) return;
    }
    a->lock.bob = 1;
    a->bob_until = now + a->t.bob_hold_ns;
}

/* withoutOverlay(): the frame's content without an on-screen notification in a black bar (RetroArch's
 * toasts below the picture on the Cube's 1:1 screen): a small detached island at one end of the
 * content (main_block) that pulls the content off the frame's centre. Pictures are centred, so such an
 * island is left out of the span: it neither widens a lock nor gets into the first one. A detached
 * part of a centred picture (a HUD below a black gap) keeps the content centred and stays; while
 * locked, so does an island inside the lock. A toast drawn over the picture can't be told apart here:
 * the snap-back (snap_back_ns) restores the lock once it closes. */
static pg_span without_overlay(const pg_axis_tracker* a, const pg_profile* p, pg_span s) {
    pg_span m;
    double c, off_main, off_all;
    if (span_empty(s)) return s;
    m = main_block(p, s, &a->t);
    if (span_empty(m) || span_equal(m, s)) return s;
    c = p->n / 2.0;
    off_main = fabs((m.start + m.end) / 2.0 - c);
    off_all = fabs((s.start + s.end) / 2.0 - c);
    if (off_main + 2.0 >= off_all) return s;
    if (a->lock.locked) {
        const pg_grid* g = &a->lock.grid;
        if (m.start > s.start && s.start >= g->origin - 1.0) return s;
        if (m.end < s.end && s.end <= grid_end(g) + 1.0) return s;
    }
    return m;
}

static void verify_lock(pg_axis_tracker* a, const pg_profile* p, int fine_turn, pg_workspace* ws);

void pg_axis_tracker_verify(pg_axis_tracker* a) { a->verify = a->t.verify_frames; }

int pg_axis_tracker_push(pg_axis_tracker* a, const pg_profile* p, int64_t now, pg_workspace* ws) {
    const pg_axis_lock before = a->lock;
    const pg_tuning* t = &a->t;
    const pg_span raw = pg_find_span(p, t);
    const pg_span measured = without_overlay(a, p, raw);
    int duplicate;
    int phases, lock_good = 1, against = 0, moved = 0, need, fine_turns;
    pg_axis_frame est;

    a->overlay = !span_equal(measured, raw);
    a->measured = measured;
    duplicate = a->have_prev && !span_empty(measured) && pg_is_duplicate(p, &a->prev, measured, t);

    profile_copy(&a->prev, p);
    a->have_prev = 1;
    if (a->lock.bob && now >= a->bob_until) a->lock.bob = 0;

    if (span_empty(measured)) {
        axis_frame_init(&a->frame);
        a->prev_scored = 0;
        return !pg_axis_lock_equal(&a->lock, &before);
    }

    if (duplicate) {
        /* A repeated frame only completes a decision its frame was decisive about: never one an
         * earlier frame made, when the repeated frame gave no evidence. */
        a->frame.duplicate = 1;
        if (!a->duplicate_used && a->prev_scored) {
            if (!a->lock.locked && !a->lock.bob && a->candidate_frames == 1 && a->candidate_decisive) {
                a->duplicate_used = 1;
                lock_to_candidate(a);
            } else if (a->lock.locked && a->span_changes >= 1 && a->span_changes + 1 >= t->span_change_frames &&
                       ((a->candidate_frames >= 1 && a->candidate_decisive) || a->moved_fits)) {
                /* The picture moved or resized: to the grid its frame was decisive about, or to the
                 * lock's own grid on the new span. */
                a->duplicate_used = 1;
                if (a->candidate_frames >= 1 && a->candidate_decisive)
                    lock_to_candidate(a);
                else
                    lock_to_moved(a);
                a->uni = measured;
            } else if (a->lock.locked && a->last_against && a->hold_count >= 1 && !a->hold[0].good) {
                a->duplicate_used = 1;
                if (a->candidate_frames >= 1 && a->candidate_decisive &&
                    !pg_same_grid(&a->candidate, &a->lock.grid, t)) {
                    lock_to_candidate(a);
                } else {
                    unlock_axis(a);
                    a->uni = measured;
                }
            }
        }
        note_lock_rho(a, p, ws);
        return !pg_axis_lock_equal(&a->lock, &before);
    }

    /* The span union: content seen since the last reset. Content well outside it resets it. */
    if (span_empty(a->uni) || measured.start < a->uni.start - 1 || measured.end > a->uni.end + 1)
        a->uni = measured;
    else
        a->uni = make_span(pg_mini(a->uni.start, measured.start), pg_maxi(a->uni.end, measured.end));

    axis_frame_init(&a->frame);
    a->frame.span = a->uni;
    a->prev_scored = pg_has_evidence(p, a->uni, t);
    if (!a->prev_scored) return !pg_axis_lock_equal(&a->lock, &before);
    a->distinct++;
    a->duplicate_used = 0;

    phases = a->phase_count;
    /* This frame may try grids under exact_below: it has the raw lines and it is their turn (whose:
     * fine_due, of the schedules that asked for these lines). */
    fine_turns = line_count_of(p) > 0 ? fine_due(a) & (p->asked != 0 ? p->asked | PG_ASKED_AGAIN : PG_ASKED_ALL) : 0;
    if (a->lock.locked) {
        /* The picture moved or resized: content outside the lock, or at least a native pixel of the
         * lock empty at both ends (dark content at one edge keeps the lock). A moved picture is
         * judged on its own span, not the union of the old one. */
        const pg_grid g = a->lock.grid;
        /* A lock the exact fits found was placed on the frame's main block: a small island of content
         * outside it (an overlay icon) doesn't move the picture. */
        const pg_span content = lines_grid(&g, t) ? main_block(p, measured, t) : measured;
        const int outside = pg_content_outside_lock(&g, content.start, content.end);
        const int shrunk = content.start >= g.origin + g.s && content.end <= grid_end(&g) - g.s;
        /* Inside the lock, or inside the span it was locked on, at one end only: a move once it has
         * lasted snap_back_ns. */
        const int lock_span_shrunk = !span_empty(a->lock_span) && (measured.start >= a->lock_span.start + g.s ||
                                                                    measured.end <= a->lock_span.end - g.s);
        const int one_end = !outside && !shrunk &&
                            (content.start >= g.origin + g.s || content.end <= grid_end(&g) - g.s || lock_span_shrunk);
        /* Fast: pictures are centred, so a lock off the frame's centre (widened by something at one
         * end) whose content is centred again lost what widened it: a move at once. Dark scenery at
         * one edge leaves a centred lock and off-centre content: it waits snap_back_ns. */
        const double mid = p->n / 2.0;
        const int content_centred = fabs((measured.start + measured.end) / 2.0 - mid) <= 1.5;
        const int lock_centred = fabs((g.origin + grid_end(&g)) / 2.0 - mid) <= 2.0;
        int snap_back;
        if (!one_end)
            a->shrink_since = -1;
        else if (a->shrink_since < 0)
            a->shrink_since = now;
        snap_back = one_end && ((content_centred && !lock_centred) || now - a->shrink_since >= t->snap_back_ns);
        moved = outside || shrunk || snap_back;
        lock_good = evaluate_lock(a, p, moved ? measured : a->uni, fine_turns, &against, ws);
        a->span_changes = moved ? a->span_changes + 1 : 0;
        a->moved_fits = 0;
        if (moved && lock_good) {
            a->moved_grid = g;
            a->moved_fits = place_on_span(&a->moved_grid, measured, t->origin_tolerance) && a->moved_grid.n > 0;
        }
    }

    axis_frame_init(&est);
    if (!a->lock.locked || !lock_good || moved) {
        int found;
        /* A moved picture is estimated on its own span, not the union of the old one, so the
         * candidate counter can confirm its grid while the old lock still holds. */
        pg_estimate(p, moved ? measured : a->uni, t, fine_turns != 0, ws, &est);
        if (est.evidence == PG_EVIDENCE_GRID && !moved && !est.mirrored && span_equal(est.span, a->uni) &&
            a->uni.start < measured.start && measured.end < a->uni.end && !lines_grid(&est.grid, t)) {
            /* A coarse grid found on a union wider on both sides (a taller picture before this one):
             * its bounds are this frame's picture when both its edges fit it (the exact fits' grids are
             * placed on the frame's own content already). */
            pg_grid g = est.grid;
            if (place_on_span(&g, measured, t->origin_tolerance) && g.n > 0) {
                est.grid = g;
                est.span = measured;
                est.mirrored = 0;
            }
        }
        if (est.evidence == PG_EVIDENCE_GRID) {
            if (a->phase_count == phases) push_phase(a, est.grid);
        }
        /* A frame with candidates counts a try, found or not, when it was the fine grids' turn, else
         * brings the next try a frame closer. A grid just under exact_below that the coarse stage found
         * (no candidates) took no try, and starts the tries over. */
        found = est.evidence == PG_EVIDENCE_GRID && lines_grid(&est.grid, t);
        a->fine_recent = found || est.fine_candidates;
        if (est.fine_candidates) {
            if (fine_turns) fine_tried(a, !found ? -1 : est.past_flat ? 1 : 0, fine_turns);
            fine_waited(a, fine_turns);
        } else if (found) {
            a->fine_tries[0] = a->fine_tries[1] = 0;
            a->fine_wait[0] = a->fine_wait[1] = 0;
        }
        if (est.evidence == PG_EVIDENCE_GRID && !est.edge_far) {
            if (a->candidate_frames > 0 && pg_same_grid(&a->candidate, &est.grid, t)) {
                a->candidate_frames++;
            } else {
                a->candidate_frames = 1;
                a->candidate_doubtful = 0;
                a->candidate_dark = 0;
                a->candidate_past_flat = 0;
            }
            a->candidate = est.grid;
            a->candidate_dark |= est.pairs_dark;
            a->candidate_past_flat |= est.past_flat;
            a->candidate_doubtful |= est.confidence == PG_CONFIDENCE_DOUBTFUL;
            a->candidate_decisive = est.confidence == PG_CONFIDENCE_DECISIVE;
        } else if (!(est.fine_candidates && a->candidate_frames > 0 && lines_grid(&a->candidate, t) &&
                     !exact_against(p, moved ? measured : a->uni, &a->candidate, t, ws))) {
            /* A frame whose exact fits found nothing (or that tried none) is no evidence against a grid
             * only they confirm, unless its lines fit that grid decisively badly: its frames need not
             * be consecutive. */
            a->candidate_frames = 0;
        }
    } else {
        est.evidence = PG_EVIDENCE_GRID;
        est.grid = a->lock.grid;
        est.span = a->uni;
        est.rho = a->frame.rho;
        est.off_grid = a->frame.off_grid;
        a->candidate_frames = 0;
        if (fine_lock(a) && a->lock_past_flat) {
            if (fine_turns & 1)
                fine_missed(a, 0);
            else if (a->fine_wait[0] > 0)
                a->fine_wait[0]--;
        }
    }
    a->frame = est;
    a->frame.duplicate = 0;

    /* A frame with no phase measurement breaks the bob detector's run. */
    if (a->phase_count == phases) a->phase_count = 0;
    note_bob(a, now);
    need = a->candidate_doubtful ? t->lock_frames_doubtful : t->lock_frames;

    if (a->lock.bob) {
        if (a->lock.locked) unlock_axis(a);
        a->uni = measured;
        return !pg_axis_lock_equal(&a->lock, &before);
    }

    if (a->lock.locked) {
        int bad = 0, i;
        a->hold[2] = a->hold[1];
        a->hold[1] = a->hold[0];
        a->hold[0].good = lock_good;
        a->hold[0].against = against;
        a->hold_count = pg_mini(3, a->hold_count + 1);
        a->last_against = !lock_good && against && est.evidence == PG_EVIDENCE_GRID &&
                          est.confidence == PG_CONFIDENCE_DECISIVE && !pg_same_grid(&est.grid, &a->lock.grid, t);
        for (i = 0; i < a->hold_count; i++) bad += !a->hold[i].good;
        if (a->span_changes >= t->span_change_frames) {
            /* Straight to a confirmed grid, else to the lock's own grid when it fits the new span: no
             * bilinear frames either way. */
            if (a->candidate_frames >= need) {
                lock_to_candidate(a);
            } else if (a->moved_fits) {
                lock_to_moved(a);
            } else if (lock_good && a->candidate_frames >= 1 && pg_same_grid(&a->candidate, &a->lock.grid, t)) {
                /* The lock still holds and the frame's own estimate is the lock's grid: the content
                 * reaches a little past its ends (an edge ramp, a part-lit row), not a new picture.
                 * Kept, so that a doubtful grid isn't unlocked here only to lock again a frame later
                 * (nano-144 build 51's grid lock loops). */
                a->lock.grid = a->candidate;
                a->span_changes = 0;
                a->lock_span = measured;
            } else {
                unlock_axis(a);
            }
            a->uni = measured;
        } else if (bad >= 2) {
            if (a->candidate_frames >= need && !pg_same_grid(&a->candidate, &a->lock.grid, t)) {
                lock_to_candidate(a);
            } else {
                unlock_axis(a);
                a->uni = measured;
            }
        } else if (lock_good && a->refine_factor > 0 && a->refine_frames >= t->refine_frames) {
            lock_to(a, a->refine_grid, 0);
        }
    } else if (a->candidate_frames >= need) {
        lock_to_candidate(a);
    }
    if (a->verify > 0) {
        a->verify--;
        if (a->lock.locked && lock_good && !moved && pg_axis_lock_equal(&a->lock, &before))
            verify_lock(a, p, fine_turns != 0, ws);
    }
    note_lock_rho(a, p, ws);
    return !pg_axis_lock_equal(&a->lock, &before);
}

/* verifyLock(): a held lock checked again (verify): a fresh estimate's coarser decisive grid, found on
 * lock_frames checked frames in a row, replaces it. */
static void verify_lock(pg_axis_tracker* a, const pg_profile* p, int fine_turn, pg_workspace* ws) {
    pg_axis_frame v;
    int coarser;
    pg_estimate(p, a->uni, &a->t, fine_turn, ws, &v);
    if (v.evidence == PG_EVIDENCE_GRID && pg_same_grid(&v.grid, &a->lock.grid, &a->t)) {
        a->verify = 0;
        a->verify_frames = 0;
        return;
    }
    coarser = v.evidence == PG_EVIDENCE_GRID && v.confidence == PG_CONFIDENCE_DECISIVE && !v.edge_far &&
              v.grid.n > 0 && v.grid.n < a->lock.grid.n;
    if (!coarser) {
        a->verify_frames = 0;
        return;
    }
    if (a->verify_frames > 0 && pg_same_grid(&a->verify_grid, &v.grid, &a->t)) {
        a->verify_frames++;
    } else {
        a->verify_grid = v.grid;
        a->verify_frames = 1;
    }
    if (a->verify_frames >= a->t.lock_frames) {
        const pg_grid g = a->verify_grid;
        lock_to(a, g, 0);
        if (v.pairs_dark) a->pair_checks = a->t.verify_frames;
        a->verify = 0;
    }
}

void pg_tracker_init(pg_tracker* t, const pg_tuning* tuning) {
    pg_axis_tracker_init(&t->x, 0, tuning);
    pg_axis_tracker_init(&t->y, 1, tuning);
}

void pg_tracker_set_turned(pg_tracker* t, int turned) {
    pg_tuning tx, ty;
    if ((t->x.vertical != 0) == (turned != 0)) return;
    tx = t->x.t;
    ty = t->y.t;
    pg_axis_tracker_init(&t->x, turned != 0, &tx);
    pg_axis_tracker_init(&t->y, turned == 0, &ty);
}

int pg_tracker_push(pg_tracker* t, const pg_profile* horizontal, const pg_profile* vertical, int64_t time_ns) {
    const int ox = t->x.overlay, oy = t->y.overlay;
    const int x = pg_axis_tracker_push(&t->x, horizontal, time_ns, &t->ws);
    const int y = pg_axis_tracker_push(&t->y, vertical, time_ns, &t->ws);
    /* A lock made while the other axis had none, or with a notification up, may be on the
     * notification's text: it's checked again when a notification in a bar comes or goes, or when the
     * other axis's lock changes (pg_tuning.verify_frames). */
    const int overlay = t->x.overlay || t->y.overlay;
    int overlay_changed;
    if (x && t->x.lock.locked) t->x.suspect = !t->y.lock.locked || overlay;
    if (y && t->y.lock.locked) t->y.suspect = !t->x.lock.locked || overlay;
    overlay_changed = (t->x.overlay != 0) != (ox != 0) || (t->y.overlay != 0) != (oy != 0);
    if (t->x.lock.locked && (overlay_changed || (y && t->x.suspect))) pg_axis_tracker_verify(&t->x);
    if (t->y.lock.locked && (overlay_changed || (x && t->y.suspect))) pg_axis_tracker_verify(&t->y);
    return x || y;
}

int pg_tracker_wants_lines(const pg_tracker* t) {
    return pg_axis_tracker_wants_lines(&t->x) | pg_axis_tracker_wants_lines(&t->y);
}

void pg_tracker_reset(pg_tracker* t) {
    pg_axis_tracker_reset(&t->x);
    pg_axis_tracker_reset(&t->y);
}

void pg_tracker_hold(pg_tracker* t, const pg_axis_lock* x, const pg_axis_lock* y) {
    if (x->locked) lock_to(&t->x, x->grid, 0);
    if (y->locked) lock_to(&t->y, y->grid, 0);
}

static int format_axis(const pg_axis_lock* l, int texel, char* out, size_t cap) {
    if (l->locked && l->grid.type == PG_SHARP) /* sharp(ramp width in texels, smooth for a smoothstep ramp) */
        return snprintf(out, cap, "%d/%.3f/sharp(%.3f%s)", l->grid.n, l->grid.s, l->grid.ramp,
                        l->grid.smooth ? ",smooth" : "");
    if (l->locked)
        return snprintf(out, cap, "%d/%.3f/%s", l->grid.n, l->grid.s, l->grid.type == PG_PLATEAU ? "plateau" : "bilinear");
    if (l->bob) return snprintf(out, cap, "unlocked(bob)");
    return snprintf(out, cap, "%s", texel ? "texel" : "unlocked");
}

int pg_format_state(const pg_axis_lock* x, const pg_axis_lock* y, int texel_x, int texel_y, char* out, size_t cap) {
    char ax[64], ay[64];
    format_axis(x, texel_x, ax, sizeof(ax));
    format_axis(y, texel_y, ay, sizeof(ay));
    return snprintf(out, cap, "x=%s y=%s", ax, ay);
}

/* ---- Reconstruction --------------------------------------------------------------------------- */

pg_taps pg_native_taps(const pg_grid* g, int k, int lo, int hi) {
    pg_taps t;
    const double c = grid_centre(g, k);
    const int nearest = pg_clampi((int)floor(c), lo, hi - 1);
    double d, r, dr, dl;
    int left, right, right_ok, left_ok;
    t.index[0] = t.index[1] = nearest;
    t.weight[0] = 1.0;
    t.weight[1] = 0.0;
    if (g->type == PG_PLATEAU) return t;
    d = c - 0.5;
    r = floor(d + 0.5);
    if (fabs(d - r) <= 0.02) {
        t.index[0] = t.index[1] = pg_clampi((int)r, lo, hi - 1);
        return t;
    }
    left = (int)floor(d);
    right = left + 1;
    dr = right - d;
    dl = d - left;
    right_ok = right + 1.5 <= c + g->s + 1e-4 && right >= lo && right + 1 <= hi - 1;
    left_ok = left - 0.5 >= c - g->s - 1e-4 && left - 1 >= lo && left <= hi - 1;
    if (right_ok && (!left_ok || dr <= dl)) {
        t.index[0] = right;
        t.weight[0] = 1.0 + dr;
        t.index[1] = right + 1;
        t.weight[1] = -dr;
    } else if (left_ok) {
        t.index[0] = left;
        t.weight[0] = 1.0 + dl;
        t.index[1] = left - 1;
        t.weight[1] = -dl;
    }
    return t;
}

double pg_sharp_coordinate(double u, double k) {
    const double c = u - 0.5;
    const double i = floor(c);
    const double f = pg_clampd((c - i - 0.5) * k + 0.5, 0.0, 1.0);
    return i + 0.5 + f;
}

/* ---- Geometry --------------------------------------------------------------------------------- */

pg_affine pg_affine_identity(void) {
    pg_affine r;
    r.sx = 1;
    r.kx = 0;
    r.tx = 0;
    r.ky = 0;
    r.sy = 1;
    r.ty = 0;
    return r;
}

pg_affine pg_affine_then(const pg_affine* a, const pg_affine* n) {
    pg_affine r;
    r.sx = n->sx * a->sx + n->kx * a->ky;
    r.kx = n->sx * a->kx + n->kx * a->sy;
    r.tx = n->sx * a->tx + n->kx * a->ty + n->tx;
    r.ky = n->ky * a->sx + n->sy * a->ky;
    r.sy = n->ky * a->kx + n->sy * a->sy;
    r.ty = n->ky * a->tx + n->sy * a->ty + n->ty;
    return r;
}

int pg_affine_invert(const pg_affine* a, pg_affine* out) {
    const double det = a->sx * a->sy - a->kx * a->ky;
    pg_affine r;
    if (!isfinite(det) || fabs(det) < 1e-12) return 0;
    r.sx = a->sy / det;
    r.kx = -a->kx / det;
    r.ky = -a->ky / det;
    r.sy = a->sx / det;
    r.tx = -(r.sx * a->tx + r.kx * a->ty);
    r.ty = -(r.ky * a->tx + r.sy * a->ty);
    *out = r;
    return 1;
}

void pg_affine_map(const pg_affine* a, double x, double y, double* ox, double* oy) {
    *ox = a->sx * x + a->kx * y + a->tx;
    *oy = a->ky * x + a->sy * y + a->ty;
}

static pg_affine affine_scale(double x, double y) {
    pg_affine r = pg_affine_identity();
    r.sx = x;
    r.sy = y;
    return r;
}

static pg_rect make_rect(double left, double top, double right, double bottom) {
    pg_rect r;
    r.left = left;
    r.top = top;
    r.right = right;
    r.bottom = bottom;
    return r;
}

static int rect_empty(const pg_rect* r) { return !(r->right > r->left) || !(r->bottom > r->top); }
static int irect_empty(const pg_irect* r) { return r->right <= r->left || r->bottom <= r->top; }

/* mapRect(): the bounds of a rectangle's four corners. */
static pg_rect map_rect(const pg_affine* m, const pg_rect* r) {
    double xs[4], ys[4], minx, miny, maxx, maxy;
    int i;
    pg_affine_map(m, r->left, r->top, &xs[0], &ys[0]);
    pg_affine_map(m, r->right, r->top, &xs[1], &ys[1]);
    pg_affine_map(m, r->left, r->bottom, &xs[2], &ys[2]);
    pg_affine_map(m, r->right, r->bottom, &xs[3], &ys[3]);
    minx = maxx = xs[0];
    miny = maxy = ys[0];
    for (i = 1; i < 4; i++) {
        if (xs[i] < minx) minx = xs[i];
        if (ys[i] < miny) miny = ys[i];
        if (maxx < xs[i]) maxx = xs[i];
        if (maxy < ys[i]) maxy = ys[i];
    }
    return make_rect(minx, miny, maxx, maxy);
}

static void recon_axis_init(pg_recon_axis* r) {
    r->mode = 0;
    r->s = 1;
    r->origin = 0;
    r->lo = r->hi = 0;
    r->size = 0;
    r->type = PG_BILINEAR;
    r->ramp = 0.0;
    r->smooth = 0;
}

static int snap_edge(double v, int hi) { return pg_clampi((int)lround(v), 0, pg_maxi(hi, 0)); }

pg_irect pg_layer_region(const pg_affine* layer_to_texel, const pg_rect* layer_bounds, int image_w, int image_h) {
    const pg_rect t = map_rect(layer_to_texel, layer_bounds);
    pg_irect r;
    r.left = snap_edge(t.left, image_w);
    r.top = snap_edge(t.top, image_h);
    r.right = snap_edge(t.right, image_w);
    r.bottom = snap_edge(t.bottom, image_h);
    return r;
}

int pg_axis_aligned(const pg_affine* m) {
    double big = fabs(m->sx), eps;
    int straight, turned;
    if (big < fabs(m->kx)) big = fabs(m->kx);
    if (big < fabs(m->ky)) big = fabs(m->ky);
    if (big < fabs(m->sy)) big = fabs(m->sy);
    eps = 1e-5 * big;
    straight = fabs(m->kx) <= eps && fabs(m->ky) <= eps;
    turned = fabs(m->sx) <= eps && fabs(m->sy) <= eps;
    return big > 0.0 && (straight || turned);
}

pg_recon_axis pg_recon_axis_of(const pg_axis_lock* lock, int lo, int hi) {
    pg_recon_axis r;
    recon_axis_init(&r);
    r.lo = lo;
    r.hi = hi;
    if (lock->locked && lock->grid.n > 0 && lock->grid.s > 0) {
        /* Bilinear grids under exact_below (only the exact fit locks them) read the tap tables; every
         * other grid keeps Pass B's own taps. A sharp grid has a flat texel in every pixel (its centre's,
         * as a plateau grid's) when its flats are a texel wide; else the tables. Android compares with
         * the default tuning's. */
        const pg_grid* g = &lock->grid;
        r.mode = g->type == PG_PLATEAU ? 1
                 : g->type == PG_SHARP ? (g->s - g->ramp >= 1.0 - 1e-9 ? 1 : 3)
                 : g->s < kExactBelowDefault ? 3
                                             : 2;
        r.s = g->s;
        r.origin = lo + g->origin;
        r.size = g->n;
        r.type = g->type;
        r.ramp = g->ramp;
        r.smooth = g->smooth;
        if (lock->tap_hi > lock->tap_lo) {
            r.lo = lo + lock->tap_lo;
            r.hi = lo + lock->tap_hi;
        }
    } else {
        r.size = hi - lo;
    }
    return r;
}

int pg_screen_pixels(const pg_axis_lock* lock) {
    return lock->locked && lock->tap_hi > lock->tap_lo && lock->grid.type == PG_PLATEAU && lock->grid.s == 1.0;
}

/* ---- Pass B's tap tables (bilinear grids under exact_below) ----------------------------------- */

static pg_tap_run tap_run_single(int first, double w) {
    pg_tap_run run;
    int i;
    run.first = first;
    run.count = 1;
    for (i = 0; i < PG_MAX_TAPS; i++) run.weight[i] = 0.0;
    run.weight[0] = w;
    return run;
}

/* windowTaps(): the weights over texels [j0, j0 + count) that rebuild native pixel k of a bilinear
 * grid with the least noise gain: sum_j w_j A_j = e_k, where texel j shows (1 - q) n[a] + q n[a + 1]
 * at u = a + q, its centre in pixel units, with the pixels clamped to the grid's ends. The minimum-
 * norm solution of the normal equations (a little ridge). Returns how far it is from exact (0: exact
 * for a frame scaled from the grid), or a large value when the window leaves [lo, hi) or the grid. */
static double window_taps(const pg_grid* g, int k, int lo, int hi, int j0, int count, double* w) {
    struct {
        int a, b;
        double p, q;
    } rows[PG_MAX_TAPS];
    double m[PG_MAX_TAPS + 1][PG_MAX_TAPS + 1];
    double y[PG_MAX_TAPS + 1];
    double back[PG_MAX_TAPS + 1];
    int first = g->n, last = -1, i, u, c, r;
    double off = 0.0;
    if (j0 < lo || j0 + count > hi || j0 + 0.5 < g->origin || j0 + count - 0.5 >= grid_end(g)) return 1e9;
    for (i = 0; i < count; i++) {
        int kk, a, b;
        double fq, q;
        if (g->type == PG_SHARP) {
            sharp_texel(j0 + i + 0.5, g->s, g->origin, g->ramp, g->smooth, &kk, &fq);
        } else {
            const double uu = (j0 + i + 0.5 - g->origin) / g->s - 0.5;
            const double fl = floor(uu);
            kk = (int)fl;
            fq = uu - fl;
        }
        a = pg_clampi(kk, 0, g->n - 1);
        b = pg_clampi(kk + 1, 0, g->n - 1);
        q = a == b ? 0.0 : fq;
        rows[i].a = a;
        rows[i].b = b;
        rows[i].p = 1.0 - q;
        rows[i].q = q;
        first = pg_mini(first, a);
        last = pg_maxi(last, b);
    }
    if (k < first || k > last) return 1e9;
    u = last - first + 1;
    if (u > PG_MAX_TAPS + 1) return 1e9;
    for (r = 0; r <= PG_MAX_TAPS; r++) {
        y[r] = 0.0;
        back[r] = 0.0;
        for (c = 0; c <= PG_MAX_TAPS; c++) m[r][c] = 0.0;
    }
    for (i = 0; i < count; i++) {
        const int a = rows[i].a - first, b = rows[i].b - first;
        m[a][a] += rows[i].p * rows[i].p;
        if (rows[i].b != rows[i].a) {
            m[b][b] += rows[i].q * rows[i].q;
            m[a][b] += rows[i].p * rows[i].q;
            m[b][a] += rows[i].p * rows[i].q;
        }
    }
    for (i = 0; i < u; i++) m[i][i] += 1e-12;
    y[k - first] = 1.0;
    /* Gaussian elimination with partial pivoting (u is 7 at most). */
    for (c = 0; c < u; c++) {
        int piv = c;
        for (r = c + 1; r < u; r++)
            if (fabs(m[r][c]) > fabs(m[piv][c])) piv = r;
        if (piv != c) {
            double tmp;
            for (i = 0; i < u; i++) {
                tmp = m[c][i];
                m[c][i] = m[piv][i];
                m[piv][i] = tmp;
            }
            tmp = y[c];
            y[c] = y[piv];
            y[piv] = tmp;
        }
        for (r = c + 1; r < u; r++) {
            const double f = m[r][c] / m[c][c];
            for (i = c; i < u; i++) m[r][i] -= f * m[c][i];
            y[r] -= f * y[c];
        }
    }
    for (c = u - 1; c >= 0; c--) {
        for (i = c + 1; i < u; i++) y[c] -= m[c][i] * y[i];
        y[c] /= m[c][c];
    }
    for (i = 0; i < count; i++) {
        const int a = rows[i].a - first, b = rows[i].b - first;
        w[i] = rows[i].p * y[a] + (rows[i].b != rows[i].a ? rows[i].q * y[b] : 0.0);
        back[a] += w[i] * rows[i].p;
        if (rows[i].b != rows[i].a) back[b] += w[i] * rows[i].q;
    }
    back[k - first] -= 1.0;
    for (i = 0; i < u; i++) off = pg_maxd(off, fabs(back[i]));
    return off;
}

static const double kExactTaps = 1e-6;
/* Weights whose sizes add up to more than this turn a rounding step into as many: a pixel at a
 * border's edge, which the ring left out of the texels all but hides, would become noise. The
 * tracker's locks stay under 4.1. */
static const double kMaxTapGain = 6.0;

pg_tap_run pg_exact_taps(const pg_grid* g, int k, int lo, int hi, int count, int* exact_out) {
    pg_tap_run run = tap_run_single(pg_clampi((int)floor(grid_centre(g, k)), lo, hi - 1), 1.0);
    double w[PG_MAX_TAPS];
    double best_off = 1e9, best_norm = 1e9, sum = 0.0, gain = 0.0;
    int c, j0, i;
    if (exact_out) *exact_out = 0;
    if (g->n <= 0 || !(g->s > 0.0) || hi <= lo) return run;
    count = pg_clampi(count, 1, PG_MAX_TAPS);
    /* Every window of `count` texels that can hold the pixel: the exact one with the least noise (the
     * sum of the weights' sizes), else the nearest to exact (at the grid's ends). */
    c = (int)floor(grid_centre(g, k));
    for (j0 = c - count + 1; j0 <= c + 1; j0++) {
        const double off = window_taps(g, k, lo, hi, j0, count, w);
        double norm = 0.0;
        int exact, better;
        if (off >= 1e9) continue;
        for (i = 0; i < count; i++) norm += fabs(w[i]);
        exact = off <= kExactTaps;
        better = exact ? (best_off > kExactTaps || norm < best_norm) : off < best_off;
        if (!better) continue;
        best_off = exact ? 0.0 : off;
        best_norm = norm;
        run.first = j0;
        run.count = count;
        for (i = 0; i < PG_MAX_TAPS; i++) run.weight[i] = i < count ? w[i] : 0.0;
    }
    /* The taps sum to 1 when exact; the ends' near-exact ones are made to, so flat areas stay flat. */
    for (i = 0; i < run.count; i++) sum += run.weight[i];
    if (fabs(sum) < 1e-6) return tap_run_single(pg_clampi(c, lo, hi - 1), 1.0);
    for (i = 0; i < run.count; i++) {
        run.weight[i] /= sum;
        gain += fabs(run.weight[i]);
    }
    if (gain > kMaxTapGain) return tap_run_single(pg_clampi(c, lo, hi - 1), 1.0);
    if (exact_out) *exact_out = best_off <= kExactTaps;
    return run;
}

/* interiorPixel(): pixel k's taps have a whole window of PG_MAX_TAPS texels on either side inside the
 * grid and [lo, hi): such a pixel's taps depend only on where its centre falls in its texel. */
static int interior_pixel(const pg_grid* g, int k, int lo, int hi) {
    const double c = grid_centre(g, k);
    return c - PG_MAX_TAPS >= pg_maxd((double)lo, g->origin) && c + PG_MAX_TAPS <= pg_mind((double)hi, grid_end(g));
}

/* The map of exactAxisTaps, by centre position relative to its texel: open addressing. */
static void tap_cache_clear(pg_tap_cache* cache) { memset(cache->used, 0, sizeof(cache->used)); }

static size_t tap_cache_slot(const pg_tap_cache* cache, int64_t key) {
    size_t h = (size_t)((uint64_t)key * 0x9E3779B97F4A7C15ull >> 32) & (PG_TAP_CACHE - 1);
    while (cache->used[h] && cache->key[h] != key) h = (h + 1) & (PG_TAP_CACHE - 1);
    return h;
}

/* One pass of exactAxisTaps at `count` taps: every pixel's taps into out (or only the interior
 * pixels' solutions, into the map, when out is NULL). Returns whether every interior pixel solved is
 * exact. */
static int exact_axis_pass(const pg_grid* g, int lo, int hi, int count, pg_tap_run* out, pg_tap_cache* cache) {
    int all = 1, k;
    tap_cache_clear(cache);
    for (k = 0; k < g->n; k++) {
        double c;
        int cell, exact = 0;
        int64_t key;
        size_t slot;
        pg_tap_run run;
        if (!interior_pixel(g, k, lo, hi)) {
            if (out) out[k] = pg_exact_taps(g, k, lo, hi, count, NULL);
            continue;
        }
        c = grid_centre(g, k);
        cell = (int)floor(c);
        key = (int64_t)llround((c - cell) * 1e7);
        slot = tap_cache_slot(cache, key);
        if (cache->used[slot]) {
            if (out) {
                out[k] = cache->run[slot];
                out[k].first += cell;
            }
            continue;
        }
        run = pg_exact_taps(g, k, lo, hi, count, &exact);
        all &= exact;
        if (out) out[k] = run;
        cache->used[slot] = 1;
        cache->key[slot] = key;
        cache->run[slot] = run;
        cache->run[slot].first -= cell;
    }
    return all;
}

/* exactAxisTaps(): every pixel's exact taps, with the fewest taps that rebuild the interior pixels
 * exactly, from the count the spacing needs (6 at 1.1 texels per pixel, 5 at 1.125, 4 at 1.2, 3 from
 * 1.25) up. An interior pixel's taps are solved once per position of its centre in its texel (a lock
 * exact over its span repeats them every few pixels). Returns the count; out (g->n entries) may be
 * NULL for the count alone. */
static int exact_axis_taps(const pg_grid* g, int lo, int hi, pg_tap_run* out, pg_tap_cache* cache) {
    int count = g->s >= 1.25 ? 3 : g->s >= 1.19 ? 4 : g->s >= 1.12 ? 5 : PG_MAX_TAPS;
    for (;; count++) {
        const int all = exact_axis_pass(g, lo, hi, count, out, cache);
        if (all || count >= PG_MAX_TAPS) return count;
    }
}

int pg_exact_tap_count(const pg_grid* g, int lo, int hi, pg_tap_cache* cache) {
    if (g->n <= 0 || g->n > PG_MAX_LEN) return PG_MAX_TAPS;
    return exact_axis_taps(g, lo, hi, NULL, cache);
}

int pg_axis_taps(const pg_recon_axis* r, pg_tap_run* out, int cap, pg_tap_cache* cache) {
    const pg_grid g = make_grid(r->s, r->origin, r->size, r->mode == 1 ? PG_PLATEAU : PG_BILINEAR);
    int k;
    if (r->size <= 0 || r->size > cap) return 0;
    if (r->mode == 3) {
        pg_grid model = g;
        if (r->type == PG_SHARP) {
            model.type = PG_SHARP;
            model.ramp = r->ramp;
            model.smooth = r->smooth;
        }
        exact_axis_taps(&model, r->lo, r->hi, out, cache);
        return r->size;
    }
    for (k = 0; k < r->size; k++) {
        if (r->mode == 0) {
            out[k] = tap_run_single(pg_clampi(r->lo + k, r->lo, r->hi - 1), 1.0);
        } else {
            const pg_taps n = pg_native_taps(&g, k, r->lo, r->hi);
            if (n.weight[1] == 0.0 || n.index[0] == n.index[1]) {
                out[k] = tap_run_single(n.index[0], n.weight[0] + n.weight[1]);
            } else {
                const int a = pg_mini(n.index[0], n.index[1]);
                out[k] = tap_run_single(a, 0.0);
                out[k].count = pg_mini(abs(n.index[0] - n.index[1]) + 1, PG_MAX_TAPS);
                if (n.index[0] - a < PG_MAX_TAPS) out[k].weight[n.index[0] - a] += n.weight[0];
                if (n.index[1] - a < PG_MAX_TAPS) out[k].weight[n.index[1] - a] += n.weight[1];
            }
        }
    }
    return r->size;
}

int pg_tap_count(const pg_tap_run* taps, int n) {
    int count = 1, k;
    for (k = 0; k < n; k++) count = pg_maxi(count, taps[k].count);
    return pg_mini(count, PG_MAX_TAPS);
}

void pg_pack_taps(const pg_tap_run* taps, int n, uint16_t* out) {
    const size_t width = (size_t)(n > 0 ? n : 0);
    size_t k;
    memset(out, 0, width * PG_TAP_ROWS * 4 * sizeof(uint16_t));
    for (k = 0; k < width; k++) {
        const pg_tap_run* t = &taps[k];
        uint16_t* const row0 = &out[k * 4];
        uint16_t* const row1 = &out[(width + k) * 4];
        const int count = pg_mini(t->count, PG_MAX_TAPS);
        const int first = pg_maxi(t->first, 0);
        int i;
        for (i = 0; i < count; i++) {
            if (i < 4)
                row0[i] = pg_float_to_half((float)t->weight[i]);
            else
                row1[i - 4] = pg_float_to_half((float)t->weight[i]);
        }
        row1[2] = pg_float_to_half((float)(first / 64));
        row1[3] = pg_float_to_half((float)(first % 64));
    }
}

static void resample_axis_init(pg_resample_axis* a) {
    a->span0 = a->span1 = 0;
    a->period = 1;
    a->origin = 0;
    a->sharp_k = 1;
    a->recon_offset = a->recon_lo = a->recon_hi = 0;
    a->locked = 0;
    a->texel = 0;
}

/* The axis lambda of planResample(). */
static void plan_axis(const pg_axis_lock* lock, double per_px, double enlarge, int lo, int hi, int analyse, int sharpen,
                      pg_resample_axis* a, pg_recon_axis* r) {
    pg_axis_lock none;
    pg_axis_lock_init(&none);
    a->span0 = lo;
    a->span1 = hi;
    *r = pg_recon_axis_of(analyse && sharpen ? lock : &none, lo, hi);
    if (r->mode != 0) {
        a->locked = 1;
        a->period = r->s;
        a->origin = r->origin;
        a->sharp_k = per_px > 0 ? pg_maxd(1.0, r->s / per_px) : 1.0;
        a->span0 = pg_maxd((double)lo, a->origin);
        a->span1 = pg_mind((double)hi, a->origin + r->size * r->s);
    } else {
        a->texel = sharpen && enlarge >= 1.05;
        a->sharp_k = a->texel && per_px > 0 ? pg_maxd(1.0, 1.0 / per_px) : 1.0;
    }
}

static void recon_clamp(pg_resample_axis* a, const pg_recon_axis* r, int lo, int hi, int direct, int reconstruct) {
    if (direct) {
        /* From position within the grid back to the buffer's own texels. */
        a->recon_offset = a->origin;
        a->recon_lo = r->lo + 0.5;
        a->recon_hi = r->hi - 0.5;
    } else if (a->locked) {
        a->recon_lo = 0.5;
        a->recon_hi = r->size - 0.5;
    } else if (reconstruct) {
        a->recon_offset = -lo;
        a->recon_lo = 0.5;
        a->recon_hi = r->size - 0.5;
    } else {
        a->recon_lo = lo + 0.5;
        a->recon_hi = hi - 0.5;
    }
}

int pg_plan_resample(const pg_affine* layer_to_texel, const pg_affine* layer_to_display, const pg_rect* layer_bounds,
                     const pg_rect* display_clip, double scale_x, double scale_y, int image_w, int image_h,
                     const pg_axis_lock* lock_x, const pg_axis_lock* lock_y, int analyse, int sharpen,
                     pg_resample_plan* plan) {
    pg_affine display_to_layer, frame_from_display, texel_to_layer, m;
    pg_resample_plan p;
    pg_rect picture, projected;
    double cx, cy, per_px_x, per_px_y, enlarge_x = 0.0, enlarge_y = 0.0;
    if (rect_empty(layer_bounds) || rect_empty(display_clip) || !(scale_x > 0) || !(scale_y > 0) || image_w <= 0 ||
        image_h <= 0)
        return 0;
    if (!pg_affine_invert(layer_to_display, &display_to_layer)) return 0;
    cx = 0.5 * (display_clip->left + display_clip->right);
    cy = 0.5 * (display_clip->top + display_clip->bottom);
    /* Display position p shows frame position C + (p - C) / S. */
    frame_from_display = pg_affine_identity();
    frame_from_display.sx = 1.0 / scale_x;
    frame_from_display.tx = cx - cx / scale_x;
    frame_from_display.sy = 1.0 / scale_y;
    frame_from_display.ty = cy - cy / scale_y;

    p.display_to_texel = pg_affine_identity();
    p.dst = make_rect(0, 0, 0, 0);
    p.src_clamp = make_rect(0, 0, 0, 0);
    p.region.left = p.region.top = p.region.right = p.region.bottom = 0;
    resample_axis_init(&p.x);
    resample_axis_init(&p.y);
    recon_axis_init(&p.recon_x);
    recon_axis_init(&p.recon_y);
    p.reconstruct = 0;
    p.direct = 0;
    p.per_px_x = p.per_px_y = 1;
    {
        const pg_affine a = pg_affine_then(&frame_from_display, &display_to_layer);
        p.display_to_texel = pg_affine_then(&a, layer_to_texel);
    }

    picture = map_rect(layer_to_display, layer_bounds);
    projected = make_rect(cx + (picture.left - cx) * scale_x, cy + (picture.top - cy) * scale_y,
                          cx + (picture.right - cx) * scale_x, cy + (picture.bottom - cy) * scale_y);
    p.dst = make_rect(pg_maxd(projected.left, display_clip->left), pg_maxd(projected.top, display_clip->top),
                      pg_mind(projected.right, display_clip->right), pg_mind(projected.bottom, display_clip->bottom));
    if (rect_empty(&p.dst)) return 0;

    p.region = pg_layer_region(layer_to_texel, layer_bounds, image_w, image_h);
    if (irect_empty(&p.region)) return 0;
    p.src_clamp = make_rect(p.region.left + 0.5, p.region.top + 0.5, p.region.right - 0.5, p.region.bottom - 0.5);

    m = p.display_to_texel;
    if (!pg_axis_aligned(&m) || !pg_axis_aligned(layer_to_texel)) return 0;
    /* Texels per display pixel along each texel axis, and how much the layer itself enlarges each
     * texel axis on the display (before the crop's scaling). */
    per_px_x = hypot(m.sx, m.kx);
    per_px_y = hypot(m.ky, m.sy);
    p.per_px_x = per_px_x;
    p.per_px_y = per_px_y;
    if (pg_affine_invert(layer_to_texel, &texel_to_layer)) {
        const pg_affine texel_to_display = pg_affine_then(&texel_to_layer, layer_to_display);
        enlarge_x = hypot(texel_to_display.sx, texel_to_display.ky);
        enlarge_y = hypot(texel_to_display.kx, texel_to_display.sy);
    }

    plan_axis(lock_x, per_px_x, enlarge_x, p.region.left, p.region.right, analyse, sharpen, &p.x, &p.recon_x);
    plan_axis(lock_y, per_px_y, enlarge_y, p.region.top, p.region.bottom, analyse, sharpen, &p.y, &p.recon_y);
    p.direct = p.x.locked && p.y.locked && pg_screen_pixels(lock_x) && pg_screen_pixels(lock_y);
    p.reconstruct = !p.direct && (p.x.locked || p.y.locked);
    recon_clamp(&p.x, &p.recon_x, p.region.left, p.region.right, p.direct, p.reconstruct);
    recon_clamp(&p.y, &p.recon_y, p.region.top, p.region.bottom, p.direct, p.reconstruct);
    *plan = p;
    return 1;
}

/* ---- A custom preset on the native pixels ----------------------------------------------------- */

pg_upright pg_upright_of(const pg_affine* m) {
    pg_upright u;
    /* Layer (x, y) to texel: straight, tx follows x and ty follows y; turned, tx follows y and ty
     * follows x. Upright x is the layer's x. */
    u.swap = fabs(m->sx) < fabs(m->kx);
    if (u.swap) {
        u.flip_x = m->ky < 0; /* texel y along layer x */
        u.flip_y = m->kx < 0; /* texel x along layer y */
    } else {
        u.flip_x = m->sx < 0;
        u.flip_y = m->sy < 0;
    }
    return u;
}

/* (a, b) across the texel-axes area, each in [0, 1], to the same point upright. */
static pg_affine normalised_to_upright(const pg_upright* u) {
    pg_affine r = pg_affine_identity();
    if (u->swap) {
        r.sx = 0;
        r.kx = 1;
        r.ky = 1;
        r.sy = 0;
    }
    if (u->flip_x) {
        r.sx = -r.sx;
        r.kx = -r.kx;
        r.tx = 1 - r.tx;
    }
    if (u->flip_y) {
        r.ky = -r.ky;
        r.sy = -r.sy;
        r.ty = 1 - r.ty;
    }
    return r;
}

static void native_extent(const pg_recon_axis* r, double* lo, double* hi) {
    *lo = r->mode != 0 ? r->origin : r->lo;
    *hi = r->mode != 0 ? r->origin + r->size * r->s : r->hi;
}

static int output_pixels(double texels, double per_px) {
    return pg_clampi((int)lround(texels / per_px), 1, PG_MAX_NATIVE_OUTPUT);
}

int pg_plan_native(const pg_resample_plan* plan, const pg_affine* layer_to_texel, pg_native_view* view) {
    pg_native_view v;
    pg_affine to_upright, native_to_upright, texel_to_normalised, a, b;
    int out_x, out_y;
    memset(&v, 0, sizeof(v));
    v.upright_to_native = pg_affine_identity();
    v.texel_to_output = pg_affine_identity();
    /* A locked axis's native pixels cover the grid's cells, an unlocked one's the region's texels. */
    native_extent(&plan->recon_x, &v.texel.left, &v.texel.right);
    native_extent(&plan->recon_y, &v.texel.top, &v.texel.bottom);
    v.native_w = plan->recon_x.size;
    v.native_h = plan->recon_y.size;
    if (rect_empty(&v.texel) || v.native_w <= 0 || v.native_h <= 0 || !(plan->per_px_x > 0) || !(plan->per_px_y > 0))
        return 0;
    out_x = output_pixels(v.texel.right - v.texel.left, plan->per_px_x); /* along texel x */
    out_y = output_pixels(v.texel.bottom - v.texel.top, plan->per_px_y);
    v.upright = pg_upright_of(layer_to_texel);
    v.upright_w = v.upright.swap ? v.native_h : v.native_w;
    v.upright_h = v.upright.swap ? v.native_w : v.native_h;
    v.out_w = v.upright.swap ? out_y : out_x;
    v.out_h = v.upright.swap ? out_x : out_y;

    to_upright = normalised_to_upright(&v.upright);
    /* Native (texel axes) pixel position to upright: normalise, turn, scale. */
    a = affine_scale(1.0 / v.native_w, 1.0 / v.native_h);
    b = pg_affine_then(&a, &to_upright);
    a = affine_scale(v.upright_w, v.upright_h);
    native_to_upright = pg_affine_then(&b, &a);
    if (!pg_affine_invert(&native_to_upright, &v.upright_to_native)) return 0;
    texel_to_normalised = pg_affine_identity();
    texel_to_normalised.sx = 1.0 / (v.texel.right - v.texel.left);
    texel_to_normalised.tx = -v.texel.left / (v.texel.right - v.texel.left);
    texel_to_normalised.sy = 1.0 / (v.texel.bottom - v.texel.top);
    texel_to_normalised.ty = -v.texel.top / (v.texel.bottom - v.texel.top);
    b = pg_affine_then(&texel_to_normalised, &to_upright);
    a = affine_scale(v.out_w, v.out_h);
    v.texel_to_output = pg_affine_then(&b, &a);
    *view = v;
    return 1;
}

/* ---- Android's crop geometry ------------------------------------------------------------------ */

int pg_crop_scale(pg_crop crop, float display_w, float display_h, float* sx, float* sy) {
    const float k_crop = 10.f / 9.f;
    float m, aw, ah;
    if (!(display_w > 0.f) || !(display_h > 0.f)) return 0;
    if (crop == PG_CROP_NONE) {
        *sx = 1.f;
        *sy = 1.f;
        return 1;
    }
    if (crop == PG_CROP_4X3) {
        *sx = k_crop;
        *sy = k_crop;
        return 1;
    }
    m = pg_minf(display_w, display_h);
    aw = display_w;
    ah = display_w * 3.f / 4.f;
    if (ah > display_h) {
        ah = display_h;
        aw = display_h * 4.f / 3.f;
    }
    *sx = k_crop * m / aw;
    *sy = m / ah;
    return 1;
}
