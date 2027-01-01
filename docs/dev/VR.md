# VR headsets (Meta Quest, PC VR)

The game runs in a VR headset through OpenXR. Menus, movies and replays show on a
large virtual screen in front of the player; while driving, the race is drawn in
stereo from the player's tracked head, seated in the car (in-car views), floating
behind it (chase views) or wherever one of the player's own cameras is, with the HUD on a
panel in front. The VR controllers
drive the same virtual DualShock 2 as any pad; on a PC a wheel or a pad does too.

Builds with `GT3R_XR` (the Quest APK, `-Pquest`; the Windows package
`gt3r-windows-x64-vr.zip`) contain it; every other build compiles none of it.

## Status (2026-10-19)

| | |
|---|---|
| Meta Quest 3 (standalone APK) | ✅ verified: boot movie, menus on the virtual screen, controllers (buttons, sticks, analog triggers), stereo races in the in-car view with the HUD panel and mirror (played by hand, and auto-driven over adb). A steady 90 fps at the recommended 1680x1760 per eye, 4x MSAA (Trial Mountain, in-car): 6.5 ms of GPU and ~3 ms of CPU per frame |
| Chase views, steering wheel mode, haptics, the menus' pointer | ✅ verified on the Quest 3 (2026-10-19). The pointer's hover focus and the arcade pickers' strip taps (one click chooses) came after that test: covered by disc tests, not yet re-tried in the headset |
| Disc from the system file picker (the release APK has no `run-as`) | ✅ verified on the Quest 3 (2026-10-19): Settings > Disc & saves > Browse for a disc image opens the picker over the game; a disc in Download opens through its `content://` URI |
| Quest 2 / 3S / Pro | ⚠️ unverified (same APK; Quest 2 has less GPU headroom: lower `[vr] resolution` if it misses frames) |
| Linux + Monado (simulated headset) | ✅ the session, swapchains, frames and stereo races run under Monado's null compositor (below); used for testing without a headset |
| PC VR (Quest Link, SteamVR) | ✅ played by hand on a Quest 3 over Quest Link (USB). Under SteamVR's null headset on an RTX 3080, with Meta's as the system's runtime: stereo races (~120 fps at 1852x2056 per eye), auto takes the running SteamVR, `runtime = steamvr` starts it, and SteamVR makes a `frame_controller` binding from ours. The window, its mouse and Recenter view also under Monado on Linux |
| Wheel and force feedback in VR | ⚠️ unverified on a real wheel: they use the desktop's input, and SDL opens force feedback for use without window focus. On the Quest, players report a G29 in PS3 mode steers with no force feedback; force feedback there comes only from SDL's Logitech USB driver (G29 in PS3 mode, G27, G25, Driving Force GT; [INPUT](../INPUT.md#force-feedback-ffb)) |
| Index, Vive, Windows Mixed Reality and Steam Frame controllers | ⚠️ unverified: bindings suggested from the OpenXR specification (the Steam Frame's from Valve's) |
| Car body in the in-car view (`[vr] car_body`) | ⚠️ off by default: GT3's car models have inward-facing cabin panels, which wall the eye in black. `car_windows = clear` (the default) leaves out the glass and the black panels GT3 sets behind it (issue 320: the ~90 % dark glass hid the road); the roof and other cabin panels stay |

## Building

SDL_GPU gained OpenXR in SDL 3.6 (its development branch at the time of writing),
so VR builds use SDL at a pinned commit (`GT3R_SDL_TAG` in
`cmake/Dependencies.cmake`; the same commit in `android/fetch-sdl.sh`). All other
builds stay on SDL 3.4.

Quest APK:

```bash
android/fetch-sdl.sh --xr
```
```bash
cd android && ./gradlew assembleDebug -Pquest
```
```bash
adb install -r app/build/outputs/apk/debug/app-quest-debug.apk
```

`-Pquest` switches the build to `third_party/SDL-xr` (or `-PSDL_XR_DIR=...`),
arm64 only, `-DGT3R_XR=ON`, the Khronos OpenXR loader package
(`org.khronos.openxr:openxr_loader_for_android`, at the OpenXR version of SDL's
headers) and the Quest manifest `android/app/src/quest/AndroidManifest.xml`
(VR launch category, head tracking, OpenXR broker queries, optional hand tracking
so a Bluetooth pad can start it). Same application id as the phone APK.

Release APK: `./gradlew assembleRelease -Pquest` with the release key
(`android/README.md`, Release signing); tags build it in CI as `gt3r-quest.apk`.
It shares the phone APK's application id and key, so a debug build installed over
adb must be uninstalled first (which deletes its saves: back up `files/saves/`).

Desktop (PC VR, or Monado for testing): `cmake -S . -B build-xr -DGT3R_XR=ON`
(fetches SDL at the pinned commit). Without an OpenXR loader or runtime it opens
the normal window.

Windows package: the same with `-DGT3R_SDL_SHARED=ON`, as CI's `windows-x64-vr`
row does. On Windows the configure step also downloads Khronos's OpenXR loader
(`openxr_loader.dll`, from their NuGet package, at the OpenXR version of SDL's
headers), which goes next to `gt3r.exe` with `LICENSE-OpenXR.txt`. It stays a
package of its own while VR takes SDL's development branch: wheels and every other
Windows player keep the tested SDL 3.4. The AMD fullscreen fix goes with it
(`cmake/patches/sdl-main-vulkan-amd-fullscreen.patch`), because the window has a
swapchain here too, and so does the wheel effects' length (`sdl-haptic-infinite.patch`, the
same file for both SDLs). When SDL 3.6 is released and the main package moves to it, the
two packages can become one; `[vr] enabled` would then have to default to off, since
opening OpenXR starts SteamVR on any computer that has it. The package's own
**Download update** asks for `gt3r-windows-x64-vr.zip`.

## How it works

```
App::init
  GpuContext::create(xr)       device created through OpenXR (xr::Session::prepare_device:
                               SDL's XR properties + optional extensions the runtime has)
                               2D renderer offscreen: SDL_CreateGPURenderer(device, nullptr)
  xr::Session::create          session, LOCAL / VIEW spaces, swapchains (sRGB), canvases,
                               controller actions, the virtual gamepad, the present pipeline
App::iterate
  xr->poll()                   session states (begin / end / exit), focus, re-centring
  xr->begin_frame()            xrWaitFrame + xrBeginFrame, eye poses at the display time
  xr->update_input()           actions -> virtual gamepad axes / buttons; pointer
  ...screen update...
  SDL_SetRenderTarget(canvas)  the frame is drawn as always, into the 1280x720 canvas
  screen->render               RaceScreen while driving: render_vr_eyes (stereo)
  SDL_RenderPresent            submits the 2D renderer's work (offscreen renderers may present
                               with a target set)
  xr->end_frame()              present pass: canvases -> swapchain images; layers -> xrEndFrame
```

**Canvases.** The 2D renderer has no window: it draws into SDL render-target
textures, the 1280x720 canvas (the game's 640x360 UI at 2x; `App::layout_ui`
sets the logical presentation on it) and one canvas per eye at the swapchain
size. `end_frame` draws each into its swapchain image with `present.frag`.

**The eye array.** Instead of the eyes' canvases, a game may draw the eyes itself straight into the headset's image:
`Session::eye_array()`, in a frame that renders, acquires one swapchain image of two layers (eye 0's size, layer i
eye i). The game draws into it (with `GpuOptions::xr_multiview` granted, `Session::multiview()`, both eyes in one
pass: `SDL_BeginGPURenderPassWithViews` with 2 views; else a pass per layer) and submits before `end_frame`, which
releases the image and submits it as the projection layer (`imageArrayIndex` i), the canvas as the HUD panel over it.
The window's mirror then shows only the canvas.

**A frame drawn beside the next.** An app that makes a frame on one thread while another draws the one before has no
`begin_frame()` yet for the frame it makes. `Session::look_ahead(at, poses)` gives the head and the eyes, and
`update_input(dt, pointer, at)` the hands, as they are expected at a display time; both may be called on any thread beside
the frame's own. The thread that draws calls `poll`, `begin_frame`, then `use(poses)`, so that the frame is drawn and
shown with the poses it was made for, and `end_frame`.

An app's pointer (`Session::show_pointer`: a beam, and a dot at its end) is submitted last, as two quad layers over the eyes and
the panel: nothing covers it, and space warp, which works on the projection layer, does not bend it. Its picture is drawn into
a swapchain once (`src/xr/pointer_quads.h`); a tint and a fade come from `XR_KHR_composition_layer_color_scale_bias`, each frame.

**Foveation.** With `[vr] foveation` above 0 when the session begins, and the runtime having `XR_FB_foveation`,
`XR_FB_foveation_configuration`, `XR_FB_foveation_vulkan` and `XR_FB_swapchain_update_state` and the device
`VK_EXT_fragment_density_map` (the Quest), the eye array is created with a fragment density map per image
(`Session::foveated()`): its profile is the setting's level, static (`xrUpdateSwapchainFB`, again when the setting
changes). The game makes the pipelines that draw into it with
`SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_FRAGMENT_DENSITY_MAP_BOOLEAN` and calls `Session::use_foveation(cmd)` before each of
its passes (multiview), which hands SDL the acquired image's map (`SDL_UseGPUXRFragmentDensityMap`;
`cmake/patches/sdl-main-gpu-xr-foveation.patch`).

