#pragma once

// A view divided into cells, so that a pass can have a dearer shader only where something moves by itself (render/temporal.*). Which cells those are
// only the GPU knows: shaders/parts.vert leaves out the others.

#include <array>
#include <vector>

namespace gt3r::render {

using Outline2 = std::vector<std::array<float, 2>>; // convex, going round; in normalized device coordinates, y up

struct ViewCells {
    static constexpr int kCells = 24; // a side
    struct Corner { // as parts.vert has it
        float at[4];   // the left eye's x and y, the right eye's (the same with one view)
        float cell[2]; // its column and row, from the top left
        bool operator==(const Corner&) const = default;
    };
    std::vector<Corner> corners; // of triangles: first all of the outline undivided, then cell by cell
    unsigned whole = 0;          // how many of them are the first
};
// Each point within an outline is in one triangle of its eye's, of either kind.
ViewCells view_cells(const Outline2 (&outline)[2], int views);

} // namespace gt3r::render
