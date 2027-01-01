#!/usr/bin/env python3
"""Regenerates src/render/shaders/generated/*.h from the GLSL sources.

Shaders are authored once in Vulkan GLSL (model.vert, model.frag) and
compiled offline (model.vert twice: model_clip_vert with CLIPPED defined):

    GLSL --glslangValidator--> SPIR-V --spirv-opt (-O less redundancy elimination)--> SPIR-V (Vulkan: Linux, Android, Windows)
    SPIR-V --spirv-cross-----> MSL      (Metal: macOS, iOS)
    SPIR-V --spirv-cross-----> GLSL ES 3.00 (OpenGL ES 3.0: render/gpu_gles.*)

The outputs are committed, so normal builds (CI, Android Gradle) need no
shader tools. Only run this after editing a shader:

    brew install glslang spirv-tools spirv-cross        # or the Vulkan SDK
    python3 src/render/shaders/compile_shaders.py

An app that adds to the temporal upscaler's pass (docs/dev/RENDERING.md, "Temporal upscaling") has its
variants of temporal.frag made here too, into one header in its own namespace:

    python3 <engine>/src/render/shaders/compile_shaders.py --added FOLDER_OF_TEMPORAL_ADDED NAMESPACE HEADER

See docs/dev/RENDERING.md.
"""
import hashlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "generated"
# (name, source, preprocessor definitions, extra ones for the GLSL ES build): model_clip_vert is
# model.vert for the corners of the triangles GT3 clips at the guard band (render/guard_band.h);
# model_frag_plain is model.frag for most of a race's pixels (PipelineKey::plain), model_frag_filter
# the same with the GS's filter (PipelineKey::gs_filter), model_frag_resample the depth of field's
# pictures (PipelineKey::resample), model_frag_fx with its rare sampling (PipelineKey::fx); the
# _copy shaders draw the modelled rims' turned copies (DrawItem::spin_turn; OpenGL ES 3.0 has no
# sample masks); model_frag_half draws into half of each pixel's samples (DrawItem::half_samples, the ghost car).
SHADERS = [("model_vert", "model.vert", [], []), ("model_clip_vert", "model.vert", ["CLIPPED"], []),
           ("model_frag", "model.frag", [], []), ("model_frag_plain", "model.frag", ["PLAIN"], []),
           ("model_frag_filter", "model.frag", ["PLAIN", "GS_FILTER"], []),
           ("model_frag_resample", "model.frag", ["RESAMPLE"], []),
           ("model_frag_fx", "model.frag", ["FX"], []),
           ("model_vert_copy", "model.vert", ["SPIN_COPIES"], []),
           ("model_frag_copy", "model.frag", ["SPIN_COPIES", "FX"], ["NO_SAMPLE_MASK"]),
           ("model_frag_half", "model.frag", ["HALF_SAMPLES", "FX"], ["NO_SAMPLE_MASK"]),
           ("no_color_frag", "no_color.frag", [], []),
           ("present_vert", "present.vert", [], []), ("present_frag", "present.frag", [], []),
           ("gamma_vert", "gamma.vert", [], []), ("gamma_frag", "gamma.frag", [], [])]

