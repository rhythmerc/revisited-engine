#pragma once

// Temporal antialiasing and upscaling (docs/dev/RENDERING.md, "Temporal upscaling"), from standalone-isolation's, which
// began as open-ac's (both MIT). Each frame is drawn a part of a pixel off the last and blended into the frames before it.
// Where a pixel of what stands still was comes from its depth, which the frame has in its alpha, and of what moves from a
// picture of that alone (movers()); the history has its depth too, and is trusted far where it is the same surface.
//
// The app draws its frame into color(), over part(), with jittered()'s views; alpha: the square root of the depth, reversed (0: nothing
// drawn), below 0 where smoke or fog that is seen to move was laid over it. Then movers(), motion() with space warp, and resolve().

#include "render/lenses.h"
#include "render/math3d.h"
#include "render/moving_parts.h"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

namespace gt3r::render {

class GpuContext;
struct ShaderCode;

struct EyeViews {
    Mat4 view_proj[2]; // world -> clip, depth reversed
    Vec3 eye[2];
    int count = 1;
};

struct TemporalOptions {
    float blend = 0.1f;   // the new frame's share where the history is the same surface
    float moving = 0.2f;  // and there, moving `speed` pixels a frame or more: each look at a moved history blurs it a little
    float speed = 2;
    float keep = 1;       // how much of the trust below stays then (0..1)
    float fresh = 0.4f;   // and where it is not
    float clamp = 1.25f;  // how far from the new frame's colors the history may be, standard deviations: elsewhere
    float trusted = 4;    // and on the same surface
    float floor = 0.1f;   // and there this much more, of the display's range: a glint this frame missed is kept (less where it is dark around: below a quarter of that range, down to a tenth of this)
    float spread = -1;    // the jitter's reach, of a pixel (below 0: half of one with MSAA, else all of it)
    // Enlarging: the frame has one color for two pixels by two in places (shading rates). The jitter then moves it by whole pixels, too, so that
    // those blocks lie elsewhere from frame to frame: else an edge within a surface stays in steps of their size, however many frames are blended.
    bool blocks = false;
    // How fast a sample's weight falls with its distance from the pixel's middle: higher is sharper. Lower
    // is steadier: an edge steps less from pixel to pixel as the head moves. 12 was chosen in a headset, with no RCAS.
    float fall = 12;
    float up_near = 4;    // enlarging: the new frame counts for less the farther its nearest sample is (as `fall`, the frame's pixels)
    float sharpen = 0;    // what is shown (not the history), after AMD's RCAS: its strength, 0..1
    float bias = 0;       // the pictures' mip level
    // Where smoke is (color()'s alpha below 0): before the point, how many times `blend` the new frame counts; after it,
    // how much of the trust in the same surface stays (none: smoke showed the frame's own pixels; all: jets of steam were a blur).
    float wafts = 2.35f;
    // Where something was laid in the last frame and nothing is now, nothing is left of that trust: sparks drawn into the frame leave no trails. For an
    // app that lays only smoke and fog there: false. The faint edges of those come and go with the jitter, and flickered (✔ about twice as much).
    bool laid_goes = true;
    bool coarse_edges = false; // resolve() shades fewer pixels towards the view's edges, as the frame's pass does (`density`)
    bool corners = false;      // enlarging: nine of the frame's samples for each pixel, not five
    // How much a history is trusted (0..1) whose depth is between those of what meets in a pixel: things thinner than one, which come and go with the jitter.
    // 0: they have only what `fresh` and `clamp` leave them, sharp but crawling.
    float thin = 0;
    bool sharp = true;         // the history read with a Catmull-Rom filter, else bilinear
};

// What an app lays onto the frame's samples, or onto what is shown, inside Temporal::resolve()'s pass, with code of its own (set_added).
struct TemporalAdded {
    bool is = false;                                        // that code is used in this frame (not with RCAS: then draw `over`)
    std::span<const SDL_GPUTextureSamplerBinding> pictures; // its samplers, as many as set_added was told: set 2, from binding 3 on
    std::span<const std::byte> numbers;                     // its uniforms: set 3, binding 1
    SDL_GPUTexture* frame = nullptr;                        // the frame with more laid on it than color() has, as large and in the same place: used instead
};

class Temporal {
public:
    static constexpr SDL_GPUTextureFormat kColor = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; // linear color; the depth's square root in alpha: far off a half float keeps no digits of the depth itself, and some GPUs take it for 0
    static constexpr SDL_GPUTextureFormat kMoved = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, kMovedDepth = SDL_GPU_TEXTUREFORMAT_D32_FLOAT; // movers()' targets

