#version 450
// Samples 4/8/15-bit PS1 textures directly from VRAM and shades like the GPU,
// but in full colour.
layout(set = 2, binding = 0) uniform usampler2D vram;
layout(set = 2, binding = 1) uniform sampler2D surf;       // a finished framebuffer, for effects that bend it
layout(set = 2, binding = 2) uniform sampler2DArray atlas; // drawings or pictures that replace textures, colours multiplied by alpha
layout(set = 2, binding = 3) uniform sampler2D cells;      // pieces of textures with their colours looked up
layout(set = 3, binding = 0) uniform U { int pass; int filt; float step; float pad; vec4 screen; } u;   // screen: framebuffer pixels -> surf, width
layout(location = 0) in vec4 v_col;
layout(location = 1) in vec2 v_uv;
layout(location = 2) flat in uvec2 v_tex;
layout(location = 3) flat in uvec4 v_lim;
layout(location = 0) out vec4 o_col;

uint texel(ivec2 t) {
    t = clamp(t, ivec2(v_lim.xy), ivec2(v_lim.zw));
    t = (t & ivec2(v_tex.y & 255u, v_tex.y >> 8 & 255u)) | ivec2(v_tex.y >> 16 & 255u, v_tex.y >> 24);
    ivec2 page = ivec2(int(v_tex.x & 15u) * 64, int(v_tex.x >> 4 & 1u) * 256);
    uint depth = v_tex.x >> 5 & 3u;
    if (depth >= 2u) return texelFetch(vram, (page + t) & ivec2(1023, 511), 0).r;
    int sh = depth == 0u ? 2 : 1;
    uint w = texelFetch(vram, ivec2((page.x + (t.x >> sh)) & 1023, (page.y + t.y) & 511), 0).r;
    uint i = depth == 0u ? (w >> uint((t.x & 3) * 4)) & 15u : (w >> uint((t.x & 1) * 8)) & 255u;
    ivec2 clut = ivec2(int(v_tex.x >> 16 & 63u) * 16, int(v_tex.x >> 22 & 511u));
    return texelFetch(vram, ivec2((clut.x + int(i)) & 1023, clut.y), 0).r;
}
vec3 rgb(uint t) { return vec3(t & 31u, t >> 5 & 31u, t >> 10 & 31u) / 31.0; }

