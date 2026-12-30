#pragma once

// A view divided into where something moves by itself and where nothing does, so that a pass can have a dearer shader only for the
// first (render/temporal.*). On the CPU, from balls around what moves: rectangles of whole cells, cut to a convex outline.

#include "render/math3d.h"

#include <array>
#include <span>
#include <vector>

namespace gt3r::render {

struct Ball { Vec3 middle; float radius = 0; }; // in the world: all of a thing is in it

struct Box { // in normalized device coordinates, y up
    float x0 = -1, y0 = -1, x1 = 1, y1 = 1; // all of the view
    Box grown(float x, float y) const { return {x0 - x, y0 - y, x1 + x, y1 + y}; }
};
Box box_of(const Ball& ball, const Mat4& view_proj); // holds all that is seen of it
// Where what lay in `box` is after `to` (clip space to clip space), if its depth was one of 0..`nearest`.
Box box_after(const Box& box, const Mat4& to, float nearest);

using Outline2 = std::vector<std::array<float, 2>>; // convex, going round

struct MovingParts {
    static constexpr int kCells = 24; // a side
    // Triangles, three corners each: the left eye's x and y, the right eye's (the same with one view). First those where nothing moves.
    std::vector<std::array<float, 4>> corners;
    unsigned still = 0; // how many of the corners are of those
    float share = 0;    // of the cells: how many have something that moves (the larger of the eyes')
};
// `moving`, `outline`: by eye. Each point within an outline is in one triangle of its eye's.
MovingParts moving_parts(const std::vector<Box> (&moving)[2], const Outline2 (&outline)[2], int views);

} // namespace gt3r::render
