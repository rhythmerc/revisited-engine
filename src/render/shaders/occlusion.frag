#version 450
#ifdef MULTIVIEW // both eyes in one pass, each in a layer of its own
#extension GL_EXT_multiview : require
#define PICTURE sampler2DArray
#define EYE gl_ViewIndex
#define AT(uv) vec3(uv, float(gl_ViewIndex))
#else
#define PICTURE sampler2D
#define EYE 0
#define AT(uv) (uv)
#endif
// What stands close around a surface, from a depth picture (render/occlusion.h). r: how much of its surroundings is free (1: all);
// g: how much of the light something close keeps away (0: nothing); b: the distance along the view, for whoever reads it (0: nothing is there);
// a: where what is free lies, a direction in the world as in `surfaces` (0: not known).
layout(location = 0) out vec4 o_near;
layout(set = 2, binding = 0) uniform PICTURE depth_map; // reversed, without an end
layout(set = 2, binding = 1) uniform PICTURE surfaces;  // what each is like: render/occlusion.h
struct Eye {
    vec4 view_;     // the projection's 0, 5, 8 and 9
    vec4 depth_;    // the projection's 10 and 14; how far to look round, meters; how strong that is
    vec4 light_;    // towards it, in the view's directions; how far to look towards it, meters
    vec4 world_[3]; // the world's axes in the view
};
layout(set = 3, binding = 0) uniform Block {
    vec4 part;      // of the picture: where the view begins, how large it is
    vec4 pixel;     // one of the output's, in the view's 0..1; one over the picture's size
    vec4 turn;      // changes with each frame; z: is there a picture of the surfaces
    Eye eyes[2];
};
#define view eyes[EYE].view_
#define depth eyes[EYE].depth_
#define light eyes[EYE].light_
#define world eyes[EYE].world_
vec2 middle(vec2 uv) { return ((floor((part.xy + clamp(uv, 0.0, 1.0) * part.zw) / pixel.zw) + 0.5) * pixel.zw - part.xy) / part.zw; } // of the depth picture's pixel there: its depth is that place's
float far_of(vec2 uv) {
    const float d = textureLod(depth_map, AT(part.xy + clamp(uv, 0.0, 1.0) * part.zw), 0.0).r;
    return d <= 0.0 ? 1e6 : depth.y / (d + depth.x);
}
float nearest_of(vec2 uv) { // of the four round it: thin things have no gaps
    const vec4 d = textureGather(depth_map, AT(part.xy + clamp(uv, 0.0, 1.0) * part.zw));
    const float m = max(max(d.x, d.y), max(d.z, d.w));
    return m <= 0.0 ? 1e6 : depth.y / (m + depth.x);
}
vec3 place(vec2 uv, float far) { return vec3((vec2(uv.x, 1.0 - uv.y) * 2.0 - 1.0 + view.zw) / view.xy * far, -far); }
vec2 seen_at(vec3 p) { const vec2 c = (view.xy * p.xy + view.zw * p.z) / -p.z; return vec2(c.x, -c.y) * 0.5 + 0.5; }
int code_of(vec2 uv) { // less than 0: not known
    if (turn.z == 0.0) return -1;
    const uint h = packHalf2x16(vec2(textureLod(surfaces, AT(part.xy + clamp(uv, 0.0, 1.0) * part.zw), 0.0).r, 0.0));
    return int(h & 32767u) - 1024 + ((h & 32768u) != 0u ? 30720 : 0);
}
float thin_of(int code) { return code < 0 ? 0.0 : float(code / 7569) / 7.0; }
void main() {
    const vec2 uv = middle(gl_FragCoord.xy * pixel.xy);
    const float far = far_of(uv);
    if (far >= 1e5) { o_near = vec4(1.0, 0.0, 0.0, 0.0); return; }
    const vec3 p = place(uv, far);
    // Its normal: known, or on each axis from the neighbor that is nearer in depth.
    vec3 n;
    const vec3 to = normalize(-p);
    const int code = code_of(uv);
    if (code >= 0) {
        const vec2 o = vec2(code % 87, code / 87 % 87) / 43.0 - 1.0;
        n = vec3(o, 1.0 - abs(o.x) - abs(o.y));
        if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(o.x >= 0.0 ? 1.0 : -1.0, o.y >= 0.0 ? 1.0 : -1.0);
        n = normalize(world[0].xyz * n.x + world[1].xyz * n.y + world[2].xyz * n.z);
    } else {
    const vec2 dx = vec2(pixel.x, 0.0), dy = vec2(0.0, pixel.y);
    const vec4 beside = vec4(far_of(uv - dx), far_of(uv + dx), far_of(uv - dy), far_of(uv + dy));
    const vec3 ax = abs(beside.x - far) < abs(beside.y - far) ? p - place(uv - dx, beside.x) : place(uv + dx, beside.y) - p;
    const vec3 ay = abs(beside.z - far) < abs(beside.w - far) ? place(uv - dy, beside.z) - p : p - place(uv + dy, beside.w);
    n = normalize(cross(ax, ay));
    }
    const float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy + turn.x * 5.588238, vec2(0.06711056, 0.00583715))));
    const float noise2 = fract(noise * 7.31 + turn.y);

    // How high what is around it stands, both ways along two lines through it (the horizons of Jimenez et al.).
    const float away = clamp((far - 5.0) / 32.0, 0.0, 1.0), wide = 1.0 - (1.0 - away) * (1.0 - away);
    const float around = depth.z * (1.0 + wide) + max(far - 37.0, 0.0) / 64.0, fades = mix(0.5, 0.625, wide), deep = 1.0 + mix(0.375, 0.125, wide);
    const float reach = min(around * view.y * 0.5 / far, 0.5); // of the picture's height
    float open = 0.0;
    vec3 bent_ = vec3(0.0); // towards what is free
    if (reach > pixel.y) for (int k = 0; k < 2; k++) {
        const float a = (float(k) + noise) * 1.5707963;
        const vec2 along = vec2(cos(a) * pixel.x / pixel.y, sin(a)) * reach;
        const vec3 way = vec3(cos(a), -sin(a), 0.0), flat_ = way - to * dot(way, to), axis = normalize(cross(flat_, to));
        const vec3 in_it = n - axis * dot(n, axis);
        const float size = length(in_it), bent = (dot(flat_, in_it) < 0.0 ? -1.0 : 1.0) * acos(clamp(dot(in_it, to) / max(size, 1e-4), 0.0, 1.0));
        float high[2] = float[](cos(bent - 1.5707963), cos(bent + 1.5707963));
        for (int s = 0; s < 2; s++) for (int i = 0; i < 4; i++) {
            const float t = (float(i) + noise2) * 0.25;
            const vec2 q = middle(uv + (along * (t * t) + normalize(along / pixel.zw) * pixel.zw * 1.5) * (s == 0 ? -1.0 : 1.0));
            const vec3 d = place(q, far_of(q)) - p;
            const float l = length(d), counts = 1.0 - clamp((length(vec3(d.xy, d.z * deep)) / around - fades) / (1.0 - fades), 0.0, 1.0);
            high[s] = max(high[s], mix(high[s], dot(d, to) / max(l, 1e-4), counts * (1.0 - 0.75 * thin_of(code_of(q)))));
        }
        const float h0 = bent + max(-acos(clamp(high[0], -1.0, 1.0)) - bent, -1.5707963), h1 = bent + min(acos(clamp(high[1], -1.0, 1.0)) - bent, 1.5707963);
        open += size * 0.25 * (cos(bent) * 2.0 + 2.0 * (h0 + h1) * sin(bent) - cos(2.0 * h0 - bent) - cos(2.0 * h1 - bent));
        const float aside = 6.0 * sin(h0 - bent) - sin(3.0 * h0 - bent) + 6.0 * sin(h1 - bent) - sin(3.0 * h1 - bent) + 16.0 * sin(bent) - 3.0 * (sin(h0 + bent) + sin(h1 + bent));
        const float ahead = -cos(3.0 * h0 - bent) - cos(3.0 * h1 - bent) + 8.0 * cos(bent) - 3.0 * (cos(h0 + bent) + cos(h1 + bent));
        bent_ += (normalize(flat_) * aside + to * ahead) * size;
    } else open = 2.0;
    open = clamp(open * 0.5, 0.0, 1.0);
    open = open * 0.75 / (1.0 - open * 0.25); // (a little darker than it is, for the eye, but not where almost all is free)
    const float over = max(open - 0.80635, 0.0) * clamp((open - 0.875) * 8.0, 0.0, 1.0);
    open = mix(1.0, clamp(open * 1.0375 - over * over, 0.0, 1.0), depth.w);

    float where = 0.0;
    if (code >= 0) { // (half of its own direction where all is free: so little noise is left)
        const vec3 b = dot(bent_, bent_) > 1e-6 ? normalize(mix(normalize(bent_), n, open * 0.5)) : n;
        vec3 w = vec3(dot(world[0].xyz, b), dot(world[1].xyz, b), dot(world[2].xyz, b));
        w /= abs(w.x) + abs(w.y) + abs(w.z);
        const vec2 o = w.z >= 0.0 ? w.xy : (1.0 - abs(w.yx)) * vec2(w.x >= 0.0 ? 1.0 : -1.0, w.y >= 0.0 ? 1.0 : -1.0);
        const uvec2 k = uvec2(clamp(o * 0.5 + 0.5, 0.0, 1.0) * 86.0 + 0.5);
        where = unpackHalf2x16(k.y * 87u + k.x + 1024u).x;
    }

    // Something thin just before it on the way to the light: behind what is seen there, but not by much. Its distance changes evenly over
    // the picture, not as a straight line's would: so what stands on a surface keeps the light from it right down to its foot.
    float kept = 0.0;
    const float front = nearest_of(uv);
    if (light.w > 0.0 && front > far * 0.98) {
        float go = min(light.w, front * 0.25);
        if (light.z > 0.0) go = min(go, (front - 0.05) / light.z); // (not past the eye)
        const vec3 end = place(uv, front) + light.xyz * go;
        const vec2 step_ = seen_at(end) - uv;
        const int count = int(clamp(max(abs(step_.x), abs(step_.y) * pixel.x / pixel.y) * 100.0, 4.0, 16.0));
        for (int i = 0; i < count; i++) {
            const float t = (float(i) + noise) / float(count);
            const vec2 q = uv + step_ * t;
            if (q != clamp(q, 0.0, 1.0)) break;
            const float there = nearest_of(q), ray = mix(front, -end.z, t), behind = 1.0 - there / ray;
            if (behind > 0.001 && behind < 0.04) { kept = sqrt(sqrt(1.0 - t * t)); break; }
        }
    }
    o_near = vec4(open, kept, far, where);
}
