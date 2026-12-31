// Temporal antialiasing and upscaling (render/temporal.h): the way back to the last frame on the CPU, and on the GPU, where
// there is one, that frames of a known pattern, each a part of a pixel off, come closer to its true picture than one of them is.

#include "test_framework.h"

#include "render/gpu_context.h"
#include "render/temporal.h"
#include "shaders/temporal_added.h"

#include <SDL3/SDL.h>

#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

using namespace gt3r;
using namespace gt3r::render;

namespace {

// Thin slanted lines, 1.3 of the frame's pixels wide, and an edge: what one frame shows in steps. `x`, `y`: -1..1.
float pattern(float x, float y) {
    const float across = (x * 0.93f + y * 0.37f) * 9;
    return x * 0.35f + y > 0.45f ? 0.8f : across - std::floor(across) < 0.19f ? 0.7f : 0.05f;
}

struct Setup {
    int frame, shown;          // pixels a side
    int views = 1;
    float moves = 0;           // of what is shown, pixels a frame
    float sharpen = 0;
    enum { None, Anywhere, InPart } movers = None; // something else moves by itself, and where that is
    float depth = 0.25f;       // reversed; 0: the sky
    float added = 0;           // an app's own code in the pass (shaders/temporal_added.glsl): so much green light onto what is shown, right of the middle. The frame is then half as
                               // bright as it should be, in a picture of the test's own, and that code makes the samples right again
};
struct Errors { float one = 0, made = 0; int layers = 0; bool ran = false; float green[2] = {}; };

// The mean difference from the true picture, in the display's space: of the last frame alone, and of what resolve() made.
Errors run(GpuContext& gpu, const Setup& s, int frames) {
    SDL_GPUDevice* const device = gpu.device();
    Temporal temporal(gpu, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false, s.views, s.shown, s.shown);
    temporal.set_part(s.frame, s.frame, s.shown, s.shown);
    Errors out;
    const SDL_Rect part = temporal.part();
    if (part.w != s.frame || temporal.shown_width() != s.shown) return out; // (an SDL without render pass areas)
    const Uint32 n = Uint32(s.frame), m = Uint32(s.shown);
    SDL_GPUTextureCreateInfo ti{SDL_GPU_TEXTURETYPE_2D_ARRAY, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, m, m, Uint32(s.views), 1, SDL_GPU_SAMPLECOUNT_1, 0};
    SDL_GPUTexture* const target = SDL_CreateGPUTexture(device, &ti);
    const SDL_GPUTransferBufferCreateInfo up_info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, n * n * 8, 0}, down_info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, m * m * 4 * Uint32(s.views), 0};
    SDL_GPUTransferBuffer *const up = SDL_CreateGPUTransferBuffer(device, &up_info), *const down = SDL_CreateGPUTransferBuffer(device, &down_info);
    ti.width = ti.height = n + Uint32(part.x) * 2, ti.format = Temporal::kColor, ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    if (s.added > 0) ti.width = ti.height = m;
    SDL_GPUTexture* const dim = s.added > 0 ? SDL_CreateGPUTexture(device, &ti) : nullptr;
    ti.width = ti.height = 1;
    SDL_GPUTexture* const twice = s.added > 0 ? SDL_CreateGPUTexture(device, &ti) : nullptr;
    const SDL_GPUSamplerCreateInfo si{};
    SDL_GPUSampler* const nearest = SDL_CreateGPUSampler(device, &si);
    if (s.added > 0) temporal.set_added(added_test::temporal_added, 1);
    std::vector<float> one(n * n);
    const TemporalOptions options = [&] { TemporalOptions o; o.sharpen = s.sharpen; return o; }();
    float at = 0; // how far the pattern has moved, -1..1
    for (int f = 0; f < frames; f++) {
        EyeViews views;
        views.count = s.views;
        at = float(f) * s.moves * 2 / float(s.shown);
        for (Mat4& v : views.view_proj) v.at(0, 3) = at, v.at(2, 3) = s.depth > 0 ? 0 : -1e-6f * float(f); // (as rounding has it: the sky a little below 0)
        const EyeViews off = temporal.jittered(views, options);
        const float jx = off.view_proj[0].at(0, 3), jy = off.view_proj[0].at(1, 3);
        auto* const px = static_cast<Uint16*>(SDL_MapGPUTransferBuffer(device, up, true));
        for (Uint32 r = 0; r < n; r++) for (Uint32 c = 0; c < n; c++) {
            const float v = pattern((float(c) + 0.5f) / float(n) * 2 - 1 - jx, 1 - (float(r) + 0.5f) / float(n) * 2 - jy);
            one[r * n + c] = v;
            // (half floats of 0..1, normal ones: enough for these)
            const auto half = [](float x) { int e; const float man = std::frexp(x, &e); return Uint16((e + 14) << 10 | int((man * 2 - 1) * 1024)); };
            Uint16* const p = px + (r * n + c) * 4;
            p[0] = p[1] = p[2] = half(s.added > 0 ? v / 2 : v), p[3] = s.depth > 0 ? half(std::sqrt(s.depth)) : Uint16(0);
        }
        SDL_UnmapGPUTransferBuffer(device, up);
        SDL_GPUCommandBuffer* const cmd = SDL_AcquireGPUCommandBuffer(device);
        SDL_GPUCopyPass* const copy = SDL_BeginGPUCopyPass(cmd);
        for (int layer = 0; layer < s.views; layer++) {
            const SDL_GPUTextureTransferInfo from{up, 0, n, n};
            const SDL_GPUTextureRegion to{dim ? dim : temporal.color(), 0, Uint32(layer), Uint32(part.x), Uint32(part.y), 0, n, n, 1};
            SDL_UploadToGPUTexture(copy, &from, &to, false);
        }
        SDL_EndGPUCopyPass(copy);
        if (twice) {
            SDL_GPUColorTargetInfo clear{};
            clear.texture = twice, clear.clear_color = {2, 0, 0, 0}, clear.load_op = SDL_GPU_LOADOP_CLEAR, clear.store_op = SDL_GPU_STOREOP_STORE;
            for (int layer = 0; layer < s.views; layer++) clear.layer_or_depth_plane = Uint32(layer), SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &clear, 1, nullptr));
        }
        // (One depth everywhere: identity views leave it as it is.)
        const Ball ball{{0.4f, 0.4f, 0.5f}, 0.2f};
        if (s.movers != Setup::None) temporal.movers(cmd, views, [](auto&&...) {}, s.movers == Setup::InPart ? std::span<const Ball>(&ball, 1) : std::span<const Ball>{});
        const SDL_GPUTextureSamplerBinding pictures[1] = {{twice, nearest}};
        const float numbers[4] = {s.added, 1, 0, 0};
        temporal.resolve(cmd, views, target, options, {}, s.added > 0 ? TemporalAdded{true, pictures, std::as_bytes(std::span(numbers)), dim} : TemporalAdded{});
        if (f + 1 == frames) {
            SDL_GPUCopyPass* const back = SDL_BeginGPUCopyPass(cmd);
            for (int layer = 0; layer < s.views; layer++) {
                const SDL_GPUTextureRegion from{target, 0, Uint32(layer), 0, 0, 0, m, m, 1};
                const SDL_GPUTextureTransferInfo to{down, m * m * 4 * Uint32(layer), m, m};
                SDL_DownloadFromGPUTexture(back, &from, &to);
            }
            SDL_EndGPUCopyPass(back);
        }
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_WaitForGPUIdle(device);
    }
    const auto* const made = static_cast<const Uint8*>(SDL_MapGPUTransferBuffer(device, down, false));
    const auto shown = [](float x) { return std::pow(x, 1 / 2.2f); };
    size_t count = 0;
    out.layers = s.views;
    for (Uint32 r = 4; r + 4 < m; r++) for (Uint32 c = 4; c + 4 < m; c++, count++) {
        float is = 0;
        for (int k = 0; k < 64; k++) is += pattern((float(c) + (float(k % 8) + 0.5f) / 8) / float(m) * 2 - 1 - at, 1 - (float(r) + (float(k / 8) + 0.5f) / 8) / float(m) * 2) / 64;
        out.one += std::abs(shown(one[r * n / m * n + c * n / m]) - shown(is));
        for (int layer = 0; layer < s.views; layer++) out.made += std::abs(float(made[(size_t(layer) * m * m + r * m + c) * 4]) / 255 - shown(is)) / float(s.views);
    }
    // (The green over the red, as light, left and right of the middle.)
    for (Uint32 r = 4; r + 4 < m; r++) for (Uint32 c = 4; c + 4 < m; c++) {
        const Uint8* const p = made + (r * m + c) * 4;
        out.green[c >= m / 2] += (std::pow(float(p[1]) / 255, 2.2f) - std::pow(float(p[0]) / 255, 2.2f)) / float(count / 2);
    }
    SDL_UnmapGPUTransferBuffer(device, down);
    out.one /= float(count), out.made /= float(count), out.ran = true;
    SDL_ReleaseGPUTexture(device, target), SDL_ReleaseGPUSampler(device, nearest);
    if (dim) SDL_ReleaseGPUTexture(device, dim), SDL_ReleaseGPUTexture(device, twice);
    SDL_ReleaseGPUTransferBuffer(device, up), SDL_ReleaseGPUTransferBuffer(device, down);
    return out;
}

} // namespace

