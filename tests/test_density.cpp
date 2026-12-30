// Density maps for foveated passes (render/density.h).

#include "test_framework.h"

#include "render/density.h"

using namespace gt3r::render;

namespace {

constexpr EyeReach kLeft{1.4f, 0.8f, 1.4f, 1.0f};
const std::uint8_t* at(const std::vector<std::uint8_t>& map, int width, int texel, int x, int y) { return &map[std::size_t(y / texel * ((width + texel - 1) / texel) + x / texel) * 2]; }

} // namespace

TEST(density_is_full_straight_ahead_and_falls_towards_the_edges) {
    const SDL_Rect all{0, 0, 1024, 1024};
    const auto map = density_map(1024, 1024, 32, all, kLeft, Fovea::level(2));
    CHECK(map.size() == 32 * 32 * 2);
    const std::uint8_t* const ahead = at(map, 1024, 32, int(1024 * 1.4 / 2.2), int(1024 * 1.0 / 2.4));
    CHECK(ahead[0] == 255 && ahead[1] == 255);
    const std::uint8_t* const corner = at(map, 1024, 32, 0, 1023);
    CHECK(corner[0] == 63 && corner[1] == 63);
}

TEST(density_is_halved_across_at_the_sides_and_down_above_and_below) {
    const SDL_Rect all{0, 0, 1024, 1024};
    const Fovea wide{0.3f, 9, 9};
    const auto map = density_map(1024, 1024, 32, all, EyeReach{}, wide);
    const std::uint8_t* const side = at(map, 1024, 32, 0, 512);
    CHECK(side[0] == 127 && side[1] == 255);
    const std::uint8_t* const above = at(map, 1024, 32, 512, 0);
    CHECK(above[0] == 255 && above[1] == 127);
}

TEST(density_follows_the_part_that_is_drawn) {
    // The same view over all of a picture and over its middle half shades about the same share.
    const SDL_Rect all{0, 0, 2048, 2048}, half{512, 512, 1024, 1024};
    const float whole = density_share(density_map(2048, 2048, 32, all, kLeft, Fovea::level(3)), 2048, 32, all);
    const float part = density_share(density_map(2048, 2048, 32, half, kLeft, Fovea::level(3)), 2048, 32, half);
    CHECK(whole < 0.6f && part >= whole && part < whole + 0.08f);
}

TEST(density_levels_shade_less_and_less) {
    const SDL_Rect all{0, 0, 1024, 1024};
    const auto share = [&](int level) { return density_share(density_map(1024, 1024, 32, all, kLeft, Fovea::level(level)), 1024, 32, all); };
    CHECK(share(1) < 1 && share(2) < share(1) && share(3) < share(2));
}
