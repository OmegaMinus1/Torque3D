# A world-space radiance cache for the path tracer: work-list

Goal: `$RTPathTrace::cache = "hash"`. Paths past their first bounce end in a hash-grid radiance cache, the way NVIDIA's SHaRC works, built here from the published technique. It sits next to today's `cacheBounce` (which ends paths in the RTGI probe volume) on Vulkan, D3D12 and Metal.

**Status 2026-12-18:** All six phases are done. Phase 0 (buffer atomics) and Phase 1 (the cache core) pass their self-tests on Vulkan (RTX 5060) and Metal (Apple M5). Phases 2 to 5 (the update pass, paths ending in the cache, stills without it, settings and debug views) run on Vulkan (0 validation errors) and Metal. Phase 6 measured both (below). Everything compiles for D3D12, which hasn't run (it waits for the Windows session), and the 2080 Ti isn't installed yet.

## Licence: clean room, nothing from NVIDIA's code

SHaRC (NVIDIAGameWorks/Spatial-Hash-Radiance-Cache) and RTXGI are under the NVIDIA RTX SDKs licence:
* **§1c:** you may distribute it only "in object code format" inside an application.
* **§4e:** you may not use it in a way that makes it subject to an open-source licence, including distributing it as source or for free.

This fork is MIT and ships its HLSL as source, so none of SHaRC's code may be copied or vendored. This cache is written from the published idea: jittered spatial hashing, and a radiance cache in a hash grid whose cells grow with log distance. Only NVIDIA's integration guide (`Docs/SharcGuide.md`) was read, never `SharcCommon.h` / `HashGridCommon.h`. Keep it that way. Whether the technique is covered by a patent hasn't been checked.

## Where it hooks in

* `rtPathTraceC.hlsl`, at about line 1714: the `cacheBounce` branch. Past that bounce, a path's diffuse lobe takes its light from `giSampleVolume`. The hash cache is a second source at the same place, and the megakernel and the split passes (`smSplit`) both run that code.
* `p.coneStart` / `p.spread`: the ray cone, used to decide when a path may end in the cache.
* Measured for `cacheBounce` (`5d17c015d`, Outpost, quarter resolution): 68.5 → 65.8 ms a sample, 8-sample noise 9.63 → 9.35. Outdoors there's little left past the first bounce. Interiors lit through openings are the case that matters, and they haven't been tested. **We need an interior test scene.**

## Phase 0: buffer atomics (done, not yet run)

- [x] `RT/rtAtomics.hlsl`: `rtAtomicAdd`, `rtAtomicMax`, `rtAtomicCompareExchange` and `rtAtomicExchange`, all 32-bit, on an address from `GFXStorageBuffer::getAddress()`.
  * **Vulkan, Metal:** `InterlockedX(vk::BufferPointer<RTAtomicWord_>(a).Get().v, ...)`. DXC 1.10 emits `OpAtomic*` on a PhysicalStorageBuffer pointer at `-HV 2018`. The one-word struct is needed for Metal: on a bare `vk::BufferPointer<uint>`, SPIRV-Cross emits `&(reinterpret_cast<device uint*>(a))`, which Metal rejects ("cannot take the address of an rvalue"). On a member, `&(...)->v` is valid.
  * **D3D12:** `ResourceDescriptorHeap[torqueRawView(a) + 1]` as a `RWByteAddressBuffer`, then `Interlocked*` at `uint(a)`. This is the loads' address scheme (`dxilPrelude` in `gfxVulkanShaderCompiler.cpp`), and the rewriter didn't need to change.
  * **Only on `createStorageBuffer` memory.** `allocFrameStorage` memory is upload memory on D3D12, with no UAV.
- [x] Compile-checked on 2026-12-18:
  * SPIR-V passes `spirv-val --target-env vulkan1.3`.
  * DXIL compiles (cs_6_6, with the prelude emulated).
  * MSL from the Mac's SPIRV-Cross compiles with `newLibraryWithSource` (Metal 3.0), the engine's own path.
  * This covers `rtAtomics.hlsl` mixed with `vk::RawBufferLoad`, and both stages of the self-test.
