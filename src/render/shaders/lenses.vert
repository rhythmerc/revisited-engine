#version 450
// What the lenses show of each eye's view (render/lenses.h): its inside, as slices, or what is around it, as a ring to beyond the view's
// edges; or all of the view, as one triangle. Also temporal.vert's outputs.
#ifdef MULTIVIEW
#extension GL_EXT_multiview : require
#endif
const int SIDES = 32; // Lenses::kSides
layout(set = 1, binding = 0) uniform Lenses {
    vec4 at[SIDES + 1]; // the left eye's, the right eye's; the last: their middles
    vec4 how;           // 1: there is an outline; the depth
};
layout(location = 0) flat out int v_layer;
layout(location = 1) out vec2 v_ndc;

void main() {
#ifdef MULTIVIEW
    const int view = int(gl_ViewIndex);
#else
    const int view = 0;
#endif
    v_layer = view;
    if (how.x < 0.5) v_ndc = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
    else {
        const bool ring = gl_VertexIndex >= SIDES * 3;
        const int k = ring ? (gl_VertexIndex - SIDES * 3) / 6 : gl_VertexIndex / 3, c = ring ? (gl_VertexIndex - SIDES * 3) % 6 : gl_VertexIndex % 3;
        const vec2 middle = view == 0 ? at[SIDES].xy : at[SIDES].zw;
        // (a slice: its middle and two corners; a side of the ring: two of those and the two beyond them)
        const bool next = ring ? c == 1 || c == 2 || c == 4 : c == 2, beyond = ring && (c == 2 || c == 4 || c == 5);
        const vec4 both = at[(k + int(next)) % SIDES];
        const vec2 edge = view == 0 ? both.xy : both.zw;
        v_ndc = !ring && c == 0 ? middle : beyond ? middle + (edge - middle) * 8.0 : edge;
    }
    gl_Position = vec4(v_ndc, how.y, 1.0);
}
