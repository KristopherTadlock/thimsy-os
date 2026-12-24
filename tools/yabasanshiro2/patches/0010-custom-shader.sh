#!/usr/bin/env bash
# Edit of the source tree (argument 1), as a script because the source's files
# have CRLF line endings. Custom shaders (owner, 2026-12-16: "I want to support
# custom shaders in the app and I want the shader to be a saved setting. Single
# pass shader support is ok, multi pass presets would be better if not a major
# rework").
#
# The Filter setting (pref_filter, global and per game) gets a "Custom shader"
# choice (AA_CRT_CUSTOM, value 7, after the three CRT modes), and a new setting
# under it, "Custom shader file" (pref_custom_shader, global and per game like
# pref_filter: one entry in IN_GAME_PREFS), stores the shader's path. Its list
# shows the RetroArch shaders (.glsl, .slang) and presets (.glslp, .slangp)
# under /storage/emulated/0/GammaShader, Thimsy's Global Shaders folder (the
# one Nano's Global Shaders reads; the app reads it with the All files access
# Nano grants), and the current choice even when it is elsewhere or gone. The
# app sends the path to the core (YabauseRunnable.setCustomShader) before the
# filter, where it applies the filter: when a game starts and when its in-game
# settings close.
#
# The core reads the file on the render thread the next time it draws with the
# custom filter (crt/crt_preset.c, new: no GL, tested on a PC) and draws it with
# the CRT modes' machinery (crt/crt_gl.c): the frame at the Saturn's own
# resolution (VIDOGLApplyEffectiveResolution treats it as a CRT mode), copied top
# line first, then each pass into the next one's input and the last into the
# picture's place, which is the CRT modes' layout (crt_layout.c: 4:3, as large as
# the screen allows, centred, or at the top where the normal output is).
# Multi-pass presets are supported: the CRT code already draws NewPixie's four
# passes with per-pass targets and last frame's output (PassFeedback), so a
# preset is that same loop over a list read from a file; the uniforms and
# textures are found by name once (CrtPresetUniform) and only set per frame.
# Preset keys: shaders, shaderN, filter_linearN, scale_typeN / scale_type_xN /
# scale_type_yN (source, viewport, absolute), scaleN / scale_xN / scale_yN,
# wrap_modeN, frame_count_modN, aliasN, float_framebufferN (half float, as the
# CRT modes' passes), srgb_framebufferN, parameters and NAME = value overrides
# of the #pragma parameter defaults, and #reference; #include in the sources.
# .slang passes are turned into OpenGL ES GLSL as crt_embed.py turns NewPixie
# (comments dropped, uniform blocks into plain uniforms, another use of a
# member's name renamed thimsy_NAME, fragment inputs named as the vertex
# outputs at their location, #extension lines ahead of the precision lines).
# Where the GPU has GL_EXT_shader_implicit_conversions the passes are compiled
# as "#version 310 es" with it on, so int values mix with float ones as in the
# Vulkan GLSL slang is written in; without it such a shader does not compile
# and is refused (the log says which). Refused with the reason in the log
# ("Thimsy: custom shader ... refused: ...") and the plain picture shown, as for
# a CRT mode that does not build: LUT textures, frame history (OriginalHistoryN,
# PrevTexture), a file that is missing or does not compile, more than 16 passes,
# more than 256 parameters, a 32-bit float format. The last pass's own scale is
# not used (noted): it draws the picture's place. Thimsy's build has no Vulkan
# core (YAB_WANT_VULKAN is off), so the OpenGL ES core draws .slang shaders too;
# the Vulkan core's filter list does not offer the choice (VideoFilter), and its
# CrtPresenter reports the filter unavailable (normal output) should a stored 7
# reach it.
#
# Per-frame cost: nothing when the custom filter is not chosen (the CRT path is
# only entered for a CRT filter); with it, a pass is a draw with its uniforms
# and textures set from a list made when it was built (no name lookups per
# frame), into RGBA8 targets unless the pass asks for a float one (RetroArch).
set -euo pipefail
exec python3 -I - "$1/yabause/src" <<'PY'
import os
import sys

src = sys.argv[1]
NL = "\r\n"


class Source:
    def __init__(self, rel):
        self.path = os.path.join(src, rel)
        self.name = os.path.basename(rel)
        self.data = open(self.path, "rb").read().decode("utf-8")

    def once(self, old, new):
        assert self.data.count(old) == 1, self.name + ": not the expected source: " + old.splitlines()[0]
        self.data = self.data.replace(old, new)

    def save(self):
        open(self.path, "wb").write(self.data.encode("utf-8"))


def lines(*ls):
    return "".join(l + NL for l in ls)


def crlf(text):
    return text.replace("\n", NL)


# --- the new files (written with CRLF, as the source's) -------------------------------------------
PRESET_H = r'''/*  Copyright 2026 Thimsy OS

    This file is part of YabaSanshiro (Thimsy's build, patch 0010).

    YabaSanshiro is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    YabaSanshiro is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with YabaSanshiro; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/

/*
 * Custom shader (the Filter setting's "Custom shader", AA_CRT_CUSTOM): a
 * RetroArch shader or preset read from a file at run time, for the OpenGL /
 * OpenGL ES renderer (crt_gl.c). No GL here, so it is tested on a PC.
 *
 * Accepted: a single pass (.glsl, .slang) or a preset (.glslp, .slangp) with
 * the keys shaders, shaderN, filter_linearN, scale_typeN / scale_type_xN /
 * scale_type_yN (source, viewport, absolute), scaleN / scale_xN / scale_yN,
 * wrap_modeN, frame_count_modN, aliasN, float_framebufferN,
 * srgb_framebufferN, mipmap_inputN (ignored, noted), parameters and
 * parameter overrides (NAME = value), #reference of another preset, and
 * #include in the shader sources. .slang passes are turned into OpenGL ES
 * GLSL the way crt_embed.py turns NewPixie (the uniform blocks become plain
 * uniforms; see slang_stage_to_gl). Refused, with the reason in err: LUT
 * textures (textures = ...), more than CRT_PRESET_MAX_PASSES passes or
 * CRT_PRESET_MAX_PARAMS parameters, a missing or unreadable file, an unknown
 * scale type, a slang format that is not 8-bit or half float.
 * Frame history and other textures RetroArch does not give are refused when
 * the compiled shader reads them (CrtPresetUniform).
 */
#ifndef YAB_CRT_PRESET_H
#define YAB_CRT_PRESET_H

#ifdef __cplusplus
extern "C" {
#endif

#define CRT_PRESET_MAX_PASSES 16
#define CRT_PRESET_MAX_PARAMS 256
#define CRT_PRESET_PATH 512
#define CRT_PRESET_NAME 64
#define CRT_PRESET_NOTES 512

enum { CRT_SCALE_UNSET = -1, CRT_SCALE_SOURCE = 0, CRT_SCALE_VIEWPORT = 1, CRT_SCALE_ABSOLUTE = 2 };
enum { CRT_WRAP_EDGE = 0, CRT_WRAP_REPEAT = 1, CRT_WRAP_MIRRORED = 2 };

typedef struct {
  char path[CRT_PRESET_PATH];   /* the pass's shader file */
  char* vs;                     /* OpenGL GLSL, no #version line (CrtPresetPrefix goes in front) */
  char* fs;
  char* ext;                    /* the source's own #extension lines (outside any #if), for CrtPresetPrefix */
  int slang;                    /* 1: from a .slang file (Position / vec4 sizes); 0: RetroArch GLSL */
  int filter;                   /* 1 linear, 0 nearest (filter_linearN; nearest when not set) */
  int scale_type_x, scale_type_y;   /* CRT_SCALE_*; UNSET: source x1 (the last pass: the picture) */
  float scale_x, scale_y;
  int wrap;                     /* CRT_WRAP_* */
  int frame_count_mod;          /* 0: none */
  int float_fb, srgb_fb, mipmap;
  char alias[CRT_PRESET_NAME];
} CrtPresetPass;

typedef struct {
  char name[CRT_PRESET_NAME];
  float value;                  /* the #pragma parameter default, or the preset's override */
} CrtPresetParam;

typedef struct {
  int npasses;
  CrtPresetPass pass[CRT_PRESET_MAX_PASSES];
  int nparams;
  CrtPresetParam param[CRT_PRESET_MAX_PARAMS];
  char notes[CRT_PRESET_NOTES]; /* what is ignored or approximated, for the log; empty when nothing */
  int params_dropped;           /* more than CRT_PRESET_MAX_PARAMS were declared: refused */
} CrtPreset;

/* Load a shader or preset. NULL when it cannot be used; err says why. */
CrtPreset* CrtPresetLoad(const char* path, char* err, int errlen);
void CrtPresetFree(CrtPreset* p);

/* What goes in front of a pass's vs / fs (malloc'd): the #version line, the
   pass's own #extension lines, then (OpenGL ES) the precision lines. es: an
   OpenGL ES context. implicit: the GPU has GL_EXT_shader_implicit_conversions
   (OpenGL ES 3.1): "#version 310 es" with it enabled, so int values mix with
   float ones as in the Vulkan GLSL slang shaders are written in; otherwise
   "#version 300 es", where such a shader does not compile (refused). */
char* CrtPresetPrefix(const CrtPresetPass* ps, int es, int implicit);

/* The size pass i draws at, from its input's size and the picture's size on
   the screen (the last pass always draws the picture itself). */
void CrtPresetPassSize(const CrtPreset* p, int i, int in_w, int in_h, int vp_w, int vp_h, int* out_w, int* out_h);

/* What a uniform of pass i is, by the names RetroArch gives (slang and GLSL).
   name may end in "[0]". index: the pass (PASS / FEEDBACK kinds) or the
   parameter (PARAM). */
enum {
  CRT_U_UNSUPPORTED = -2,   /* a texture this app does not give (history, LUT): refuse */
  CRT_U_UNKNOWN = -1,       /* not a value RetroArch gives: left at 0 */
  CRT_U_MVP = 0,
  CRT_U_SIZE_SOURCE,
  CRT_U_SIZE_ORIGINAL,
  CRT_U_SIZE_OUTPUT,
  CRT_U_SIZE_FINAL,
  CRT_U_SIZE_PASS,
  CRT_U_SIZE_FEEDBACK,
  CRT_U_FRAMECOUNT,
  CRT_U_FRAMEDIRECTION,
  CRT_U_PARAM,
  CRT_U_TEX_SOURCE,
  CRT_U_TEX_ORIGINAL,
  CRT_U_TEX_PASS,
  CRT_U_TEX_FEEDBACK
};
int CrtPresetUniform(const CrtPreset* p, int pass, const char* name, int sampler, int* index);

#ifdef __cplusplus
}
#endif

#endif
'''

