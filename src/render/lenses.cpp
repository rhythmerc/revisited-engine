#include "render/lenses.h"

#include <algorithm>
#include <cmath>

namespace gt3r::render {
namespace {
constexpr float kRound = 6.28318531f;
using Place = std::array<float, 2>;
float turn(const Place& a, const Place& b, const Place& c) { return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]); } // above 0: to the left
}

Lenses::Outline Lenses::traced(const float (&middle)[2], const float (&reach)[kWays]) {
    Outline out;
    std::vector<Place> all;
    for (int k = 0; k < kWays; k++) {
        if (!(reach[k] > 0.1f) || !std::isfinite(reach[k])) return out; // (no lens is so small, or so dented: better all of the view)
        const float a = kRound * float(k) / float(kWays);
        all.push_back({middle[0] + reach[k] * std::cos(a), middle[1] + reach[k] * std::sin(a)});
    }
    // Fewer corners, each time where that adds the least, and never so that it takes anything away: a dent is filled, or a side is left out and the
    // two beside it go on until they meet.
    while (all.size() > size_t(kSides)) {
        const size_t n = all.size();
        size_t which = n;
        bool dent = false;
        float least = 1e9f;
        Place meets{};
        for (size_t k = 0; k < n; k++) {
            const Place &a = all[(k + n - 1) % n], &b = all[k], &c = all[(k + 1) % n], &d = all[(k + 2) % n];
            const float bends = turn(a, b, c);
            if (bends <= 0) {
                if (-bends < least) least = -bends, which = k, dent = true;
                continue;
            }
            const float ux = b[0] - a[0], uy = b[1] - a[1], vx = c[0] - d[0], vy = c[1] - d[1], across = ux * vy - uy * vx;
            if (turn(b, c, d) <= 0 || std::abs(across) < 1e-9f) continue;
            const float t = ((c[0] - b[0]) * vy - (c[1] - b[1]) * vx) / across, s = ((c[0] - b[0]) * uy - (c[1] - b[1]) * ux) / across;
            if (t < 0 || s < 0) continue; // (they part)
            const Place at{b[0] + ux * t, b[1] + uy * t};
            if (const float more = std::abs(turn(b, at, c)); more < least) least = more, which = k, meets = at, dent = false;
        }
        if (which == n) return out;
        if (dent) all.erase(all.begin() + std::ptrdiff_t(which));
        else all[which] = meets, all.erase(all.begin() + std::ptrdiff_t((which + 1) % n));
    }
    for (int k = 0; k < kSides; k++) for (int a = 0; a < 2; a++) out.at[k][a] = all[size_t(k)][size_t(a)];
    out.middle[0] = middle[0], out.middle[1] = middle[1], out.known = true;
    return out;
}

Lenses::Outline Lenses::around(const std::vector<Place>& triangles) {
    float low[2] = {1e9f, 1e9f}, high[2] = {-1e9f, -1e9f}, middle[2], reach[kWays] = {};
    for (const Place& p : triangles) for (int a = 0; a < 2; a++) {
        if (!std::isfinite(p[size_t(a)])) return {};
        low[a] = std::min(low[a], p[size_t(a)]), high[a] = std::max(high[a], p[size_t(a)]);
    }
    if (triangles.size() < 3) return {};
    for (int a = 0; a < 2; a++) middle[a] = (low[a] + high[a]) / 2;
    for (int k = 0; k < kWays; k++) { // the farthest that a line outwards meets a side of one
        const float a = kRound * float(k) / float(kWays), wx = std::cos(a), wy = std::sin(a);
        for (size_t t = 0; t + 2 < triangles.size(); t += 3) for (size_t s = 0; s < 3; s++) {
            const Place &p = triangles[t + s], &q = triangles[t + (s + 1) % 3];
            const float px = p[0] - middle[0], py = p[1] - middle[1], dx = q[0] - p[0], dy = q[1] - p[1], across = wx * dy - wy * dx;
            if (std::abs(across) < 1e-9f) continue;
            const float r = (px * dy - py * dx) / across, along = (px * wy - py * wx) / across;
            if (along >= -1e-4f && along <= 1 + 1e-4f) reach[k] = std::max(reach[k], r);
        }
    }
    float had[kWays];
    std::copy_n(reach, kWays, had);
    for (const Place& p : triangles) { // and a corner between two such lines is inside too
        const float x = p[0] - middle[0], y = p[1] - middle[1], r = std::hypot(x, y);
        if (r < 1e-6f) continue;
        const float at = std::fmod(std::atan2(y, x) / kRound + 1, 1.0f) * float(kWays);
        const int k = int(at) % kWays, next = (k + 1) % kWays;
        const float half = kRound / float(kWays) / 2, side = std::min(had[k], had[next]) * std::cos(half);
        if (r > side) for (const int n : {k, next}) reach[n] = std::max(reach[n], r / std::cos(half));
    }
    return traced(middle, reach);
}

Lenses::Outline Lenses::round(float reach) {
    float all[kWays];
    std::fill_n(all, kWays, reach);
    return traced({0, 0}, all);
}

