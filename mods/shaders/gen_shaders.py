#!/usr/bin/env python3
"""Thimsy's border shader (sharp bilinear in one pass and the border ring) for each emulator, all from the
one encoder below, so the formats can't drift apart (docs/linux/DECISIONS.md CU-BORDER-DEFAULT).

usage: gen_shaders.py [OUTDIR]   (default: this folder)

  thimsy/thimsy-border.slangp, thimsy/shaders/thimsy-border.slang   RetroArch (Vulkan, glcore)
  thimsy/thimsy-border.glslp, thimsy/shaders/thimsy-border.glsl     RetroArch (gl), YabaSanshiro 2
  ppsspp/thimsy_border.ini, .fsh, .vsh                              PPSSPP

tests/unit/test_border_shader.py holds the files here to this output.
"""
import os
import sys

FORMAT = '''// Border hint (format 5): the viewport's outermost screen pixel on each side (after scaling: a fraction
// of a native pixel) is (1 + d, 0, 1) / 255, d a base-4 digit: a ring a step or a few from black. The
// digits form 53-pixel tiles end to end along each edge: the sync 3 0 3 0, then 41 data digits, then 8
// check digits. Data, each field least significant digit first: the frame's width (7 digits), its
// height (7), the viewport's width (7), its height (7), the edge (1: 0 top row, 1 bottom row, 2 left
// column, 3 right column), the tile's number along it (5), the inset (7). Sizes up to 16383; edges up
// to 1024 tiles, 54272 pixels. Check: h = 0, then for each data digit d,
// h = (h * 31 + d + 1) mod 65521; written as 8 digits, least significant first. Rows run along x and
// own the corners; columns run along y from the second row. A tile cut short at an edge's end is 0s.
// Never off the screen: where the viewport runs past the window's left or top (a zoom, an overscan
// crop), the window's own first column or row is inside the viewport, and the ring is drawn there
// instead, its inset saying how far in from the viewport's edge it is. The window's first column and
// row are found from the pixel's own window position, so this needs no screen size: a viewport past
// the right or bottom still has its left or top on screen. (GL's first row is the window's bottom: the
// side is the one of the viewport that row is nearer.)
// One tile that passes its check gives the viewport's rectangle and the frame, so overlays hiding the
// rest of the ring don't matter. The arithmetic is exact in 32-bit floats (no integers needed): only
// divisions by powers of two, and rounding that a division an ulp off can't change.'''