TEST(temporal_way_back_to_the_last_frame) {
    // A point seen by a turned and moved eye: its clip space now, through between(), is where the last frame had it.
    const Mat4 seen = perspective(1.2f, 1.1f, 0.1f, 500.0f);
    const Vec3 eye{310.0f, -42.0f, 1250.0f};
    const Mat4 now = seen * rotate_y(0.41f) * translate({-eye.x, -eye.y, -eye.z}), last = seen * rotate_y(0.40f) * translate({-eye.x + 0.02f, -eye.y, -eye.z - 0.03f});
    const Mat4 back = Temporal::between(now, last, eye);
    const auto to = [](const Mat4& m, const float (&p)[4], float (&out)[4]) { for (int r = 0; r < 4; r++) out[r] = m.at(r, 0) * p[0] + m.at(r, 1) * p[1] + m.at(r, 2) * p[2] + m.at(r, 3) * p[3]; };
    for (const Vec3& of : {Vec3{1, 0.5f, -6}, Vec3{-3, 1, -20}, Vec3{12, -7, -90}}) {
        const float p[4] = {eye.x + of.x, eye.y + of.y, eye.z + of.z, 1};
        float a[4], b[4], c[4];
        to(now, p, a), to(last, p, b), to(back, a, c);
        CHECK(std::abs(c[0] / c[3] - b[0] / b[3]) < 2e-4f && std::abs(c[1] / c[3] - b[1] / b[3]) < 2e-4f);
    }
}

