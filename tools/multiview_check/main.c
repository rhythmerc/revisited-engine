/* Checks SDL_GPU's multiview render passes (the SDL patch cmake/patches/sdl-gpu-multiview.patch) without a window or
 * a headset: one pass draws into both layers of a 2-layer target, each view its own triangle and color, with a depth
 * target, at 1 and 4 samples (resolved); then a plain pass draws into one layer of the same target. Both layers are
 * read back and checked.
 *
 *   multiview_check <dir with mv.vert.spv, mv.frag.spv, plain.vert.spv>
 */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <string.h>

/* The Vulkan 1.1 features struct, as vulkan_core.h has it (no Vulkan headers needed). */
typedef struct {
    int sType;
    void *pNext;
    Uint32 storageBuffer16BitAccess, uniformAndStorageBuffer16BitAccess, storagePushConstant16, storageInputOutput16;
    Uint32 multiview, multiviewGeometryShader, multiviewTessellationShader;
    Uint32 variablePointersStorageBuffer, variablePointers, protectedMemory, samplerYcbcrConversion, shaderDrawParameters;
} Vk11Features;
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES 49
#define VK_MAKE_API_VERSION(variant, major, minor, patch) \
    ((((Uint32)(variant)) << 29U) | (((Uint32)(major)) << 22U) | (((Uint32)(minor)) << 12U) | ((Uint32)(patch)))

enum { W = 64, H = 64 };

static int failures = 0;
#define CHECK(c, ...)                                                                \
    do {                                                                             \
        if (!(c)) {                                                                  \
            printf("FAIL: " __VA_ARGS__);                                            \
            printf(" (%s)\n", SDL_GetError());                                       \
            failures += 1;                                                           \
        }                                                                            \
    } while (0)

static SDL_GPUShader *load_shader(SDL_GPUDevice *dev, const char *dir, const char *name, SDL_GPUShaderStage stage) {
    char path[1024];
    SDL_snprintf(path, sizeof(path), "%s/%s.spv", dir, name);
    size_t size = 0;
    void *code = SDL_LoadFile(path, &size);
    if (!code) {
        printf("cannot read %s\n", path);
        return NULL;
    }
    SDL_GPUShaderCreateInfo info;
    SDL_zero(info);
    info.code = code;
    info.code_size = size;
    info.entrypoint = "main";
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.stage = stage;
    SDL_GPUShader *s = SDL_CreateGPUShader(dev, &info);
    SDL_free(code);
    return s;
}

static SDL_GPUGraphicsPipeline *make_pipeline(SDL_GPUDevice *dev, SDL_GPUShader *vs, SDL_GPUShader *fs, SDL_GPUSampleCount samples,
                                              Uint32 views) {
    SDL_GPUColorTargetDescription color;
    SDL_zero(color);
    color.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUGraphicsPipelineCreateInfo info;
    SDL_zero(info);
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.multisample_state.sample_count = samples;
    info.depth_stencil_state.enable_depth_test = true;
    info.depth_stencil_state.enable_depth_write = true;
    info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
    info.target_info.num_color_targets = 1;
    info.target_info.color_target_descriptions = &color;
    info.target_info.has_depth_stencil_target = true;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    info.props = SDL_CreateProperties();
    SDL_SetNumberProperty(info.props, SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_VIEW_COUNT_NUMBER, views);
    SDL_GPUGraphicsPipeline *p = SDL_CreateGPUGraphicsPipeline(dev, &info);
    SDL_DestroyProperties(info.props);
    return p;
}

static SDL_GPUTexture *make_texture(SDL_GPUDevice *dev, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage,
                                    SDL_GPUSampleCount samples) {
    SDL_GPUTextureCreateInfo info;
    SDL_zero(info);
    info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
    info.format = format;
    info.usage = usage;
    info.width = W;
    info.height = H;
    info.layer_count_or_depth = 2;
    info.num_levels = 1;
    info.sample_count = samples;
    return SDL_CreateGPUTexture(dev, &info);
}

