#version 450
// Triangles made on the CPU (render/moving_parts.h), by eye: all of them, or of the view's cells only those where nothing moves by itself, or only those where something does.
#ifdef MULTIVIEW
#extension GL_EXT_multiview : require
#endif
layout(location = 0) in vec4 a_at;   // the left eye's, the right eye's
layout(location = 1) in vec2 a_cell; // its column and row, from the top left
layout(set = 0, binding = 0) uniform sampler2DArray u_moves; // by cell (temporal_parts.frag)
layout(set = 1, binding = 0) uniform Which { vec4 which; }; // 0: all, 1: where nothing moves, 2: where something does
layout(location = 0) flat out int v_layer;
void main() {
#ifdef MULTIVIEW
    v_layer = int(gl_ViewIndex);
#else
    v_layer = 0;
#endif
    gl_Position = vec4(v_layer == 0 ? a_at.xy : a_at.zw, 0.0, 1.0);
    if (which.x > 0.5 && (texelFetch(u_moves, ivec3(a_cell, v_layer), 0).r > 0.5) != (which.x > 1.5)) gl_Position = vec4(-2.0, -2.0, 0.0, 1.0); // (a triangle of no size)
}