PRESET_C = r'''/*  Copyright 2026 Thimsy OS

    This file is part of YabaSanshiro (Thimsy's build, patch 0010).

    YabaSanshiro is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    YabaSanshiro is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with YabaSanshiro; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/

/* Custom shader presets (crt_preset.h): reading, and .slang to OpenGL ES. */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crt_preset.h"

#define MAX_TEXT (2 * 1024 * 1024)   /* a shader with its #includes, or a preset */
#define MAX_DEPTH 8                  /* nested #include / #reference */
#define MAX_KEYS 2048
#define MAX_UNIFORMS 256

/* ---- text ---------------------------------------------------------------- */

typedef struct { char* s; size_t n, cap; int bad; } Buf;

static void buf_add(Buf* b, const char* s, size_t n)
{
  if (b->bad) return;
  if (b->n + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap : 4096;
    char* t;
    while (cap < b->n + n + 1) cap *= 2;
    if (cap > 4 * (size_t)MAX_TEXT || !(t = (char*)realloc(b->s, cap))) { b->bad = 1; return; }
    b->s = t;
    b->cap = cap;
  }
  memcpy(b->s + b->n, s, n);
  b->n += n;
  b->s[b->n] = 0;
}
static void buf_str(Buf* b, const char* s) { buf_add(b, s, strlen(s)); }
static void buf_free(Buf* b) { free(b->s); memset(b, 0, sizeof(*b)); }
/* the text, never NULL; the caller owns it */
static char* buf_take(Buf* b)
{
  char* s = b->s;
  if (!s) s = (char*)calloc(1, 1);
  memset(b, 0, sizeof(*b));
  return s;
}

static void say(char* err, int len, const char* fmt, ...)
{
  va_list ap;
  if (!err || len <= 0) return;
  va_start(ap, fmt);
  vsnprintf(err, (size_t)len, fmt, ap);
  va_end(ap);
}

static void note(CrtPreset* p, const char* fmt, ...)
{
  char line[256];
  size_t n = strlen(p->notes);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  if (strstr(p->notes, line)) return;
  snprintf(p->notes + n, sizeof(p->notes) - n, "%s%s", n ? "; " : "", line);
}

static int is_ident(int c) { return isalnum(c) || c == '_'; }

static const char* skip_ws(const char* s)
{
  while (*s == ' ' || *s == '\t') s++;
  return s;
}

/* whole file, CRLF turned into LF; NULL (err set) when it cannot be read */
static char* read_file(const char* path, char* err, int errlen)
{
  FILE* f = fopen(path, "rb");
  long size;
  char* text;
  size_t got, i, o;
  if (!f) { say(err, errlen, "cannot open %s", path); return NULL; }
  if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    say(err, errlen, "cannot read %s", path);
    return NULL;
  }
  if (size > MAX_TEXT) {
    fclose(f);
    say(err, errlen, "%s is larger than 2 MB", path);
    return NULL;
  }
  text = (char*)malloc((size_t)size + 1);
  if (!text) { fclose(f); say(err, errlen, "out of memory"); return NULL; }
  got = fread(text, 1, (size_t)size, f);
  fclose(f);
  if (got != (size_t)size) { free(text); say(err, errlen, "cannot read %s", path); return NULL; }
  for (i = o = 0; i < got; i++)
    if (!(text[i] == '\r' && i + 1 < got && text[i + 1] == '\n')) text[o++] = text[i];
  text[o] = 0;
  return text;
}

static void dir_of(const char* path, char* out, size_t n)
{
  const char* slash = strrchr(path, '/');
  if (!slash) snprintf(out, n, ".");
  else if (slash == path) snprintf(out, n, "/");
  else snprintf(out, n, "%.*s", (int)(slash - path), path);
}

/* rel against dir (a preset's own folder); absolute paths stay; Windows
   separators become '/'. 0 when it does not fit. */
static int join_path(const char* dir, const char* rel, char* out, size_t n)
{
  int w;
  char* c;
  if (rel[0] == '/') w = snprintf(out, n, "%s", rel);
  else w = snprintf(out, n, "%s/%s", dir, rel);
  if (w < 0 || (size_t)w >= n) return 0;
  for (c = out; *c; c++) if (*c == '\\') *c = '/';
  return 1;
}

static const char* ext_of(const char* path)
{
  const char* dot = strrchr(path, '.');
  const char* slash = strrchr(path, '/');
  return dot && (!slash || dot > slash) ? dot + 1 : "";
}

static int ieq(const char* a, const char* b)
{
  for (; *a && *b; a++, b++)
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
  return *a == *b;
}

/* ---- presets (RetroArch's config format) ---------------------------------- */

typedef struct { char key[CRT_PRESET_NAME]; char value[CRT_PRESET_PATH]; char dir[CRT_PRESET_PATH]; } Kv;
typedef struct { Kv* kv; int n; } Conf;

/* a quoted value up to its closing quote, or a bare one up to white space */
static void conf_value(const char* s, char* out, size_t n)
{
  size_t k = 0;
  s = skip_ws(s);
  if (*s == '"') {
    s++;
    while (*s && *s != '"' && k + 1 < n) out[k++] = *s++;
  } else {
    while (*s && *s != ' ' && *s != '\t' && *s != '\n' && k + 1 < n) out[k++] = *s++;
  }
  out[k] = 0;
}

/* Two rounds over the file: first its #reference lines (the presets it
   builds on, in their order), then its own keys. Its own keys so come after
   everything it references and win wherever the #reference line stands, as
   in RetroArch. */
static int conf_parse(Conf* c, const char* path, int depth, char* err, int errlen)
{
  char dir[CRT_PRESET_PATH];
  int round;
  if (depth > MAX_DEPTH) { say(err, errlen, "%s: #reference nested too deep", path); return 0; }
  dir_of(path, dir, sizeof(dir));
  for (round = 0; round < 2; round++) {
    char* text;
    char* line;
    char* next;
    if (!(text = read_file(path, err, errlen))) return 0;
    for (line = text; line; line = next) {
      const char* s;
      const char* eq;
      Kv* kv;
      size_t klen;
      next = strchr(line, '\n');
      if (next) *next++ = 0;
      s = skip_ws(line);
      if (!strncmp(s, "#reference", 10) && (s[10] == ' ' || s[10] == '\t')) {
        char rel[CRT_PRESET_PATH], ref[CRT_PRESET_PATH];
        if (round != 0) continue;
        conf_value(s + 10, rel, sizeof(rel));
        if (!rel[0] || !join_path(dir, rel, ref, sizeof(ref))) {
          say(err, errlen, "%s: a #reference without a usable path", path);
          free(text);
          return 0;
        }
        if (!conf_parse(c, ref, depth + 1, err, errlen)) { free(text); return 0; }
        continue;
      }
      if (round == 0) continue;
      if (*s == '#' || *s == ';' || (s[0] == '/' && s[1] == '/') || !(eq = strchr(s, '='))) continue;
      klen = (size_t)(eq - s);
      while (klen && (s[klen - 1] == ' ' || s[klen - 1] == '\t')) klen--;
      if (!klen || klen >= CRT_PRESET_NAME) continue;
      if (c->n >= MAX_KEYS) { say(err, errlen, "%s: more than %d settings", path, MAX_KEYS); free(text); return 0; }
      kv = &c->kv[c->n++];
      memcpy(kv->key, s, klen);
      kv->key[klen] = 0;
      conf_value(eq + 1, kv->value, sizeof(kv->value));
      snprintf(kv->dir, sizeof(kv->dir), "%s", dir);
    }
    free(text);
  }
  return 1;
}

/* the last setting of key (a later one, or the referencing preset's, wins) */
static const Kv* conf_get(const Conf* c, const char* key)
{
  int i;
  for (i = c->n - 1; i >= 0; i--)
    if (!strcmp(c->kv[i].key, key)) return &c->kv[i];
  return NULL;
}

static const Kv* conf_getn(const Conf* c, const char* key, int n)
{
  char k[CRT_PRESET_NAME];
  snprintf(k, sizeof(k), "%s%d", key, n);
  return conf_get(c, k);
}

static int conf_bool(const Kv* kv) { return kv && (ieq(kv->value, "true") || !strcmp(kv->value, "1")); }

static int scale_type(const char* v)
{
  if (!strcmp(v, "source")) return CRT_SCALE_SOURCE;
  if (!strcmp(v, "viewport")) return CRT_SCALE_VIEWPORT;
  if (!strcmp(v, "absolute")) return CRT_SCALE_ABSOLUTE;
  return -2;
}

/* ---- parameters ------------------------------------------------------------ */

static int param_index(const CrtPreset* p, const char* name)
{
  int i;
  for (i = 0; i < p->nparams; i++)
    if (!strcmp(p->param[i].name, name)) return i;
  return -1;
}

/* "#pragma parameter NAME "description" default min max step": the first
   pass that declares a name sets its default, as in RetroArch */
static void add_param(CrtPreset* p, const char* s)
{
  char name[CRT_PRESET_NAME];
  size_t k = 0;
  s = skip_ws(s);
  while (is_ident((unsigned char)*s) && k + 1 < sizeof(name)) name[k++] = *s++;
  name[k] = 0;
  if (!k) return;
  s = skip_ws(s);
  if (*s == '"') {
    const char* end = strchr(s + 1, '"');
    if (!end) return;
    s = end + 1;
  }
  if (param_index(p, name) >= 0) return;
  /* a parameter left at 0 could turn the picture black: refused instead (CrtPresetLoad) */
  if (p->nparams >= CRT_PRESET_MAX_PARAMS) { p->params_dropped = 1; return; }
  snprintf(p->param[p->nparams].name, sizeof(p->param[0].name), "%s", name);
  p->param[p->nparams].value = strtof(s, NULL);
  p->nparams++;
}

/* ---- shader sources ------------------------------------------------------- */

/* // and / * * / comments become spaces (their line breaks stay), so nothing
   later reads a ';', '{' or '}' inside one (a comment in a uniform block).
   A "quoted" part of a line (#include "a//b", a #pragma parameter's
   description) is kept as it is. */
static void strip_comments(char* s)
{
  int block = 0, line = 0, quote = 0;
  for (; *s; s++) {
    if (block) {
      if (s[0] == '*' && s[1] == '/') { s[0] = s[1] = ' '; s++; block = 0; }
      else if (*s != '\n') *s = ' ';
    } else if (line) {
      if (*s == '\n') line = 0;
      else *s = ' ';
    } else if (quote) {
      if (*s == '"' || *s == '\n') quote = 0;
    } else if (*s == '"') {
      quote = 1;
    } else if (s[0] == '/' && s[1] == '/') {
      s[0] = s[1] = ' ';
      s++;
      line = 1;
    } else if (s[0] == '/' && s[1] == '*') {
      s[0] = s[1] = ' ';
      s++;
      block = 1;
    }
  }
}

/* the file with its #include "file" lines replaced by those files, without
   comments */
static int load_source(Buf* out, const char* path, int depth, char* err, int errlen)
{
  char dir[CRT_PRESET_PATH];
  char* text;
  char* line;
  char* next;
  if (depth > MAX_DEPTH) { say(err, errlen, "%s: #include nested too deep", path); return 0; }
  if (!(text = read_file(path, err, errlen))) return 0;
  strip_comments(text);
  dir_of(path, dir, sizeof(dir));
  for (line = text; line; line = next) {
    const char* s;
    next = strchr(line, '\n');
    if (next) *next++ = 0;
    s = skip_ws(line);
    if (!strncmp(s, "#include", 8) && !is_ident((unsigned char)s[8])) {
      char rel[CRT_PRESET_PATH], inc[CRT_PRESET_PATH];
      const char* q = strchr(s, '"');
      const char* e = q ? strchr(q + 1, '"') : NULL;
      if (!e || (size_t)(e - q - 1) >= sizeof(rel)) {
        say(err, errlen, "%s: an #include without a \"file\"", path);
        free(text);
        return 0;
      }
      snprintf(rel, sizeof(rel), "%.*s", (int)(e - q - 1), q + 1);
      if (!join_path(dir, rel, inc, sizeof(inc)) || !load_source(out, inc, depth + 1, err, errlen)) {
        if (err && !err[0]) say(err, errlen, "%s: cannot include %s", path, rel);
        free(text);
        return 0;
      }
      continue;
    }
    buf_str(out, line);
    buf_str(out, "\n");
  }
  free(text);
  if (out->bad || out->n > MAX_TEXT) { say(err, errlen, "%s: the shader with its includes is too large", path); return 0; }
  return 1;
}

/* names a text declares as "uniform [qualifiers] type NAME;" (and the
   members turned into such lines) */
typedef struct { char name[MAX_UNIFORMS][CRT_PRESET_NAME]; int n; } Names;

static int names_has(const Names* u, const char* s, size_t len)
{
  int i;
  for (i = 0; i < u->n; i++)
    if (strlen(u->name[i]) == len && !strncmp(u->name[i], s, len)) return 1;
  return 0;
}

static void names_add(Names* u, const char* s, size_t len)
{
  if (len == 0 || len >= CRT_PRESET_NAME || u->n >= MAX_UNIFORMS || names_has(u, s, len)) return;
  memcpy(u->name[u->n], s, len);
  u->name[u->n][len] = 0;
  u->n++;
}

/* the last identifier before ';' on a line that starts with "uniform" */
static void find_uniforms(const char* text, Names* u)
{
  const char* line = text;
  while (line && *line) {
    const char* s = skip_ws(line);
    const char* end = strchr(line, '\n');
    if (!end) end = line + strlen(line);
    if (!strncmp(s, "uniform", 7) && (s[7] == ' ' || s[7] == '\t')) {
      const char* semi = memchr(s, ';', (size_t)(end - s));
      if (semi) {
        const char* b = semi;
        const char* a;
        while (b > s && !is_ident((unsigned char)b[-1])) b--;
        a = b;
        while (a > s && is_ident((unsigned char)a[-1])) a--;
        names_add(u, a, (size_t)(b - a));
      }
    }
    line = *end ? end + 1 : end;
  }
}

/* whether text[0..len) uses one of the names as a word */
static int uses_name(const Names* u, const char* s, size_t len)
{
  size_t i = 0;
  while (i < len) {
    if (is_ident((unsigned char)s[i]) && !isdigit((unsigned char)s[i])) {
      size_t j = i;
      while (j < len && is_ident((unsigned char)s[j])) j++;
      if (names_has(u, s + i, j - i)) return 1;
      i = j;
    } else if (isdigit((unsigned char)s[i])) {
      while (i < len && is_ident((unsigned char)s[i])) i++;
    } else {
      i++;
    }
  }
  return 0;
}

/* GLSL ES 3.00 allows only constant initialisers for globals: a global
   (outside any braces) "float|vec2|vec3|vec4|mat4 NAME = value;" whose value
   reads a uniform (or a #define of one) becomes "#define NAME (value)", as
   crt_embed.py does for the built-in shaders. Constant ones stay. */
static char* globals_to_defines(const char* text)
{
  static const char* const types[] = { "float", "vec2", "vec3", "vec4", "mat4" };
  Names u;
  Buf out = { 0 };
  const char* s = text;
  int depth = 0, in_comment = 0;
  memset(&u, 0, sizeof(u));
  find_uniforms(text, &u);
  /* macros that stand for a uniform ("#define SCALE params.SCALE" became
     "#define SCALE SCALE"; others read one) count as uniforms */
  {
    const char* line = text;
    while (line && *line) {
      const char* t = skip_ws(line);
      const char* end = strchr(line, '\n');
      if (!end) end = line + strlen(line);
      if (!strncmp(t, "#define", 7) && (t[7] == ' ' || t[7] == '\t')) {
        const char* a = skip_ws(t + 7);
        const char* b = a;
        while (b < end && is_ident((unsigned char)*b)) b++;
        if (b > a && uses_name(&u, b, (size_t)(end - b))) names_add(&u, a, (size_t)(b - a));
      }
      line = *end ? end + 1 : end;
    }
  }
  while (*s) {
    const char* end = strchr(s, '\n');
    const char* c;
    int done = 0;
    if (!end) end = s + strlen(s);
    if (depth == 0 && !in_comment) {
      size_t t;
      for (t = 0; t < sizeof(types) / sizeof(types[0]) && !done; t++) {
        const size_t tl = strlen(types[t]);
        const char* a;
        const char* b;
        const char* eq;
        const char* semi;
        if (strncmp(s, types[t], tl) || (s[tl] != ' ' && s[tl] != '\t')) continue;
        a = skip_ws(s + tl);
        b = a;
        while (is_ident((unsigned char)*b)) b++;
        eq = skip_ws(b);
        if (b == a || *eq != '=' || eq[1] == '=') continue;
        semi = strchr(eq, ';');
        if (!semi || !uses_name(&u, eq + 1, (size_t)(semi - eq - 1))) continue;
        /* a later global read from this one is not constant either */
        names_add(&u, a, (size_t)(b - a));
        buf_str(&out, "#define ");
        buf_add(&out, a, (size_t)(b - a));
        buf_str(&out, " (");
        {
          const char* v = skip_ws(eq + 1);
          int space = 0;
          for (; v < semi; v++) {
            if (isspace((unsigned char)*v)) { space = 1; continue; }
            if (space && out.s[out.n - 1] != '(') buf_str(&out, " ");
            space = 0;
            buf_add(&out, v, 1);
          }
        }
        buf_str(&out, ")\n");
        /* the rest of the declaration's last line stays on a line of its own */
        end = strchr(semi, '\n');
        if (!end) end = semi + strlen(semi);
        buf_add(&out, semi + 1, (size_t)(end - semi - 1));
        done = 1;
      }
    }
    if (!done) buf_add(&out, s, (size_t)(end - s));
    /* braces and comments of what was kept, for the depth */
    for (c = done ? end : s; c < end; c++) {
      if (in_comment) {
        if (c[0] == '*' && c[1] == '/') { in_comment = 0; c++; }
      } else if (c[0] == '/' && c[1] == '/') {
        break;
      } else if (c[0] == '/' && c[1] == '*') {
        in_comment = 1;
        c++;
      } else if (*c == '{') {
        depth++;
      } else if (*c == '}' && depth > 0) {
        depth--;
      }
    }
    if (*end) buf_str(&out, "\n");
    s = *end ? end + 1 : end;
  }
  return buf_take(&out);
}

/* "#define gl_FragCoord ..." is not allowed in GLSL ES: the shader's own
   name for it is renamed (crt_embed.py does the same) */
static char* rename_fragcoord(char* text)
{
  Buf out = { 0 };
  const char* s = text;
  const char* hit;
  if (!strstr(text, "#define gl_FragCoord")) return text;
  while ((hit = strstr(s, "gl_FragCoord")) != NULL) {
    const int before = hit > text && is_ident((unsigned char)hit[-1]);
    buf_add(&out, s, (size_t)(hit - s));
    buf_str(&out, before || is_ident((unsigned char)hit[12]) ? "gl_FragCoord" : "crt_FragCoord");
    s = hit + 12;
  }
  buf_str(&out, s);
  free(text);
  return buf_take(&out);
}

/* an integer literal at s ("640", not "640.0", "2u" or "1e3"): its length */
static size_t int_literal(const char* s)
{
  size_t n = 0;
  while (isdigit((unsigned char)s[n])) n++;
  if (!n || s[n] == '.' || is_ident((unsigned char)s[n])) return 0;
  return n;
}

/* FrameCount is a float here (a uint in the slang block): GLSL ES has no
   implicit int to float, so "mod(FrameCount, 640) * 2" gets float literals,
   as crt_embed.py does for NewPixie */
static char* framecount_floats(char* text)
{
  static const char key[] = "mod(FrameCount, ";
  Buf out = { 0 };
  const char* s = text;
  const char* hit;
  if (!strstr(text, key)) return text;
  while ((hit = strstr(s, key)) != NULL) {
    const char* n = hit + sizeof(key) - 1;
    size_t len = int_literal(n);
    buf_add(&out, s, (size_t)(n - s));
    s = n;
    if (!len || n[len] != ')') continue;
    buf_add(&out, n, len);
    buf_str(&out, ".0)");
    s = n + len + 1;
    {
      const char* m = s;
      while (*m == ' ') m++;
      if (*m == '*') {
        m++;
        while (*m == ' ') m++;
        if ((len = int_literal(m)) != 0) {
          buf_add(&out, s, (size_t)(m - s));
          buf_add(&out, m, len);
          buf_str(&out, ".0");
          s = m + len;
        }
      }
    }
  }
  buf_str(&out, s);
  free(text);
  return buf_take(&out);
}

/* "FrameCount % 2" (a uint in the slang block, a float here; GLSL has no %
   for floats) becomes "mod(FrameCount, 2.0)" */
static char* framecount_mod_op(char* text)
{
  Buf out = { 0 };
  const char* s = text;
  const char* hit;
  if (!strstr(text, "FrameCount")) return text;
  while ((hit = strstr(s, "FrameCount")) != NULL) {
    const char* m = hit + 10;
    size_t len;
    buf_add(&out, s, (size_t)(hit - s));
    s = hit;
    if ((hit > text && (is_ident((unsigned char)hit[-1]) || hit[-1] == '.')) || is_ident((unsigned char)*m)) {
      buf_add(&out, hit, 10);
      s = m;
      continue;
    }
    m = skip_ws(m);
    if (*m != '%' || m[1] == '=') { buf_add(&out, hit, 10); s = hit + 10; continue; }
    m = skip_ws(m + 1);
    if (!(len = int_literal(m))) { buf_add(&out, hit, 10); s = hit + 10; continue; }
    buf_str(&out, "mod(FrameCount, ");
    buf_add(&out, m, len);
    buf_str(&out, ".0)");
    s = m + len;
  }
  buf_str(&out, s);
  free(text);
  return buf_take(&out);
}

/* text with every whole word from[k] (not a field after '.') replaced by
   to[k], all at once */
static char* rename_words(const char* text, const Names* from, const Names* to)
{
  Buf out = { 0 };
  const char* s = text;
  while (*s) {
    if ((s == text || !is_ident((unsigned char)s[-1])) && is_ident((unsigned char)*s) && !isdigit((unsigned char)*s)) {
      const char* e = s;
      int k, hit = -1;
      while (is_ident((unsigned char)*e)) e++;
      if (s == text || s[-1] != '.')
        for (k = 0; k < from->n && hit < 0; k++)
          if (strlen(from->name[k]) == (size_t)(e - s) && !strncmp(from->name[k], s, (size_t)(e - s))) hit = k;
      if (hit >= 0) buf_str(&out, to->name[hit]);
      else buf_add(&out, s, (size_t)(e - s));
      s = e;
      continue;
    }
    buf_add(&out, s, 1);
    s++;
  }
  return buf_take(&out);
}

/* the "layout(location = N) <dir> type NAME;" lines of a stage (dir "in" or
   "out", after any interpolation qualifiers) */
typedef struct { int loc[MAX_UNIFORMS]; Names names; } Io;

static void find_io(const char* text, const char* dir, Io* io)
{
  const char* line = text;
  const size_t dl = strlen(dir);
  while (line && *line) {
    const char* s = skip_ws(line);
    const char* end = strchr(line, '\n');
    if (!end) end = line + strlen(line);
    if (!strncmp(s, "layout", 6) && !is_ident((unsigned char)s[6])) {
      const char* lp = memchr(s, '(', (size_t)(end - s));
      const char* rp = lp ? memchr(lp, ')', (size_t)(end - lp)) : NULL;
      const char* l = lp && rp ? strstr(lp, "location") : NULL;
      if (l && l < rp && *(l = skip_ws(l + 8)) == '=') {
        const int loc = atoi(skip_ws(l + 1));
        const char* q = skip_ws(rp + 1);
        int seen = 0;   /* 0: before dir, 1: the type next, 2: the name next */
        while (q < end && is_ident((unsigned char)*q)) {
          const char* w = q;
          while (is_ident((unsigned char)*q)) q++;
          if (seen == 0) {
            if ((size_t)(q - w) == dl && !strncmp(w, dir, dl)) seen = 1;
          } else if (seen == 1) {
            seen = 2;
          } else {
            if (io->names.n < MAX_UNIFORMS && !names_has(&io->names, w, (size_t)(q - w))) {
              io->loc[io->names.n] = loc;
              names_add(&io->names, w, (size_t)(q - w));
            }
            break;
          }
          q = skip_ws(q);
        }
      }
    }
    line = *end ? end + 1 : end;
  }
}

/* Vulkan matches a vertex output to a fragment input by location, OpenGL by
   name: a fragment input named differently from the vertex output at its
   location takes the vertex output's name */
static char* match_varyings(const char* vert, char* frag)
{
  struct { Io out, in; Names from, to; }* w = calloc(1, sizeof(*w));   /* ~70 KB: not on the stack */
  int i, j;
  char* r = frag;
  if (!w) return frag;
  find_io(vert, "out", &w->out);
  find_io(frag, "in", &w->in);
  for (i = 0; i < w->in.names.n; i++)
    for (j = 0; j < w->out.names.n; j++)
      if (w->in.loc[i] == w->out.loc[j] && strcmp(w->in.names.name[i], w->out.names.name[j])) {
        snprintf(w->from.name[w->from.n], sizeof(w->from.name[0]), "%s", w->in.names.name[i]);
        snprintf(w->to.name[w->to.n], sizeof(w->to.name[0]), "%s", w->out.names.name[j]);
        w->from.n++;
        w->to.n++;
        break;
      }
  if (w->from.n) {
    r = rename_words(frag, &w->from, &w->to);
    free(frag);
  }
  free(w);
  return r;
}

/* the prefix a member's other namesake gets (see slang_stage_to_gl) */
#define RENAMED "thimsy_"

/* Vulkan GLSL (a slang stage) to OpenGL ES GLSL: each uniform block
   ("layout(...) uniform Name { members } inst;", push constants too) becomes
   one plain uniform per member (a uint one a float, as crt_embed.py does for
   FrameCount), "inst." goes, and every other layout(...) qualifier goes.
   With "inst." the members are in a scope of their own; flattened, they
   share the global one. So any other use of a member's name (a function
   scanline() next to params.scanline, "#define SHARP params.SHARP", a local
   "float GLOW = params.GLOW;") is renamed thimsy_NAME, all of them alike. */
static char* slang_stage_to_gl(const char* text)
{
  Names inst, members, renamed;
  int fc_int = 0;   /* FrameCount declared as an int: left alone */
  Buf out = { 0 };
  Buf pass2 = { 0 };
  const char* s = text;
  char* gl;
  memset(&inst, 0, sizeof(inst));
  memset(&members, 0, sizeof(members));
  memset(&renamed, 0, sizeof(renamed));
  while (*s) {
    const char* p = s;
    const char* q;
    int block = 0;
    if ((s == text || !is_ident((unsigned char)s[-1])) && (*s == 'l' || *s == 'u')) {
      if (!strncmp(p, "layout", 6) && !is_ident((unsigned char)p[6])) {
        q = skip_ws(p + 6);
        while (*q == '\n' || *q == ' ' || *q == '\t') q++;
        if (*q == '(' && (q = strchr(q, ')')) != NULL) {
          p = q + 1;
          while (*p == ' ' || *p == '\t' || *p == '\n') p++;
        } else {
          p = s;
        }
      }
      if (!strncmp(p, "uniform", 7) && (p[7] == ' ' || p[7] == '\t' || p[7] == '\n')) {
        q = p + 7;
        while (*q == ' ' || *q == '\t' || *q == '\n') q++;
        while (is_ident((unsigned char)*q)) q++;
        while (*q == ' ' || *q == '\t' || *q == '\n') q++;
        if (*q == '{') {
          const char* close = strchr(q, '}');
          if (close) {
            const char* m = q + 1;
            const char* a;
            const char* b;
            const int first = members.n;
            int k;
            /* each member "type name;" (a member's own layout(offset = N) goes) */
            while (m < close) {
              const char* semi = memchr(m, ';', (size_t)(close - m));
              const char* t;
              const char* nb;
              const char* na;
              if (!semi) break;
              t = m;
              while (t < semi && isspace((unsigned char)*t)) t++;
              if (!strncmp(t, "layout", 6)) {
                const char* rp = memchr(t, ')', (size_t)(semi - t));
                if (rp) t = rp + 1;
              }
              while (t < semi && isspace((unsigned char)*t)) t++;
              nb = semi;
              while (nb > t && !is_ident((unsigned char)nb[-1])) nb--;
              na = nb;
              while (na > t && is_ident((unsigned char)na[-1])) na--;
              if (na > t && !names_has(&members, na, (size_t)(nb - na))) {
                names_add(&members, na, (size_t)(nb - na));
                if (nb - na == 10 && !strncmp(na, "FrameCount", 10) && !strncmp(t, "int", 3)) fc_int = 1;
                /* \1 ... \2: a declaration, never renamed (taken out in the second pass) */
                buf_str(&out, "\1uniform ");
                if (!strncmp(t, "uint", 4) && isspace((unsigned char)t[4])) {
                  buf_str(&out, "float");
                  t += 4;
                }
                {
                  /* the declaration on one line */
                  const char* v;
                  int space = 0;
                  for (v = t; v < semi; v++) {
                    if (isspace((unsigned char)*v)) { space = 1; continue; }
                    if (space || v == t) { if (out.n && out.s[out.n - 1] != ' ') buf_str(&out, " "); }
                    space = 0;
                    buf_add(&out, v, 1);
                  }
                }
                buf_str(&out, ";\n\2");
              }
              m = semi + 1;
            }
            /* the instance name, then the ';' */
            a = close + 1;
            while (*a == ' ' || *a == '\t' || *a == '\n') a++;
            b = a;
            while (is_ident((unsigned char)*b)) b++;
            names_add(&inst, a, (size_t)(b - a));
            /* a block without an instance name is read by bare member names */
            if (b > a)
              for (k = first; k < members.n; k++) names_add(&renamed, members.name[k], strlen(members.name[k]));
            q = b;
            while (*q == ' ' || *q == '\t' || *q == '\n') q++;
            if (*q == ';') q++;
            s = q;
            block = 1;
          }
        }
      }
      if (!block && p != s) {
        /* a layout(...) qualifier of something else (in, out, a sampler) */
        s = p;
        continue;
      }
    }
    if (block) continue;
    buf_add(&out, s, 1);
    s++;
  }
  /* "inst.member" -> "member"; another use of a member's name -> thimsy_NAME */
  s = out.s ? out.s : "";
  {
    int decl = 0;
    while (*s) {
      if (*s == '\1' || *s == '\2') {
        decl = *s == '\1';
        s++;
        continue;
      }
      if (!decl && (s == out.s || !is_ident((unsigned char)s[-1])) && is_ident((unsigned char)*s) &&
          !isdigit((unsigned char)*s)) {
        const char* e = s;
        while (is_ident((unsigned char)*e)) e++;
        if (*e == '.' && names_has(&inst, s, (size_t)(e - s))) {
          /* the member itself, as declared */
          const char* m = e + 1;
          const char* me = m;
          while (is_ident((unsigned char)*me)) me++;
          buf_add(&pass2, m, (size_t)(me - m));
          s = me;
          continue;
        }
        if ((s == out.s || s[-1] != '.') && names_has(&renamed, s, (size_t)(e - s))) buf_str(&pass2, RENAMED);
        buf_add(&pass2, s, (size_t)(e - s));
        s = e;
        continue;
      }
      buf_add(&pass2, s, 1);
      s++;
    }
  }
  buf_free(&out);
  gl = buf_take(&pass2);
  {
    char* d = globals_to_defines(gl);
    free(gl);
    gl = d;
  }
  if (names_has(&members, "FrameCount", 10) && !fc_int) gl = framecount_mod_op(framecount_floats(gl));
  return rename_fragcoord(gl);
}

/* drop every line whose first word is word (#version, #pragma parameter) */
static int line_is(const char* s, const char* word)
{
  const size_t n = strlen(word);
  s = skip_ws(s);
  return !strncmp(s, word, n) && (s[n] == 0 || s[n] == ' ' || s[n] == '\t' || s[n] == '\n');
}

static int load_pass(CrtPreset* p, int i, char* err, int errlen)
{
  CrtPresetPass* ps = &p->pass[i];
  Buf src = { 0 };
  Buf common = { 0 }, vert = { 0 }, frag = { 0 }, exts = { 0 };
  Buf* cur = &common;
  int seen_v = 0, seen_f = 0, cond = 0;
  char* line;
  char* next;
  const char* ext = ext_of(ps->path);
  ps->slang = ieq(ext, "slang");
  if (!ps->slang && !ieq(ext, "glsl")) {
    say(err, errlen, "pass %d (%s) is not a .glsl or .slang file", i, ps->path);
    return 0;
  }
  if (!load_source(&src, ps->path, 0, err, errlen)) { buf_free(&src); return 0; }
  for (line = src.s; line; line = next) {
    const char* s;
    next = strchr(line, '\n');
    if (next) *next++ = 0;
    s = skip_ws(line);
    if (line_is(s, "#version")) continue;
    /* GLSL ES wants #extension before anything else but #version: the ones
       outside any #if go to CrtPresetPrefix, ahead of its precision lines */
    if (line_is(s, "#if") || line_is(s, "#ifdef") || line_is(s, "#ifndef")) cond++;
    else if (line_is(s, "#endif") && cond > 0) cond--;
    else if (line_is(s, "#extension") && cond == 0) {
      buf_str(&exts, s);
      buf_str(&exts, "\n");
      continue;
    }
    if (line_is(s, "#pragma")) {
      const char* w = skip_ws(s + 7);
      if (line_is(w, "parameter")) { add_param(p, w + 9); continue; }
      if (ps->slang && line_is(w, "name")) {
        if (!ps->alias[0]) {
          const char* a = skip_ws(w + 4);
          size_t k = 0;
          while (is_ident((unsigned char)a[k]) && k + 1 < sizeof(ps->alias)) k++;
          snprintf(ps->alias, sizeof(ps->alias), "%.*s", (int)k, a);
        }
        continue;
      }
      if (ps->slang && line_is(w, "format")) {
        const char* f = skip_ws(w + 6);
        if (!strncmp(f, "R8G8B8A8_SRGB", 13)) ps->srgb_fb = 1;
        else if (!strncmp(f, "R16G16B16A16_SFLOAT", 19)) ps->float_fb = 1;
        else if (strncmp(f, "R8G8B8A8_UNORM", 14)) {
          say(err, errlen, "pass %d (%s) asks for the framebuffer format %s; only R8G8B8A8_UNORM, R8G8B8A8_SRGB and R16G16B16A16_SFLOAT are supported", i, ps->path, f);
          buf_free(&src); buf_free(&common); buf_free(&vert); buf_free(&frag); buf_free(&exts);
          return 0;
        }
        continue;
      }
      if (ps->slang && line_is(w, "stage")) {
        const char* st = skip_ws(w + 5);
        if (line_is(st, "vertex")) { cur = &vert; seen_v = 1; }
        else if (line_is(st, "fragment")) { cur = &frag; seen_f = 1; }
        else {
          say(err, errlen, "pass %d (%s): unknown #pragma stage", i, ps->path);
          buf_free(&src); buf_free(&common); buf_free(&vert); buf_free(&frag); buf_free(&exts);
          return 0;
        }
        continue;
      }
    }
    buf_str(cur, line);
    buf_str(cur, "\n");
  }
  buf_free(&src);
  if (common.bad || vert.bad || frag.bad) {
    say(err, errlen, "out of memory");
    buf_free(&common); buf_free(&vert); buf_free(&frag); buf_free(&exts);
    return 0;
  }
  if (ps->slang) {
    Buf v = { 0 }, f = { 0 };
    char* tv;
    char* tf;
    if (!seen_v || !seen_f) {
      say(err, errlen, "pass %d (%s) has no #pragma stage vertex / fragment", i, ps->path);
      buf_free(&common); buf_free(&vert); buf_free(&frag); buf_free(&exts);
      return 0;
    }
    buf_str(&v, common.s ? common.s : "");
    buf_str(&v, vert.s ? vert.s : "");
    buf_str(&f, common.s ? common.s : "");
    buf_str(&f, frag.s ? frag.s : "");
    tv = buf_take(&v);
    tf = match_varyings(tv, buf_take(&f));
    ps->vs = slang_stage_to_gl(tv);
    ps->fs = slang_stage_to_gl(tf);
    free(tv);
    free(tf);
  } else {
    /* RetroArch's GLSL: one file for both stages, chosen by VERTEX / FRAGMENT */
    char* body = globals_to_defines(common.s ? common.s : "");
    Buf v = { 0 }, f = { 0 };
    body = rename_fragcoord(body);
    buf_str(&v, "#define PARAMETER_UNIFORM\n#define VERTEX\n");
    buf_str(&v, body);
    buf_str(&f, "#define PARAMETER_UNIFORM\n#define FRAGMENT\n");
    buf_str(&f, body);
    free(body);
    ps->vs = buf_take(&v);
    ps->fs = buf_take(&f);
  }
  ps->ext = buf_take(&exts);
  buf_free(&common); buf_free(&vert); buf_free(&frag);
  return 1;
}

/* ---- loading -------------------------------------------------------------- */

static void pass_defaults(CrtPresetPass* ps)
{
  ps->filter = 0;
  ps->scale_type_x = ps->scale_type_y = CRT_SCALE_UNSET;
  ps->scale_x = ps->scale_y = 1.0f;
  ps->wrap = CRT_WRAP_EDGE;
}

static int read_preset(CrtPreset* p, const char* path, Conf* c, char* err, int errlen)
{
  const Kv* kv;
  int i, n;
  if (!conf_parse(c, path, 0, err, errlen)) return 0;
  kv = conf_get(c, "textures");
  if (kv && kv->value[0]) {
    say(err, errlen, "it uses LUT textures (textures = \"%s\"), which this app does not support", kv->value);
    return 0;
  }
  kv = conf_get(c, "shaders");
  n = kv ? atoi(kv->value) : 0;
  if (n < 1) { say(err, errlen, "it has no \"shaders = N\" line"); return 0; }
  if (n > CRT_PRESET_MAX_PASSES) { say(err, errlen, "it has %d passes; at most %d are supported", n, CRT_PRESET_MAX_PASSES); return 0; }
  p->npasses = n;
  for (i = 0; i < n; i++) {
    CrtPresetPass* ps = &p->pass[i];
    int t;
    pass_defaults(ps);
    if (!(kv = conf_getn(c, "shader", i)) || !kv->value[0]) { say(err, errlen, "shader%d is missing", i); return 0; }
    if (!join_path(kv->dir, kv->value, ps->path, sizeof(ps->path))) { say(err, errlen, "shader%d: the path is too long", i); return 0; }
    if ((kv = conf_getn(c, "filter_linear", i)) != NULL) ps->filter = conf_bool(kv);
    if ((kv = conf_getn(c, "scale_type", i)) != NULL) {
      if ((t = scale_type(kv->value)) < -1) { say(err, errlen, "scale_type%d = %s is not source, viewport or absolute", i, kv->value); return 0; }
      ps->scale_type_x = ps->scale_type_y = t;
    }
    if ((kv = conf_getn(c, "scale_type_x", i)) != NULL) {
      if ((t = scale_type(kv->value)) < -1) { say(err, errlen, "scale_type_x%d = %s is not source, viewport or absolute", i, kv->value); return 0; }
      ps->scale_type_x = t;
    }
    if ((kv = conf_getn(c, "scale_type_y", i)) != NULL) {
      if ((t = scale_type(kv->value)) < -1) { say(err, errlen, "scale_type_y%d = %s is not source, viewport or absolute", i, kv->value); return 0; }
      ps->scale_type_y = t;
    }
    if ((kv = conf_getn(c, "scale", i)) != NULL) ps->scale_x = ps->scale_y = strtof(kv->value, NULL);
    if ((kv = conf_getn(c, "scale_x", i)) != NULL) ps->scale_x = strtof(kv->value, NULL);
    if ((kv = conf_getn(c, "scale_y", i)) != NULL) ps->scale_y = strtof(kv->value, NULL);
    if (ps->scale_x <= 0.0f || ps->scale_y <= 0.0f) { say(err, errlen, "pass %d has a scale of 0 or less", i); return 0; }
    if ((kv = conf_getn(c, "wrap_mode", i)) != NULL) {
      if (!strcmp(kv->value, "repeat")) ps->wrap = CRT_WRAP_REPEAT;
      else if (!strcmp(kv->value, "mirrored_repeat")) ps->wrap = CRT_WRAP_MIRRORED;
      else if (!strcmp(kv->value, "clamp_to_border")) note(p, "wrap_mode clamp_to_border is drawn as clamp_to_edge");
    }
    if ((kv = conf_getn(c, "frame_count_mod", i)) != NULL) ps->frame_count_mod = atoi(kv->value) > 0 ? atoi(kv->value) : 0;
    if ((kv = conf_getn(c, "alias", i)) != NULL) snprintf(ps->alias, sizeof(ps->alias), "%.63s", kv->value);
    ps->float_fb = conf_bool(conf_getn(c, "float_framebuffer", i));
    ps->srgb_fb = conf_bool(conf_getn(c, "srgb_framebuffer", i));
    ps->mipmap = conf_bool(conf_getn(c, "mipmap_input", i));
    if (ps->mipmap) note(p, "mipmap_input is ignored (no mipmaps)");
  }
  if (p->pass[n - 1].scale_type_x != CRT_SCALE_UNSET || p->pass[n - 1].scale_type_y != CRT_SCALE_UNSET)
    note(p, "the last pass's scale is not used: it draws the picture's place on the screen");
  return 1;
}

CrtPreset* CrtPresetLoad(const char* path, char* err, int errlen)
{
  CrtPreset* p;
  Conf c = { 0 };
  const char* ext;
  int i;
  if (err && errlen > 0) err[0] = 0;
  if (!path || !path[0]) { say(err, errlen, "no shader file is chosen"); return NULL; }
  if (strlen(path) >= CRT_PRESET_PATH) { say(err, errlen, "the path is too long"); return NULL; }
  if (!(p = (CrtPreset*)calloc(1, sizeof(*p)))) { say(err, errlen, "out of memory"); return NULL; }
  ext = ext_of(path);
  if (ieq(ext, "glsl") || ieq(ext, "slang")) {
    p->npasses = 1;
    pass_defaults(&p->pass[0]);
    snprintf(p->pass[0].path, sizeof(p->pass[0].path), "%s", path);
  } else if (ieq(ext, "glslp") || ieq(ext, "slangp")) {
    if (!(c.kv = (Kv*)calloc(MAX_KEYS, sizeof(Kv)))) { say(err, errlen, "out of memory"); free(p); return NULL; }
    if (!read_preset(p, path, &c, err, errlen)) goto fail;
  } else {
    say(err, errlen, "%s is not a RetroArch shader (.glsl, .slang) or preset (.glslp, .slangp)", path);
    goto fail;
  }
  for (i = 0; i < p->npasses; i++)
    if (!load_pass(p, i, err, errlen)) goto fail;
  if (p->params_dropped) {
    say(err, errlen, "it declares more than %d parameters", CRT_PRESET_MAX_PARAMS);
    goto fail;
  }
  /* the preset's values for the parameters ("parameters = "A;B"" lists
     them; a value for any declared parameter is taken) */
  if (c.kv) {
    const Kv* list = conf_get(&c, "parameters");
    for (i = 0; i < p->nparams; i++) {
      const Kv* kv = conf_get(&c, p->param[i].name);
      if (kv && kv->value[0]) p->param[i].value = strtof(kv->value, NULL);
    }
    if (list) {
      const char* a = list->value;
      while (*a) {
        const char* b = strchr(a, ';');
        char name[CRT_PRESET_NAME];
        if (!b) b = a + strlen(a);
        snprintf(name, sizeof(name), "%.*s", (int)(b - a), a);
        if (name[0] && param_index(p, name) < 0) note(p, "the preset sets %s, which no pass declares", name);
        a = *b ? b + 1 : b;
      }
    }
  }
  free(c.kv);
  return p;
fail:
  free(c.kv);
  CrtPresetFree(p);
  return NULL;
}

void CrtPresetFree(CrtPreset* p)
{
  int i;
  if (!p) return;
  for (i = 0; i < CRT_PRESET_MAX_PASSES; i++) {
    free(p->pass[i].vs);
    free(p->pass[i].fs);
    free(p->pass[i].ext);
  }
  free(p);
}

char* CrtPresetPrefix(const CrtPresetPass* ps, int es, int implicit)
{
  Buf b = { 0 };
  if (!es) buf_str(&b, "#version 330\n");
  else if (implicit) buf_str(&b, "#version 310 es\n#extension GL_EXT_shader_implicit_conversions : enable\n");
  else buf_str(&b, "#version 300 es\n");
  if (ps && ps->ext) buf_str(&b, ps->ext);
  /* as crt_gl.c's crt_version for the built-in CRT shaders */
  if (es) buf_str(&b, "precision highp float;\nprecision highp int;\nprecision highp sampler2D;\n");
  return buf_take(&b);
}

static int axis_size(int type, float scale, int in, int vp)
{
  float v;
  int r;
  switch (type) {
  case CRT_SCALE_VIEWPORT: v = vp * scale; break;
  case CRT_SCALE_ABSOLUTE: v = scale; break;
  case CRT_SCALE_SOURCE: v = in * scale; break;
  default: v = (float)in; break;   /* not set: as large as its input */
  }
  r = (int)(v + 0.5f);
  if (r < 1) r = 1;
  if (r > 4096) r = 4096;
  return r;
}

void CrtPresetPassSize(const CrtPreset* p, int i, int in_w, int in_h, int vp_w, int vp_h, int* out_w, int* out_h)
{
  const CrtPresetPass* ps = &p->pass[i];
  if (i >= p->npasses - 1) {
    *out_w = vp_w;
    *out_h = vp_h;
    return;
  }
  *out_w = axis_size(ps->scale_type_x, ps->scale_x, in_w, vp_w);
  *out_h = axis_size(ps->scale_type_y, ps->scale_y, in_h, vp_h);
}

/* name is prefix, a number, then suffix exactly */
static int numbered(const char* name, const char* prefix, const char* suffix, int* n)
{
  const size_t pl = strlen(prefix);
  const char* d;
  const char* e;
  if (strncmp(name, prefix, pl)) return 0;
  d = name + pl;
  e = d;
  while (isdigit((unsigned char)*e)) e++;
  if (e == d || strcmp(e, suffix)) return 0;
  *n = atoi(d);
  return 1;
}

int CrtPresetUniform(const CrtPreset* p, int pass, const char* full, int sampler, int* index)
{
  char name[CRT_PRESET_NAME];
  const char* br = strchr(full, '[');
  int n, j;
  const int last = p->npasses - 1;
  snprintf(name, sizeof(name), "%.*s", br ? (int)(br - full) : (int)strlen(full), full);
  *index = 0;
  if (sampler) {
    if (!strcmp(name, "Source") || !strcmp(name, "Texture")) return CRT_U_TEX_SOURCE;
    if (!strcmp(name, "Original") || !strcmp(name, "OrigTexture") || !strcmp(name, "OriginalHistory0"))
      return CRT_U_TEX_ORIGINAL;
    if (numbered(name, "PassOutput", "", &n)) {
      if (n >= pass) return CRT_U_UNSUPPORTED;
      *index = n;
      return CRT_U_TEX_PASS;
    }
    if (numbered(name, "PassFeedback", "", &n)) {
      if (n >= last) return CRT_U_UNSUPPORTED;
      *index = n;
      return CRT_U_TEX_FEEDBACK;
    }
    if (numbered(name, "PassPrev", "Texture", &n)) {
      if (pass - n == -1) return CRT_U_TEX_ORIGINAL;
      if (n < 1 || pass - n < 0) return CRT_U_UNSUPPORTED;
      *index = pass - n;
      return CRT_U_TEX_PASS;
    }
    if (numbered(name, "Pass", "Texture", &n)) {
      if (n < 1 || n - 1 >= pass) return CRT_U_UNSUPPORTED;
      *index = n - 1;
      return CRT_U_TEX_PASS;
    }
    for (j = 0; j < p->npasses; j++) {
      const char* a = p->pass[j].alias;
      const size_t al = strlen(a);
      if (!al) continue;
      if (!strcmp(name, a)) {
        if (j >= pass) return CRT_U_UNSUPPORTED;
        *index = j;
        return CRT_U_TEX_PASS;
      }
      if (!strncmp(name, a, al) && !strcmp(name + al, "Feedback")) {
        if (j >= last) return CRT_U_UNSUPPORTED;
        *index = j;
        return CRT_U_TEX_FEEDBACK;
      }
    }
    /* OriginalHistoryN, PrevTexture, PrevNTexture (frame history) and any
       other texture (a LUT) */
    return CRT_U_UNSUPPORTED;
  }
  if (!strcmp(name, "MVP") || !strcmp(name, "MVPMatrix")) return CRT_U_MVP;
  if (!strcmp(name, "SourceSize") || !strcmp(name, "TextureSize") || !strcmp(name, "InputSize")) return CRT_U_SIZE_SOURCE;
  if (!strcmp(name, "OriginalSize") || !strcmp(name, "OrigTextureSize") || !strcmp(name, "OrigInputSize") ||
      !strcmp(name, "OriginalHistorySize0"))
    return CRT_U_SIZE_ORIGINAL;
  if (!strcmp(name, "OutputSize")) return CRT_U_SIZE_OUTPUT;
  if (!strcmp(name, "FinalViewportSize")) return CRT_U_SIZE_FINAL;
  if (!strcmp(name, "FrameCount")) return CRT_U_FRAMECOUNT;
  if (!strcmp(name, "FrameDirection")) return CRT_U_FRAMEDIRECTION;
  if (numbered(name, "PassOutputSize", "", &n) && n < pass) { *index = n; return CRT_U_SIZE_PASS; }
  if (numbered(name, "PassFeedbackSize", "", &n) && n < last) { *index = n; return CRT_U_SIZE_FEEDBACK; }
  if (numbered(name, "PassPrev", "TextureSize", &n) || numbered(name, "PassPrev", "InputSize", &n)) {
    if (pass - n == -1) return CRT_U_SIZE_ORIGINAL;
    if (n >= 1 && pass - n >= 0) { *index = pass - n; return CRT_U_SIZE_PASS; }
    return CRT_U_UNKNOWN;
  }
  if ((numbered(name, "Pass", "TextureSize", &n) || numbered(name, "Pass", "InputSize", &n)) && n >= 1 && n - 1 < pass) {
    *index = n - 1;
    return CRT_U_SIZE_PASS;
  }
  for (j = 0; j < p->npasses; j++) {
    const char* a = p->pass[j].alias;
    const size_t al = strlen(a);
    if (!al || strncmp(name, a, al)) continue;
    if (!strcmp(name + al, "Size") && j < pass) { *index = j; return CRT_U_SIZE_PASS; }
    if (!strcmp(name + al, "FeedbackSize") && j < last) { *index = j; return CRT_U_SIZE_FEEDBACK; }
  }
  if ((j = param_index(p, name)) >= 0) { *index = j; return CRT_U_PARAM; }
  return CRT_U_UNKNOWN;
}
'''

