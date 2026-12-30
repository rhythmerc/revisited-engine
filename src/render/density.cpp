#include "render/density.h"

#include "render/gpu_context.h"

#ifdef SDL_PROP_GPU_TEXTURE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN
#include <SDL3/SDL_openxr.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace gt3r::render {

namespace {

constexpr std::size_t kKept = 12; // maps

bool same(const EyeReach& a, const EyeReach& b) {
    const auto near = [](float x, float y) { return std::abs(x - y) < 0.001f; };
    return near(a.left, b.left) && near(a.right, b.right) && near(a.down, b.down) && near(a.up, b.up);
}

} // namespace

Fovea Fovea::level(int strength) {
    if (strength <= 1) return {0.75f, 1.0f, 1.5f};
    if (strength == 2) return {0.55f, 0.8f, 1.2f};
    return {0.4f, 0.6f, 0.9f};
}

std::vector<std::uint8_t> density_map(int width, int height, int texel, const SDL_Rect& part, const EyeReach& eye, const Fovea& fovea) {
    const int across = (width + texel - 1) / texel, down = (height + texel - 1) / texel;
    std::vector<std::uint8_t> map(std::size_t(across) * std::size_t(down) * 2, 255);
    const float wide = (eye.left + eye.right) / float(part.w), high = (eye.up + eye.down) / float(part.h); // tangents a pixel
    for (int y = 0; y < down; y++) for (int x = 0; x < across; x++) {
        // The texel's edges, and its point nearest to straight ahead.
        const float l = float(x * texel - part.x) * wide - eye.left, t = float(y * texel - part.y) * high - eye.up;
        const float nx = std::clamp(0.0f, l, l + float(texel) * wide), ny = std::clamp(0.0f, t, t + float(texel) * high);
        const float away = std::hypot(nx, ny);
        std::uint8_t* const d = &map[(std::size_t(y) * std::size_t(across) + std::size_t(x)) * 2];
        if (away >= fovea.sixteenth) d[0] = d[1] = 63; // (just under: a device rounds towards more)
        else if (away >= fovea.quarter) d[0] = d[1] = 127;
        else if (away >= fovea.half) d[std::abs(nx) >= std::abs(ny) ? 0 : 1] = 127;
    }
    return map;
}

float density_share(const std::vector<std::uint8_t>& map, int width, int texel, const SDL_Rect& part) {
    const int across = (width + texel - 1) / texel;
    double sum = 0;
    for (int y = part.y; y < part.y + part.h; y++) for (int x = part.x; x < part.x + part.w; x++) {
        const std::uint8_t* const d = &map[(std::size_t(y / texel) * std::size_t(across) + std::size_t(x / texel)) * 2];
        sum += std::min(1.0, d[0] / 254.0) * std::min(1.0, d[1] / 254.0);
    }
    return float(sum / (double(part.w) * double(part.h)));
}

bool DensityMaps::available([[maybe_unused]] GpuContext& gpu) {
#ifdef SDL_PROP_GPU_TEXTURE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN
    return SDL_GetBooleanProperty(SDL_GetGPUDeviceProperties(gpu.device()), SDL_PROP_GPU_DEVICE_FRAGMENT_DENSITY_MAP_BOOLEAN, false);
#else
    return false;
#endif
}

DensityMaps::DensityMaps(GpuContext& gpu, int width, int height) : gpu_(gpu), width_(width), height_(height) {
    if (!available(gpu)) throw std::runtime_error("the device has no fragment density maps");
#ifdef SDL_PROP_GPU_DEVICE_FRAGMENT_DENSITY_TEXEL_NUMBER
    texel_ = std::max(8, int(SDL_GetNumberProperty(SDL_GetGPUDeviceProperties(gpu.device()), SDL_PROP_GPU_DEVICE_FRAGMENT_DENSITY_TEXEL_NUMBER, 32)));
#endif
}

DensityMaps::~DensityMaps() {
    for (const Made& m : made_) SDL_ReleaseGPUTexture(gpu_.device(), m.map);
}

