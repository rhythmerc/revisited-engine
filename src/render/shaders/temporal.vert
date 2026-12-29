#version 450
// Temporal antialiasing's pass: one triangle over the target. MULTIVIEW: both eyes in one draw.
#ifdef MULTIVIEW
#extension GL_EXT_multiview : require
#endif
layout(location = 0) flat out int v_layer;
layout(location = 1) out vec2 v_ndc;
void main() {
#ifdef MULTIVIEW
    v_layer = int(gl_ViewIndex);
#else
    v_layer = 0;
#endif
    v_ndc = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0; // (-1, -1), (3, -1), (-1, 3)
    gl_Position = vec4(v_ndc, 0.0, 1.0);
}
