#version 450
// A solid drawing on a picture that stays, such as the pause menu: the game draws it again every frame.
// Blending would add to its soft edges each time until they are hard. Here a pixel that is covered in part
// gets that part of its samples, always the same ones, so drawing it again changes nothing.
layout(set = 2, binding = 2) uniform sampler2DArray atlas;
layout(set = 3, binding = 0) uniform U { int pass; int filt; float step; float samples; vec4 screen; } u;
layout(location = 0) in vec4 v_col;
layout(location = 1) in vec2 v_uv;
layout(location = 2) flat in uvec2 v_tex;
layout(location = 3) flat in uvec4 v_lim;
layout(location = 0) out vec4 o_col;

void main() {
    vec4 lim = vec4(v_tex.y & 65535u, v_tex.y >> 16, v_lim.x | v_lim.y << 8, v_lim.z | v_lim.w << 8);
    vec4 s = texture(atlas, vec3(clamp(v_uv, lim.xy + 0.5, lim.zw - 0.5) / vec2(textureSize(atlas, 0).xy), float(v_tex.x >> 16 & 255u)));
    int n = int(s.a * u.samples + 0.5);
    if (n == 0) discard;
    gl_SampleMask[0] = (1 << n) - 1;
    o_col = vec4(clamp(s.rgb / s.a * ((v_tex.x & 256u) != 0u ? vec3(1.0) : v_col.rgb * (255.0 / 128.0)), 0.0, 1.0), 0.0);
}