Those maps are for the whole of the runtime's images. Where a frame is drawn into another picture, or into a part of one
(dynamic resolution), `render/density.h` makes maps that follow the part: `DensityMaps::use(cmd, part, eyes, fovea)` before
the pass, with what each eye sees (tangents) and how far out the density falls. The pipelines are made as above. A map is
made when a part, view or level is new, and waited for (the device may read it while a pass is recorded), so a resolution
that changes should change in steps (`cmake/patches/sdl-main-gpu-density-maps.patch`).

A device made with `GpuOptions::shading_rate` has shading rates in place of density maps (Vulkan allows one or the other):
`SDL_SetGPUShadingRate(pass, 2, 2)` lets each run of the fragment shader stand for 2 x 2 pixels in the draws that follow, while
what is covered, and its depth, stay per pixel (`cmake/patches/sdl-main-gpu-shading-rate.patch`). With a depth pass before it,
what is thin keeps its shape.

**Dynamic resolution.** `render/dynamic_resolution.h` says how large the eyes are drawn so that frames keep up, from each frame's
own GPU time (`render/gpu_timer.h`) and the size it was drawn at. It is for an app whose size may change at any frame at no
cost: `Temporal::set_part` with `Session::set_drawn_size`. `set_most` gives the largest and the least size, `set_fixed` how much
of a frame does not go with the pixels, `drawn()` a frame's time as it comes, `frame()` each frame.

