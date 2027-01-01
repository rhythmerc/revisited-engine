// The view divided into cells (render/moving_parts.h).

#include "test_framework.h"

#include "render/moving_parts.h"

#include <cmath>
#include <random>

using namespace gt3r;
using namespace gt3r::render;

namespace {

bool within(const ViewCells::Corner* t, int eye, float x, float y) {
    const auto at = [&](int k, int c) { return t[k].at[eye * 2 + c]; };
    int more = 0, less = 0;
    for (int k = 0; k < 3; k++) {
        const int n = (k + 1) % 3;
        const float s = (at(n, 0) - at(k, 0)) * (y - at(k, 1)) - (at(n, 1) - at(k, 1)) * (x - at(k, 0));
        more += s > 0, less += s < 0;
    }
    return more == 3 || less == 3;
}

} // namespace

TEST(view_cells_cover_the_outline_once) {
    Outline2 outline[2];
    for (int k = 0; k < 32; k++) {
        const float a = float(k) / 32 * 6.2831853f;
        outline[0].push_back({1.1f * std::cos(a) - 0.1f, 1.05f * std::sin(a)}), outline[1].push_back({1.1f * std::cos(a) + 0.1f, 1.05f * std::sin(a)});
    }
    const ViewCells cells = view_cells(outline, 2);
    CHECK(cells.corners.size() % 3 == 0 && cells.whole == 30 * 3 && cells.corners.size() <= 8192);
    std::mt19937 random(7);
    std::uniform_real_distribution<float> any(-0.9999f, 0.9999f);
    int wrong = 0, elsewhere = 0;
    for (int n = 0; n < 4000; n++) {
        const float x = any(random), y = any(random);
        for (int eye = 0; eye < 2; eye++) {
            const float away = std::hypot((x - (eye ? 0.1f : -0.1f)) / 1.1f, y / 1.05f);
            int count = 0;
            for (size_t k = cells.whole; k < cells.corners.size(); k += 3) {
                if (!within(&cells.corners[k], eye, x, y)) continue;
                count++;
                const auto* const cell = cells.corners[k].cell; // (from the top left, and y is up)
                if (int(cell[0]) != int((x + 1) / 2 * ViewCells::kCells) || int(cell[1]) != int((1 - y) / 2 * ViewCells::kCells)) elsewhere++;
            }
            if (away < 0.99f ? count != 1 : away > 1.001f && count != 0) wrong++;
        }
    }
    CHECK(wrong <= 2 && elsewhere <= 2); // (a point may lie on an edge)
}

TEST(view_cells_of_all_of_the_view) {
    const Outline2 all[2] = {{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}, {}};
    const ViewCells cells = view_cells(all, 1);
    CHECK(cells.whole == 6 && cells.corners.size() == 6 + 6 * ViewCells::kCells * ViewCells::kCells);
}
