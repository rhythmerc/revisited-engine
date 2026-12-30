#pragma once

// Fewer triangles for a mesh seen from far off, over the mesh's own vertices.

#include "render/math3d.h"

#include <cstdint>
#include <span>
#include <vector>

namespace gt3r::render {

// `triangles` (three of `points` each) with the points in each cube of a grid `cell` wide taken as one of them, the one
// nearest to their mean, and without the triangles that have no area left or are there already. Nothing moves by more
// than the cube's diagonal. Triangles with a point past the end are left out. `cell` of 0 or less: as they are.
std::vector<std::uint32_t> simplified(std::span<const Vec3> points, std::span<const std::uint32_t> triangles, float cell);

} // namespace gt3r::render