ENCODER = '''float tb_pow4(float j)
{
   float p = 1.0;
   for (int k = 0; k < 8; k++) {  // j up to 7: the check's top digit
      if (float(k) < j) p *= 4.0;
   }
   return p;
}

// Digit j (base 4) of v: exact, the divisor being a power of two.
float tb_digitOf(float v, float j)
{
   float q = floor(v / tb_pow4(j));
   return q - 4.0 * floor(q / 4.0);
}

// x mod m for 0 <= x < 2^24, whole numbers, safe from a division an ulp off.
float tb_mod(float x, float m)
{
   float r = x - m * floor((x + 0.5) / m);
   if (r < 0.0) r += m;
   if (r >= m) r -= m;
   return r;
}

// Data digit k: the four sizes (7 digits each), the edge, the tile (5), the inset (7).
float tb_dataDigit(float k, vec4 sizes, float edge, float tile, float inset)
{
   if (k < 28.0) {
      float f = floor((k + 0.5) / 7.0);
      float j = k - 7.0 * f;
      float v = f < 0.5 ? sizes.x : (f < 1.5 ? sizes.y : (f < 2.5 ? sizes.z : sizes.w));
      return tb_digitOf(v, j);
   }
   if (k < 28.5) return edge;
   if (k < 33.5) return tb_digitOf(tile, k - 29.0);
   return tb_digitOf(inset, k - 34.0);
}

float tb_check(vec4 sizes, float edge, float tile, float inset)
{
   float h = 0.0;
   for (int k = 0; k < 41; k++) {
      h = tb_mod(h * 31.0 + tb_dataDigit(float(k), sizes, edge, tile, inset) + 1.0, 65521.0);
   }
   return h;
}

// The digit at position i (from the edge's start) of an edge len pixels long, drawn inset pixels in
// from it.
float tb_digit(float edge, float i, float len, vec4 sizes, float inset)
{
   float tile = floor((i + 0.5) / 53.0);
   float k = i - 53.0 * tile;
   if ((tile + 1.0) * 53.0 > len + 0.5) return 0.0;
   if (k < 3.5) return (k < 0.5 || (k > 1.5 && k < 2.5)) ? 3.0 : 0.0;
   float d = k - 4.0;
   tile = tb_mod(tile, 1024.0);
   if (d < 40.5) return tb_dataDigit(d, sizes, edge, tile, inset);
   return tb_digitOf(tb_check(sizes, edge, tile, inset), d - 41.0);
}

// Whether output pixel p (whole numbers from the viewport's top-left) of a viewport `view` is on the
// ring, and its colour. frame: the native frame's size. win: the pixel's window position
// (gl_FragCoord.xy, centres at .5): the window's first column and row stand in for a viewport edge
// that's off the screen. turned: the viewport is turned a quarter on the window (RetroArch's
// rotation), so the window's first row runs along a viewport column and its first column along a row.
bool tb_ring(vec2 p, vec2 view, vec2 frame, vec2 win, bool turned, out vec4 color)
{
   bool top = p.y < 0.5, bottom = p.y > view.y - 1.5;
   bool left = p.x < 0.5, right = p.x > view.x - 1.5;
   float insetY = 0.0, insetX = 0.0;
   bool alongRows = turned ? win.x < 1.0 : win.y < 1.0;     // a window edge along a viewport row
   bool alongColumns = turned ? win.y < 1.0 : win.x < 1.0;  // and along a viewport column
   // A window edge along a row, inside the viewport: the viewport's top or bottom is off the screen.
   if (!(top || bottom) && alongRows) {
      if (p.y < view.y * 0.5) { top = true; insetY = p.y; } else { bottom = true; insetY = view.y - 1.0 - p.y; }
   }
   // A window edge along a column, inside the viewport: its left or right is off the screen.
   if (!(left || right) && alongColumns) {
      if (p.x < view.x * 0.5) { left = true; insetX = p.x; } else { right = true; insetX = view.x - 1.0 - p.x; }
   }
   if (!(top || bottom || left || right)) return false;
   vec4 sizes = vec4(tb_mod(floor(frame.x + 0.5), 16384.0), tb_mod(floor(frame.y + 0.5), 16384.0),
                     tb_mod(floor(view.x + 0.5), 16384.0), tb_mod(floor(view.y + 0.5), 16384.0));
   float d;
   if (top || bottom) {
      d = tb_digit(top ? 0.0 : 1.0, p.x, sizes.z, sizes, tb_mod(insetY, 16384.0));
   } else {
      d = tb_digit(left ? 2.0 : 3.0, p.y - 1.0, sizes.w - 2.0, sizes, tb_mod(insetX, 16384.0));
   }
   color = vec4((1.0 + d) / 255.0, 0.0, 1.0 / 255.0, 1.0);
   return true;
}'''

TURN = '''// Whether the viewport is turned a quarter on the window: its x runs along the window's y.
// tc: the viewport's coordinates, 0 to 1 across it.
bool tb_turned(vec2 tc)
{
   vec2 dx = dFdx(tc);
   return abs(dx.x) < abs(dx.y);
}

// The viewport's size along its own x and y. Hosts disagree on a turned viewport: RetroArch's Vulkan
// driver gives OutputSize unturned (720x540 for a vertical game shown 540x720), its GL driver as shown
// (540x720). The window pixels each axis spans (from the derivatives) say which way round it is.
vec2 tb_view(vec2 tc, vec2 size)
{
   vec2 dx = dFdx(tc), dy = dFdy(tc);
   vec2 span = vec2(1.0 / max(abs(dx.x) + abs(dy.x), 1e-9), 1.0 / max(abs(dx.y) + abs(dy.y), 1e-9));
   vec2 a = abs(span - size), b = abs(span - size.yx);
   return (b.x + b.y < a.x + a.y) ? size.yx : size;
}'''

SHARP = '''// Sharp bilinear (simple): rsn8887's sharp-bilinear-simple (based on TheMaister), public domain. texel:
// the output pixel's position in source texels; scale: the integer prescale, max(floor(out/in), 1).
// Returns the source texel position to sample with the hardware's bilinear filter.
vec2 tb_sharp(vec2 texel, vec2 scale)
{
   vec2 texel_floored = floor(texel);
   vec2 s = fract(texel);
   vec2 region_range = 0.5 - 0.5 / scale;
   vec2 center_dist = s - 0.5;
   vec2 f = (center_dist - clamp(center_dist, -region_range, region_range)) * scale + 0.5;
   return texel_floored + f;
}'''

