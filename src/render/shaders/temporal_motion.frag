#version 450
#extension GL_GOOGLE_include_directive : require
// Space warp's motion and depth (Temporal::motion) from the frame's depths: what stands still was where its depth says, the
// rest where the picture of what moved says.
layout(location = 0) flat in int v_layer;
layout(location = 1) in vec2 v_ndc;
layout(set = 2, binding = 0) uniform highp sampler2DArray u_color; // alpha: the depth's square root (reversed: 0 nothing drawn)
layout(set = 2, binding = 1) uniform highp sampler2DArray u_movers; // what moved by itself (movers.frag)
#include "movers.glsl"
layout(set = 3, binding = 0) uniform Motion {
    mat4 was_at[2]; // clip space this frame -> the last
    vec4 texel;     // one over this picture's size
    vec4 part;      // where in u_color the frame was drawn: its top left and its size, of all of it
    vec4 inside;    // and what may be looked at, half a pixel in
    vec4 movers;    // the size of u_movers and one over it; 0: nothing moved
};
layout(location = 0) out vec4 o_motion;

void main() {
    const vec2 uv = gl_FragCoord.xy * texel.xy;
    const vec4 d = textureGather(u_color, vec3(clamp(part.xy + uv * part.zw, inside.xy, inside.zw), float(v_layer)), 3);
    float depth = max(max(d.x, d.y), max(d.z, d.w));
    depth *= abs(depth);
    const vec4 last = was_at[v_layer] * vec4(v_ndc, depth, 1.0);
    const vec3 now = vec3(v_ndc, depth), still = last.xyz / last.w;
    vec3 there = still;
    if (movers.x > 0.0 && depth > 0.0) there = moved_from(u_movers, movers, uv, float(v_layer), now, still);
    // What is seen through moves in front with a depth of its own, which the frame has not: the warp takes it as solid, or it smears what is behind.
    if (movers.x > 0.0) {
        const vec4 front = texelFetch(u_movers, ivec3(clamp(uv * movers.xy, vec2(0.0), movers.xy - 1.0), v_layer), 0);
        if (front.w < 0.0 && front.w * front.w > depth) depth = front.w * front.w, there = vec3(now.xy - front.xy, depth * (1.0 - front.z));
    }
    o_motion = vec4(now - there, 0.0);
    gl_FragDepth = depth;
}