CUSTOM_GL = r'''
/* ------------------------------------------------------------------------
 * Thimsy (patch 0010): the custom shader (AA_CRT_CUSTOM). A RetroArch shader
 * or preset read from the file the app's "Custom shader file" setting names
 * (crt_preset.c), drawn with the steps above: the frame copied top line
 * first (the whole frame, interlaced or not, as RetroArch hands a core's
 * frame to a shader), then each pass into the next one's input and the last
 * into the picture's place (crt_layout.c: 4:3, as large as fits, centred, or
 * at the top where the normal output is). Its uniforms and textures are
 * found by name once when it is built (CrtPresetUniform); a frame only sets
 * them. The file is read on the render thread when the setting changed;
 * anything it needs that this app does not give is refused there with the
 * reason in the log ("Thimsy: custom shader ..."), and the frame goes out as
 * the plain picture, as for a CRT shader that does not build.
 * ------------------------------------------------------------------------ */

int yprintf(const char* fmt, ...);

#define CRT_CUSTOM_MAX_UNI 256
#define CRT_CUSTOM_MAX_UNITS 16

typedef struct { GLint loc; GLenum type; int kind, index, unit; } CrtCustomUni;

typedef struct {
  GLuint prog;
  GLint pos_at, tex_at, col_at;
  GLuint tex[2], fbo[2];   /* the output, and last frame's when a pass reads it (feedback) */
  int w, h, feedback, nuni, units;
  CrtCustomUni uni[CRT_CUSTOM_MAX_UNI];
} CrtCustomStage;

static pthread_mutex_t crt_custom_mtx = PTHREAD_MUTEX_INITIALIZER;
static char crt_custom_path[CRT_PRESET_PATH];      /* the setting, under crt_custom_mtx */
static int crt_custom_too_long;                    /* the setting did not fit, under crt_custom_mtx */
static volatile unsigned int crt_custom_gen = 1;   /* bumped each time the app sends the setting */
static volatile unsigned int crt_custom_loaded;    /* the gen built in this context; 0: none */
static volatile int crt_custom_built;              /* 1 built, -1 refused (render thread) */
static CrtPreset* crt_custom_preset;
static CrtCustomStage crt_cstage[CRT_PRESET_MAX_PASSES];
static GLuint crt_csrc_tex, crt_csrc_fbo;
static GLint crt_ccut_img = -1, crt_ccut_cut = -1;   /* the copy pass's uniforms, found at build */
static int crt_csrc_w, crt_csrc_h, crt_cflip;
static int crt_custom_implicit;                    /* GL_EXT_shader_implicit_conversions (at build) */
static unsigned int crt_cframes;

void YglCrtSetCustomPath(const char* path)
{
  size_t n;
  if (!path) path = "";
  n = strlen(path);
  pthread_mutex_lock(&crt_custom_mtx);
  /* read and built again every time the app sends it (a game starts, its
     settings close), so a file edited or replaced under the same name is
     picked up; a frame is only spent on it the next time the custom filter
     draws */
  crt_custom_too_long = n >= sizeof(crt_custom_path);
  snprintf(crt_custom_path, sizeof(crt_custom_path), "%s", crt_custom_too_long ? "" : path);
  crt_custom_gen++;
  pthread_mutex_unlock(&crt_custom_mtx);
}

/* whether the GPU lets int values mix with float ones (GL_EXT_shader_implicit_conversions,
   OpenGL ES 3.1), as the Vulkan GLSL slang shaders are written in does */
static int crt_custom_has_implicit(void)
{
#if defined(_OGLES3_)
  GLint n = 0, i;
  glGetIntegerv(GL_NUM_EXTENSIONS, &n);
  for (i = 0; i < n; i++) {
    const char* e = (const char*)glGetStringi(GL_EXTENSIONS, (GLuint)i);
    if (e && !strcmp(e, "GL_EXT_shader_implicit_conversions")) return 1;
  }
  return 0;
#else
  return 1;   /* desktop GLSL 3.30 converts int to float itself */
#endif
}

static int crt_custom_unavailable(void)
{
  return crt_custom_built < 0 && crt_custom_loaded == crt_custom_gen;
}

static void crt_custom_free_gl(void)
{
  int i, k;
  for (i = 0; i < CRT_PRESET_MAX_PASSES; i++) {
    CrtCustomStage* s = &crt_cstage[i];
    if (s->prog) glDeleteProgram(s->prog);
    for (k = 0; k < 2; k++) {
      if (s->tex[k]) glDeleteTextures(1, &s->tex[k]);
      if (s->fbo[k]) glDeleteFramebuffers(1, &s->fbo[k]);
    }
  }
  memset(crt_cstage, 0, sizeof(crt_cstage));
  if (crt_csrc_tex) glDeleteTextures(1, &crt_csrc_tex);
  if (crt_csrc_fbo) glDeleteFramebuffers(1, &crt_csrc_fbo);
  crt_csrc_tex = 0;
  crt_csrc_fbo = 0;
  crt_csrc_w = crt_csrc_h = 0;
}

/* GL names forgotten (crt_reset_state): read and build again when next used */
static void crt_custom_forget(void)
{
  memset(crt_cstage, 0, sizeof(crt_cstage));
  crt_csrc_tex = 0;
  crt_csrc_fbo = 0;
  crt_ccut_img = crt_ccut_cut = -1;
  crt_csrc_w = crt_csrc_h = 0;
  crt_cflip = 0;
  crt_cframes = 0;
  CrtPresetFree(crt_custom_preset);
  crt_custom_preset = NULL;
  crt_custom_built = 0;
  crt_custom_loaded = 0;
}

static GLuint crt_custom_shader(GLenum kind, const char* prefix, const char* body, int pass)
{
  const GLchar* src[2] = { prefix, body };
  GLint ok = GL_FALSE;
  GLuint s = glCreateShader(kind);
  glShaderSource(s, 2, src, NULL);
  glCompileShader(s);
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    char log[1024];
    log[0] = 0;
    glGetShaderInfoLog(s, sizeof(log), NULL, log);
    yprintf("Thimsy: custom shader: pass %d %s shader does not compile: %s%s", pass,
            kind == GL_VERTEX_SHADER ? "vertex" : "fragment", log,
            crt_custom_implicit ? "" : " (this GPU has no GL_EXT_shader_implicit_conversions, so a slang shader "
                                       "that mixes int and float values does not compile)");
    glDeleteShader(s);
    return 0;
  }
  return s;
}

static GLuint crt_custom_program(const CrtPresetPass* ps, int pass)
{
  GLint ok = GL_FALSE;
#if defined(_OGLES3_)
  char* prefix = CrtPresetPrefix(ps, 1, crt_custom_implicit);
#else
  char* prefix = CrtPresetPrefix(ps, 0, 1);
#endif
  GLuint vs = prefix ? crt_custom_shader(GL_VERTEX_SHADER, prefix, ps->vs, pass) : 0;
  GLuint fs = vs ? crt_custom_shader(GL_FRAGMENT_SHADER, prefix, ps->fs, pass) : 0;
  GLuint p;
  free(prefix);
  if (!vs || !fs) {
    if (vs) glDeleteShader(vs);
    return 0;
  }
  p = glCreateProgram();
  glAttachShader(p, vs);
  glAttachShader(p, fs);
  glLinkProgram(p);
  glDeleteShader(vs);
  glDeleteShader(fs);
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (ok != GL_TRUE) {
    char log[1024];
    log[0] = 0;
    glGetProgramInfoLog(p, sizeof(log), NULL, log);
    yprintf("Thimsy: custom shader: pass %d does not link: %s", pass, log);
    glDeleteProgram(p);
    return 0;
  }
  return p;
}

/* on the render thread: read the file the setting names and build it */
static void crt_custom_load(void)
{
  char path[CRT_PRESET_PATH];
  char err[512];
  CrtPreset* p;
  unsigned int gen;
  int i, n, too_long;
  pthread_mutex_lock(&crt_custom_mtx);
  snprintf(path, sizeof(path), "%s", crt_custom_path);
  too_long = crt_custom_too_long;
  gen = crt_custom_gen;
  pthread_mutex_unlock(&crt_custom_mtx);

  /* a change of the setting while this runs is read at the next frame */
  crt_custom_loaded = gen;
  crt_custom_built = 0;
  crt_custom_free_gl();
  CrtPresetFree(crt_custom_preset);
  crt_custom_preset = NULL;
  crt_cflip = 0;
  crt_cframes = 0;

  if (too_long) {
    yprintf("Thimsy: custom shader refused: the path is too long (%d characters or more); the plain picture is shown",
            CRT_PRESET_PATH);
    crt_custom_built = -1;
    return;
  }
  if (!path[0]) {
    yprintf("Thimsy: custom shader: no file chosen (Settings > Custom shader file); the plain picture is shown");
    crt_custom_built = -1;
    return;
  }
  p = CrtPresetLoad(path, err, sizeof(err));
  if (!p) {
    yprintf("Thimsy: custom shader %s refused: %s; the plain picture is shown", path, err);
    crt_custom_built = -1;
    return;
  }
  crt_custom_preset = p;
  if (p->notes[0]) yprintf("Thimsy: custom shader %s: %s", path, p->notes);
  if (!crt_cut_prog) {
    if (!(crt_cut_prog = crt_program(crt_cut_vs, crt_cut_fs))) {
      yprintf("Thimsy: custom shader: the copy pass does not build; the plain picture is shown");
      crt_custom_built = -1;
      return;
    }
    crt_cut_pos_at = glGetAttribLocation(crt_cut_prog, "a_pos");
  }
  /* found once here, not every frame */
  crt_ccut_img = glGetUniformLocation(crt_cut_prog, "u_img");
  crt_ccut_cut = glGetUniformLocation(crt_cut_prog, "u_cut");
  crt_custom_implicit = crt_custom_has_implicit();
  n = p->npasses;
  for (i = 0; i < n; i++) {
    CrtCustomStage* s = &crt_cstage[i];
    GLint count = 0, k;
    if (!(s->prog = crt_custom_program(&p->pass[i], i))) {
      yprintf("Thimsy: custom shader %s refused: pass %d (%s) does not build; the plain picture is shown",
              path, i, p->pass[i].path);
      goto fail;
    }
    s->pos_at = glGetAttribLocation(s->prog, p->pass[i].slang ? "Position" : "VertexCoord");
    s->tex_at = glGetAttribLocation(s->prog, "TexCoord");
    s->col_at = glGetAttribLocation(s->prog, "Color");
    if (s->col_at < 0) s->col_at = glGetAttribLocation(s->prog, "COLOR");
    glUseProgram(s->prog);
    glGetProgramiv(s->prog, GL_ACTIVE_UNIFORMS, &count);
    for (k = 0; k < count; k++) {
      char name[128];
      GLint size = 0;
      GLenum type = 0;
      GLint loc;
      int kind, index = 0;
      name[0] = 0;
      glGetActiveUniform(s->prog, (GLuint)k, sizeof(name), NULL, &size, &type, name);
      if ((loc = glGetUniformLocation(s->prog, name)) < 0) continue;
      kind = CrtPresetUniform(p, i, name, type == GL_SAMPLER_2D, &index);
      /* any other kind of texture (3D, cube, array, shadow, integer) */
      if (type == GL_SAMPLER_3D || type == GL_SAMPLER_CUBE || type == GL_SAMPLER_2D_ARRAY ||
          type == GL_SAMPLER_2D_SHADOW || type == GL_INT_SAMPLER_2D || type == GL_UNSIGNED_INT_SAMPLER_2D)
        kind = CRT_U_UNSUPPORTED;
      if (kind == CRT_U_UNSUPPORTED) {
        yprintf("Thimsy: custom shader %s refused: pass %d reads the texture %s, which this app does not give "
                "(frame history, LUT textures and later passes are not supported); the plain picture is shown",
                path, i, name);
        goto fail;
      }
      if (kind == CRT_U_UNKNOWN) {
        yprintf("Thimsy: custom shader: pass %d's uniform %s is not a value RetroArch gives; it stays 0", i, name);
        continue;
      }
      if (kind == CRT_U_TEX_FEEDBACK) crt_cstage[index].feedback = 1;
      if (s->nuni >= CRT_CUSTOM_MAX_UNI) {
        yprintf("Thimsy: custom shader %s refused: pass %d has more than %d uniforms", path, i, CRT_CUSTOM_MAX_UNI);
        goto fail;
      }
      s->uni[s->nuni].loc = loc;
      s->uni[s->nuni].type = type;
      s->uni[s->nuni].kind = kind;
      s->uni[s->nuni].index = index;
      s->uni[s->nuni].unit = -1;
      if (type == GL_SAMPLER_2D) {
        if (s->units >= CRT_CUSTOM_MAX_UNITS) {
          yprintf("Thimsy: custom shader %s refused: pass %d reads more than %d textures", path, i, CRT_CUSTOM_MAX_UNITS);
          goto fail;
        }
        s->uni[s->nuni].unit = s->units;
        glUniform1i(loc, s->units);
        s->units++;
      }
      s->nuni++;
    }
#if !defined(_OGLES3_)
    if (p->pass[i].srgb_fb && i < n - 1) {
      yprintf("Thimsy: custom shader %s refused: pass %d wants an sRGB framebuffer (OpenGL ES only)", path, i);
      goto fail;
    }
#endif
  }
  glUseProgram(0);
  crt_custom_built = 1;
  yprintf("Thimsy: custom shader %s: %d pass%s built (int/float mixing %s)", path, n, n == 1 ? "" : "es",
          crt_custom_implicit ? "on: GL_EXT_shader_implicit_conversions" : "off");
  return;
fail:
  glUseProgram(0);
  crt_custom_free_gl();
  crt_custom_built = -1;
}

static void crt_custom_size(const CrtCustomUni* u, int w, int h)
{
  if (u->type == GL_FLOAT_VEC4) glUniform4f(u->loc, (float)w, (float)h, 1.0f / w, 1.0f / h);
  else if (u->type == GL_FLOAT_VEC2) glUniform2f(u->loc, (float)w, (float)h);
}

static void crt_custom_number(const CrtCustomUni* u, float v)
{
  if (u->type == GL_FLOAT) glUniform1f(u->loc, v);
  else if (u->type == GL_INT) glUniform1i(u->loc, (GLint)v);
  else if (u->type == GL_UNSIGNED_INT) glUniform1ui(u->loc, (GLuint)(v < 0.0f ? 0.0f : v));
  else if (u->type == GL_BOOL) glUniform1i(u->loc, v != 0.0f);
}

static void crt_custom_bind(int unit, GLuint tex, int linear, int wrap)
{
  const GLint mode = wrap == CRT_WRAP_REPEAT ? GL_REPEAT : wrap == CRT_WRAP_MIRRORED ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE;
  glActiveTexture(GL_TEXTURE0 + unit);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, mode);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, mode);
}

/* a pass's render target(s); 0 when they cannot be made */
static int crt_custom_targets(CrtCustomStage* s, const CrtPresetPass* ps, int w, int h)
{
  int k;
  for (k = 0; k < (s->feedback ? 2 : 1); k++) {
#if defined(_OGLES3_)
    if (ps->srgb_fb) {
      if (!crt_target(&s->tex[k], &s->fbo[k], GL_SRGB8_ALPHA8, GL_UNSIGNED_BYTE, w, h)) return 0;
      continue;
    }
#endif
    if (ps->float_fb) {
      /* a pass that asks for a float framebuffer: half float, as the CRT
         modes' passes (refused where that cannot be rendered to) */
      crt_inner_target(&s->tex[k], &s->fbo[k], w, h);
      if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return 0;
      if (crt_inner_internal == GL_RGBA8) return 0;
    } else if (!crt_target(&s->tex[k], &s->fbo[k], GL_RGBA8, GL_UNSIGNED_BYTE, w, h)) {
      /* any other pass: RGBA8, as in RetroArch (half the memory traffic) */
      return 0;
    }
  }
  s->w = w;
  s->h = h;
  return 1;
}

static int crt_custom_present(GLuint src_tex, int src_w, int src_h, int rotate, GLuint target_fbo,
                              int win_x, int win_y, int win_w, int win_h, int top)
{
  static const GLfloat quad_inner[] = { -1, -1, 0, 1, 0, 0,   1, -1, 0, 1, 1, 0,
                                        -1,  1, 0, 1, 0, 1,   1,  1, 0, 1, 1, 1 };
  static const GLfloat quad_last[]  = { -1,  1, 0, 1, 0, 0,   1,  1, 0, 1, 1, 0,
                                        -1, -1, 0, 1, 0, 1,   1, -1, 0, 1, 1, 1 };
  static const GLfloat quad_last_rot[] = { -1, -1, 0, 1, 0, 0,  -1,  1, 0, 1, 1, 0,
                                            1, -1, 0, 1, 0, 1,   1,  1, 0, 1, 1, 1 };
  static const GLfloat tri_full[] = { -1, -1, 3, -1, -1, 3 };
  static const GLfloat identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
  const CrtPreset* p;
  CrtLayout l;
  int sizes[CRT_PRESET_MAX_PASSES][2];
  int n, i, k, in_w, in_h, maxunit = 1;
  GLuint in;
  GLint cut[4];

  if (crt_custom_loaded != crt_custom_gen) crt_custom_load();
  if (crt_custom_built <= 0 || !crt_custom_preset) return -1;
  if (src_w <= 0 || src_h <= 0 || win_w <= 0 || win_h <= 0) return -1;
  p = crt_custom_preset;
  n = p->npasses;

  /* the picture's place, as the CRT modes have it (the whole frame is one
     field here: no odd-field shift) */
  if (rotate) CrtLayoutCompute(src_h, win_h, win_w, 0, &l);
  else CrtLayoutCompute(src_h, win_w, win_h, 0, &l);
  if (top) {
    if (rotate) CrtLayoutAlignTop(&l, win_h, win_w, 1);
    else CrtLayoutAlignTop(&l, win_w, win_h, 0);
  }
  l.field_shift = 0;

  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_SCISSOR_TEST);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  for (k = 0; k < 4; k++) glDisableVertexAttribArray(k);

  /* the sizes, and the targets made again where they changed */
  in_w = src_w;
  in_h = src_h;
  for (i = 0; i < n; i++) {
    CrtPresetPassSize(p, i, in_w, in_h, l.w, l.h, &sizes[i][0], &sizes[i][1]);
    if (i < n - 1 && (crt_cstage[i].w != sizes[i][0] || crt_cstage[i].h != sizes[i][1] || !crt_cstage[i].tex[0])) {
      if (!crt_custom_targets(&crt_cstage[i], &p->pass[i], sizes[i][0], sizes[i][1])) {
        yprintf("Thimsy: custom shader: pass %d's %dx%d target cannot be made%s; the plain picture is shown", i,
                sizes[i][0], sizes[i][1], p->pass[i].float_fb ? " (a float framebuffer, which this GPU cannot render to)" : "");
        crt_custom_free_gl();
        crt_custom_built = -1;
        glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
        glEnable(GL_BLEND);
        return -1;
      }
    }
    in_w = sizes[i][0];
    in_h = sizes[i][1];
  }

  /* 1. the whole frame, top line first */
  if (crt_csrc_w != src_w || crt_csrc_h != src_h || !crt_csrc_tex) {
    crt_target(&crt_csrc_tex, &crt_csrc_fbo, GL_RGBA8, GL_UNSIGNED_BYTE, src_w, src_h);
    crt_csrc_w = src_w;
    crt_csrc_h = src_h;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, crt_csrc_fbo);
  glViewport(0, 0, src_w, src_h);
  glUseProgram(crt_cut_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, src_tex);
  glUniform1i(crt_ccut_img, 0);
  cut[0] = src_h - 1;
  cut[1] = 1;
  cut[2] = 0;
  cut[3] = 0;
  glUniform4iv(crt_ccut_cut, 1, cut);
  glEnableVertexAttribArray(crt_cut_pos_at);
  glVertexAttribPointer(crt_cut_pos_at, 2, GL_FLOAT, GL_FALSE, 0, tri_full);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glDisableVertexAttribArray(crt_cut_pos_at);

  /* 2. the passes */
  in = crt_csrc_tex;
  in_w = src_w;
  in_h = src_h;
  for (i = 0; i < n; i++) {
    CrtCustomStage* s = &crt_cstage[i];
    const CrtPresetPass* ps = &p->pass[i];
    const GLfloat* quad = (i == n - 1) ? (rotate ? quad_last_rot : quad_last) : quad_inner;
    const int now = s->feedback ? crt_cflip : 0;
    const unsigned int frame = ps->frame_count_mod ? crt_cframes % (unsigned int)ps->frame_count_mod : crt_cframes;
    if (i < n - 1) {
      glBindFramebuffer(GL_FRAMEBUFFER, s->fbo[now]);
      glViewport(0, 0, sizes[i][0], sizes[i][1]);
    } else {
      glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
      glViewport(win_x, win_y, win_w, win_h);
      glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT);
      if (rotate) glViewport(win_x + l.y, win_y + l.x, l.h, l.w);
      else glViewport(win_x + l.x, win_y + l.y, l.w, l.h);
    }
    glUseProgram(s->prog);
    for (k = 0; k < s->nuni; k++) {
      const CrtCustomUni* u = &s->uni[k];
      const int j = u->index;
      switch (u->kind) {
      case CRT_U_MVP: glUniformMatrix4fv(u->loc, 1, GL_FALSE, identity); break;
      case CRT_U_SIZE_SOURCE: crt_custom_size(u, in_w, in_h); break;
      case CRT_U_SIZE_ORIGINAL: crt_custom_size(u, src_w, src_h); break;
      case CRT_U_SIZE_OUTPUT: crt_custom_size(u, sizes[i][0], sizes[i][1]); break;
      case CRT_U_SIZE_FINAL: crt_custom_size(u, l.w, l.h); break;
      case CRT_U_SIZE_PASS:
      case CRT_U_SIZE_FEEDBACK: crt_custom_size(u, sizes[j][0], sizes[j][1]); break;
      case CRT_U_FRAMECOUNT: crt_custom_number(u, (float)frame); break;
      case CRT_U_FRAMEDIRECTION: crt_custom_number(u, 1.0f); break;
      case CRT_U_PARAM: crt_custom_number(u, p->param[j].value); break;
      /* a texture is read with the filter and wrap of the pass that takes
         it as its input, as RetroArch does */
      case CRT_U_TEX_SOURCE: crt_custom_bind(u->unit, in, ps->filter, ps->wrap); break;
      case CRT_U_TEX_ORIGINAL: crt_custom_bind(u->unit, crt_csrc_tex, p->pass[0].filter, p->pass[0].wrap); break;
      case CRT_U_TEX_PASS:
        crt_custom_bind(u->unit, crt_cstage[j].tex[crt_cstage[j].feedback ? crt_cflip : 0],
                        p->pass[j + 1].filter, p->pass[j + 1].wrap);
        break;
      case CRT_U_TEX_FEEDBACK:
        crt_custom_bind(u->unit, crt_cstage[j].tex[crt_cflip ^ 1], p->pass[j + 1].filter, p->pass[j + 1].wrap);
        break;
      default: break;
      }
      if (u->unit + 1 > maxunit) maxunit = u->unit + 1;
    }
    if (s->pos_at >= 0) {
      glEnableVertexAttribArray(s->pos_at);
      glVertexAttribPointer(s->pos_at, 4, GL_FLOAT, GL_FALSE, 6 * sizeof(GLfloat), quad);
    }
    if (s->tex_at >= 0) {
      glEnableVertexAttribArray(s->tex_at);
      glVertexAttribPointer(s->tex_at, 2, GL_FLOAT, GL_FALSE, 6 * sizeof(GLfloat), quad + 4);
    }
    if (s->col_at >= 0) {
      glDisableVertexAttribArray(s->col_at);
      glVertexAttrib4f(s->col_at, 1.0f, 1.0f, 1.0f, 1.0f);
    }
    /* the window keeps the alpha of 1 it was cleared to */
    if (i == n - 1) glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (i == n - 1) glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (s->pos_at >= 0) glDisableVertexAttribArray(s->pos_at);
    if (s->tex_at >= 0) glDisableVertexAttribArray(s->tex_at);
    if (i < n - 1) {
      in = s->tex[now];
      in_w = sizes[i][0];
      in_h = sizes[i][1];
    }
  }
  for (k = maxunit - 1; k >= 0; k--) {
    glActiveTexture(GL_TEXTURE0 + k);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
  glUseProgram(0);
  glEnable(GL_BLEND);
  crt_cflip ^= 1;
  crt_cframes++;
  return 0;
}
'''

