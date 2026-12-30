// Fewer triangles over a mesh's own vertices (render/simplify.h).

#include "test_framework.h"

#include "render/simplify.h"

#include <cmath>
#include <vector>

using gt3r::render::simplified;
using gt3r::render::Vec3;

namespace {

struct Mesh { std::vector<Vec3> points; std::vector<std::uint32_t> triangles; };

// A square of n x n tiles in the plane z = 0.5, from 0 to 1, facing +z.
Mesh square(int n) {
    Mesh m;
    for (int y = 0; y <= n; y++) for (int x = 0; x <= n; x++) m.points.push_back({float(x) / float(n), float(y) / float(n), 0.5f});
    const auto at = [&](int x, int y) { return std::uint32_t(y * (n + 1) + x); };
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++)
        for (const std::uint32_t i : {at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y), at(x + 1, y + 1), at(x, y + 1)}) m.triangles.push_back(i);
    return m;
}

} // namespace

TEST(simplify_without_a_cell_changes_nothing) {
    const Mesh m = square(4);
    CHECK(simplified(m.points, m.triangles, 0) == m.triangles);
}

TEST(simplify_a_cell_finer_than_the_mesh_keeps_every_triangle) {
    const Mesh m = square(8);
    CHECK(simplified(m.points, m.triangles, 0.01f).size() == m.triangles.size());
}

TEST(simplify_a_square_stays_a_square_with_fewer_triangles) {
    const Mesh m = square(64);
    const auto t = simplified(m.points, m.triangles, 0.125f);
    CHECK(!t.empty());
    CHECK(t.size() * 20 < m.triangles.size());
    float area = 0;
    for (std::size_t i = 0; i < t.size(); i += 3) {
        const Vec3 a = m.points[t[i]], u = m.points[t[i + 1]] - a, v = m.points[t[i + 2]] - a;
        const float twice = u.x * v.y - u.y * v.x;
        CHECK(twice >= -1e-6f); // it still faces +z
        area += twice / 2;
    }
    CHECK(area > 0.7f && area <= 1.001f); // (its edges draw in by less than a cell)
}

TEST(simplify_a_mesh_within_one_cell_is_gone) {
    const Mesh m = square(4);
    CHECK(simplified(m.points, m.triangles, 10).empty());
}

TEST(simplify_leaves_out_points_that_are_not_there) {
    const Mesh m = square(1);
    std::vector<std::uint32_t> t = m.triangles;
    t[4] = 99;
    CHECK(simplified(m.points, t, 0.1f).size() == std::size_t(3));
}