void main() {
    bool textured = (v_tex.x & 128u) != 0u, raw = (v_tex.x & 256u) != 0u, semi = (v_tex.x & 512u) != 0u;
    uint mode = v_tex.x >> 10 & 3u;
    vec3 c = v_col.rgb;
    bool cell = (v_tex.x & 24576u) == 24576u;
    if (!cell && (v_tex.x & 16384u) != 0u) {               // a drawing: soft edges, so everything is weighted by its alpha
        vec4 lim = vec4(v_tex.y & 65535u, v_tex.y >> 16, v_lim.x | v_lim.y << 8, v_lim.z | v_lim.w << 8);
        bool tile = (v_tex.x & 268435456u) != 0u;  // a picture with a whole layer to itself
        vec3 at = tile ? vec3(v_uv, float(v_tex.x >> 16 & 4095u)) : vec3(clamp(v_uv, lim.xy + 0.5, lim.zw - 0.5) / vec2(textureSize(atlas, 0).xy), float(v_tex.x >> 16 & 255u));
        vec4 s = texture(atlas, at);
        if (s.a < 0.002) discard;
        c = raw ? s.rgb : min(s.rgb * c * (255.0 / 128.0), vec3(s.a));
        if (!semi) o_col = vec4(c, 1.0 - s.a);
        else if (mode == 0u) o_col = vec4(c * 0.5, 1.0 - 0.5 * s.a);
        else if (mode == 3u) o_col = vec4(c * 0.25, 1.0);
        else o_col = vec4(c, 1.0);                // added, or subtracted by the other pipeline
        return;
    }
    if (cell) {                                   // the same as below for a smooth texture, in one read
        vec4 lim = vec4(v_tex.y & 65535u, v_tex.y >> 16, v_lim.x | v_lim.y << 8, v_lim.z | v_lim.w << 8);
        vec2 p = v_uv;
        if (u.filt == 2) { vec2 b = floor(p - 0.5), w = clamp(fwidth(v_uv), 0.0001, 1.0); p = b + 0.5 + clamp((p - 0.5 - b - 0.5) / w + 0.5, 0.0, 1.0); }
        vec4 s = textureLod(cells, clamp(p, lim.xy + 0.5, lim.zw - 0.5) / vec2(textureSize(cells, 0)), 0.0);
        if (s.a < 0.5) discard;
        c = s.rgb / s.a * (raw ? vec3(1.0) : c * (255.0 / 128.0));
    } else if (textured) {
        vec3 tc;
        bool screen = (v_tex.x & 4096u) != 0u;
        uint t = 0x8001u;                         // the texel here: whether it is see-through counts for the whole pixel
        if (screen && (v_tex.x & 8192u) != 0u) {
            // Blends with the last picture shown, step game frames ago: as strongly as that many whole steps would.
            vec2 p = vec2(v_uv.x + float(v_tex.x & 15u) * 64.0, v_uv.y);
            vec3 keep = v_col.rgb * (0.5 * 255.0 / 128.0);
            vec3 k = pow(keep, vec3(u.step));
            o_col = vec4(texture(surf, vec2(p.x * u.screen.x + u.screen.y, p.y * u.screen.z)).rgb * k, 0.5 * (1.0 - k.g) / (1.0 - keep.g));
            return;
        }
        if (screen) {
            bool exact = (v_tex.x & 32768u) != 0u;       // reaches into the wide margins
            vec2 p = vec2(exact ? v_uv.x : clamp(v_uv.x, float(v_lim.x), float(v_lim.z)), clamp(v_uv.y, float(v_lim.y), float(v_lim.w)));
            p.x += float(v_tex.x & 15u) * 64.0;
            if (!exact) p.x = min(p.x, u.screen.w - 0.5);
            tc = texture(surf, vec2(p.x * u.screen.x + u.screen.y, p.y * u.screen.z)).rgb;
        } else if (u.filt == 0) {
            t = texel(ivec2(floor(v_uv)));
            if (t == 0u) discard;
            tc = rgb(t);
        } else {
            // Smooth, but no wider than one output pixel's footprint when magnified.
            vec2 p = v_uv - 0.5, b = floor(p), f = p - b;
            if (u.filt == 2) { vec2 w = clamp(fwidth(v_uv), 0.0001, 1.0); f = clamp((f - 0.5) / w + 0.5, 0.0, 1.0); }
            ivec2 here = ivec2(floor(v_uv) - b);          // one of the four
            vec4 acc = vec4(0.0);
            uint other = 0u;
            for (int k = 0; k < 4; k++) {
                ivec2 o = ivec2(k & 1, k >> 1);
                uint s = texel(ivec2(b) + o);
                float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
                if (o == here) t = s;
                if (s != 0u) { acc += vec4(rgb(s), 1.0) * w; if (other == 0u) other = s; }
            }
            if (acc.a < 0.5) discard;
            if (t == 0u) t = other;
            tc = acc.rgb / acc.a;
        }
        semi = semi && (t & 0x8000u) != 0u;
        c = raw ? tc : tc * c * (255.0 / 128.0);
    }
    c = clamp(c, 0.0, 1.0);
    if (mode == 2u && semi) {                     // background - foreground: separate pipeline
        if (u.pass != 1) discard;
        o_col = vec4(c, 1.0);
        return;
    }
    if (u.pass == 1) discard;
    // result = o_col.rgb + background * o_col.a
    if (!semi) o_col = vec4(c, 0.0);
    else if (mode == 0u) o_col = vec4(c * 0.5, 0.5);
    else if (mode == 1u) o_col = vec4(c, 1.0);
    else o_col = vec4(c * 0.25, 1.0);
}
