#pragma once

// Private to src/xr: the OpenXR state behind xr::Session (xr_session.cpp: instance, session,
// spaces, swapchains, frames; xr_input.cpp: controller actions and the virtual gamepad;
// xr_runtimes.cpp: the runtimes a desktop has).

#if GT3R_XR

#include "xr/xr_session.h"

// OpenXR's own headers first, so SDL_openxr.h uses their types.
#include <openxr/openxr.h>

#include <SDL3/SDL_openxr.h>

#include <array>
#include <mutex>
#include <string>
#include <vector>

namespace gt3r::xr {

// An OpenXR structure with its type set and everything else zero.
template <class T>
T xr_init(XrStructureType type) {
    T v{};
    v.type = type;
    return v;
}

// Core functions, resolved through xrGetInstanceProcAddr once the instance exists.
#define GT3R_XR_FUNCTIONS(X)                                                                                  \
    X(xrDestroyInstance) X(xrGetInstanceProperties) X(xrPollEvent) X(xrResultToString)                        \
    X(xrGetSystemProperties) X(xrBeginSession) X(xrEndSession) X(xrDestroySession) X(xrRequestExitSession)    \
    X(xrCreateReferenceSpace) X(xrDestroySpace)                                                               \
    X(xrLocateSpace) X(xrLocateViews) X(xrEnumerateViewConfigurationViews) X(xrEnumerateSwapchainImages)      \
    X(xrWaitFrame) X(xrBeginFrame) X(xrEndFrame) X(xrAcquireSwapchainImage) X(xrWaitSwapchainImage)           \
    X(xrReleaseSwapchainImage) X(xrStringToPath) X(xrCreateActionSet) X(xrDestroyActionSet) X(xrCreateAction) \
    X(xrSuggestInteractionProfileBindings) X(xrAttachSessionActionSets) X(xrSyncActions)                      \
    X(xrGetActionStateBoolean) X(xrGetActionStateFloat) X(xrGetActionStateVector2f) X(xrGetActionStatePose)   \
    X(xrCreateActionSpace) X(xrApplyHapticFeedback) X(xrStopHapticFeedback)

// N quad layers, each with its type set.
template <size_t N>
std::array<XrCompositionLayerQuad, N> quad_layers() {
    std::array<XrCompositionLayerQuad, N> q;
    q.fill(xr_init<XrCompositionLayerQuad>(XR_TYPE_COMPOSITION_LAYER_QUAD));
    return q;
}

struct Chain {
    XrSwapchain handle = XR_NULL_HANDLE;
    SDL_GPUTexture** images = nullptr; // indexed by xrAcquireSwapchainImage
    int w = 0, h = 0;
    u32 acquired = 0;
    bool held = false;
    bool foveated = false; // its images have density maps from the runtime (XR_FB_foveation_vulkan)
};

// Controllers (xr_input.cpp).
struct Input {
    XrActionSet set = XR_NULL_HANDLE;
    XrPath hand[2] = {}; // /user/hand/left, /user/hand/right
    XrAction trigger = XR_NULL_HANDLE, squeeze = XR_NULL_HANDLE, stick = XR_NULL_HANDLE, stick_click = XR_NULL_HANDLE;
    XrAction a = XR_NULL_HANDLE, b = XR_NULL_HANDLE, x = XR_NULL_HANDLE, y = XR_NULL_HANDLE, menu = XR_NULL_HANDLE;
    XrAction grip_pose = XR_NULL_HANDLE, aim_pose = XR_NULL_HANDLE, haptic = XR_NULL_HANDLE;
    XrSpace grip_space[2] = {}, aim_space[2] = {};
    // Last frame's controller state.
    float trigger_v[2] = {}, squeeze_v[2] = {};
    float stick_v[2][2] = {};
    bool click[2] = {}, btn_a = false, btn_b = false, btn_x = false, btn_y = false, btn_menu = false;
    bool grip_valid[2] = {}, aim_valid[2] = {};
    Pose grip[2], aim[2];
    // Steering wheel (Settings::wheel): held while both grips are squeezed.
    bool wheel_held = false;
    float wheel_zero = 0;  // hands' angle when grabbed (radians)
    float wheel_angle = 0; // current, relative to wheel_zero
    // Rumble from the virtual gamepad (0..1 per side), re-sent every frame while on.
    float rumble[2] = {};
    Uint64 rumble_until = 0;
    // The app's own vibration (Session::haptic_waveform, vibrate): until then, the rumble is not renewed over it.
    Uint64 haptics_until = 0;
    float haptic_rate[2] = {}; // each hand's waveform samples a second, once the runtime has said
    SDL_JoystickID pad_id = 0;
    SDL_Joystick* pad = nullptr;
};

struct Session::Impl {
    SDL_GPUDevice* device = nullptr;
    SDL_Renderer* renderer = nullptr;
    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    PFN_xrGetInstanceProcAddr gipa = nullptr;
#define GT3R_XR_DECLARE(f) PFN_##f f = nullptr;
    GT3R_XR_FUNCTIONS(GT3R_XR_DECLARE)
#undef GT3R_XR_DECLARE
    // XR_FB_display_refresh_rate (optional)
    PFN_xrEnumerateDisplayRefreshRatesFB xrEnumerateDisplayRefreshRatesFB = nullptr;
    PFN_xrRequestDisplayRefreshRateFB xrRequestDisplayRefreshRateFB = nullptr;
    PFN_xrGetDisplayRefreshRateFB xrGetDisplayRefreshRateFB = nullptr;
    // XR_EXT_performance_settings (optional)
    PFN_xrPerfSettingsSetPerformanceLevelEXT xrPerfSettingsSetPerformanceLevelEXT = nullptr;
    // XR_FB_foveation with its configuration, XR_FB_foveation_vulkan and XR_FB_swapchain_update_state (optional, all
    // four): the eye image's density maps
    PFN_xrCreateFoveationProfileFB xrCreateFoveationProfileFB = nullptr;
    PFN_xrDestroyFoveationProfileFB xrDestroyFoveationProfileFB = nullptr;
    PFN_xrUpdateSwapchainFB xrUpdateSwapchainFB = nullptr;
    bool foveation = false;  // the runtime and the device have it
    bool foveated = false;   // the eye image has density maps (Session::foveated)
    int foveation_level = 0; // the level its profile has
    // XR_KHR_visibility_mask (optional): what the lenses show of each eye (Session::lens_area)
    PFN_xrGetVisibilityMaskKHR xrGetVisibilityMaskKHR = nullptr;
    int lens_changes = 0;
    // XR_FB_space_warp (optional): motion vectors and depth with the eyes (Session::space_warp_targets)
    bool space_warp = false;
#ifdef XR_META_recommended_layer_resolution
    // XR_META_recommended_layer_resolution (optional): asked while an app's resolution follows the load (end_frame)
    PFN_xrGetRecommendedLayerResolutionMETA xrGetRecommendedLayerResolutionMETA = nullptr;
    bool recommended_told = false;
#endif
    // XR_KHR_android_surface_swapchain (optional; openxr_platform.h's, with JNI's headers: the surface is a jobject)
    XrResult (XRAPI_PTR* xrCreateSwapchainAndroidSurfaceKHR)(XrSession, const XrSwapchainCreateInfo*, XrSwapchain*, void**) = nullptr;
    // XR_META_performance_metrics (optional): Session::gpu_load's counters, null paths those the runtime has not
    PFN_xrEnumeratePerformanceMetricsCounterPathsMETA xrEnumeratePerformanceMetricsCounterPathsMETA = nullptr;
    PFN_xrSetPerformanceMetricsStateMETA xrSetPerformanceMetricsStateMETA = nullptr;
    PFN_xrQueryPerformanceMetricsCounterMETA xrQueryPerformanceMetricsCounterMETA = nullptr;
    bool metrics = false, metrics_on = false;
    XrPath metric_paths[3] = {};
    bool layer_settings = false; // XR_FB_composition_layer_settings (optional): Settings::sharpening
    int warp_w = 0, warp_h = 0; // the runtime's recommended size
    SDL_GPUTextureFormat warp_depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    Chain motion, warp_depth;   // two layers each, made on first use
    bool warp_frame = false;    // this frame's motion and depth images are acquired
    float warp_z0 = 0, warp_z1 = 0; // metres at depth 0 and at depth 1
    std::vector<float> rates;
    float rate = 72;
    // XR_FB_haptic_pcm (optional): the controllers' vibration as a waveform (Session::haptic_waveform)
    bool haptic_pcm = false;
#ifdef XR_FB_haptic_pcm
    PFN_xrGetDeviceSampleRateFB xrGetDeviceSampleRateFB = nullptr;
#endif
    // XR_EXT_haptic_parametric (optional): amplitude and frequency over time, and clicks (Session::haptic_parametric)
    bool haptic_parametric = false;
#ifdef XR_EXT_haptic_parametric
    PFN_xrHapticParametricGetPropertiesEXT xrHapticParametricGetPropertiesEXT = nullptr;
#endif
    // XR_VALVE_frame_controller_interaction (optional): Steam Frame controllers' own bindings
    bool frame_controllers = false;

    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool running = false, exit = false, focus_lost = false;
    XrSpace base_local = XR_NULL_HANDLE; // the runtime's LOCAL space
    XrSpace local = XR_NULL_HANDLE;      // our seated space: LOCAL re-centred on the head
    XrSpace view_space = XR_NULL_HANDLE;
    bool centred = false; // the seated space has been centred once on a tracked head

    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    bool srgb = true; // the swapchains are sRGB (present.frag decodes into them)
    // The present pass: canvases drawn into the swapchain images (a copy into them stalls).
    SDL_GPUGraphicsPipeline* present = nullptr;
    SDL_GPUSampler* present_sampler = nullptr;
    // The desktop's window (Session::mirror_to).
    SDL_Window* mirror = nullptr;
    SDL_GPUGraphicsPipeline* mirror_opaque = nullptr;
    SDL_GPUGraphicsPipeline* mirror_panel = nullptr; // the HUD over the eye
    SDL_GPUSampler* mirror_sampler = nullptr;
    SDL_PixelFormat canvas_format = SDL_PIXELFORMAT_ABGR8888; // = GpuContext::kColorFormat
    Chain eyes[2], quad;
    Chain pointer;                   // Session::show_pointer: its picture (xr/pointer_quads.h), made and drawn on first use
    SDL_Texture* pointer_picture = nullptr; // until it is drawn
    bool pointer_drawn = false, pointer_failed = false;
    Chain eye_array; // Session::eye_array: both eyes, made on first use
    // Session::add_picture's, each drawn into its chain once (it stays the chain's latest image).
    struct Picture {
        Chain chain;
        SDL_Texture* texture = nullptr;
        bool drawn = false;
        bool surface = false; // Session::add_surface_picture's: drawn by others
    };
    std::vector<Picture> pictures;
    struct ShownPicture {
        int id = 0;
        Pose pose;
        float width = 0, alpha = 1;
        Session::PicturePart part{};
    };
    std::vector<ShownPicture> shown_pictures; // this frame's (Session::show_picture)
    bool color_scale = false;                 // XR_KHR_composition_layer_color_scale_bias: pictures fade
    int most_w = 0, most_h = 0; // the largest eye image the runtime takes
    bool eye_array_frame = false; // this frame's eye_array image is acquired (held)
    XrFrameState frame = xr_init<XrFrameState>(XR_TYPE_FRAME_STATE);
    bool frame_open = false;
    // Settings::half_rate: the last drawn frame's layers, sent again at the next display time (Session::begin_frame).
    struct Repeat {
        XrCompositionLayerProjection proj = xr_init<XrCompositionLayerProjection>(XR_TYPE_COMPOSITION_LAYER_PROJECTION);
        XrCompositionLayerProjectionView views[2] = {
            xr_init<XrCompositionLayerProjectionView>(XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW),
            xr_init<XrCompositionLayerProjectionView>(XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW)};
        XrCompositionLayerSettingsFB settings = xr_init<XrCompositionLayerSettingsFB>(XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB);
        static constexpr int kQuads = 1 + 2 * Session::kMostPointers + Session::kMostPictures;
        std::array<XrCompositionLayerQuad, kQuads> quads = quad_layers<kQuads>();
        std::array<XrCompositionLayerColorScaleBiasKHR, kQuads> fades{};
        const XrCompositionLayerBaseHeader* layers[1 + kQuads] = {};