# For Vulkan alone (SPIR-V, no MSL or GLSL ES; render/temporal.*): made for headsets, both eyes in one pass
# (MULTIVIEW), with looks OpenGL ES 3.0 does not have. `compile_shaders.py --vulkan` makes only these, without spirv-cross.
VULKAN_SHADERS = [("temporal_vert", "temporal.vert", []), ("temporal_vert_multiview", "temporal.vert", ["MULTIVIEW"]),
                  ("temporal_frag", "temporal.frag", []), ("temporal_frag_history", "temporal.frag", ["HISTORY_ALONE"]),
                  ("temporal_upscale_frag", "temporal.frag", ["UPSCALE"]),
                  ("temporal_upscale_frag_history", "temporal.frag", ["UPSCALE", "HISTORY_ALONE"]),
                  ("temporal_upscale_frag_corners", "temporal.frag", ["UPSCALE", "CORNERS"]),
                  ("temporal_upscale_frag_corners_history", "temporal.frag", ["UPSCALE", "CORNERS", "HISTORY_ALONE"]),
                  ("temporal_frag_still", "temporal.frag", ["STILL"]), ("temporal_frag_still_history", "temporal.frag", ["STILL", "HISTORY_ALONE"]),
                  ("temporal_upscale_frag_still", "temporal.frag", ["UPSCALE", "STILL"]),
                  ("temporal_upscale_frag_still_history", "temporal.frag", ["UPSCALE", "STILL", "HISTORY_ALONE"]),
                  ("temporal_upscale_frag_corners_still", "temporal.frag", ["UPSCALE", "CORNERS", "STILL"]),
                  ("temporal_upscale_frag_corners_still_history", "temporal.frag", ["UPSCALE", "CORNERS", "STILL", "HISTORY_ALONE"]),
                  ("temporal_motion_frag", "temporal_motion.frag", []), ("temporal_sharpen_frag", "temporal_sharpen.frag", []),
                  ("movers_frag", "movers.frag", []), ("occlusion_frag", "occlusion.frag", []), ("occlusion_blur_frag", "occlusion_blur.frag", []),
                  ("occlusion_frag_multiview", "occlusion.frag", ["MULTIVIEW"]), ("occlusion_blur_frag_multiview", "occlusion_blur.frag", ["MULTIVIEW"]),
                  ("lenses_vert", "lenses.vert", []), ("lenses_vert_multiview", "lenses.vert", ["MULTIVIEW"]),
                  ("temporal_parts_frag", "temporal_parts.frag", []), ("parts_vert", "parts.vert", []), ("parts_vert_multiview", "parts.vert", ["MULTIVIEW"])]


def run(*args):
    subprocess.run(args, check=True)


def c_bytes(data: bytes) -> str:
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    return "\n".join(lines)


def c_string(text: str) -> str:
    # Raw string literals have a length limit on MSVC (~16 KB per piece); split by line.
    out = []
    for line in text.splitlines():
        esc = line.replace("\\", "\\\\").replace('"', '\\"')
        out.append(f'    "{esc}\\n"')
    return "\n".join(out)


def gles(spv: str, vertex: bool):
    """GLSL ES 3.00 for OpenGL ES 3.0, plus the uniform block and sampler names in slot order.

    Vertex shaders flip y and remap z from [0, w] to [-w, w], so render targets keep SDL_GPU's
    layout (top row first) and depth range; gpu_gles.cpp flips the front face to match.
    """
    args = ["spirv-cross", spv, "--es", "--version", "300"]
    if vertex:
        args += ["--flip-vert-y", "--fixup-clipspace"]
    src = subprocess.run(args, check=True, capture_output=True, text=True).stdout
    src = src.replace("precision mediump float;", "precision highp float;")
    refl = json.loads(subprocess.run(["spirv-cross", spv, "--reflect"], check=True, capture_output=True,
                                     text=True).stdout)
    blocks = sorted(refl.get("ubos", []), key=lambda u: u["binding"])
    samplers = sorted(refl.get("textures", []), key=lambda t: t["binding"])
    block_names = ",".join(refl["types"][u["type"]]["name"] for u in blocks)
    sampler_names = ",".join(t["name"] for t in samplers)
    return src, block_names, sampler_names


