#version 450
// PS1 primitives in framebuffer coordinates -> output resolution.
layout(set = 1, binding = 0) uniform U { vec4 xf; float near; } u;     // ndc = pos * xf.xy + xf.zw
layout(location = 0) in vec3 pos;                          // x * depth, y * depth, view depth (depth 1 = flat)
layout(location = 1) in vec4 col;
layout(location = 2) in vec2 uv;
layout(location = 3) in uvec2 tex;
layout(location = 4) in uvec4 lim;
layout(location = 0) out vec4 v_col;
layout(location = 1) out vec2 v_uv;
layout(location = 2) flat out uvec2 v_tex;
layout(location = 3) flat out uvec4 v_lim;
void main() {
    gl_Position = vec4(pos.xy * u.xf.xy + u.xf.zw * pos.z, pos.z == 1.0 ? 0.0 : pos.z - u.near, pos.z);   // the GPU clips at the near plane
    v_col = col; v_uv = uv; v_tex = tex; v_lim = lim;
}
