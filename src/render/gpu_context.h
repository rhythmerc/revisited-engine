#pragma once

// SDL_GPU device shared by the 3D renderer and the 2D UI renderer.
//
// Frame structure: the window's swapchain belongs to the 2D SDL_Renderer
// (SDL's "gpu" render driver, created on our device with
// SDL_CreateGPURenderer). 3D views render into offscreen GPU textures in
// their own command buffers, which are submitted before the 2D renderer's;
// the 2D renderer then composites each view as an ordinary SDL_Texture that
// wraps the GPU texture, and draws the UI on top. Screenshots via
// SDL_RenderReadPixels therefore include the 3D layer.
//
// Requires SDL >= 3.4 (SDL_CreateGPURenderer, GPU texture wrapping). Where SDL_GPU
// has no backend for the GPU, the OpenGL ES device takes its place (gpu_gles.h,
// GT3R_GLES builds). With older SDL, or when neither works, create() returns
// nullptr and the app runs 2D-only.

#include "base/bytes.h"
#include "render/gpu_gles.h" // the OpenGL ES fallback (GT3R_GLES): routes the SDL_GPU calls
#include "xr/xr_session.h"   // VR builds (GT3R_XR)

#include <algorithm>
#include <array>
#include <SDL3/SDL.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gt3r::render {

enum class BlendMode : u8 {
    Opaque,
    Alpha,
    Additive,
    MultiplyDest, // dst * src alpha
    DestAlphaAdd, // GS ALPHA 0x58: Cs * Ad + Cd (frame-buffer alpha as the weight)
    DestAlphaLerp, // GS ALPHA 0x54: (Cs - Cd) * Ad + Cd
};
// What a draw does to the frame-buffer alpha (GS semantics: a draw writes its source alpha,
// unblended, unless FBMSK keeps it).
enum class AlphaWrite : u8 {
    Keep,  // never written (the default: the target stays opaque)
    Write, // the fragment's alpha replaces it, colour as the blend mode says
    Only,  // only the alpha is written (GS FBMSK 0x00FFFFFF)
};
enum class CullMode : u8 { None, Back, Front };

struct PipelineKey {
    BlendMode blend = BlendMode::Opaque;
    CullMode cull = CullMode::Back;
    bool depth_write = true;
    bool lines = false; // line list (wireframe overlay)
    // Write the alpha channel as coverage (pictures composited over the 2D frame with a
    // transparent clear); otherwise alpha is never written.
    bool coverage = false;
    // With coverage: the alpha channel is what the pixel lets through of the page instead, each
    // blend multiplying it by its own destination factor (DrawOptions::transmission).
    bool transmission = false;
    AlphaWrite alpha = AlphaWrite::Keep;
    // One sample and no depth target, whatever the MSAA level: View3D's small single-sample
    // passes (the depth of field's downsampled pictures, the post passes' quads when MSAA has no vignette).
    bool single = false;
    // The corners of triangles GT3 clips at the guard band (render/guard_band.h): View3D's
    // ClipVertex layout and model.vert built with CLIPPED.
    bool clipped = false;
    // A modelled rim's turned copies (DrawItem::spin_turn): model.vert's and model.frag's
    // SPIN_COPIES variants.
    bool spin_copy = false;
    // With spin_copy: the copies' mask instead of their colour (View3D::spin_resolve): each covered
    // sample of a target cleared to white is written black, nothing else (no depth writes).
    bool spin_mask = false;
    // A draw that samples its texture in one of the rare ways (DrawItem::wheel_blur, gs_bilinear;
    // the heat haze): model.frag's FX variant. The other draws do without that code, which slows
    // every fragment on phone GPUs even where it does not run.
    bool fx = false;
    // The depth of field's pictures and layers (View3D::encode_resample): model.frag's RESAMPLE
    // variant.
    bool resample = false;
    // The texel, GT3's per-vertex lighting and fog, the road sheen: model.frag's PLAIN variant,
    // most of a race's pixels (View3D's plain_pass).
    bool plain = false;
    // A plain draw of DrawItem::gs_bilinear (the wet road's blur and composite): the texture as
    // the GS filters it, model.frag's PLAIN and GS_FILTER variant.
    bool gs_filter = false;
    // Nothing but the depth is written (scene::kDepthOnly).
    bool depth_only = false;
    // Writes the depth whatever is there and no colour: View3D's depth reset after an item
    // (DrawItem::depth_reset).
    bool depth_reset = false;
    // A small depth bias towards the eye (scene::kCoplanarOverlay): wins over the earlier face it
    // lies on, as GT3's Z buffer lets it.
    bool depth_bias = false;
    // The colour target is GpuContext::accum_format() (View3D's accumulation pass).
    bool accum = false;
    // Half of each pixel's samples (DrawItem::half_samples): model.frag's HALF_SAMPLES variant.
    bool half_samples = false;
    auto operator<=>(const PipelineKey&) const = default;
};

