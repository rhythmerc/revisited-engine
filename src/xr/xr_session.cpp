#if GT3R_XR

#include "xr/xr_internal.h"

#include "base/app_identity.h"
#include "base/config.h"
#include "base/log.h"
#include "render/shaders/generated/present_frag.h"
#include "render/shaders/generated/present_vert.h"
#include "xr/pointer_quads.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace gt3r::xr {

namespace {

constexpr XrViewConfigurationType kStereo = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

SDL_GPUTexture* gpu_texture(SDL_Texture* t) {
    return static_cast<SDL_GPUTexture*>(
        SDL_GetPointerProperty(SDL_GetTextureProperties(t), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
}

// Optional instance extensions, used when the runtime has them.
const char kFrameControllers[] = "XR_VALVE_frame_controller_interaction"; // (newer than our headers)
const char kAndroidSurface[] = "XR_KHR_android_surface_swapchain"; // (openxr_platform.h's)
const char kFoveationVulkan[] = "XR_FB_foveation_vulkan"; // (openxr_platform.h's, with Vulkan's headers)
const char* const kOptionalExtensions[] = {
    XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME,
    XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME,
    kFrameControllers,
    XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME,
    XR_FB_FOVEATION_EXTENSION_NAME,
    XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME,
    kFoveationVulkan,
#ifdef SDL_PLATFORM_ANDROID
    kAndroidSurface,
#endif
    XR_KHR_VISIBILITY_MASK_EXTENSION_NAME,
    XR_FB_SPACE_WARP_EXTENSION_NAME,
    XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME,
    XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME,
    XR_META_PERFORMANCE_METRICS_EXTENSION_NAME,
#ifdef XR_META_recommended_layer_resolution
    XR_META_RECOMMENDED_LAYER_RESOLUTION_EXTENSION_NAME,
#endif
#ifdef XR_FB_haptic_pcm
    XR_FB_HAPTIC_PCM_EXTENSION_NAME,
#endif
#ifdef XR_EXT_haptic_parametric
    XR_EXT_HAPTIC_PARAMETRIC_EXTENSION_NAME,
#endif
};

float clampf(float v, float lo, float hi) { return std::isfinite(v) ? std::clamp(v, lo, hi) : lo; }

std::optional<float> number(const IniDocument& cfg, const char* key) {
    auto v = cfg.get("vr", key);
    if (!v || v->empty()) return std::nullopt;
    char* end = nullptr;
    float f = std::strtof(v->c_str(), &end);
    if (end == v->c_str()) return std::nullopt;
    return f;
}

bool flag(const IniDocument& cfg, const char* key, bool fallback) {
    auto v = cfg.get("vr", key);
    if (!v) return fallback;
    std::string s = to_lower(*v);
    return s == "on" || s == "1" || s == "true" || s == "yes";
}

std::string fmt(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.2f", double(v));
    return b;
}

} // namespace

// SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER with Vulkan 1.1's multiview feature. The feature struct as
// vulkan_core.h has it (VkPhysicalDeviceMultiviewFeatures; Vulkan 1.1, which every OpenXR Vulkan runtime has).
struct VulkanOptions {
    struct {
        int sType = 1000053001; // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES
        void* pNext = nullptr;
        Uint32 multiview = 1, multiviewGeometryShader = 0, multiviewTessellationShader = 0;
    } multiview;
    SDL_GPUVulkanOptions options{};
};

// A call in which the runtime may use the queue (Session::guard_queue).
static XrResult queued(const std::function<XrResult()>& call);

XrPosef to_xr(const Pose& p) {
    XrPosef r;
    r.orientation = {p.qx, p.qy, p.qz, p.qw};
    r.position = {p.pos.x, p.pos.y, p.pos.z};
    return r;
}

Pose from_xr(const XrPosef& p) {
    Pose r;
    r.pos = {p.position.x, p.position.y, p.position.z};
    r.qw = p.orientation.w, r.qx = p.orientation.x, r.qy = p.orientation.y, r.qz = p.orientation.z;
    return r;
}

// ---------------------------------------------------------------------------
// Settings

Settings Settings::load(const IniDocument& cfg) {
    Settings s;
    s.stereo = flag(cfg, "stereo", s.stereo);
    s.level_horizon = flag(cfg, "level_horizon", s.level_horizon);
    if (auto v = number(cfg, "body_roll"); v && std::isfinite(*v)) s.body_roll = clampf(*v, 0, 100) / 100.0f;
    s.show_car = flag(cfg, "car_body", s.show_car);
    s.clear_windows = to_lower(cfg.get("vr", "car_windows").value_or("clear")) != "tinted";
    s.wheel = to_lower(cfg.get("vr", "steering").value_or("stick")) == "wheel";
    if (auto v = number(cfg, "wheel_degrees")) s.wheel_degrees = int(clampf(*v, 90, 900));
    if (auto v = number(cfg, "screen_distance")) s.screen_distance = clampf(*v, 1.0f, 10.0f);
    if (auto v = number(cfg, "screen_width")) s.screen_width = clampf(*v, 0.8f, 12.0f);
    if (auto v = number(cfg, "hud_distance")) s.hud_distance = clampf(*v, 0.5f, 5.0f);
    if (auto v = number(cfg, "hud_width")) s.hud_width = clampf(*v, 0.4f, 5.0f);
    if (auto v = number(cfg, "hud_drop")) s.hud_drop = clampf(*v, -1.0f, 1.0f);
    if (auto v = number(cfg, "seat_forward")) s.seat_forward = clampf(*v, -0.6f, 0.6f);
    if (auto v = number(cfg, "seat_height")) s.seat_height = clampf(*v, -0.6f, 0.6f);
    const std::string side = to_lower(cfg.get("vr", "seat_side").value_or("center"));
    s.seat_side = side == "left" ? SeatSide::Left : side == "right" ? SeatSide::Right : side == "car" ? SeatSide::Car : SeatSide::Center;
    if (auto v = number(cfg, "seat_offset")) s.seat_offset = clampf(*v, 0.1f, 0.6f);
    if (auto v = number(cfg, "refresh")) s.refresh_hz = int(clampf(*v, 60, 144));
    if (auto v = number(cfg, "resolution")) s.eye_scale = clampf(*v, 0.5f, 1.5f);
    if (auto v = number(cfg, "foveation")) s.foveation = int(clampf(*v, 0, 3));
    s.space_warp = flag(cfg, "space_warp", s.space_warp);
    s.half_rate = flag(cfg, "half_rate", s.half_rate);
    if (auto v = number(cfg, "sharpening")) s.sharpening = int(clampf(*v, 0, 2));
    return s;
}

void Settings::save(IniDocument& cfg) const {
    cfg.set("vr", "stereo", stereo ? "on" : "off");
    cfg.set("vr", "level_horizon", level_horizon ? "on" : "off");
    cfg.set("vr", "body_roll", std::to_string(int(std::lround(body_roll * 100))));
    cfg.set("vr", "car_body", show_car ? "on" : "off");
    cfg.set("vr", "car_windows", clear_windows ? "clear" : "tinted");
    cfg.set("vr", "steering", wheel ? "wheel" : "stick");
    cfg.set("vr", "wheel_degrees", std::to_string(wheel_degrees));
    cfg.set("vr", "screen_distance", fmt(screen_distance));
    cfg.set("vr", "screen_width", fmt(screen_width));
    cfg.set("vr", "hud_distance", fmt(hud_distance));
    cfg.set("vr", "hud_width", fmt(hud_width));
    cfg.set("vr", "hud_drop", fmt(hud_drop));
    cfg.set("vr", "seat_forward", fmt(seat_forward));
    cfg.set("vr", "seat_height", fmt(seat_height));
    static const char* const kSides[] = {"center", "left", "right", "car"};
    cfg.set("vr", "seat_side", kSides[size_t(seat_side)]);
    cfg.set("vr", "seat_offset", fmt(seat_offset));
    cfg.set("vr", "refresh", std::to_string(refresh_hz));
    cfg.set("vr", "resolution", fmt(eye_scale));
    cfg.set("vr", "foveation", std::to_string(foveation));
    cfg.set("vr", "space_warp", space_warp ? "on" : "off");
    cfg.set("vr", "half_rate", half_rate ? "on" : "off");
    cfg.set("vr", "sharpening", std::to_string(sharpening));
}

// ---------------------------------------------------------------------------
// Device and session

namespace {

#if !defined(__ANDROID__)
enum class Probe { Headset, NoHeadset, NoRuntime };

// An instance of the runtime the loader picks now, and whether it has a headset. It stays while
// this lives: SteamVR started by it shuts down again (~20 s later) once it has no instance. One
// at a time (the loader allows one instance).
class RuntimeLook {
public:
    RuntimeLook() {
        if (!(loaded_ = SDL_OpenXR_LoadLibrary())) return;
        gipa_ = reinterpret_cast<PFN_xrGetInstanceProcAddr>(SDL_OpenXR_GetXrGetInstanceProcAddr());
        PFN_xrCreateInstance create_instance = nullptr;
        auto ci = xr_init<XrInstanceCreateInfo>(XR_TYPE_INSTANCE_CREATE_INFO);
        std::snprintf(ci.applicationInfo.applicationName, sizeof(ci.applicationInfo.applicationName), "%s", app_identity().name.c_str());
        ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
        const XrResult r = fn(XR_NULL_HANDLE, "xrCreateInstance", create_instance) ? create_instance(&ci, &inst_)
                                                                                   : XR_ERROR_RUNTIME_UNAVAILABLE;
        if (XR_FAILED(r)) {
            LOG_INFO("VR: no OpenXR runtime (%d)", int(r));
            inst_ = XR_NULL_HANDLE;
            return;
        }
        fn(inst_, "xrDestroyInstance", destroy_);
        PFN_xrGetInstanceProperties properties = nullptr;
        auto ip = xr_init<XrInstanceProperties>(XR_TYPE_INSTANCE_PROPERTIES);
        name_ = fn(inst_, "xrGetInstanceProperties", properties) && XR_SUCCEEDED(properties(inst_, &ip)) ? ip.runtimeName
                                                                                                         : "?";
        check();
    }
    ~RuntimeLook() {
        if (inst_ && destroy_) destroy_(inst_);
        if (loaded_) SDL_OpenXR_UnloadLibrary();
    }
    RuntimeLook(const RuntimeLook&) = delete;
    RuntimeLook& operator=(const RuntimeLook&) = delete;

    // Looks for the headset (again).
    Probe check() {
        PFN_xrGetSystem get_system = nullptr;
        if (!inst_ || !fn(inst_, "xrGetSystem", get_system)) return result_ = Probe::NoRuntime;
        auto gi = xr_init<XrSystemGetInfo>(XR_TYPE_SYSTEM_GET_INFO);
        gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XrSystemId system = XR_NULL_SYSTEM_ID;
        const XrResult r = get_system(inst_, &gi, &system);
        if (XR_SUCCEEDED(r)) LOG_INFO("VR: %s has a headset", name_.c_str());
        else LOG_INFO("VR: %s has no headset (%d)", name_.c_str(), int(r));
        return result_ = XR_SUCCEEDED(r) ? Probe::Headset : Probe::NoHeadset;
    }
    Probe result() const { return result_; }

private:
    template <class F>
    bool fn(XrInstance inst, const char* name, F& f) {
        f = nullptr;
        if (gipa_) gipa_(inst, name, reinterpret_cast<PFN_xrVoidFunction*>(&f));
        return f != nullptr;
    }
    bool loaded_ = false;
    PFN_xrGetInstanceProcAddr gipa_ = nullptr;
    XrInstance inst_ = XR_NULL_HANDLE;
    PFN_xrDestroyInstance destroy_ = nullptr;
    std::string name_;
    Probe result_ = Probe::NoRuntime;
};
#endif

// Desktops: points the loader (XR_RUNTIME_JSON) at the first of the candidates with a headset:
// the [vr] runtime chosen, or (auto) the system's choice, then SteamVR while it runs. A PC with
// Meta Horizon Link has Meta's as the system's choice, while a Steam Frame or a headset streamed
// by Steam Link is in SteamVR (only the game added to Steam and started there got it). A
// player's own XR_RUNTIME_JSON: that one. False: no headset.
bool choose_runtime(const std::string& choice) {
#if defined(__ANDROID__)
    (void)choice;
    return true; // the Quest's (one attempt: its runtime cannot be set up twice in a process)
#else
    static const bool player_env = [] {
        const char* e = SDL_getenv("XR_RUNTIME_JSON");
        return e && *e;
    }();
    if (player_env) return RuntimeLook().result() == Probe::Headset;
    std::string steamvr;
    std::vector<std::string> candidates; // manifests; empty: the system's choice
    for (const RuntimeFile& f : installed_runtimes()) {
        if (f.key == "steamvr") steamvr = f.manifest;
        if (f.key == choice) candidates.push_back(f.manifest);
    }
    const std::string system = system_runtime();
    if (candidates.empty()) {
        candidates.push_back("");
        if (!steamvr.empty() && !same_file(steamvr, system) && steamvr_running()) candidates.push_back(steamvr);
    }
    for (const std::string& m : candidates) {
        if (m.empty()) SDL_unsetenv_unsafe("XR_RUNTIME_JSON");
        else SDL_setenv_unsafe("XR_RUNTIME_JSON", m.c_str(), 1);
        // SteamVR not running: started as its shortcut does. An instance starts its server alone,
        // which reports the headset but gives SDL no graphics device for it (no compositor).
        const bool is_steamvr = same_file(m.empty() ? system : m, steamvr);
        if (is_steamvr && !steamvr_running() && start_steamvr(steamvr)) LOG_INFO("VR: starting SteamVR");
        RuntimeLook look;
        // SteamVR starting: until its compositor runs, seconds later, SDL gets no graphics device
        // from it. The look's instance keeps it up meanwhile (it shuts down again ~20 s after its
        // last instance goes); SDL's own follows it at once.
        if (is_steamvr && !steamvr_compositor_running() && (steamvr_running() || look.result() == Probe::Headset)) {
            LOG_INFO("VR: waiting for SteamVR to start");
            int waited = 0;
            for (; waited < 45 && !steamvr_compositor_running() && (waited < 10 || steamvr_running()); ++waited)
                SDL_Delay(1000);
            LOG_INFO("VR: SteamVR's compositor %s after %d s", steamvr_compositor_running() ? "up" : "not up", waited);
            for (int i = 0; i < 5 && look.check() != Probe::Headset; ++i) SDL_Delay(1000);
        }
        if (look.result() == Probe::Headset) return true;
    }
    return false;
#endif
}

} // namespace

std::vector<std::pair<std::string, std::string>> Session::runtime_choices() {
    std::vector<std::pair<std::string, std::string>> r;
    for (const RuntimeFile& f : installed_runtimes()) r.emplace_back(f.key, f.name);
    return r;
}

bool Session::retry_device(int attempt) {
#if defined(__ANDROID__)
    (void)attempt;
    return false;
#else
    if (attempt >= 10) return false;
    LOG_INFO("VR: the headset's software is not ready; trying again");
    return true;
#endif
}

void Session::release_device(DeviceRequest& req) {
    if (!req.instance) return;
    // (SDL's device keeps the loader loaded.)
    auto gipa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(SDL_OpenXR_GetXrGetInstanceProcAddr());
    PFN_xrDestroyInstance destroy = nullptr;
    if (gipa) gipa(XrInstance(req.instance), "xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction*>(&destroy));
    if (destroy) destroy(XrInstance(req.instance));
    req.instance = 0, req.system = 0;
}

bool Session::prepare_device(SDL_PropertiesID props, DeviceRequest& req) {
    if (!choose_runtime(req.runtime)) return false;
    if (!SDL_OpenXR_LoadLibrary()) {
        LOG_INFO("VR: no OpenXR loader (%s)", SDL_GetError());
        return false;
    }
    // The runtime's instance extensions: SDL creates the instance with the ones we name, and
    // fails if one is missing.
    auto gipa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(SDL_OpenXR_GetXrGetInstanceProcAddr());
    PFN_xrEnumerateInstanceExtensionProperties enumerate = nullptr;
    if (gipa)
        gipa(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties",
             reinterpret_cast<PFN_xrVoidFunction*>(&enumerate));
    req.extensions.clear();
    u32 count = 0;
    if (enumerate && XR_SUCCEEDED(enumerate(nullptr, 0, &count, nullptr)) && count > 0) {
        std::vector<XrExtensionProperties> ext(count, xr_init<XrExtensionProperties>(XR_TYPE_EXTENSION_PROPERTIES));
        if (XR_SUCCEEDED(enumerate(nullptr, count, &count, ext.data())))
            for (const char* want : kOptionalExtensions)
                for (u32 i = 0; i < count; ++i)
                    if (std::strcmp(ext[i].extensionName, want) == 0) req.extensions.push_back(want);
    }
    SDL_OpenXR_UnloadLibrary(); // SDL loads it again (reference counted) for the device
    req.names.clear();
    for (const std::string& e : req.extensions) req.names.push_back(e.c_str());
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_XR_ENABLE_BOOLEAN, true);
    SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_XR_INSTANCE_POINTER, &req.instance);
    SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_XR_SYSTEM_ID_POINTER, &req.system);
    SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_XR_APPLICATION_NAME_STRING, app_identity().name.c_str());
    SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_XR_ENGINE_NAME_STRING, app_identity().name.c_str());
    if (!req.names.empty()) {
        SDL_SetNumberProperty(props, SDL_PROP_GPU_DEVICE_CREATE_XR_EXTENSION_COUNT_NUMBER, Sint64(req.names.size()));
        SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_XR_EXTENSION_NAMES_POINTER, req.names.data());
    }
    req.vulkan.reset();
    if (req.multiview) ask_multiview(props, req);
    return true;
}