HEAD = '''// Thimsy: sharp bilinear in one pass, with a border hint that tells SurfaceFlinger's pixel-grid code
// where the game's picture is and what resolution it is drawn from. Generated by gen_shaders.py: edit
// that, not this.
//
'''

SLANG = HEAD + FORMAT + '''

#version 450

layout(push_constant) uniform Push
{
  vec4 OutputSize;
  vec4 OriginalSize;
  vec4 SourceSize;
} params;

layout(std140, set = 0, binding = 0) uniform UBO
{
   mat4 MVP;
} global;

#pragma stage vertex
layout(location = 0) in vec4 Position;
layout(location = 1) in vec2 TexCoord;
layout(location = 0) out vec2 vTexCoord;

void main()
{
   gl_Position = global.MVP * Position;
   vTexCoord = TexCoord;
}

#pragma stage fragment
layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 2) uniform sampler2D Source;

''' + ENCODER + '''

''' + TURN + '''

''' + SHARP + '''

void main()
{
   vec2 view = tb_view(vTexCoord, params.OutputSize.xy);
   bool turned = tb_turned(vTexCoord);
   vec4 ring;
   if (tb_ring(floor(vTexCoord * view), view, params.OriginalSize.xy, gl_FragCoord.xy, turned, ring)) {
      FragColor = ring;
      return;
   }
   vec2 scale = max(floor(view / params.SourceSize.xy), vec2(1.0));
   vec2 t = tb_sharp(vTexCoord * params.SourceSize.xy, scale);
   FragColor = vec4(texture(Source, t / params.SourceSize.xy).rgb, 1.0);
}
'''
# slang needs #version first
SLANG = '#version 450\n\n' + SLANG.replace('\n#version 450\n', '\n')

GLSL_RA = HEAD + FORMAT + '''
//
// RetroArch GL driver: the core's frame is InputSize; its texture may be larger (TextureSize), so the
// texture coordinates run to InputSize / TextureSize. Needs a high-precision fragment float (GLES:
// GL_FRAGMENT_PRECISION_HIGH).

#if defined(VERTEX)

#if __VERSION__ >= 130
#define COMPAT_VARYING out
#define COMPAT_ATTRIBUTE in
#else
#define COMPAT_VARYING varying
#define COMPAT_ATTRIBUTE attribute
#endif

#ifdef GL_ES
#define COMPAT_PRECISION highp
#else
#define COMPAT_PRECISION
#endif

COMPAT_ATTRIBUTE vec4 VertexCoord;
COMPAT_ATTRIBUTE vec4 COLOR;
COMPAT_ATTRIBUTE vec4 TexCoord;
COMPAT_VARYING vec4 COL0;
COMPAT_VARYING vec4 TEX0;

uniform mat4 MVPMatrix;
uniform COMPAT_PRECISION int FrameDirection;
uniform COMPAT_PRECISION int FrameCount;
uniform COMPAT_PRECISION vec2 OutputSize;
uniform COMPAT_PRECISION vec2 TextureSize;
uniform COMPAT_PRECISION vec2 InputSize;

void main()
{
    gl_Position = MVPMatrix * VertexCoord;
    COL0 = COLOR;
    TEX0.xy = TexCoord.xy;
}

#elif defined(FRAGMENT)

#if __VERSION__ < 130 && defined(GL_ES)
#extension GL_OES_standard_derivatives : enable
#endif

#if __VERSION__ >= 130
#define COMPAT_VARYING in
#define COMPAT_TEXTURE texture
out vec4 FragColor;
#else
#define COMPAT_VARYING varying
#define FragColor gl_FragColor
#define COMPAT_TEXTURE texture2D
#endif

#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
#define COMPAT_PRECISION highp
#else
#define COMPAT_PRECISION
#endif

uniform COMPAT_PRECISION int FrameDirection;
uniform COMPAT_PRECISION int FrameCount;
uniform COMPAT_PRECISION vec2 OutputSize;
uniform COMPAT_PRECISION vec2 TextureSize;
uniform COMPAT_PRECISION vec2 InputSize;
uniform sampler2D Texture;
COMPAT_VARYING vec4 TEX0;

''' + ENCODER + '''

#if __VERSION__ >= 130 || defined(GL_OES_standard_derivatives)
''' + TURN + '''
#endif

''' + SHARP + '''

void main()
{
   vec2 texel = TEX0.xy * TextureSize;          // in source texels
#if __VERSION__ >= 130 || defined(GL_OES_standard_derivatives)
   vec2 view = tb_view(texel / InputSize, OutputSize);
   bool turned = tb_turned(texel / InputSize);
#else
   vec2 view = OutputSize;
   bool turned = false;  // no derivatives (GLES2 without the extension): RetroArch's rotation unknown
#endif
   vec4 ring;
   if (tb_ring(floor(texel / InputSize * view), view, InputSize, gl_FragCoord.xy, turned, ring)) {
      FragColor = ring;
      return;
   }
   vec2 scale = max(floor(view / InputSize), vec2(1.0));
   vec2 t = tb_sharp(texel, scale);
   FragColor = vec4(COMPAT_TEXTURE(Texture, t / TextureSize).rgb, 1.0);
}
#endif
'''

