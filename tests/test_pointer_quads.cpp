// A pointer's beam and dot over what a headset shows (xr/pointer_quads.h).

#include "test_framework.h"
#include "xr/pointer_quads.h"

#include <cmath>

using namespace gt3r;
using render::Vec3;

namespace {

bool near(const Vec3& a, const Vec3& b) { return render::length(a - b) < 1e-4f; }

// The axes turned by the quad's quaternion are the quad's.
bool turns_right(const xr::PointerQuad& q) {
    const xr::PointerTurn t = xr::turn_of(q);
    const render::Mat4 m = render::rotate_quat(t.w, t.x, t.y, t.z);
    return near(m.transform_point({1, 0, 0}), q.x) && near(m.transform_point({0, 1, 0}), q.y) && near(m.transform_point({0, 0, 1}), q.z);
}

} // namespace

TEST(pointer_beam_runs_to_its_end_and_faces_the_eyes) {
    const Vec3 from{0.25f, -0.4f, -0.3f}, eyes{0, 0, 0};
    for (const Vec3 to : {Vec3{0, 0, -1.3f}, Vec3{-0.7f, 0.4f, -1.3f}, Vec3{0.7f, -0.4f, -1.3f}, Vec3{0.25f, 1, -0.3f}, Vec3{0.25f, -2, -0.2f}}) {
        const xr::PointerQuad q = xr::beam_quad(from, to, eyes, 0.008f);
        CHECK(q.shown && q.width == 0.008f);
        CHECK(near(q.middle - q.y * (q.height / 2), from) && near(q.middle + q.y * (q.height / 2), to));
        CHECK(render::dot(q.z, eyes - q.middle) > 0 && std::abs(render::dot(q.x, eyes - q.middle)) < 1e-4f);
        CHECK(near(render::cross(q.x, q.y), q.z) && turns_right(q));
        const xr::PointerQuad d = xr::dot_quad(to, eyes, 0.014f);
        CHECK(d.shown && near(d.middle, to) && near(d.z, render::normalize(eyes - to)) && near(render::cross(d.x, d.y), d.z) && turns_right(d));
    }
    CHECK(!xr::beam_quad(from, from, eyes, 0.008f).shown);
    CHECK(!xr::beam_quad({0, 0, -0.5f}, {0, 0, -1.3f}, eyes, 0.008f).shown); // end on
    CHECK(turns_right(xr::dot_quad({0, 2, 0}, eyes, 0.014f)) && turns_right(xr::dot_quad({0, 0, 2}, eyes, 0.014f)));
}

TEST(pointer_picture_is_clear_at_its_edges) {
    using P = xr::PointerPicture;
    const P p = xr::pointer_picture({0.5f, 0.75f, 1});
    const auto at = [&](int x, int y) { return p.rgba[size_t(y) * P::kWidth + size_t(x)]; };
    CHECK(at(P::kBeamWidth / 2, 0) >> 24 > 200 && at(P::kBeamWidth / 2, P::kHeight - 1) >> 24 < 10);
    CHECK(at(0, 10) == 0 && at(P::kBeamWidth - 1, 10) == 0 && at(P::kBeamWidth + 2, 10) == 0);
    CHECK(at(P::kDotLeft, 0) == 0 && at(P::kDotLeft + P::kDotSize / 2, 0) == 0 && at(P::kDotLeft + P::kDotSize / 2, P::kDotSize / 2) == 0xFFFFBF80u);
}