struct GpuOptions {
    int msaa = 4;       // 1, 2, 4 or 8; clamped to what the device supports
    bool vsync = true;
    bool debug = false; // backend validation layers
    float render_scale = 1.0f; // 3D resolution relative to the display (0.5..4); the UI stays native
    int anisotropy = 4;        // anisotropic texture filtering: 1 (off), 2, 4, 8 or 16
    bool gles = false;         // OpenGL ES first, SDL_GPU after ([video] gpu = gles; GT3R_GLES builds)
    bool angle = true;         // Windows: OpenGL ES through ANGLE when bundled (off: gpu = gles_driver)
    // VR builds (GT3R_XR): create the device through the headset's OpenXR runtime when there is
    // one; the 2D renderer then draws offscreen (canvases of xr::Session) instead of the window.
    bool xr = false;
    std::string xr_runtime = "auto"; // [vr] runtime (xr::Session::DeviceRequest::runtime)
    bool xr_multiview = false;       // the headset's device with multiview (DeviceRequest::multiview), when the GPU has it
    // Without a headset: a device whose passes may draw several views all the same (VR builds), as one that makes a
    // headset's pipelines ahead of it has to.
    bool multiview = false;
    // Passes that shade fewer fragments than pixels (SDL_SetGPUShadingRate; VR builds), where the GPU has it. Such a
    // device has no fragment density maps (DensityMaps, the headset's foveation): Vulkan allows one or the other.
    bool shading_rate = false;
    // A file the Vulkan device keeps the pipelines it built in, for the next start (the VR
    // builds' SDL: cmake/patches/sdl-main-gpu-pipeline-cache.patch; other builds' SDL ignores it). Empty: none.
    std::string pipeline_cache;
};

class Uploader;

// A generated shader (render/shaders/generated/<name>.h, as GT3R_SHADER_CODE(<name>)): SPIR-V,
// MSL, and GLSL ES with its uniform block and sampler names in slot order.
struct ShaderCode {
    const unsigned char* spv;
    size_t spv_size;
    const char *msl, *gles, *gles_blocks, *gles_samplers;
};
#define GT3R_SHADER_CODE(n)                                                                                      \
    ::gt3r::render::ShaderCode {                                                                                 \
        ::gt3r::render::shaders::n##_spv, sizeof(::gt3r::render::shaders::n##_spv),                              \
            ::gt3r::render::shaders::n##_msl, ::gt3r::render::shaders::n##_gles,                                 \
            ::gt3r::render::shaders::n##_gles_blocks, ::gt3r::render::shaders::n##_gles_samplers                 \
    }

class GpuContext {
public:
    // Creates the device, claims the window and creates the 2D renderer on it.
    static std::unique_ptr<GpuContext> create(SDL_Window* window, const GpuOptions& options);
    ~GpuContext();
    GpuContext(const GpuContext&) = delete;
    GpuContext& operator=(const GpuContext&) = delete;

    SDL_GPUDevice* device() const { return device_; }
    SDL_Renderer* renderer2d() const { return renderer_; }
#if GT3R_XR
    // Set when the device was created for a headset (see GpuOptions::xr).
    bool xr() const { return xr_; }
    const xr::Session::DeviceRequest& xr_request() const { return xr_request_; }
#endif
    const char* driver_name() const { return SDL_GetGPUDeviceDriver(device_); }
    // The OpenGL ES device (gpu_gles.h) rather than SDL_GPU's.
    bool gles() const { return gles_; }