- [x] `rtAtomicsSelfTest(threads = 4096)` (`scene/rtAtomicsTest.cpp`, `RT/rtAtomicsTestC.hlsl`, `RT/RTAtomicsTest.tscript`):
  * Every thread hits the same words with add, max, compare-exchange and exchange, plus an add at an offset word.
  * A second pass copies the words into an RGBA8 texture, which is read back and checked.
  * It prints each word and what it should hold.
- [x] **Vulkan, RTX 5060** (driver 620.73.04), 2026-12-18: passed with 1, 777, 4096 and 65536 threads (word 5 at 65536: 2147450880), 0 validation errors. `dxilCheckShaders()` on the same run: 0 of 18 stages failed.
- [x] **D3D12 compile through the real rewriter** (`dxilCompileFile` in a `-dedicated` run, with `TORQUE_SM=50 TORQUE_D3D12=1` and the bindless bases): both stages compile, 2472 and 2276 bytes of DXIL. Without `TORQUE_D3D12=1`, `dxilCompileFile` compiles the Vulkan branch and fails on `vk::BufferPointer`, which is expected.
- [ ] Run it on the 2080 Ti, on D3D12 (Windows) and on Metal (M5). These need GPU runs, so ask first.

## Phase 1: cache core (passes on Vulkan)

- [x] `RT/rtHashCache.hlsl`:
  * **Cells:** cubes `cacheScale` metres a side near the camera (0.25 m), doubling with distance so they stay about `cacheAngle` of it (1%), over 16 levels. Each is split into six faces by the axis and sign the normal leans along most.
  * **Key:** a 32-bit hash of level, face and integer coordinates; 0 means an empty slot. A second hash picks the first of 8 slots to probe.
  * **`hcClaim`:** looks for the key in all 8 slots first (one before it may have been emptied since), then takes an empty one with `rtAtomicCompareExchange`.
  * **`hcAdd`:** fixed point at 1024 to a unit, stochastic rounding (unbiased), a light clamp of 256 a channel, and four `rtAtomicAdd`s.
  * **`hcGet` / `hcGetJittered`:** jitter within the surface's plane, up to half a cell, so cell boundaries blend instead of showing as blocks.
  * **Buffer:** keys (4 B), accum (16 B) and resolved (16 B, with the average as floats plus 16 bits of samples and 16 bits of frames since the last sample). 36 B a slot.
- [x] `RT/rtHashCacheC.hlsl`: clear and resolve. Each runs 65,536 threads striding over the slots. Resolve folds accum into the average, weighted by samples and capped at `cacheSamples`; empties a slot after `cacheStale` frames without samples; and zeroes accum.
- [x] `scene/rtHashCache.{h,cpp}` (`RTHashCache`): the buffer, `prepare()` (recreates and clears when the size changes), `clear()`, `resolve()` and `setConsts(shader, consts, camera)`.
  * Settings: `$RTPathTrace::cacheSize` (log2, 20), `cacheScale` (0.25), `cacheAngle` (0.01), `cacheSamples` (1024), `cacheStale` (64).
  * This replaces the earlier plan's `cacheFrames`. The cap counts samples, so a cell's history doesn't depend on how many samples a frame brings.
- [x] `rtHashCacheSelfTest()` (`scene/rtHashCacheTest.cpp`, `RT/rtHashCacheTestC.hlsl`, `RT/RTHashCache.tscript`), on a cache of its own (4096 slots, cap 100, stale 4) with 300 points 40 m apart, up to about 520 m out (cells 0.25–8 m):
  * one frame
  * two frames blended and capped (128 → 100)
  * kept for 4 frames without samples, emptied on the 5th
  * slots taken again after emptying
  * cleared
  * 16 slots for 300 cells: at most 16 found, none mixed up

  The opposite face must never be found.
