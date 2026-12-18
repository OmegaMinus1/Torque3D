# A world-space radiance cache for the path tracer: work-list

Goal: `$RTPathTrace::cache = "hash"`. Paths past their first bounce end in a hash-grid radiance cache, the way NVIDIA's SHaRC works, built here from the published technique. It sits next to today's `cacheBounce` (which ends paths in the RTGI probe volume) on Vulkan, D3D12 and Metal.

**Status 2026-12-18:** Phase 0 (buffer atomics) passes on Vulkan (RTX 5060) and compiles for D3D12 and Metal. It hasn't run yet on D3D12, Metal or the 2080 Ti. Phases 1 to 6 haven't started.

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

## Phase 1: cache core (`RT/rtHashCache.hlsl`)

* **Key:** 32 bits. The position is snapped at a level that grows with log distance from the camera, plus the normal's octant (or a coarser normal code).
* **Lookup:** linear probing over a bounded number of steps, with a slot claimed by `rtAtomicCompareExchange`. A key of 0 means empty.
* **Accumulation:** per cell, fixed-point `uint` R, G, B and a sample count, added with `rtAtomicAdd`. Pick the scale so one frame's adds can't overflow.
* **Resolve (compute, one thread a cell):** blend into a history capped at `cacheFrames`, evict cells untouched for `cacheStale` frames, and clear the accumulation buffer.
* **Size:** 2^20 cells × (4 B key + 16 B accumulation + 16 B resolved) ≈ 38 MB by default, set by `cacheSize`.

## Phase 2: update pass

* Sparse paths: one pixel per 4×4 or 5×5 block, rotating each frame, about 4–6% of pixels.
* Each segment writes the radiance it found to the cell it hit, with the throughput reset per segment.
* Built on the split-mode passes (`mCamera`, `mBounce`, `mLight` in `rtPathTrace.cpp`).

## Phase 3: query

* `$RTPathTrace::cache`: `off | volume | hash`. `volume` is today's `cacheBounce`.
* With `hash`, past the first bounce and once the cone spread passes a threshold, the path reads the cell and stops.
* Same exclusions as `volume`: hair, under water, and the foliage transmission term.

## Phase 4: unbiased stills

A cache adds bias that accumulation never removes, and the path tracer converges toward `maxSamples`. So use the cache only while the view moves or gathers its first samples. Once the view has been still for `stillFrames`, restart the average without it.

## Phase 5: settings and debug

* Settings: `cacheSize`, `cacheFrames`, `cacheStale`, `cacheScale` (cell size).
* An `RTDebugPostFX` mode that colours each hash cell.

## Phase 6: measuring (GPU runs, so ask first)

* Outpost against the `5d17c015d` numbers, and an interior lit through openings.
* Compare: 8-sample noise against a 200-sample reference, ms per sample, and leaks through thin walls.
* Vulkan (5060 and 2080 Ti), D3D12, Metal on the M5.

## Risks

* **Light leaking:** voxel-sized leaks through thin walls; `cacheScale` and the normal in the key reduce them.
* **Hash collisions:** they get worse in deep scenes.
* **Diffuse only:** glossy still traces.
* **Fixed point:** the accumulation scale has to cover bright emitters without overflowing.
