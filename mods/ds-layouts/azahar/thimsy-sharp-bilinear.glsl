// Thimsy sharp bilinear for Azahar (dslayout53): Azahar's post-processing shader (OpenGL ES only;
// [Renderer] pp_shader_name = thimsy-sharp-bilinear, filter_mode = 1). One pass per 3DS screen: each
// source texel is a flat block and only the edge band of output pixels is blended. The technique is
// the public "sharp bilinear" one (TheMaister, rsn8887; ATTRIBUTION.md). Written for Thimsy.
//
// Azahar's screen texture can be a larger cache surface drawn through a sub-rectangle, so the texel
// grid comes from the texture's own size and the scale from the derivatives, not from i_resolution.
void main()
{
    vec2 size = vec2(textureSize(color_texture, 0));
    vec2 t = frag_tex_coord * size;
    vec2 k = max(1.0 / max(fwidth(t), vec2(1e-6)), vec2(1.0));
    vec2 d = fract(t) - 0.5;
    vec2 edge = 0.5 - 0.5 / k;
    vec2 f = (d - clamp(d, -edge, edge)) * k + 0.5;
    color = vec4(texture(color_texture, (floor(t) + f) / size).rgb, 1.0);
}
