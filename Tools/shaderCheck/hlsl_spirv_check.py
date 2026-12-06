#!/usr/bin/env python3
"""Compile Torque3D's hand-written HLSL shaders with DXC, offline.

Milestone M0 of the Vulkan backend: every HLSL entry shader must compile to
SPIR-V (and to DXIL) with the same flags the Vulkan backend will use, so DXC
strictness problems are found and fixed before any backend code exists.

Entry shaders and their stage come from the ShaderData blocks in the
template's .tscript files (DXVertexShaderFile / DXPixelShaderFile /
DXGeometryShaderFile). With --all, shader files with a main() that no
ShaderData names are compiled too, with the stage guessed from the V/P
filename suffix; those are often unused leftovers.

Includes resolve the way GFXD3D11Shader's include handler does: first
relative to the including file, then relative to the game root.

The engine normally generates "shadergen:/autogenConditioners.h" at run time;
this script writes an equivalent stub into a temporary include directory.

Usage:
  hlsl_spirv_check.py [--dxc PATH] [--target spirv|dxil|both] [--all] [--verbose]

Exit status is 0 only if every shader compiles for every requested target.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SHADER_ROOT = REPO / "Templates" / "BaseGame" / "game"

PROFILES = {"vs": "vs_6_0", "ps": "ps_6_0", "gs": "gs_6_0"}

# Binding model from the design doc: per-stage constant buffer bases,
# textures t# -> binding #, samplers s# -> binding 16+#, all in set 0/1.
CBUFFER_BASE = {"vs": 0, "ps": 16, "gs": 32}

# Stub for the header the engine generates at run time
# (RenderDeferredMgr / AdvancedLightBufferConditioner). The signatures match
# what the HLSL generator emits for D3D11 and Vulkan.
AUTOGEN_CONDITIONERS = """\
#ifndef _AUTOGEN_CONDITIONERS_STUB_
#define _AUTOGEN_CONDITIONERS_STUB_
inline float4 deferredUncondition(SamplerState deferredSamplerVar, Texture2D deferredTexVar, float2 screenUVVar)
{
   float4 bufferSample = deferredTexVar.SampleLevel(deferredSamplerVar, screenUVVar, 0);
   return float4(normalize(bufferSample.xyz), bufferSample.w);
}
inline float4 deferredCondition(in float4 unconditionedOutput)
{
   return unconditionedOutput;
}
inline float4 lightinfoCondition(in float3 lightColor, in float NL_att, in float specular, in float4 bufferSample)
{
   return float4(lightColor, specular);
}
inline float4 lightinfoCondition(in float3 lightColor, in float NL_att, in float specular, in float spare)
{
   return float4(lightColor, specular);
}
#endif
"""

STAGE_KEYS = {  # lower case: TorqueScript field names are case-insensitive
    "dxvertexshaderfile": "vs",
    "dxpixelshaderfile": "ps",
    "dxgeometryshaderfile": "gs",
}

# Macros the engine sets from C++ rather than in a ShaderData block.
# Values are representative; any valid value exercises the same code.
RUNTIME_MACROS = {
    # RenderProbeMgr::_setupStaticParameters (renderProbeMgr.cpp)
    "reflectionprobearrayp.hlsl": ("TOTAL_PROBES=8", "MAX_LOWLOD_PROBES=4"),
}

# Shaders that are expected to fail, with the reason. They are reported as
# XFAIL and don't fail the run; one that starts compiling is reported as
# XPASS (and fails the run) so it gets taken off this list.
KNOWN_FAILURES = {
    # MLAAFx is disabled by default and written for pixVersion 3.0 (SM3
    # sampler2D/tex2D, Xbox 360 asm). FXAA and SMAA cover the same job.
    "core/postFX/scripts/MLAA/blendWeightCalculationP.hlsl": "SM3-only MLAA",
    "core/postFX/scripts/MLAA/edgeDetectionP.hlsl": "SM3-only MLAA",
    "core/postFX/scripts/MLAA/neighborhoodBlendingP.hlsl": "SM3-only MLAA",
}


def find_jobs(include_unreferenced):
    """Return a sorted list of (Path, stage, defines) compile jobs.

    One job per distinct (file, stage, defines) found in ShaderData blocks.
    """
    by_name = {}
    for p in SHADER_ROOT.rglob("*.hlsl"):
        by_name.setdefault(p.name.lower(), []).append(p)

    jobs = set()
    block_re = re.compile(r"ShaderData\s*\([^)]*\)\s*\{(.*?)\};", re.S | re.I)
    file_re = re.compile(r"(DX(?:Vertex|Pixel|Geometry)ShaderFile)\s*=\s*([^;]*);", re.I)
    defines_re = re.compile(r"\bdefines\s*=\s*\"([^\"]*)\"\s*;", re.I)
    for script in SHADER_ROOT.rglob("*.tscript"):
        text = script.read_text(errors="replace")
        for block in block_re.findall(text):
            m = defines_re.search(block)
            defines = tuple(d.strip() for d in m.group(1).split(";")
                            if d.strip()) if m else ()
            for key, value in file_re.findall(block):
                f = re.search(r"([\w.\-]+\.hlsl)", value)
                if not f:
                    continue
                for p in by_name.get(f.group(1).lower(), []):
                    jobs.add((p, STAGE_KEYS[key.lower()], defines))

    if include_unreferenced:
        seen = {j[0] for j in jobs}
        main_re = re.compile(r"\bmain\s*\(")
        for p in SHADER_ROOT.rglob("*.hlsl"):
            if p in seen or not main_re.search(p.read_text(errors="replace")):
                continue  # already covered, or an include file
            stem = p.stem
            stage = "vs" if stem.endswith("V") else "gs" if stem.endswith("G") else "ps"
            jobs.add((p, stage, ()))

    return sorted(jobs)


def dxc_args(dxc, path, stage, target, include_dir, defines=()):
    args = [
        dxc, str(path),
        "-T", PROFILES[stage], "-E", "main",
        "-HV", "2018",
        "-D", "TORQUE_SM=50",
        "-I", str(include_dir),
        "-I", str(SHADER_ROOT),
        "-Fo", os.devnull,
    ]
    for d in defines + RUNTIME_MACROS.get(path.name.lower(), ()):
        args += ["-D", d]
    if target == "spirv":
        b = CBUFFER_BASE[stage]
        args += [
            "-spirv", "-fspv-target-env=vulkan1.3",
            "-fvk-use-dx-layout",
            "-D", "TORQUE_VULKAN",
            "-fvk-b-shift", str(b), "0",
            "-fvk-t-shift", "0", "1",
            "-fvk-s-shift", "16", "1",
            "-fvk-bind-globals", str(b), "0",
        ]
    return args


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dxc", default=shutil.which("dxc") or "dxc")
    ap.add_argument("--target", choices=["spirv", "dxil", "both"], default="both")
    ap.add_argument("--all", action="store_true",
                    help="also compile shaders no ShaderData references")
    ap.add_argument("--verbose", action="store_true")
    opts = ap.parse_args()

    targets = ["spirv", "dxil"] if opts.target == "both" else [opts.target]
    jobs = find_jobs(opts.all)

    with tempfile.TemporaryDirectory() as tmp:
        # DXC resolves "shadergen:/x.h" against -I directories literally.
        stub_dir = Path(tmp) / "shadergen:"
        stub_dir.mkdir()
        (stub_dir / "autogenConditioners.h").write_text(AUTOGEN_CONDITIONERS)

        failures = []
        xfail = []
        xpass = []
        total = 0
        for path, stage, defines in jobs:
            for target in targets:
                total += 1
                proc = subprocess.run(
                    dxc_args(opts.dxc, path, stage, target, tmp, defines),
                    capture_output=True, text=True)
                rel = path.relative_to(REPO)
                label = f"{rel}" + (f" ({';'.join(defines)})" if defines else "")
                known = KNOWN_FAILURES.get(path.relative_to(SHADER_ROOT).as_posix())
                if known:
                    if proc.returncode != 0:
                        xfail.append(label)
                        print(f"XFAIL {target:5} {stage} {label}: {known}")
                    else:
                        xpass.append(label)
                        print(f"XPASS {target:5} {stage} {label}: remove it from KNOWN_FAILURES")
                elif proc.returncode != 0:
                    # A negative code means DXC itself crashed (signal).
                    err = proc.stderr.strip() or f"dxc exited with {proc.returncode}"
                    failures.append((label, stage, target, err))
                    print(f"FAIL {target:5} {stage} {label}")
                elif opts.verbose:
                    print(f"ok   {target:5} {stage} {label}")

    for rel, stage, target, err in failures:
        print(f"\n=== {rel} [{stage}, {target}] ===\n{err}")
    print(f"\n{total - len(failures) - len(xfail) - len(xpass)}/{total} compiles succeeded "
          f"({len({j[0] for j in jobs})} entry shaders); "
          f"{len(failures)} failed, {len(xfail)} expected failures, "
          f"{len(xpass)} unexpected passes.")
    return 1 if failures or xpass else 0


if __name__ == "__main__":
    sys.exit(main())
