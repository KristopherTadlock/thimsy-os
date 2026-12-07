/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The pixel-grid detector (PixelGrid.h): Android's ThimsyPixelGrid.cpp ported to C11 that also
 * compiles as C++. Each function keeps the C++'s name in its comment and its arithmetic in the same
 * order and precision (float where the C++ works in float), so both copies give the same locks on the
 * same profiles (the parity test). Where the C++ sorts, the order of equal keys is the one its
 * std::sort gives for up to 16 elements (stable), which is every case the estimator meets in
 * practice.
 */
#include "PixelGrid.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double kTwoPi = 6.283185307179586476925286766559;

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
    return g;
}

static pg_grid grid_default(void) { return make_grid(0.0, 0.0, 0, PG_BILINEAR); }
static double grid_end(const pg_grid* g) { return g->origin + g->n * g->s; }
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
    t->s_min = 1.5;
    t->s_max = 8.0;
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

/* pairCoherence(). windows_agree is left as it was when there is no energy on either parity. */
static pg_coherence pair_coherence(const pg_profile* p, pg_span span, double hint, const pg_tuning* t,
                                   int* windows_agree) {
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

/* spectrumPeaks(): frequencies (cycles per texel) where the events' spectrum peaks, strongest first,
 * at most 16. Returns their count. */
static int spectrum_peaks(const pg_events* ev, pg_span span, const pg_tuning* t, pg_workspace* ws, double* out) {
    double mag[PG_MAX_PEAKS];
    int found = 0, n = 256, i, m, lo, hi;
    double* re = ws->fft_re;
    double* im = ws->fft_im;
    if (ev->total <= 0.0) return 0;
    for (i = 0; i < PG_MAX_PEAKS; i++) mag[i] = 0.0;
    while (n < 4 * pg_maxi(span_length(span), 1)) n <<= 1;
    if (n > 4 * PG_MAX_LEN) return 0; /* never: a span is at most PG_MAX_LEN long */
    for (i = 0; i < n; i++) re[i] = im[i] = 0.0;
    for (i = 0; i < ev->count; i++) {
        const size_t idx = (size_t)floor(ev->pos[i]) - (size_t)span.start;
        if (idx < (size_t)n) re[idx] += ev->weight[i];
    }
    fft(re, im, n);
    lo = pg_maxi(2, (int)ceil((double)n / t->s_max) - 1);
    hi = pg_mini(n / 2 - 2, (int)floor((double)n / t->s_min) + 1);
    for (m = lo; m <= hi; m++) {
        const double before = cplx_abs(cplx(re[m - 1], im[m - 1]));
        const double here = cplx_abs(cplx(re[m], im[m]));
        const double after = cplx_abs(cplx(re[m + 1], im[m + 1]));
        double den, delta, freq;
        int at;
        if (here < before || here < after || here < 0.15 * ev->total) continue;
        den = before - 2.0 * here + after;
        delta = den < 0.0 ? pg_clampd(0.5 * (before - after) / den, -0.5, 0.5) : 0.0;
        freq = (m + delta) / (double)n;
        /* A stable descending insert, keeping the 16 strongest. */
        at = found;
        while (at > 0 && mag[at - 1] < here) at--;
        if (at >= PG_MAX_PEAKS) continue;
        for (i = pg_mini(found, PG_MAX_PEAKS - 1); i > at; i--) {
            mag[i] = mag[i - 1];
            out[i] = out[i - 1];
        }
        mag[at] = here;
        out[at] = freq;
        if (found < PG_MAX_PEAKS) found++;
    }
    return found;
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
    return 1;
}

static void profile_copy(pg_profile* dst, const pg_profile* src) {
    const size_t bytes = sizeof(float) * (size_t)src->n;
    dst->n = src->n;
    memcpy(dst->e, src->e, bytes);
    memcpy(dst->f, src->f, bytes);
    memcpy(dst->max_r, src->max_r, bytes);
    memcpy(dst->max_g, src->max_g, bytes);
    memcpy(dst->max_b, src->max_b, bytes);
    memcpy(dst->range, src->range, bytes);
}

int pg_sample_line(int r, int lines, int across) {
    return pg_mini(across - 1, (int)floor((r + 0.5) * across / lines));
}

static float px_of(const uint8_t* rgba, size_t row_bytes, int left, int top, int x, int y, int c) {
    return rgba[(size_t)(top + y) * row_bytes + (size_t)((left + x) * 4 + c)] / 255.f;
}

int pg_compute_profiles(const uint8_t* rgba, size_t row_bytes, int left, int top, int width, int height,
                        const pg_tuning* t, pg_profile* horizontal, pg_profile* vertical) {
    const int lines = t->sample_lines;
    int axis, ok = 1;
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

static float clean_half(uint16_t h) {
    const float v = pg_half_to_float(h);
    return isfinite(v) ? pg_maxf(v, 0.f) : 0.f;
}

int pg_unpack_profiles(const uint16_t* rgba_f16, size_t row_bytes, int width, int height, pg_profile* horizontal,
                       pg_profile* vertical) {
    int axis;
    if (rgba_f16 == NULL || width <= 0 || height <= 0 || width > PG_MAX_LEN || height > PG_MAX_LEN ||
        row_bytes < 4 * sizeof(uint16_t) * (size_t)pg_maxi(width, height))
        return 0;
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
    }
    return 1;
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
        pg_coherence c = pair_coherence(p, span, origin, t, &agree);
        if (!agree) c.rho = pg_mind(c.rho, t->rho_hold * 0.99);
        return c;
    }
    events_of(p, span, type, &ws->scratch);
    return measure_events(&ws->scratch, span, type, s, origin);
}

