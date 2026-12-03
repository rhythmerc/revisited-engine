#version 450

// A full-screen triangle, green.
layout(location = 0) out vec4 v_color;

void main() {
    const vec2 corners[3] = vec2[](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(corners[gl_VertexIndex], 0.5, 1.0);
    v_color = vec4(0.0, 1.0, 0.0, 1.0);
}