**Space warp.** With `[vr] space_warp` on and the runtime having `XR_FB_space_warp`, a frame drawn into the eye array
may come with its motion vectors and depth: `Session::space_warp_targets(z0, z1)` acquires an RGBA16F image and a depth
image of two layers each at the runtime's recommended size (`XrSystemSpaceWarpPropertiesFB`; the Quest 3's is
420x440), and `end_frame` chains an `XrCompositionLayerSpaceWarpInfoFB` to each eye's projection view: those images'
layer, depth 0..1 at `z0` and `z1` metres (reversed depth: z0 > z1, either may be infinite), and an identity
`appSpaceDeltaPose` (the seated space never moves; a game moving the world folds that into its vectors). The motion
is each pixel's in normalized device coordinates, where it is in this frame's eyes minus where it was in the last
frame's: the head's movement in it too (the runtime takes that out itself; vectors without it smear the picture as
the head moves), y up the image as SDL_GPU's clip space has it.
The runtime then runs the game at half the refresh and makes the frames between; a frame without them is shown as
it is.

**Sharpening.** With `[vr] sharpening` above 0 and the runtime having `XR_FB_composition_layer_settings`
(`Session::can_sharpen()`), the eyes' layer asks the compositor to sharpen it (1: normal sharpening, 2: quality sharpening,
which on a Quest is Meta Quest Super Resolution). The compositor does the work, in its own GPU time.

**Eye array size.** `Session::set_eye_array_size(w, h)` makes the eye array another size than the eyes' (`resolution`), between
frames, up to `most_eye_width()` x `most_eye_height()`: for a game that draws at sizes that change,
or enlarges what it draws. A change waits for the GPU and makes the swapchain again.

