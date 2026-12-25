/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 */

#include "ThimsyGridBorder.h"

#include <string.h>

// --- The lines of a readback ---------------------------------------------------------------------

typedef struct {
    const tgb_plan* plan;
    const uint8_t* rgba;
    size_t row_bytes;
    int32_t width, height;
} line_set;

static int32_t min_i(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t max_i(int32_t a, int32_t b) { return a > b ? a : b; }
static int32_t abs_i(int32_t a) { return a < 0 ? -a : a; }

// The digit a ring pixel carries, or -1 for any other pixel. Exact: a blended ring isn't one.
static int32_t ring_digit(const uint8_t* p) {
    return p[2] == 1 && p[1] == 0 && p[0] >= 1 && p[0] <= 4 ? p[0] - 1 : -1;
}

static const uint8_t* slot_pixels(const line_set* in, int32_t slot) {
    return in->rgba + (size_t)slot * in->row_bytes;
}

// Row (or column) `at`, where a run of ring lines has it; NULL otherwise.
static const uint8_t* ring_line(const line_set* in, int32_t columns, int32_t at) {
    int32_t slot = 0;
    for (int32_t r = 0; r < in->plan->run_count; r++) {
        const tgb_run* run = &in->plan->run[r];
        for (int32_t k = 0; k < run->count; k++, slot++) {
            if (run->role == TGB_RING && run->columns == columns && run->first + k * run->step == at) {
                return slot_pixels(in, slot);
            }
        }
    }
    return NULL;
}

// A plan this reader could have made: few enough lines, all of them in the buffer.
static int plan_fits(const tgb_plan* plan, int32_t width, int32_t height) {
    int32_t lines = 0;
    if (plan->run_count < 1 || plan->run_count > TGB_MAX_RUNS) return 0;
    for (int32_t r = 0; r < plan->run_count; r++) {
        const tgb_run* run = &plan->run[r];
        const int32_t side = run->columns ? width : height;
        if (run->count < 1 || run->count > TGB_MAX_LINES || run->step < 0 || run->step > TGB_MAX_SIDE ||
            run->first < 0 || run->first + (run->count - 1) * run->step >= side) {
            return 0;
        }
        lines += run->count;
    }
    return lines <= TGB_MAX_LINES;
}

// --- The format ----------------------------------------------------------------------------------

uint32_t tgb_check(const int32_t* data) {
    uint32_t h = 0;
    for (int32_t k = 0; k < TGB_DATA; k++) h = (h * 31u + (uint32_t)data[k] + 1u) % 65521u;
    return h;
}

static void put_field(int32_t* digits, int32_t count, int32_t v) {
    for (int32_t i = 0; i < count; i++, v /= 4) digits[i] = v % 4;
}

static int32_t get_field(const int32_t* digits, int32_t count) {
    int32_t v = 0;
    for (int32_t i = count - 1; i >= 0; i--) v = v * 4 + digits[i];
    return v;
}

// A whole tile as the shader draws it.
static void encode_tile(int32_t frame_width, int32_t frame_height, int32_t view_width, int32_t view_height,
                        int32_t edge, int32_t tile, int32_t inset, int32_t out[TGB_TILE]) {
    int32_t* data = out + TGB_SYNC;
    for (int32_t k = 0; k < TGB_SYNC; k++) out[k] = (k & 1) == 0 ? 3 : 0;
    put_field(data, 7, frame_width & 0x3FFF);
    put_field(data + 7, 7, frame_height & 0x3FFF);
    put_field(data + 14, 7, view_width & 0x3FFF);
    put_field(data + 21, 7, view_height & 0x3FFF);
    data[28] = edge & 3;
    put_field(data + 29, 5, tile & 0x3FF);
    put_field(data + 34, 7, inset & 0x3FFF);
    const uint32_t check = tgb_check(data);
    for (int32_t i = 0; i < 8; i++) data[TGB_DATA + i] = (int32_t)((check >> (2 * i)) & 3u);
}

int tgb_encode_digit(int frame_width, int frame_height, int view_width, int view_height, int edge, int i,
                     int len, int inset) {
    int32_t digits[TGB_TILE];
    const int32_t tile = i / TGB_TILE;
    if ((tile + 1) * TGB_TILE > len) return 0;
    encode_tile(frame_width, frame_height, view_width, view_height, edge, tile, inset, digits);
    return digits[i - tile * TGB_TILE];
}

typedef struct {
    int32_t frame_width, frame_height, view_width, view_height, edge, tile, inset;
} tile_fields;

// The data and check digits to the tile's fields; 0 when the check fails.
static int decode_tile(const int32_t* digits, tile_fields* f) {
    uint32_t check = 0;
    for (int32_t i = 0; i < 8; i++) check |= (uint32_t)digits[TGB_DATA + i] << (2 * i);
    if (check != tgb_check(digits)) return 0;
    f->frame_width = get_field(digits, 7);
    f->frame_height = get_field(digits + 7, 7);
    f->view_width = get_field(digits + 14, 7);
    f->view_height = get_field(digits + 21, 7);
    f->edge = digits[28];
    f->tile = get_field(digits + 29, 5);
    f->inset = get_field(digits + 34, 7);
    return f->frame_width > 0 && f->frame_height > 0 && f->view_width > 0 && f->view_height > 0;
}

// --- Placements ----------------------------------------------------------------------------------

// The shader's u (along its rows) and v (down its columns) axes in the buffer, for a picture turned
// clockwise by rotation * 90 degrees (y down).
static const int32_t kU[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
static const int32_t kV[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};

// A border with the shader's axes: its pixel (0, 0) at ox, oy, its viewport w * h.
typedef struct {
    tgb_border border;
    int32_t ux, uy, vx, vy, ox, oy, w, h;
} placement;

static int same_place(const tgb_border* a, const tgb_border* b) {
    return a->valid && b->valid && a->x == b->x && a->y == b->y && a->width == b->width &&
            a->height == b->height && a->frame_width == b->frame_width &&
            a->frame_height == b->frame_height && a->rotation == b->rotation &&
            a->mirrored == b->mirrored;
}

static placement place_of(const tgb_border* b) {
    placement p;
    const int32_t sign = b->mirrored ? -1 : 1;
    p.border = *b;
    p.ux = kU[b->rotation & 3][0];
    p.uy = kU[b->rotation & 3][1];
    p.vx = sign * kV[b->rotation & 3][0];
    p.vy = sign * kV[b->rotation & 3][1];
    p.ox = p.ux + p.vx > 0 ? b->x : b->x + b->width - 1;
    p.oy = p.uy + p.vy > 0 ? b->y : b->y + b->height - 1;
    p.w = b->rotation & 1 ? b->height : b->width;
    p.h = b->rotation & 1 ? b->width : b->height;
    return p;
}

// One line of a placement's ring in the buffer: the viewport's own edge, or, where that is off the
// buffer, the buffer's outermost line, on which the shader may have drawn it (`inset` in).
typedef struct {
    int32_t columns, at;           // the row or column
    int32_t edge, inset, len;      // as in the tiles; len: digits along it
    int32_t start, dir;            // digit i is at start + dir * i along the line
    int32_t cut_first, cut_last;   // a shader column: the line's first, last pixel may be a row's
} ring_edge;

static int32_t ring_edges(const placement* p, int32_t width, int32_t height, ring_edge out[4]) {
    int32_t n = 0;
    for (int32_t columns = 0; columns <= 1; columns++) {
        const int32_t lines = columns ? width : height;
        const int32_t a = columns ? p->border.x : p->border.y;
        const int32_t size = columns ? p->border.width : p->border.height;
        const int32_t first = max_i(a, 0), last = min_i(a + size, lines) - 1;
        if (first > last) continue;  // the viewport is off the buffer
        const int32_t along = columns ? p->border.y : p->border.x;
        const int32_t along_end = along + (columns ? p->border.height : p->border.width);
        // Which shader axis crosses this line: v crosses the shader's rows, u its columns.
        const int32_t u_across = columns ? p->ux : p->uy, v_across = columns ? p->vx : p->vy;
        const int32_t shader_column = u_across != 0;
        const int32_t across = shader_column ? p->w : p->h;
        const int32_t origin = columns ? p->ox : p->oy;
        for (int32_t side = 0; side <= 1; side++) {
            const int32_t at = side ? last : first;
            if (side && last == first) break;
            const int32_t c = (at - origin) * (shader_column ? u_across : v_across);
            const int32_t high = 2 * c >= across;
            ring_edge* e = &out[n++];
            e->columns = columns;
            e->at = at;
            e->edge = (shader_column ? 2 : 0) + high;
            e->inset = high ? across - 1 - c : c;
            e->len = shader_column ? p->h - 2 : p->w;
            e->dir = shader_column ? (columns ? p->vy : p->vx) : (columns ? p->uy : p->ux);
            e->start = (columns ? p->oy : p->ox) + (shader_column ? e->dir : 0);
            e->cut_first = shader_column && along < 0;
            e->cut_last = shader_column && along_end > (columns ? height : width);
        }
    }
    return n;
}

static void edge_tile(const placement* p, const ring_edge* e, int32_t tile, int32_t out[TGB_TILE]) {
    if ((tile + 1) * TGB_TILE > e->len) {  // the last tile, cut short: the shader draws 0s
        memset(out, 0, sizeof(int32_t) * TGB_TILE);
        return;
    }
    encode_tile(p->border.frame_width, p->border.frame_height, p->w, p->h, e->edge, tile, e->inset, out);
}

// The digit of edge e at position i, as the line shows it; -1 off the buffer or not the ring's colour.
static int32_t shown_digit(const line_set* in, const ring_edge* e, const uint8_t* line, int32_t i) {
    const int32_t at = e->start + e->dir * i, side = e->columns ? in->height : in->width;
    if (at < 0 || at >= side || (e->cut_first && at == 0) || (e->cut_last && at == side - 1)) return -1;
    return ring_digit(line + 4 * (size_t)at);
}

// How much of a placement's ring the lines show: a tile's stretch counts its matching pixels when
// nearly all of its ring-coloured ones (90 %, at least 16) carry the predicted digits. Picture, black
// and overlays count nothing either way.
static int32_t agreement(const line_set* in, const placement* p) {
    ring_edge edges[4];
    int32_t digits[TGB_TILE];
    int32_t score = 0;
    const int32_t count = ring_edges(p, in->width, in->height, edges);
    for (int32_t k = 0; k < count; k++) {
        const ring_edge* e = &edges[k];
        const uint8_t* line = ring_line(in, e->columns, e->at);
        if (!line) continue;
        for (int32_t start = 0; start < e->len; start += TGB_TILE) {
            int32_t ring = 0, matches = 0;
            edge_tile(p, e, start / TGB_TILE, digits);
            for (int32_t i = start; i < min_i(e->len, start + TGB_TILE); i++) {
                const int32_t d = shown_digit(in, e, line, i);
                if (d < 0) continue;
                ring++;
                matches += d == digits[i - start];
            }
            if (matches >= 16 && 10 * matches >= 9 * ring) score += matches;
        }
    }
    return score;
}

// Whether the lines show one whole tile of the placement's ring (parts 0), or (parts 1) of one whole
// tile's stretch at least the 28 digits of the four sizes, and nothing ring-coloured that is wrong.
// Less proves nothing: the other digits are the same for every frame size in the viewport. Tiles cut
// short are all 0s, which a flat (1, 0, 1) area shows too: they never count.
static int shows_tile(const line_set* in, const placement* p, int parts) {
    ring_edge edges[4];
    int32_t digits[TGB_TILE];
    const int32_t count = ring_edges(p, in->width, in->height, edges);
    for (int32_t k = 0; k < count; k++) {
        const ring_edge* e = &edges[k];
        const uint8_t* line = ring_line(in, e->columns, e->at);
        if (!line) continue;
        for (int32_t tile = 0; (tile + 1) * TGB_TILE <= e->len; tile++) {
            const int32_t start = tile * TGB_TILE;
            int32_t sizes = 0, wrong = 0;
            // The first size digit has to be there either way.
            if (shown_digit(in, e, line, start + TGB_SYNC) != (p->border.frame_width & 3)) continue;
            edge_tile(p, e, tile, digits);
            for (int32_t i = 0; i < TGB_TILE && !wrong; i++) {
                const int32_t d = shown_digit(in, e, line, start + i);
                if (d == digits[i]) {
                    sizes += i >= TGB_SYNC && i < TGB_SYNC + 28;
                } else {
                    wrong = d >= 0 || !parts;
                }
            }
            if (!wrong && sizes == 28) return 1;
        }
    }
    return 0;
}

// Whether the lines include every line of the placement's ring, so that not seeing it means it's gone.
static int covers(const line_set* in, const placement* p) {
    ring_edge edges[4];
    const int32_t count = ring_edges(p, in->width, in->height, edges);
    for (int32_t k = 0; k < count; k++) {
        if (!ring_line(in, edges[k].columns, edges[k].at)) return 0;
    }
    return count > 0;
}

// --- Tiles vote on the placement -----------------------------------------------------------------

typedef struct {
    placement at[TGB_MAX_PLACES];
    int32_t votes[TGB_MAX_PLACES];
    int32_t pair[TGB_MAX_PLACES][TGB_MAX_PLACES];  // tiles that allow both
    int32_t places, tiles, overflow;
} ballot;

static int32_t ballot_place(ballot* b, const placement* p) {
    for (int32_t k = 0; k < b->places; k++) {
        if (same_place(&b->at[k].border, &p->border)) return k;
    }
    if (b->places == TGB_MAX_PLACES) {
        b->overflow = 1;
        return -1;
    }
    b->at[b->places] = *p;
    return b->places++;
}

// The rotation whose axis points along (dx, dy).
static int32_t rotation_of(const int32_t axes[4][2], int32_t dx, int32_t dy) {
    for (int32_t r = 0; r < 4; r++) {
        if (axes[r][0] == dx && axes[r][1] == dy) return r;
    }
    return 0;
}

// One buffer row or column, read for tiles in both directions. A tile alone fixes the axis its edge
// runs along, and which way, but not which way the other axis runs: a picture turned after the shader
// (RetroArch's vertical games) and one whose ring is drawn upside down (Joey64, ScummVM) look the same
// on one line. So each tile votes for both placements.
static void read_tiles(const line_set* in, const uint8_t* line, int32_t columns, int32_t at,
                       ballot* votes) {
    const int32_t len = columns ? in->height : in->width;
    const int32_t buffer_lines = columns ? in->width : in->height;
    int32_t t[TGB_TILE];
    for (int32_t dir = 1; dir >= -1; dir -= 2) {
        const int32_t from = dir > 0 ? 0 : TGB_TILE - 1, to = dir > 0 ? len - TGB_TILE : len - 1;
        for (int32_t i = from; i <= to;) {
            tile_fields f;
            int32_t k = 0;
            while (k < TGB_TILE && (t[k] = ring_digit(line + 4 * (size_t)(i + dir * k))) >= 0 &&
                   (k >= TGB_SYNC || t[k] == ((k & 1) == 0 ? 3 : 0))) {
                k++;
            }
            if (k < TGB_TILE || !decode_tile(&t[TGB_SYNC], &f)) {
                i++;
                continue;
            }
            const int32_t w = f.view_width, h = f.view_height;
            const int32_t row_edge = f.edge <= 1;
            const int32_t across = row_edge ? h : w;
            // Where the shader could have drawn it; a tile it couldn't have is not one:
            // - a whole tile lies inside its edge (rows run w, columns h - 2 from the second row);
            // - an inset is under half the viewport, and drawn on the buffer's outermost line.
            if (TGB_TILE * (f.tile + 1) > (row_edge ? w : h - 2) ||
                (f.inset > 0 && (2 * f.inset >= across || (at != 0 && at != buffer_lines - 1)))) {
                i++;
                continue;
            }
            const int32_t along = TGB_TILE * f.tile + (row_edge ? 0 : 1);
            const int32_t u = row_edge ? along : (f.edge == 2 ? f.inset : w - 1 - f.inset);
            const int32_t v = row_edge ? (f.edge == 0 ? f.inset : h - 1 - f.inset) : along;
            const int32_t dx = columns ? 0 : dir, dy = columns ? dir : 0;
            const int32_t px = columns ? at : i, py = columns ? i : at;
            int32_t place[2];
            for (int32_t mirrored = 0; mirrored <= 1; mirrored++) {
                const int32_t sign = mirrored ? -1 : 1;
                const int32_t r = row_edge ? rotation_of(kU, dx, dy)
                                           : rotation_of(kV, sign * dx, sign * dy);
                placement q;
                memset(&q, 0, sizeof(q));
                q.ux = kU[r][0];
                q.uy = kU[r][1];
                q.vx = sign * kV[r][0];
                q.vy = sign * kV[r][1];
                q.w = w;
                q.h = h;
                q.ox = px - u * q.ux - v * q.vx;
                q.oy = py - u * q.uy - v * q.vy;
                const int32_t ex = q.ox + (w - 1) * q.ux + (h - 1) * q.vx;
                const int32_t ey = q.oy + (w - 1) * q.uy + (h - 1) * q.vy;
                q.border.valid = 1;
                q.border.x = min_i(q.ox, ex);
                q.border.y = min_i(q.oy, ey);
                q.border.width = abs_i(ex - q.ox) + 1;
                q.border.height = abs_i(ey - q.oy) + 1;
                q.border.frame_width = f.frame_width;
                q.border.frame_height = f.frame_height;
                q.border.rotation = r;
                q.border.mirrored = mirrored;
                q.border.mx.factor = q.border.my.factor = 1;
                place[mirrored] = ballot_place(votes, &q);
            }
            votes->tiles++;
            for (int32_t m = 0; m <= 1; m++) {
                if (place[m] >= 0) votes->votes[place[m]]++;
            }
            if (place[0] >= 0 && place[1] >= 0) {
                votes->pair[place[0]][place[1]]++;
                votes->pair[place[1]][place[0]]++;
            }
            i += TGB_TILE;
        }
    }
}

typedef enum {
    READ_NOTHING,  // no tile, or tiles that contradict each other
    READ_TIED,     // several placements fit equally
    READ_SINGLE,   // one placement, from one tile: a second sighting is needed
    READ_SURE,
} read_result;

// Whether a viewport shows at least a quarter of itself each way. A picture hardly on the buffer is not
// one being played, and it is what a single line of the ring gives when it is read the wrong way round:
// the picture on the line's other side, off the buffer but for the pixels next to it. That reading wins
// only if those pixels hold copies of the line (a picture stretched after the shader), which the shader
// itself never draws; it is refused, not swapped for the other one.
static int shows_enough(const line_set* in, const tgb_border* b) {
    const int32_t across = min_i(b->x + b->width, in->width) - max_i(b->x, 0);
    const int32_t down = min_i(b->y + b->height, in->height) - max_i(b->y, 0);
    return 4 * across >= b->width && 4 * down >= b->height;
}

// The placement most tiles allow. Between placements the votes can't tell apart (tiles on one line
// allow two), the one that explains a whole tile's worth more of the ring wins; closer than that,
// they're tied (marked in is_tied).
static read_result judge(const line_set* in, const ballot* votes, int32_t* winner,
                         int32_t is_tied[TGB_MAX_PLACES]) {
    int32_t most = 0, best = -1, tied = 0;
    int32_t score[TGB_MAX_PLACES];
    int32_t leaders = 0;
    memset(is_tied, 0, sizeof(int32_t) * TGB_MAX_PLACES);
    if (votes->overflow || votes->places == 0) return READ_NOTHING;
    for (int32_t k = 0; k < votes->places; k++) most = max_i(most, votes->votes[k]);
    for (int32_t k = 0; k < votes->places; k++) leaders += votes->votes[k] == most;
    for (int32_t k = 0; k < votes->places; k++) {
        score[k] = -1;
        if (votes->votes[k] != most) continue;
        score[k] = leaders == 1 ? 0 : agreement(in, &votes->at[k]);
        best = max_i(best, score[k]);
    }
    for (int32_t k = 0; k < votes->places; k++) {
        if (score[k] < 0 || score[k] <= best - TGB_TILE) continue;
        is_tied[k] = 1;
        tied++;
        *winner = k;
    }
    if (tied != 1) return READ_TIED;
    // A second placement with two tiles of its own: another ring. Neither is used.
    for (int32_t k = 0; k < votes->places; k++) {
        if (k != *winner && votes->votes[k] - votes->pair[*winner][k] >= 2) return READ_NOTHING;
    }
    if (!shows_enough(in, &votes->at[*winner].border)) return READ_NOTHING;
    return most >= 2 ? READ_SURE : READ_SINGLE;
}

// --- Plans ---------------------------------------------------------------------------------------

static void add_run(tgb_plan* p, tgb_role role, int32_t columns, int32_t first, int32_t step,
                    int32_t count) {
    if (count <= 0 || p->run_count == TGB_MAX_RUNS) return;
    tgb_run* run = &p->run[p->run_count++];
    run->columns = columns;
    run->first = first;
    run->step = count > 1 ? step : 1;
    run->count = count;
    run->role = role;
}

// The probe lines: rows and columns a tile apart, so that any whole tile in view crosses one, dealt
// out over `phases` plans.
static int32_t probe_lines(int32_t side) {
    return side <= TGB_TILE / 2 ? 0 : (side - TGB_TILE / 2 - 1) / TGB_TILE + 1;
}

static int32_t probe_phases(int32_t width, int32_t height) {
    return max_i(5, (probe_lines(width) + probe_lines(height) + 7) / 8);
}

static void add_probe(tgb_plan* p, int32_t width, int32_t height, int32_t phase) {
    const int32_t phases = probe_phases(width, height);
    for (int32_t columns = 0; columns <= 1; columns++) {
        const int32_t lines = probe_lines(columns ? width : height);
        add_run(p, TGB_PROBE, columns, TGB_TILE / 2 + TGB_TILE * phase, TGB_TILE * phases,
                (lines - phase + phases - 1) / phases);
    }
}

// A border's ring lines in the buffer: a run of rows and one of columns.
static void add_ring(tgb_plan* p, const tgb_border* b, int32_t width, int32_t height) {
    const placement at = place_of(b);
    ring_edge e[4];
    const int32_t count = ring_edges(&at, width, height, e);
    for (int32_t k = 0; k < count; k++) {
        const int32_t both = k + 1 < count && e[k + 1].columns == e[k].columns;
        add_run(p, TGB_RING, e[k].columns, e[k].at, both ? e[k + 1].at - e[k].at : 1, both ? 2 : 1);
        k += both;
    }
}

static int reads_buffer(int width, int height) {
    return width >= TGB_TILE && height >= TGB_TILE && width <= TGB_MAX_SIDE && height <= TGB_MAX_SIDE;
}

void tgb_first_plan(int width, int height, tgb_plan* out) {
    memset(out, 0, sizeof(*out));
    out->detector = 1;
    if (!reads_buffer(width, height)) return;
    out->serial = 1;
    add_probe(out, width, height, 0);
}

static int same_runs(const tgb_plan* a, const tgb_plan* b) {
    if (a->run_count != b->run_count || a->every != b->every || a->still != b->still ||
        a->detector != b->detector) {
        return 0;
    }
    for (int32_t r = 0; r < a->run_count; r++) {
        const tgb_run *x = &a->run[r], *y = &b->run[r];
        if (x->columns != y->columns || x->first != y->first || x->step != y->step ||
            x->count != y->count || x->role != y->role) {
            return 0;
        }
    }
    return 1;
}

// A repeating plan that wants the same lines as the current one stays the current one (unless
// `again`: its lines are wanted now); a one-shot plan is always a new one.
static int publish(tgb_reader* r, tgb_plan* p, int again) {
    if (p->every > 0 && !again && same_runs(p, &r->plan)) return 0;
    p->serial = r->plan.serial + 1u;
    if (p->serial == 0) p->serial = 1;
    r->plan = *p;
    return 1;
}

// --- Searching and reading -----------------------------------------------------------------------

// The search's next plan. A fresh one goes through the probe's phases back to back, then on every 8th
// frame until frame 64, then on every 32nd. After a loss the lost border's own lines are looked at too:
// with a phase each time at first, then on every 8th frame, every 4th time with a phase, and from frame
// RECALL_FRAMES on every 32nd with a phase, so that a ring gone for good costs what none does.
enum { RECALL_FRAMES = 512 };

static void search_next(tgb_reader* r) {
    tgb_plan p;
    memset(&p, 0, sizeof(p));
    p.detector = 1;
    const int32_t n = r->probes, first = n < r->phases;
    int probe = 1;
    if (r->lost.valid) {
        add_ring(&p, &r->lost, r->width, r->height);
        const int32_t slow = r->frames >= RECALL_FRAMES;
        p.wait = first ? 0 : (slow ? 31 : 7);
        probe = first || slow || (n - r->phases) % 4 == 3;
    } else {
        p.wait = first ? 0 : (r->frames < 64 ? 7 : 31);
    }
    if (probe) {
        add_probe(&p, r->width, r->height, r->phase);
        r->phase = (r->phase + 1) % r->phases;
    }
    r->probes = n < 0x3FFFFFFF ? n + 1 : r->phases;
    r->frames = min_i(r->frames + p.wait + 1, 1 << 20);
    r->state = TGB_SEARCH;
    r->reads = 0;
    r->pending.valid = 0;
    publish(r, &p, 1);
}

static void search_start(tgb_reader* r) {
    r->probes = r->phase = r->frames = 0;
    search_next(r);
}

static int bit_get(const uint32_t* bits, int32_t k) { return (bits[k >> 5] >> (k & 31)) & 1u; }
static void bit_set(uint32_t* bits, int32_t k) { bits[k >> 5] |= 1u << (k & 31); }

// Reads the plan's lines next: at most three times running, then the search goes on. A confirming
// read waits for a new frame.
static void read_next(tgb_reader* r, tgb_plan* p) {
    if (r->reads >= 3 || p->run_count == 0) {
        search_next(r);
        return;
    }
    r->reads++;
    r->state = TGB_READ;
    p->detector = 1;
    p->still = !r->pending.valid;
    publish(r, p, 1);
}

static void read_ring(tgb_reader* r, const tgb_border* b) {
    tgb_plan p;
    memset(&p, 0, sizeof(p));
    add_ring(&p, b, r->width, r->height);
    read_next(r, &p);
}

// The lines the tied placements predict, as far as they fit: with all of them in view, only the true
// placement's ring is there.
static void read_tied(tgb_reader* r, const ballot* votes, const int32_t is_tied[TGB_MAX_PLACES]) {
    tgb_plan p;
    memset(&p, 0, sizeof(p));
    for (int32_t k = 0; k < votes->places; k++) {
        ring_edge e[4];
        if (!is_tied[k]) continue;
        const int32_t count = ring_edges(&votes->at[k], r->width, r->height, e);
        for (int32_t i = 0; i < count; i++) {
            int32_t have = 0;
            for (int32_t q = 0; q < p.run_count; q++) {
                have |= p.run[q].columns == e[i].columns && p.run[q].first == e[i].at;
            }
            if (!have) add_run(&p, TGB_RING, e[i].columns, e[i].at, 1, 1);
        }
    }
    read_next(r, &p);
}

// Counts the ring-coloured pixels on the probe's lines, each naming the line that crosses there.
// Returns how many there are off the lines of `known` (NULL: all).
static int32_t count_hits(tgb_reader* r, const line_set* in, const tgb_border* known) {
    ring_edge e[4];
    int32_t edges = 0, total = 0, any = 0, slot = 0;
    if (known) {
        const placement at = place_of(known);
        edges = ring_edges(&at, r->width, r->height, e);
    }
    for (int32_t k = 0; k < in->plan->run_count; k++) {
        const tgb_run* run = &in->plan->run[k];
        if (run->role != TGB_PROBE) {
            slot += run->count;
            continue;
        }
        const int32_t len = run->columns ? r->height : r->width;
        for (int32_t q = 0; q < run->count; q++, slot++) {
            const int32_t at = run->first + q * run->step;
            const uint8_t* line = slot_pixels(in, slot);
            for (int32_t i = 0; i < len; i++) {
                int32_t own = 0;
                if (ring_digit(line + 4 * (size_t)i) < 0) continue;
                if (!any) {
                    memset(r->hits, 0, sizeof(r->hits));
                    any = 1;
                }
                r->hits[!run->columns][i]++;  // a probed column names rows
                for (int32_t m = 0; m < edges; m++) {
                    own |= e[m].columns == run->columns ? e[m].at == at : e[m].at == i;
                }
                total += !own;
            }
        }
    }
    return total;
}

// Reads the lines the probe named: per direction the best 4, by hits, then by nearness to the buffer's
// edge. Lines read before without finding a tile come again only once all have been, or after 8 such
// reads, so a picture that uses the ring's colours only delays the search.
static void read_hits(tgb_reader* r) {
    tgb_plan p;
    memset(&p, 0, sizeof(p));
    if (r->failed >= 8) {
        memset(r->tried, 0, sizeof(r->tried));
        r->failed = 0;
    }
    for (int32_t columns = 0; columns <= 1; columns++) {
        const int32_t side = columns ? r->width : r->height;
        int32_t best[4] = {-1, -1, -1, -1}, rank[4] = {0, 0, 0, 0};
        for (int32_t pass = 0; pass <= 1 && best[0] < 0; pass++) {
            if (pass) memset(r->tried[columns], 0, sizeof(r->tried[columns]));
            for (int32_t k = 0; k < side; k++) {
                if (!r->hits[columns][k] || bit_get(r->tried[columns], k)) continue;
                const int32_t v = r->hits[columns][k] * 2 * TGB_MAX_SIDE - min_i(k, side - 1 - k);
                int32_t at = 4;
                while (at > 0 && (best[at - 1] < 0 || rank[at - 1] < v)) at--;
                if (at == 4) continue;
                for (int32_t m = 3; m > at; m--) {
                    best[m] = best[m - 1];
                    rank[m] = rank[m - 1];
                }
                best[at] = k;
                rank[at] = v;
            }
        }
        for (int32_t m = 0; m < 4 && best[m] >= 0; m++) add_run(&p, TGB_RING, columns, best[m], 1, 1);
    }
    read_next(r, &p);
}

static void mark_tried(tgb_reader* r, const tgb_plan* plan) {
    for (int32_t k = 0; k < plan->run_count; k++) {
        const tgb_run* run = &plan->run[k];
        for (int32_t q = 0; run->role == TGB_RING && q < run->count; q++) {
            bit_set(r->tried[run->columns ? 1 : 0], run->first + q * run->step);
        }
    }
    r->failed++;
}

// --- Multiples -----------------------------------------------------------------------------------

// A frame that only repeats a smaller picture's pixels gets that picture's grid. The ring doesn't say
// so, and a wrong answer loses detail, so nothing is taken for likely: the smaller picture has to give
// every pixel of every scan line. What it can't draw ends it, unless the frame couldn't have drawn it
// either: a message or a counter that the emulator laid over the picture on the screen's own pixels.

enum {
    MIN_CELLS = 16,     // a smaller picture this narrow isn't looked for
    ENOUGH = 8000,      // summed change that has to show a multiple if there is one (120 clear edges)
    CLEAR_EDGE = 24,    // summed |dR| + |dG| + |dB| of a clear edge
    SURE = 20,          // places with a clear edge between two of its pixels that a multiple needs
    LINE_SURE = 5,      // clear edges on one position that make a scan line show a multiple
    LINES_STILL = 3,    // scan lines of a measurement that show a multiple that ended is still there
    LINES_TELL = 4,     // scan lines with detail and without a multiple that settle it
    MISFIT = 16,        // summed difference between a buffer pixel and what a picture would draw there
    FOREIGN = 60,       // the same between the two ways of working out one of the frame's pixels
    DOUBTED = 12,       // frame pixels that don't fit a held multiple, on one line or more, that end it
    ROWS_APART = 6,     // frame pixels between the scan lines, all told, before a multiple is taken:
                        // a line of text is crossed
    MOST_NEEDED = 64,   // measurements in a row before a multiple that keeps ending is taken again
    SETTLED = 600,      // frames held after which it no longer counts as one that keeps ending
};
#define LINE_LEAD 2.0   // on one line: the edge position this far above the others

// Measuring one buffer axis: frame pixels along it, and the lines scanned across it.
typedef struct {
    int32_t frame;        // frame pixels along the axis
    int32_t view, at;     // the viewport along it
    int32_t prescale;     // the shader's
    const tgb_tap* tap;   // the reader's, for this axis
    int32_t step;         // between the scan lines of one measurement
    int32_t rounds;       // measurements whose lines together lie ROWS_APART
    int32_t v0, v1;       // the lines across it that show the picture: v0 < line < v1 - 1
    int32_t lo, hi;       // positions that may be used: on the buffer, not the ring's
} scan_axis;

// Returns 0 where no multiple is looked for.
static int scan_axis_of(const tgb_reader* r, int32_t axis, scan_axis* s) {
    const tgb_border* b = &r->border;
    const int32_t odd = b->rotation & 1;
    const int32_t across_frame = (axis == 0) == !odd ? b->frame_height : b->frame_width;
    const int32_t a = axis == 0 ? b->y : b->x, across = axis == 0 ? b->height : b->width;
    const int32_t across_side = axis == 0 ? r->height : r->width, side = axis == 0 ? r->width : r->height;
    s->frame = (axis == 0) == !odd ? b->frame_width : b->frame_height;
    s->view = axis == 0 ? b->width : b->height;
    s->at = axis == 0 ? b->x : b->y;
    s->prescale = max_i(1, s->view / s->frame);
    s->tap = r->tap[axis];
    s->v0 = max_i(a, 0);
    s->v1 = min_i(a + across, across_side);
    s->step = (s->v1 - s->v0) / TGB_SCANS;
    s->rounds = min_i(MOST_NEEDED, max_i(3, (across_frame + TGB_SCANS * ROWS_APART - 1) / (TGB_SCANS * ROWS_APART)));
    s->lo = max_i(s->at, 0) + 1;
    s->hi = min_i(s->at + s->view, side) - 1;
    return s->frame >= 2 * MIN_CELLS && s->frame <= s->view && s->frame <= TGB_MAX_SIDE &&
            across_frame >= 4 && s->step >= 4;
}

// The nth of a sequence of fractions that fills 0 to 1 evenly, wherever it is started and stopped.
static double spread(int32_t n) {
    return (double)((uint32_t)n * 2654435769u) / 4294967296.0;
}

// The first scan line of measurement `pass`: with the same shift, the lines of any `rounds` of them in a
// row are evenly spaced.
static int32_t scan_first(const scan_axis* s, int32_t pass, int32_t shift) {
    const double at = (pass % s->rounds + spread(shift)) / s->rounds;
    return s->v0 + 1 + (int32_t)(at * (s->step - 2));
}

// Fills in where the shader samples the frame for each buffer pixel of an axis.
static void set_taps(tgb_reader* r, int32_t axis, const scan_axis* s) {
    const double per = (double)s->frame / s->view, flat = 0.5 - 0.5 / s->prescale;
    for (int32_t x = s->lo; x < s->hi; x++) {
        const double u = (x - s->at + 0.5) * per;
        const int32_t i = (int32_t)u;
        double c = u - i - 0.5;
        c = c > flat ? (c - flat) * s->prescale : (c < -flat ? (c + flat) * s->prescale : 0.0);
        r->tap[axis][x].at = c < 0 ? i - 1 : i;
        r->tap[axis][x].next = (float)(c < 0 ? 1.0 + c : c);
    }
}

static const uint8_t* pixel_at(const uint8_t* line, int32_t x) { return line + 4 * (size_t)x; }

static int32_t change_between(const uint8_t* a, const uint8_t* b) {
    return abs_i(a[0] - b[0]) + abs_i(a[1] - b[1]) + abs_i(a[2] - b[2]);
}

// Whether p isn't a and b blended, b by t.
static int misfit(const uint8_t* p, const uint8_t* a, const uint8_t* b, float t) {
    float off = 0;
    for (int32_t c = 0; c < 3; c++) {
        const float d = (float)(p[c] - a[c]) - t * (float)(b[c] - a[c]);
        off += d < 0 ? -d : d;
    }
    return off > MISFIT;
}

enum { MARK_MULTIPLE = 1, MARK_FRAME = 2 };

static int32_t mark_pixel(tgb_reader* r, int32_t k, uint8_t bit) {
    const int32_t fresh = !(r->mark[k] & bit);
    r->mark[k] |= bit;
    return fresh;
}

// Marks the frame pixels where the line isn't what a picture draws whose pixels are `f` frame pixels
// each, the first cut at `phase`; returns how many. A buffer pixel between two frame pixels of one cell
// shows its colour alone, and all of those are the same; one between two cells is their exact blend.
static int32_t mark_misfits(tgb_reader* r, const uint8_t* line, const scan_axis* s, int32_t f, int32_t phase,
                            uint8_t bit) {
    int32_t marked = 0, now = -1;           // the cell being read
    int32_t cell_of = -1, edge = 0;         // the cell of frame pixels edge - f to edge - 1
    const uint8_t *cell = NULL;             // its colour
    int32_t wait_x[4], wait_k[4], waits = 0;  // blends of it and the next cell
    float wait_t[4];
    for (int32_t x = s->lo; x < s->hi; x++) {
        const int32_t a = s->tap[x].at;
        const float t = s->tap[x].next;
        if (a < 0 || (t > 0 && a + 1 >= s->frame)) continue;
        while (a >= edge) {
            cell_of++;
            edge = phase + cell_of * f;
        }
        const int32_t ca = cell_of, cb = t > 0 && a + 1 == edge ? ca + 1 : ca;
        const uint8_t* p = pixel_at(line, x);
        const int32_t k = a + (t >= 0.5f);
        if (ca != cb) {
            if (ca == now && waits < 4) {
                wait_x[waits] = x;
                wait_k[waits] = k;
                wait_t[waits++] = t;
            }
        } else if (ca == now) {
            if (change_between(p, cell) > MISFIT) marked += mark_pixel(r, k, bit);
        } else {
            for (int32_t w = 0; w < waits && ca == now + 1; w++) {
                if (misfit(pixel_at(line, wait_x[w]), cell, p, wait_t[w])) marked += mark_pixel(r, wait_k[w], bit);
            }
            waits = 0;
            now = ca;
            cell = p;
        }
    }
    return marked;
}

// The same for the frame's own pixels under 2 buffer pixels each, where hardly one shows alone. Two
// buffer pixels between the same two frame pixels give both exactly; those in between follow from
// either side, each way as far as its errors shrink, and where the two ways meet they have to agree.
static void mark_foreign_fine(tgb_reader* r, const uint8_t* line, const scan_axis* s) {
    enum { MOST = 16 };                    // frame pixels from one such pair to the next: 11 at 1.1
    double right[3] = {0, 0, 0};           // the last pair's second frame pixel
    int32_t first = -1, have = 0;          // that pair's first; the single buffer pixels since
    int32_t single_x[MOST];
    double single_t[MOST];
    int32_t x = s->lo;
    while (x < s->hi) {
        const int32_t a = s->tap[x].at;
        const double t = s->tap[x].next;
        const uint8_t* p = pixel_at(line, x);
        const int32_t pair = x + 1 < s->hi && s->tap[x + 1].at == a;
        if (a < 0 || a + 1 >= s->frame) {
            x++;
            continue;
        }
        if (!pair) {
            if (first >= 0 && have < MOST) {
                single_x[have] = x;
                single_t[have++] = t;
            }
            x++;
            continue;
        }
        const uint8_t* q = pixel_at(line, x + 1);
        const double t2 = s->tap[x + 1].next;
        double off = 0;
        for (int32_t c = 0; c < 3; c++) {
            const double slope = (q[c] - p[c]) / (t2 - t), here = p[c] - slope * t;
            double from_left = right[c], from_right = here;
            int32_t k = 0, m = have;
            for (; k < have && single_t[k] >= 0.5; k++) {
                from_left = (pixel_at(line, single_x[k])[c] - (1 - single_t[k]) * from_left) / single_t[k];
            }
            while (m > k) {
                m--;
                from_right = (pixel_at(line, single_x[m])[c] - single_t[m] * from_right) / (1 - single_t[m]);
            }
            off += from_left > from_right ? from_left - from_right : from_right - from_left;
            right[c] = here + slope;
        }
        if (first >= 0 && a == first + have + 1 && off > FOREIGN) {
            for (int32_t k = first; k <= a + 1; k++) mark_pixel(r, k, MARK_FRAME);
        }
        first = a;
        have = 0;
        x += 2;
    }
}

// Frame pixels where scan lines don't fit a multiple: the frame's own detail, and overlays, which the
// frame couldn't have drawn either.
typedef struct {
    int32_t own, foreign;
} line_faults;

static line_faults check_line(tgb_reader* r, const uint8_t* line, const scan_axis* s, int32_t f, int32_t phase) {
    line_faults n = {0, 0};
    memset(r->mark, 0, (size_t)s->frame);
    if (mark_misfits(r, line, s, f, phase, MARK_MULTIPLE) == 0) return n;
    if (s->prescale >= 2) {
        mark_misfits(r, line, s, 1, 0, MARK_FRAME);
    } else if (10 * s->view >= 11 * s->frame) {
        mark_foreign_fine(r, line, s);
    }  // else: hardly more buffer pixels than frame pixels, any line can be the frame's
    for (int32_t k = 0; k < s->frame; k++) {
        int32_t near = 0;
        if (!(r->mark[k] & MARK_MULTIPLE)) continue;
        for (int32_t m = max_i(k - 2, 0); m <= min_i(k + 2, s->frame - 1); m++) near |= r->mark[m] & MARK_FRAME;
        if (near) {
            n.foreign++;
        } else {
            n.own++;
        }
    }
    return n;
}

// Whether faults speak against the multiple. An overlay's edges lie anywhere on the screen's pixels: most
// are no frame's, but one in a few could be.
static int32_t speaks_against(line_faults n) { return n.own > 2 * n.foreign; }

// Adds up the faults found while a multiple is held or about to be: true when they end it. A line of text
// is enough. A line along an overlay may only cross its two sides, and those may happen to fit the frame:
// the next one through its text shows what it is.
static int32_t doubted(tgb_meter* m, line_faults n) {
    if (speaks_against(n)) {
        m->doubt += n.own;
    } else if (n.foreign > 0) {
        m->doubt = 0;
    }
    return m->doubt >= DOUBTED;
}

// The boundaries one scan line shows: k lies between frame pixels k - 1 and k, taken at their centres.
typedef struct {
    int32_t from, to;  // from <= k < to: the same for every line of an axis
    uint32_t total;    // summed change
} scan_span;

static scan_span scan_line(tgb_reader* r, const uint8_t* line, const scan_axis* s) {
    const double sf = (double)s->view / s->frame;
    scan_span span = {0, 0, 0};
    int32_t before = s->at + (int32_t)(1.5 * sf);
    for (int32_t k = 2; k < s->frame - 1; k++) {
        const int32_t pos = s->at + (int32_t)((k + 0.5) * sf);
        if (before >= s->lo && pos < s->hi) {
            const int32_t diff = change_between(pixel_at(line, before), pixel_at(line, pos));
            if (span.to == 0) span.from = k;
            span.to = k + 1;
            span.total += (uint32_t)diff;
            r->change[k] = (uint16_t)diff;
        }
        before = pos;
    }
    return span;
}

// The faults on all the lines of a measurement. `edges`: where the lines that fit have clear edges is
// noted in r->edge.
static line_faults check_lines(tgb_reader* r, const line_set* in, int32_t slot, const scan_axis* s, int32_t f,
                               int32_t phase, int32_t edges) {
    line_faults all = {0, 0};
    if (edges) memset(r->edge, 0, (size_t)s->frame);
    for (int32_t i = 0; i < TGB_SCANS; i++) {
        const uint8_t* line = slot_pixels(in, slot + i);
        const line_faults n = check_line(r, line, s, f, phase);
        all.own += n.own;
        all.foreign += n.foreign;
        if (!edges || n.own + n.foreign > 0) continue;
        const scan_span span = scan_line(r, line, s);
        for (int32_t k = span.from; k < span.to; k++) r->edge[k] |= r->change[k] > CLEAR_EDGE;
    }
    return all;
}

// The position a line's edges are on if it is `f` times a smaller picture: the boundaries k with
// k mod f == position have the clear edges and most of the change. -1: none stands out.
static int32_t edge_position(const tgb_reader* r, const scan_span* span, int32_t f) {
    double first = 0, second = 0;
    int32_t at = -1, clear = 0;
    for (int32_t q = 0; q < f; q++) {
        uint32_t sum = 0;
        int32_t count = 0, edges = 0;
        for (int32_t k = span->from + ((q - span->from) % f + f) % f; k < span->to; k += f) {
            sum += r->change[k];
            count++;
            edges += r->change[k] > CLEAR_EDGE;
        }
        const double mean = count ? (double)sum / count : 0.0;
        if (mean > first) {
            second = first;
            first = mean;
            at = q;
            clear = edges;
        } else if (mean > second) {
            second = mean;
        }
    }
    return clear >= LINE_SURE && first >= LINE_LEAD * second ? at : -1;
}

typedef enum {
    SCAN_FLAT,    // too little change to tell
    SCAN_NONE,    // detail enough, and no multiple fits it
    SCAN_DOUBT,   // a multiple but for a few pixels: the two sides of an overlay, or detail
    SCAN_FACTOR,
} scan_result;

// Measures the multiple along an axis from its scan lines: the largest factor that two lines show on
// the same position and that nothing on any line speaks against. Evidence counts places, not sightings:
// every line across a box sees the same two edges.
static scan_result measure_axis(tgb_reader* r, const line_set* in, int32_t slot, const scan_axis* s,
                                int32_t* factor, int32_t* phase) {
    const int32_t n = s->frame, max_f = min_i(TGB_MAX_FACTOR, n / MIN_CELLS);
    uint8_t showing[TGB_MAX_FACTOR + 1][TGB_MAX_FACTOR];  // lines that show f on a position
    uint32_t total = 0;
    int32_t detailed = 0, shown = 0;
    memset(showing, 0, sizeof(showing));
    for (int32_t i = 0; i < TGB_SCANS; i++) {
        // Spread over the picture from the first ones on.
        const scan_span span = scan_line(r, slot_pixels(in, slot + 3 * i % TGB_SCANS), s);
        total += span.total;
        detailed += span.total >= ENOUGH / LINES_TELL;
        int32_t at[TGB_MAX_FACTOR + 1];
        for (int32_t f = 2; f <= max_f && span.total > 0; f++) {
            // A line that shows a factor shows every factor of it, so most take no looking.
            int32_t may = 1;
            for (int32_t d = 2; d < f && may; d++) may = f % d != 0 || at[d] >= 0;
            const int32_t q = at[f] = may ? edge_position(r, &span, f) : -1;
            if (q < 0) continue;
            showing[f][q]++;
            shown = 1;
        }
        if (!shown && detailed >= LINES_TELL) return SCAN_NONE;
    }
    for (int32_t f = max_f; f >= 2; f--) {
        int32_t at = 0, edges = 0;
        for (int32_t q = 1; q < f; q++) {
            if (showing[f][q] > showing[f][at]) at = q;
        }
        if (showing[f][at] < 2) continue;
        if (speaks_against(check_lines(r, in, slot, s, f, at, 1))) continue;
        for (int32_t k = at; k < n; k += f) edges += r->edge[k];
        if (edges < SURE) continue;
        *factor = f;
        *phase = at;
        return SCAN_FACTOR;
    }
    return total >= ENOUGH ? SCAN_NONE : SCAN_FLAT;
}

static void set_multiple(tgb_multiple* m, int32_t factor, int32_t phase) {
    m->decided = 1;
    m->factor = factor;
    m->phase = phase;
}

// A held multiple that no longer fits: the frame's own grid, which is never wrong. It comes back as
// soon as its picture does, so that a message over it is over when it closes; one that keeps ending
// takes twice as long each time, so that it can't swing.
static void fall(tgb_reader* r, tgb_meter* m, tgb_multiple* held, int32_t rounds) {
    m->ended = held->factor;
    m->ended_phase = held->phase;
    m->gone = 0;
    set_multiple(held, 1, 0);
    m->need = m->steady >= SETTLED ? rounds : max_i(rounds, min_i(MOST_NEEDED, 2 * m->need));
    m->steady = m->clean = m->burst = m->doubt = 0;
    r->soon = SETTLED;
}

// One measurement's answer, on scan lines from `first`. Once a multiple is seen it is checked on every
// frame, and taken after `need` answers in a row for it, each on lines of its own; one against it starts
// over. After a doubt it takes a line through an overlay, or as many answers again.
static void meter_answer(tgb_meter* m, tgb_multiple* held, scan_result result, int32_t factor, int32_t phase,
                         int32_t first) {
    if (result == SCAN_FLAT) {
        if (++m->flat >= 8) m->burst = 0;
        return;
    }
    m->flat = 0;
    if (result == SCAN_NONE) {
        set_multiple(held, 1, 0);
        m->clean = m->burst = m->doubt = 0;
        return;
    }
    if (result == SCAN_DOUBT) m->calm = 0;
    if (result == SCAN_DOUBT || (m->clean > 0 && m->last == first)) return;
    m->calm++;
    m->factor = factor;
    m->phase = phase;
    m->last = first;
    m->burst = 1;
    if (++m->clean < m->need || (m->doubt > 0 && m->calm < m->need)) return;
    set_multiple(held, factor, phase);
    m->clean = m->burst = m->steady = m->doubt = m->ended = m->gone = 0;
}

// Looks for the multiple that ended on a measurement's lines: one that something was laid over is still on
// the others.
static void look_for_ended(tgb_reader* r, tgb_meter* m, const line_set* in, int32_t slot, const scan_axis* s) {
    uint32_t total = 0;
    int32_t showing = 0;
    for (int32_t i = 0; i < TGB_SCANS && showing < LINES_STILL; i++) {
        const scan_span span = scan_line(r, slot_pixels(in, slot + i), s);
        total += span.total;
        showing += span.total > 0 && edge_position(r, &span, m->ended) == m->ended_phase;
    }
    if (showing >= LINES_STILL) {
        m->gone = 0;
    } else if (total >= ENOUGH) {
        m->gone = min_i(m->gone + 1, 1 << 20);
    }
}

// How many checks of the ring lie between two measurements where no multiple is held: about half a
// second, and less for a while after one ended.
static int32_t measure_after(const tgb_reader* r) {
    if (r->use == TGB_USE_LOCKED) return r->soon > 0 ? 15 : 29;
    return r->soon > 0 ? 1 : 3;
}

// The scan lines of a readback that showed the held ring.
static void measure(tgb_reader* r, const line_set* in) {
    const int32_t frames = max_i(1, in->plan->every);
    int32_t slot = 0, measured = 0, checked = 0;
    r->since = min_i(r->since + 1, 1 << 20);
    r->soon = max_i(r->soon - frames, 0);
    const int32_t due = r->since >= measure_after(r);
    for (int32_t k = 0; k < in->plan->run_count; slot += in->plan->run[k].count, k++) {
        const tgb_run* run = &in->plan->run[k];
        const int32_t axis = run->columns;
        tgb_meter* m = &r->meter[axis];
        tgb_multiple* held = axis ? &r->border.my : &r->border.mx;
        scan_axis s;
        if (run->role != TGB_SCAN || !m->eligible || !scan_axis_of(r, axis, &s)) continue;
        // Lines of an older border's plan may lie outside this one's picture.
        if (run->first <= s.v0 || run->first + (run->count - 1) * run->step >= s.v1 - 1) continue;
        if (held->factor > 1) {
            line_faults all = {0, 0};
            for (int32_t q = 0; q < run->count; q++) {
                const line_faults n = check_line(r, slot_pixels(in, slot + q), &s, held->factor, held->phase);
                all.own += n.own;
                all.foreign += n.foreign;
            }
            m->steady = min_i(m->steady + frames, SETTLED);
            if (doubted(m, all)) fall(r, m, held, s.rounds);
            checked = 1;
        } else if (run->count == TGB_SCANS && (m->burst || due)) {
            int32_t factor = m->factor, phase = m->phase;
            scan_result result;
            if (m->ended) look_for_ended(r, m, in, slot, &s);
            if (m->clean == 0) {
                result = measure_axis(r, in, slot, &s, &factor, &phase);
            } else {  // once seen, it needs no more edges of its own, but nothing may speak against it
                const line_faults n = check_lines(r, in, slot, &s, factor, phase, 0);
                result = doubted(m, n) ? SCAN_NONE : (speaks_against(n) ? SCAN_DOUBT : SCAN_FACTOR);
            }
            meter_answer(m, held, result, factor, phase, run->first);
            measured = 1;
        }
    }
    if (measured) r->since = 0;
    // The next lines lie elsewhere: in time every row and column of the picture is looked at.
    if (measured || checked) {
        r->pass = (r->pass + 1) & 0xFFFFFF;
        if (!r->meter[0].burst && !r->meter[1].burst) r->shift = (r->shift + 1) & 0xFFFFFF;
    }
    if (checked) r->scan = (r->scan + 1) & 0xFFFFFF;
}

// --- Holding -------------------------------------------------------------------------------------

static void held_plan(tgb_reader* r, int again) {
    tgb_plan p;
    const int32_t every_frame = r->use == TGB_USE_LOCKED;
    // Asked for a little early, the answer being some frames behind.
    const int32_t due = r->since >= measure_after(r) - (every_frame ? 3 : 0);
    int32_t burst = 0;
    memset(&p, 0, sizeof(p));
    add_ring(&p, &r->border, r->width, r->height);
    for (int32_t axis = 0; axis <= 1; axis++) {
        const tgb_multiple* held = axis ? &r->border.my : &r->border.mx;
        scan_axis s;
        if (!r->meter[axis].eligible || !scan_axis_of(r, axis, &s)) continue;
        if (held->factor > 1 && every_frame) {
            add_run(&p, TGB_SCAN, axis, s.v0 + 1 + (int32_t)(spread(r->scan) * (s.v1 - s.v0 - 2)), 1, 1);
        } else if (held->factor > 1 || r->meter[axis].burst || due) {
            add_run(&p, TGB_SCAN, axis, scan_first(&s, r->pass, r->shift), s.step, TGB_SCANS);
            burst |= r->meter[axis].burst;
        }
    }
    p.every = every_frame || burst ? 1 : 8;
    // The lines were just looked at: the next check is due a whole step later.
    p.wait = p.every == 1 || again ? 0 : p.every - 1;
    p.detector = !every_frame;
    publish(r, &p, again);
}

static void lost_plan(tgb_reader* r) {
    tgb_plan p;
    memset(&p, 0, sizeof(p));
    add_ring(&p, &r->border, r->width, r->height);
    add_probe(&p, r->width, r->height, r->phase);
    r->phase = (r->phase + 1) % r->phases;
    p.every = 1;
    // A game that drew one picture without the ring and stands still: that picture still has none.
    p.still = 1;
    p.detector = 1;
    publish(r, &p, 0);
}

// Takes a border that was read. One that comes back keeps the multiples it had.
static void take(tgb_reader* r, const tgb_border* b) {
    const int32_t back = same_place(b, &r->lost);
    const tgb_multiple mx = r->lost.mx, my = r->lost.my;
    r->border = *b;
    r->lost.valid = r->pending.valid = 0;
    r->seen = 1;
    r->misses = r->reads = r->failed = 0;
    memset(r->tried, 0, sizeof(r->tried));
    r->state = TGB_HELD;
    if (back) {
        r->border.mx = mx;
        r->border.my = my;
    } else {
        memset(r->meter, 0, sizeof(r->meter));
        r->since = r->pass = r->shift = r->scan = r->soon = 0;
        for (int32_t axis = 0; axis <= 1; axis++) {
            scan_axis s;
            tgb_multiple* m = axis ? &r->border.my : &r->border.mx;
            m->decided = m->phase = 0;
            m->factor = 1;
            r->meter[axis].eligible = r->meter[axis].burst = scan_axis_of(r, axis, &s);
            r->meter[axis].need = s.rounds;
            if (r->meter[axis].eligible) set_taps(r, axis, &s);
            // A frame larger than its viewport: the screen can't show a smaller picture inside it.
            if (s.view < s.frame) m->decided = 1;
        }
    }
    r->use = tgb_same_size(&r->border) ? TGB_USE_SAME_SIZE : TGB_USE_LOCKED;
    held_plan(r, 1);
}

// The held border goes; its lines are looked at again during the search.
static void drop(tgb_reader* r) {
    r->lost = r->border;
    r->border.valid = 0;
    r->misses = r->reads = 0;
    r->probes = r->phase = r->frames = 0;
}

// --- The reader ----------------------------------------------------------------------------------

void tgb_init(tgb_reader* r, int width, int height) {
    memset(r, 0, sizeof(*r));
    r->width = width;
    r->height = height;
    r->state = TGB_SEARCH;
    r->use = TGB_USE_LOCKED;
    tgb_first_plan(width, height, &r->plan);
    if (!r->plan.serial) return;
    r->phases = probe_phases(width, height);
    r->probes = r->phase = r->frames = 1;
}

const tgb_border* tgb_border_of(const tgb_reader* r) { return &r->border; }
const tgb_plan* tgb_plan_of(const tgb_reader* r) { return &r->plan; }
tgb_state tgb_state_of(const tgb_reader* r) { return r->state; }
int tgb_multiple_gone(const tgb_reader* r, int along_x) { return r->meter[along_x ? 0 : 1].gone >= 2; }
int tgb_seen(const tgb_reader* r) { return r->border.valid && r->seen; }

static read_result read_all(const line_set* in, ballot* votes, int32_t* winner,
                            int32_t is_tied[TGB_MAX_PLACES]) {
    int32_t slot = 0;
    memset(votes, 0, sizeof(*votes));
    for (int32_t k = 0; k < in->plan->run_count; k++) {
        const tgb_run* run = &in->plan->run[k];
        for (int32_t q = 0; q < run->count; q++, slot++) {
            if (run->role != TGB_RING) continue;
            read_tiles(in, slot_pixels(in, slot), run->columns, run->first + q * run->step, votes);
        }
    }
    return judge(in, votes, winner, is_tied);
}

// Whether two or more tiles belong to another placement and not to this one.
static int another_ring(const ballot* votes, const tgb_border* b) {
    for (int32_t held = 0; held < votes->places; held++) {
        if (!same_place(&votes->at[held].border, b)) continue;
        for (int32_t k = 0; k < votes->places; k++) {
            if (k != held && votes->votes[k] - votes->pair[held][k] >= 2) return 1;
        }
    }
    return 0;
}

// Whether a border read just now may be taken: from two tiles, in space or in time. `still`: the
// readback may show the same picture as the one before.
static int confirmed(tgb_reader* r, read_result result, tgb_border* b, int still) {
    if (result == READ_SURE) return 1;
    if (result != READ_SINGLE) return 0;
    if (!still && same_place(b, &r->pending)) return 1;
    r->pending = *b;
    return 0;
}

static void push_held(tgb_reader* r, const line_set* in) {
    const placement held = place_of(&r->border);
    const int32_t current = in->plan->serial == r->plan.serial;
    int32_t is_tied[TGB_MAX_PLACES], winner = 0;
    ballot votes;
    read_result result = READ_NOTHING;
    int seen = shows_tile(in, &held, 0);
    votes.tiles = 0;
    if (!seen) {
        result = read_all(in, &votes, &winner, is_tied);
        // A whole tile of another ring outranks part of one of this.
        if (votes.tiles == 0) seen = shows_tile(in, &held, 1);
    }
    // A whole tile of this ring next to another ring: an older frame's, in bars the emulator doesn't
    // clear. Neither is used, as in the search.
    if (seen && votes.tiles == 0 && ++r->looks >= 8) {
        r->looks = 0;
        read_all(in, &votes, &winner, is_tied);
        if (another_ring(&votes, &r->border)) {
            drop(r);
            search_start(r);
            return;
        }
    }
    if (seen) {
        r->state = TGB_HELD;
        r->seen = 1;
        r->misses = 0;
        r->pending.valid = 0;
        measure(r, in);
        held_plan(r, 0);
        return;
    }
    if (result == READ_SURE || result == READ_SINGLE) {
        tgb_border b = votes.at[winner].border;
        b.tiles = votes.votes[winner];
        b.conflicting = votes.tiles - b.tiles;
        if (confirmed(r, result, &b, in->plan->still)) {
            take(r, &b);
            return;
        }
    }
    if (!covers(in, &held)) return;  // an older plan's lines: they say nothing about this ring
    if (result != READ_SINGLE) r->pending.valid = 0;
    r->misses++;
    if (r->state == TGB_HELD) {
        r->state = TGB_LOST;
        r->phase = 0;
        lost_plan(r);
        return;
    }
    if (result == READ_TIED) {  // tiles of another ring, and none of this one
        drop(r);
        read_tied(r, &votes, is_tied);
        return;
    }
    // Ring pixels away from the old ring: the picture has moved, its grid is wrong now.
    if (current && count_hits(r, in, &r->border) >= 3) {
        drop(r);
        read_hits(r);
        return;
    }
    if (r->misses >= 3) {
        const tgb_border pending = r->pending;
        drop(r);
        if (pending.valid) {
            read_ring(r, &pending);
        } else {
            search_start(r);
        }
        return;
    }
    if (current) lost_plan(r);
}

static void push_search(tgb_reader* r, const line_set* in) {
    const int32_t current = in->plan->serial == r->plan.serial, reading = r->state == TGB_READ;
    int32_t is_tied[TGB_MAX_PLACES], winner = 0;
    ballot votes;
    const read_result result = read_all(in, &votes, &winner, is_tied);
    if (result == READ_SURE || result == READ_SINGLE) {
        tgb_border b = votes.at[winner].border;
        b.tiles = votes.votes[winner];
        b.conflicting = votes.tiles - b.tiles;
        if (confirmed(r, result, &b, in->plan->still)) {
            take(r, &b);
        } else if (current || !reading) {  // else a read is on its way already
            read_ring(r, &b);
        }
        return;
    }
    if (reading && !current) return;
    if (result == READ_TIED) {
        r->pending.valid = 0;
        read_tied(r, &votes, is_tied);
        return;
    }
    if (!current) return;
    r->pending.valid = 0;
    if (reading) {
        if (votes.tiles == 0) mark_tried(r, in->plan);
        search_next(r);
    } else if (count_hits(r, in, NULL) > 0) {
        read_hits(r);
    } else {
        search_next(r);
    }
}

static int same_multiple(const tgb_multiple* a, const tgb_multiple* b) {
    return a->decided == b->decided && a->factor == b->factor && a->phase == b->phase;
}

int tgb_push(tgb_reader* r, const tgb_plan* plan, const uint8_t* rgba, size_t row_bytes) {
    line_set in;
    const uint32_t serial = r->plan.serial;
    const tgb_border before = r->border;
    r->seen = 0;
    if (!serial || !plan || !rgba || !plan->serial || !plan_fits(plan, r->width, r->height)) return 0;
    in.plan = plan;
    in.rgba = rgba;
    in.row_bytes = row_bytes;
    in.width = r->width;
    in.height = r->height;
    if (r->border.valid) {
        push_held(r, &in);
    } else {
        push_search(r, &in);
    }
    return r->plan.serial != serial || r->border.valid != before.valid ||
            (before.valid && (!same_place(&before, &r->border) || !same_multiple(&before.mx, &r->border.mx) ||
                              !same_multiple(&before.my, &r->border.my)));
}

int tgb_set_use(tgb_reader* r, tgb_use use) {
    const uint32_t serial = r->plan.serial;
    const int32_t now = use == TGB_USE_CHECK_NOW;
    if (now) use = TGB_USE_DETAIL;
    if (!serial || (r->use == use && !now)) return 0;
    r->use = use;
    if (r->state == TGB_HELD) held_plan(r, now);
    return r->plan.serial != serial;
}

// --- Pacing --------------------------------------------------------------------------------------

int tgb_due(tgb_pace* p, const tgb_plan* plan, int new_frame, int can_issue) {
    int bits = plan->detector && new_frame ? TGB_DUE_DETECTOR : 0;
    if (!plan->serial || plan->run_count == 0) return bits;
    if (p->serial != plan->serial) {
        p->serial = plan->serial;
        p->frames = p->issued = 0;
    }
    if (new_frame) p->frames = min_i(p->frames + 1, 1 << 20);
    int due;
    if (p->issued > 0) {
        due = plan->every > 0 && (new_frame ? p->frames >= plan->every : plan->still != 0);
    } else if (p->issued < 0) {  // tgb_not_issued
        due = new_frame && p->frames >= 32;
    } else {
        due = new_frame ? p->frames > plan->wait : plan->still && p->frames >= plan->wait;
    }
    if (!due || !can_issue) return bits;
    p->frames = 0;
    p->issued = 1;
    return bits | TGB_DUE_LINES;
}

void tgb_not_issued(tgb_pace* p) {
    p->frames = 0;
    p->issued = -1;
}

// --- From border to grid -------------------------------------------------------------------------

static int32_t floor_div(double v, double s) {
    const double q = v / s;
    const int32_t i = (int32_t)q;
    return i - (q < i);
}

void tgb_axis_of(const tgb_border* b, int along_x, int lo, int hi, int len, tgb_axis* out) {
    memset(out, 0, sizeof(*out));  // TGB_NONE
    if (!b->valid) return;
    const int32_t v = along_x ? b->width : b->height, a = along_x ? b->x : b->y;
    const int32_t f = !along_x == !(b->rotation & 1) ? b->frame_height : b->frame_width;
    const tgb_multiple* m = along_x ? &b->mx : &b->my;
    const int32_t first = max_i(a, max_i(lo, 0)), last = min_i(a + v, min_i(hi, len));
    const int32_t tap_lo = max_i(max_i(a, 0) + 1, lo), tap_hi = min_i(min_i(a + v, len) - 1, hi);
    if (f <= 0 || v <= 0 || last - first < 2 || tap_hi - tap_lo < 2) return;
    const double sf = (double)v / f;           // one frame pixel
    const int32_t prescale = max_i(1, v / f);  // the shader's
    double s = sf, origin = a, ramp = 0;
    if (v < f) {  // the screen can't show the frame's pixels, nor a smaller picture inside it
        out->kind = TGB_SCREEN;
    } else if (m->factor > 1) {
        const int32_t lead = (m->factor - m->phase) % m->factor;  // frame pixels of a cell cut by the edge
        out->kind = TGB_SHARP;
        s = m->factor * sf;
        origin = a - lead * sf;
        ramp = sf / prescale;
    } else if ((int64_t)10 * v < (int64_t)11 * f) {
        out->kind = TGB_SCREEN;
    } else if (prescale < 2) {
        out->kind = TGB_BILINEAR;
    } else {
        out->kind = TGB_SHARP;
        ramp = sf / prescale;
    }
    if (out->kind == TGB_SCREEN) s = 1;
    // Only the native pixels that are on the screen.
    const int32_t k0 = floor_div(first + 0.5 - origin, s), k1 = floor_div(last - 0.5 - origin, s);
    out->n = k1 - k0 + 1;
    out->s = s;
    out->origin = origin + k0 * s - lo;
    out->ramp = ramp;
    out->tap_lo = tap_lo - lo;
    out->tap_hi = tap_hi - lo;
}

int tgb_same_size(const tgb_border* b) {
    const int32_t odd = b->rotation & 1;
    return b->valid && b->width == (odd ? b->frame_height : b->frame_width) &&
            b->height == (odd ? b->frame_width : b->frame_height) &&
            !(b->mx.factor > 1 && b->my.factor > 1);
}

int tgb_fits(int nx, int ny, int taps_x, int taps_y, int tables, int region_w, int region_h, int custom) {
    const int64_t fetches = (int64_t)nx * ny * (tables ? taps_x * taps_y + 4 : 4);
    const int64_t limit = (int64_t)768 * max_i(region_w, region_h) +
            (custom ? (int64_t)4 * region_w * region_h : 0);
    return fetches <= limit;
}