/* Both layers of `t` (RGBA8) read back into out[2][W*H]. */
static bool read_layers(SDL_GPUDevice *dev, SDL_GPUTexture *t, Uint32 out[2][W * H]) {
    SDL_GPUTransferBufferCreateInfo tb;
    SDL_zero(tb);
    tb.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tb.size = 2 * W * H * 4;
    SDL_GPUTransferBuffer *buf = SDL_CreateGPUTransferBuffer(dev, &tb);
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(dev);
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
    for (Uint32 layer = 0; layer < 2; layer += 1) {
        SDL_GPUTextureRegion src;
        SDL_zero(src);
        src.texture = t;
        src.layer = layer;
        src.w = W, src.h = H, src.d = 1;
        SDL_GPUTextureTransferInfo dst;
        SDL_zero(dst);
        dst.transfer_buffer = buf;
        dst.offset = layer * W * H * 4;
        SDL_DownloadFromGPUTexture(copy, &src, &dst);
    }
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(dev, true, &fence, 1);
    SDL_ReleaseGPUFence(dev, fence);
    const Uint8 *p = SDL_MapGPUTransferBuffer(dev, buf, false);
    if (!p) return false;
    memcpy(out, p, 2 * W * H * 4);
    SDL_UnmapGPUTransferBuffer(dev, buf);
    SDL_ReleaseGPUTransferBuffer(dev, buf);
    return true;
}

static Uint32 rgba(Uint8 r, Uint8 g, Uint8 b) { return (Uint32)r | ((Uint32)g << 8) | ((Uint32)b << 16) | 0xFF000000u; }