TEST(temporal_gpu_nears_the_true_picture) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) SKIP("no video");
    std::unique_ptr<GpuContext> gpu;
    GpuOptions options;
    options.msaa = 1, options.vsync = false;
#if GT3R_XR
    options.multiview = true;
#endif
    if (SDL_GPUSupportsShaderFormats(SDL_GPU_SHADERFORMAT_SPIRV, nullptr)) gpu = GpuContext::create(nullptr, options);
    if (!gpu) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        SKIP("no GPU that takes SPIR-V");
    }
    struct { const char* what; Setup setup; float least; } const all[] = {
        {"as large as drawn", {128, 128}, 0.5f}, {"enlarged 2x", {96, 192}, 0.5f}, {"enlarged 1.5x, moving", {128, 192, 1, 0.7f}, 0.8f}, {"the same sky, as something moves", {128, 192, 1, 0.7f, 0, Setup::Anywhere, 0}, 0.8f}, {"and in a part of the view", {128, 192, 1, 0.7f, 0, Setup::InPart, 0}, 0.8f},
        {"enlarged 2x, sharpened", {96, 192, 1, 0, 0.5f}, 0.6f},
        {"with an app's own added, as large as drawn", {128, 128, 1, 0, 0, Setup::None, 0.25f, 0.03f}, 0.5f}, {"the same, enlarged 2x", {96, 192, 1, 0, 0, Setup::None, 0.25f, 0.03f}, 0.5f},
        {"the same, as something moves", {128, 192, 1, 0.7f, 0, Setup::InPart, 0.25f, 0.03f}, 0.8f},
#ifdef SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_VIEW_COUNT_NUMBER
        {"both eyes, enlarged 2x", {96, 192, 2}, 0.5f},
#endif
    };
    for (const auto& one : all) {
        const Errors e = run(*gpu, one.setup, 48);
        if (!e.ran) continue;
        std::printf("  %s: a frame is off by %.4f, what is made of them by %.4f\n", one.what, double(e.one), double(e.made));
        CHECK(e.made < e.one * one.least);
        // (Once, not once more for each frame there was: it is not in the history.)
        CHECK(std::abs(e.green[0]) < 0.001f && std::abs(e.green[1] - one.setup.added) < 0.003f);
    }
    gpu.reset();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}