void Session::ask_multiview(SDL_PropertiesID props, DeviceRequest& req) {
    req.vulkan = std::make_shared<VulkanOptions>();
    req.vulkan->options.vulkan_api_version = (1u << 22) | (1u << 12); // VK_MAKE_API_VERSION(0, 1, 1, 0)
    req.vulkan->options.feature_list = &req.vulkan->multiview;
    SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &req.vulkan->options);
}

bool Session::Impl::check(XrResult r, const char* what) const {
    if (XR_SUCCEEDED(r)) return true;
    char name[XR_MAX_RESULT_STRING_SIZE] = {};
    if (xrResultToString && instance) xrResultToString(instance, r, name);
    LOG_WARN("VR: %s failed: %s (%d)", what, name[0] ? name : "?", int(r));
    return false;
}

bool Session::Impl::load_functions() {
    gipa = reinterpret_cast<PFN_xrGetInstanceProcAddr>(SDL_OpenXR_GetXrGetInstanceProcAddr());
    if (!gipa) return false;
    bool ok = true;
#define GT3R_XR_LOAD(f)                                                                                \
    if (XR_FAILED(gipa(instance, #f, reinterpret_cast<PFN_xrVoidFunction*>(&f))) || !f) {             \
        LOG_WARN("VR: OpenXR function " #f " missing");                                               \
        ok = false;                                                                                    \
    }
    GT3R_XR_FUNCTIONS(GT3R_XR_LOAD)
#undef GT3R_XR_LOAD
    auto opt = [&](const char* name, auto& fn) {
        if (XR_FAILED(gipa(instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&fn)))) fn = nullptr;
    };
    opt("xrEnumerateDisplayRefreshRatesFB", xrEnumerateDisplayRefreshRatesFB);
    opt("xrRequestDisplayRefreshRateFB", xrRequestDisplayRefreshRateFB);
    opt("xrGetDisplayRefreshRateFB", xrGetDisplayRefreshRateFB);
    opt("xrPerfSettingsSetPerformanceLevelEXT", xrPerfSettingsSetPerformanceLevelEXT);
#ifdef XR_META_recommended_layer_resolution
    opt("xrGetRecommendedLayerResolutionMETA", xrGetRecommendedLayerResolutionMETA);
#endif
    opt("xrCreateSwapchainAndroidSurfaceKHR", xrCreateSwapchainAndroidSurfaceKHR);
    opt("xrEnumeratePerformanceMetricsCounterPathsMETA", xrEnumeratePerformanceMetricsCounterPathsMETA);
    opt("xrSetPerformanceMetricsStateMETA", xrSetPerformanceMetricsStateMETA);
    opt("xrQueryPerformanceMetricsCounterMETA", xrQueryPerformanceMetricsCounterMETA);
    opt("xrGetVisibilityMaskKHR", xrGetVisibilityMaskKHR);
    opt("xrCreateFoveationProfileFB", xrCreateFoveationProfileFB);
    opt("xrDestroyFoveationProfileFB", xrDestroyFoveationProfileFB);
    opt("xrUpdateSwapchainFB", xrUpdateSwapchainFB);
#ifdef XR_FB_haptic_pcm
    opt("xrGetDeviceSampleRateFB", xrGetDeviceSampleRateFB);
#endif
#ifdef XR_EXT_haptic_parametric
    opt("xrHapticParametricGetPropertiesEXT", xrHapticParametricGetPropertiesEXT);
#endif
    return ok;
}

namespace {
std::function<void(const std::function<void()>&)> queue_guard;
}
static XrResult queued(const std::function<XrResult()>& call) {
    if (!queue_guard) return call();
    XrResult r = XR_ERROR_RUNTIME_FAILURE;
    queue_guard([&] { r = call(); });
    return r;
}
void Session::guard_queue(std::function<void(const std::function<void()>&)> guard) { queue_guard = std::move(guard); }

bool Session::Impl::make_space(XrReferenceSpaceType type, const XrPosef& pose, XrSpace& out) {
    auto ci = xr_init<XrReferenceSpaceCreateInfo>(XR_TYPE_REFERENCE_SPACE_CREATE_INFO);
    ci.referenceSpaceType = type;
    ci.poseInReferenceSpace = pose;
    return check(xrCreateReferenceSpace(session, &ci, &out), "xrCreateReferenceSpace");
}

bool Session::Impl::make_chain(Chain& c, int w, int h, u32 layers, SDL_GPUTextureFormat fmt, XrSwapchainUsageFlags usage,
                               const void* next) {
    auto ci = xr_init<XrSwapchainCreateInfo>(XR_TYPE_SWAPCHAIN_CREATE_INFO);
    ci.next = next;
    // The canvases are drawn in by the present pass (present.frag: GT3's colours are
    // display-referred, their bytes go into the sRGB image unchanged).
    ci.usageFlags = usage;
    ci.sampleCount = 1;
    ci.width = u32(w);
    ci.height = u32(h);
    ci.faceCount = 1;
    ci.arraySize = layers;
    ci.mipCount = 1;
    if (!check(SDL_CreateGPUXRSwapchain(device, session, &ci, fmt != SDL_GPU_TEXTUREFORMAT_INVALID ? fmt : format, &c.handle, &c.images),
               "SDL_CreateGPUXRSwapchain"))
        return false;
    c.w = w, c.h = h;
    return true;
}

bool Session::Impl::acquire(Chain& c) {
    auto ai = xr_init<XrSwapchainImageAcquireInfo>(XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO);
    if (!check(queued([&] { return xrAcquireSwapchainImage(c.handle, &ai, &c.acquired); }), "xrAcquireSwapchainImage")) return false;
    auto wi = xr_init<XrSwapchainImageWaitInfo>(XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO);
    wi.timeout = XR_INFINITE_DURATION;
    c.held = true;
    if (!check(xrWaitSwapchainImage(c.handle, &wi), "xrWaitSwapchainImage")) {
        release(c);
        return false;
    }
    return true;
}

void Session::Impl::release(Chain& c) {
    if (!c.held) return;
    auto ri = xr_init<XrSwapchainImageReleaseInfo>(XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO);
    queued([&] { return xrReleaseSwapchainImage(c.handle, &ri); });
    c.held = false;
}

void Session::Impl::apply_foveation(int level) {
    if (!eye_array.foveated) return;
    auto lp = xr_init<XrFoveationLevelProfileCreateInfoFB>(XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB);
    lp.level = XrFoveationLevelFB(std::clamp(level, 0, 3));
    lp.verticalOffset = 0;
    lp.dynamic = XR_FOVEATION_DYNAMIC_DISABLED_FB;
    auto pci = xr_init<XrFoveationProfileCreateInfoFB>(XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB);
    pci.next = &lp;
    XrFoveationProfileFB profile = XR_NULL_HANDLE;
    if (!check(xrCreateFoveationProfileFB(session, &pci, &profile), "xrCreateFoveationProfileFB")) return;
    auto st = xr_init<XrSwapchainStateFoveationFB>(XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB);
    st.profile = profile;
    if (check(xrUpdateSwapchainFB(eye_array.handle, reinterpret_cast<const XrSwapchainStateBaseHeaderFB*>(&st)), "xrUpdateSwapchainFB")) {
        foveation_level = level;
        LOG_INFO("VR: foveation level %d", level);
    }
    xrDestroyFoveationProfileFB(profile);
}

// A pipeline that draws a canvas over the whole viewport (present.vert, present.frag).
SDL_GPUGraphicsPipeline* Session::Impl::canvas_pipeline(SDL_GPUTextureFormat target, bool premultiplied) {
    SDL_GPUShaderCreateInfo si{};
    si.format = SDL_GPU_SHADERFORMAT_SPIRV;
    si.entrypoint = "main";
    si.code = render::shaders::present_vert_spv;
    si.code_size = sizeof(render::shaders::present_vert_spv);
    si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
    SDL_GPUShader* vs = SDL_CreateGPUShader(device, &si);
    si.code = render::shaders::present_frag_spv;
    si.code_size = sizeof(render::shaders::present_frag_spv);
    si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    si.num_samplers = 1;
    si.num_uniform_buffers = 1;
    SDL_GPUShader* fs = SDL_CreateGPUShader(device, &si);
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (vs && fs) {
        SDL_GPUColorTargetDescription color{};
        color.format = target;
        if (premultiplied) {
            SDL_GPUColorTargetBlendState& b = color.blend_state;
            b.enable_blend = true;
            b.src_color_blendfactor = b.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            b.dst_color_blendfactor = b.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            b.color_blend_op = b.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        }
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pi.target_info.color_target_descriptions = &color;
        pi.target_info.num_color_targets = 1;
        pipeline = SDL_CreateGPUGraphicsPipeline(device, &pi);
    }
    if (vs) SDL_ReleaseGPUShader(device, vs);
    if (fs) SDL_ReleaseGPUShader(device, fs);
    return pipeline;
}

SDL_GPUSampler* Session::Impl::canvas_sampler(SDL_GPUFilter filter) {
    SDL_GPUSamplerCreateInfo smp{};
    smp.min_filter = smp.mag_filter = filter;
    smp.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    smp.address_mode_u = smp.address_mode_v = smp.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    return SDL_CreateGPUSampler(device, &smp);
}

bool Session::Impl::make_present_pipeline() {
    present = canvas_pipeline(format, false);
    present_sampler = canvas_sampler(SDL_GPU_FILTER_NEAREST); // same size as the image: texel for pixel
    if (!present || !present_sampler) LOG_WARN("VR: present pass: %s", SDL_GetError());
    return present && present_sampler;
}

bool Session::mirror_to(SDL_Window* window) {
    Impl& x = *impl_;
    if (!SDL_ClaimWindowForGPUDevice(x.device, window)) {
        LOG_WARN("VR: no picture in the window: %s", SDL_GetError());
        return false;
    }
    // Not held to the desktop's refresh when the driver allows it.
    if (SDL_WindowSupportsGPUPresentMode(x.device, window, SDL_GPU_PRESENTMODE_MAILBOX))
        SDL_SetGPUSwapchainParameters(x.device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_MAILBOX);
    const SDL_GPUTextureFormat f = SDL_GetGPUSwapchainTextureFormat(x.device, window);
    x.mirror_opaque = x.canvas_pipeline(f, false);
    x.mirror_panel = x.canvas_pipeline(f, true);
    x.mirror_sampler = x.canvas_sampler(SDL_GPU_FILTER_LINEAR);
    x.mirror = window;
    if (x.mirror_opaque && x.mirror_panel && x.mirror_sampler) return true;
    LOG_WARN("VR: no picture in the window: %s", SDL_GetError());
    x.release_mirror();
    return false;
}

void Session::Impl::release_mirror() {
    if (mirror_opaque) SDL_ReleaseGPUGraphicsPipeline(device, mirror_opaque);
    if (mirror_panel) SDL_ReleaseGPUGraphicsPipeline(device, mirror_panel);
    if (mirror_sampler) SDL_ReleaseGPUSampler(device, mirror_sampler);
    if (mirror) SDL_ReleaseWindowFromGPUDevice(device, mirror);
    mirror_opaque = mirror_panel = nullptr;
    mirror_sampler = nullptr;
    mirror = nullptr;
}

void Session::Impl::draw_mirror(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* canvas, int canvas_w, int canvas_h,
                                SDL_GPUTexture* eye, int eye_w, int eye_h) {
    SDL_GPUTexture* target = nullptr;
    Uint32 w = 0, h = 0;
    // Every frame, whatever it shows: with a window claimed, SDL recycles finished GPU work only
    // in a submit that asked for its swapchain (without that, frames filled the GPU's memory
    // within minutes). No texture while the window is busy or minimized: it misses this frame,
    // the headset waits for nothing.
    if (!SDL_AcquireGPUSwapchainTexture(cmd, mirror, &target, &w, &h) || !target) return;
    SDL_GPUColorTargetInfo ct{};
    ct.texture = target;
    ct.load_op = SDL_GPU_LOADOP_CLEAR;
    ct.clear_color = {0, 0, 0, 1};
    ct.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
    auto draw = [&](SDL_GPUGraphicsPipeline* pipeline, SDL_GPUTexture* tex, const SDL_FRect& r, bool premultiplied) {
        SDL_BindGPUGraphicsPipeline(pass, pipeline);
        const SDL_GPUViewport vp{r.x, r.y, r.w, r.h, 0, 1};
        SDL_SetGPUViewport(pass, &vp);
        SDL_GPUTextureSamplerBinding b{tex, mirror_sampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &b, 1);
        const float mode[4] = {premultiplied ? 1.0f : 0.0f, 1.0f, 0, 0}; // the canvas's bytes as they are
        SDL_PushGPUFragmentUniformData(cmd, 0, mode, sizeof(mode));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    };
    const SDL_FRect shown = fit_picture(canvas_w, canvas_h, float(w), float(h), false);
    if (eye) {
        draw(mirror_opaque, eye, fit_picture(eye_w, eye_h, float(w), float(h), true), false);
        draw(mirror_panel, canvas, shown, true);
    } else {
        draw(mirror_opaque, canvas, shown, false);
    }
    SDL_EndGPURenderPass(pass);
}

void Session::Impl::release_chain(Chain& c) {
    if (c.handle) SDL_DestroyGPUXRSwapchain(device, c.handle, c.images);
    c = Chain{};
}

void Session::Impl::apply_refresh_rate(int hz) {
    if (!xrRequestDisplayRefreshRateFB || rates.empty()) return;
    // The offered rate nearest the wish.
    float best = rates.front();
    for (float r : rates)
        if (std::fabs(r - float(hz)) < std::fabs(best - float(hz))) best = r;
    if (check(xrRequestDisplayRefreshRateFB(session, best), "xrRequestDisplayRefreshRateFB")) {
        rate = best;
        LOG_INFO("VR: display refresh %.0f Hz", double(best));
    }
}

std::unique_ptr<Session> Session::create(SDL_GPUDevice* device, SDL_Renderer* renderer, const DeviceRequest& req,
                                         const Settings& settings) {
    std::unique_ptr<Session> s(new Session());
    s->impl_ = std::make_unique<Impl>();
    Impl& x = *s->impl_;
    x.device = device;
    x.renderer = renderer;
    x.instance = XrInstance(req.instance);
    x.system = XrSystemId(req.system);
    s->settings_ = settings;
    if (!x.instance || !x.load_functions()) return nullptr;

    auto ip = xr_init<XrInstanceProperties>(XR_TYPE_INSTANCE_PROPERTIES);
    if (XR_SUCCEEDED(x.xrGetInstanceProperties(x.instance, &ip))) {
        char v[32];
        std::snprintf(v, sizeof(v), " %u.%u.%u", unsigned(XR_VERSION_MAJOR(ip.runtimeVersion)),
                      unsigned(XR_VERSION_MINOR(ip.runtimeVersion)), unsigned(XR_VERSION_PATCH(ip.runtimeVersion)));
        s->runtime_name_ = std::string(ip.runtimeName) + v;
        LOG_INFO("VR: runtime %s", s->runtime_name_.c_str());
    }
    int foveation_exts = 0;
    for (const std::string& e : req.extensions) {
        x.frame_controllers = x.frame_controllers || e == kFrameControllers;
        foveation_exts += e == XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME || e == XR_FB_FOVEATION_EXTENSION_NAME ||
                          e == XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME || e == kFoveationVulkan;
        x.space_warp = x.space_warp || e == XR_FB_SPACE_WARP_EXTENSION_NAME;
        x.metrics = x.metrics || e == XR_META_PERFORMANCE_METRICS_EXTENSION_NAME;
        x.layer_settings = x.layer_settings || e == XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME;
        x.color_scale = x.color_scale || e == XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME;
#ifdef XR_FB_haptic_pcm
        x.haptic_pcm = x.haptic_pcm || e == XR_FB_HAPTIC_PCM_EXTENSION_NAME;
#endif
#ifdef XR_EXT_haptic_parametric
        x.haptic_parametric = x.haptic_parametric || e == XR_EXT_HAPTIC_PARAMETRIC_EXTENSION_NAME;
#endif
    }
    x.foveation = foveation_exts == 4 && x.xrCreateFoveationProfileFB && x.xrDestroyFoveationProfileFB && x.xrUpdateSwapchainFB &&
                  SDL_GetBooleanProperty(SDL_GetGPUDeviceProperties(device), SDL_PROP_GPU_DEVICE_FRAGMENT_DENSITY_MAP_BOOLEAN, false);
    x.foveated = x.foveation && settings.foveation > 0;
    auto sp = xr_init<XrSystemProperties>(XR_TYPE_SYSTEM_PROPERTIES);
    auto warp = xr_init<XrSystemSpaceWarpPropertiesFB>(XR_TYPE_SYSTEM_SPACE_WARP_PROPERTIES_FB);
    if (x.space_warp) sp.next = &warp;
#ifdef XR_EXT_haptic_parametric
    auto parametric = xr_init<XrSystemHapticParametricPropertiesEXT>(XR_TYPE_SYSTEM_HAPTIC_PARAMETRIC_PROPERTIES_EXT);
    if (x.haptic_parametric) parametric.next = sp.next, sp.next = &parametric;
#endif
    if (XR_SUCCEEDED(x.xrGetSystemProperties(x.instance, x.system, &sp)))
        LOG_INFO("VR: %s (vendor %u), %ux%u max swapchain", sp.systemName, sp.vendorId,
                 sp.graphicsProperties.maxSwapchainImageWidth, sp.graphicsProperties.maxSwapchainImageHeight);
#ifdef XR_EXT_haptic_parametric
    x.haptic_parametric = x.haptic_parametric && x.xrHapticParametricGetPropertiesEXT && parametric.supportsParametricHaptics;
#endif
    x.warp_w = int(warp.recommendedMotionVectorImageRectWidth), x.warp_h = int(warp.recommendedMotionVectorImageRectHeight);
    x.space_warp = x.space_warp && x.warp_w > 0 && x.warp_h > 0;
    LOG_INFO("VR: foveation %s; space warp %s", x.foveation ? (x.foveated ? "on" : "available") : "unavailable",
             x.space_warp ? "available" : "unavailable");

    auto sci = xr_init<XrSessionCreateInfo>(XR_TYPE_SESSION_CREATE_INFO);
    if (!x.check(SDL_CreateGPUXRSession(device, &sci, &x.session), "SDL_CreateGPUXRSession")) return nullptr;

    const XrPosef identity{{0, 0, 0, 1}, {0, 0, 0}};
    if (!x.make_space(XR_REFERENCE_SPACE_TYPE_LOCAL, identity, x.base_local) ||
        !x.make_space(XR_REFERENCE_SPACE_TYPE_LOCAL, identity, x.local) ||
        !x.make_space(XR_REFERENCE_SPACE_TYPE_VIEW, identity, x.view_space))
        return nullptr;

    // Swapchain format: 8-bit sRGB in the runtime's order of preference (see make_chain). The
    // canvases are RGBA8 whatever it is: the 3D pass resolves into the eyes' (View3D::draw_to),
    // the present pass converts.
    int nf = 0;
    SDL_GPUTextureFormat* formats = SDL_GetGPUXRSwapchainFormats(device, x.session, &nf);
    const SDL_GPUTextureFormat kPreferred[] = {SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
                                               SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB,
                                               SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM};
    for (SDL_GPUTextureFormat want : kPreferred) {
        for (int i = 0; formats && i < nf; ++i)
            if (formats[i] == want) x.format = want;
        if (x.format != SDL_GPU_TEXTUREFORMAT_INVALID) break;
    }
    // Space warp's depth: 24 bits (with stencil) or 32, else 16, as the runtime has them.
    for (SDL_GPUTextureFormat want : {SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREFORMAT_D16_UNORM}) {
        for (int i = 0; formats && i < nf && x.warp_depth_format == SDL_GPU_TEXTUREFORMAT_INVALID; ++i)
            if (formats[i] == want) x.warp_depth_format = want;
    }
    if (x.warp_depth_format == SDL_GPU_TEXTUREFORMAT_INVALID) x.space_warp = false;
    SDL_free(formats);
    if (x.format == SDL_GPU_TEXTUREFORMAT_INVALID) {
        LOG_WARN("VR: the runtime offers no 8-bit RGBA swapchain format");
        return nullptr;
    }
    x.srgb = x.format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB || x.format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
    if (!x.make_present_pipeline()) return nullptr;

    // Eye size: the recommended one scaled by [vr] resolution, within the maximum.
    u32 nv = 0;
    XrViewConfigurationView vcv[2] = {xr_init<XrViewConfigurationView>(XR_TYPE_VIEW_CONFIGURATION_VIEW),
                                      xr_init<XrViewConfigurationView>(XR_TYPE_VIEW_CONFIGURATION_VIEW)};
    if (!x.check(x.xrEnumerateViewConfigurationViews(x.instance, x.system, kStereo, 2, &nv, vcv),
                 "xrEnumerateViewConfigurationViews") ||
        nv != 2)
        return nullptr;
    x.most_w = int(vcv[0].maxImageRectWidth), x.most_h = int(vcv[0].maxImageRectHeight);
    for (int i = 0; i < 2; ++i) {
        int w = int(std::lround(float(vcv[i].recommendedImageRectWidth) * settings.eye_scale));
        int h = int(std::lround(float(vcv[i].recommendedImageRectHeight) * settings.eye_scale));
        if (const char* f = SDL_getenv("GT3R_VR_EYE_SIZE"); f && *f) w = h = std::atoi(f); // testing (simulated headsets)
        w = std::clamp(w & ~1, 256, int(vcv[i].maxImageRectWidth));
        h = std::clamp(h & ~1, 256, int(vcv[i].maxImageRectHeight));
        if (!x.make_chain(x.eyes[i], w, h)) return nullptr;
        Eye& e = s->eyes_[i];
        e.width = w, e.height = h;
        e.canvas = SDL_CreateTexture(renderer, x.canvas_format, SDL_TEXTUREACCESS_TARGET, w, h);
        if (!e.canvas) {
            LOG_WARN("VR: eye canvas %dx%d: %s", w, h, SDL_GetError());
            return nullptr;
        }
        SDL_SetTextureBlendMode(e.canvas, SDL_BLENDMODE_NONE);
    }
    LOG_INFO("VR: eyes %dx%d (recommended %ux%u x %.2f), swapchain format %d", s->eyes_[0].width,
             s->eyes_[0].height, vcv[0].recommendedImageRectWidth, vcv[0].recommendedImageRectHeight,
             double(settings.eye_scale), int(x.format));

    if (!x.make_chain(x.quad, s->canvas_w_, s->canvas_h_)) return nullptr;
    s->canvas_ = SDL_CreateTexture(renderer, x.canvas_format, SDL_TEXTUREACCESS_TARGET, s->canvas_w_, s->canvas_h_);
    if (!s->canvas_) {
        LOG_WARN("VR: canvas: %s", SDL_GetError());
        return nullptr;
    }
    SDL_SetTextureBlendMode(s->canvas_, SDL_BLENDMODE_NONE);

    if (x.xrEnumerateDisplayRefreshRatesFB) {
        u32 n = 0;
        if (XR_SUCCEEDED(x.xrEnumerateDisplayRefreshRatesFB(x.session, 0, &n, nullptr)) && n > 0) {
            x.rates.resize(n);
            if (XR_FAILED(x.xrEnumerateDisplayRefreshRatesFB(x.session, n, &n, x.rates.data()))) x.rates.clear();
        }
        if (x.xrGetDisplayRefreshRateFB) x.xrGetDisplayRefreshRateFB(x.session, &x.rate);
    }
    if (!x.create_input()) LOG_WARN("VR: controller input unavailable");
    LOG_INFO("VR: session ready");
    return s;
}

Session::~Session() {
    if (!impl_) return;
    Impl& x = *impl_;
    if (x.device) SDL_WaitForGPUIdle(x.device);
    x.release_mirror();
    x.destroy_input();
    if (x.present) SDL_ReleaseGPUGraphicsPipeline(x.device, x.present);
    if (x.present_sampler) SDL_ReleaseGPUSampler(x.device, x.present_sampler);
    for (Eye& e : eyes_)
        if (e.canvas) SDL_DestroyTexture(e.canvas);
    if (canvas_) SDL_DestroyTexture(canvas_);
    for (Chain& c : x.eyes) x.release_chain(c);
    if (x.pointer_picture) SDL_DestroyTexture(x.pointer_picture);
    x.release_chain(x.quad);
    x.release_chain(x.pointer);
    for (Impl::Picture& p : x.pictures) {
        if (p.texture) SDL_DestroyTexture(p.texture);
        if (!p.surface) x.release_chain(p.chain); // (a surface's goes with the session)
    }
    x.pictures.clear();
    x.release_chain(x.eye_array);
    x.release_chain(x.motion);
    x.release_chain(x.warp_depth);
    for (XrSpace* sp : {&x.local, &x.base_local, &x.view_space})
        if (*sp) x.xrDestroySpace(*sp), *sp = XR_NULL_HANDLE;
    if (x.session) x.xrDestroySession(x.session); // (allowed in any state)
    // The instance outlives the GPU device: release_device destroys it after the device.
}

void Session::set_settings(const Settings& s) {
    const bool rate_changed = s.refresh_hz != settings_.refresh_hz;
    settings_ = s;
    if (rate_changed && impl_->running) impl_->apply_refresh_rate(s.refresh_hz);
    if (impl_->eye_array.handle && s.foveation != impl_->foveation_level) impl_->apply_foveation(s.foveation);
}

bool Session::foveated() const { return impl_->foveated; }

bool Session::use_foveation(SDL_GPUCommandBuffer* cmd) {
    Impl& x = *impl_;
    if (!x.eye_array.foveated || !x.eye_array.held) return false;
    if (!SDL_UseGPUXRFragmentDensityMap(cmd, x.eye_array.images[x.eye_array.acquired])) {
        LOG_WARN("VR: SDL_UseGPUXRFragmentDensityMap: %s", SDL_GetError());
        return false;
    }
    return true;
}

Session::GpuLoad Session::gpu_load() {
    Impl& x = *impl_;
    GpuLoad load;
    if (!x.metrics || !x.session) return load;
    if (!x.metrics_on) {
        x.metrics = false; // (until it is on)
        if (!x.xrEnumeratePerformanceMetricsCounterPathsMETA || !x.xrSetPerformanceMetricsStateMETA || !x.xrQueryPerformanceMetricsCounterMETA)
            return load;
        u32 n = 0;
        x.xrEnumeratePerformanceMetricsCounterPathsMETA(x.instance, 0, &n, nullptr);
        std::vector<XrPath> paths(n);
        if (!n || !x.check(x.xrEnumeratePerformanceMetricsCounterPathsMETA(x.instance, n, &n, paths.data()), "xrEnumeratePerformanceMetricsCounterPathsMETA"))
            return load;
        paths.resize(n);
        const char* const names[3] = {"/perfmetrics_meta/app/gpu_frametime", "/perfmetrics_meta/compositor/gpu_frametime",
                                      "/perfmetrics_meta/device/gpu_utilization"};
        for (int i = 0; i < 3; ++i) {
            XrPath p = XR_NULL_PATH;
            if (XR_FAILED(x.xrStringToPath(x.instance, names[i], &p)) || std::find(paths.begin(), paths.end(), p) == paths.end()) p = XR_NULL_PATH;
            x.metric_paths[i] = p;
        }
        auto on = xr_init<XrPerformanceMetricsStateMETA>(XR_TYPE_PERFORMANCE_METRICS_STATE_META);
        on.enabled = XR_TRUE;
        if (!x.check(x.xrSetPerformanceMetricsStateMETA(x.session, &on), "xrSetPerformanceMetricsStateMETA")) return load;
        x.metrics = x.metrics_on = true;
        LOG_INFO("VR: the GPU's load from the runtime: app %s, compositor %s, share %s", x.metric_paths[0] ? "yes" : "no",
                 x.metric_paths[1] ? "yes" : "no", x.metric_paths[2] ? "yes" : "no");
    }
    double* const out[3] = {&load.app_ms, &load.compositor_ms, &load.busy};
    for (int i = 0; i < 3; ++i) {
        if (!x.metric_paths[i]) continue;
        auto c = xr_init<XrPerformanceMetricsCounterMETA>(XR_TYPE_PERFORMANCE_METRICS_COUNTER_META);
        if (XR_FAILED(x.xrQueryPerformanceMetricsCounterMETA(x.session, x.metric_paths[i], &c))) continue;
        double v = -1;
        if (c.counterFlags & XR_PERFORMANCE_METRICS_COUNTER_FLOAT_VALUE_VALID_BIT_META) v = double(c.floatValue);
        else if (c.counterFlags & XR_PERFORMANCE_METRICS_COUNTER_UINT_VALUE_VALID_BIT_META) v = double(c.uintValue);
        if (v >= 0) *out[i] = c.counterUnit == XR_PERFORMANCE_METRICS_COUNTER_UNIT_PERCENTAGE_META ? v / 100 : v;
    }
    return load;
}

bool Session::can_sharpen() const { return impl_->layer_settings; }

bool Session::space_warp() const { return impl_->space_warp && settings_.space_warp; }
bool Session::half_rate() const { return settings_.half_rate && !space_warp(); }

Session::SpaceWarpTargets Session::space_warp_targets(float z0, float z1) {
    Impl& x = *impl_;
    SpaceWarpTargets t;
    if (!space_warp() || !x.frame_open || !x.frame.shouldRender || !x.eye_array_frame || !x.eye_array.held) return t;
    if (!x.warp_frame) {
        x.warp_frame = true;
        const XrSwapchainUsageFlags sampled = XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        if (!x.motion.handle) {
            if (!x.make_chain(x.motion, x.warp_w, x.warp_h, 2, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
                              XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | sampled) ||
                !x.make_chain(x.warp_depth, x.warp_w, x.warp_h, 2, x.warp_depth_format,
                              XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | sampled)) {
                LOG_WARN("VR: space warp's images cannot be made: off");
                x.release_chain(x.motion);
                x.release_chain(x.warp_depth);
                x.space_warp = false;
                return t;
            }
            LOG_INFO("VR: space warp: motion and depth %dx%d, depth format %d", x.warp_w, x.warp_h, int(x.warp_depth_format));
        }
        if (!x.acquire(x.motion) || !x.acquire(x.warp_depth)) {
            x.release(x.motion);
            x.release(x.warp_depth);
        }
    }
    x.warp_z0 = z0, x.warp_z1 = z1;
    if (!x.motion.held || !x.warp_depth.held) return t;
    t.motion = x.motion.images[x.motion.acquired];
    t.depth = x.warp_depth.images[x.warp_depth.acquired];
    t.width = x.warp_w, t.height = x.warp_h;
    t.motion_format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    t.depth_format = x.warp_depth_format;
    return t;
}

const std::vector<float>& Session::refresh_rates() const { return impl_->rates; }

SDL_GPUTextureFormat Session::eye_format() const { return impl_->format; }

bool Session::multiview() const {
    return SDL_GetNumberProperty(SDL_GetGPUDeviceProperties(impl_->device), SDL_PROP_GPU_DEVICE_MAX_VIEWS_NUMBER, 1) >= 2;
}

int Session::most_eye_width() const { return impl_->most_w; }
int Session::most_eye_height() const { return impl_->most_h; }

void Session::set_eye_array_size(int width, int height) {
    Impl& x = *impl_;
    eye_array_w_ = std::clamp(width, 1, x.most_w), eye_array_h_ = std::clamp(height, 1, x.most_h);
    Chain& c = x.eye_array;
    if (!c.handle || c.held || (c.w == eye_array_w_ && c.h == eye_array_h_)) return;
    SDL_WaitForGPUIdle(x.device);
    x.release_chain(c);
}

void Session::set_eye_array_area(int width, int height) { eye_area_w_ = std::max(width, 0), eye_area_h_ = std::max(height, 0); }
void Session::set_drawn_size(int width, int height) { drawn_w_ = std::max(width, 0), drawn_h_ = std::max(height, 0); }

SDL_GPUTexture* Session::eye_array() {
    Impl& x = *impl_;
    if (!x.frame_open || !x.frame.shouldRender) return nullptr;
    Chain& c = x.eye_array;
    if (x.eye_array_frame) return c.held ? c.images[c.acquired] : nullptr;
    x.eye_array_frame = true;
    if (!c.handle) {
        auto fov = xr_init<XrSwapchainCreateInfoFoveationFB>(XR_TYPE_SWAPCHAIN_CREATE_INFO_FOVEATION_FB);
        fov.flags = XR_SWAPCHAIN_CREATE_FOVEATION_FRAGMENT_DENSITY_MAP_BIT_FB;
        if (!x.make_chain(c, eye_array_w_ > 0 ? eye_array_w_ : eyes_[0].width, eye_array_h_ > 0 ? eye_array_h_ : eyes_[0].height, 2, SDL_GPU_TEXTUREFORMAT_INVALID, XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT,
                          x.foveated ? &fov : nullptr))
            return nullptr;
        c.foveated = x.foveated;
        LOG_INFO("VR: eyes drawn into one image of two layers, %dx%d%s%s", c.w, c.h, multiview() ? ", multiview" : "",
                 c.foveated ? ", foveated" : "");
        x.apply_foveation(settings_.foveation);
    }
    if (!x.acquire(c)) return nullptr;
    return c.images[c.acquired];
}

bool Session::running() const { return impl_->running; }
bool Session::focused() const { return impl_->state == XR_SESSION_STATE_FOCUSED; }
bool Session::exit_requested() const { return impl_->exit; }

bool Session::take_focus_lost() {
    bool v = impl_->focus_lost;
    impl_->focus_lost = false;
    return v;
}

double Session::frame_interval() const { return impl_->rate > 1 ? 1.0 / double(impl_->rate) : 1.0 / 72.0; }
s64 Session::display_time() const { return s64(impl_->frame.predictedDisplayTime); }
Pose Session::head() const { return impl_->head; }

int Session::lens_changes() const { return impl_->lens_changes; }

std::vector<std::array<float, 2>> Session::lens_area(int eye) const {
    const Impl& x = *impl_;
    std::vector<std::array<float, 2>> out;
    if (!x.xrGetVisibilityMaskKHR || !x.session) return out;
    auto mask = xr_init<XrVisibilityMaskKHR>(XR_TYPE_VISIBILITY_MASK_KHR);
    const auto get = [&] {
        return XR_SUCCEEDED(x.xrGetVisibilityMaskKHR(x.session, kStereo, u32(eye), XR_VISIBILITY_MASK_TYPE_VISIBLE_TRIANGLE_MESH_KHR, &mask));
    };
    if (!get() || !mask.vertexCountOutput || !mask.indexCountOutput) return out;
    std::vector<XrVector2f> corners(mask.vertexCountOutput);
    std::vector<u32> indices(mask.indexCountOutput);
    mask.vertexCapacityInput = u32(corners.size()), mask.vertices = corners.data();
    mask.indexCapacityInput = u32(indices.size()), mask.indices = indices.data();
    if (!get()) return out;
    for (u32 k = 0; k + 2 < mask.indexCountOutput; k += 3)
        for (u32 c = 0; c < 3; ++c) {
            if (indices[k + c] >= corners.size()) return {};
            out.push_back({corners[indices[k + c]].x, corners[indices[k + c]].y});
        }
    return out;
}

void Session::poll() {
    Impl& x = *impl_;
    const std::lock_guard hold(x.shared);
    auto ev = xr_init<XrEventDataBuffer>(XR_TYPE_EVENT_DATA_BUFFER);
    XrResult polled;
    while ((polled = x.xrPollEvent(x.instance, &ev)) == XR_SUCCESS) {
        switch (ev.type) {
        case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
            const auto& e = *reinterpret_cast<const XrEventDataSessionStateChanged*>(&ev);
            const XrSessionState before = x.state;
            x.state = e.state;
            LOG_INFO("VR: session state %d -> %d", int(before), int(e.state));
            if (before == XR_SESSION_STATE_FOCUSED && e.state != XR_SESSION_STATE_FOCUSED) x.focus_lost = true;
            if (e.state == XR_SESSION_STATE_READY) {
                auto bi = xr_init<XrSessionBeginInfo>(XR_TYPE_SESSION_BEGIN_INFO);
                bi.primaryViewConfigurationType = kStereo;
                if (x.check(x.xrBeginSession(x.session, &bi), "xrBeginSession")) {
                    x.running = true;
                    x.apply_refresh_rate(settings_.refresh_hz);
                    // Two views of a race at 90 Hz: the clocks the headset can hold for a long
                    // session (it starts low and only rises on its own after missed frames).
                    if (x.xrPerfSettingsSetPerformanceLevelEXT)
                        for (XrPerfSettingsDomainEXT d : {XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_DOMAIN_GPU_EXT})
                            x.check(x.xrPerfSettingsSetPerformanceLevelEXT(x.session, d, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT),
                                    "xrPerfSettingsSetPerformanceLevelEXT");
                }
            } else if (e.state == XR_SESSION_STATE_STOPPING) {
                x.check(x.xrEndSession(x.session), "xrEndSession");
                x.running = false;
            } else if (e.state == XR_SESSION_STATE_EXITING || e.state == XR_SESSION_STATE_LOSS_PENDING) {
                x.running = false;
                x.exit = true;
            }
            break;
        }
        case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
            x.running = false;
            x.exit = true;
            break;
        case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING: {
            // The system re-centred its LOCAL space (long press on the Meta button): ours, offset
            // from it, follows by starting again from its new origin.
            const auto& e = *reinterpret_cast<const XrEventDataReferenceSpaceChangePending*>(&ev);
            if (e.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                XrSpace fresh = XR_NULL_HANDLE;
                if (x.make_space(XR_REFERENCE_SPACE_TYPE_LOCAL, {{0, 0, 0, 1}, {0, 0, 0}}, fresh)) {
                    x.xrDestroySpace(x.local);
                    x.local = fresh;
                }
            }
            break;
        }
        case XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB: {
            const auto& e = *reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB*>(&ev);
            x.rate = e.toDisplayRefreshRate;
            break;
        }
        case XR_TYPE_EVENT_DATA_VISIBILITY_MASK_CHANGED_KHR:
            x.lens_changes++;
            break;
        case XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT: {
            // The headset short of cooling or power, or over it: what it then withholds (a GPU's highest clocks) shows as
            // slower frames.
            const auto& e = *reinterpret_cast<const XrEventDataPerfSettingsEXT*>(&ev);
            const auto level = [](XrPerfSettingsNotificationLevelEXT l) {
                return l >= XR_PERF_SETTINGS_NOTIF_LEVEL_IMPAIRED_EXT ? "impaired" : l >= XR_PERF_SETTINGS_NOTIF_LEVEL_WARNING_EXT ? "warning" : "normal";
            };
            LOG_INFO("VR: the headset's %s, %s: %s to %s", e.domain == XR_PERF_SETTINGS_DOMAIN_GPU_EXT ? "GPU" : "CPU",
                     e.subDomain == XR_PERF_SETTINGS_SUB_DOMAIN_THERMAL_EXT       ? "thermal"
                     : e.subDomain == XR_PERF_SETTINGS_SUB_DOMAIN_RENDERING_EXT   ? "rendering"
                                                                                  : "compositing",
                     level(e.fromLevel), level(e.toLevel));
            break;
        }
        default:
            break;
        }
        ev = xr_init<XrEventDataBuffer>(XR_TYPE_EVENT_DATA_BUFFER);
    }
    if (polled == XR_ERROR_INSTANCE_LOST || polled == XR_ERROR_RUNTIME_FAILURE) { // the runtime is gone
        x.running = false;
        x.exit = true;
    }
}

bool Session::begin_frame() {
    Impl& x = *impl_;
    stereo_ = false;
    if (!x.running) return false;
    static const bool timing = [] { // (read late: Android's args.txt --env sets it after startup)
        const char* t = SDL_getenv("GT3R_VR_TIMING");
        return t && *t == '1';
    }();
    x.timing.on = timing;
    // Half rate: the last frame again at this refresh, and the next drawn meanwhile for the refresh after, then waited for
    // and sent (end_frame). The frame has two refreshes on the CPU and the GPU, as with space warp; drawn after the repeat,
    // for its own refresh, it had one.
    x.ahead = false;
    const bool repeat = x.repeat.due && half_rate();
    x.repeat.due = false;
    x.frame = xr_init<XrFrameState>(XR_TYPE_FRAME_STATE);
    auto wi = xr_init<XrFrameWaitInfo>(XR_TYPE_FRAME_WAIT_INFO);
    const Uint64 t_wait = SDL_GetTicksNS();
    if (!x.check(x.xrWaitFrame(x.session, &wi, &x.frame), "xrWaitFrame")) return false;
    if (x.timing.on) {
        const Uint64 now = SDL_GetTicksNS();
        if (x.timing.last_wait_end) x.timing.period += double(now - x.timing.last_wait_end) / 1e6;
        x.timing.wait += double(now - t_wait) / 1e6;
        x.timing.last_wait_end = now;
    }
    auto bi = xr_init<XrFrameBeginInfo>(XR_TYPE_FRAME_BEGIN_INFO);
    if (!x.check(queued([&] { return x.xrBeginFrame(x.session, &bi); }), "xrBeginFrame")) return false;
    if (repeat) {
        auto re = xr_init<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
        re.displayTime = x.frame.predictedDisplayTime;
        re.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        re.layerCount = x.frame.shouldRender ? x.repeat.count : 0;
        re.layers = x.repeat.layers;
        if (!x.check(queued([&] { return x.xrEndFrame(x.session, &re); }), "xrEndFrame")) return false;
        x.ahead = true;
        x.frame.predictedDisplayTime += std::max<XrDuration>(x.frame.predictedDisplayPeriod, 0);
    }
    x.frame_open = true;

    const XrTime t = x.frame.predictedDisplayTime;
    // Head in the runtime's LOCAL space: centres the seated space on the first tracked frame
    // and on request (yaw only, so the floor stays level).
    auto loc = xr_init<XrSpaceLocation>(XR_TYPE_SPACE_LOCATION);
    const XrSpaceLocationFlags tracked = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if ((recenter_pending_ || !x.centred) && XR_SUCCEEDED(x.xrLocateSpace(x.view_space, x.base_local, t, &loc)) &&
        (loc.locationFlags & tracked) == tracked) {
        const XrQuaternionf& q = loc.pose.orientation;
        // Heading of the head's forward axis (-z) about +y.
        float fx = -2 * (q.x * q.z + q.w * q.y), fz = -(1 - 2 * (q.x * q.x + q.y * q.y));
        float yaw = std::atan2(-fx, -fz);
        XrPosef p{{0, std::sin(yaw / 2), 0, std::cos(yaw / 2)}, loc.pose.position};
        XrSpace fresh = XR_NULL_HANDLE;
        if (x.make_space(XR_REFERENCE_SPACE_TYPE_LOCAL, p, fresh)) {
            const std::lock_guard hold(x.shared);
            x.xrDestroySpace(x.local);
            x.local = fresh;
            x.centred = true;
            recenter_pending_ = false;
            LOG_INFO("VR: view centred");
        }
    }

    eyes_valid_ = false;
    if (x.frame.shouldRender) {
        auto li = xr_init<XrViewLocateInfo>(XR_TYPE_VIEW_LOCATE_INFO);
        li.viewConfigurationType = kStereo;
        li.displayTime = t;
        li.space = x.local;
        auto vs = xr_init<XrViewState>(XR_TYPE_VIEW_STATE);
        u32 n = 0;
        if (XR_SUCCEEDED(x.xrLocateViews(x.session, &li, &vs, 2, &n, x.views)) && n == 2 &&
            (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
            eyes_valid_ = true;
            for (int i = 0; i < 2; ++i) {
                Eye& e = eyes_[i];
                e.pose = from_xr(x.views[i].pose);
                e.tan_left = std::tan(x.views[i].fov.angleLeft);
                e.tan_right = std::tan(x.views[i].fov.angleRight);
                e.tan_down = std::tan(x.views[i].fov.angleDown);
                e.tan_up = std::tan(x.views[i].fov.angleUp);
            }
        }
        auto hl = xr_init<XrSpaceLocation>(XR_TYPE_SPACE_LOCATION);
        if (XR_SUCCEEDED(x.xrLocateSpace(x.view_space, x.local, t, &hl)) &&
            (hl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
            x.head = from_xr(hl.pose);
    }
    return true;
}

bool Session::look_ahead(s64 at, Ahead& out) {
    Impl& x = *impl_;
    const std::lock_guard hold(x.shared);
    out.valid = false;
    if (!x.running || at <= 0) return false;
    auto li = xr_init<XrViewLocateInfo>(XR_TYPE_VIEW_LOCATE_INFO);
    li.viewConfigurationType = kStereo;
    li.displayTime = XrTime(at);
    li.space = x.local;
    auto vs = xr_init<XrViewState>(XR_TYPE_VIEW_STATE);
    XrView views[2] = {xr_init<XrView>(XR_TYPE_VIEW), xr_init<XrView>(XR_TYPE_VIEW)};
    auto hl = xr_init<XrSpaceLocation>(XR_TYPE_SPACE_LOCATION);
    u32 n = 0;
    if (XR_FAILED(x.xrLocateViews(x.session, &li, &vs, 2, &n, views)) || n != 2 ||
        !(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) ||
        XR_FAILED(x.xrLocateSpace(x.view_space, x.local, XrTime(at), &hl)) ||
        !(hl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
        return false;
    out.head = from_xr(hl.pose);
    for (int i = 0; i < 2; ++i) {
        const XrFovf& f = views[i].fov;
        out.eye[i] = from_xr(views[i].pose);
        out.tangents[i] = {std::tan(f.angleLeft), std::tan(f.angleRight), std::tan(f.angleDown), std::tan(f.angleUp)};
    }
    return out.valid = true;
}

void Session::use(const Ahead& poses) {
    Impl& x = *impl_;
    if (!poses.valid || !eyes_valid_) return;
    x.head = poses.head;
    for (int i = 0; i < 2; ++i) {
        Eye& e = eyes_[i];
        const auto& t = poses.tangents[i];
        e.pose = poses.eye[i];
        e.tan_left = t[0], e.tan_right = t[1], e.tan_down = t[2], e.tan_up = t[3];
        x.views[i].pose = to_xr(e.pose);
        x.views[i].fov = {std::atan(t[0]), std::atan(t[1]), std::atan(t[3]), std::atan(t[2])}; // (left, right, up, down)
    }
}

void Session::show_pointer(const render::Vec3& from, const render::Vec3& to, bool dot, const render::Vec3& color, const render::Vec3& tint, float alpha) {
    Impl& x = *impl_;
    if (x.pointer_failed || beams_.size() >= size_t(kMostPointers) || alpha <= 0.004f || (alpha < 0.5f && !x.color_scale)) return;
    if (!x.pointer.handle) {
        using P = PointerPicture;
        const P p = pointer_picture(color);
        x.pointer_picture = SDL_CreateTexture(x.renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, P::kWidth, P::kHeight);
        if (!x.pointer_picture || !SDL_UpdateTexture(x.pointer_picture, nullptr, p.rgba.data(), P::kWidth * 4) ||
            !x.make_chain(x.pointer, P::kWidth, P::kHeight)) {
            LOG_WARN("VR: no pointer: %s", SDL_GetError());
            x.pointer_failed = true;
            return;
        }
    }
    beams_.push_back({from, to, tint, dot, std::min(alpha, 1.0f)});
}

int Session::add_picture(const void* rgba, int w, int h) {
    Impl& x = *impl_;
    if (!rgba || w <= 0 || h <= 0) return -1;
    Impl::Picture p;
    p.texture = SDL_CreateTexture(x.renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!p.texture || !SDL_UpdateTexture(p.texture, nullptr, rgba, w * 4) || !x.make_chain(p.chain, w, h)) {
        LOG_WARN("VR: no picture %dx%d: %s", w, h, SDL_GetError());
        if (p.texture) SDL_DestroyTexture(p.texture);
        x.release_chain(p.chain);
        return -1;
    }
    x.pictures.push_back(p);
    return int(x.pictures.size()) - 1;
}

int Session::add_surface_picture(int w, int h, void** surface) {
    Impl& x = *impl_;
    if (!surface || w <= 0 || h <= 0 || !x.xrCreateSwapchainAndroidSurfaceKHR) return -1;
    auto ci = xr_init<XrSwapchainCreateInfo>(XR_TYPE_SWAPCHAIN_CREATE_INFO); // (format, samples, faces, layers and levels: none, as asked)
    ci.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    ci.width = u32(w), ci.height = u32(h);
    Impl::Picture p;
    if (!x.check(x.xrCreateSwapchainAndroidSurfaceKHR(x.session, &ci, &p.chain.handle, surface), "xrCreateSwapchainAndroidSurfaceKHR")) return -1;
    p.chain.w = w, p.chain.h = h;
    p.drawn = p.surface = true;
    x.pictures.push_back(p);
    return int(x.pictures.size()) - 1;
}

void Session::show_picture(int id, const Pose& pose, float width, float alpha, const PicturePart& part) {
    Impl& x = *impl_;
    if (id < 0 || size_t(id) >= x.pictures.size() || width <= 0 || alpha <= 0.004f) return;
    if (x.shown_pictures.size() >= size_t(kMostPictures)) return;
    x.shown_pictures.push_back({id, pose, width, std::min(alpha, 1.0f), part});
}

void Session::end_frame() {
    Impl& x = *impl_;
    const std::vector<Beam> beams = std::exchange(beams_, {});
    const bool beam = !beams.empty();
    std::vector<Impl::ShownPicture> shown;
    shown.swap(x.shown_pictures);
    const bool flat = std::exchange(flat_, false);
    if (!x.frame_open) return;
    x.frame_open = false;
    Uint64 t0 = SDL_GetTicksNS(), t1 = t0, t2 = t0;
    if (x.timing.on && x.timing.last_wait_end) x.timing.app += double(t0 - x.timing.last_wait_end) / 1e6;
    // The eyes drawn straight into the eye array this frame (eye_array): released after this frame's submit.
    const bool array = x.eye_array_frame && x.eye_array.held;
    x.eye_array_frame = false;
    const bool warp_frame = x.warp_frame;
    x.warp_frame = false;
    const bool stereo = (stereo_ || array) && eyes_valid_;
    hud_panel_ = stereo; // where the canvas shows (the pointer aims there next frame)

    auto mirror = [&](SDL_GPUCommandBuffer* cmd) {
        if (x.mirror)
            x.draw_mirror(cmd, gpu_texture(canvas_), canvas_w_, canvas_h_,
                          stereo && !array ? gpu_texture(eyes_[0].canvas) : nullptr, eyes_[0].width, eyes_[0].height);
    };

    XrCompositionLayerSpaceWarpInfoFB warp_info[2];
    XrCompositionLayerProjectionView pv[2] = {
        xr_init<XrCompositionLayerProjectionView>(XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW),
        xr_init<XrCompositionLayerProjectionView>(XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW)};
    auto proj = xr_init<XrCompositionLayerProjection>(XR_TYPE_COMPOSITION_LAYER_PROJECTION);
    auto layer_settings = xr_init<XrCompositionLayerSettingsFB>(XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB);
    auto quad = xr_init<XrCompositionLayerQuad>(XR_TYPE_COMPOSITION_LAYER_QUAD);
    auto flat_quad = xr_init<XrCompositionLayerQuad>(XR_TYPE_COMPOSITION_LAYER_QUAD);
    std::array<XrCompositionLayerQuad, 2 * kMostPointers> pointer = quad_layers<2 * kMostPointers>();
    std::array<XrCompositionLayerQuad, kMostPictures> pictures = quad_layers<kMostPictures>();
    std::array<XrCompositionLayerColorScaleBiasKHR, kMostPictures> fades{};
    std::array<XrCompositionLayerColorScaleBiasKHR, kMostPointers> beam_fades{};
    const XrCompositionLayerBaseHeader* layers[2 + 2 * kMostPointers + kMostPictures] = {};
    u32 layer_count = 0;
    // The pictures shown, in the eyes' frames only: those others draw under the panel, the rest over it.
    auto show_pictures = [&](bool surfaces) {
        for (size_t i = 0; stereo && i < shown.size(); ++i) {
            const Impl::ShownPicture& sp = shown[i];
            const Impl::Picture& p = x.pictures[size_t(sp.id)];
            if (!p.drawn || p.surface != surfaces) continue;
            XrCompositionLayerQuad& l = pictures[i];
            l.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            l.space = x.local;
            l.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            const XrRect2Di part = sp.part.w > 0 && sp.part.h > 0 ? XrRect2Di{{sp.part.x, sp.part.y}, {sp.part.w, sp.part.h}} : XrRect2Di{{0, 0}, {p.chain.w, p.chain.h}};
            l.subImage = {p.chain.handle, part, 0};
            l.pose = {{sp.pose.qx, sp.pose.qy, sp.pose.qz, sp.pose.qw}, {sp.pose.pos.x, sp.pose.pos.y, sp.pose.pos.z}};
            l.size = {sp.width, sp.width * float(part.extent.height) / float(part.extent.width)};
            if (x.color_scale && sp.alpha < 1) {
                // Premultiplied: every channel scaled fades it.
                fades[i] = xr_init<XrCompositionLayerColorScaleBiasKHR>(XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR);
                fades[i].colorScale = {sp.alpha, sp.alpha, sp.alpha, sp.alpha};
                fades[i].colorBias = {0, 0, 0, 0};
                l.next = &fades[i];
            }
            layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&l);
        }
    };

    if (x.frame.shouldRender) {
        // Acquire the images, copy the canvases in, release them once the copy is submitted.
        std::vector<std::pair<Chain*, SDL_Texture*>> jobs;
        jobs.push_back({&x.quad, canvas_});
        if (stereo && !array)
            for (int i = 0; i < 2; ++i) jobs.push_back({&x.eyes[i], eyes_[i].canvas});
        if (beam && !x.pointer_drawn) jobs.push_back({&x.pointer, x.pointer_picture}); // once: it stays its chain's latest image
        if (stereo)
            for (const Impl::ShownPicture& sp : shown)
                if (Impl::Picture& p = x.pictures[size_t(sp.id)]; !p.drawn && std::none_of(jobs.begin(), jobs.end(), [&](auto& j) { return j.first == &p.chain; }))
                    jobs.push_back({&p.chain, p.texture});
        for (auto& [c, tex] : jobs) {
            auto ai = xr_init<XrSwapchainImageAcquireInfo>(XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO);
            if (!x.check(queued([&] { return x.xrAcquireSwapchainImage(c->handle, &ai, &c->acquired); }), "xrAcquireSwapchainImage")) continue;
            auto wi = xr_init<XrSwapchainImageWaitInfo>(XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO);
            wi.timeout = XR_INFINITE_DURATION;
            c->held = true;
            if (!x.check(x.xrWaitSwapchainImage(c->handle, &wi), "xrWaitSwapchainImage")) {
                auto ri = xr_init<XrSwapchainImageReleaseInfo>(XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO);
                queued([&] { return x.xrReleaseSwapchainImage(c->handle, &ri); });
                c->held = false;
            }
        }
        t1 = SDL_GetTicksNS();
        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(x.device);
        if (cmd) {
            for (auto& [c, tex] : jobs) {
                if (!c->held || !tex) continue;
                SDL_GPUTexture* src = gpu_texture(tex);
                if (!src) continue;
                SDL_GPUColorTargetInfo ct{};
                ct.texture = c->images[c->acquired];
                ct.load_op = SDL_GPU_LOADOP_DONT_CARE;
                ct.store_op = SDL_GPU_STOREOP_STORE;
                SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
                SDL_BindGPUGraphicsPipeline(pass, x.present);
                SDL_GPUTextureSamplerBinding b{src, x.present_sampler};
                SDL_BindGPUFragmentSamplers(pass, 0, &b, 1);
                // The HUD panel (stereo frames) is premultiplied over the eyes; the screen is opaque.
                const float mode[4] = {(c == &x.quad && stereo) || c != &x.quad && c != &x.eyes[0] && c != &x.eyes[1] ? 1.0f : 0.0f,
                                       x.srgb ? 0.0f : 1.0f, 0, 0};
                SDL_PushGPUFragmentUniformData(cmd, 0, mode, sizeof(mode));
                SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
                SDL_EndGPURenderPass(pass);
            }
            mirror(cmd);
            SDL_SubmitGPUCommandBuffer(cmd);
        }
        t2 = SDL_GetTicksNS();
        bool ok = true;
        for (auto& [c, tex] : jobs) {
            const bool picture = c != &x.quad && c != &x.eyes[0] && c != &x.eyes[1] && c != &x.pointer;
            if (!c->held) {
                if (c != &x.pointer && !picture) ok = false;
                continue;
            }
            if (c == &x.pointer) x.pointer_drawn = cmd != nullptr;
            for (Impl::Picture& p : x.pictures)
                if (c == &p.chain) p.drawn = cmd != nullptr;
            auto ri = xr_init<XrSwapchainImageReleaseInfo>(XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO);
            queued([&] { return x.xrReleaseSwapchainImage(c->handle, &ri); });
            c->held = false;
        }
        if (array) x.release(x.eye_array);
        // Space warp: this frame's motion and depth, with the eyes
        const bool warp = array && stereo && warp_frame && x.motion.held && x.warp_depth.held;
        x.release(x.motion);
        x.release(x.warp_depth);

        if (ok && cmd) {
            const float aspect = float(canvas_h_) / float(canvas_w_);
            quad.space = x.local;
            quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            quad.subImage.swapchain = x.quad.handle;
            quad.subImage.imageRect = {{0, 0}, {x.quad.w, x.quad.h}};
            if (stereo) {
                for (int i = 0; i < 2; ++i) {
                    pv[i].pose = x.views[i].pose;
                    pv[i].fov = x.views[i].fov;
                    const Chain& c = array ? x.eye_array : x.eyes[i];
                    pv[i].subImage.swapchain = c.handle;
                    pv[i].subImage.imageRect = {{0, 0}, {c.w, c.h}};
                    if (array && eye_area_w_ > 0 && eye_area_h_ > 0)
                        pv[i].subImage.imageRect.extent = {std::min(eye_area_w_, c.w), std::min(eye_area_h_, c.h)};
                    pv[i].subImage.imageArrayIndex = array ? u32(i) : 0;
                    if (warp) {
                        XrCompositionLayerSpaceWarpInfoFB& w = warp_info[i];
                        w = xr_init<XrCompositionLayerSpaceWarpInfoFB>(XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB);
                        w.motionVectorSubImage = {x.motion.handle, {{0, 0}, {x.motion.w, x.motion.h}}, u32(i)};
                        w.appSpaceDeltaPose = {{0, 0, 0, 1}, {0, 0, 0}}; // (the seated space never moves: the scene's moves are in the vectors)
                        w.depthSubImage = {x.warp_depth.handle, {{0, 0}, {x.warp_depth.w, x.warp_depth.h}}, u32(i)};
                        w.minDepth = 0, w.maxDepth = 1;
                        w.nearZ = x.warp_z0, w.farZ = x.warp_z1;
                        pv[i].next = &w;
                    }
                }
                proj.space = x.local;
                proj.viewCount = 2;
                proj.views = pv;
                if (x.layer_settings && settings_.sharpening > 0) {
                    layer_settings.layerFlags = settings_.sharpening > 1 ? XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB
                                                                         : XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB;
                    proj.next = &layer_settings;
                }
                if (flat && array) {
                    const Pose& p = flat_pose_;
                    flat_quad.space = x.local;
                    flat_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    flat_quad.subImage = pv[0].subImage;
                    flat_quad.pose = {{p.qx, p.qy, p.qz, p.qw}, {p.pos.x, p.pos.y, p.pos.z}};
                    flat_quad.size = {flat_width_, flat_height_};
                    layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&flat_quad);
                } else layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&proj);
                show_pictures(true);
                // The HUD: a transparent panel ahead of the seat, tilted to face the eyes.
                const Settings& st = settings_;
                float tilt = -std::atan2(st.hud_drop, st.hud_distance);
                quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                quad.pose = {{std::sin(tilt / 2), 0, 0, std::cos(tilt / 2)}, {0, -st.hud_drop, -st.hud_distance}};
                quad.size = {st.hud_width, st.hud_width * aspect};
            } else {
                quad.layerFlags = 0;
                quad.pose = {{0, 0, 0, 1}, {0, 0, -settings_.screen_distance}};
                quad.size = {settings_.screen_width, settings_.screen_width * aspect};
            }
            layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
            // The pointer over both: 8 mm wide with its soft edges, its dot 14 mm.
            for (size_t n = 0; n < beams.size() && x.pointer_drawn; ++n) {
                const Beam& one = beams[n];
                using P = PointerPicture;
                const PointerQuad quads[2] = {beam_quad(one.from, one.to, x.head.pos, 0.008f), dot_quad(one.to, x.head.pos, 0.014f)};
                const XrRect2Di parts[2] = {{{0, 0}, {P::kBeamWidth, P::kHeight}}, {{P::kDotLeft, 0}, {P::kDotSize, P::kDotSize}}};
                for (int i = 0; i < (one.dot ? 2 : 1); ++i) {
                    if (!quads[i].shown) continue;
                    const PointerTurn t = turn_of(quads[i]);
                    XrCompositionLayerQuad& l = pointer[2 * n + size_t(i)];
                    l.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    l.space = x.local;
                    l.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    l.subImage = {x.pointer.handle, parts[i], 0};
                    l.pose = {{t.x, t.y, t.z, t.w}, {quads[i].middle.x, quads[i].middle.y, quads[i].middle.z}};
                    l.size = {quads[i].width, quads[i].height};
                    if (const render::Vec3& t3 = one.tint; x.color_scale && (one.alpha < 1 || t3.x != 1 || t3.y != 1 || t3.z != 1)) {
                        XrCompositionLayerColorScaleBiasKHR& beam_fade = beam_fades[n];
                        beam_fade = xr_init<XrCompositionLayerColorScaleBiasKHR>(XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR);
                        beam_fade.colorScale = {t3.x * one.alpha, t3.y * one.alpha, t3.z * one.alpha, one.alpha}; // (premultiplied)
                        beam_fade.colorBias = {0, 0, 0, 0};
                        l.next = &beam_fade;
                    }
                    layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&l);
                }
            }
            show_pictures(false);
        }
    } else if (x.mirror) { // the headset isn't showing the game: the window still does
        if (SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(x.device)) {
            mirror(cmd);
            SDL_SubmitGPUCommandBuffer(cmd);
        }
    }

#ifdef XR_META_recommended_layer_resolution
    // An app whose resolution follows the load: asking what size the runtime would have tells it so, which a Quest 3 wants
    // to know before it gives the GPU its highest levels. (The answer is not used: the app has its own measure.)
    if (stereo && !flat && layer_count > 0 && eye_area_w_ > 0 && x.xrGetRecommendedLayerResolutionMETA) {
        auto ri = xr_init<XrRecommendedLayerResolutionGetInfoMETA>(XR_TYPE_RECOMMENDED_LAYER_RESOLUTION_GET_INFO_META);
        // The layer as drawn, not as enlarged: one submitted at one size however small it is drawn is no changing resolution.
        XrCompositionLayerProjection drawn = proj;
        XrCompositionLayerProjectionView drawn_views[2] = {pv[0], pv[1]};
        if (drawn_w_ > 0 && drawn_h_ > 0)
            for (XrCompositionLayerProjectionView& v : drawn_views) {
                XrExtent2Di& e = v.subImage.imageRect.extent;
                e = {std::min(e.width, drawn_w_), std::min(e.height, drawn_h_)}, v.next = nullptr;
            }
        drawn.views = drawn_views;
        ri.layer = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&drawn);
        ri.predictedDisplayTime = x.frame.predictedDisplayTime;
        auto rr = xr_init<XrRecommendedLayerResolutionMETA>(XR_TYPE_RECOMMENDED_LAYER_RESOLUTION_META);
        const XrResult asked = x.xrGetRecommendedLayerResolutionMETA(x.session, &ri, &rr);
        if (!x.recommended_told) {
            x.recommended_told = true;
            LOG_INFO("VR: the runtime told that the resolution follows the load (%d; it would have %dx%d)", int(asked),
                     rr.isValid ? rr.recommendedImageDimensions.width : 0, rr.isValid ? rr.recommendedImageDimensions.height : 0);
        }
        if (XR_FAILED(asked)) x.xrGetRecommendedLayerResolutionMETA = nullptr;
    }
#endif

    // Half rate: the refresh this frame was drawn for, waited for now (begin_frame).
    double ahead_wait = 0;
    if (std::exchange(x.ahead, false)) {
        auto fs = xr_init<XrFrameState>(XR_TYPE_FRAME_STATE);
        auto wi = xr_init<XrFrameWaitInfo>(XR_TYPE_FRAME_WAIT_INFO);
        const Uint64 w0 = SDL_GetTicksNS();
        if (!x.check(x.xrWaitFrame(x.session, &wi, &fs), "xrWaitFrame")) return;
        ahead_wait = double(SDL_GetTicksNS() - w0) / 1e6;
        auto bi = xr_init<XrFrameBeginInfo>(XR_TYPE_FRAME_BEGIN_INFO);
        if (!x.check(queued([&] { return x.xrBeginFrame(x.session, &bi); }), "xrBeginFrame")) return;
        x.frame.predictedDisplayTime = fs.predictedDisplayTime; // (the poses are for the one expected: the same, unless late)
        if (!fs.shouldRender) layer_count = 0;
    }
    auto ei = xr_init<XrFrameEndInfo>(XR_TYPE_FRAME_END_INFO);
    ei.displayTime = x.frame.predictedDisplayTime;
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = layer_count;
    ei.layers = layers;
    const bool ended = x.check(queued([&] { return x.xrEndFrame(x.session, &ei); }), "xrEndFrame");
    // Half rate: these layers kept to be sent again (their swapchains' last released images: the same pictures).
    if (ended && half_rate() && x.frame.shouldRender && layer_count > 0) {
        Impl::Repeat& r = x.repeat;
        r.count = 0;
        u32 quads = 0;
        for (u32 i = 0; i < layer_count; ++i) {
            if (layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                const auto& p = *reinterpret_cast<const XrCompositionLayerProjection*>(layers[i]);
                r.proj = p;
                for (u32 v = 0; v < p.viewCount && v < 2; ++v) r.views[v] = p.views[v], r.views[v].next = nullptr;
                r.proj.views = r.views;
                r.proj.next = nullptr;
                if (p.next) r.settings = *reinterpret_cast<const XrCompositionLayerSettingsFB*>(p.next), r.settings.next = nullptr,
                            r.proj.next = &r.settings;
                r.layers[r.count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&r.proj);
            } else if (layers[i]->type == XR_TYPE_COMPOSITION_LAYER_QUAD && quads < u32(Impl::Repeat::kQuads)) {
                const auto& q = *reinterpret_cast<const XrCompositionLayerQuad*>(layers[i]);
                r.quads[quads] = q;
                if (q.next) r.fades[quads] = *reinterpret_cast<const XrCompositionLayerColorScaleBiasKHR*>(q.next),
                            r.fades[quads].next = nullptr, r.quads[quads].next = &r.fades[quads];
                r.layers[r.count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&r.quads[quads++]);
            }
        }
        r.due = r.count > 0;
    }
    if (x.timing.on) {
        Impl::Timing& tm = x.timing;
        const Uint64 t3 = SDL_GetTicksNS();
        tm.images += double(t1 - t0) / 1e6, tm.copy += double(t2 - t1) / 1e6, tm.end += double(t3 - t2) / 1e6 - ahead_wait;
        tm.wait += ahead_wait;
        ++tm.frames;
        if (!tm.window_start) tm.window_start = t3;
        if (t3 - tm.window_start > 3'000'000'000ull && tm.frames > 0) {
            const double n = tm.frames;
            LOG_INFO("VR timing (ms/frame, %d frames): period %.2f = wait %.2f + app %.2f + images %.2f + copy %.2f + xrEndFrame %.2f",
                     tm.frames, tm.period / n, tm.wait / n, tm.app / n, tm.images / n, tm.copy / n, tm.end / n);
            tm = Impl::Timing{true, tm.last_wait_end, t3};
        }
    }
}

} // namespace gt3r::xr

#endif // GT3R_XR
