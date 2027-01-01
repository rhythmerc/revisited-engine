// Where a point was in the last frame, normalized device coordinates: `last` if it stands still, else by the picture of what
// moved (movers.frag) where that has a point about as deep as this one (it may be half as large and
// has no jitter: at a hundredth, slanted sides were not found and were taken to stand still).
bool mover = false; // it is of what moves
bool through = false; // and seen through: the depth is that of what is behind
bool relit = false; // and glows more or less than in the last frame, by our doing
mediump float screen = 0.0; // above 0: this is a terminal's screen, and so much of the new frame it wants
vec3 moved_from(highp sampler2DArray movers, vec4 picture, vec2 uv, float layer, vec3 now, vec3 last) { // picture: its size, one over it
    const vec2 at = clamp(uv * picture.xy, vec2(1.0), picture.xy - 1.0);
    const vec4 roots = textureGather(movers, vec3(at * picture.zw, layer), 3); // left below, right below, right above, left above
    const vec4 off = abs(roots * abs(roots) - now.z);
    const float least = min(min(off.x, off.y), min(off.z, off.w));
    const ivec2 corner = ivec2(floor(at - 0.5));
    if (least >= 0.03 * now.z) { // or else with what is seen through in front of it: the bird's glass, a curl
        if (min(min(roots.x, roots.y), min(roots.z, roots.w)) >= 0.0) return last; // (none: the texel below is one of the four)
        const vec4 front = texelFetch(movers, ivec3(at, int(layer)), 0);
        mover = through = front.w < 0.0 && front.w * front.w > now.z;
        relit = mover && (packHalf2x16(vec2(front.y, 0.0)) & 1u) != 0u;
        return mover ? vec3(now.xy - front.xy, last.z) : last;
    }
    const ivec2 to = off.x == least ? ivec2(0, 1) : off.y == least ? ivec2(1, 1) : off.z == least ? ivec2(1, 0) : ivec2(0, 0);
    const vec3 went = texelFetch(movers, ivec3(corner + to, int(layer)), 0).xyz;
    if (went.z > 1.5) { screen = went.z - 2.0; return last; }
    mover = true, relit = (packHalf2x16(vec2(went.y, 0.0)) & 1u) != 0u;
    return vec3(now.xy - went.xy, now.z * (1.0 - went.z));
}
