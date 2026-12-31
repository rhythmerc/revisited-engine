#include "render/temporal.h"

#include "render/gpu_context.h"
#include "render/shaders/generated/lenses_vert.h"
#include "render/shaders/generated/lenses_vert_multiview.h"
#include "render/shaders/generated/temporal_frag.h"
#include "render/shaders/generated/temporal_frag_history.h"
#include "render/shaders/generated/temporal_motion_frag.h"
#include "render/shaders/generated/temporal_sharpen_frag.h"
#include "render/shaders/generated/temporal_frag_still.h"
#include "render/shaders/generated/temporal_frag_still_history.h"
#include "render/shaders/generated/temporal_upscale_frag_corners_still.h"
#include "render/shaders/generated/temporal_upscale_frag_corners_still_history.h"
#include "render/shaders/generated/temporal_upscale_frag_still.h"
#include "render/shaders/generated/temporal_upscale_frag_still_history.h"
#include "render/shaders/generated/temporal_upscale_frag.h"
#include "render/shaders/generated/temporal_upscale_frag_corners.h"
#include "render/shaders/generated/temporal_upscale_frag_corners_history.h"
#include "render/shaders/generated/temporal_upscale_frag_history.h"
#include "render/shaders/generated/parts_vert.h"
#include "render/shaders/generated/parts_vert_multiview.h"
#include "render/shaders/generated/temporal_vert.h"
#include "render/shaders/generated/temporal_vert_multiview.h"

#include <SDL3/SDL_properties.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>

