#pragma once
// A pointer's beam and the dot where it ends as flat pictures to lay over everything else a headset shows
// (Session::show_pointer): where they go, and what is on them.

#include "base/bytes.h"
#include "render/math3d.h"

#include <vector>

namespace gt3r::xr {

// A rectangle in space: its picture's right along `x`, its top along `y`, seen from where `z` points (unit, at right angles).
struct PointerQuad {
    render::Vec3 middle, x, y, z;
    float width = 0, height = 0;
    bool shown = false;
};

// The beam from `from` to `to` (its picture's bottom to its top), turned about its own length to face `eyes`. Not shown when
// it has no length, or is seen end on.
PointerQuad beam_quad(const render::Vec3& from, const render::Vec3& to, const render::Vec3& eyes, float width);
// The dot at `at`, facing `eyes`.
PointerQuad dot_quad(const render::Vec3& at, const render::Vec3& eyes, float size);

// The unit quaternion (w, x, y, z) that turns the axes to the quad's.
struct PointerTurn {
    float w = 1, x = 0, y = 0, z = 0;
};
PointerTurn turn_of(const PointerQuad& q);

// Both on one picture, the beam on its left part and the dot on its right: RGBA bytes, premultiplied, in `color` (0..1). The
// beam starts clear at its bottom, and both are soft at their edges, which are clear.
struct PointerPicture {
    static constexpr int kWidth = 64, kHeight = 64;
    static constexpr int kBeamWidth = 16;                // its left columns, of the whole height
    static constexpr int kDotLeft = 24, kDotSize = 40;   // a square from the top
    std::vector<u32> rgba;
};
PointerPicture pointer_picture(const render::Vec3& color);

} // namespace gt3r::xr