# spirv-opt -O's passes (SPIRV-Tools 2025.1, `spirv-opt -O --print-all`), less
# --redundancy-elimination (its steps 22 and 41): the code it leaves, an Adreno 650 driver
# (Galaxy Tab S7, Vulkan) compiled wrong, the normals in model.frag off across whole triangles of
# a car (its reflection in patches; an Adreno 750 is fine). Found by running the first n passes.
# Keep the list: going back to -O brings the pass back. (SPIRV-Tools 2026.4's -O has
# --scalar-replacement=0, no size limit, in place of =100; the same code for these shaders.)
OPT_PASSES = [
    "--wrap-opkill", "--eliminate-dead-branches", "--merge-return", "--inline-entry-points-exhaustive",
    "--eliminate-dead-functions", "--eliminate-dead-code-aggressive", "--private-to-local",
    "--eliminate-local-single-block", "--eliminate-local-single-store", "--eliminate-dead-code-aggressive",
    "--scalar-replacement=100", "--convert-local-access-chains", "--eliminate-local-single-block",
    "--eliminate-local-single-store", "--eliminate-dead-code-aggressive", "--ssa-rewrite",
    "--eliminate-dead-code-aggressive", "--ccp", "--eliminate-dead-code-aggressive", "--loop-unroll",
    "--eliminate-dead-branches", "--combine-access-chains", "--simplify-instructions",
    "--scalar-replacement=100", "--convert-local-access-chains", "--eliminate-local-single-block",
    "--eliminate-local-single-store", "--eliminate-dead-code-aggressive", "--ssa-rewrite",
    "--eliminate-dead-code-aggressive", "--vector-dce", "--eliminate-dead-inserts", "--eliminate-dead-branches",
    "--simplify-instructions", "--if-conversion", "--copy-propagate-arrays", "--reduce-load-size",
    "--eliminate-dead-code-aggressive", "--merge-blocks", "--eliminate-dead-branches", "--merge-blocks",
    "--simplify-instructions",
]


def vulkan_spirv(tmp, name, src, defines, include=None) -> bytes:
    spv = os.path.join(tmp, name + ".spv")
    run("glslangValidator", "-V", "--quiet", "--target-env", "vulkan1.1", *([f"-I{include}"] if include else []),
        *[f"-D{d}" for d in defines], str(HERE / src), "-o", spv)
    run("spirv-opt", *OPT_PASSES, spv, "-o", spv + ".opt")
    return pathlib.Path(spv + ".opt").read_bytes()


def temporal_sources() -> str:
    """Tells an app's variants of temporal.frag from ones made of an older one."""
    return hashlib.sha256(b"".join((HERE / f).read_bytes() for f in ("temporal.frag", "movers.glsl"))).hexdigest()


# As Temporal::set_added takes them: where nothing moves by itself, and where something does; as large as drawn, enlarged, enlarged of nine samples.
ADDED_SHADERS = [[["STILL"], ["UPSCALE", "STILL"], ["UPSCALE", "CORNERS", "STILL"]], [[], ["UPSCALE"], ["UPSCALE", "CORNERS"]]]


def added(folder: str, namespace: str, header: str):
    arrays, table = [], []
    with tempfile.TemporaryDirectory() as tmp:
        for ways in ADDED_SHADERS:
            names = []
            for defines in ways:
                name = "_".join(["temporal_added", *[d.lower() for d in defines]])
                code = vulkan_spirv(tmp, name, "temporal.frag", ["ADDED", *defines], pathlib.Path(folder).resolve())
                arrays.append(f"alignas(4) inline constexpr unsigned char {name}_spv[] = {{\n{c_bytes(code)}\n}};\n")
                names.append(f'{{{name}_spv, sizeof {name}_spv, "", "", "", ""}}')
            table.append("{" + ", ".join(names) + "}")
    pathlib.Path(header).write_text(f"""// Generated by the engine's compile_shaders.py --added from temporal.frag and an app's temporal_added.glsl. Do not edit.
#pragma once

#include "render/gpu_context.h"
#include "render/shaders/generated/temporal_sources.h"

#include <string_view>

namespace {namespace} {{

static_assert(std::string_view(::gt3r::render::shaders::temporal_sources) == "{temporal_sources()}",
              "the engine's temporal.frag is another than these were made of: run its compile_shaders.py --added again");

""" + "\n".join(arrays) + f"""
inline constexpr ::gt3r::render::ShaderCode temporal_added[2][3] = {{{", ".join(table)}}}; // Temporal::set_added's

}} // namespace {namespace}
""")