SHADER_PREF_KT = r'''/*
    Copyright 2026 Thimsy OS

    This file is part of YabaSanshiro (Thimsy's build, patch 0010).

    YabaSanshiro is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    YabaSanshiro is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with YabaSanshiro; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
*/

package org.uoyabause.android

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.util.AttributeSet
import androidx.preference.ListPreference
import org.devmiyax.yabasanshiro.R
import java.io.File
import kotlin.concurrent.thread

/**
 * Thimsy: the file of the Filter setting's "Custom shader" (pref_custom_shader),
 * a RetroArch shader (.glsl, .slang) or preset (.glslp, .slangp) stored as its
 * path, globally and per game like pref_filter (IN_GAME_PREFS). The list shows
 * the files under [FOLDER], Thimsy's Global Shaders folder (the one Nano's
 * Global Shaders reads), presets first, at most [MAX_FILES] of them, and the
 * current choice even when it is elsewhere or gone. The folder is read off the
 * main thread (a full slang-shaders copy has thousands of files) when the
 * screen opens and again after each opening of the list, so files copied in
 * meanwhile show up the next time. The native core reads the file when the
 * setting is applied (YabauseRunnable.setCustomShader, crt/crt_preset.c).
 */
class ThimsyShaderPreference
    @JvmOverloads
    constructor(
        context: Context,
        attrs: AttributeSet? = null,
    ) : ListPreference(context, attrs) {
        companion object {
            const val KEY = "pref_custom_shader"
            const val FOLDER = "/storage/emulated/0/GammaShader"
            private val EXTENSIONS = setOf("glslp", "slangp", "glsl", "slang")
            private const val MAX_DEPTH = 6
            private const val MAX_FILES = 2000

            /**
             * The shader files under [root] (paths relative to it), presets first, then by name;
             * the first [MAX_FILES] in that order. Slow on a big folder: not on the main thread.
             */
            fun list(root: File): List<String> {
                if (!root.isDirectory) return emptyList()
                return root
                    .walkTopDown()
                    .maxDepth(MAX_DEPTH)
                    .onEnter { !it.name.startsWith(".") || it == root }
                    .filter { it.isFile && it.extension.lowercase() in EXTENSIONS }
                    .map { it.relativeTo(root).path }
                    .sortedWith(compareBy<String>({ !it.endsWith("p", ignoreCase = true) }, { it.lowercase() }))
                    .take(MAX_FILES)
                    .toList()
            }

            /** [path] as the list shows it: relative to [FOLDER] when it is in there. */
            fun label(path: String): String =
                if (path.startsWith("$FOLDER/")) path.substring(FOLDER.length + 1) else path
        }

        // The last list read from the folder (main thread only), and whether a read is running.
        private var found: List<String> = emptyList()
        private var scanning = false

        private fun refresh() {
            val root = File(FOLDER)
            val labels = mutableListOf<CharSequence>(context.getString(R.string.thimsy_custom_shader_none))
            val values = mutableListOf<CharSequence>("")
            for (rel in found) {
                labels.add(rel)
                values.add(File(root, rel).path)
            }
            val current = value.orEmpty()
            if (current.isNotEmpty() && current !in values) {
                labels.add(context.getString(R.string.thimsy_custom_shader_missing, label(current)))
                values.add(current)
            }
            entries = labels.toTypedArray()
            entryValues = values.toTypedArray()
        }

        // Reads the folder on a background thread, then updates the list on the main thread.
        private fun scan() {
            if (scanning) return
            scanning = true
            thread(name = "ThimsyShaderList", isDaemon = true) {
                val files = runCatching { list(File(FOLDER)) }.getOrDefault(emptyList())
                Handler(Looper.getMainLooper()).post {
                    scanning = false
                    found = files
                    refresh()
                }
            }
        }

        override fun onAttached() {
            super.onAttached()
            refresh()
            scan()
        }

        override fun onClick() {
            refresh()
            super.onClick()
            // Files copied in since are listed the next time.
            scan()
        }

        override fun getSummary(): CharSequence {
            val current = value.orEmpty()
            if (current.isEmpty()) return context.getString(R.string.thimsy_custom_shader_summary_none, FOLDER)
            return if (File(current).isFile) {
                label(current)
            } else {
                context.getString(R.string.thimsy_custom_shader_missing, label(current))
            }
        }
    }
'''