namespace gt3r::render {
namespace {

float halton(unsigned i, unsigned base) {
    float f = 1, r = 0;
    for (; i > 0; i /= base) f /= float(base), r += f * float(i % base);
    return r;
}

[[noreturn]] void fail(const char* what) { throw std::runtime_error(std::string("temporal antialiasing: ") + what + ": " + SDL_GetError()); }

// (SPIR-V alone: there is no Metal or OpenGL ES version of these shaders yet.)
#define TEMPORAL_SHADER(n) ShaderCode{shaders::n##_spv, sizeof shaders::n##_spv, "", "", "", ""}

SDL_GPUShader* shader(GpuContext& gpu, const ShaderCode& code, bool vertex, Uint32 pictures, Uint32 uniforms) {
    SDL_GPUShader* const s = gpu.create_shader(code, vertex, pictures, uniforms);
    if (!s) fail("a shader");
    return s;
}
SDL_GPUShader* all_shader(GpuContext& gpu, int views) { return shader(gpu, views > 1 ? TEMPORAL_SHADER(temporal_vert_multiview) : TEMPORAL_SHADER(temporal_vert), true, 0, 0); }
SDL_GPUShader* outline_shader(GpuContext& gpu, int views) { return shader(gpu, views > 1 ? TEMPORAL_SHADER(lenses_vert_multiview) : TEMPORAL_SHADER(lenses_vert), true, 0, 1); }

// The depth of what is `away` from an eye, straight ahead (reversed; 1 if the view has no such thing).
float depth_at(const Mat4& view_proj, const Vec3& eye, float away) {
    const Vec3 ahead{view_proj.at(3, 0), view_proj.at(3, 1), view_proj.at(3, 2)};
    if (length(ahead) < 1e-6f) return 1;
    const Vec3 p = eye + normalize(ahead) * away;
    const float w = dot(ahead, p) + view_proj.at(3, 3);
    return w > 0 ? std::clamp(view_proj.transform_point(p).z / w, 0.0f, 1.0f) : 1;
}

} // namespace

SDL_GPUShader* Temporal::lenses_shader(GpuContext& gpu, int views) { return outline_shader(gpu, views); }

// (Passes and pipelines for as many views as this was made for.)
SDL_GPURenderPass* Temporal::begin(SDL_GPUCommandBuffer* cmd, const SDL_GPUColorTargetInfo* colors, Uint32 count, const SDL_GPUDepthStencilTargetInfo* depth) const {
#ifdef SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_VIEW_COUNT_NUMBER
    if (views_ > 1) return SDL_BeginGPURenderPassWithViews(cmd, colors, count, depth, Uint32(views_));
#endif
    return SDL_BeginGPURenderPass(cmd, colors, count, depth);
}

SDL_GPUGraphicsPipeline* Temporal::pipeline(SDL_GPUGraphicsPipelineCreateInfo info, [[maybe_unused]] bool coarse) const {
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.enable_depth_clip = true;
#ifdef SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_VIEW_COUNT_NUMBER
    if (views_ > 1) {
        info.props = SDL_CreateProperties();
        SDL_SetNumberProperty(info.props, SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_VIEW_COUNT_NUMBER, views_);
#ifdef SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN
        if (coarse) SDL_SetBooleanProperty(info.props, SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN, true);
#endif
    }
#endif
    SDL_GPUGraphicsPipeline* const p = SDL_CreateGPUGraphicsPipeline(gpu_.device(), &info);
    if (info.props) SDL_DestroyProperties(info.props);
    if (!p) fail("a pipeline");
    return p;
}

SDL_GPUShader* Temporal::parts_shader() const { return shader(gpu_, views_ > 1 ? TEMPORAL_SHADER(parts_vert_multiview) : TEMPORAL_SHADER(parts_vert), true, 0, 0); }

SDL_GPUGraphicsPipeline* Temporal::pass_pipeline(SDL_GPUShader* vertex, bool parts, const ShaderCode& code, Uint32 pictures, Uint32 uniforms, std::span<const SDL_GPUTextureFormat> formats, bool coarse) const {
    SDL_GPUShader* const fs = shader(gpu_, code, false, pictures, uniforms);
    SDL_GPUColorTargetDescription targets[2] = {};
    Uint32 count = 0;
    for (const SDL_GPUTextureFormat f : formats) targets[count++].format = f;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vertex, info.fragment_shader = fs;
    const SDL_GPUVertexBufferDescription buffer{0, 16, SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
    const SDL_GPUVertexAttribute place{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0};
    if (parts) info.vertex_input_state = {&buffer, 1, &place, 1};
    info.target_info.color_target_descriptions = targets, info.target_info.num_color_targets = count;
    SDL_GPUGraphicsPipeline* const p = pipeline(info, coarse);
    SDL_ReleaseGPUShader(gpu_.device(), fs);
    return p;
}

void Temporal::set_added(const ShaderCode (&shaders)[2][3], Uint32 pictures) {
    for (auto& kind : added_) for (auto& way : kind) for (SDL_GPUGraphicsPipeline*& p : way) if (p) SDL_ReleaseGPUGraphicsPipeline(gpu_.device(), std::exchange(p, nullptr));
    added_pictures_ = pictures;
    SDL_GPUShader* const seen = parts_shader();
    const SDL_GPUTextureFormat formats[2] = {target_, kColor};
    for (int coarse = 0; coarse <= int(foveated_); coarse++) for (int moves = 0; moves < 2; moves++) for (int k = 0; k < 3; k++)
        added_[coarse][moves][k] = pass_pipeline(seen, true, shaders[moves][k], 4 + pictures, 2, formats, coarse);
    SDL_ReleaseGPUShader(gpu_.device(), seen);
}

Temporal::Temporal(GpuContext& gpu, SDL_GPUTextureFormat target, bool srgb, int views, int width, int height, bool whole_movement, [[maybe_unused]] bool foveated)
    : gpu_(gpu), target_(target), srgb_(srgb), views_(views), w_(width), h_(height), moved_by_(whole_movement ? 1 : 2), part_w_(width), part_h_(height), shown_w_(width), shown_h_(height), before_w_(width), before_h_(height) {
#ifdef SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN
    foveated_ = foveated && views > 1;
#endif
    SDL_GPUDevice* const device = gpu.device();
    const SDL_GPUTextureCreateInfo ti{SDL_GPU_TEXTURETYPE_2D_ARRAY, kColor, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, Uint32(w_), Uint32(h_), Uint32(views_), 1, SDL_GPU_SAMPLECOUNT_1, 0};
    for (SDL_GPUTexture** t : {&color_, &history_[0], &history_[1]})
        if (!(*t = SDL_CreateGPUTexture(device, &ti))) fail("a picture");
    SDL_GPUTextureCreateInfo mi = ti;
    mi.format = kMoved, mi.width = Uint32(w_ + moved_by_ - 1) / Uint32(moved_by_), mi.height = Uint32(h_ + moved_by_ - 1) / Uint32(moved_by_);
    SDL_GPUTextureCreateInfo di = mi;
    di.format = kMovedDepth, di.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    if (!(moved_[0] = SDL_CreateGPUTexture(device, &mi)) || !(moved_[1] = SDL_CreateGPUTexture(device, &mi)) || !(moved_depth_ = SDL_CreateGPUTexture(device, &di))) fail("a picture");
    SDL_GPUSamplerCreateInfo si{};
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    point_ = SDL_CreateGPUSampler(device, &si);
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
    linear_ = SDL_CreateGPUSampler(device, &si);
    if (!point_ || !linear_) fail("a sampler");
    const SDL_GPUBufferCreateInfo bi{SDL_GPU_BUFFERUSAGE_VERTEX, kMostCorners * 16, 0};
    const SDL_GPUTransferBufferCreateInfo ui{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kMostCorners * 16, 0};
    if (!(corners_buffer_ = SDL_CreateGPUBuffer(device, &bi)) || !(corners_up_ = SDL_CreateGPUTransferBuffer(device, &ui))) fail("a buffer");

    SDL_GPUShader *const all = all_shader(gpu, views_), *const seen = parts_shader();
    const auto make = [&](SDL_GPUShader* vs, const ShaderCode& code, Uint32 pictures, std::initializer_list<SDL_GPUTextureFormat> formats, bool coarse = false) {
        return pass_pipeline(vs, vs == seen, code, pictures, 1, {formats.begin(), formats.size()}, coarse);
    };
    const ShaderCode ways[2][3] = {{TEMPORAL_SHADER(temporal_frag_still), TEMPORAL_SHADER(temporal_upscale_frag_still), TEMPORAL_SHADER(temporal_upscale_frag_corners_still)},
                                   {TEMPORAL_SHADER(temporal_frag), TEMPORAL_SHADER(temporal_upscale_frag), TEMPORAL_SHADER(temporal_upscale_frag_corners)}};
    const ShaderCode alone[2][3] = {{TEMPORAL_SHADER(temporal_frag_still_history), TEMPORAL_SHADER(temporal_upscale_frag_still_history), TEMPORAL_SHADER(temporal_upscale_frag_corners_still_history)},
                                    {TEMPORAL_SHADER(temporal_frag_history), TEMPORAL_SHADER(temporal_upscale_frag_history), TEMPORAL_SHADER(temporal_upscale_frag_corners_history)}};
    for (int moves = 0; moves < 2; moves++) {
        for (int k = 0; k < 3; k++) {
            for (int coarse = 0; coarse <= int(foveated_); coarse++) pipeline_[coarse][moves][k] = make(seen, ways[moves][k], 4, {target, kColor}, coarse);
            history_alone_[moves][k] = make(seen, alone[moves][k], 4, {kColor});
        }
    }
    sharpen_ = make(all, TEMPORAL_SHADER(temporal_sharpen_frag), 1, {target});
    SDL_ReleaseGPUShader(device, all), SDL_ReleaseGPUShader(device, seen);
}

Temporal::~Temporal() {
    SDL_GPUDevice* const device = gpu_.device();
    for (SDL_GPUTexture* t : {color_, history_[0], history_[1], moved_[0], moved_[1], moved_depth_}) if (t) SDL_ReleaseGPUTexture(device, t);
    for (SDL_GPUSampler* s : {point_, linear_}) if (s) SDL_ReleaseGPUSampler(device, s);
    SDL_ReleaseGPUBuffer(device, corners_buffer_), SDL_ReleaseGPUTransferBuffer(device, corners_up_);
    for (const auto& kind : added_) for (const auto& way : kind) for (SDL_GPUGraphicsPipeline* p : way) if (p) SDL_ReleaseGPUGraphicsPipeline(device, p);
    for (const auto& kind : pipeline_) for (const auto& way : kind) for (SDL_GPUGraphicsPipeline* p : way) if (p) SDL_ReleaseGPUGraphicsPipeline(device, p);
    for (const auto& way : history_alone_) for (SDL_GPUGraphicsPipeline* p : way) if (p) SDL_ReleaseGPUGraphicsPipeline(device, p);
    for (SDL_GPUGraphicsPipeline* p : {sharpen_, motion_}) if (p) SDL_ReleaseGPUGraphicsPipeline(device, p);
}

// Clip space of `now` -> of `last`. In double throughout, and from the eye: an error of a twentieth of a pixel a frame is
// half a pixel over the ten frames a history holds.
Mat4 Temporal::between(const Mat4& now, const Mat4& last, const Vec3& eye) {
    double a[4][8], b[4][4];
    const double e[3] = {double(eye.x), double(eye.y), double(eye.z)};
    for (int i = 0; i < 4; i++) {
        for (int k = 0; k < 4; k++) a[i][k] = double(now.at(i, k)), b[i][k] = double(last.at(i, k)), a[i][4 + k] = i == k;
        for (int k = 0; k < 3; k++) a[i][3] += double(now.at(i, k)) * e[k], b[i][3] += double(last.at(i, k)) * e[k];
    }
    for (int c = 0; c < 4; c++) { // Gauss and Jordan
        int most = c;
        for (int i = c + 1; i < 4; i++) if (std::abs(a[i][c]) > std::abs(a[most][c])) most = i;
        for (int k = 0; k < 8; k++) std::swap(a[c][k], a[most][k]);
        const double by = a[c][c] != 0 ? 1 / a[c][c] : 0;
        for (double& v : a[c]) v *= by;
        for (int i = 0; i < 4; i++) {
            const double f = i == c ? 0 : a[i][c];
            for (int k = 0; k < 8; k++) a[i][k] -= f * a[c][k];
        }
    }
    Mat4 out;
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 4; k++) {
            double sum = 0;
            for (int j = 0; j < 4; j++) sum += b[i][j] * a[j][4 + k];
            out.at(i, k) = float(sum);
        }
    return out;
}

void Temporal::set_part(int width, int height, int shown_w, int shown_h) {
#ifdef SDL_GPU_RENDER_PASS_AREA
    part_w_ = std::clamp(width, 16, w_), part_h_ = std::clamp(height, 16, h_);
    shown_w_ = std::clamp(shown_w, part_w_, w_), shown_h_ = std::clamp(shown_h, part_h_, h_);
#else
    (void)width, (void)height, (void)shown_w, (void)shown_h;
#endif
}

float Temporal::bias(const TemporalOptions& options) const { return options.bias + (upscales() ? std::log2(float(part_w_) / float(shown_w_)) : 0.0f); }

EyeViews Temporal::jittered(const EyeViews& views, const TemporalOptions& options) {
    // (Sixteen places of Halton's sequence, or about eight for each pixel shown.)
    const unsigned places = std::max(16u, unsigned(8.0f * float(shown_w_) * float(shown_h_) / (float(part_w_) * float(part_h_)) + 0.5f)), i = step_++ % places + 1;
    const float spread = options.spread >= 0 ? options.spread : gpu_.msaa() > 1 ? 0.5f : 1.0f;
    const float x = (halton(i, 2) - 0.5f) * spread * 2 / float(part_w_), y = (halton(i, 3) - 0.5f) * spread * 2 / float(part_h_);
    jitter_[0] = x * float(part_w_) / 2, jitter_[1] = -y * float(part_h_) / 2;
    EyeViews out = views;
    for (Mat4& m : out.view_proj)
        for (int k = 0; k < 4; k++) m.at(0, k) += x * m.at(3, k), m.at(1, k) += y * m.at(3, k);
    return out;
}

void Temporal::movers(SDL_GPUCommandBuffer* cmd, const EyeViews& views, const DrawMovers& draw, std::span<const Ball> where) {
    moved_size_[0] = 0;
    where_[0].assign(where.begin(), where.end());
    if (!valid_) return;
    SDL_GPUColorTargetInfo c{};
    c.texture = moved_[last_], c.load_op = SDL_GPU_LOADOP_CLEAR, c.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = moved_depth_, d.load_op = SDL_GPU_LOADOP_CLEAR, d.store_op = d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE, d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    const int w = part_w_ / moved_by_, h = part_h_ / moved_by_, all_w = (w_ + moved_by_ - 1) / moved_by_, all_h = (h_ + moved_by_ - 1) / moved_by_;
#ifdef SDL_GPU_RENDER_PASS_AREA
    if (w < all_w || h < all_h) SDL_UseGPURenderPassArea(cmd, Uint32(w), Uint32(h));
#endif
    SDL_GPURenderPass* const pass = begin(cmd, &c, 1, &d);
    if (!pass) fail("the movers' pass");
    const SDL_GPUViewport all{0, 0, float(w), float(h), 0, 1};
    SDL_SetGPUViewport(pass, &all);
    const SDL_Rect at = part();
    const float frame[8] = {float(at.x) / float(w_), float(at.y) / float(h_), float(at.w) / float(w_), float(at.h) / float(h_), 1 / float(w), 1 / float(h), 0, 0};
    const SDL_GPUTextureSamplerBinding seen{color_, point_};
    SDL_BindGPUFragmentSamplers(pass, 0, &seen, 1); // (what hides a mover)
    SDL_PushGPUFragmentUniformData(cmd, 0, frame, sizeof frame);
    draw(pass, views, before_);
    SDL_EndGPURenderPass(pass);
    const float size[4] = {float(w), float(h), 1 / float(all_w), 1 / float(all_h)};
    std::memcpy(moved_size_, size, sizeof size);
}

void Temporal::motion(SDL_GPUCommandBuffer* cmd, const EyeViews& views, SDL_GPUTexture* motion, SDL_GPUTexture* depth, SDL_GPUTextureFormat motion_format, SDL_GPUTextureFormat depth_format, int width, int height) {
    if (!motion_) {
        SDL_GPUShader *const vs = all_shader(gpu_, views_), *const fs = shader(gpu_, TEMPORAL_SHADER(temporal_motion_frag), false, 2, 1);
        SDL_GPUColorTargetDescription target{};
        target.format = motion_format;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vs, info.fragment_shader = fs;
        info.depth_stencil_state.enable_depth_test = info.depth_stencil_state.enable_depth_write = true;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
        info.target_info = {&target, 1, depth_format, true, 0, 0, 0};
        motion_ = pipeline(info, false);
        SDL_ReleaseGPUShader(gpu_.device(), vs), SDL_ReleaseGPUShader(gpu_.device(), fs);
    }
    SDL_GPUColorTargetInfo c{};
    c.texture = motion, c.load_op = SDL_GPU_LOADOP_DONT_CARE, c.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = depth, d.load_op = SDL_GPU_LOADOP_CLEAR, d.store_op = SDL_GPU_STOREOP_STORE, d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE, d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* const pass = begin(cmd, &c, 1, &d);
    if (!pass) fail("the motion's pass");
    struct { float was_at[2][16], texel[4], part[4], inside[4], movers[4]; } u{};
    std::memcpy(u.movers, moved_size_, sizeof u.movers);
    const SDL_Rect at = part();
    const float fw = float(w_), fh = float(h_);
    const float where[4] = {float(at.x) / fw, float(at.y) / fh, float(at.w) / fw, float(at.h) / fh}, inside[4] = {(float(at.x) + 1) / fw, (float(at.y) + 1) / fh, (float(at.x + at.w) - 1) / fw, (float(at.y + at.h) - 1) / fh};
    std::memcpy(u.part, where, sizeof where);
    std::memcpy(u.inside, inside, sizeof inside);
    for (int v = 0; v < 2; v++) {
        const int e = v < views.count ? v : 0;
        const Mat4 m = between(views.view_proj[e], (valid_ ? before_ : views).view_proj[e], views.eye[e]);
        std::memcpy(u.was_at[v], &m, sizeof u.was_at[v]);
    }
    u.texel[0] = 1 / float(width), u.texel[1] = 1 / float(height);
    SDL_BindGPUGraphicsPipeline(pass, motion_);
    const SDL_GPUTextureSamplerBinding pictures[2] = {{color_, point_}, {moved_[last_], point_}};
    SDL_BindGPUFragmentSamplers(pass, 0, pictures, 2);
    SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof u);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
}

