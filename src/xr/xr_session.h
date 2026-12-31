#pragma once

// VR headsets through OpenXR (Meta Quest, PC VR; docs/dev/VR.md). Without GT3R_XR none of this is
// compiled.
//
// The game keeps drawing with its 2D renderer, into a canvas (a render target) instead of a
// window: menus, movies and replays show on a large virtual screen in front of the player.
// While driving, the race screen draws a stereo frame instead: each eye's view of the course
// from the head pose the headset reports, into that eye's canvas, and the HUD into the canvas,
// which then floats in front of the car as a transparent panel.
//
// Per frame (App::iterate):
//   begin_frame()           waits for the headset's next frame and locates the eyes
//   ... update, then draw into canvas() and, for a stereo frame, eye(i).canvas ...
//   SDL_RenderPresent()     submits the 2D renderer's work
//   end_frame()             copies the canvases into the headset's swapchains and submits
//                           the layers (the screen, or the eyes plus the HUD panel); a
//                           desktop's window shows the same picture (mirror_to)

#if GT3R_XR

#include "base/bytes.h"
#include "render/math3d.h"

#include <atomic>
#include <functional>
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gt3r {
class IniDocument;
}

namespace gt3r::xr {

struct VulkanOptions; // xr_session.cpp: SDL_GPUVulkanOptions and the features it asks for

// A rigid transform: position (metres) and a unit quaternion.
struct Pose {
    render::Vec3 pos;
    float qw = 1, qx = 0, qy = 0, qz = 0;
    render::Mat4 matrix() const { return render::translate(pos) * render::rotate_quat(qw, qx, qy, qz); }
};

// One eye of the current frame.
struct Eye {
    Pose pose; // in the seated space: origin at the player's head when centred, -z ahead, y up
    // Field of view as the tangents of the half angles (left and down negative).
    float tan_left = -1, tan_right = 1, tan_down = -1, tan_up = 1;
    int width = 0, height = 0;     // canvas size in pixels
    SDL_Texture* canvas = nullptr; // render target of the 2D renderer, copied to the headset
    render::Mat4 projection(float znear, float zfar) const {
        return render::frustum(tan_left, tan_right, tan_down, tan_up, znear, zfar);
    }
};

// A w x h picture centred on a tw x th target: whole inside it, or (`cover`) filling it, cropped.
inline SDL_FRect fit_picture(int w, int h, float tw, float th, bool cover) {
    const float a = tw / float(w), b = th / float(h), k = cover ? std::max(a, b) : std::min(a, b);
    return {(tw - float(w) * k) / 2, (th - float(h) * k) / 2, float(w) * k, float(h) * k};
}

// [vr] seat_side: where the player sits across the car in the in-car views. Car: the seat the car
// driven has its own driver in (race::find_driver_seat, data::CarDatabase::driver_side).
enum class SeatSide : u8 { Center, Left, Right, Car };

// [vr] in config.ini (Settings > VR).
struct Settings {
    bool stereo = true;          // stereo = on: races in 3D; off: on the virtual screen
    bool level_horizon = false;  // level_horizon = on: the in-car view ignores the car's pitch and roll
    float body_roll = 1;         // body_roll = 0..100: the share of the car's roll the in-car views roll with (0 level)
    bool show_car = false;       // car_body = on: the own car's body around the in-car view
    bool clear_windows = true;   // car_windows = clear: that body (and an in-car custom camera's) without its tinted glass
    bool wheel = false;          // steering = wheel: both grips held, turn the controllers like a wheel
    int wheel_degrees = 180;     // wheel_degrees: rotation from full left to full right
    float screen_distance = 2.4f, screen_width = 2.6f; // menus' virtual screen (metres)
    float hud_distance = 1.3f, hud_width = 1.5f;       // the race HUD panel in front of the car
    float hud_drop = 0.12f;                            // HUD panel centre below eye level
    float seat_forward = 0, seat_height = 0;           // in-car views, in-car custom cameras: from the car's camera (metres)
    SeatSide seat_side = SeatSide::Center;             // seat_side = center | left | right | car: in-car views
    float seat_offset = 0.36f;                         // seat_offset: a side seat's distance from the centre line (metres)
    // The seat from the car's camera in the car's frame (x right, y up, z back), in the in-car
    // views. `car_side`: the seat the driven car has its driver in, for seat_side = car: -1 left,
    // 1 right, 0 when nothing says (the middle).
    render::Vec3 seat(int car_side) const {
        const int side = seat_side == SeatSide::Left ? -1 : seat_side == SeatSide::Right ? 1 : seat_side == SeatSide::Car ? car_side : 0;
        return {float(side) * seat_offset, seat_height, -seat_forward};
    }
    int refresh_hz = 90;      // refresh = 72 | 80 | 90 | 120 (what the headset offers)
    float eye_scale = 1.0f;   // resolution = 0.7 .. 1.3 of the headset's recommended size
    int foveation = 0;        // foveation = 0..3: fewer pixels shaded towards the eyes' edges (0 none, 3 the most)
    bool space_warp = false;  // space_warp = on: frames at half the refresh, the runtime making the ones between
    // half_rate = on: without space warp, each frame shown for two refreshes: its layers sent again at the next display
    // time, the compositor turning them to the head's pose then (its timewarp: positional with the headset's own
    // setting), so the frames are evenly paced at half the refresh.
    bool half_rate = false;
    int sharpening = 0;       // sharpening = 0..2: the compositor sharpens the eyes (1 its cheap filter, 2 its best; 0 none)
    static Settings load(const IniDocument& cfg);
    void save(IniDocument& cfg) const;
};

class Session {
public:
    // Properties for SDL_CreateGPUDeviceWithProperties that create the device through the
    // headset's OpenXR runtime (instance and system written back on success), with the
    // optional extensions the runtime supports. False when no OpenXR loader or runtime exists,
    // or (desktops) no runtime has a headset: `runtime`, the [vr] runtime setting, says which
    // ones are looked at (xr_runtimes.cpp).
    struct DeviceRequest {
        std::string runtime; // auto: the system's OpenXR runtime, then a running SteamVR; steamvr; meta
        u64 instance = 0, system = 0;
        std::vector<std::string> extensions;
        std::vector<const char*> names;
        // The device with Vulkan's multiview (SDL_BeginGPURenderPassWithViews, Session::eye_array): a GPU without it
        // fails to create the device (ask again without).
        bool multiview = false;
        std::shared_ptr<VulkanOptions> vulkan; // (prepare_device's: SDL reads it while creating the device)
    };
    static bool prepare_device(SDL_PropertiesID props, DeviceRequest& req);
    // The part of it that asks for multiview, for a device without a headset (GpuOptions::multiview).
    static void ask_multiview(SDL_PropertiesID props, DeviceRequest& req);
    // After SDL_CreateGPUDeviceWithProperties failed with prepare_device's properties: whether to
    // wait a second and try again (desktops, for a while: the runtime has a headset, but its
    // compositor may still be starting, as SteamVR's is just after it starts).
    static bool retry_device(int attempt);
    // After the device made with prepare_device's properties is destroyed: its OpenXR instance, which SDL leaves (the
    // loader allows one at a time, so a device after it needs this).
    static void release_device(DeviceRequest& req);
    // The [vr] runtime choices besides auto that this computer has, as (setting, name): Windows,
    // SteamVR and Meta's when installed; elsewhere none.
    static std::vector<std::pair<std::string, std::string>> runtime_choices();

