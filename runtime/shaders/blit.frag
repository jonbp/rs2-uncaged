#version 450
layout(set = 2, binding = 0) uniform usampler2D vram;
layout(set = 2, binding = 1) uniform sampler2D surf;
layout(set = 3, binding = 0) uniform U { int mode; int x; int y; int over; } u;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_col;
vec3 rgb15(ivec2 p) { uint t = texelFetch(vram, p & ivec2(1023, 511), 0).r; return vec3(t & 31u, t >> 5 & 31u, t >> 10 & 31u) / 31.0; }
uint byteAt(int b, int y) { uint w = texelFetch(vram, ivec2((b >> 1) & 1023, y & 511), 0).r; return (b & 1) == 1 ? w >> 8 : w & 255u; }
vec3 rgb24(ivec2 p) { int b = u.x * 2 + p.x * 3; return vec3(byteAt(b, u.y + p.y), byteAt(b + 1, u.y + p.y), byteAt(b + 2, u.y + p.y)) / 255.0; }
void main() {
    int m = u.mode & 3;
    if (m == 3) { int c = u.mode >> 2; o_col = vec4(vec3(c & 255, c >> 8 & 255, c >> 16 & 255) / 255.0, 1.0); return; }   // solid
    if (u.over > 0) { o_col = texture(surf, v_uv) * (float(u.over) / 255.0); return; }                                  // text over the picture
    if (m == 0) o_col = vec4(rgb15(ivec2(floor(v_uv))), 1.0);          // raw 15-bit VRAM
    else if (m == 1) o_col = vec4(texture(surf, v_uv).rgb * (1.0 - float(u.x) / 255.0), 1.0);   // finished frame, x: how much darker
    else {                                                                  // movies: bilinear on 24-bit data
        vec2 p = v_uv - 0.5, b = floor(p), f = p - b;
        ivec2 i = ivec2(b), hi = ivec2(319, 255);
        #define S(dx, dy) rgb24(clamp(i + ivec2(dx, dy), ivec2(0), hi))
        o_col = vec4(mix(mix(S(0,0), S(1,0), f.x), mix(S(0,1), S(1,1), f.x), f.y), 1.0);
    }
}
