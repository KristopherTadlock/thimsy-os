/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Small string helpers for the core. Locale-independent: the hook runs inside games, and a game
 * may set LC_NUMERIC to a locale whose decimal point is a comma, which would break strtof.
 */
#ifndef THIMSY_SHADE_TEXT_H
#define THIMSY_SHADE_TEXT_H

#include <stddef.h>

/* A decimal number: optional sign, digits with an optional '.' and fraction, an optional exponent,
 * with surrounding spaces allowed and nothing else. 0 (out untouched) for NULL, "", junk, NaN or a
 * value that does not fit a float. */
int ts_text_float(const char* s, float* out);

/* A whole number in [lo, hi] with the same rules; 0 when it is not one. */
int ts_text_int(const char* s, long lo, long hi, long* out);

float ts_clampf(float v, float lo, float hi);

/* Copies src into dst (cap bytes, always NUL-terminated). Returns 0 when src did not fit (dst then
 * holds a truncated copy), 1 when it did. */
int ts_text_copy(char* dst, size_t cap, const char* src);

/* dst = a followed by b. 0 (dst = "") when it does not fit. */
int ts_text_join(char* dst, size_t cap, const char* a, const char* b);

/* The next whitespace-separated token of *cursor (which is advanced), copied into tok. 0 at the end
 * of the line or when the token does not fit tok. */
int ts_text_token(const char** cursor, char* tok, size_t cap);

#endif /* THIMSY_SHADE_TEXT_H */
