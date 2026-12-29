#pragma once

// What of an eye's picture its lens shows (XR_KHR_visibility_mask): the headset's corners are drawn for nobody. An outline of it, a little
// larger than the lens has it, inside which the dear passes are drawn and outside which nothing is. docs/dev/RENDERING.md, "Temporal upscaling".

#include "render/math3d.h"

#include <SDL3/SDL_stdinc.h>

#include <array>
#include <vector>

namespace gt3r::render {

struct Lenses {
    static constexpr int kSides = 32;
    // Its corners, going round (some may be the same), and a place within: in tangents of the angles from straight ahead, y up.
    struct Outline { float middle[2] = {}, at[kSides][2] = {}; bool known = false; };
    // About these triangles (three corners each, in those tangents), as seen from their middle; no more corners than fit, and nothing of them is outside.
    static Outline around(const std::vector<std::array<float, 2>>& triangles);
    static Outline round(float reach); // a circle, to try it without a headset

    // One measured from a headset's own screenshots, for one whose runtime does not say: by the left eye's tangents.
    // Not known: none was measured of a headset that sees just so far.
    static Lenses measured(float left, float right, float down, float up);

    static constexpr int kWays = 128;
    static Outline traced(const float (&middle)[2], const float (&reach)[kWays]); // by how far it goes each way, from the right and round to the left

    Outline eyes[2];
    bool known() const { return eyes[0].known && eyes[1].known; }

    // As the shader has it (lenses.vert): corner by corner both eyes' in clip space, the last their middles; and how it is drawn.
    struct Numbers {
        float at[kSides + 1][4] = {};
        float how[4] = {}; // 1: there is an outline, else all of the view; its depth
    };
    // For these projections (of the view's space, looking along -z); `wider`: tangents more on every side.
    Numbers numbers(const Mat4 (&projection)[2], float wider, float depth) const;
    static constexpr Uint32 kInside = kSides * 3, kOutside = kSides * 6; // corners to draw: the inside from 0 on, what is around it from kInside on
    static float share(const Numbers& of); // how much of the view (both eyes') is inside
};

} // namespace gt3r::render