    // For an app that submits to the device's queue on other threads by itself, not through SDL: OpenXR lets the runtime use
    // the queue in some calls (xrBeginFrame, xrEndFrame, a swapchain image's acquire and release), and the app is to keep
    // everybody else from it meanwhile. `guard` runs what it is given with the app's lock of the queue held (which has to
    // bear being taken again on the same thread: the runtime may submit through the app). Set before create().
    static void guard_queue(std::function<void(const std::function<void()>&)> guard);

    // The session for a device created with prepare_device's properties. `renderer` is the
    // device's offscreen 2D renderer (canvases are its render targets).
    static std::unique_ptr<Session> create(SDL_GPUDevice* device, SDL_Renderer* renderer, const DeviceRequest& req,
                                           const Settings& settings);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Events: session state changes, the runtime asking the app to quit, lost focus.
    void poll();
    bool running() const;       // frames are being produced (the session has begun)
    bool focused() const;       // input reaches the app (not the system menu)
    bool exit_requested() const;
    // True once after the session lost focus (the system menu opened): races pause.
    bool take_focus_lost();

    // Waits for the next display frame and locates the eyes. False when no frame should be
    // made now (session not running): sleep briefly and skip rendering.
    bool begin_frame();
    // For an app that draws a frame on one thread while another already makes the next, which needs its poses before
    // begin_frame() can give them: where the head, the eyes and (update_input with `at`) the hands are expected at a
    // display time, for instance display_time() plus the refreshes until then. These two may be called on any thread
    // beside the frame's own; false: not tracked, or no frames are being produced.
    struct Ahead {
        bool valid = false;
        Pose head, eye[2];
        std::array<float, 4> tangents[2]{}; // left, right, down, up (left and down negative)
    };
    bool look_ahead(s64 at, Ahead& out);
    // After begin_frame(): the frame is drawn with these in place of its own, and shown as drawn so.
    void use(const Ahead& poses);
    // After SDL_RenderPresent: hands this frame's canvases to the compositor.
    void end_frame();
    // Desktops: `window` shows what the headset shows from now on: the screen, or the left eye
    // cropped to the window under the HUD. Never paces the headset's frames. False: it stays empty.
    bool mirror_to(SDL_Window* window);
    // Seconds between the headset's frames (the display refresh).
    double frame_interval() const;
    // Predicted display time of the current frame (XrTime, nanoseconds).
    s64 display_time() const;

