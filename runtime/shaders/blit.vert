#version 450
layout(set = 1, binding = 0) uniform U { vec4 dst; vec4 src; } u;   // dst: ndc x0 y0 x1 y1
layout(location = 0) out vec2 v_uv;
void main() {
    vec2 k = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
    gl_Position = vec4(mix(u.dst.xy, u.dst.zw, k), 0.0, 1.0);
    v_uv = mix(u.src.xy, u.src.zw, k);
}
