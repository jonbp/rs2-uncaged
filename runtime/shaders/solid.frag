#version 450
// Shapes that hide all that is behind them: one colour, or a texture without holes. The same as in prim.frag, but
// without "discard", so that the GPU knows before it runs this which of them can be seen.
layout(set = 2, binding = 0) uniform sampler2D cells;
layout(set = 2, binding = 1) uniform sampler2DArray atlas;
layout(set = 3, binding = 0) uniform U { int pass; int filt; } u;
layout(location = 0) in vec4 v_col;
layout(location = 1) in vec2 v_uv;
layout(location = 2) flat in uvec2 v_tex;
layout(location = 3) flat in uvec4 v_lim;
layout(location = 0) out vec4 o_col;

void main() {
    bool raw = (v_tex.x & 256u) != 0u;
    vec3 c = v_col.rgb;
    if ((v_tex.x & 24576u) == 24576u) {
        vec4 lim = vec4(v_tex.y & 65535u, v_tex.y >> 16, v_lim.x | v_lim.y << 8, v_lim.z | v_lim.w << 8);
        vec2 p = v_uv;
        if (u.filt == 2) { vec2 b = floor(p - 0.5), w = clamp(fwidth(v_uv), 0.0001, 1.0); p = b + 0.5 + clamp((p - 0.5 - b - 0.5) / w + 0.5, 0.0, 1.0); }
        vec4 s = textureLod(cells, clamp(p, lim.xy + 0.5, lim.zw - 0.5) / vec2(textureSize(cells, 0)), 0.0);
        c = s.rgb / s.a * (raw ? vec3(1.0) : c * (255.0 / 128.0));
    } else if ((v_tex.x & 16384u) != 0u) {
        vec4 s = texture(atlas, vec3(v_uv, float(v_tex.x >> 16 & 4095u)));
        c = raw ? s.rgb : s.rgb * c * (255.0 / 128.0);
    }
    o_col = vec4(clamp(c, 0.0, 1.0), 1.0);
}
