/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#include "core/text.h"

#include <float.h>
#include <string.h>

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

int ts_text_float(const char* s, float* out) {
    double mant = 0.0;
    double frac_scale = 1.0;
    int sign = 1;
    int digits = 0;
    int exp_sign = 1;
    int exp = 0;
    double v;
    if (s == NULL) return 0;
    while (is_space(*s)) s++;
    if (*s == '+' || *s == '-') {
        if (*s == '-') sign = -1;
        s++;
    }
    while (*s >= '0' && *s <= '9') {
        mant = mant * 10.0 + (double)(*s - '0');
        digits++;
        s++;
    }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            frac_scale /= 10.0;
            mant += (double)(*s - '0') * frac_scale;
            digits++;
            s++;
        }
    }
    if (digits == 0) return 0;
    if (*s == 'e' || *s == 'E') {
        int exp_digits = 0;
        s++;
        if (*s == '+' || *s == '-') {
            if (*s == '-') exp_sign = -1;
            s++;
        }
        while (*s >= '0' && *s <= '9') {
            if (exp < 400) exp = exp * 10 + (*s - '0');
            exp_digits++;
            s++;
        }
        if (exp_digits == 0) return 0;
    }
    while (is_space(*s)) s++;
    if (*s != '\0') return 0;
    v = mant;
    while (exp > 0) {
        v = exp_sign > 0 ? v * 10.0 : v / 10.0;
        exp--;
        if (v > (double)FLT_MAX) return 0;
    }
    v *= sign;
    if (v != v || v > (double)FLT_MAX || v < -(double)FLT_MAX) return 0;
    *out = (float)v;
    return 1;
}

int ts_text_int(const char* s, long lo, long hi, long* out) {
    float f;
    long v;
    if (!ts_text_float(s, &f)) return 0;
    if (f < (float)lo || f > (float)hi) return 0; /* before the cast, which is undefined out of range */
    v = (long)f;
    if ((float)v != f || v < lo || v > hi) return 0;
    *out = v;
    return 1;
}

float ts_clampf(float v, float lo, float hi) {
    if (v != v) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

int ts_text_copy(char* dst, size_t cap, const char* src) {
    size_t n;
    if (cap == 0) return 0;
    if (src == NULL) src = "";
    n = strlen(src);
    if (n >= cap) {
        memcpy(dst, src, cap - 1);
        dst[cap - 1] = '\0';
        return 0;
    }
    memcpy(dst, src, n + 1);
    return 1;
}

int ts_text_join(char* dst, size_t cap, const char* a, const char* b) {
    size_t na = strlen(a), nb = strlen(b);
    if (cap == 0) return 0;
    if (na + nb >= cap) {
        dst[0] = '\0';
        return 0;
    }
    memcpy(dst, a, na);
    memcpy(dst + na, b, nb + 1);
    return 1;
}

int ts_text_token(const char** cursor, char* tok, size_t cap) {
    const char* s = *cursor;
    size_t n = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '\0' || *s == '\n' || *s == '\r') {
        *cursor = s;
        return 0;
    }
    while (*s && !is_space(*s)) {
        if (n + 1 >= cap) {
            *cursor = s;
            return 0;
        }
        tok[n++] = *s++;
    }
    tok[n] = '\0';
    *cursor = s;
    return 1;
}