    // The 2D canvas: the game's 640x360 UI space at 2x (render target of the 2D renderer).
    SDL_Texture* canvas() const { return canvas_; }
    int canvas_width() const { return canvas_w_; }
    int canvas_height() const { return canvas_h_; }

    // A stereo frame this frame: eyes drawn into eye(i).canvas, the canvas holds the HUD over a
    // transparent background. Call before end_frame(); otherwise the canvas is the screen.
    void submit_stereo() { stereo_ = true; }
    // This frame's eye array is shown as a flat screen instead, black about it: its first picture alone, on a quad `width` x
    // `height` metres with its middle at `pose.pos` in the seated space, facing `pose`'s +z. To be called each frame it is.
    void submit_flat(const Pose& pose, float width, float height) { stereo_ = flat_ = true, flat_pose_ = pose, flat_width_ = width, flat_height_ = height; }
    // The eyes drawn by the app straight into the headset's image instead of the eyes' canvases: one image of two
    // layers, layer i eye i, eye(0)'s size, eye_format(). With multiview() one pass draws both
    // (SDL_BeginGPURenderPassWithViews, 2 views); else one pass per layer. In a frame that renders (after a
    // begin_frame that returned true): the image, acquired on the first call (null when it cannot be, e.g.
    // shouldRender off). Submit the drawing before end_frame, which shows it as the eyes, the canvas as the HUD
    // panel over them (a stereo frame; the window's mirror shows only the canvas).
    SDL_GPUTexture* eye_array();
    SDL_GPUTextureFormat eye_format() const;
    // eye_array()'s size from its next image on (eye(0)'s at first), within the runtime's largest: for an app that draws at
    // sizes that change, or enlarges what it draws. Before the frame's first eye_array(). Another size than it has waits for
    // the GPU and makes it again.
    void set_eye_array_size(int width, int height);
    // The part of eye_array() drawn this frame: its top left `width` x `height` (0: all of it), shown as the whole eye. For an
    // app whose resolution follows the GPU's load: it changes from frame to frame and makes nothing again (its passes:
    // SDL_UseGPURenderPassArea). Not with foveation, whose density maps are the whole image's. Before end_frame, each frame.
    // While it is set the runtime is told that the resolution follows the load (XR_META_recommended_layer_resolution).
    void set_eye_array_area(int width, int height);
    // With it, the size the eyes are drawn at when the app enlarges them into that area itself (temporal upscaling; 0: the
    // area's own): what the runtime is told. What is shown is the same.
    void set_drawn_size(int width, int height);
    int most_eye_width() const; // the runtime's largest
    int most_eye_height() const;
    // What the runtime measured last (XR_META_performance_metrics; below 0: unknown): the app's GPU time a frame and the
    // compositor's, ms, and the share of the time the GPU is busy, 0..1. Asked for from the first call on.
    struct GpuLoad {
        double app_ms = -1, compositor_ms = -1, busy = -1;
    };
    GpuLoad gpu_load();
    // Settings::sharpening does something here: the runtime takes it (XR_FB_composition_layer_settings).
    bool can_sharpen() const;
    // What the lens shows of an eye's image (XR_KHR_visibility_mask): triangles, three corners each, x and y one unit ahead
    // of the eye (tangents of the angles, y up). Empty: the runtime does not say. Another once lens_changes() is another number.
    std::vector<std::array<float, 2>> lens_area(int eye) const;
    int lens_changes() const;
    bool multiview() const; // the device draws multiview passes (DeviceRequest::multiview, granted)
    // Foveation (Settings::foveation above 0 when the session began, and the runtime and the device have it): the eye
    // image has density maps, fewer pixels shaded towards the edges. Pipelines drawing into it are made with
    // SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN, and use_foveation(cmd) comes before each of
    // its passes (multiview: both layers at once). The level follows Settings::foveation.
    bool foveated() const;
    bool use_foveation(SDL_GPUCommandBuffer* cmd);
    // Space warp (Settings::space_warp, when the runtime has it): with the eyes of a frame, its motion vectors and
    // depth, for the runtime to make the frames between from. In a frame drawn into eye_array(), the images to draw
    // them into: two layers each (layer i eye i, multiview), `width` x `height`. Motion: each pixel's movement since
    // the last frame in normalized device coordinates, where it is in this frame's eyes minus where it was in the
    // last frame's (rgb; y up the image, as SDL_GPU's clip space), the head's movement in it too. Depth: from 0 to 1, `z0` and `z1` metres away (either may be infinite; reversed depth: z0 > z1). A
    // frame without them is shown as it is; null textures when space warp is off or the images cannot be had.
    struct SpaceWarpTargets {
        SDL_GPUTexture* motion = nullptr;
        SDL_GPUTexture* depth = nullptr;
        int width = 0, height = 0;
        SDL_GPUTextureFormat motion_format = SDL_GPU_TEXTUREFORMAT_INVALID, depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    };
    bool space_warp() const;
    // Settings::half_rate, while space warp is not running (it has the runtime's own half rate).
    bool half_rate() const;
    // Refreshes each drawn frame is shown for: 2 with space warp or half_rate, else 1.
    int refreshes_per_frame() const { return space_warp() || half_rate() ? 2 : 1; }
    SpaceWarpTargets space_warp_targets(float z0, float z1);
    bool stereo_submitted() const { return stereo_; }
    bool eyes_valid() const { return eyes_valid_; } // the eye poses of this frame are tracked
    const Eye& eye(int i) const { return eyes_[i]; }
    // The head (between the eyes) in the seated space, this frame.
    Pose head() const;