    // Offscreen 3D formats.
    static constexpr SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUTextureFormat depth_format() const { return depth_format_; }
    // Photo mode's running mean of pictures (View3D, DrawOptions::accumulate): half floats where
    // the device renders to and blends them, else the colour format (the mean then rounds to 8
    // bits at every picture).
    SDL_GPUTextureFormat accum_format() const { return accum_format_; }
    SDL_GPUSampleCount sample_count() const { return samples_; }
    // The SPIN_COPIES shader variants were created (PipelineKey::spin_copy).
    bool spin_copies() const { return vs_copy_ && fs_copy_; }
    // The HALF_SAMPLES variant was created and the 3D pass has samples to halve (not OpenGL ES 3.0: no sample masks).
    bool half_samples() const { return fs_half_ && !gles_ && msaa() > 1; }
    int msaa() const { return 1 << int(samples_); }
    // The MSAA levels the GPU draws the 3D pass with (1 = off), lowest first.
    std::vector<int> msaa_levels() const;
    // Changes the MSAA level (the nearest the GPU offers: a missing 2x is 4x, others round down);
    // drops cached pipelines.
    void set_msaa(int samples);
    // Anisotropic filtering of mipmapped textures: 1 (off), 2, 4, 8 or 16 (1 when the GPU has
    // none). set_anisotropy recreates the samplers.
    bool anisotropy_supported() const { return anisotropy_; }
    int anisotropy() const { return anisotropy_ ? aniso_level_ : 1; }
    void set_anisotropy(int level);
    // The anisotropy the mipmapped samplers filter with: anisotropy() within the device's limit
    // (OpenGL ES: GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT). model.frag's region_uv reads it.
    int sampler_anisotropy() const { return std::min(anisotropy(), aniso_max_); }
    // 3D views render at this fraction of their on-screen pixel size and are upscaled when
    // composited (cheaper on high-resolution phones/tablets); above 1 (supersampling) they
    // render larger and are scaled down (View3D::draw).
    float render_scale() const { return render_scale_; }
    void set_render_scale(float s);
    // The largest scale the views size their targets for (0: render_scale), so the dynamic scale
    // can move under it without new targets.
    float render_ceiling() const { return render_ceiling_; }
    void set_render_ceiling(float s);

    // A shader from `code` in a format the device takes (OpenGL ES: its GLSL ES), with
    // `samplers` sampled textures and `uniform_buffers` uniform buffers; null (logged) on failure.
    // `storage_buffers`: read-only storage buffers it reads (SPIR-V: in set 2 for a fragment shader, after its samplers).
    SDL_GPUShader* create_shader(const ShaderCode& code, bool vertex, Uint32 samplers, Uint32 uniform_buffers,
                                 Uint32 storage_buffers = 0);

    SDL_GPUGraphicsPipeline* pipeline(const PipelineKey& key);
    // Creates the pipelines races and menus draw with on a background thread, ahead of their
    // first use: one takes ~65 ms on a Galaxy A15 (Mali), a stutter the first time each blend /
    // cull / write combination appears in a session. Not on OpenGL ES (its objects belong to
    // the context, on the main thread).
    void warm_pipelines();
    // no_mips: the full-size image only (GS MXL 0), linear, no anisotropy.
    SDL_GPUSampler* sampler(bool clamp_u, bool clamp_v, bool no_mips = false) const {
        return samplers_[(clamp_u ? 1 : 0) | (clamp_v ? 2 : 0) | (no_mips ? 4 : 0)];
    }
    SDL_GPUTexture* white_texture() const { return white_; }

