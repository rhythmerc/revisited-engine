# Revisited Engine

The general-purpose layers of [GT3 Revisited](https://github.com/matt-pulsipher/GT3-revisited)'s engine, lifted out of
the game so that other apps can be built on them:

| Folder | What it is |
|---|---|
| `src/base` | bytes and readers, config files, logs, gzip, SHA-256, frame timing |
| `src/platform` | windows, user folders, file pickers, crash handlers, display insets, Discord presence (desktop, Android, iOS) |
| `src/input` | gamepads, wheels, force feedback, touch controls, bindings, the virtual pad |
| `src/scene` | the model type the renderer draws |
| `src/render` | SDL GPU (Vulkan, Metal, D3D12) and OpenGL ES 3.0 renderers, cameras, dynamic resolution, gamma, temporal antialiasing and upscaling (Vulkan), ambient occlusion and contact shadows (Vulkan) |
| `src/xr` | OpenXR: VR headsets (Meta Quest, PC VR) |
| `src/net` | UDP sockets, address lookup; links between machines (`node`: reliable and unreliable channels, a keyed MAC on each datagram, round trips and loss, a session clock shared over the links) |
| `src/audio` | music files (Ogg Vorbis, MP3, FLAC, WAV) and loudness |
| `src/formats` | PNG, JSON, WAV and MP4 writers |
| `src/app` | the UI toolkit: text, widgets, button prompts, the touch overlay |

It is used by [open-ac](https://github.com/rhythmerc/open-ac).

## Using it

```cmake
add_subdirectory(engine/revisited-engine)
target_link_libraries(myapp PRIVATE revisited::ui) # or revisited::engine without the UI toolkit
```

An app sets its own name and version first thing at start (`gt3r::set_app_identity`, `src/base/app_identity.h`).

Options: `GT3R_XR` (VR headsets; SDL from its development branch), `GT3R_GLES` (the OpenGL ES renderer),
`GT3R_FETCH_SDL` (build SDL from source).

## Building and testing

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j 12
build/gt3r_tests
```

## Relationship to GT3 Revisited

The files keep GT3 Revisited's paths and its `gt3r` namespace, and their history came with them, so that project's later
fixes to these files apply here as they are: [docs/UPSTREAM.md](docs/UPSTREAM.md). The documents in `docs/dev` describe
the code as GT3 Revisited's game uses it.

## License

MIT ([LICENSE](LICENSE)); the third-party code and fonts in `third_party` keep their own licenses
([THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)).