int pg_same_grid(const pg_grid* a, const pg_grid* b, const pg_tuning* t) {
    int n;
    if (a->type != b->type || a->s <= 0.0 || b->s <= 0.0) return 0;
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
}

/* The refine lambda of estimate(). */
static int refine_candidate(const pg_events* ev, pg_grid_type type, double f0, pg_span span, const pg_tuning* t,
                            pg_candidate* c) {
    const pg_fit fit = phase_fit(ev, span, f0, t);
    double s;
    pg_coherence co;
    if (!fit.ok || fit.freq <= 0.0) return 0;
    s = 1.0 / fit.freq;
    if (s < t->s_min * 0.98 || s > t->s_max * 1.02) return 0;
    co = measure_events(ev, span, type, s, span.start);
    c->grid = make_grid(s, co.origin, 0, type);
    c->rho = co.rho;
    c->rms = fit.rms;
    c->off_grid = co.off_grid;
    return co.rho >= t->rho_acquire && fit.rms <= t->fit_rms_max;
}

#define PG_MAX_FREQS (4 * PG_MAX_PEAKS)

void pg_estimate(const pg_profile* p, pg_span span, const pg_tuning* t, pg_workspace* ws, pg_axis_frame* out) {
    const pg_events* plateau = &ws->plateau;
    const pg_events* bilinear = &ws->bilinear;
    double freqs[PG_MAX_FREQS];
    pg_candidate accepted[PG_MAX_FREQS + 1];
    pg_candidate best;
    int nfreq, nacc = 0, i, n0, agree;
    double nearest_off = 1.0;
    pg_grid g;

    axis_frame_init(out);
    out->span = span;
    if (!pg_has_evidence(p, span, t)) return;
    out->evidence = PG_EVIDENCE_UNSTABLE;

    events_of(p, span, PG_PLATEAU, &ws->plateau);
    events_of(p, span, PG_BILINEAR, &ws->bilinear);

    /* Events sit on a lattice of texel centres or boundaries, so a frequency f and 1 - f look the
     * same to the spectrum: grids under 2 texels per pixel are found through their mirror. */
    nfreq = spectrum_peaks(plateau, span, t, ws, freqs);
    nfreq += spectrum_peaks(bilinear, span, t, ws, freqs + nfreq);
    n0 = nfreq;
    for (i = 0; i < n0; i++) {
        if (1.0 - freqs[i] <= 1.02 / t->s_min) freqs[nfreq++] = 1.0 - freqs[i];
    }

    for (i = 0; i < nfreq; i++) {
        pg_candidate c;
        c.grid = grid_default();
        c.rho = 0.0;
        c.rms = 1.0;
        c.off_grid = 1.0;
        if (refine_candidate(plateau, PG_PLATEAU, freqs[i], span, t, &c)) {
            accepted[nacc++] = c;
            continue;
        }
        if (refine_candidate(bilinear, PG_BILINEAR, freqs[i], span, t, &c)) {
            /* A plateau source's second differences are coherent too, half a pixel off: a bilinear
             * grid has to have incoherent steps. */
            const pg_coherence steps = measure_events(plateau, span, PG_PLATEAU, c.grid.s, span.start);
            if (steps.rho < t->rho_hold) accepted[nacc++] = c;
        }
    }
    if (t->s_min <= 2.0 && t->s_max >= 2.0) {
        int pagree = 0;
        const pg_coherence pc = pair_coherence(p, span, span.start, t, &pagree);
        if (pagree && pc.rho >= t->rho_acquire) {
            const pg_coherence steps = measure_events(plateau, span, PG_PLATEAU, 2.0, span.start);
            if (steps.rho < t->rho_acquire) {
                pg_candidate c;
                c.grid = make_grid(2.0, pc.origin, 0, PG_BILINEAR);
                c.rho = pc.rho;
                c.rms = 0.0;
                c.off_grid = 0.0;
                accepted[nacc++] = c;
            }
        }
    }
    if (nacc == 0) return;

    /* The coarsest grid that explains the events: the frame's apparent resolution (the first of the
     * largest period, as a stable sort puts it first). */
    best = accepted[0];
    for (i = 1; i < nacc; i++)
        if (accepted[i].grid.s > best.grid.s) best = accepted[i];

    /* Energy off the grid: a finer grid that explains it, or detail finer than any grid that can be
     * rebuilt. */
    if (best.off_grid > t->off_grid_max) {
        int moved = 0, m;
        for (m = 2; m <= 4 && !moved; m++) {
            const double s = best.grid.s / m;
            const pg_events* ev;
            pg_coherence co;
            if (s < t->s_min) break;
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
        if (!moved) return;
    }

    /* Check the grid against its exact model where knots and steps do not share texels (s >= 2). A
     * grid that fails has energy it cannot account for: detail finer than it, or it is the alias of
     * a grid under 2 texels per pixel, of period s / (s - 1). */
    if (best.grid.s >= 2.0 - 1e-3 && !is_double_bilinear(best.grid.type, best.grid.s)) {
        int consistent = 1;
        if (best.grid.type == PG_BILINEAR) {
            const pg_split sp = best_split(p, span, &best.grid, 0, 1);
            consistent = sp.excess <= 0.001;
            /* In the range where it can be an alias (up to 3 texels per pixel), a grid whose origin is
             * far from both edges of the span may be one; such a frame still reports its grid, for
             * the bob detector, but never locks. */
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
            if (consistent) best.grid.origin = sp.origin;
        }
        if (!consistent) {
            double partner;
            const pg_events* ev;
            pg_coherence cp;
            int explains;
            if (best.grid.s <= 2.0 + 1e-3) return;
            partner = best.grid.s / (best.grid.s - 1.0);
            ev = best.grid.type == PG_PLATEAU ? plateau : bilinear;
            cp = measure_events(ev, span, best.grid.type, partner, best.grid.origin);
            explains = cp.rho >= t->rho_acquire &&
                       (best.grid.type == PG_BILINEAR || fit_edges(plateau, partner, cp.origin, ws).off <= 0.03);
            if (!explains || partner < t->s_min) return;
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

    /* Under 2 texels per pixel nothing but the comb sees the grid, and the comb cannot tell it from
     * the alias of a coarser one, so it needs positive evidence. */
    if (best.grid.s < 2.0 - 1e-3) {
        if (best.grid.type == PG_PLATEAU) {
            if (nearest_off > 0.03) return;
        } else {
            const double partner = best.grid.s / (best.grid.s - 1.0);
            const pg_coherence cp = measure_events(bilinear, span, PG_BILINEAR, partner, best.grid.origin);
            const pg_grid pg2 = make_grid(partner, cp.origin, 0, PG_BILINEAR);
            const pg_split sp = best_split(p, span, &pg2, 0, 1);
            if (sp.excess <= 0.001) return;
        }
    }

    /* Place it on the measured span, or on the mirrored one when that is the one its edges fit. */
    g = best.grid;
    agree = place_on_span(&g, span, t->origin_tolerance);
    out->span = span;
    if (best.grid.type == PG_PLATEAU && nearest_off <= 0.03) {
        /* A nearest grid agrees with an edge its range of origins includes. */
        pg_span spans[2];
        int si;
        spans[0] = span;
        spans[1] = pg_mirror_span(span, p->n);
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
                out->mirrored = !span_equal(sp, span);
                break;
            }
        }
    }
    if (!agree) {
        const pg_span mirrored = pg_mirror_span(span, p->n);
        if (!span_equal(mirrored, span)) {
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
     * span, when that explains the events as well as the measured one. */
    if (agree) {
        const pg_span sp = out->span;
        const pg_grid exact = make_grid((double)span_length(sp) / g.n, (double)sp.start, g.n, g.type);
        int ok;
        if (g.type == PG_PLATEAU && nearest_off <= 0.03) {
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
}

int pg_axis_lock_equal(const pg_axis_lock* a, const pg_axis_lock* b) {
    if ((a->locked != 0) != (b->locked != 0) || (a->bob != 0) != (b->bob != 0)) return 0;
    if (!a->locked) return 1;
    return a->grid.n == b->grid.n && a->grid.type == b->grid.type && a->grid.s == b->grid.s &&
           a->grid.origin == b->grid.origin;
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
}

void pg_axis_tracker_reset(pg_axis_tracker* a) {
    const pg_tuning t = a->t;
    pg_axis_tracker_init(a, a->vertical, &t);
}

static void lock_to(pg_axis_tracker* a, pg_grid g) {
    a->lock.locked = 1;
    a->lock.grid = g;
    a->hold_count = 0;
    a->last_against = 0;
    a->candidate_frames = 0;
    a->candidate_doubtful = 0;
    a->candidate_decisive = 0;
    a->refine_factor = 0;
    a->refine_frames = 0;
    a->span_changes = 0;
    a->moved_fits = 0;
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
}

static void push_phase(pg_axis_tracker* a, pg_grid g) {
    if (a->phase_count == PG_MAX_PHASES) { /* never: noteBob trims to bob_pairs + 1 every frame */
        memmove(&a->phases[0], &a->phases[1], sizeof(a->phases[0]) * (PG_MAX_PHASES - 1));
        a->phase_count--;
    }
    a->phases[a->phase_count++] = g;
}

/* evaluateLock(). */
static int evaluate_lock(pg_axis_tracker* a, const pg_profile* p, pg_span span, int* against, pg_workspace* ws) {
    const pg_grid g = a->lock.grid;
    const pg_coherence c = pg_measure(p, span, g.type, g.s, g.origin, &a->t, ws);
    pg_grid measured;
    int m;
    *against = c.rho < a->t.rho_against;
    a->frame.rho = c.rho;
    a->frame.off_grid = c.off_grid;
    if (c.rho < a->t.rho_hold || fabs(c.phase_error) > a->t.hold_phase_tolerance) {
        a->refine_factor = 0;
        return 0;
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

int pg_axis_tracker_push(pg_axis_tracker* a, const pg_profile* p, int64_t now, pg_workspace* ws) {
    const pg_axis_lock before = a->lock;
    const pg_tuning* t = &a->t;
    const pg_span measured = pg_find_span(p, t);
    const int duplicate = a->have_prev && !span_empty(measured) && pg_is_duplicate(p, &a->prev, measured, t);
    int phases, lock_good = 1, against = 0, moved = 0, need;
    pg_axis_frame est;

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
                lock_to(a, a->candidate);
            } else if (a->lock.locked && a->span_changes >= 1 && a->span_changes + 1 >= t->span_change_frames &&
                       ((a->candidate_frames >= 1 && a->candidate_decisive) || a->moved_fits)) {
                /* The picture moved or resized: to the grid its frame was decisive about, or to the
                 * lock's own grid on the new span. */
                const pg_grid g = a->candidate_frames >= 1 && a->candidate_decisive ? a->candidate : a->moved_grid;
                a->duplicate_used = 1;
                lock_to(a, g);
                a->uni = measured;
            } else if (a->lock.locked && a->last_against && a->hold_count >= 1 && !a->hold[0].good) {
                a->duplicate_used = 1;
                if (a->candidate_frames >= 1 && a->candidate_decisive &&
                    !pg_same_grid(&a->candidate, &a->lock.grid, t)) {
                    lock_to(a, a->candidate);
                } else {
                    unlock_axis(a);
                    a->uni = measured;
                }
            }
        }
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
    if (a->lock.locked) {
        /* The picture moved or resized: content outside the lock, or at least a native pixel of the
         * lock empty at both ends (dark content at one edge keeps the lock). A moved picture is
         * judged on its own span, not the union of the old one. */
        const pg_grid g = a->lock.grid;
        const int outside = measured.start < g.origin - 1.0 || measured.end > grid_end(&g) + 1.0;
        const int shrunk = measured.start >= g.origin + g.s && measured.end <= grid_end(&g) - g.s;
        moved = outside || shrunk;
        lock_good = evaluate_lock(a, p, moved ? measured : a->uni, &against, ws);
        a->span_changes = moved ? a->span_changes + 1 : 0;
        a->moved_fits = 0;
        if (moved && lock_good) {
            a->moved_grid = g;
            a->moved_fits = place_on_span(&a->moved_grid, measured, t->origin_tolerance) && a->moved_grid.n > 0;
        }
    }

    axis_frame_init(&est);
    if (!a->lock.locked || !lock_good || moved) {
        /* A moved picture is estimated on its own span, not the union of the old one, so the
         * candidate counter can confirm its grid while the old lock still holds. */
        pg_estimate(p, moved ? measured : a->uni, t, ws, &est);
        if (est.evidence == PG_EVIDENCE_GRID) {
            if (a->phase_count == phases) push_phase(a, est.grid);
        }
        if (est.evidence == PG_EVIDENCE_GRID && !est.edge_far) {
            if (a->candidate_frames > 0 && pg_same_grid(&a->candidate, &est.grid, t)) {
                a->candidate_frames++;
            } else {
                a->candidate_frames = 1;
                a->candidate_doubtful = 0;
            }
            a->candidate = est.grid;
            a->candidate_doubtful |= est.confidence == PG_CONFIDENCE_DOUBTFUL;
            a->candidate_decisive = est.confidence == PG_CONFIDENCE_DECISIVE;
        } else {
            a->candidate_frames = 0;
        }
    } else {
        est.evidence = PG_EVIDENCE_GRID;
        est.grid = a->lock.grid;
        est.span = a->uni;
        est.rho = a->frame.rho;
        est.off_grid = a->frame.off_grid;
        a->candidate_frames = 0;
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
            if (a->candidate_frames >= need)
                lock_to(a, a->candidate);
            else if (a->moved_fits)
                lock_to(a, a->moved_grid);
            else
                unlock_axis(a);
            a->uni = measured;
        } else if (bad >= 2) {
            if (a->candidate_frames >= need && !pg_same_grid(&a->candidate, &a->lock.grid, t)) {
                lock_to(a, a->candidate);
            } else {
                unlock_axis(a);
                a->uni = measured;
            }
        } else if (lock_good && a->refine_factor > 0 && a->refine_frames >= t->refine_frames) {
            lock_to(a, a->refine_grid);
        }
    } else if (a->candidate_frames >= need) {
        lock_to(a, a->candidate);
    }
    return !pg_axis_lock_equal(&a->lock, &before);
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
    const int x = pg_axis_tracker_push(&t->x, horizontal, time_ns, &t->ws);
    const int y = pg_axis_tracker_push(&t->y, vertical, time_ns, &t->ws);
    return x || y;
}

void pg_tracker_reset(pg_tracker* t) {
    pg_axis_tracker_reset(&t->x);
    pg_axis_tracker_reset(&t->y);
}

static int format_axis(const pg_axis_lock* l, int texel, char* out, size_t cap) {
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
        r.mode = lock->grid.type == PG_PLATEAU ? 1 : 2;
        r.s = lock->grid.s;
        r.origin = lo + lock->grid.origin;
        r.size = lock->grid.n;
    } else {
        r.size = hi - lo;
    }
    return r;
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

static void recon_clamp(pg_resample_axis* a, const pg_recon_axis* r, int lo, int hi, int reconstruct) {
    if (a->locked) {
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
    p.reconstruct = p.x.locked || p.y.locked;
    recon_clamp(&p.x, &p.recon_x, p.region.left, p.region.right, p.reconstruct);
    recon_clamp(&p.y, &p.recon_y, p.region.top, p.region.bottom, p.reconstruct);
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
