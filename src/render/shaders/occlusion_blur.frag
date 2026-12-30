#version 450
#ifdef MULTIVIEW // both eyes in one pass, each in a layer of its own
#extension GL_EXT_multiview : require
#define PICTURE sampler2DArray
#define AT(p) ivec3(p, gl_ViewIndex)
#else
#define PICTURE sampler2D
#define AT(p) (p)
#endif
// Evens out render/occlusion.h's picture, across and then down: only between places about as far away. Its first two; the others stay each pixel's own.
layout(location = 0) out vec4 o_near;
layout(set = 2, binding = 0) uniform PICTURE near_map;
layout(set = 3, binding = 0) uniform Block { vec4 along; }; // to the next pixel, across or down
void main() {
    const ivec2 at = ivec2(gl_FragCoord.xy), last = textureSize(near_map, 0).xy - 1, next = ivec2(along.xy);
    const vec4 c = texelFetch(near_map, AT(at), 0);
    vec2 sum = c.rg * 0.3356;
    float all = 0.3356;
    if (c.b > 0.0) for (int i = -2; i <= 2; i++) if (i != 0) {
        const vec4 o = texelFetch(near_map, AT(clamp(at + next * i, ivec2(0), last)), 0);
        const float apart = (o.b - c.b) * 2.0, w = (abs(i) == 1 ? 0.2416 : 0.0906) * clamp(1.0 - apart * apart, 0.0, 1.0) * step(1e-6, o.b);
        sum += o.rg * w, all += w;
    }
    o_near = vec4(sum / all, c.ba);
}