void Temporal::divide(SDL_GPUCommandBuffer* cmd, const EyeViews& views) {
    std::vector<std::array<float, 4>> corners;
    const bool now = moved_size_[0] > 0, before = moved_before_[0] > 0;
    const auto eye = [&](int v) { return v < views.count ? v : 0; };
    still_ = 0, moving_share_ = now || before ? 1.0f : 0.0f;
    if ((now || before) && !(now && where_[0].empty()) && !(before && where_[1].empty())) {
        std::vector<Box> moving[2];
        Outline2 outline[2];
        // (A pixel looks about itself: at the samples beside it, and at the four texels about those in the pictures of what moves.)
        const float x = float(2 * (moved_by_ * 2 + 2)) / float(part_w_), y = float(2 * (moved_by_ * 2 + 2)) / float(part_h_);
        for (int v = 0; v < views_; v++) {
            const Mat4 &to = views.view_proj[eye(v)], &from = before_.view_proj[eye(v)];
            if (now) for (const Ball& b : where_[0]) moving[v].push_back(box_of(b, to).grown(x, y));
            // What is seen now where something moved in the last frame: that is looked for where this was then. (Things nearer than this may be missed.)
            const Mat4 on = between(from, to, before_.eye[eye(v)]);
            const float nearest = depth_at(from, before_.eye[eye(v)], 0.3f);
            if (before) for (const Ball& b : where_[1]) moving[v].push_back(box_after(box_of(b, from).grown(x, y), on, nearest));
            if (lenses.how[0] > 0) for (int k = 0; k < Lenses::kSides; k++) outline[v].push_back({lenses.at[k][v * 2], lenses.at[k][v * 2 + 1]});
            else outline[v] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        }
        MovingParts parts = moving_parts(moving, outline, views_);
        if (parts.share < 0.7f && parts.corners.size() <= kMostCorners) corners = std::move(parts.corners), still_ = parts.still, moving_share_ = parts.share;
    }
    if (corners.empty()) { // all of it one way
        if (lenses.how[0] > 0) {
            for (int k = 0; k < Lenses::kSides; k++) for (const int c : {Lenses::kSides, k, (k + 1) % Lenses::kSides}) corners.push_back({lenses.at[c][0], lenses.at[c][1], lenses.at[c][2], lenses.at[c][3]});
        } else corners = {{-1, -1, -1, -1}, {3, -1, 3, -1}, {-1, 3, -1, 3}};
        if (!now && !before) still_ = Uint32(corners.size());
    }
    if (corners == corners_) return;
    corners_ = std::move(corners);
    void* const to = SDL_MapGPUTransferBuffer(gpu_.device(), corners_up_, true);
    if (!to) fail("the corners");
    std::memcpy(to, corners_.data(), corners_.size() * sizeof corners_[0]);
    SDL_UnmapGPUTransferBuffer(gpu_.device(), corners_up_);
    SDL_GPUCopyPass* const copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation up{corners_up_, 0};
    const SDL_GPUBufferRegion in{corners_buffer_, 0, Uint32(corners_.size() * sizeof corners_[0])};
    SDL_UploadToGPUBuffer(copy, &up, &in, true);
    SDL_EndGPUCopyPass(copy);
}