/* A pixel inside the left triangle (x 8) and one inside the right one (x 40), at mid height. */
static void check_halves(const char *what, const Uint32 *layer, Uint32 left, Uint32 right) {
    const Uint32 l = layer[(H / 2) * W + 8], r = layer[(H / 2) * W + 40];
    if (l != left || r != right) {
        printf("FAIL: %s: left %08x (want %08x), right %08x (want %08x)\n", what, l, left, r, right);
        failures += 1;
    } else {
        printf("ok   %s\n", what);
    }
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        printf("SDL_Init: %s\n", SDL_GetError());
        return 2;
    }
    Vk11Features vk11;
    SDL_zero(vk11);
    vk11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    vk11.multiview = 1;
    SDL_GPUVulkanOptions options;
    SDL_zero(options);
    options.vulkan_api_version = VK_MAKE_API_VERSION(0, 1, 2, 0);
    options.feature_list = &vk11;
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, true);
    SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
    SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &options);
    SDL_GPUDevice *dev = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    if (!dev) {
        printf("no GPU device: %s\n", SDL_GetError());
        return 2;
    }
    const Sint64 max_views = SDL_GetNumberProperty(SDL_GetGPUDeviceProperties(dev), SDL_PROP_GPU_DEVICE_MAX_VIEWS_NUMBER, 0);
    printf("device: %s, max views %d\n", SDL_GetStringProperty(SDL_GetGPUDeviceProperties(dev), SDL_PROP_GPU_DEVICE_NAME_STRING, "?"),
           (int)max_views);
    CHECK(max_views >= 2, "the device has multiview");

    SDL_GPUShader *mv_vs = load_shader(dev, dir, "mv.vert", SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader *plain_vs = load_shader(dev, dir, "plain.vert", SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader *fs = load_shader(dev, dir, "mv.frag", SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (!mv_vs || !plain_vs || !fs) return 2;

    static Uint32 layers[2][W * H];
    const Uint32 red = rgba(255, 0, 0), blue = rgba(0, 0, 255), green = rgba(0, 255, 0), clear = rgba(0, 0, 0);
    const SDL_GPUSampleCount counts[2] = {SDL_GPU_SAMPLECOUNT_1, SDL_GPU_SAMPLECOUNT_4};
    for (int c = 0; c < 2; c += 1) {
        const SDL_GPUSampleCount samples = counts[c];
        const bool msaa = samples != SDL_GPU_SAMPLECOUNT_1;
        char what[128];
        SDL_GPUTexture *color = make_texture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                             SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | (msaa ? 0 : SDL_GPU_TEXTUREUSAGE_SAMPLER), samples);
        SDL_GPUTexture *resolve = msaa ? make_texture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                      SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1)
                                       : NULL;
        SDL_GPUTexture *depth = make_texture(dev, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, samples);
        SDL_GPUGraphicsPipeline *mv = make_pipeline(dev, mv_vs, fs, samples, 2);
        SDL_GPUGraphicsPipeline *plain = make_pipeline(dev, plain_vs, fs, samples, 1);
        SDL_snprintf(what, sizeof(what), "%d samples: textures and pipelines made", msaa ? 4 : 1);
        CHECK(color && depth && (!msaa || resolve) && mv && plain, "%s", what);
        if (!color || !depth || (msaa && !resolve) || !mv || !plain) continue;

        // One pass, both views.
        SDL_GPUColorTargetInfo ct;
        SDL_zero(ct);
        ct.texture = color;
        ct.load_op = SDL_GPU_LOADOP_CLEAR;
        ct.store_op = msaa ? SDL_GPU_STOREOP_RESOLVE : SDL_GPU_STOREOP_STORE;
        ct.resolve_texture = resolve;
        ct.clear_color = (SDL_FColor){0, 0, 0, 1};
        SDL_GPUDepthStencilTargetInfo dt;
        SDL_zero(dt);
        dt.texture = depth;
        dt.clear_depth = 1;
        dt.load_op = SDL_GPU_LOADOP_CLEAR;
        dt.store_op = SDL_GPU_STOREOP_DONT_CARE;
        dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(dev);
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPassWithViews(cmd, &ct, 1, &dt, 2);
        CHECK(pass != NULL, "a multiview pass begins");
        if (pass) {
            SDL_BindGPUGraphicsPipeline(pass, mv);
            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            SDL_EndGPURenderPass(pass);
        }
        SDL_SubmitGPUCommandBuffer(cmd);
        SDL_GPUTexture *shown = msaa ? resolve : color;
        if (read_layers(dev, shown, layers)) {
            SDL_snprintf(what, sizeof(what), "%d samples: view 0 drew its left half red", msaa ? 4 : 1);
            check_halves(what, layers[0], red, clear);
            SDL_snprintf(what, sizeof(what), "%d samples: view 1 drew its right half blue", msaa ? 4 : 1);
            check_halves(what, layers[1], clear, blue);
        }

        // A plain pass into layer 1 alone, keeping layer 0.
        ct.layer_or_depth_plane = 1;
        ct.resolve_layer = 1;
        dt.layer = 1;
        cmd = SDL_AcquireGPUCommandBuffer(dev);
        pass = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);
        CHECK(pass != NULL, "a plain pass into one layer begins");
        if (pass) {
            SDL_BindGPUGraphicsPipeline(pass, plain);
            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            SDL_EndGPURenderPass(pass);
        }
        SDL_SubmitGPUCommandBuffer(cmd);
        if (read_layers(dev, shown, layers)) {
            SDL_snprintf(what, sizeof(what), "%d samples: a plain pass after it fills layer 1 green", msaa ? 4 : 1);
            check_halves(what, layers[1], green, green);
            SDL_snprintf(what, sizeof(what), "%d samples: layer 0 kept", msaa ? 4 : 1);
            check_halves(what, layers[0], red, clear);
        }
        SDL_ReleaseGPUGraphicsPipeline(dev, mv);
        SDL_ReleaseGPUGraphicsPipeline(dev, plain);
        SDL_ReleaseGPUTexture(dev, color);
        if (resolve) SDL_ReleaseGPUTexture(dev, resolve);
        SDL_ReleaseGPUTexture(dev, depth);
    }
    SDL_ReleaseGPUShader(dev, mv_vs);
    SDL_ReleaseGPUShader(dev, plain_vs);
    SDL_ReleaseGPUShader(dev, fs);
    SDL_DestroyGPUDevice(dev);
    SDL_Quit();
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
