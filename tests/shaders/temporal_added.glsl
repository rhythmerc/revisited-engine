// What tests/test_temporal.cpp adds in the temporal upscaler's pass (temporal.frag, ADDED): the frame's samples made as bright as a
// picture of the test's own says, and green light onto what is shown.
layout(set = 2, binding = 3) uniform highp sampler2DArray u_bright;
layout(set = 3, binding = 1) uniform Added { vec4 numbers; }; // the green; 1: onto the frame's samples, too

bool adds_to_frame() { return numbers.y > 0.5; }
vec3 onto_frame(vec3 c, ivec2 at) { return c * texelFetch(u_bright, ivec3((vec2(at) - part.xy + 0.5) / (part.zw - part.xy + 1.0) * vec2(textureSize(u_bright, 0).xy), v_layer), 0).r; }
mediump vec3 onto_shown(mediump vec3 light, highp vec2 at, highp float depth) { return light + vec3(0.0, at.x > 0.5 ? numbers.x : 0.0, 0.0); }
