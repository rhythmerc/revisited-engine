#pragma once

// Fewer fragments shaded away from the middle of each eye's view (foveation), by density maps of our own: an XR runtime's
// are for the whole of its pictures, these for the part of one that is drawn. docs/dev/VR.md, "Foveation".

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <vector>

namespace gt3r::render {

class GpuContext;

// What an eye sees, by tangents of the angles from straight ahead, all of them positive.
struct EyeReach { float left = 1, right = 1, down = 1, up = 1; };

// How far from straight ahead (tangents) the density falls: from the first on half as many fragments (halved across at the
// sides, down above and below), from the second on a quarter, from the third on a sixteenth.
struct Fovea {
    float half = 0, quarter = 0, sixteenth = 0;
    static Fovea level(int strength); // 1: little, 2, 3: much
    bool operator==(const Fovea&) const = default;
};

// A layer of a map, two bytes a texel (across, down; 255: all): of a picture of `width` x `height` pixels with the eye's view
// over `part`, a texel for `texel` x `texel` pixels, as densely shaded as the point of it nearest to straight ahead asks for.
std::vector<std::uint8_t> density_map(int width, int height, int texel, const SDL_Rect& part, const EyeReach& eye, const Fovea& fovea);
// How much of the part's fragments such a map has shaded.
float density_share(const std::vector<std::uint8_t>& map, int width, int texel, const SDL_Rect& part);

class DensityMaps {
public:
    // For pictures of this size with two layers, one an eye. Throws std::runtime_error.
    DensityMaps(GpuContext& gpu, int width, int height);
    ~DensityMaps();
    DensityMaps(const DensityMaps&) = delete;
    DensityMaps& operator=(const DensityMaps&) = delete;

    static bool available(GpuContext& gpu); // else: no pipeline may ask for a density map either

    // The next pass of `cmd` is shaded by one for this part; its pipelines are made for that
    // (SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN). A new part's map is made at once, and waited
    // for; the last few are kept. False: SDL_GetError().
    bool use(SDL_GPUCommandBuffer* cmd, const SDL_Rect& part, const EyeReach (&eyes)[2], const Fovea& fovea);
    float share() const { return share_; } // of the last one used, both eyes

private:
    struct Made { SDL_Rect part{}; EyeReach eyes[2]; Fovea fovea; SDL_GPUTexture* map = nullptr; float share = 1; std::uint64_t used = 0; };
    SDL_GPUTexture* make(const SDL_Rect& part, const EyeReach (&eyes)[2], const Fovea& fovea, float& share);
    GpuContext& gpu_;
    int width_, height_, texel_ = 32;
    std::vector<Made> made_;
    std::uint64_t uses_ = 0;
    float share_ = 1;
};

} // namespace gt3r::render