KT = "android/app/src/main/java/org/uoyabause/android/"
RES = "android/app/src/main/res/"
NEW = {"crt/crt_preset.h": None, "crt/crt_preset.c": None, KT + "ThimsyShaderPreference.kt": None}

# --- crt_gl.c: the custom filter on the CRT modes' machinery ------------------------------------
g = Source("crt/crt_gl.c")
assert "AA_CRT_CUSTOM" not in g.data, "crt_gl.c: already patched"
for rel in NEW:
    assert not os.path.exists(os.path.join(src, rel)), rel + ": already there (already patched?)"
g.once(lines('#include "crt_shaders.h"'),
       lines('#include "crt_shaders.h"',
             "/* Thimsy (0010): the custom shader, at the end of this file */",
             "#include <pthread.h>",
             "#include <stdlib.h>",
             '#include "crt_preset.h"',
             "static void crt_custom_forget(void);",
             "static void crt_custom_free_gl(void);",
             "static int crt_custom_unavailable(void);",
             "static int crt_custom_present(GLuint src_tex, int src_w, int src_h, int rotate, GLuint target_fbo,",
             "                              int win_x, int win_y, int win_w, int win_h, int top);"))
g.once(lines("  crt_inner_type = GL_HALF_FLOAT;", "}"),
       lines("  crt_inner_type = GL_HALF_FLOAT;", "  crt_custom_forget();", "}"))
