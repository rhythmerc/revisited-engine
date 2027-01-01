#version 450
// Of the view's cells (render/moving_parts.h), a pixel each: whether anything there moves by itself, by the picture of what does (movers.frag).
layout(location = 0) flat in int v_layer;
layout(set = 2, binding = 0) uniform highp sampler2DArray u_movers;
layout(set = 3, binding = 0) uniform Parts { vec4 movers; vec4 cells; }; // its size, and one over all of it; how many cells a side, and so many of its texels about one belong to it
layout(location = 0) out mediump vec4 o_moves;
void main() {
    const vec2 cell = floor(gl_FragCoord.xy), a_cell = movers.xy / cells.x;
    const ivec2 first = ivec2(max(floor(cell * a_cell - cells.y), vec2(0.0))), last = ivec2(min(ceil((cell + 1.0) * a_cell + cells.y), movers.xy));
    o_moves = vec4(1.0);
    for (int y = first.y; y < last.y; y += 2) for (int x = first.x; x < last.x; x += 2) // (four texels at a time)
        if (textureGather(u_movers, vec3(vec2(x + 1, y + 1) * movers.zw, float(v_layer)), 3) != vec4(0.0)) return;
    o_moves = vec4(0.0);
}