- [x] Compile-checked on 2026-12-18:
  * SPIR-V passes `spirv-val`.
  * DXIL compiles through the real rewriter (`dxilCompileFile`, `-dedicated`).
  * MSL compiles with `newLibraryWithSource` on the M5, once the engine's own `as_type<device T*>` → `reinterpret_cast` fix is applied (`gfxMetalShader.mm`).
- [x] **Vulkan, RTX 5060**, 2026-12-18: `rtHashCacheSelfTest()` passed every step, 0 validation errors, and `dxilCheckShaders()` reported 0 of 23 stages failed. In the 16-slot step, all 16 slots were taken and all 16 cells came back right.
- [ ] Run it on the 2080 Ti, D3D12 and Metal (ask first).
- [ ] No occupancy stats yet: there's no buffer readback. Add a counter for Phase 5's debug view.

## Phase 2: update pass (runs on Vulkan)

- [x] **What it adds.** When a path leaves a surface on its diffuse lobe (not water, hair, or a leaf's light from behind), the light that came back along that ray is one cosine-weighted sample of the light reaching the surface: `(the path's light at its end − its light before the ray) ÷ its throughput along the ray`. Every later light is scaled by that throughput, so dividing it back out gives the incoming radiance.
  * The cell's average is then E/π, the same quantity `giSampleVolume` gives `cacheBounce` (it multiplies by the hit's own diffuse albedo). So the cache keeps texture detail, and the query is a drop-in for the volume.
  * This needs no change to how paths add up light. A surface whose throughput is under 1e-4 in a channel is skipped, because it can't be divided back out.
  * Up to 8 surfaces a path, Ng facing the ray as the face.
- [x] **The kernel:** `rtPathTraceC.hlsl` with `PT_CACHE_UPDATE` (`RTPathTraceCacheUpdateShader`).
  * One pixel of each `cacheStride`² block (4 → 1 in 16), a different one each frame, one path each, traced to its end.
  * Its own sample indices (0x10000000 + frame).
  * Static globals inside `ptBounceBody` record the surface, only in this variant.
- [x] **The trace is unchanged:** without `PT_CACHE_UPDATE`, the single kernel and all four split stages compile to byte-identical SPIR-V (checked against `HEAD`).
- [x] **`RTPathTrace`:**
  * `$RTPathTrace::cache` (`"off"` / `"hash"`) and `cacheStride`.
  * With `"hash"`, each traced frame runs the update pass, then `RTHashCache::resolve()`, before the trace (GPU timers `RTPathTrace/CacheUpdate` and `CacheResolve`).
  * Not with `debug` views. The cache is freed on device destroy.
- [x] **`getPathTraceCacheStats()`:** "cells samples fresh slots updates", read back through a count pass (`RTHashCache::getStats`, `HC_STAGE` 3/4).
- [x] **Compile-checked on 2026-12-18:**
  * SPIR-V passes `spirv-val`.
  * DXIL compiles through the real rewriter (the update kernel is 257 KB of DXIL).
  * MSL compiles with `newLibraryWithSource` on the M5, translated with set 2 as a device argument buffer (the bindless tables), as the engine does. The unchanged trace compiles the same way.
- [x] **GPU run, 2026-12-18:** RTX 5060, Vulkan with validation, Pacific at 1600×900 from rtcompare's frozen view, the default settings (2^20 slots, 36 MB).
  * Validation: 0 errors over 4366 frames.
  * Cells in use, then samples in their averages:

    | When | Cells | Samples |
    |---|---|---|
    | 1 s after the cache went on | 19.6 k | 94 k |
    | 5 s | 78.2 k | 3.7 M |
    | 15 s | 78.3 k | 9.4 M |

  * At 15 s that is 7.5% of the slots and about 120 samples a cell, still climbing toward the 1024 cap.
  * About 12.9 k cells got samples each frame.
  * Turning the camera 1.5 rad: 33.9 k cells after 8 s. The old view's cells were evicted as stale after 64 frames.
  * GPU time at stride 4:
    - update 0.85 ms, resolve 0.02 ms;
    - the trace itself the same either way (the `RTPathTrace/Trace` timer then wrapped the update: its 10.6 → 11.5 was the update's 0.85 ms; Phase 3 times them apart).
  * At stride 1 (every pixel): update 8.0 ms, 85.5 k cells. Stride 4 is the right default.
  * The picture is unchanged, as expected, since nothing reads the cache yet. Shots 15 s apart differed only by accumulation noise (1.7/255 on average).
- [ ] Not yet run on the 2080 Ti, D3D12 or Metal.

## Phase 3: query (runs on Vulkan)

- [x] **Where a path ends in it:** in `ptBounceBody`, beside the GI volume's `cacheBounce` read and the same way.
  * Past the first hit (bounce ≥ 1), not under water, not hair, and only where the hit's cone (`hit.coneWidth`) is at least `cacheFootprint` cells wide (2 by default). Nearer hits trace on: corners and contact, where a cell's light would leak.
  * The cell must hold `cacheMinSamples` (8 by default); till then the path traces on.
  * Read at a point jittered within the surface's plane by up to half a cell (`hcGetJittered`, random dimensions 5-7 of the bounce), so cells blend instead of showing as blocks.
  * The light: the cell's average (the light reaching the surface) times the surface's own diffuse colour, AO and (1 − F0), as `cacheBounce` does; a leaf adds `foliage` × its back face's cell. Then only the glossy lobe goes on (`cached`).
- [x] **Settings:** `$RTPathTrace::cache "hash"` now also ends paths in it. New: `cacheFootprint`, `cacheMinSamples`. Both, and the cache on or off, are in the settings signature, so changing them starts the average over.
  * `cache` stays `off | hash`: `cacheBounce` keeps its own setting rather than becoming `cache "volume"` (no reason to break existing prefs).
- [x] **The update paths don't read it** (`$ptCache` 0 on that pass): what the cache learns comes from paths traced to their end.
- [x] **The cache's passes are timed apart from the trace:** `RTPathTrace/Trace` now starts after `CacheUpdate` and `CacheResolve`.
- [x] **Off is unchanged:** an 8-sample shot with `HEAD`'s shader and one with this one differ in 531 of 1.44 M pixels; two runs of the same shader differ in 514 (the trace isn't bit-for-bit repeatable at a few thin edges). Compiles everywhere: all ten path tracer and cache variants pass `spirv-val`, compile to DXIL through the real rewriter, and compile as MSL on the M5.
- [x] **GPU run, 2026-12-18:** RTX 5060, Vulkan with validation, Pacific at 1600×900, rtcompare's frozen view, the GPU to itself. 0 validation errors over 3768 frames.

  | Shot | RMSE against 256 samples without the cache | Bias |
  |---|---|---|
  | 8 samples, cache off | 5.707 | +0.007 |
  | 8 samples, cache on | 5.706 | +0.001 |
  | 256 samples, cache on | 0.278 | −0.006 |

  * Trace 10.59 ms a frame off, 10.55 on (plus the update's 0.86 and resolve's 0.02).
  * **On Pacific it does nothing, as expected:** open sand under the sky, where bounces off the ground mostly reach the sky, and what they hit (palms, dunes) is mostly too near for the footprint. With `cacheFootprint` 0 (every hit past the first ends in it) the 8-sample shot changes by 0.15/255 on average and its mean stays put, so the read works and adds no visible bias. Phase 6 measures where it should matter: Outpost and an interior.

## Phase 4: unbiased stills (runs on Vulkan)

A cache adds bias that accumulation never removes, and the path tracer converges toward `maxSamples`. So the cache serves only a view that moves or is gathering its first samples.

- [x] **`$RTPathTrace::cacheStill`** (8 frames, the same as `stillFrames`): once the view has held still that long, the average starts over without the cache (`lastReset` 4 in `getPathTraceStats()`).
  * While the view stays still, the update and resolve passes pause too: the cache holds, frozen (no cell goes stale), ready for when the view moves.
  * Anything that changes brings it back: the camera moving (reprojected), the settings or lights changing, things in the scene moving, or `cacheStill` set to 0. A reset (`resetPathTrace()`) on a still view stays without it.
  * 0 keeps the cache on a still view: it settles sooner but never exactly.
- [x] **GPU run, 2026-12-18:** RTX 5060, Vulkan with validation, Pacific, frozen view. 0 validation errors.
  * After 8 still frames: `lastReset` 4, the update count stopped at 8 and stayed there.
  * The still view's 256-sample shot with the cache on against the reference without it: RMSE 0.007, bias 0.000 (the same picture).
  * Turning the camera 0.02 rad: 8 more updates, then still again and dropped again.
  * `cacheStill` 0 on a still view: the updates went on (8 → 122 → 271).

## Phase 5: settings and debug (runs on Vulkan)

- [x] **Settings**, all `$RTPathTrace::`, each documented in the engine:

  | Setting | Default | What |
  |---|---|---|
  | `cache` | `"off"` | `"hash"` runs the cache |
  | `cacheSize` | 20 | slots, as a power of two (2^20: 36 MB) |
  | `cacheScale` | 0.25 | the smallest cell's side, metres |
  | `cacheAngle` | 0.01 | a cell's side as a share of its distance |
  | `cacheSamples` | 1024 | the most samples an average holds |
  | `cacheStale` | 64 | frames without samples before a cell empties |
  | `cacheStride` | 4 | the update pass traces one pixel in stride² |
  | `cacheFootprint` | 2 | cells a path's cone covers before it ends in the cache |
  | `cacheMinSamples` | 8 | samples a cell holds before paths end in it |
  | `cacheStill` | 8 | still frames before the average drops the cache (0 never) |

  `cacheFrames` in the first plan became `cacheSamples` (an average capped by samples, not frames).
- [x] **Debug views:** path tracer `$RTPathTrace::debug` 11-13 rather than an `RTDebugPostFX` mode (the cache lives in the path tracer, and its debug modes already show the first hit). The cache keeps updating under them.
  * 11: each cell a colour (its key's hash).
  * 12: the light a path would take from the cell: the surface's diffuse colour lit by it; black where it has no samples.
  * 13: samples a cell holds: dark red under `cacheMinSamples`, then blue through green to red at `cacheSamples`.
  * The denoiser takes the first hit's colour out and puts it back, so textures show through 11 and 13.
  * Debug 9 and 10 (timing) still pick the bench kernel; 11 and up no longer do.
- [x] **`getPathTraceCacheStats()`** (Phase 2) gives cells, samples, fresh cells, slots and updates.
- [x] **GPU run, 2026-12-18:** RTX 5060, Vulkan with validation, Pacific. 0 validation errors.
  * 11 shows cells growing with distance: small squares at the feet, larger ones away.
  * 12 is the picture without the sun's direct light, as it should be (the cache holds the sky and bounces).
  * 13: nearby cells at the 1024 cap, far ones lower.
  * Compiles everywhere: all ten variants for SPIR-V, DXIL and MSL.

## Phase 6: measuring

Every run: 1600×900 at quarter resolution (as `5d17c015d` measured), pixel rotation off, `cacheStill` 0 (the cache itself measured, not its still-view fallback), bloom and lens dirt off, the camera and time frozen, the GPU to itself. Noise and bias are on the final (denoised, tone-mapped) picture, 0-255, against a 1000-sample reference without the cache; a 200-sample reference differs from that one by RMSE 1.8 (the room) and 2.6 (Outpost), the floor under these numbers.

**The interior:** a closed 8×8×4 m room built at run time from `Prototyping:CubePrimitive_shape` boxes in `Empty_Terrain`. Its one opening is a 3.6×2.4 m window in the wall facing the sun (azimuth 84°, elevation 54°); the camera stands in the far corner. (That cube's mesh spans y 0 to 1 and z ±0.5, though its box says y ±0.5 and z 0 to 1; scripts placing it must allow for that.)

### Vulkan, RTX 5060 (2026-12-18), 0 validation errors

| Scene | Trace ms/frame, off → on | Cache passes | 8-sample RMSE, off → on | Bias at 1000 samples | Cells |
|---|---|---|---|---|---|
| Room, defaults | 0.91 → 0.74 | 0.12 | 9.46 → 8.10 (−14%) | +2.39 (+1.5%) | 11 k |
| Room, `cacheFootprint` 1 | 0.91 → 0.72 | 0.12 | 9.46 → 7.77 (−18%) | +1.97 at 200 | 11 k |
| Room, 24 bounces | → 1.06 | 0.29 | 6.40 → 5.01 (−22%) | +0.44 (+0.2%) | |
| Outpost, spawn view | 2.18 → 2.22 | 0.55 | 7.85 → 7.79 | −0.07 | 53 k |
| Pacific, full res (Phase 3) | 10.59 → 10.55 | 0.88 | 5.71 → 5.71 | −0.01 at 256 | 78 k |

* **Interiors gain, outdoors don't.** In the room the trace is 19% faster (5% after the cache's own passes) and the 8-sample picture 14-22% less noisy. Outdoors, paths are short already: little to save, and the update pass is a net cost of 0.5-0.9 ms.
* **The room's +1.5% is the bounce limit, not a leak.** With the default 4 diffuse bounces, a path that reads the cache at its second bounce gets a cell filled by update paths recorded from their first, so it carries bounces the limit would cut. With 24 bounces for both, the room is 26% brighter (the limit was losing a fifth of its light) and the cache is within 0.2% of the reference. The rest is the cells blurring the darkening along the corners, where walls meet.
* **The clamp isn't it:** `$RTPathTrace::clamp` 0 left the gap where it was.
* **`cacheFootprint` 1** traded a little bias (less tracing near corners) for 4% less noise in the room; 2 stays the default.
* **Compared with `cacheBounce` (`5d17c015d`):** those numbers (68.5 ms a sample) came from other hardware, before the 5060 arrived, and an unknown view, so not directly comparable. The pattern matches: the GI volume too saved little outdoors (−4% time, −3% noise).
* **Follow-up to consider, not done:** 4 diffuse bounces lose a fifth of a closed room's light. The cache with `cacheStill` puts it back while moving, then the still view converges to the darker truncated picture, so a closed room steps darker when the camera stops. Raising `diffuseBounces` (it costs little indoors with the cache) or keeping the cache's extra bounces for stills are options.

### Metal, Apple M5 (2026-12-18)

The cache's self-test failed on Metal at first: every cell held light 0. The resolve pass read a cell's sums with plain loads and then stored zeros over them; SPIRV-Cross's Metal output reads a load from a buffer address where the value is used, which was after the store. It now takes and empties each word with one atomic exchange (`rtHashCacheC.hlsl`), the same on every backend; the self-tests pass on Metal and Vulkan, and Vulkan's room numbers didn't move.

Metal gives no GPU times here and holds 60 frames a second, so speed is the wall time of 1000 samples.

| Scene | 1000 samples, off → on | 8-sample RMSE, off → on | Bias at 1000 samples | Cells |
|---|---|---|---|---|
| Room, defaults | 17.4 s → 16.7 s | 9.49 → 8.08 (−15%) | +2.30 | 11 k |
| Room, `cacheFootprint` 1 | | 9.49 → 7.82 (−18%) | +1.88 at 200 | 11 k |
| Outpost, spawn view | 29.4 s → 31.2 s | 7.90 → 7.83 | −0.07 | 54 k |

Metal and Vulkan agree: their 1000-sample room references differ by RMSE 0.6.

(A side finding, not the cache's: on the Mac any script `eval()` from a script file crashed the TorqueScript scanner. `makeFullPathName` wrote in front of its buffer on a `..` past the root (now fixed). These Metal runs set their settings with `setVariable` instead.)

### Still to run

* The 2080 Ti once it's in. D3D12 on the Windows session.

## Risks

* **Light leaking:** voxel-sized leaks through thin walls; `cacheScale` and the normal in the key reduce them.
* **Hash collisions:** they get worse in deep scenes.
* **Diffuse only:** glossy still traces.
* **Fixed point:** the accumulation scale has to cover bright emitters without overflowing.