    // Re-centres the seated space on the head (its position and heading) at the next frame.
    void recenter() { recenter_pending_ = true; }

    const Settings& settings() const { return settings_; }
    void set_settings(const Settings& s);
    // Display refresh rates the headset offers (empty: fixed rate).
    const std::vector<float>& refresh_rates() const;
    // The OpenXR runtime in use, with its version ("SteamVR/OpenXR 2.15.4").
    const std::string& runtime_name() const { return runtime_name_; }

    // Controllers (xr_input.cpp): reads the actions into the virtual gamepad. With
    // `pointer_allowed` (menus, not driving) the right controller also points at the virtual
    // screen: while it does, its trigger clicks there instead of acting as the pad's trigger.
    // `at`: the display time to give the hands for (0: this frame's).
    void update_input(double dt, bool pointer_allowed, s64 at = 0);
    void rumble(float low, float high, Uint32 ms);
    // The controllers' own vibration (`hand` 0 left, 1 right), for an app that makes its own: while it plays, the
    // virtual gamepad's rumble is not renewed over it.
    // A waveform, when the runtime takes one (XR_FB_haptic_pcm): haptic_rate is the samples a second the hand's
    // controller plays (0: no waveforms here; vibrate only). haptic_waveform queues `count` samples (-1..1) after what
    // is still playing, or with `replace` in its place, and returns how many were taken: fewer when the queue is full
    // (the rest to be given again later), 0 when none can be.
    float haptic_rate(int hand);
    int haptic_waveform(int hand, const float* samples, int count, bool replace = false);
    // A steady vibration: `amplitude` 0..1 at `hz` (0: the controller's own choice) for `seconds` (any runtime).
    void vibrate(int hand, float amplitude, float hz, float seconds);
    // Parametric vibration, when the runtime takes it (XR_EXT_haptic_parametric): an amplitude and a frequency over
    // time, each 0..1 and drawn straight between its points, and clicks. A point's time is seconds from the event's
    // start. A Whole event is given at once; a stream is First (it starts the event; at least first_frame seconds of
    // it), then Middle frames each before the last runs out (every ideal_frame seconds; a late one picks up where
    // playing is, after the last values held for 50 ms), then Last, or stop_vibration. The frequency's 0..1 spans
    // min_hz..max_hz (First or Whole only; 0: the controller's own range). At most 500 of each a call. False: refused.
    struct HapticPoint {
        double seconds = 0;
        float value = 0;
    };
    struct HapticClick {
        double seconds = 0;
        float amplitude = 1, sharpness = 0.5f; // 0..1 each
    };
    enum class HapticFrame { Whole, First, Middle, Last };
    struct HapticParametric {
        bool available = false;
        float min_hz = 0, max_hz = 0;            // the controller's range (0: not said)
        double ideal_frame = 0, first_frame = 0; // s (0: any)
    };
    HapticParametric haptic_parametric_properties(int hand);
    bool haptic_parametric(int hand, const HapticPoint* amplitude, int amplitude_count, const HapticPoint* frequency,
                           int frequency_count, const HapticClick* clicks, int click_count, HapticFrame frame,
                           float min_hz = 0, float max_hz = 0);
    void stop_vibration(int hand);
    // Where the pointer hits the screen this frame, (u, v) in 0..1 from the top left.
    bool pointer(float& u, float& v, bool& pressed) const;
    // This frame shows a pointer's beam from `from` to `to` (the seated space), with `dot` a dot at its end: each a layer of its
    // own over the eyes and the panel or the screen, so nothing covers it and space warp never bends it. Before
    // SDL_RenderPresent, each frame it shows; as many as kMostPointers in a frame, by a call for each. The color is the first call's; `tint` and `alpha` (0..1) are this frame's, over it (a
    // runtime without XR_KHR_composition_layer_color_scale_bias does not tint, and shows none that is fainter than half).
    static constexpr int kMostPointers = 4;
    void show_pointer(const render::Vec3& from, const render::Vec3& to, bool dot, const render::Vec3& color = {1, 1, 1}, const render::Vec3& tint = {1, 1, 1}, float alpha = 1);
    // A controller's aim this frame (`hand` 0 left, 1 right), in the seated space: the way it points is its -z. False
    // while it is not tracked.
    bool aim(int hand, Pose& pose) const;
    // Where the hand that holds it is (OpenXR's grip pose): the palm's middle; the fingers' roots point along -y, the thumb's
    // side along -z, x is across the palm (to the right for both hands). False while it is not tracked.
    bool hand(int hand, Pose& pose) const;
    // How far a controller's trigger is pulled this frame, 0..1, whatever else it does (a click on the panel, the pad's trigger).
    float trigger(int hand) const;
    // How far a controller's grip is squeezed this frame (`hand` 0 left, 1 right), 0..1.
    float grip(int hand) const;
    // A controller's stick and buttons this frame, for an app that takes the controllers as they are instead of as the virtual
    // gamepad: the stick -1..1 (x right, y up), whether it is pressed, the lower and the upper button (A and B, X and Y), and
    // the menu button (the left hand's; false for the right).
    struct Controls {
        float stick_x = 0, stick_y = 0;
        bool stick = false, lower = false, upper = false, menu = false;
    };
    Controls controls(int hand) const;
    // Pictures shown in space, each a layer of its own over the eyes as the pointer's beam is (nothing covers it, space warp
    // never bends it): made once from `rgba`, w x h premultiplied RGBA bytes (SDL_PIXELFORMAT_ABGR8888). Its number, or -1.
    int add_picture(const void* rgba, int w, int h);
    // This frame shows picture `id` in stereo frames (before end_frame, each frame it shows): `width` m wide and as high as
    // its picture is for that, its middle at `pose.pos` in the seated space, turned by `pose`'s rotation (its picture faces
    // its +z), faded by `alpha` (0..1; a runtime without XR_KHR_composition_layer_color_scale_bias shows it whole). The
    // first kMostPictures shown a frame. `part`: only that much of the picture, `width` then being the part's.
    static constexpr int kMostPictures = 6;
    struct PicturePart { int x = 0, y = 0, w = 0, h = 0; }; // pixels (w 0: all of it)
    void show_picture(int id, const Pose& pose, float width, float alpha, const PicturePart& part);
    void show_picture(int id, const Pose& pose, float width, float alpha = 1) { show_picture(id, pose, width, alpha, PicturePart{}); }
    // A picture others draw (Android, XR_KHR_android_surface_swapchain): `surface` becomes the android.view.Surface (a jobject, the
    // session's) of w x h, for a video or another API's drawing, premultiplied; what it shows last stays. Shown by show_picture as
    // any other, but under the canvas's panel. Its number, or -1: the runtime cannot.
    int add_surface_picture(int w, int h, void** surface);
    // Settings::wheel: both grips hold the steering wheel this frame. The pad's left stick x then reads its turn, -1..1
    // of half `wheel_degrees` (the hands' roll, no dead zone): an app that filters a stick's steering takes it as is.
    bool wheel_held() const;
    // The hands' turn of the steering wheel while held, degrees (right +), not limited to the lock: past half
    // `wheel_degrees` the steering stays at its end while this goes on. 0 when not held.
    float wheel_turn() const;
    // The pointer is over something the page takes clicks on (App::xr_pointer, each frame): A
    // pressed there clicks as the trigger does instead of being the pad's A.
    void set_a_clicks(bool on) { a_clicks_ = on; }

