#pragma once

// What stands close around a surface: how much of its surroundings is free, and whether something close keeps the light away (contact
// shadows, where a shadow map is too coarse). Made from the depth of the frame before, at a part of its size, and looked up while the next
// frame is drawn: so a forward renderer needs no depth pass before its own. Its noise changes with each frame, for Temporal to even out; most of
// it is evened out here, as Temporal keeps what is bright among noise rather than what is dark.
// The surfaces' directions come from the depth, too, or from a picture the renderer makes beside its colors (kSurface): each surface's
// direction in the world on an octahedron of 87 x 87, and how thin it is, 0..7 (leaves: they hide less of what is behind them), as
// code = (thin * 87 + y) * 87 + x, held in the half float of the bits 1024 + code % 30720, and below zero from 30720 on; 0: not known.
// The picture is of the whole view, whatever part of the depth picture was drawn: a place's in it comes from the view and projection
// of the frame before. Vulkan only. r: how much is free; g: how much of the light is kept away; b: the distance along the view, 0 for none;
// a: where what is free lies, in the world, as a code like kSurface's without the thinness; 0 without a picture of the surfaces.

#include "render/math3d.h"

#include <SDL3/SDL_gpu.h>

#include <cstdint>

namespace gt3r::render {

class GpuContext;

class Occlusion {
public:
    static constexpr SDL_GPUTextureFormat kFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    static constexpr SDL_GPUTextureFormat kSurface = SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
    struct Look {
        float around = 0.75f, strength = 1; // meters, near the eye (twice that from 37 m on, and slowly more); 0..1
        float towards_light = 5;        // meters at most, and a quarter of the distance; 0: no contact shadows
    };
    // How one eye saw the frame: `view` from the world to what `projection` takes; `light`: towards it, in the view's directions.
    struct Eye { Mat4 projection, view; Vec3 light; };
    // `width` x `height`: of its own picture. `views`: 2 for both eyes in one pass (multiview), each in a layer of every picture; throws std::runtime_error
    Occlusion(GpuContext& gpu, int width, int height, int views = 1);
    ~Occlusion();
    Occlusion(const Occlusion&) = delete;
    Occlusion& operator=(const Occlusion&) = delete;
    // `depth`: `width` x `height`, reversed and without an end (0: nothing), to be sampled; `part` of it was drawn, as `eyes` say (one for each view).
    // `surfaces`: as large, or none.
    void make(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* depth, SDL_GPUTexture* surfaces, int width, int height, const SDL_Rect& part, const Eye* eyes, const Look& look);
    SDL_GPUTexture* picture() const { return picture_; }
    static constexpr int kPasses = 3;
    bool made() const { return made_; }

private:
    SDL_GPUDevice* device_;
    int w_, h_, views_;
    bool made_ = false;
    std::uint32_t frame_ = 0;
    SDL_GPUTexture *picture_ = nullptr, *between_ = nullptr;
    SDL_GPUShader *vertex_ = nullptr, *fragment_ = nullptr, *blur_fragment_ = nullptr;
    SDL_GPUGraphicsPipeline *pipeline_ = nullptr, *blur_ = nullptr;
    SDL_GPUSampler* nearest_ = nullptr;
};

} // namespace gt3r::render
