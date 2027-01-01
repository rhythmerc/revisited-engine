#version 450
#extension GL_GOOGLE_include_directive : require
// Temporal antialiasing (render/temporal.h), after open-ac's (MIT): the new frame blended into the last ones, each pixel's
// history from where its depth says it was. Worked in about the display's space (square roots). Colors in half precision,
// places and depths in full.
// UPSCALE: the history and what is shown are larger than the frame. Each of their pixels takes the frame's samples around it,
// where the jitter put them, and the new frame counts for less the farther its nearest sample is.
// STILL: nothing moves by itself here, nor did in the last frame (render/moving_parts.h). (That code costs an Adreno 740 2.5 ms of 6.7, both eyes at 2016 x 2112, and a part of that even where it is skipped.)
// ADDED: an app lays something of its own onto the frame's samples, or onto what is shown but not into the history, in this very pass
// (Temporal::set_added): drawn over it afterwards that costs a tiled GPU another way of the whole picture through its tiles. The app's code
// is its temporal_added.glsl, compiled into this by `compile_shaders.py --added`; docs/dev/RENDERING.md says what it has to have.
// The pictures are half floats, so nothing is lost as they are read in half precision.
layout(location = 0) flat in int v_layer;

layout(set = 2, binding = 0) uniform mediump sampler2DArray u_color;   // linear; alpha: the square root of the depth (reversed: 0 nothing drawn); below 0: smoke or fog that is seen to move was laid over it
layout(set = 2, binding = 1) uniform mediump sampler2DArray u_history; // square roots; alpha: its depth's, too
layout(set = 2, binding = 2) uniform highp sampler2DArray u_movers;  // what moved by itself (movers.frag)
layout(set = 2, binding = 3) uniform highp sampler2DArray u_left;    // and in the last frame
#include "movers.glsl"

layout(set = 3, binding = 0) uniform Temporal {
    mat4 was_at[2]; // clip space this frame -> the last
    vec4 size;      // and one over it
    vec4 share;     // the new frame's: on the same surface, elsewhere; 1: there is a history, 2: and it is trusted where something was laid over it, too; 1: the target encodes sRGB
    vec4 reach;     // standard deviations: on the same surface, elsewhere; and there this much more; 1: the sharp history
    vec4 motion;    // the new frame's share on the same surface as it moves; one over the pixels a frame that takes;
                    // where smoke was laid on it: how many times the new frame's share, and after the point how much of the trust stays; and how much of that as it moves
    vec4 part;   // where in u_color the frame was drawn: its top left, its bottom right pixel
    vec4 before; // the part of u_history the last frame filled, and one over all of it
    vec4 near, far, corners; // the samples' weights: own, above, below, right; left; the corners
    vec4 up;                 // UPSCALE: the jitter, the frame's pixels; how fast a sample's weight falls; and the new frame's share
    vec4 movers;             // the size of u_movers and one over it; 0: nothing moved
    vec4 left;               // u_left's
    vec4 thin;               // x: how much a history is trusted that is one of the things that meet in this pixel; 0: not asked
};
#ifdef HISTORY_ALONE // (temporal_sharpen.frag then writes the target)
layout(location = 0) out highp vec4 o_history;
#else
layout(location = 0) out mediump vec4 o_color;
layout(location = 1) out highp vec4 o_history;
#endif

#ifdef ADDED
#include "temporal_added.glsl"
#endif

const highp float kFewest = 1e-9; // (as square roots depths keep their digits, and a GPU that takes the smallest half floats for 0 has them down to 4e-9)
const mediump float OWN_MOVES = 0.8; // how much of the trust below goes as a thing moves by itself, two pixels a frame: its light changes, too. (Not what stays before the eye while the world goes by: a cockpit)

