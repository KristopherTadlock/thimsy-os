/*
   Thimsy 8:7 Cropped, RetroArch's GLSL copy of Thimsy OS's 8:7 Cropped shader.
   License: Public domain

   The GLSL port of rg_cube_8_7_cropped.slang (thimsy_8_7_cropped.slangp), for
   RetroArch's gl driver, which loads .glslp presets only. The maths is the
   slang file's: the core's frame is stretched to a projection as tall as the
   output's shorter side and 10/9 as wide (800 x 720 on a 720 x 720 panel,
   1200 x 1080 on a 1920 x 1080 output), centred and cropped to the output,
   with black around it, sampled sharp bilinear on the core's native pixels.

   Set Aspect Ratio to Full so the viewport is the whole screen.
*/

#if defined(VERTEX)

#if __VERSION__ >= 130
#define COMPAT_VARYING out
#define COMPAT_ATTRIBUTE in
#else
#define COMPAT_VARYING varying
#define COMPAT_ATTRIBUTE attribute
#endif

COMPAT_ATTRIBUTE vec4 VertexCoord;
COMPAT_ATTRIBUTE vec4 TexCoord;
COMPAT_VARYING vec4 TEX0;

uniform mat4 MVPMatrix;

void main()
{
   gl_Position = MVPMatrix * VertexCoord;
   TEX0 = TexCoord;
}

#elif defined(FRAGMENT)

#if __VERSION__ >= 130
#define COMPAT_VARYING in
#define COMPAT_TEXTURE texture
out vec4 FragColor;
#else
#define COMPAT_VARYING varying
#define FragColor gl_FragColor
#define COMPAT_TEXTURE texture2D
#endif

/* The sizes reach a few thousand pixels and are multiplied together, beyond
   mediump's range, so the fragment stage asks for highp where it has it. The
   size uniforms are declared here only, so the two stages never disagree on
   their precision. */
#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
#endif

uniform vec2 OutputSize;
uniform vec2 TextureSize;
uniform vec2 InputSize;
uniform sampler2D Texture;
COMPAT_VARYING vec4 TEX0;

void main()
{
   vec2 src = InputSize;
   vec2 outSize = OutputSize;
   float side = min(outSize.x, outSize.y);
   vec2 proj = vec2(side * 10.0 / 9.0, side);

   /* TEX0 runs from 0 to InputSize / TextureSize across the output (the
      texture can be larger than the frame), so this is the output pixel. */
   vec2 pos = TEX0.xy * TextureSize / InputSize * outSize;
   vec2 t = (pos - (outSize - proj) * 0.5) / proj * src;
   if (any(lessThan(t, vec2(0.0))) || any(greaterThan(t, src)))
   {
      FragColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
   }

   vec2 scale = max(proj / src, vec2(1.0));
   vec2 c = t - 0.5;
   vec2 i = floor(c);
   vec2 f = clamp((c - i - 0.5) * scale + 0.5, 0.0, 1.0);
   vec2 uv = clamp(i + f + 0.5, vec2(0.5), src - 0.5) / TextureSize;
   FragColor = vec4(COMPAT_TEXTURE(Texture, uv).rgb, 1.0);
}

#endif