    // Mipmapped RGBA8 textures shared by content: identical texels are one GPU texture,
    // counted per holder (GpuModel). GT3 repeats most textures across LOD sets and models (a
    // race: 3,674 uploads, 839 distinct), and the Galaxy A15's Mali driver spends ~185 KB of
    // memory on every texture object besides its texels. New ones upload with `up`.
    // `hash` (when known): texel_hash of the width x height texels. `rgba` null with a hash: the texture held already,
    // or null when none is.
    // `alpha_test`: as Uploader::texture_rgba's (the same texels with another threshold are another texture).
    SDL_GPUTexture* acquire_texture(Uploader& up, u32 width, u32 height, const u32* rgba,
                                    const std::array<u64, 2>* hash = nullptr, float alpha_test = -1);
    // The same for a texture already in a block format (scene::Texture::blocks): `levels` mip levels of `size` bytes
    // (block_bytes), its alpha test applied already (the threshold only tells it from the same picture's others).
    // `blocks` null: the texture held already, or null when none is.
    SDL_GPUTexture* acquire_blocks(Uploader& up, SDL_GPUTextureFormat format, u32 width, u32 height, u32 levels,
                                   const u8* blocks, u64 size, const std::array<u64, 2>& hash, float alpha_test = -1);
    // Drops a hold from acquire_texture or acquire_blocks; other textures are released outright.
    void release_texture(SDL_GPUTexture* texture);
    // Before rewriting a texture's texels: takes it out of the sharing when the caller is its
    // only holder (true; it is then the caller's own, released with release_texture as before).
    // False when others hold it too: the caller needs a texture of its own.
    bool take_texture(SDL_GPUTexture* texture);

    // After each presented frame: SDL has recycled the finished GPU work (see PendingGpuWork).
    void frame_presented();

    // Work an app does in the middle of a long load on the GPU's thread (a loading picture's next frame): meanwhile()
    // calls it between a model's textures and after it (GpuModel), and where else the app's own loading calls it. While one
    // is set a model's upload goes in parts of about kUploadPart, so no one of them is long. Not called again from within
    // itself; empty: none.
    static constexpr size_t kUploadPart = size_t(16) << 20;
    void set_meanwhile(std::function<void()> work) { meanwhile_ = std::move(work); }
    bool has_meanwhile() const { return bool(meanwhile_); }
    void meanwhile() {
        if (!meanwhile_ || in_meanwhile_) return;
        in_meanwhile_ = true;
        meanwhile_();
        in_meanwhile_ = false;
    }
    // `work`, which touches no GPU: on a thread of its own with meanwhile() called until it is done, or (none set) at once.
    void do_meanwhile(const std::function<void()>& work);

private:
    GpuContext() = default;
    bool init(SDL_Window* window, const GpuOptions& options);
    enum class Stage : u8 {
        Vertex,
        ClippedVertex,
        Fragment,
        PlainFragment,
        FilterFragment,
        ResampleFragment,
        FxFragment,
        CopyVertex,
        CopyFragment,
        NoColorFragment,
        HalfFragment
    };
    SDL_GPUShader* make_shader(Stage stage);
    bool create_samplers();
    void release_samplers();
    SDL_GPUGraphicsPipeline* create_pipeline(const PipelineKey& key);
    bool build_pipeline(const PipelineKey& key); // into pipelines_ unless there; true when built
    void stop_warming();
    void release_pipelines();

    bool open_sdl_gpu(SDL_Window* window, const GpuOptions& options);
    bool open_gles(SDL_Window* window, const GpuOptions& options);