// Luma and two chromas: the colors around a pixel vary mostly in luma, so a box in these fits them closely.
mediump vec3 to_ycc(mediump vec3 c) { return vec3(dot(c, vec3(0.25, 0.5, 0.25)), 0.5 * (c.r - c.b), dot(c, vec3(-0.25, 0.5, -0.25))); }
mediump vec3 from_ycc(mediump vec3 c) {
    const mediump float t = c.x - c.z;
    return vec3(t + c.y, c.x + c.z, t - c.y);
}

// Catmull-Rom's 4 x 4 in five bilinear looks (its corners, a small share, left out).
mediump vec3 history_at(vec2 uv) {
    const float layer = float(v_layer);
    const vec2 p = uv * before.xy, last = before.xy - 0.5;
    if (reach.w < 0.5) return textureLod(u_history, vec3(clamp(p, vec2(0.5), last) * before.zw, layer), 0.0).rgb;
    const vec2 c = floor(p - 0.5) + 0.5;
    const mediump vec2 f = p - c;
    const mediump vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const mediump vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f), w12 = w1 + w2;
    const vec2 at0 = max(c - 1.0, vec2(0.5)) * before.zw, at3 = min(c + 2.0, last) * before.zw, at12 = clamp(c + w2 / w12, vec2(0.5), last) * before.zw;
    const mediump float m = w12.x * w12.y, l = w0.x * w12.y, r = w3.x * w12.y, t = w12.x * w0.y, b = w12.x * w3.y;
    mediump vec3 sum = textureLod(u_history, vec3(at12, layer), 0.0).rgb * m;
    const mediump vec3 cl = textureLod(u_history, vec3(at0.x, at12.y, layer), 0.0).rgb, cr = textureLod(u_history, vec3(at3.x, at12.y, layer), 0.0).rgb;
    const mediump vec3 ct = textureLod(u_history, vec3(at12.x, at0.y, layer), 0.0).rgb, cb = textureLod(u_history, vec3(at12.x, at3.y, layer), 0.0).rgb;
    sum += cl * l + cr * r + ct * t + cb * b;
    return max(sum / (m + l + r + t + b), vec3(0.0));
}

// How many frames are in the history since what moves uncovered it: 0..7 (7: enough, or nothing has uncovered it), in the sign of the depth's square root and its half float's last two bits (0.4% of the depth at the most).
highp float aged(highp float depth, uint age) {
    const highp float d = unpackHalf2x16((packHalf2x16(vec2(sqrt(depth), 0.0)) + 2u) & 0x7ffcu | (age & 3u)).x;
    return age < 4u ? -d : d;
}
// (6 there: something was laid over it in the last frame.)
uint age_of(highp float a) { return (packHalf2x16(vec2(abs(a), 0.0)) & 3u) + (a < 0.0 ? 0u : 4u); }

#define LOOK(x, y) texelFetch(u_color, ivec3(clamp(here + ivec2(x, y), ivec2(part.xy), ivec2(part.zw)), v_layer), 0)

#ifdef ADDED
#define CORNER(x, y) (adds_to_frame() ? onto_frame(LOOK(x, y).rgb, here + ivec2(x, y)) : LOOK(x, y).rgb)
#else
#define CORNER(x, y) LOOK(x, y).rgb
#endif
mediump vec3 seen(vec3 c) { return to_ycc(sqrt(max(c, vec3(0.0)))); }

void main() {
    const vec2 uv = gl_FragCoord.xy * size.zw;
    const vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0); // (not from the corners: a small triangle's are rounded to a part of a pixel)
#ifdef UPSCALE
    const highp vec2 from = uv * (part.zw - part.xy + 1.0) + up.xy;
    const ivec2 nearby = ivec2(floor(from)), here = nearby + ivec2(part.xy);
    const mediump vec2 off_by = vec2(nearby) + 0.5 - from; // the nearest sample from here
    mediump vec4 own = LOOK(0, 0);
#else
    const ivec2 here = ivec2(gl_FragCoord.xy) + ivec2(part.xy);
    mediump vec4 own = texelFetch(u_color, ivec3(here, v_layer), 0);
