#include "render/moving_parts.h"

#include <algorithm>
#include <cmath>

namespace gt3r::render {
namespace {

constexpr int kCells = MovingParts::kCells;

float side(int cell) { return float(cell) * 2 / float(kCells) - 1; }

struct Point { float x, y, z, w; };
Point through(const Mat4& m, float x, float y, float z) {
    const auto row = [&](int r) { return m.at(r, 0) * x + m.at(r, 1) * y + m.at(r, 2) * z + m.at(r, 3); };
    return {row(0), row(1), row(2), row(3)};
}

struct Bounds {
    Box box{INFINITY, INFINITY, -INFINITY, -INFINITY};
    bool known = true;
    void add(const Point& p) {
        if (!(p.w > 1e-4f)) { known = false; return; } // (behind the eye, or level with it)
        const float x = p.x / p.w, y = p.y / p.w;
        box = {std::min(box.x0, x), std::min(box.y0, y), std::max(box.x1, x), std::max(box.y1, y)};
    }
    Box all() const { return known ? box : Box{}; }
};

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

using Cells = std::array<std::array<bool, kCells>, kCells>; // [row][column]

// Of the cells that are `kind`: rectangles, as wide and then as high as they go, each cut to the outline, in triangles.
void add_parts(const Cells& cells, bool kind, const Outline2& outline, std::vector<std::array<float, 2>>& out) {
    Cells done{};
    for (int r = 0; r < kCells; r++) for (int c = 0; c < kCells; c++) {
        const auto is = [&](int row, int column) { return cells[size_t(row)][size_t(column)] == kind && !done[size_t(row)][size_t(column)]; };
        if (!is(r, c)) continue;
        int c1 = c, r1 = r;
        while (c1 < kCells && is(r, c1)) c1++;
        const auto whole = [&](int row) { for (int k = c; k < c1; k++) if (!is(row, k)) return false; return true; };
        while (r1 < kCells && whole(r1)) r1++;
        for (int y = r; y < r1; y++) for (int x = c; x < c1; x++) done[size_t(y)][size_t(x)] = true;
        Outline2 part = outline;
        cut(part, 0, side(c), true), cut(part, 0, side(c1), false), cut(part, 1, side(r), true), cut(part, 1, side(r1), false);
        for (size_t k = 2; k < part.size(); k++) out.push_back(part[0]), out.push_back(part[k - 1]), out.push_back(part[k]);
    }
}

} // namespace

Box box_of(const Ball& ball, const Mat4& view_proj) {
    Bounds b;
    for (int k = 0; k < 8; k++) {
        const auto at = [&](int bit) { return k >> bit & 1 ? ball.radius : -ball.radius; };
        b.add(through(view_proj, ball.middle.x + at(0), ball.middle.y + at(1), ball.middle.z + at(2)));
    }
    return b.all();
}

Box box_after(const Box& box, const Mat4& to, float nearest) {
    Bounds b;
    for (int k = 0; k < 8; k++) b.add(through(to, k & 1 ? box.x1 : box.x0, k & 2 ? box.y1 : box.y0, k & 4 ? nearest : 0.0f));
    return b.all();
}

MovingParts moving_parts(const std::vector<Box> (&moving)[2], const Outline2 (&outline)[2], int views) {
    MovingParts parts;
    Cells cells[2]{};
    for (int v = 0; v < views; v++) {
        int count = 0;
        for (const Box& b : moving[v]) {
            const auto first = [](float at) { return std::clamp(int(std::floor((std::clamp(at, -2.0f, 2.0f) + 1) / 2 * float(kCells))), 0, kCells); };
            const int x1 = std::min(first(b.x1), kCells - 1), y1 = std::min(first(b.y1), kCells - 1);
            if (b.x1 < -1 || b.y1 < -1 || b.x0 > 1 || b.y0 > 1) continue;
            for (int r = first(b.y0); r <= y1; r++) for (int c = first(b.x0); c <= x1; c++) {
                bool& cell = cells[v][size_t(r)][size_t(c)];
                count += !cell, cell = true;
            }
        }
        parts.share = std::max(parts.share, float(count) / float(kCells * kCells));
    }
    for (const bool kind : {false, true}) {
        std::vector<std::array<float, 2>> of[2];
        for (int v = 0; v < views; v++) add_parts(cells[v], kind, outline[v], of[v]);
        const size_t most = std::max(of[0].size(), of[1].size());
        of[0].resize(most, {-2, -2}); // (triangles of no size)
        if (views > 1) of[1].resize(most, {-2, -2});
        for (size_t k = 0; k < most; k++) {
            const auto &l = of[0][k], &r = of[views > 1 ? 1 : 0][k];
            parts.corners.push_back({l[0], l[1], r[0], r[1]});
        }
        if (!kind) parts.still = unsigned(most);
    }
    return parts;
}

} // namespace gt3r::render
