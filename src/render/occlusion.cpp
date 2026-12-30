#include "render/occlusion.h"

#include "render/gpu_context.h"
#include "render/shaders/generated/occlusion_blur_frag.h"
#include "render/shaders/generated/occlusion_frag.h"
#include "render/shaders/generated/temporal_vert.h"

#include <stdexcept>
#include <string>

namespace gt3r::render {
namespace {
struct Block { float part[4], pixel[4], view[4], depth[4], light[4], turn[4], world[3][4]; };
}

Occlusion::Occlusion(GpuContext& gpu, int width, int height) : device_(gpu.device()), w_(width), h_(height) {
    vertex_ = gpu.create_shader({shaders::temporal_vert_spv, sizeof shaders::temporal_vert_spv, nullptr, nullptr, nullptr, nullptr}, true, 0, 0, 0);
    fragment_ = gpu.create_shader({shaders::occlusion_frag_spv, sizeof shaders::occlusion_frag_spv, nullptr, nullptr, nullptr, nullptr}, false, 2, 1, 0);
    blur_fragment_ = gpu.create_shader({shaders::occlusion_blur_frag_spv, sizeof shaders::occlusion_blur_frag_spv, nullptr, nullptr, nullptr, nullptr}, false, 1, 1, 0);
    const SDL_GPUTextureCreateInfo t{SDL_GPU_TEXTURETYPE_2D, kFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, Uint32(width), Uint32(height), 1, 1, SDL_GPU_SAMPLECOUNT_1, 0};
    picture_ = SDL_CreateGPUTexture(device_, &t), between_ = SDL_CreateGPUTexture(device_, &t);
    SDL_GPUSamplerCreateInfo s{};
    s.address_mode_u = s.address_mode_v = s.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    nearest_ = SDL_CreateGPUSampler(device_, &s);
    SDL_GPUColorTargetDescription c{};
    c.format = kFormat;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vertex_, info.fragment_shader = fragment_, info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.target_info.color_target_descriptions = &c, info.target_info.num_color_targets = 1;
    info.rasterizer_state.enable_depth_clip = true;
    if (vertex_ && fragment_) pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &info);
    info.fragment_shader = blur_fragment_;
    if (vertex_ && blur_fragment_) blur_ = SDL_CreateGPUGraphicsPipeline(device_, &info);
    if (!picture_ || !between_ || !nearest_ || !pipeline_ || !blur_) throw std::runtime_error(std::string("occlusion: ") + SDL_GetError());
}

Occlusion::~Occlusion() {
    SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_), SDL_ReleaseGPUGraphicsPipeline(device_, blur_);
    SDL_ReleaseGPUShader(device_, vertex_), SDL_ReleaseGPUShader(device_, fragment_), SDL_ReleaseGPUShader(device_, blur_fragment_);
    SDL_ReleaseGPUTexture(device_, picture_), SDL_ReleaseGPUTexture(device_, between_), SDL_ReleaseGPUSampler(device_, nearest_);
}

void Occlusion::make(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* depth, SDL_GPUTexture* surfaces, int width, int height, const SDL_Rect& part, const Mat4& projection, const Mat4& view, const Vec3& light, const Look& look) {
    const auto& p = projection.m;
    const float x = 1 / float(width), y = 1 / float(height);
    const auto& v = view.m;
    const Block b{{float(part.x) * x, float(part.y) * y, float(part.w) * x, float(part.h) * y}, {1 / float(w_), 1 / float(h_), x, y}, {p[0], p[5], p[8], p[9]},
                  {p[10], p[14], look.around, look.strength}, {light.x, light.y, light.z, look.towards_light}, {float(frame_ % 64), float(frame_ * 5 % 8) / 8, surfaces ? 1.f : 0.f, 0}, {{v[0], v[1], v[2], 0}, {v[4], v[5], v[6], 0}, {v[8], v[9], v[10], 0}}};
    frame_++;
    SDL_GPUColorTargetInfo ct{};
    ct.texture = picture_, ct.load_op = SDL_GPU_LOADOP_DONT_CARE, ct.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* const pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
    if (!pass) throw std::runtime_error(std::string("occlusion pass: ") + SDL_GetError());
    const SDL_GPUTextureSamplerBinding t[] = {{depth, nearest_}, {surfaces ? surfaces : depth, nearest_}};
    SDL_BindGPUGraphicsPipeline(pass, pipeline_);
    SDL_BindGPUFragmentSamplers(pass, 0, t, 2);
    SDL_PushGPUFragmentUniformData(cmd, 0, &b, sizeof b);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    for (const bool down : {false, true}) {
        ct.texture = down ? picture_ : between_;
        SDL_GPURenderPass* const blur = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
        if (!blur) throw std::runtime_error(std::string("occlusion blur: ") + SDL_GetError());
        const SDL_GPUTextureSamplerBinding from{down ? between_ : picture_, nearest_};
        const float along[4] = {down ? 0.f : 2.f, down ? 2.f : 0.f, 0, 0};
        SDL_BindGPUGraphicsPipeline(blur, blur_);
        SDL_BindGPUFragmentSamplers(blur, 0, &from, 1);
        SDL_PushGPUFragmentUniformData(cmd, 0, along, sizeof along);
        SDL_DrawGPUPrimitives(blur, 3, 1, 0, 0);
        SDL_EndGPURenderPass(blur);
    }
    made_ = true;
}

} // namespace gt3r::render