        u32 count = 0;
        bool due = false; // the last frame was drawn: the next is its repeat
    } repeat;
    bool ahead = false; // half rate: the frame open is drawn for the refresh after the one just repeated (begin_frame)
    XrView views[2] = {xr_init<XrView>(XR_TYPE_VIEW), xr_init<XrView>(XR_TYPE_VIEW)};
    Pose head;
    std::mutex shared; // the session's state and `local`: held where they change, and by look_ahead and update_input on other threads

    Input input;

    // GT3R_VR_TIMING=1: where each frame's time goes, logged every few seconds (ms sums).
    struct Timing {
        bool on = false;
        Uint64 last_wait_end = 0, window_start = 0;
        double period = 0, wait = 0, app = 0, images = 0, copy = 0, end = 0;
        int frames = 0;
    } timing;

    bool check(XrResult r, const char* what) const;
    bool load_functions();
    // A swapchain of the eyes' format (else `format`) for colour targets (else `usage`); `next` chained to its create info.
    bool make_chain(Chain& c, int w, int h, u32 layers = 1, SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID,
                    XrSwapchainUsageFlags usage = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT, const void* next = nullptr);
    bool acquire(Chain& c);
    void release(Chain& c);
    void apply_foveation(int level); // the eye image's profile at this level (0..3)
    void release_chain(Chain& c);
    bool make_space(XrReferenceSpaceType type, const XrPosef& pose, XrSpace& out);
    SDL_GPUGraphicsPipeline* canvas_pipeline(SDL_GPUTextureFormat target, bool premultiplied);
    SDL_GPUSampler* canvas_sampler(SDL_GPUFilter filter);
    bool make_present_pipeline();
    void draw_mirror(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* canvas, int canvas_w, int canvas_h, SDL_GPUTexture* eye,
                     int eye_w, int eye_h);
    void release_mirror();
    void apply_refresh_rate(int hz);
    // xr_input.cpp
    bool create_input();
    void destroy_input();
};

XrPosef to_xr(const Pose& p);
Pose from_xr(const XrPosef& p);

// xr_runtimes.cpp: OpenXR runtimes on this computer besides the system's choice ([vr] runtime).
struct RuntimeFile {
    std::string key;      // the [vr] runtime setting: steamvr, meta
    std::string name;     // for Settings
    std::string manifest; // its JSON manifest (the loader's XR_RUNTIME_JSON)
};
std::vector<RuntimeFile> installed_runtimes(); // Windows; elsewhere none
std::string system_runtime();                  // the system's choice (Windows: the registry's), empty if unknown
bool steamvr_running();                        // its server
bool steamvr_compositor_running();
bool start_steamvr(const std::string& manifest); // as its own shortcut does (vrstartup)
bool same_file(const std::string& a, const std::string& b);

} // namespace gt3r::xr

#endif // GT3R_XR