    SDL_GPUDevice* device_ = nullptr;
    bool gles_ = false;
    bool anisotropy_ = true; // the device was created with anisotropic filtering
    int aniso_level_ = 4;    // the samplers' anisotropy (when anisotropy_)
    int aniso_max_ = 16;     // the device's limit (SDL_GPU: 16 wherever it has anisotropy)
#if GT3R_XR
    bool xr_ = false;
    xr::Session::DeviceRequest xr_request_;
#endif
    float render_scale_ = 1.0f;
    float render_ceiling_ = 0.0f;
    SDL_Renderer* renderer_ = nullptr;
    SDL_GPUShader* vs_ = nullptr;
    SDL_GPUShader* vs_clipped_ = nullptr;
    SDL_GPUShader* fs_ = nullptr;
    SDL_GPUShader* fs_plain_ = nullptr;    // model.frag's PLAIN variant (PipelineKey::plain)
    SDL_GPUShader* fs_filter_ = nullptr;   // ... with GS_FILTER (PipelineKey::gs_filter)
    SDL_GPUShader* fs_resample_ = nullptr; // model.frag's RESAMPLE variant (PipelineKey::resample)
    SDL_GPUShader* fs_fx_ = nullptr;       // model.frag's FX variant (PipelineKey::fx)
    SDL_GPUShader* fs_no_color_ = nullptr; // PipelineKey::depth_reset
    // model.vert's and model.frag's SPIN_COPIES variants (null: spin_turn items drawn plain)
    SDL_GPUShader *vs_copy_ = nullptr, *fs_copy_ = nullptr;
    SDL_GPUShader* fs_half_ = nullptr; // model.frag's HALF_SAMPLES variant (PipelineKey::half_samples)
    SDL_GPUSampler* samplers_[8] = {};
    SDL_GPUTexture* white_ = nullptr;
    SDL_GPUTextureFormat depth_format_ = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    SDL_GPUTextureFormat accum_format_ = kColorFormat;
    SDL_GPUSampleCount samples_ = SDL_GPU_SAMPLECOUNT_1;
    bool msaa_supported(SDL_GPUSampleCount c) const; // both the color and the depth target
    std::map<PipelineKey, SDL_GPUGraphicsPipeline*> pipelines_;
    std::mutex pipelines_mutex_; // pipelines_ (warm_pipelines' thread adds to it)
    std::thread warm_thread_;
    std::atomic<bool> warm_stop_{false};
    bool warm_ = false; // warm_pipelines was asked for (again after an MSAA change)
    struct TextureKey {
        u32 width, height;
        u64 hash[2]; // two independent 64-bit hashes of the texels
        int alpha_test; // the threshold in 1/65536ths, -1 none
        int format;     // SDL_GPUTextureFormat of acquire_blocks; 0: RGBA8 texels
        auto operator<=>(const TextureKey&) const = default;
    };
    struct SharedTexture {
        TextureKey key;
        u32 holders;
    };
    std::map<TextureKey, SDL_GPUTexture*> textures_by_key_;
    std::function<void()> meanwhile_; // set_meanwhile's
    bool in_meanwhile_ = false;
    std::map<SDL_GPUTexture*, SharedTexture> shared_textures_;
};

// `texture` (w x h, GpuContext::kColorFormat) as a texture of the context's 2D renderer, drawn
// replacing what is behind and scaled linearly; with SDL_TEXTUREACCESS_TARGET the 2D renderer
// can also draw into it. Null (logged) on failure.
SDL_Texture* wrap_texture(SDL_Renderer* renderer, SDL_GPUTexture* texture, int w, int h,
                          SDL_TextureAccess access = SDL_TEXTUREACCESS_STATIC);

// Mip chain of a w x h texture: levels down to 1 x 1, each side halving to no less than 1.
u32 mip_levels(u32 w, u32 h);
// The next mip level of RGBA8 texels: max(1, w / 2) x max(1, h / 2), each texel the rounded
// mean of its 2 x 2 block (what a linear blit of the level above gives).
std::vector<u32> half_size(const u32* rgba, u32 w, u32 h);
// The smaller mip levels of w x h RGBA8 texels, down to 1 x 1, as Uploader::texture_rgba uploads them: `level` gets
// each one's number (1 up), size and texels. With an alpha test (>= 0: scene::Texture::alpha_test) each level's alpha
// is scaled so the share of its texels over the threshold stays the picture's.
void for_each_mip(const u32* rgba, u32 w, u32 h, float alpha_test,
                  const std::function<void(u32 level, u32 w, u32 h, const u32* texels)>& level);