    // `target`: the format resolve() writes, `srgb`: it encodes sRGB itself. `views`: 2 for both eyes in a pass.
    // `whole_movement`: the pictures of what moved are as large as the frame, else half as large, a side.
    // `foveated`: resolve() may be shaded by a density map (`density`). Throws std::runtime_error.
    Temporal(GpuContext& gpu, SDL_GPUTextureFormat target, bool srgb, int views, int width, int height, bool whole_movement = false, bool foveated = false);
    ~Temporal();
    Temporal(const Temporal&) = delete;
    Temporal& operator=(const Temporal&) = delete;

    SDL_GPUTexture* color() const { return color_; } // the frame is drawn into this (a layer a view)
    // The part of the pictures drawn from here on, `width` x `height`, the history carried over: with dynamic resolution
    // nothing is made again. In color() it is in the middle (part()), so that a density map made for all of it stays about
    // where the eyes look; in the target and the history at the top left. `shown_w` x `shown_h`: what the target and the history
    // hold then (0: as much as is drawn): larger, and the frames of some time fill it between them (temporal upscaling).
    // Only with the engine's own SDL (render pass areas); else all of it is always used.
    void set_part(int width, int height, int shown_w = 0, int shown_h = 0);
    bool upscales() const { return shown_w_ != part_w_ || shown_h_ != part_h_; }
    int shown_width() const { return shown_w_; }
    int shown_height() const { return shown_h_; }
    SDL_Rect part() const { return {(w_ - part_w_) / 4 * 2, (h_ - part_h_) / 4 * 2, part_w_, part_h_}; }
    // The pictures' mip level for what is shown: finer than the frame's own when it is enlarged.
    float bias(const TemporalOptions& options) const;
    EyeViews jittered(const EyeViews& views, const TemporalOptions& options);

    // After the frame's pass, before the two below: what moved by itself since the last frame, drawn once more into a small
    // picture (kMoved, and a kMovedDepth cleared to 0), with shaders/movers.frag or one that writes the same. `draw` gets the
    // pass with the fragment shader's sampler 0 (color()) and uniforms 0 bound, and the views now and in the last frame, neither
    // with jitter. It is not called in the first frame. Call this only if something moved.
    // resolve() then has its dearer shader, by which what moves finds its way back, only in those cells of the view that have some of it (render/moving_parts.h).
    using DrawMovers = std::function<void(SDL_GPURenderPass* pass, const EyeViews& now, const EyeViews& last)>;
    void movers(SDL_GPUCommandBuffer* cmd, const EyeViews& views, const DrawMovers& draw);
    // Space warp's pictures (xr::Session::SpaceWarpTargets) from color()'s depths, before resolve(): each texel's
    // movement since the last frame, of what is nearest in and around it, and its depth. No geometry is drawn again.
    void motion(SDL_GPUCommandBuffer* cmd, const EyeViews& views, SDL_GPUTexture* motion, SDL_GPUTexture* depth, SDL_GPUTextureFormat motion_format, SDL_GPUTextureFormat depth_format, int width, int height);
    // color() blended into the history (or, after restart(), taken as it is) and written to `target`. `views`: the frame's,
    // without the jitter. `over`: draws onto what is shown, in the same pass, what is not to be smoothed.
    struct Shown {
        SDL_GPUTextureFormat format, history; // the pass's color targets (history: invalid if there is only one; else write nothing to it)
        bool srgb;                            // the first encodes sRGB itself
        SDL_GPUTexture* frame;                // color(), for its depths; to be read with `point`
        SDL_GPUSampler* point;
        float part[4], one[4]; // where in it the frame is: top left, size; one over the size of what is shown
    };
    using DrawOver = std::function<void(SDL_GPURenderPass* pass, const Shown& on)>;
    void resolve(SDL_GPUCommandBuffer* cmd, const EyeViews& views, SDL_GPUTexture* target, const TemporalOptions& options, const DrawOver& over = {}, const TemporalAdded& added = {});
    // Makes the pipelines for that: `shaders` is `temporal_added` of the header compile_shaders.py --added writes. Takes a while; once, before the first such frame.
    void set_added(const ShaderCode (&shaders)[2][3], Uint32 pictures);
    bool has_added() const { return added_[0][0][0] != nullptr; }
    // Has the next pass shaded by a density map for all of resolve()'s target (xr::Session::use_foveation), if it can.
    std::function<bool(SDL_GPUCommandBuffer*)> density;
    // What of the view the lenses show: only so much is worked out in resolve(), the rest is black. (Not with RCAS, which has a pass of its own.)
    Lenses::Numbers lenses;
    // lenses.vert for a renderer's own passes, for as many views (uniforms 0: Lenses::Numbers): with what is around the outline
    // (Lenses::kOutside from kInside on) at a depth nearer than all, nothing is drawn where no lens shows it. The caller releases it.
    static SDL_GPUShader* lenses_shader(GpuContext& gpu, int views);
    // The world's origin moved since the last frame: all of what was at p is at p + by now. Before that frame's movers(), motion() and resolve().
    void shifted(const Vec3& by);
    void restart() { valid_ = false; } // the history is of no use any more

