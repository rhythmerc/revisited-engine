// An index buffer for a mesh without one (render/weld.h).

#include "test_framework.h"

#include "render/weld.h"

#include <cstring>

using gt3r::render::welded;

namespace {

struct Corner { float x, y; std::uint32_t unused, tile; };
std::span<const std::byte> bytes(const std::vector<Corner>& c) { return std::as_bytes(std::span(c)); }

} // namespace

TEST(weld_shares_corners_that_are_the_same) {
    const std::vector<Corner> square{{0, 0, 1, 5}, {1, 0, 1, 5}, {1, 1, 1, 5}, {0, 0, 2, 5}, {1, 1, 2, 5}, {0, 1, 2, 5}};
    CHECK(welded(bytes(square), sizeof(Corner)).vertices.size() == 6 * sizeof(Corner)); // (each triangle's own in `unused`)
    const auto w = welded(bytes(square), sizeof(Corner), 8, 12);
    CHECK(w.vertices.size() == 4 * sizeof(Corner));
    CHECK((w.indices == std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3}));
}

TEST(weld_keeps_every_corner_as_it_was) {
    std::vector<Corner> many;
    for (std::uint32_t k = 0; k < 3000; k++) many.push_back({float(k * 7 % 31), float(k * 5 % 13), k, k % 3});
    const auto w = welded(bytes(many), sizeof(Corner), 8, 12);
    CHECK(w.indices.size() == many.size() && w.vertices.size() < many.size() * sizeof(Corner));
    bool same = true;
    for (std::size_t k = 0; k < many.size(); k++) {
        Corner c;
        std::memcpy(&c, &w.vertices[w.indices[k] * sizeof(Corner)], sizeof c);
        same = same && c.x == many[k].x && c.y == many[k].y && c.tile == many[k].tile && c.unused == 0;
    }
    CHECK(same);
}

TEST(weld_of_nothing_is_nothing) {
    CHECK(welded({}, 16).indices.empty());
    const std::vector<Corner> one{{0, 0, 0, 0}};
    CHECK(welded(bytes(one), 0).indices.empty());
}