// A block-compressed texture format's block: its width and height in texels and its size in bytes (BC1 to BC7, ASTC
// LDR, sRGB or not). False for any other format.
bool texture_block(SDL_GPUTextureFormat format, u32* w, u32* h, u32* bytes);
// The bytes of a w x h texture's first `levels` mip levels in a block format (the largest first, each side halving
// to no less than 1, each level whole blocks); 0 for a format that is not one.
u64 block_bytes(SDL_GPUTextureFormat format, u32 w, u32 h, u32 levels);

// GPU work submitted since the last presented frame. With a window, SDL's Vulkan backend
// recycles finished command buffers (their fences, transfer buffers and the resources released
// meanwhile) only when a frame is presented, and every texture it creates is a submit of its
// own. A load presents nothing: a 6-car race load kept ~1,800 command buffers and fences in
// flight at once (RTX 3080), and a Linux NVIDIA laptop failed race loads with vkCreateFence
// VK_ERROR_OUT_OF_HOST_MEMORY. Past either limit the uploads wait for the GPU, which recycles
// it all (SDL_WaitForGPUIdle).
class PendingGpuWork {
public:
    static constexpr u32 kMaxSubmits = 128;
    static constexpr u64 kMaxBytes = 64ull << 20; // staged upload data
    // True when the caller should wait for the GPU now (the count starts again).
    bool add(u32 submits, u64 bytes);
    void frame_presented() { submits_ = 0, bytes_ = 0; }

private:
    u32 submits_ = 0;
    u64 bytes_ = 0;
};

// After submits besides the frame's own (uploads, texture creation): waits for the GPU when
// the process's PendingGpuWork says so (one GPU device per process).
void note_gpu_submits(SDL_GPUDevice* device, u32 submits, u64 bytes = 0);

// Batches buffer/texture uploads into one command buffer and one transfer buffer:
//   Uploader up(device); auto* vb = up.buffer(VERTEX, data, size); ...; up.submit();
// Created resources are owned by the caller. Mipmaps are built on the CPU, never with
// SDL_GenerateMipmapsForGPUTexture: its Vulkan blits go zero-sized on non-square textures,
// a GPU fault that loses the device on Mali (e.g. Galaxy A15).
class Uploader {
public:
    explicit Uploader(SDL_GPUDevice* device);
    SDL_GPUBuffer* buffer(SDL_GPUBufferUsageFlags usage, const void* data, u32 size);
    // `size` bytes into `buffer` from `at` on (a large buffer filled in parts, each submitted).
    void buffer_part(SDL_GPUBuffer* buffer, u32 at, const void* data, u32 size);
    // alpha_test (>= 0): mip levels keep the share of texels above it (scene::Texture::alpha_test).
    SDL_GPUTexture* texture_rgba(u32 width, u32 height, const u32* rgba, bool mipmaps, float alpha_test = -1);
    // New texels for a texture made by texture_rgba (same size and mipmaps). cycle: frames
    // still drawing keep the old texels.
    void update_rgba(SDL_GPUTexture* texture, u32 width, u32 height, const u32* rgba, bool mipmaps, bool cycle,
                     float alpha_test = -1);
    // A texture in a block format (texture_block) from its first `levels` mip levels' blocks, back to back (`size`:
    // block_bytes'). Null when the device cannot sample the format.
    SDL_GPUTexture* texture_blocks(SDL_GPUTextureFormat format, u32 width, u32 height, u32 levels, const u8* blocks, u64 size);
    bool submit();
    size_t staged() const { return staging_.size(); } // bytes waiting for submit()

private:
    struct Pending {
        SDL_GPUBuffer* buffer;
        SDL_GPUTexture* texture;
        u32 offset, size; // in staging_
        u32 width, height, level;
        bool cycle;
        bool packed = false; // rows tightly packed (a block format's)
        u32 at = 0;          // in buffer
    };
    u32 stage(const void* data, u32 size);
    SDL_GPUDevice* device_;
    std::vector<Pending> pending_;
    // Every upload's data, copied into a single transfer buffer at submit(): SDL's Vulkan
    // backend gives each transfer buffer its own device memory allocation.
    std::vector<u8> staging_;
};

// True when this build's SDL supports the shared GPU device path.
bool gpu_renderer_supported();

} // namespace gt3r::render