    struct Impl;

private:
    Session() = default;
    std::unique_ptr<Impl> impl_;
    Settings settings_;
    std::string runtime_name_;
    SDL_Texture* canvas_ = nullptr;
    int canvas_w_ = 1280, canvas_h_ = 720;
    Eye eyes_[2];
    bool eyes_valid_ = false;
    bool stereo_ = false;
    int eye_array_w_ = 0, eye_array_h_ = 0; // set_eye_array_size's (0: eye(0)'s)
    bool flat_ = false; // submit_flat's this frame
    Pose flat_pose_;
    float flat_width_ = 0, flat_height_ = 0;
    int eye_area_w_ = 0, eye_area_h_ = 0;   // set_eye_array_area's this frame (0: all of it)
    int drawn_w_ = 0, drawn_h_ = 0;         // set_drawn_size's (0: the area's)
    std::atomic<bool> hud_panel_ = false; // the last frame showed the canvas as the race's HUD panel (not the screen)
    bool pointer_on_ = false, pointer_pressed_ = false;
    float pointer_u_ = 0, pointer_v_ = 0;
    bool pull_ = false, pull_free_ = false; // the trigger pulled; the ray left where the pull began
    float pull_u_ = 0, pull_v_ = 0;
    bool trigger_down_ = false;
    bool a_clicks_ = false, a_held_ = false, a_click_ = false; // a_click_: this A press clicks
    bool recenter_pending_ = false;
    struct Beam { render::Vec3 from, to, tint; bool dot; float alpha; };
    std::vector<Beam> beams_; // show_pointer's this frame
};

} // namespace gt3r::xr

#endif // GT3R_XR