    bool by_cells = true;                     // false: that shader in all of the view if anything moves (to compare)
    SDL_GPUTexture* moving_cells() const { return moves_; } // R8, a texel a cell, a layer a view: 1 where something moves; of the last movers()

    // Clip space of `now` -> of `last`, for what stands still (from the eye of `now`).
    static Mat4 between(const Mat4& now, const Mat4& last, const Vec3& eye);

private:
    SDL_GPURenderPass* begin(SDL_GPUCommandBuffer* cmd, const SDL_GPUColorTargetInfo* colors, Uint32 count, const SDL_GPUDepthStencilTargetInfo* depth) const;
    SDL_GPUGraphicsPipeline* pipeline(SDL_GPUGraphicsPipelineCreateInfo info, bool coarse) const;
    SDL_GPUGraphicsPipeline* pass_pipeline(SDL_GPUShader* vertex, bool parts, const ShaderCode& code, Uint32 pictures, Uint32 uniforms, std::span<const SDL_GPUTextureFormat> formats, bool coarse) const; // parts: `vertex` takes corners_
    SDL_GPUShader* parts_shader() const;

    GpuContext& gpu_;
    SDL_GPUTextureFormat target_;
    bool srgb_;
    bool foveated_ = false;
    int views_, w_, h_, last_ = 0, moved_by_ = 2;
    int part_w_, part_h_, shown_w_, shown_h_, before_w_, before_h_; // drawn, shown, and shown by the last frame
    // By whether a density map is used; whether anything moves; and: as large as drawn; enlarged; enlarged of nine samples.
    SDL_GPUGraphicsPipeline *pipeline_[2][2][3] = {}, *history_alone_[2][3] = {};
    SDL_GPUGraphicsPipeline* added_[2][2][3] = {}; // as pipeline_, with the app's code
    Uint32 added_pictures_ = 0;
    SDL_GPUGraphicsPipeline *sharpen_ = nullptr, *motion_ = nullptr, *cells_ = nullptr;
    SDL_GPUSampler *point_ = nullptr, *linear_ = nullptr;
    SDL_GPUTexture *color_ = nullptr, *history_[2] = {};
    SDL_GPUTexture *moved_ = nullptr, *moved_depth_ = nullptr, *moves_ = nullptr;
    float moved_size_[4] = {};   // of the part drawn, and one over all; 0: nothing moved
    EyeViews before_;
    bool valid_ = false;
    Outline2 outline_[2];                // what the buffer is made for
    Uint32 whole_ = 0, corners_ = 0;     // what it has: ViewCells
    SDL_GPUBuffer* corners_buffer_ = nullptr;
    SDL_GPUTransferBuffer* corners_up_ = nullptr;
    static constexpr Uint32 kMostCorners = 8192;
    void divide(SDL_GPUCommandBuffer* cmd); // the corners
    float jitter_[2] = {}; // pixels
    unsigned step_ = 0;
};

} // namespace gt3r::render
