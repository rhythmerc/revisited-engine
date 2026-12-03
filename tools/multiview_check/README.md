# multiview_check

Checks SDL_GPU's multiview render passes (`cmake/patches/sdl-main-gpu-multiview.patch`) without a window or a headset:
one pass draws both layers of a 2-layer target, each view its own triangle and color, with a depth target, at 1 and 4
samples (resolved); then a plain pass draws one layer of the same target. Both layers are read back and checked.

```bash
cmake -S tools/multiview_check -B build-mv -G Ninja -DSDL_SOURCE=<SDL main at the pinned commit, with the patches>
ninja -C build-mv
SDL_VIDEO_DRIVER=offscreen build-mv/multiview_check build-mv
```

Needs `glslangValidator`. ✔ NVIDIA RTX 3060 Ti and llvmpipe: every check passes, no validation layer messages.
