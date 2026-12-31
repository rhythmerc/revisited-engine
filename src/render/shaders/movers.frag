#version 450
// How far a point moved over the picture, and in depth (as a share of it), since the last frame; and its depth's square root, by which it is known: below 0 if it is
// seen through, as the frame has the depth of what is behind.
layout(location = 0) in vec4 v_now;
layout(location = 1) in vec4 v_was;
layout(location = 2) flat in float v_through;
layout(location = 3) flat in int v_view;
layout(set = 2, binding = 0) uniform highp sampler2DArray u_color; // the frame; alpha: its depth's square root
layout(set = 3, binding = 0) uniform Frame { vec4 part; vec4 size; }; // where in it the frame was drawn: top left, size; one over this picture's size
layout(location = 0) out vec4 o_moved;
void main() {
    const float depth = v_now.z / v_now.w;
    // What the world hides of it is not seen to move: a hand inside a table took the table along, wherever that is about as deep.
    const vec4 seen = textureGather(u_color, vec3(part.xy + gl_FragCoord.xy * size.xy * part.zw, float(v_view)), 3), deep = seen * seen;
    if (depth < 0.996 * min(min(deep.x, deep.y), min(deep.z, deep.w))) discard;
    // Nor is it seen where all there is farther: a leaf's holes, which would hide what moves behind them, and take the ground along.
    if (v_through == 0.0 && depth > 1.006 * max(max(deep.x, deep.y), max(deep.z, deep.w))) discard;
    const bool relit = v_through > 3.0;
    o_moved = vec4(v_was.w > 1e-4 ? v_now.xyz / v_now.w - v_was.xyz / v_was.w : vec3(0.0), (v_through - (relit ? 4.0 : 0.0) > 0.5 ? -1.0 : 1.0) * sqrt(depth));
    o_moved.z /= max(depth, 1e-9);
    o_moved.y = unpackHalf2x16(packHalf2x16(vec2(o_moved.y, 0.0)) & 0xfffeu | uint(relit)).x; // (in its last bit: a thousandth of the motion at the most)
    if (v_through < 0.0) o_moved.z = 2.0 - v_through; // (no motion is as large: how much of the new frame it wants)
}
