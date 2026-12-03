# Revisited Engine: notes for Claude

- **What this is**: the general-purpose layers of GT3 Revisited's engine (README.md), used by open-ac as a submodule.
- **Upstream**: files that came from GT3 Revisited keep their paths and the `gt3r` namespace, so its fixes still apply
  (docs/UPSTREAM.md, `tools/upstream.py`). Prefer new files to large edits of upstream ones.
- **No game code**: nothing specific to one game goes here; it belongs in the app.
- **Build**: `cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo && cmake --build build -j 12` (in the `gt4r` distrobox).
- **Test**: `build/gt3r_tests` before every commit.
- **Writing**: American spelling; docs and comments state facts and behavior, not history.
- The repository is public.
