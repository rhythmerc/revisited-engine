#include "render/moving_parts.h"

#include <algorithm>

namespace gt3r::render {
namespace {

float side(int cell) { return float(cell) * 2 / float(ViewCells::kCells) - 1; }

// What of a convex outline is on one side of a line along an axis.
void cut(Outline2& of, int axis, float at, bool above) {
    Outline2 out;
    const size_t a = size_t(axis), b = 1 - a;
    for (size_t k = 0; k < of.size(); k++) {
        const auto &p = of[k], &q = of[(k + 1) % of.size()];
        const float dp = above ? p[a] - at : at - p[a], dq = above ? q[a] - at : at - q[a];
        if (dp >= 0) out.push_back(p);
        if ((dp > 0 && dq < 0) || (dp < 0 && dq > 0)) {
            std::array<float, 2> c{};
            c[a] = at, c[b] = p[b] + (q[b] - p[b]) * (dp / (dp - dq));
            out.push_back(c);
        }
    }
    of = std::move(out);
}

} // namespace

ViewCells view_cells(const Outline2 (&outline)[2], int views) {
    ViewCells out;
    const auto add = [&](const Outline2 (&part)[2], int column, int row) {
        const size_t most = std::max(part[0].size(), views > 1 ? part[1].size() : 0);
        for (size_t k = 2; k < most; k++) for (const size_t c : {size_t(0), k - 1, k}) {
            const auto at = [&](int v) { return k < part[v].size() ? part[v][c] : std::array<float, 2>{-2, -2}; }; // (else of no size)
            const auto l = at(0), r = at(views > 1 ? 1 : 0);
            out.corners.push_back({{l[0], l[1], r[0], r[1]}, {float(column), float(row)}});
        }
    };
    add(outline, 0, 0);
    out.whole = unsigned(out.corners.size());
    for (int row = 0; row < ViewCells::kCells; row++) for (int column = 0; column < ViewCells::kCells; column++) {
        Outline2 part[2];
        for (int v = 0; v < views; v++) {
            part[v] = outline[v];
            cut(part[v], 0, side(column), true), cut(part[v], 0, side(column + 1), false);
            cut(part[v], 1, -side(row + 1), true), cut(part[v], 1, -side(row), false);
        }
        add(part, column, row);
    }
    return out;
}

} // namespace gt3r::render
