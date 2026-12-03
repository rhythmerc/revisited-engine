#version 450
#extension GL_EXT_multiview : require

// A triangle over the left half in view 0 and the right half in view 1, red in view 0 and blue in view 1.
layout(location = 0) out vec4 v_color;

void main() {
    const vec2 corners[3] = vec2[](vec2(-1.0, -1.0), vec2(0.0, -1.0), vec2(-1.0, 3.0));
    vec2 p = corners[gl_VertexIndex];
    if (gl_ViewIndex == 1) p.x += 1.0;
    gl_Position = vec4(p, 0.5, 1.0);
    v_color = gl_ViewIndex == 0 ? vec4(1.0, 0.0, 0.0, 1.0) : vec4(0.0, 0.0, 1.0, 1.0);
}
