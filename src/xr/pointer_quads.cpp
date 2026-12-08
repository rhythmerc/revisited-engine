#include "xr/pointer_quads.h"

#include <algorithm>
#include <cmath>

namespace gt3r::xr {

using render::Vec3;

PointerQuad beam_quad(const Vec3& from, const Vec3& to, const Vec3& eyes, float width) {
    PointerQuad q;
    q.height = render::length(to - from), q.width = width;
    if (q.height < 1e-3f) return q;
    q.middle = (from + to) * 0.5f;
    q.y = (to - from) * (1.0f / q.height);
    const Vec3 toward = eyes - q.middle, across = toward - q.y * render::dot(toward, q.y);
    if (render::length(across) < 1e-3f) return q;
    q.z = render::normalize(across);
    q.x = render::cross(q.y, q.z);
    q.shown = true;
    return q;
}

PointerQuad dot_quad(const Vec3& at, const Vec3& eyes, float size) {
    PointerQuad q;
    q.middle = at, q.width = q.height = size;
    const Vec3 toward = eyes - at;
    if (render::length(toward) < 1e-3f) return q;
    q.z = render::normalize(toward);
    const Vec3 up = std::abs(q.z.y) < 0.99f ? Vec3{0, 1, 0} : Vec3{0, 0, 1};
    q.x = render::normalize(render::cross(up, q.z));
    q.y = render::cross(q.z, q.x);
    q.shown = true;
    return q;
}

PointerTurn turn_of(const PointerQuad& q) {
    // The rotation matrix whose columns are x, y and z, by its largest diagonal term.
    const float m00 = q.x.x, m10 = q.x.y, m20 = q.x.z, m01 = q.y.x, m11 = q.y.y, m21 = q.y.z, m02 = q.z.x, m12 = q.z.y, m22 = q.z.z;
    const float trace = m00 + m11 + m22;
    if (trace > 0) {
        const float s = 2 * std::sqrt(trace + 1);
        return {s / 4, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s};
    }
    if (m00 > m11 && m00 > m22) {
        const float s = 2 * std::sqrt(1 + m00 - m11 - m22);
        return {(m21 - m12) / s, s / 4, (m01 + m10) / s, (m02 + m20) / s};
    }
    if (m11 > m22) {
        const float s = 2 * std::sqrt(1 + m11 - m00 - m22);
        return {(m02 - m20) / s, (m01 + m10) / s, s / 4, (m12 + m21) / s};
    }
    const float s = 2 * std::sqrt(1 + m22 - m00 - m11);
    return {(m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, s / 4};
}

PointerPicture pointer_picture(const Vec3& color) {
    using P = PointerPicture;
    P p;
    p.rgba.assign(size_t(P::kWidth) * P::kHeight, 0);
    const auto put = [&](int x, int y, float alpha) {
        const auto byte = [&](float v) { return u32(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); };
        p.rgba[size_t(y) * P::kWidth + size_t(x)] =
            byte(color.x * alpha) | byte(color.y * alpha) << 8 | byte(color.z * alpha) << 16 | byte(alpha) << 24;
    };
    const auto smooth = [](float a, float b, float v) {
        const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3 - 2 * t);
    };
    for (int y = 0; y < P::kHeight; ++y)
        for (int x = 0; x < P::kBeamWidth; ++x) {
            const float off = std::abs((float(x) + 0.5f) / P::kBeamWidth * 2 - 1), along = 1 - (float(y) + 0.5f) / P::kHeight;
            const bool edge = x == 0 || x == P::kBeamWidth - 1;
            put(x, y, edge ? 0 : (1 - smooth(0.2f, 0.75f, off)) * 0.9f * smooth(0, 0.25f, along));
        }
    for (int y = 0; y < P::kDotSize; ++y)
        for (int x = 0; x < P::kDotSize; ++x) {
            const float half = P::kDotSize * 0.5f, r = std::hypot(float(x) + 0.5f - half, float(y) + 0.5f - half) / half;
            put(P::kDotLeft + x, y, 1 - smooth(0.7f, 0.92f, r));
        }
    return p;
}

} // namespace gt3r::xr