SDL_GPUTexture* DensityMaps::make([[maybe_unused]] const SDL_Rect& part, [[maybe_unused]] const EyeReach (&eyes)[2], [[maybe_unused]] const Fovea& fovea, [[maybe_unused]] float& share) {
#ifdef SDL_PROP_GPU_TEXTURE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN
    SDL_GPUDevice* const device = gpu_.device();
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY, info.format = SDL_GPU_TEXTUREFORMAT_R8G8_UNORM, info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = Uint32((width_ + texel_ - 1) / texel_), info.height = Uint32((height_ + texel_ - 1) / texel_), info.layer_count_or_depth = 2, info.num_levels = 1;
    info.props = SDL_CreateProperties();
    SDL_SetBooleanProperty(info.props, SDL_PROP_GPU_TEXTURE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN, true);
    SDL_GPUTexture* map = SDL_CreateGPUTexture(device, &info);
    SDL_DestroyProperties(info.props);
    const Uint32 layer = info.width * info.height * 2;
    const SDL_GPUTransferBufferCreateInfo room{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, layer * 2, 0};
    SDL_GPUTransferBuffer* const up = map ? SDL_CreateGPUTransferBuffer(device, &room) : nullptr;
    auto* const bytes = up ? static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device, up, false)) : nullptr;
    SDL_GPUFence* fence = nullptr;
    if (bytes) {
        share = 0;
        for (int k = 0; k < 2; k++) {
            const auto one = density_map(width_, height_, texel_, part, eyes[k], fovea);
            std::memcpy(bytes + std::size_t(k) * layer, one.data(), one.size());
            share += density_share(one, width_, texel_, part) / 2;
        }
        SDL_UnmapGPUTransferBuffer(device, up);
        if (SDL_GPUCommandBuffer* const cmd = SDL_AcquireGPUCommandBuffer(device)) {
            SDL_GPUCopyPass* const pass = SDL_BeginGPUCopyPass(cmd);
            for (Uint32 k = 0; k < 2; k++) {
                const SDL_GPUTextureTransferInfo from{up, k * layer, info.width, info.height};
                SDL_GPUTextureRegion to{};
                to.texture = map, to.layer = k, to.w = info.width, to.h = info.height, to.d = 1;
                SDL_UploadToGPUTexture(pass, &from, &to, false);
            }
            SDL_EndGPUCopyPass(pass);
            fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        }
    }
    // (The device may read it when a pass is written down, not when it is drawn.)
    const bool there = fence && SDL_WaitForGPUFences(device, true, &fence, 1);
    if (fence) SDL_ReleaseGPUFence(device, fence);
    if (up) SDL_ReleaseGPUTransferBuffer(device, up);
    if (!there && map) SDL_ReleaseGPUTexture(device, map), map = nullptr;
    return map;
#else
    return nullptr;
#endif
}

bool DensityMaps::use([[maybe_unused]] SDL_GPUCommandBuffer* cmd, const SDL_Rect& part, const EyeReach (&eyes)[2], const Fovea& fovea) {
    auto m = std::ranges::find_if(made_, [&](const Made& a) { return SDL_RectsEqual(&a.part, &part) && a.fovea == fovea && same(a.eyes[0], eyes[0]) && same(a.eyes[1], eyes[1]); });
    if (m == made_.end()) {
        Made fresh{part, {eyes[0], eyes[1]}, fovea};
        if (!(fresh.map = make(part, eyes, fovea, fresh.share))) return false;
        if (made_.size() >= kKept) {
            const auto oldest = std::ranges::min_element(made_, {}, &Made::used);
            SDL_ReleaseGPUTexture(gpu_.device(), oldest->map), made_.erase(oldest);
        }
        m = made_.insert(made_.end(), fresh);
    }
    m->used = ++uses_, share_ = m->share;
#ifdef SDL_PROP_GPU_TEXTURE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN
    return SDL_UseGPUXRFragmentDensityMap(cmd, m->map);
#else
    return false;
#endif
}

} // namespace gt3r::render