void Temporal::shifted(const Vec3& by) {
    for (int v = 0; v < before_.count; v++) before_.view_proj[v] = before_.view_proj[v] * translate({-by.x, -by.y, -by.z}), before_.eye[v] = before_.eye[v] + by;
    for (Ball& b : where_[1]) b.middle = b.middle + by;
}

void Temporal::resolve(SDL_GPUCommandBuffer* cmd, const EyeViews& views, SDL_GPUTexture* target, const TemporalOptions& options, const DrawOver& over, const TemporalAdded& added) {
    const int next = 1 - last_;
    const bool sharpening = options.sharpen > 0, less = lenses.how[0] > 0, adds = added.is && !sharpening;
    if (adds && (!has_added() || added.pictures.size() != added_pictures_)) throw std::runtime_error("temporal antialiasing: what is added is not what set_added was told");
    divide(cmd, views);
    const auto start = [&](std::initializer_list<SDL_GPUTexture*> textures) {
        SDL_GPUColorTargetInfo targets[2] = {};
        Uint32 count = 0;
        for (SDL_GPUTexture* t : textures) {
            // (Every pixel is written, or it is black; in the history: of no depth, so nothing is taken from there.)
            SDL_GPUColorTargetInfo& to = targets[count++];
            to.texture = t, to.load_op = less ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_DONT_CARE, to.store_op = SDL_GPU_STOREOP_STORE;
            to.clear_color = {0, 0, 0, t == target ? 1.0f : 0.0f};
        }
#ifdef SDL_GPU_RENDER_PASS_AREA
        if (shown_w_ < w_ || shown_h_ < h_) SDL_UseGPURenderPassArea(cmd, Uint32(shown_w_), Uint32(shown_h_));
#endif
        SDL_GPURenderPass* const pass = begin(cmd, targets, count, nullptr);
        if (!pass) fail("a pass of resolve()");
        return pass;
    };
    // (The density map is for all of the target; and what is drawn over this has no pipelines for it.)
    const bool coarse = options.coarse_edges && foveated_ && !sharpening && !over && shown_w_ == w_ && shown_h_ == h_ && density && density(cmd);
    SDL_GPURenderPass* pass = sharpening ? start({history_[next]}) : start({target, history_[next]});
    struct { float was_at[2][16], size[4], share[4], reach[4], motion[4], part[4], before[4], weights[12], up[4], movers[4], left[4], thin[4]; } u{};
    u.thin[0] = options.thin;
    std::memcpy(u.left, moved_before_, sizeof u.left);
    std::memcpy(u.movers, moved_size_, sizeof u.movers);
    const SDL_Rect at = part();
    const float where[4] = {float(at.x), float(at.y), float(at.x + at.w - 1), float(at.y + at.h - 1)}, filled[4] = {float(before_w_), float(before_h_), 1 / float(w_), 1 / float(h_)};
    std::memcpy(u.part, where, sizeof where);
    std::memcpy(u.before, filled, sizeof filled);
    const int places[9][3] = {{0, 0, 0}, {0, -1, 1}, {0, 1, 2}, {1, 0, 3}, {-1, 0, 4}, {-1, -1, 8}, {1, -1, 9}, {-1, 1, 10}, {1, 1, 11}}; // (temporal.frag's near, far, corners)
    float sum = 0;
    for (const auto& p : places) {
        const float x = float(p[0]) - jitter_[0], y = float(p[1]) - jitter_[1];
        sum += u.weights[p[2]] = std::exp(-options.fall * (x * x + y * y));
    }
    for (float& w : u.weights) w /= sum;
    for (int v = 0; v < 2; v++) {
        const int e = v < views.count ? v : 0;
        const Mat4 m = between(views.view_proj[e], before_.view_proj[e], views.eye[e]);
        std::memcpy(u.was_at[v], &m, sizeof u.was_at[v]);
    }
    const float size[4] = {float(shown_w_), float(shown_h_), 1 / float(shown_w_), 1 / float(shown_h_)}, up[4] = {jitter_[0], jitter_[1], options.fall, options.up_near};
    const float share[4] = {options.blend, options.fresh, !valid_ ? 0.0f : options.laid_goes ? 1.0f : 2.0f, srgb_ ? 1.0f : 0.0f}, reach[4] = {options.trusted, options.clamp, options.floor, options.sharp ? 1.0f : 0.0f};
    const float moving[4] = {options.moving, 1 / std::max(options.speed, 1e-3f), options.wafts, options.keep};
    std::memcpy(u.up, up, sizeof up);
    std::memcpy(u.size, size, sizeof size);
    std::memcpy(u.share, share, sizeof share);
    std::memcpy(u.reach, reach, sizeof reach);
    std::memcpy(u.motion, moving, sizeof moving);
    const SDL_GPUTextureSamplerBinding pictures[4] = {{added.frame ? added.frame : color_, point_}, {history_[last_], linear_}, {moved_[last_], point_}, {moved_[next], point_}};
    SDL_BindGPUFragmentSamplers(pass, 0, pictures, 4);
    SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof u);
    if (adds) {
        if (!added.pictures.empty()) SDL_BindGPUFragmentSamplers(pass, 4, added.pictures.data(), Uint32(added.pictures.size()));
        SDL_PushGPUFragmentUniformData(cmd, 1, added.numbers.data(), Uint32(added.numbers.size()));
    }
    const SDL_GPUBufferBinding corners{corners_buffer_, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &corners, 1);
    const Uint32 count = Uint32(corners_.size());
    for (const int moves : {0, 1}) {
        const Uint32 first = moves ? still_ : 0, some = (moves ? count : still_) - first;
        if (!some) continue;
        SDL_BindGPUGraphicsPipeline(pass, (sharpening ? history_alone_ : adds ? added_[coarse] : pipeline_[coarse])[moves][!upscales() ? 0 : options.corners ? 2 : 1]);
        SDL_DrawGPUPrimitives(pass, some, 1, first, 0);
    }
    if (sharpening) {
        SDL_EndGPURenderPass(pass);
        pass = start({target});
        const float params[4] = {std::min(options.sharpen, 1.0f), srgb_ ? 1.0f : 0.0f, float(shown_w_), float(shown_h_)};
        SDL_BindGPUGraphicsPipeline(pass, sharpen_);
        const SDL_GPUTextureSamplerBinding made{history_[next], point_};
        SDL_BindGPUFragmentSamplers(pass, 0, &made, 1);
        SDL_PushGPUFragmentUniformData(cmd, 0, params, sizeof params);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    }
    if (over) {
        const float sw = float(shown_w_), sh = float(shown_h_), fw = float(w_), fh = float(h_);
        const SDL_GPUViewport all{0, 0, sw, sh, 0, 1};
        SDL_SetGPUViewport(pass, &all);
        over(pass, {target_, sharpening ? SDL_GPU_TEXTUREFORMAT_INVALID : kColor, srgb_, color_, point_, {float(at.x) / fw, float(at.y) / fh, float(at.w) / fw, float(at.h) / fh}, {1 / sw, 1 / sh, 0, 0}});
    }
    SDL_EndGPURenderPass(pass);
    last_ = next;
    before_ = views, before_w_ = shown_w_, before_h_ = shown_h_;
    valid_ = true;
    std::memcpy(moved_before_, moved_size_, sizeof moved_before_);
    moved_size_[0] = 0;
    where_[1] = std::exchange(where_[0], {});
}

} // namespace gt3r::render