g.once(lines("  if (crt_src_fbo) glDeleteFramebuffers(1, &crt_src_fbo);", "  crt_reset_state();"),
       lines("  if (crt_src_fbo) glDeleteFramebuffers(1, &crt_src_fbo);", "  crt_custom_free_gl();",
             "  crt_reset_state();"))
g.once(lines("int YglCrtUnavailable(int filter)", "{", "  const int shader = filter - AA_CRT_HYLLIAN;"),
       lines("int YglCrtUnavailable(int filter)", "{", "  const int shader = filter - AA_CRT_HYLLIAN;",
             "  if (filter == AA_CRT_CUSTOM) return crt_custom_unavailable();"))
g.once(lines("  if (shader < 0 || shader >= CRT_SHADERS || src_w <= 0 || src_h <= 0 || win_w <= 0 || win_h <= 0)",
             "    return -1;"),
       lines("  if (filter == AA_CRT_CUSTOM)",
             "    return crt_custom_present(src_tex, src_w, src_h, rotate, target_fbo, win_x, win_y, win_w, win_h, top);",
             "  if (shader < 0 || shader >= CRT_SHADERS || src_w <= 0 || src_h <= 0 || win_w <= 0 || win_h <= 0)",
             "    return -1;"))
assert g.data.endswith(NL)
g.data += crlf(CUSTOM_GL)