#endif
    mediump vec4 n = LOOK(0, -1), s = LOOK(0, 1), e = LOOK(1, 0), w = LOOK(-1, 0);
#ifdef ADDED
    if (adds_to_frame()) {
        own.rgb = onto_frame(own.rgb, here);
        n.rgb = onto_frame(n.rgb, here + ivec2(0, -1)), s.rgb = onto_frame(s.rgb, here + ivec2(0, 1)), e.rgb = onto_frame(e.rgb, here + ivec2(1, 0)), w.rgb = onto_frame(w.rgb, here + ivec2(-1, 0));
    }
#endif
    mediump vec3 y = seen(own.rgb), c = max(from_ycc(y), vec3(0.0));
    // (Smoke goes over what stands still, and the history of that is not its own: less of it is kept there, and only what is near this frame's colors. Else a jet of steam was a blur.)
    const bool wafts = min(own.a, min(min(n.a, s.a), min(e.a, w.a))) < 0.0;
    const mediump vec4 roots = abs(vec4(n.a, s.a, e.a, w.a));
    const highp float middle = own.a;
    highp float depth = middle * middle;
    
    uint age = 7u;
    if (share.z > 0.5) {
        const mediump vec3 yn = seen(n.rgb), ys = seen(s.rgb), ye = seen(e.rgb), yw = seen(w.rgb);
        const mediump vec3 mean = (y + yn + ys + ye + yw) * 0.2;
        const mediump vec3 dy = y - mean, dn = yn - mean, ds = ys - mean, de = ye - mean, dw = yw - mean;
        const mediump vec3 deviation = sqrt((dy * dy + dn * dn + ds * ds + de * de + dw * dw) * 0.2);
        // The samples around weighed by how far from this pixel's middle each was really taken.
#ifdef UPSCALE
        // (Five of them, or with the CORNERS nine: those cost four looks more of what is most of the pass, and add little.)
        const mediump vec4 g = exp(-up.z) * exp(-2.0 * up.z * vec4(-off_by.y, off_by.y, off_by.x, -off_by.x)); // over the nearest one's
        y += yn * g.x + ys * g.y + ye * g.z + yw * g.w;
        mediump float all_of = 1.0 + g.x + g.y + g.z + g.w;
#ifdef CORNERS
        const mediump vec4 k = g.xxyy * g.wzwz; // (a corner's weight: that of the way up or down times that of the way aside)
        y += seen(CORNER(-1, -1)) * k.x + seen(CORNER(1, -1)) * k.y + seen(CORNER(-1, 1)) * k.z + seen(CORNER(1, 1)) * k.w;
        all_of += k.x + k.y + k.z + k.w;
#endif
        y /= all_of;
        const mediump float counts = exp(-up.w * dot(off_by, off_by));
#else
        y = y * near.x + yn * near.y + ys * near.z + ye * near.w + yw * far.x + seen(CORNER(-1, -1)) * corners.x + seen(CORNER(1, -1)) * corners.y +
            seen(CORNER(-1, 1)) * corners.z + seen(CORNER(1, 1)) * corners.w;
        const mediump float counts = 1.0;
#endif
        c = max(from_ycc(y), vec3(0.0));
        // At an edge the nearest around: its history moves with what is in front. (Only there: along a floor the nearest
        // is always the same neighbor, and its little too much motion would add up over the frames blended.)
        const mediump float nearest = max(max(roots.x, roots.y), max(roots.z, roots.w)), farthest = min(min(roots.x, roots.y), min(roots.z, roots.w)), own_ = abs(own.a);
        vec2 beside = vec2(0.0); // (and what moves is looked up there: here its picture may have nothing yet)
        highp float root_ = own_;
        if (nearest > own_ * 1.0488) root_ = nearest, beside = roots.x == nearest ? vec2(0, -1) : roots.y == nearest ? vec2(0, 1) : roots.z == nearest ? vec2(1, 0) : vec2(-1, 0);
        depth = root_ * root_;
        const vec4 last = was_at[v_layer] * vec4(ndc, depth, 1.0);
        vec3 there = last.xyz / last.w;
        const vec3 stood = there;
#ifndef STILL
        if (movers.x > 0.0) there = moved_from(u_movers, movers, uv + beside / (part.zw - part.xy + 1.0), float(v_layer), vec3(ndc, depth), there);
#endif
        // What the test of thin things (below) needs of the frame, worked out before the history is looked at and in half precision: what is kept over those looks takes
        // registers, and with many of them an Adreno works on fewer pixels at once (14 for 8: 6.1 ms of this pass for 4.2).
        mediump vec3 of = vec3(0.0); // the nearest and the farthest that meet here, and this one's own: over the depth looked for
        mediump float slides = 1.0;  // less, the more what is behind slides along what is in front: 0 from two pixels on
        if (thin.x > 0.0) {
            of = vec3(max(own_, nearest), min(own_, farthest), own_) * (1.0 / max(root_, 3e-5));
            of *= of;
            if (of.x > 1.01 * of.z) {
                const highp vec3 behind = last.xyw + was_at[v_layer][2].xyw * (middle * middle - depth);
                slides = 1.0 - smoothstep(0.5, 2.0, length((behind.xy / max(behind.z, 1e-6) - there.xy) * size.xy) * 0.5);
            }
        }
        const vec2 was = vec2(there.x, -there.y) * 0.5 + 0.5;
        const mediump float moving = min(length((was - uv) * size.xy) * motion.y, 1.0);
#ifndef STILL
        const mediump float trust = mover ? 1.0 - OWN_MOVES * min(min(length((there.xy - stood.xy) * size.xy), length((there.xy - ndc) * size.xy)) * 0.25, 1.0) : 1.0;
#else
        const mediump float trust = 1.0;
#endif
        if ((last.w > 0.0 || mover) && all(greaterThanEqual(was, vec2(0.0))) && all(lessThanEqual(was, vec2(1.0)))) {
            // The same surface when one of the four depths there is what this one's was.
            const float expected = there.z;
            const vec4 then = textureGather(u_history, vec3(clamp(was * before.xy, vec2(1.0), before.xy - 1.0) * before.zw, float(v_layer)), 3), deep = then * then, off = abs(deep - expected);
            // (Kept as half floats whose last two bits are the age: half a percent of it is lost.)
            const float rounded = kFewest + (mover ? 0.005 * expected : 0.0);
            const highp float apart = max(min(min(off.x, off.y), min(off.z, off.w)) - rounded, 0.0) / max(expected, 1e-7);
            mediump float same = depth > 0.0 ? 1.0 - smoothstep(0.02, 0.06, apart) : 0.0, fresh = share.y;
            const bool moves = mover;
            if (relit) screen = 0.3; //
            if (moves) same = 1.0 - smoothstep(0.004, 0.015, apart); // (what moves passes close before itself: an arm, a lapel)
            // What is thinner than a pixel is in some frames and not in others, by the jitter, and so is what is behind it: grass, a mast. The history there is a mix
            // of both, and either's. It counts as this pixel's own if its depths are no nearer and no farther than what meets here now.
            // (Behind, and all that was here in front: something wide may have gone by, and would leave a trail. Only what slides over what is behind it does: by
            // how many pixels, their depths say. Grass on its ground hardly does.)
            mediump float meets = 0.0;
            {
                const mediump vec2 ends = vec2(max(max(deep.x, deep.y), max(deep.z, deep.w)), min(min(deep.x, deep.y), min(deep.z, deep.w))) * (1.0 / max(expected, 1e-9)); // the nearest and the farthest of the four, over the one expected
                if (of.x > 1.01 * of.y && ends.x < of.x * 1.02 && ends.y >= of.y * 0.98) meets = thin.x * (of.x > 1.01 * of.z && ends.y > of.z * 1.02 ? slides : 1.0);
            }
#ifndef STILL
            if (left.x > 0.0) {
                // What a mover was in front of in the last frame: next to nothing of the history there is this surface's, though one
                // of the four depths may be, or all of them if the mover is seen through (the card's print over a hand). Only by movers:
                // elsewhere all is as it was. Behind one that is still there, it goes on being seen through it.
                const vec4 before_it = textureGather(u_left, vec3(clamp(was * left.xy, vec2(1.0), left.xy - 1.0) * left.zw, float(v_layer)), 3);
                // (Of the sky what is expected may come out a little below 0: nothing at all, 0, is not in front of that.)
                bool covered = meets == 0.0 && any(greaterThan(before_it * before_it, vec4((moves ? 1.03 : 1.02) * max(expected, 0.0))));
                // (That picture is coarse: its texels reach some pixels past what moved. But a solid thing's depth is in the history, in full detail: with nothing nearer
                // there it was beside. Nearer in some of the four: an edge, or a leaf that comes and goes with the jitter; that history counts on, held to the colors
                // around it. Only with all of them nearer was this uncovered. Else a seam around all that moves, and grass all over, began anew in each frame.)
                if (covered && all(greaterThanEqual(before_it, vec4(0.0)))) {
                    const bvec4 nearer = greaterThan(deep, vec4(1.02 * max(expected, 0.0) + kFewest));
                    covered = all(nearer);
                    if (any(nearer) && !covered) same = 0.5 * thin.x, fresh = 0.2;
                }
                // (Of a solid thing that lay on this surface, about as deep, the depths do not tell: there the one texel this was in does.)
                if (!moves && !covered && screen == 0.0 && meets == 0.0) {
                    const vec4 on_it = texelFetch(u_left, ivec3(clamp(was * left.xy, vec2(0.0), left.xy - 1.0), v_layer), 0);
                    covered = on_it.w > 0.0 && on_it.z < 1.5 && abs(on_it.w * on_it.w - expected) < 0.02 * expected; // (else a screen)
                }
                if (covered) same = 0.0, fresh = 0.8, age = 0u;
            }
#endif
            same = max(same, meets);
            // What was uncovered a moment ago: each new frame counts for as much as each of those since, not for a tenth. Else that first one, and its steps, stayed for half a second.
            mediump float young = 0.0;
            bool was_laid = false;
            if (age != 0u) {
                const float least = min(min(off.x, off.y), min(off.z, off.w));
                age = age_of(off.x == least ? then.x : off.y == least ? then.y : off.z == least ? then.z : then.w);
                was_laid = age == 6u && share.z < 1.5;
                age = age >= 5u ? 7u : age + 1u;
                if (age < 7u) young = 1.0 / float(age + 1u);
            }
            const mediump float still = (relit ? 0.0 : 1.0) * (wafts ? fract(motion.z) * same : was_laid ? 0.0 : same) * mix(1.0, motion.w, moving) * trust;
            const mediump vec3 most = deviation * mix(reach.y, reach.x, still) + reach.z * still;
            const mediump vec3 held = clamp(to_ycc(history_at(was)), mean - most, mean + most);
            c = max(from_ycc(mix(held, y, mix(fresh, max(mix(share.x * (wafts ? floor(motion.z) : 1.0) * counts, motion.x, moving), max(screen, young)), same))), vec3(0.0));
        }
    }
#ifndef HISTORY_ALONE
    mediump vec3 light = c * c;
#ifdef ADDED
    light = onto_shown(light, uv, middle * middle);
#endif
    o_color = vec4(share.w > 0.5 ? light : pow(light, vec3(1.0 / 2.2)), 1.0);
#endif
    // (What was laid here is gone in the next frame, a spark or the edge of a jet: the history, trusted, showed it for many more.)
    o_history = vec4(c, aged(depth, wafts && age == 7u ? 6u : age));
}
