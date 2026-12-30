// The view divided by what moves (render/moving_parts.h).

#include "test_framework.h"

#include "render/moving_parts.h"

#include <cmath>
#include <random>

using namespace gt3r;
using namespace gt3r::render;

namespace {

bool within(const std::array<float, 4>* t, int eye, float x, float y) {
    const auto at = [&](int k, int c) { return t[k][size_t(eye * 2 + c)]; };
    int more = 0, less = 0;
    for (int k = 0; k < 3; k++) {
        const int n = (k + 1) % 3;
        const float s = (at(n, 0) - at(k, 0)) * (y - at(k, 1)) - (at(n, 1) - at(k, 1)) * (x - at(k, 0));
        more += s > 0, less += s < 0;
    }
    return more == 3 || less == 3;
}

} // namespace

TEST(moving_parts_cover_the_outline_once) {
    Outline2 outline[2];
    for (int k = 0; k < 32; k++) {
        const float a = float(k) / 32 * 6.2831853f;
        outline[0].push_back({1.1f * std::cos(a) - 0.1f, 1.05f * std::sin(a)}), outline[1].push_back({1.1f * std::cos(a) + 0.1f, 1.05f * std::sin(a)});
    }
    const std::vector<Box> moving[2] = {{{-0.31f, -0.2f, 0.12f, 0.33f}, {0.05f, 0.1f, 0.4f, 0.9f}, {0.7f, -3, 5, -0.8f}}, {{-0.41f, -0.2f, 0.02f, 0.33f}}};
    const MovingParts parts = moving_parts(moving, outline, 2);
    CHECK(parts.corners.size() % 3 == 0 && parts.still % 3 == 0 && parts.still < parts.corners.size());
    CHECK(parts.share > 0.05f && parts.share < 0.4f);
    std::mt19937 random(7);
    std::uniform_real_distribution<float> any(-0.9999f, 0.9999f);
    int wrong = 0, missed = 0;
    for (int n = 0; n < 4000; n++) {
        const float x = any(random), y = any(random);
        for (int eye = 0; eye < 2; eye++) {
            const bool seen = std::hypot((x - (eye ? 0.1f : -0.1f)) / 1.1f, y / 1.05f) < 0.99f, out = std::hypot((x - (eye ? 0.1f : -0.1f)) / 1.1f, y / 1.05f) > 1.001f;
            int still = 0, moves = 0;
            for (size_t k = 0; k < parts.corners.size(); k += 3) if (within(&parts.corners[k], eye, x, y)) (k < parts.still ? still : moves)++;
            if (seen && still + moves != 1) wrong++;
            if (out && still + moves != 0) wrong++;
            for (const Box& b : moving[eye]) if (seen && x > b.x0 && x < b.x1 && y > b.y0 && y < b.y1 && moves != 1) missed++;
        }
    }
    CHECK(wrong <= 2); // (a point may lie on an edge)
    CHECK(missed == 0);
}

TEST(moving_parts_nothing_moves) {
    const Outline2 all[2] = {{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}, {}};
    const std::vector<Box> none[2];
    const MovingParts parts = moving_parts(none, all, 1);
    CHECK(parts.corners.size() == 6 && parts.still == 6 && parts.share == 0);
}

TEST(moving_parts_boxes_hold_what_they_are_of) {
    const Mat4 seen = perspective(1.2f, 1.1f, 0.1f, 500.0f), last = seen * rotate_y(0.36f) * translate({0.04f, 0, -0.03f});
    std::mt19937 random(3);
    std::uniform_real_distribution<float> any(-1, 1);
    const Ball ball{{-2.5f, 0.3f, -5}, 0.8f};
    const Box box = box_of(ball, last);
    CHECK(box.x0 > -1 || box.x1 < 1); // (not all of the view)
    const auto at = [](const Mat4& m, const Vec3& p) {
        const float w = m.at(3, 0) * p.x + m.at(3, 1) * p.y + m.at(3, 2) * p.z + m.at(3, 3);
        const Vec3 t = m.transform_point(p);
        return Vec3{t.x / w, t.y / w, t.z / w};
    };
    int out = 0;
    for (int n = 0; n < 500; n++) {
        Vec3 d{any(random), any(random), any(random)};
        if (length(d) > 1) continue;
        const Vec3 p = at(last, ball.middle + d * ball.radius);
        out += p.x < box.x0 || p.x > box.x1 || p.y < box.y0 || p.y > box.y1;
    }
    CHECK(out == 0);
    const Box ahead = box_after(Box{-0.1f, -0.1f, 0.1f, 0.1f}, Mat4::identity(), 0.5f);
    CHECK(ahead.x0 == -0.1f && ahead.y1 == 0.1f);
    CHECK(box_of({{0, 0, 0}, 1}, seen).x0 == -1); // (the eye is in it: all of the view)
}
