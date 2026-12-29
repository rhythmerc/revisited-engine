#version 450
// Temporal::resolve's sharpening, from open-ac's temporal_sharpen.frag (MIT), after the robust contrast-adaptive sharpening
// of AMD's FidelityFX Super Resolution (MIT; THIRD-PARTY-NOTICES.md): the target written from the history just made, each
// pixel sharpened against the four beside it as far as its colors stay in range, less where it stands out alone (noise).
layout(location = 0) flat in int v_layer;
layout(set = 2, binding = 0) uniform mediump sampler2DArray u_history; // square roots
layout(set = 3, binding = 0) uniform Sharpen { vec4 params; }; // the strength (0..1); 1: the target encodes sRGB; the size
layout(location = 0) out mediump vec4 o_color;
const mediump float kLimit = 0.25 - 1.0 / 16.0;
mediump vec3 at(ivec2 p) { return min(texelFetch(u_history, ivec3(clamp(p, ivec2(0), ivec2(params.zw) - 1), v_layer), 0).rgb, vec3(1.0)); }
void main() {
    const ivec2 p = ivec2(gl_FragCoord.xy);
    const mediump vec3 c = at(p), n = at(p + ivec2(0, -1)), s = at(p + ivec2(0, 1)), e = at(p + ivec2(1, 0)), w = at(p + ivec2(-1, 0));
    const mediump vec3 lo = min(min(n, s), min(e, w)), hi = max(max(n, s), max(e, w));
    // How far each color may go down before reaching 0 or up before reaching 1, as a share of the four.
    const mediump vec3 down = lo / max(4.0 * hi, vec3(1e-4)), up = (1.0 - hi) / min(4.0 * lo - 4.0, vec3(-1e-4));
    const mediump vec3 lobes = max(-down, up);
    mediump float lobe = max(-kLimit, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0)) * params.x;
    const mediump vec3 to_luma = vec3(0.5, 1.0, 0.5);
    const mediump float lc = dot(c, to_luma), ln = dot(n, to_luma), ls = dot(s, to_luma), le = dot(e, to_luma), lw = dot(w, to_luma);
    const mediump float range = max(max(max(ln, ls), max(le, lw)), lc) - min(min(min(ln, ls), min(le, lw)), lc);
    lobe *= 1.0 - 0.5 * clamp(abs(0.25 * (ln + ls + le + lw) - lc) / max(range, 1e-4), 0.0, 1.0);
    const mediump vec3 sharp = clamp((lobe * (n + s + e + w) + c) / (4.0 * lobe + 1.0), 0.0, 1.0);
    o_color = vec4(params.y > 0.5 ? sharp * sharp : pow(sharp, vec3(2.0 / 2.2)), 1.0);
}