**Eye array area.** `Session::set_eye_array_area(w, h)`, each frame, shows only the array's top left w x h as the whole eye: for a
resolution that follows the load from frame to frame, which makes nothing again. The game draws that part with
`SDL_UseGPURenderPassArea` before its passes (`cmake/patches/sdl-main-gpu-render-area.patch`: the render pass's area, its default
viewport and scissor; nothing outside it is loaded, cleared, resolved or stored). Not with foveation, whose density maps are the whole
image's. While an area is set, `end_frame` also asks the runtime what size it would have (`XR_META_recommended_layer_resolution`) and
leaves the answer: a Quest 3 gives GPU level 5 (599 MHz; 4 is 545) only to apps whose resolution follows the load, or that trade a CPU
level for it (the manifest's `com.oculus.trade_cpu_for_gpu_amount`), and level 6 (640) with both.

**A pass that reads its own depth.** `SDL_UseGPURenderPassDepthInput` before a pass, and `SDL_ReadGPURenderPassDepth` in it once its
depth is laid (`cmake/patches/sdl-main-gpu-depth-input.patch`): two subpasses, the second with the depth as an input attachment (set 4,
binding 0; `subpassLoad`), so that soft particles need no texture of the depths. For one level and set of layers of a depth texture.

**GPU load.** `Session::gpu_load()` gives what the runtime last measured (`XR_META_performance_metrics`, the Quest): the app's and the
compositor's GPU time a frame and the share of the time the GPU is busy; below 0 where it is unknown. It is new about once a
second: for a log, or a check. A frame's own time comes from `SDL_TimeGPUCommandBuffer` and `SDL_GetGPUCommandBufferTime`
(`cmake/patches/sdl-main-gpu-timing.patch`), a frame or two after it was submitted.

**Pipelines kept between runs.** With `GpuOptions::pipeline_cache`, a file, the Vulkan device builds its pipelines through a cache
read from it and written back once none has been made for 2 s (`cmake/patches/sdl-main-gpu-pipeline-cache.patch`). A file from
another GPU or driver is not used.

**Colour.** GT3's colours are display-referred (8-bit sRGB values blended in that
space, as the PS2 does). The headset composites sRGB swapchains in linear light,
so the present pass writes each canvas pixel sRGB-decoded and the image's sRGB
encode stores the original byte. Runtimes without sRGB swapchains get the bytes
as they are (`mode.y`). The HUD panel is premultiplied: its colour is decoded
unpremultiplied.

**Why a render pass, not a copy.** A transfer copy into the Quest's swapchain
images cost 1.6 ms of GPU and stalled the CPU in the submit for ~7 ms a frame,
which serialized CPU and GPU (76-85 fps). Copies into ordinary textures and the
render pass have neither cost.

**Eyes.** `RaceScreen::render_vr_eyes` (`screen_race_vr.cpp`) places the seated
space in the world (`vr_base`): at the car's camera point 0 with the car's
attitude (in-car; `[vr] body_roll` is the share of its roll kept, `level_horizon` keeps only its heading), or at the chase
camera, level, along its lagged heading. One of the player's own cameras (Settings >
Cameras) places it at the camera's eye, facing the camera's heading
(`CameraRig::custom_seat`): the camera's yaw turns the seat, its pitch and tilt are left
to the head and its field of view is the headset's. Fixed to the car, on the hood or in
the driver's seat it turns with the car's attitude, with the camera's share of the body
roll (`level_horizon`: with its heading only); following the car it is level. Its car,
HUD layout and mirror are the camera's, as on a screen (in the driver's seat the body is
drawn from inside, as `car_body` draws it). Each eye's view is that placement times
the eye's tracked pose; its projection is the eye's own off-centre frustum
(`render::frustum`). The draw items are collected once for both eyes from the
head; each eye renders straight into its canvas (`View3D::draw_to`, the MSAA
picture resolved into it), then the sun glare, lamp glows and wet-road composite
use the eye's frustum (`render::Frustum`). GT3's reflections are looked up in the
camera's frame (the cars' sphere maps, the course's environment programs, the specular
viewer), so the eyes draw them oriented by the race camera's view
(`DrawOptions::reflection_view`): turning the head does not turn them. The canvas is cleared transparent and
the HUD, mirror (`draw_mirror`, its usual place at the top of the panel), pause
menu and results are drawn on it as usual.

Not in stereo (they stay on the virtual screen): replays, the attract demo, the
licence demonstrations, the pre-race shot, 2P split screen, the Analyzer, the camera
editor and the debug orbit / TV cameras.