gh = Source("crt/crt_gl.h")
gh.once(lines("int YglCrtUnavailable(int filter);"),
        lines("int YglCrtUnavailable(int filter);",
              "",
              "/* Thimsy (0010): the file of the custom shader (AA_CRT_CUSTOM), from any",
              "   thread; the render thread reads it the next time it draws with it. */",
              "void YglCrtSetCustomPath(const char* path);"))

# --- ygl.h: the filter value, a CRT mode ------------------------------------------------------
y = Source("ygl.h")
y.once(lines("  AA_CRT_NEWPIXIE,", "} AAMODE;", "", "#define YGL_IS_CRT_MODE(m) ((m) >= AA_CRT_HYLLIAN && (m) <= AA_CRT_NEWPIXIE)"),
       lines("  AA_CRT_NEWPIXIE,",
             "  /* Thimsy (0010): a RetroArch shader or preset from a file (crt/crt_preset.c) */",
             "  AA_CRT_CUSTOM,",
             "} AAMODE;",
             "",
             "#define YGL_IS_CRT_MODE(m) ((m) >= AA_CRT_HYLLIAN && (m) <= AA_CRT_CUSTOM)"))

# --- the Vulkan core (not in Thimsy's build): the custom filter is unavailable there, so a stored 7
# gets the normal resolution and output instead of a native-resolution blit -----------------------
vk = Source("vulkan/CrtPresenter.cpp")
vk.once(lines("bool CrtPresenter::unavailable(int filter) const {", "  const int shader = filter - AA_CRT_HYLLIAN;"),
        lines("bool CrtPresenter::unavailable(int filter) const {", "  const int shader = filter - AA_CRT_HYLLIAN;",
              "  // Thimsy (0010): the custom shader (AA_CRT_CUSTOM) is drawn by the OpenGL core only",
              "  if (shader >= kShaders) return true;"))

