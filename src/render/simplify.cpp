#include "render/simplify.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace gt3r::render {

namespace {

struct Hash {
    std::size_t operator()(const std::array<std::int64_t, 3>& k) const {
        return std::size_t(std::uint64_t(k[0]) * 0x9e3779b97f4a7c15ull ^ std::uint64_t(k[1]) * 0xc2b2ae3d27d4eb4full ^ std::uint64_t(k[2]) * 0x165667b19e3779f9ull);
    }
};

struct Cube { Vec3 sum; std::uint32_t points = 0, best = 0; float off = INFINITY; };

} // namespace

std::vector<std::uint32_t> simplified(std::span<const Vec3> points, std::span<const std::uint32_t> triangles, float cell) {
    std::vector<std::uint32_t> out;
    if (cell <= 0) return out.assign(triangles.begin(), triangles.end()), out;
    constexpr std::uint32_t kNone = ~0u;
    std::vector<std::uint32_t> in(points.size(), kNone); // which cube each point is in; only of those used
    std::unordered_map<std::array<std::int64_t, 3>, std::uint32_t, Hash> numbers;
    std::vector<Cube> cubes;
    for (const std::uint32_t p : triangles) {
        if (p >= points.size() || in[p] != kNone) continue;
        const Vec3 at = points[p];
        const auto [i, is_new] = numbers.try_emplace({std::int64_t(std::floor(at.x / cell)), std::int64_t(std::floor(at.y / cell)), std::int64_t(std::floor(at.z / cell))}, std::uint32_t(cubes.size()));
        if (is_new) cubes.emplace_back();
        Cube& c = cubes[in[p] = i->second];
        c.sum = c.sum + at, c.points++;
    }
    for (std::uint32_t p = 0; p < points.size(); p++) {
        if (in[p] == kNone) continue;
        Cube& c = cubes[in[p]];
        const Vec3 d = points[p] - c.sum * (1.0f / float(c.points));
        if (const float off = d.x * d.x + d.y * d.y + d.z * d.z; off < c.off) c.off = off, c.best = p;
    }
    std::unordered_set<std::array<std::int64_t, 3>, Hash> there;
    for (std::size_t t = 0; t + 3 <= triangles.size(); t += 3) {
        const std::uint32_t *const p = &triangles[t];
        if (p[0] >= points.size() || p[1] >= points.size() || p[2] >= points.size()) continue;
        std::array<std::int64_t, 3> k{in[p[0]], in[p[1]], in[p[2]]};
        if (k[0] == k[1] || k[1] == k[2] || k[2] == k[0]) continue;
        std::rotate(k.begin(), std::min_element(k.begin(), k.end()), k.end()); // (the side it faces stays)
        if (there.insert(k).second) for (const std::int64_t c : k) out.push_back(cubes[std::size_t(c)].best);
    }
    return out;
}

} // namespace gt3r::render