**Layers.** Screen frames: one opaque quad layer, `[vr] screen_width` wide,
`screen_distance` ahead of the seated origin. Stereo frames: the projection layer
plus the canvas as a premultiplied quad (`hud_width`, `hud_distance`, `hud_drop`
below eye level, tilted to face the eyes). Both are in the seated space, so in
the in-car view the HUD rides with the car.

**Seated space.** The runtime's LOCAL space re-centred on the head (position and
heading) on the first tracked frame and by Recenter view: Settings > VR, F9, or the
inputs the player gives it in Settings > Controls (`PadAction::RecenterView`; a wheel
button, for a player with no controllers in hand). The system's own re-centring (hold
the Meta button) resets it to LOCAL's new origin. In the in-car views `[vr]
seat_forward` and `seat_height` move the eye point from the car's camera, within the
car, to line it up with a real seat and wheel. They move a custom camera in the driver's
seat (`mount = incar`) too, whose own Sideways, Fore/aft and Height put the seat on the
car's left or right; the other custom cameras sit exactly where they were placed.

**Seat side.** GT3's in-car camera is on the car's centre line in every car. `[vr]
seat_side` moves the in-car views' eye point `seat_offset` metres to the car's left or
right (`xr::Settings::seat`); a custom camera keeps its own Sideways. `car` (Match the
car) sits the player where the car's own driver sits (`RaceScreen::build_player_visual`).
GT3's tables hold no steering side, but most car bodies hold their driver, a small figure
in one seat that shows through the glass. In order:

| Source | Seat |
|---|---|
| A mod car whose file says (`driver_side`, [MODDING](../MODDING.md)) | as it says |
| The body shows its driver (`race::find_driver_seat`, [driver_seat.h](../../src/race/driver_seat.h): 212 of the US release's 244 cars, 210 of the Japanese one's 242, 207 of the European one's 227 with a model) | the driver's |
| Else the country GT Mode's dealer map puts the car's maker in (`data::country_driver_side`, read from `menu/gt_mode.mbl` by `game::load_maker_countries`) | right for Japan, the UK and Australia; left for the US, Germany, France, Italy and Belgium |
| Else (a body with no driver and a maker with no dealer: the F1 cars) | center |

`find_driver_seat` mirrors the body's LOD-0 mesh in its centre plane and adds up, by
area, the triangles with no mirror image in each seat's lane (between the middle and the
doors, the cabin's part of the length, above the waist). Bodywork is symmetric, so what
is left is the driver; a lane with at least 0.2 m2 and three times the other's has it.
Single-seaters and the bodies with a figure in each seat (several rally cars and their
co-drivers) give no side. The models are the same on every release, so the seat does not
depend on the disc or the game's language: the MX-5 the US release calls a Miata has its
driver on the right. The makers' countries agree with the bodies that show a driver on 92%
of them (190 of 207 on the US release), which is why they are the fallback; the names'
Japan-only marks (`(J)`) add nothing to them.

**The desktop's window.** `xr::Session::mirror_to` claims the window for the GPU
device, separately from the offscreen 2D renderer, and `end_frame` draws into it in
the same command buffer: the screen letterboxed, or in a stereo frame the left eye
filling the window, cropped, with the HUD panel over it. The swapchain texture is
acquired without waiting, in mailbox mode when the driver has it, so the window
drops frames rather than holding the headset to the desktop's refresh. It is asked
for on every frame, even one the headset isn't showing and even when it comes back empty
(a minimized window): with a claimed window SDL recycles finished GPU work only in a
submit that asked for its swapchain, and a test run that skipped those frames filled
the GPU's memory within minutes. The mouse works
on it: `App::mirror_pointer` takes its events from the window to UI units through the
same fit. The Quest has no such window.

**Which runtime (desktops).** The loader runs the system's OpenXR runtime unless
`XR_RUNTIME_JSON` names another's manifest. A PC often has two: Meta Horizon Link makes
Meta's the system's one, and SteamVR registers itself only while it is the system's
one, so with both installed a SteamVR headset (a Steam Frame, a Quest over Steam Link,
an Index) got Meta's runtime and the window (added to Steam and started from there,
the game got SteamVR's). `Session::prepare_device` now looks for a headset
first (`RuntimeLook`: an instance and `xrGetSystem`), in `[vr] runtime`'s choice,
or for `auto` in the system's runtime and then SteamVR's while SteamVR is running, and
points `XR_RUNTIME_JSON` at the first with one (`xr_runtimes.cpp` finds SteamVR's
manifest through OpenVR's `openvrpaths.vrpath` and Meta's in the registry). A player's
own `XR_RUNTIME_JSON` is the only one looked at. SteamVR (chosen, or the system's) that
isn't running is started as its own shortcut does (`vrstartup.exe`): an instance starts
its server alone, which reports the headset but has no compositor, so SDL can't get the
GPU from it (`xrGetVulkanGraphicsDevice2KHR`: "failed to determine output device" in
SteamVR's client log), and shuts down again about 20 s after its last instance goes.
Until the compositor (`vrcompositor.exe`) runs, the game waits (up to 45 s) with the
look's instance open; a device that still fails after a headset was found is tried
again each second for 10 s (`Session::retry_device`). The Quest makes one attempt (its runtime cannot be
set up twice in a process).

**Input.** OpenXR actions feed an SDL virtual gamepad, "Meta Quest Touch" on the Quest
and "VR controllers" on a desktop: sticks, analog triggers, A B X Y, grips as shoulders,
stick clicks, Menu as Start; its rumble goes to the controllers' haptics, both hands at
the stronger motor's level (a controller in each hand turns any split between the motors
into a side). The actions are suggested for Touch controllers
(`/interaction_profiles/oculus/touch_controller`, which set the layout) and for what a
PC may have instead (`kControllers`, `xr_input.cpp`):

| Controllers | Differs from Touch |
|---|---|
| Valve Index | left A / B are X / Y; pressing the left trackpad is Menu |
| HTC Vive | the trackpads are the sticks, pressed for A / X; right menu button B; no Y or stick clicks |
| Windows Mixed Reality | trackpads pressed for A / X; right menu button B; no Y |
| Steam Frame (`XR_VALVE_frame_controller_interaction`) | A B X Y all on the right hand, as on a pad; the bumpers are shoulders like the grips; Menu or View is Start; the D-pad does nothing. Without the extension SteamVR shows them to the game as Touch controllers, all three top buttons as B / Y |

The controllers' menu layout (`quest`) is the gamepad layout with B as Triangle (back)
and Y as Circle; `PlayerBindings::vr_pad` gives it to their pad alone, so on a PC a real
pad keeps the gamepad layout (on the Quest every pad has it). Auto takes a wheel first, then
a real pad, then the VR controllers, which keep pointing at the menus either way. The
race's modern layout then gives
right trigger throttle, left trigger brake, A/X shift up/down, Y view, B
handbrake, left grip reverse, right stick click look back (the right stick's look around is off
in stereo: the head looks around). With
`[vr] steering = wheel` both grips squeezed grab a steering wheel: the roll of
the line between the hands steers (`wheel_degrees` lock to lock) and the grips are
no longer shoulders. `Session::wheel_held()` says the hands hold it this frame: the left stick's x is then the wheel's
turn, with no dead zone, for an app that eases a stick's steering to take as it is. In menus the right controller's aim ray hits the screen: a
dot follows it and the trigger clicks (mouse events in UI coordinates; the pad's
right trigger reads 0 while it points there). Like a mouse it hovers: in the game's menus the
item under it is focused (fixed pages, horizontal scrolling rows, which then hold still, the
GT Mode garage rows and wheel shop tiles), so one click chooses; on vertical scrolling
selectors and the arcade pickers' strip a click moves the cursor and a second chooses.
The online lobby's pages take it the same way (docs/dev/ONLINE.md "Pickers": rows and
tiles follow it, "<" ">" and the footer's actions are buttons). So do our own pages, in a
headset only (a desktop mouse still only clicks): the row or tile under it is focused
(Settings, Mods, the save editor, Quick Race, the main menu, the disc page; the jukebox,
movie theater, car database and time trial lists, which hold still under it), and buttons and
tabs under it light up. A pressed over anything the page takes clicks on (a header's Back, a
tab, a row, the title's GT3R menu button: `Screen::clickable`) clicks it as the trigger does;
elsewhere A is the pad's Cross. Pulling the trigger tips the controller: from the start of a
pull (or an A click) the pointer holds still until the ray moves 3 degrees away, so the click
lands where it was. The race's menus take it too (docs/dev/RACE.md "Pointers on these
menus"); in a stereo race the pause window is on the HUD panel, so the ray aims at that panel
there (`hud_distance`, `hud_drop`, `hud_width`) instead of the screen. The online start page's
text (session code, name, address, relay server) is typed on the game's own keyboard,
VR builds only: Android's screen keyboard does not open over an immersive app
(`SDL_HINT_ENABLE_SCREEN_KEYBOARD` is off), and the controllers have no D-pad.

Two Android details: SDL drops joystick input while its window lacks keyboard
focus, which the invisible window in an immersive app never has
(`SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS`); and the Quest exposes its
controllers and a system device as Android gamepads (vendor 0x2833), which the
input manager ignores in VR builds.

**Frame pacing.** `xrWaitFrame` paces the loop; the step is the difference of
predicted display times. Nothing else may hold the loop: `[video] limit_60fps` sets
SDL's main loop rate, which held a 72 Hz headset to 60 frames a second (every sixth
frame missed, a judder over Quest Link), so `App::apply_frame_limit` does nothing in VR
and Settings shows VSync and the limit as the headset's. The runtime starts at CPU / GPU level 2: the session asks
for sustained-high (`XR_EXT_performance_settings`). `[vr] refresh` picks among
the rates the headset offers (`XR_FB_display_refresh_rate`, 90 Hz default).

## Settings ([vr] in config.ini, Settings > VR)

| Key | Default | |
|---|---|---|
| `enabled` | `on` | `off` (or `--no-vr`): the window, as on a phone |
| `runtime` | `auto` | desktops: `steamvr` or `meta` (Settings > VR > Headset software, when the PC has them); `auto`: the system's OpenXR runtime, then SteamVR while it runs. Restart |
| `stereo` | `on` | races in 3D; `off`: on the virtual screen |
| `level_horizon` | `off` | in-car view (and a custom camera on the car) follows the car's heading only |
| `body_roll` | `100` | in-car views: the share (0..100) of the car's roll the view rolls with, its pitch kept; custom cameras have their own (Settings > VR > Body roll) |
| `car_body` | `off` | the own car's body around the in-car view, and a custom camera on the car that hides it (see Status) |
| `car_windows` | `clear` | that body, and an in-car custom camera's, without its windows (scene::kGlass, `mark_car_glass`: the glass, its reflection and depth passes and the dark panels just behind it); `tinted`: as GT3 draws them |
| `steering` | `stick` | `wheel`: grips grab a steering wheel |
| `wheel_degrees` | `180` | wheel rotation lock to lock |
| `screen_width`, `screen_distance` | `2.6`, `2.4` | metres |
| `hud_width`, `hud_distance`, `hud_drop` | `1.5`, `1.3`, `0.12` | metres |
| `seat_forward`, `seat_height` | `0`, `0` | metres from the car's camera, in-car views and custom cameras in the driver's seat (-0.6..0.6) |
| `seat_side` | `center` | in-car views: `left`, `right`, or `car` (the seat the car's own driver sits in: see Seat side) |
| `seat_offset` | `0.36` | metres from the car's centre line to a left or right seat (0.1..0.6) |
| `refresh` | `90` | Hz (nearest offered; where the headset offers a choice to games: PC runtimes set it themselves) |
| `resolution` | `1.0` | eye size x the recommended size (0.5..1.5); restart |
| `foveation` | `0` | 1..3: fewer pixels shaded towards the eyes' edges (3 the most), where the headset has it (see Foveation); from 0: restart |
| `space_warp` | `off` | `on`: half the refresh, the runtime making the frames between from the game's motion and depth (see Space warp) |
| `sharpening` | `0` | 1, 2: the headset's compositor sharpens the eyes, cheaply or at its best (see Sharpening) |

## Testing

**On a Quest** (developer mode, adb). Copy the disc into the debug APK's storage
and point `args.txt` at it; `--env NAME=value` lines set testing variables:

```bash
adb push gt3.iso /data/local/tmp/gt3.iso
```
```bash
adb shell "run-as org.gt3revisited.gt3r sh -c 'mkdir -p files && cp /data/local/tmp/gt3.iso files/'"
```
```bash
adb shell "run-as org.gt3revisited.gt3r sh -c 'printf \"%s\n\" /data/user/0/org.gt3revisited.gt3r/files/gt3.iso --screen race --env GT3R_RACE=course=trialmt,car=r34_gtr_v_99,auto=1,cam=2 --env GT3R_VR_TIMING=1 > files/args.txt'"
```

Without wearing the headset, keep it awake with
`adb shell am broadcast -a com.oculus.vrpowermanager.prox_close` (`prox_far` to
undo). A screenshot of the headset view:
`adb shell am startservice -n com.oculus.metacam/.capture.CaptureService -a TAKE_SCREENSHOT`
(into `/sdcard/Oculus/Screenshots/`). Frame rate and GPU time: the runtime's
`VrApi` logcat lines (`FPS=`, `App=` GPU ms, `GPU%`, `CPU4/GPU=` levels);
`GT3R_VR_TIMING=1` logs the loop's split (wait / app / present / xrEndFrame). A
launch from adb while the headset shows a system dialog (e.g. "controllers
required") is held until it is dismissed in the headset.

**On a PC.** A Quest over Quest Link or Steam Link tests the Meta and SteamVR
runtimes (`[vr] runtime`, above). Without a runtime or a headset the package opens
the normal window. Quest Link's refresh rate is set in the Meta Horizon Link app
(the headset's Graphics Preferences; 72 Hz unless changed), not by the game. Settings >
VR > Running in names the runtime in use.

**On a PC without a headset:** SteamVR's null driver. `XR_RUNTIME_JSON` picks SteamVR
for the game alone and `VR_CONFIG_PATH` gives it a config folder of its own, so the
installed settings stay as they are. In that folder, `steamvr.vrsettings`:

```json
{
  "steamvr": { "requireHmd": false, "forcedDriver": "null", "activateMultipleDrivers": true },
  "driver_null": { "enable": true, "windowWidth": 960, "windowHeight": 540 },
  "power": { "pauseCompositorOnStandby": false }
}
```

Set both variables, start `SteamVR\bin\win64\vrstartup.exe` from that shell, wait for it
(25 s), close `steamvr_room_setup.exe` if it opened, then start the game. Without
`pauseCompositorOnStandby` the session stays in `SYNCHRONIZED`, which shows nothing. The
null headset reports a head rolled 180 degrees, so the eyes are upside down; it has no
controllers, so the session stops at `VISIBLE`. Close the game and SteamVR afterwards.

**Without a headset** (Linux, e.g. the OrbStack VM): Monado's null compositor
with its simulated HMD.

```bash
sudo apt-get install monado-service libopenxr-loader1 libopenxr1-monado
```
```bash
sleep 600 | XRT_COMPOSITOR_NULL=1 SIMULATED_ENABLE=1 monado-service &
```
```bash
XR_RUNTIME_JSON=/usr/share/openxr/1/openxr_monado.json GT3R_VR_EYE_SIZE=720 GT3R_RACE=course=trialmt,car=r34_gtr_v_99,auto=1,cam=2 GT3R_SHOT_FRAME=300 xvfb-run -a ./build-xr/gt3r --screen race --shot out.png
```

(`monado-service` needs a pollable stdin, hence the pipe.) In a stereo frame
`--shot` writes the canvas (the HUD over transparency) and `out-eyes.png` (both
eyes). The simulated HMD recommends 128x128 eyes, where distant textures fall to
their smallest mip levels and look black: `GT3R_VR_EYE_SIZE` overrides the size.
The window shows the mirror under `xvfb`, so a screenshot of the X display checks it.

## Open items

- The own car's body in the in-car view: hide its cabin panels (the inward-facing
  primitives) and keep the bonnet, wings and mirrors. GT3 has no cockpit, so with a real
  wheel in front of the player there is nothing to see of the car until then
- Passthrough or a modelled room behind the menus' screen (`XR_FB_passthrough`)
- A curved screen (`XR_KHR_composition_layer_cylinder`), and the HUD's elements as
  separate panels (gauges low, lap times high)
- A fade between the screen and the stereo views (the pre-race shot cuts to the seat)
- Foveated rendering (`XR_FB_foveation`) and multiview, if a heavier course needs them
- Replays in stereo from the TV cameras (comfort: cuts and pans)