Lenses Lenses::measured(float left, float right, float down, float up) {
    // A Quest 3's, 2026-12-26: 85.5% of each eye's picture gets to its panels. (Both eyes' together, one of them turned over: they agreed to a field or two of 128.)
    static constexpr float kSees[4] = {-1.3764f, 0.8391f, -1.4281f, 0.9657f};
    static constexpr float kMiddle[2] = {-0.2687f, -0.2312f}, kReach[kWays] = {
        1.056f, 1.094f, 1.118f, 1.127f, 1.138f, 1.152f, 1.175f, 1.179f, 1.202f, 1.218f, 1.247f, 1.287f, 1.305f, 1.362f, 1.397f, 1.449f,
        1.449f, 1.449f, 1.378f, 1.322f, 1.295f, 1.271f, 1.268f, 1.281f, 1.285f, 1.285f, 1.267f, 1.246f, 1.233f, 1.218f, 1.209f, 1.201f,
        1.198f, 1.201f, 1.209f, 1.218f, 1.233f, 1.246f, 1.267f, 1.291f, 1.319f, 1.349f, 1.391f, 1.438f, 1.447f, 1.447f, 1.381f, 1.308f,
        1.262f, 1.195f, 1.157f, 1.135f, 1.116f, 1.115f, 1.117f, 1.131f, 1.149f, 1.149f, 1.147f, 1.138f, 1.138f, 1.127f, 1.118f, 1.112f,
        1.108f, 1.112f, 1.118f, 1.127f, 1.138f, 1.152f, 1.175f, 1.195f, 1.225f, 1.250f, 1.287f, 1.326f, 1.358f, 1.401f, 1.423f, 1.423f,
        1.410f, 1.348f, 1.279f, 1.210f, 1.179f, 1.127f, 1.127f, 1.119f, 1.099f, 1.092f, 1.075f, 1.075f, 1.086f, 1.110f, 1.143f, 1.178f,
        1.198f, 1.201f, 1.209f, 1.218f, 1.233f, 1.246f, 1.267f, 1.291f, 1.319f, 1.349f, 1.391f, 1.438f, 1.487f, 1.519f, 1.519f, 1.500f,
        1.390f, 1.297f, 1.232f, 1.160f, 1.138f, 1.095f, 1.066f, 1.038f, 1.021f, 1.007f, 0.998f, 0.995f, 0.998f, 0.998f, 1.023f, 1.039f};
    const float sees[4] = {left, right, down, up};
    for (int k = 0; k < 4; k++) if (!(std::abs(sees[k] - kSees[k]) < 0.005f)) return {};
    float other[kWays];
    for (int k = 0; k < kWays; k++) other[k] = kReach[(kWays / 2 - k + kWays) % kWays];
    Lenses out;
    out.eyes[0] = traced(kMiddle, kReach), out.eyes[1] = traced({-kMiddle[0], kMiddle[1]}, other);
    return out;
}

Lenses::Numbers Lenses::numbers(const Mat4 (&projection)[2], float wider, float depth) const {
    Numbers out;
    out.how[1] = depth;
    if (!known()) return out;
    out.how[0] = 1;
    for (int e = 0; e < 2; e++) {
        const auto put = [&](float (&to)[4], float x, float y) { // (a place one off, straight ahead)
            const auto& p = projection[e];
            const float w = p.at(3, 0) * x + p.at(3, 1) * y - p.at(3, 2) + p.at(3, 3);
            to[e * 2] = (p.at(0, 0) * x + p.at(0, 1) * y - p.at(0, 2) + p.at(0, 3)) / w, to[e * 2 + 1] = (p.at(1, 0) * x + p.at(1, 1) * y - p.at(1, 2) + p.at(1, 3)) / w;
        };
        const Outline& o = eyes[e];
        for (int k = 0; k < kSides; k++) {
            const float x = o.at[k][0] - o.middle[0], y = o.at[k][1] - o.middle[1], more = 1 + wider / std::max(std::hypot(x, y), 1e-3f);
            put(out.at[k], o.middle[0] + x * more, o.middle[1] + y * more);
        }
        put(out.at[kSides], o.middle[0], o.middle[1]);
    }
    return out;
}

float Lenses::share(const Numbers& of) {
    if (of.how[0] < 0.5f) return 1;
    int inside = 0;
    constexpr int kGrid = 100;
    for (int e = 0; e < 2; e++) for (int i = 0; i < kGrid * kGrid; i++) {
        const float x = (float(i % kGrid) + 0.5f) / kGrid * 2 - 1, y = (float(i / kGrid) + 0.5f) / kGrid * 2 - 1;
        bool in = false; // (how often a line to one side crosses it)
        for (int k = 0; k < kSides; k++) {
            const float *a = of.at[k] + e * 2, *b = of.at[(k + 1) % kSides] + e * 2;
            if ((a[1] > y) != (b[1] > y) && x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0]) in = !in;
        }
        inside += in;
    }
    return float(inside) / (2 * kGrid * kGrid);
}

} // namespace gt3r::render
