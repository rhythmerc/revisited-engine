# Third-party notices

Revisited Engine's own code is released under the MIT License (`LICENSE`). Builds also include the components below,
under their own licenses.

| Component | License | Used for |
|---|---|---|
| [SDL 3](https://libsdl.org) (fetched at build time, or the system's) | zlib | windows, input, audio, GPU |
| [zlib](https://zlib.net) (the system's, or fetched at build time) | zlib | gzip and deflate |
| [Barlow](https://github.com/jpt/barlow) Semi Condensed Medium, Condensed SemiBold: Copyright 2017 The Barlow Project Authors | SIL Open Font License 1.1 ([OFL.txt](third_party/fonts/barlow/OFL.txt)) | the UI's text, compiled in |
| [PromptFont](https://shinmera.com/promptfont) v1.10 by Yukari "Shinmera" Hafner (based on Xolonium by Severin Meyer): Copyright 2018-2023 Yukari Hafner | SIL Open Font License 1.1 ([OFL.txt](third_party/fonts/promptfont/OFL.txt)) | button icons, compiled in |
| [stb_truetype](https://github.com/nothings/stb) v1.26, [stb_vorbis](https://github.com/nothings/stb) v1.24 by Sean Barrett | public domain or MIT | the fonts' glyphs; Ogg Vorbis ([third_party/stb](third_party/stb)) |
| [dr_mp3, dr_flac, dr_wav](https://github.com/mackron/dr_libs) by David Reid | public domain or MIT-0 | MP3, FLAC, WAV ([third_party/dr_libs](third_party/dr_libs)) |
| [Khronos](https://github.com/KhronosGroup/OpenGL-Registry) OpenGL ES 3.0 headers | MIT, Apache 2.0 | the OpenGL ES renderer ([third_party/khronos](third_party/khronos)) |
| [AMD FidelityFX Super Resolution 1.0](https://github.com/GPUOpen-Effects/FidelityFX-FSR): Copyright (c) 2021 Advanced Micro Devices, Inc. | MIT | `src/render/shaders/temporal_sharpen.frag` follows its RCAS |
| [open-ac](https://github.com/rhythmerc/open-ac): Copyright (c) 2026 the open-ac contributors | MIT | `src/render/temporal.*` and its shaders began as its temporal antialiasing; `src/render/dynamic_resolution.*` |
| [Khronos OpenXR loader](https://github.com/KhronosGroup/OpenXR-SDK) (Windows VR builds, fetched at build time) | Apache 2.0 ([LICENSE](third_party/openxr/LICENSE)) | VR headsets on a PC |