PPSSPP_VSH = '''// Thimsy border shader for PPSSPP (vertex): see thimsy_border.fsh.
attribute vec4 a_position;
attribute vec2 a_texcoord0;

varying vec2 v_position;

void main() {
	gl_Position = a_position;
	v_position = a_texcoord0;
}
'''

PPSSPP_FSH = HEAD + FORMAT + '''
//
// PPSSPP post shader (OutputResolution=True, so it draws at the screen's resolution): the frame is the
// buffer, 1 / u_texelDelta; the viewport is the target, 1 / u_pixelDelta.

#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
precision highp int;
#else
precision mediump float;
precision mediump int;
#endif
#endif

uniform sampler2D sampler0;
varying vec2 v_position;

uniform vec2 u_texelDelta; // (1.0 / bufferWidth, 1.0 / bufferHeight)
uniform vec2 u_pixelDelta; // (1.0 / targetWidth, 1.0 / targetHeight)

''' + ENCODER + '''

''' + SHARP + '''

void main() {
	vec2 frame = floor(1.0 / u_texelDelta + 0.5);
	vec2 view = floor(1.0 / u_pixelDelta + 0.5);
	vec4 ring;
	// PPSSPP draws its post shader unturned (GLSL ES 1.0 here: no derivatives to tell otherwise).
	if (tb_ring(floor(v_position * view), view, frame, gl_FragCoord.xy, false, ring)) {
		gl_FragColor = ring;
		return;
	}
	vec2 scale = max(floor(view / frame), vec2(1.0));
	vec2 t = tb_sharp(v_position * frame, scale);
	gl_FragColor = vec4(texture2D(sampler0, t * u_texelDelta).rgb, 1.0);
}
'''

PPSSPP_INI = '''# Thimsy: sharp bilinear with a border hint for the pixel-grid shaders (see thimsy_border.fsh).
[ThimsyBorder]
Name=Thimsy Sharp Bilinear
Author=Thimsy OS
Fragment=thimsy_border.fsh
Vertex=thimsy_border.vsh
OutputResolution=True
'''

# No scale_type on the pass: a scaled last pass is drawn into an image of its own and copied to
# the screen, where gl_FragCoord isn't the window's and the window-edge ring can't be drawn.
PRESET_SLANG = '''shaders = "1"
shader0 = "shaders/thimsy-border.slang"
filter_linear0 = "true"
wrap_mode0 = "clamp_to_border"
'''
PRESET_GLSL = PRESET_SLANG.replace('thimsy-border.slang', 'thimsy-border.glsl')

FILES = {
    'thimsy/shaders/thimsy-border.slang': SLANG,
    'thimsy/thimsy-border.slangp': PRESET_SLANG,
    'thimsy/shaders/thimsy-border.glsl': GLSL_RA,
    'thimsy/thimsy-border.glslp': PRESET_GLSL,
    'ppsspp/thimsy_border.fsh': PPSSPP_FSH,
    'ppsspp/thimsy_border.vsh': PPSSPP_VSH,
    'ppsspp/thimsy_border.ini': PPSSPP_INI,
}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    for rel, text in FILES.items():
        path = os.path.join(out, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', newline='\n') as f:
            f.write(text)


if __name__ == '__main__':
    main()
