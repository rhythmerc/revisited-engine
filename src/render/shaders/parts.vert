#version 450
// Triangles made on the CPU (render/moving_parts.h), by eye.
#ifdef MULTIVIEW
#extension GL_EXT_multiview : require
#endif
layout(location = 0) in vec4 a_at; // the left eye's, the right eye's
layout(location = 0) flat out int v_layer;
void main() {
#ifdef MULTIVIEW
    v_layer = int(gl_ViewIndex);
#else
    v_layer = 0;
#endif
    gl_Position = vec4(v_layer == 0 ? a_at.xy : a_at.zw, 0.0, 1.0);
}
