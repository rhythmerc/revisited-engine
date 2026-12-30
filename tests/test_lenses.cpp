// What the lenses show (render/lenses.h).
#include "test_framework.h"

#include "render/lenses.h"

#include <cmath>

using namespace gt3r::render;

namespace {
std::vector<std::array<float, 2>> disc(float x, float y, float wide, float high, int sides) {
    std::vector<std::array<float, 2>> out;
    for (int k = 0; k < sides; k++) {
        const float a = 6.2831853f * float(k) / float(sides), b = 6.2831853f * float(k + 1) / float(sides);
        out.insert(out.end(), {{x, y}, {x + wide * std::cos(a), y + high * std::sin(a)}, {x + wide * std::cos(b), y + high * std::sin(b)}});
    }
    return out;
}
bool within(const Lenses::Numbers& n, int e, float x, float y) {
    bool in = false;
    for (int k = 0; k < Lenses::kSides; k++) {
        const float *a = n.at[k] + e * 2, *b = n.at[(k + 1) % Lenses::kSides] + e * 2;
        if ((a[1] > y) != (b[1] > y) && x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0]) in = !in;
    }
    return in;
}
}

TEST(lenses_nothing_lost) { // all that a lens shows is inside, whatever its shape, in a view that is not even
    const Mat4 p[2] = {frustum(-1.38f, 0.84f, -1.43f, 0.97f, 0.05f, 2000), frustum(-0.84f, 1.38f, -1.43f, 0.97f, 0.05f, 2000)};
    for (const int sides : {4, 7, 33, 90}) {
        const auto left = disc(-0.27f, -0.23f, 1.05f, 1.15f, sides), right = disc(0.27f, -0.23f, 1.05f, 1.15f, sides);
        Lenses l;
        l.eyes[0] = Lenses::around(left), l.eyes[1] = Lenses::around(right);
        CHECK(l.known());
        const auto n = l.numbers(p, 0.01f, 1);
        int lost = 0;
        for (int e = 0; e < 2; e++) for (const auto& c : e ? right : left) {
            const float lo = e ? -0.84f : -1.38f, hi = e ? 1.38f : 0.84f;
            lost += !within(n, e, (2 * c[0] - hi - lo) / (hi - lo), (2 * c[1] - 0.97f + 1.43f) / (0.97f + 1.43f));
        }
        CHECK(lost == 0);
        CHECK(Lenses::share(n) > 0.4f && Lenses::share(n) < 0.95f);
        CHECK(Lenses::share(l.numbers(p, 0.1f, 1)) > Lenses::share(n));
    }
}

TEST(lenses_measured) { // of the Quest 3 alone, and its right eye's is its left's turned over
    CHECK(!Lenses::measured(-1, 1, -1, 1).known());
    CHECK(!Lenses::measured(-1.40f, 0.8391f, -1.4281f, 0.9657f).known());
    const Lenses l = Lenses::measured(-1.3764f, 0.8391f, -1.4281f, 0.9657f);
    CHECK(l.known());
    const Mat4 p[2] = {frustum(-1.3764f, 0.8391f, -1.4281f, 0.9657f, 0.05f, 2000), frustum(-0.8391f, 1.3764f, -1.4281f, 0.9657f, 0.05f, 2000)};
    const auto n = l.numbers(p, 0, 1);
    for (float x = -0.95f; x < 1; x += 0.1f) for (float y = -0.95f; y < 1; y += 0.1f) CHECK(within(n, 0, x, y) == within(n, 1, -x, y));
    CHECK(Lenses::share(n) > 0.85f && Lenses::share(n) < 0.92f);
    std::printf("lenses of a Quest 3: %.3f, with 0.04 to spare %.3f\n", double(Lenses::share(n)), double(Lenses::share(l.numbers(p, 0.04f, 1))));
}

TEST(lenses_unknown) { // no mesh, or one that makes no sense: all of the view
    const Mat4 p[2] = {frustum(-1, 1, -1, 1, 0.05f, 2000), frustum(-1, 1, -1, 1, 0.05f, 2000)};
    CHECK(!Lenses::around({}).known);
    CHECK(!Lenses::around({{0, 0}, {0, 0}, {0, 0}}).known);
    CHECK(!Lenses::around({{0, 0}, {NAN, 0}, {0, 1}}).known);
    Lenses l;
    l.eyes[0] = Lenses::round(1);
    CHECK(!l.known());
    CHECK(Lenses::share(l.numbers(p, 0, 1)) == 1);
    l.eyes[1] = Lenses::round(1);
    CHECK(std::abs(Lenses::share(l.numbers(p, 0, 1)) - 0.785f) < 0.01f);
}