cm = Source("CMakeLists.txt")
cm.once(lines("\tcrt/crt_layout.c )"), lines("\tcrt/crt_layout.c", "\tcrt/crt_preset.c )"))

# --- yui.cpp: the setting from Java -------------------------------------------------------------
yui = Source("android/jni/yui.cpp")
yui.once(lines("        SetVideoSetting(VDP_SETTING_FILTERMODE, g_VideoFilter);", "    }"),
         lines("        SetVideoSetting(VDP_SETTING_FILTERMODE, g_VideoFilter);",
               "    }",
               "",
               "    // Thimsy (0010): the custom shader's file (pref_custom_shader), set before the filter.",
               "    // UTF-8 bytes from Kotlin: GetStringUTFChars gives modified UTF-8, which differs for",
               "    // characters outside the BMP (an emoji in a folder name) and would not open.",
               "    extern \"C\" void YglCrtSetCustomPath(const char *path);",
               "    extern \"C\" JNIEXPORT void JNICALL",
               "    Java_org_uoyabause_android_YabauseRunnable_setCustomShaderPath(JNIEnv *env, jobject obj, jbyteArray path)",
               "    {",
               "        const jsize n = path ? env->GetArrayLength(path) : 0;",
               "        char *p = new char[n + 1];",
               "        if (n > 0) env->GetByteArrayRegion(path, 0, n, reinterpret_cast<jbyte *>(p));",
               "        p[n] = 0;",
               "        YglCrtSetCustomPath(p);",
               "        delete[] p;",
               "    }"))

# --- the app -------------------------------------------------------------------------------------
yr = Source(KT + "YabauseRunnable.kt")
yr.once(lines("        @JvmStatic", "        external fun setFilter(filter: Int)"),
        lines("        @JvmStatic",
              "        external fun setFilter(filter: Int)",
              "",
              "        // Thimsy (0010): the custom shader's file (ThimsyShaderPreference), before setFilter,",
              "        // as UTF-8 bytes (JNI strings are modified UTF-8).",
              "        @JvmStatic",
              "        fun setCustomShader(path: String) = setCustomShaderPath(path.toByteArray(Charsets.UTF_8))",
              "",
              "        @JvmStatic",
              "        external fun setCustomShaderPath(path: ByteArray)"))

k = Source(KT + "Yabause.kt")
k.once(lines("                    val filterSetting = gamePreference.getStringSafe(VideoFilter.KEY, VideoFilter.NONE).toInt()"),
       lines("                    // Thimsy (0010): the custom shader's file, before the filter that uses it.",
             "                    YabauseRunnable.setCustomShader(gamePreference.getStringSafe(ThimsyShaderPreference.KEY, \"\"))",
             "                    val filterSetting = gamePreference.getStringSafe(VideoFilter.KEY, VideoFilter.NONE).toInt()"))
k.once(lines("        YabauseRunnable.setFilter(ifilter)"),
       lines("        // Thimsy (0010): the custom shader's file (per game, seeded from the global one).",
             "        YabauseRunnable.setCustomShader(",
             "            gamePreference.getStringSafe(",
             "                ThimsyShaderPreference.KEY,",
             "                sharedPref.getStringSafe(ThimsyShaderPreference.KEY, \"\"),",
             "            ),",
             "        )",
             "        YabauseRunnable.setFilter(ifilter)"))

vf = Source(KT + "VideoFilter.kt")
vf.once(lines(" * 5 CRT Lottes, 6 CRT NewPixie."),
        lines(" * 5 CRT Lottes, 6 CRT NewPixie, 7 custom shader (Thimsy, 0010: the file is",
              " * [ThimsyShaderPreference]; not offered for the Vulkan core)."))
vf.once(lines('    const val NONE = "0"'),
        lines('    const val NONE = "0"', '    const val CUSTOM = "7"'))

igp = Source(KT + "InGamePreference.kt")
igp.once(lines("        InGamePref.Str(VideoFilter.KEY, VideoFilter.NONE),"),
         lines("        InGamePref.Str(VideoFilter.KEY, VideoFilter.NONE),",
               "        InGamePref.Str(ThimsyShaderPreference.KEY, \"\"),"))

arr = Source(RES + "values/arrays.xml")
arr.once(lines("        <item>@string/video_filter_crt_newpixie</item>"),
         lines("        <item>@string/video_filter_crt_newpixie</item>",
               "        <item>@string/video_filter_custom</item>"))
arr.once(lines("        <item>6</item>", "    </string-array>", '    <string-array name="entries_polygon_generation_type" translatable="false">'),
         lines("        <item>6</item>", "        <item>7</item>", "    </string-array>",
               '    <string-array name="entries_polygon_generation_type" translatable="false">'))

st = Source(RES + "values/strings.xml")
st.once(lines('    <string name="video_filter_crt_newpixie">CRT (NewPixie)</string>'),
        lines('    <string name="video_filter_crt_newpixie">CRT (NewPixie)</string>',
              '    <!-- Thimsy (0010): custom shaders -->',
              '    <string name="video_filter_custom" translatable="false">Custom shader</string>',
              '    <string name="thimsy_custom_shader_title" translatable="false">Custom shader file</string>',
              '    <string name="thimsy_custom_shader_none" translatable="false">None</string>',
              '    <string name="thimsy_custom_shader_summary_none" translatable="false">None. For Filter: Custom shader, pick a RetroArch shader or preset (.glslp, .slangp, .glsl, .slang) from %1$s</string>',
              '    <string name="thimsy_custom_shader_missing" translatable="false">%1$s (not found)</string>'))

pref = Source(RES + "xml/preferences.xml")
pref.once(lines('            android:entryValues="@array/entryvalues_video_filte_list_preference"',
                '            android:defaultValue="0" />'),
          lines('            android:entryValues="@array/entryvalues_video_filte_list_preference"',
                '            android:defaultValue="0" />',
                '',
                '        <org.uoyabause.android.ThimsyShaderPreference',
                '            android:key="pref_custom_shader"',
                '            android:title="@string/thimsy_custom_shader_title"',
                '            android:dialogTitle="@string/thimsy_custom_shader_title"',
                '            android:defaultValue="" />'))

ig = Source(RES + "xml/in_game_preferences.xml")
ig.once(lines('        app:entryValues="@array/entryvalues_video_filte_list_preference"',
              '        app:defaultValue="0" />'),
        lines('        app:entryValues="@array/entryvalues_video_filte_list_preference"',
              '        app:defaultValue="0" />',
              '',
              '    <org.uoyabause.android.ThimsyShaderPreference',
              '        app:key="pref_custom_shader"',
              '        app:title="@string/thimsy_custom_shader_title"',
              '        app:dialogTitle="@string/thimsy_custom_shader_title"',
              '        app:defaultValue="" />'))

# Every file checked: write them.
for s in (g, gh, y, vk, cm, yui, yr, k, vf, igp, arr, st, pref, ig):
    s.save()
NEW["crt/crt_preset.h"] = PRESET_H
NEW["crt/crt_preset.c"] = PRESET_C
NEW[KT + "ThimsyShaderPreference.kt"] = SHADER_PREF_KT
for rel, text in NEW.items():
    with open(os.path.join(src, rel), "wb") as f:
        f.write(crlf(text).encode("utf-8"))
PY