def vulkan_only():
    (OUT / "temporal_sources.h").write_text(f"""// Generated by src/render/shaders/compile_shaders.py. Do not edit.
#pragma once

namespace gt3r::render::shaders {{

inline constexpr char temporal_sources[] = "{temporal_sources()}"; // of temporal.frag and what it includes

}} // namespace gt3r::render::shaders
""")
    added(HERE.parents[2] / "tests" / "shaders", "added_test", HERE.parents[2] / "tests" / "shaders" / "temporal_added.h")
    with tempfile.TemporaryDirectory() as tmp:
        for name, src, defines in VULKAN_SHADERS:
            code = vulkan_spirv(tmp, name, src, defines)
            built = src + (" with " + ", ".join(defines) if defines else "")
            (OUT / f"{name}.h").write_text(f"""// Generated by src/render/shaders/compile_shaders.py from {built}. Do not edit.
#pragma once

namespace gt3r::render::shaders {{

alignas(4) inline constexpr unsigned char {name}_spv[] = {{
{c_bytes(code)}
}};

}} // namespace gt3r::render::shaders
""")


def main():
    if sys.argv[1:2] == ["--added"]:
        return added(*sys.argv[2:])
    OUT.mkdir(exist_ok=True)
    vulkan_only()
    if "--vulkan" in sys.argv[1:]:
        return
    with tempfile.TemporaryDirectory() as tmp:
        for name, src, defines, es_defines in SHADERS:
            spv = os.path.join(tmp, name + ".spv")
            flags = [f"-D{d}" for d in defines]
            run("glslangValidator", "-V", "--quiet", *flags, str(HERE / src), "-o", spv)
            msl = subprocess.run(["spirv-cross", spv, "--msl", "--msl-version", "20000", "--msl-decoration-binding"],
                                 check=True, capture_output=True, text=True).stdout
            # (Phone drivers do not make up for an unoptimised module: 28 -> 22 ms a frame on an
            # Adreno 619. The MSL and GLSL ES come from the plain module, as readable as before.)
            opt = spv + ".opt"
            run("spirv-opt", *OPT_PASSES, spv, "-o", opt)
            spirv = pathlib.Path(opt).read_bytes()
            es_spv = spv
            if es_defines:
                es_spv = os.path.join(tmp, name + "_es.spv")
                run("glslangValidator", "-V", "--quiet", *flags, *[f"-D{d}" for d in es_defines], str(HERE / src),
                    "-o", es_spv)
            # (By the source's stage: names like model_vert_copy do not end in _vert.)
            es, es_blocks, es_samplers = gles(es_spv, src.endswith(".vert"))
            built = src + (" with " + ", ".join(defines) if defines else "")
            header = f"""// Generated by src/render/shaders/compile_shaders.py from {built}. Do not edit.
#pragma once

#include <cstddef>

namespace gt3r::render::shaders {{

alignas(4) inline constexpr unsigned char {name}_spv[] = {{
{c_bytes(spirv)}
}};

// MSL entry point is "main0" (spirv-cross renames main).
inline constexpr char {name}_msl[] =
{c_string(msl)};

// GLSL ES 3.00 (OpenGL ES 3.0: render/gpu_gles.*), with its uniform block and sampler names in slot order.
inline constexpr char {name}_gles[] =
{c_string(es)};
inline constexpr char {name}_gles_blocks[] = "{es_blocks}";
inline constexpr char {name}_gles_samplers[] = "{es_samplers}";

}} // namespace gt3r::render::shaders
"""
            (OUT / f"{name}.h").write_text(header)
            print(f"{name}: {len(spirv)} bytes SPIR-V, {len(msl)} bytes MSL, {len(es)} bytes GLSL ES")


if __name__ == "__main__":
    sys.exit(main())
