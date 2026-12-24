#version 450

// Thimsy sharp bilinear for WatermelonDS (dslayout53). One pass: each source texel is drawn as a
// flat block, and only the band of output pixels on a block's edge is blended, so the pixels stay
// even at any scale without the blur of plain bilinear or the uneven rows of nearest. The technique
// is the public "sharp bilinear" one (TheMaister, rsn8887; ATTRIBUTION.md). Written for Thimsy.
//
// The scale comes from the screen-space derivatives and the texture's own size, not from the
// frontend's size uniforms: WatermelonDS then feeds it the internal resolution the user chose (its
// RetroArchShaderPreset.requiresNativeDsSource looks for those uniforms' names), so 3D drawn at 2x
// stays at 2x and is sharpened, not dropped to the console's 256x192.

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

void main()
{
    vec2 size = vec2(textureSize(Source, 0));
    vec2 t = vTexCoord * size;
    // Output pixels per source texel (at least 1: smaller than the source is plain bilinear).
    vec2 k = max(1.0 / max(fwidth(t), vec2(1e-6)), vec2(1.0));
    vec2 d = fract(t) - 0.5;
    vec2 edge = 0.5 - 0.5 / k;
    vec2 f = (d - clamp(d, -edge, edge)) * k + 0.5;
    FragColor = vec4(texture(Source, (floor(t) + f) / size).rgb, 1.0);
}
