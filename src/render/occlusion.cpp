#include "render/occlusion.h"

#include "render/gpu_context.h"
#include "render/shaders/generated/occlusion_blur_frag.h"
#include "render/shaders/generated/occlusion_blur_frag_multiview.h"
#include "render/shaders/generated/occlusion_frag.h"
#include "render/shaders/generated/occlusion_frag_multiview.h"
#include "render/shaders/generated/temporal_vert.h"

#include <stdexcept>
#include <string>

namespace gt3r::render {
namespace {
struct Block { float part[4], pixel[4], turn[4]; struct { float view[4], depth[4], light[4], world[3][4]; } eyes[2]; };
}

Occlusion::Occlusion(GpuContext& gpu, int width, int height, int views) : device_(gpu.device()), w_(width), h_(height), views_(views) {
    vertex_ = gpu.create_shader({shaders::temporal_vert_spv, sizeof shaders::temporal_vert_spv, nullptr, nullptr, nullptr, nullptr}, true, 0, 0, 0);
    const auto made = [&](const auto& one, const auto& both, Uint32 samplers) {
        const ShaderCode code = views > 1 ? ShaderCode{both, sizeof both, nullptr, nullptr, nullptr, nullptr} : ShaderCode{one, sizeof one, nullptr, nullptr, nullptr, nullptr};
        return gpu.create_shader(code, false, samplers, 1, 0);
    };
    fragment_ = made(shaders::occlusion_frag_spv, shaders::occlusion_frag_multiview_spv, 2);
    blur_fragment_ = made(shaders::occlusion_blur_frag_spv, shaders::occlusion_blur_frag_multiview_spv, 1);
    const SDL_GPUTextureCreateInfo t{views > 1 ? SDL_GPU_TEXTURETYPE_2D_ARRAY : SDL_GPU_TEXTURETYPE_2D, kFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, Uint32(width), Uint32(height), Uint32(views), 1, SDL_GPU_SAMPLECOUNT_1, 0};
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
#ifdef SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_VIEW_COUNT_NUMBER
    if (views > 1) info.props = SDL_CreateProperties(), SDL_SetNumberProperty(info.props, SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_VIEW_COUNT_NUMBER, views);
#endif
    if (vertex_ && fragment_) pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &info);
    info.fragment_shader = blur_fragment_;
    if (vertex_ && blur_fragment_) blur_ = SDL_CreateGPUGraphicsPipeline(device_, &info);
    if (info.props) SDL_DestroyProperties(info.props);
    if (!picture_ || !between_ || !nearest_ || !pipeline_ || !blur_) throw std::runtime_error(std::string("occlusion: ") + SDL_GetError());
}

Occlusion::~Occlusion() {
    SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_), SDL_ReleaseGPUGraphicsPipeline(device_, blur_);
    SDL_ReleaseGPUShader(device_, vertex_), SDL_ReleaseGPUShader(device_, fragment_), SDL_ReleaseGPUShader(device_, blur_fragment_);
    SDL_ReleaseGPUTexture(device_, picture_), SDL_ReleaseGPUTexture(device_, between_), SDL_ReleaseGPUSampler(device_, nearest_);
}

void Occlusion::make(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* depth, SDL_GPUTexture* surfaces, int width, int height, const SDL_Rect& part, const Eye* eyes, const Look& look) {
    const float x = 1 / float(width), y = 1 / float(height);
    Block b{{float(part.x) * x, float(part.y) * y, float(part.w) * x, float(part.h) * y}, {1 / float(w_), 1 / float(h_), x, y}, {float(frame_ % 64), float(frame_ * 5 % 8) / 8, surfaces ? 1.f : 0.f, 0}, {}};
    for (int k = 0; k < views_; k++) {
        const auto &p = eyes[k].projection.m, &v = eyes[k].view.m;
        const Vec3& light = eyes[k].light;
        b.eyes[k] = {{p[0], p[5], p[8], p[9]}, {p[10], p[14], look.around, look.strength}, {light.x, light.y, light.z, look.towards_light}, {{v[0], v[1], v[2], 0}, {v[4], v[5], v[6], 0}, {v[8], v[9], v[10], 0}}};
    }
    frame_++;
    SDL_GPUColorTargetInfo ct{};
    ct.texture = picture_, ct.load_op = SDL_GPU_LOADOP_DONT_CARE, ct.store_op = SDL_GPU_STOREOP_STORE;
    const auto begin = [&] {
#ifdef SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_VIEW_COUNT_NUMBER
        if (views_ > 1) return SDL_BeginGPURenderPassWithViews(cmd, &ct, 1, nullptr, Uint32(views_));
#endif
        return SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
    };
    SDL_GPURenderPass* const pass = begin();
    if (!pass) throw std::runtime_error(std::string("occlusion pass: ") + SDL_GetError());
    const SDL_GPUTextureSamplerBinding t[] = {{depth, nearest_}, {surfaces ? surfaces : depth, nearest_}};
    SDL_BindGPUGraphicsPipeline(pass, pipeline_);
    SDL_BindGPUFragmentSamplers(pass, 0, t, 2);
    SDL_PushGPUFragmentUniformData(cmd, 0, &b, sizeof b);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    for (const bool down : {false, true}) {
        ct.texture = down ? picture_ : between_;
        SDL_GPURenderPass* const blur = begin();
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
