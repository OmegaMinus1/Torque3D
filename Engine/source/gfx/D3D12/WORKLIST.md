# DXR on Windows, with D3D11 as the fallback: work-list

Goal: on Windows, machines whose GPU and driver support DirectX Raytracing get a D3D12 renderer with every ray traced effect the Vulkan renderer has; every other Windows machine keeps today's D3D11 renderer, unchanged.

**Status 2026-12-17:** Phases 1 to 8 are done on Windows 11 with an RTX 5060; the open items are other GPUs (Phase 7) and the few unticked boxes below. STATUS.md has the details.

## Where things stood (2026-12-12)

* **The fallback mostly exists already.** The ray tracing entry points (`supportsCompute`, `dispatch`, `setStorageTexture`, `createStorageBuffer`, `allocFrameStorage`, `getBindlessIndex`, `createBottomAccel`, `buildTopAccel`, `setAccelStructure`, `getRayTracingCaps`, ...) are virtuals on `GFXDevice`. D3D11 inherits do-nothing defaults, so on D3D11 the RT effects report "not supported" and the raster path runs. Nothing in this list changes D3D11.
* **The RT scene code is backend-neutral.** `scene/rt*.cpp` (about 8,000 lines: scene manager, shadows, AO, reflections, GI, motion, path tracer) talks only to `GFXDevice` and `GFXAccelStructure`. A D3D12 device that implements the same virtuals runs it as is.
* **There is a D3D12 skeleton, nothing more** (2026-12-13, `STATUS.md`): every GFX class is stubbed and adapters are enumerated, but nothing is drawn. DXR needs a D3D12 device for the whole frame, so this means a full backend next to `gfx/D3D11` and `gfx/Vulkan`. For scale: the Vulkan backend is about 11,500 lines, D3D11 about 8,500.
* **Shaders are already compiled with DXC** (for SPIR-V), so DXIL is a change of target, not a new compiler. But the RT and compute shaders use Vulkan-only HLSL:
  * `vk::RawBufferLoad` on 64-bit buffer addresses: 48 uses in 6 files (`rtScene.hlsl`, `skinC.hlsl`, the path tracer and others). DXIL has no pointer loads.
  * Ray queries (`RayQuery<>`) in 4 files. These are standard DXR 1.1 and port as they are.
  * Bindless textures as `Texture2D rtTextures[] : register(t0, space2)`. This works in DXIL with a root signature that has an unbounded range.
  * 32 compute `ShaderData` entries in 7 scripts.

## Decisions to make first

1. **Gate for the D3D12 path.** Proposed: D3D12 only when the device has feature level 12_1, **DXR tier 1.1** (inline ray queries, which is what every RT effect here uses), **Shader Model 6.6** and resource binding tier 3. Otherwise D3D11. That covers NVIDIA RTX 20 and newer, AMD RX 6000 and newer and Intel Arc, and it means the D3D12 renderer never needs a no-RT mode.
2. **Agility SDK.** SM 6.6 on Windows 10 needs Microsoft's D3D12 Agility SDK (`D3D12Core.dll` shipped next to the game). Check its redistribution terms before relying on it. Without it, the gate becomes "Windows 11 with a recent driver".
3. **Development without a Windows machine.** Options: a Windows install on the test PC (the RTX 5060 and 2080 Ti both pass the gate), Windows testers, or vkd3d-proton under Wine on Linux, which runs D3D12 and DXR 1.1 on RADV. Testing through Wine was deferred on 2026-12-09.
4. **Alternative worth weighing:** the Vulkan renderer already does all of this and runs on Windows drivers. Verifying the Windows Vulkan build, with D3D11 as the fallback, gives ray tracing on Windows for a fraction of the work. DXR is then a second Windows path, not the only one.

Not recommended: keeping D3D11 for raster and adding a D3D12 device only for the rays (shared resources, D3D11On12). Every RT pass reads the G-buffer and writes images the D3D11 frame uses. Every frame would cross APIs several times, with fences and duplicated geometry.

## Phase 1: shaders that build for both Vulkan and D3D12

- [x] **Buffer access without pointers.** Replace `vk::RawBufferLoad<T>(addr, align)` with a macro, `RT_LOAD(T, addr)`, defined per target:
  * Vulkan: `vk::RawBufferLoad`, unchanged code.
  * D3D12: the 64-bit "address" packs a bindless buffer index and a byte offset. The load becomes `ResourceDescriptorHeap[index].Load<T>(offset)` (SM 6.6).

  `GFXStorageBuffer::getAddress()` and `allocFrameStorage()` return that packed value on D3D12. `rtScene.hlsl`'s address arithmetic stays valid, because offsets stay in the low bits. *Done when:* the 6 files build for both targets and Vulkan pictures are unchanged (pixdiff).
- [x] **A DXIL path in the shader compiler.** Same DXC call without `-spirv` and the `-fvk-*` shifts, target `*_6_6`. Registers and spaces map to a root signature (Phase 2). Add a `TORQUE_D3D12` define next to the existing `TORQUE_VULKAN` one (set in `gfxVulkanShader.cpp`), for the few `vk::` uses that remain. *Done when:* `compileAllShaderData()` builds every ShaderData as DXIL with zero errors.
- [x] **Check DXIL signing.** DXC needs `dxil.dll` (or a recent DXC with built-in signing), or D3D12 refuses unsigned shaders. vcpkg's `directx-dxc` port should ship it on Windows. Confirm it does.
- [ ] Shader cache: key DXIL separately from SPIR-V and FXC output. *Not needed so far:* DXIL is compiled in memory at each run and not cached on disk.

## Phase 2: a D3D12 device at raster parity with D3D11

Model it on the Vulkan backend: both are explicit APIs with the same problems (frames in flight, barriers, descriptor heaps, pipeline objects). Track it in a `STATUS.md` like Vulkan's, row by row against D3D11.

- [x] Device and adapter enumeration (DXGI), the capability gate from decision 1, the debug layer, DRED for device-removed reports, and object names for PIX.
- [x] Swapchain and present (flip model), resize, fullscreen, vsync, frames in flight with fences.
- [x] Command lists and allocators per frame; an upload ring for dynamic vertex, index and constant data.
- [ ] Memory: D3D12MA (MIT) for placed resources. *Not done:* committed resources plus the device's own pools (`STATUS.md`).
- [x] Textures (2D, 3D, cube, arrays, mips, compressed formats), render targets, depth targets, resolve, readback for screenshots. *No MSAA yet.*
- [x] Descriptor heaps: shader-visible CBV/SRV/UAV and sampler heaps, plus a ring for per-draw tables.
- [x] One root signature for the engine's register layout: constant buffers, SRVs, samplers and the unbounded bindless range in `space2`.
- [x] Pipeline state objects from `GFXStateBlock`, vertex format and shader, cached. *No disk cache yet* (Vulkan has one).
- [x] Constant buffers from `GFXShaderConstBuffer`, the same layout as D3D11.
- [x] Occlusion queries, GPU timers (timestamp queries), fences, debug events (PIX markers).
- [x] Device loss: report once and quit cleanly, as the Vulkan renderer does.
- [x] Multiple windows (the editors), texture and target zombify and resurrect.
- *Done when:* every demo level, the menus and the editors render on D3D12 within the same pixel tolerance the Vulkan renderer meets against GL, with the debug layer reporting nothing.

## Phase 3: compute and bindless

- [x] `supportsCompute`, `dispatch`, compute PSOs.
- [x] `setStorageTexture` (UAVs u0–u7) and typed UAV loads (check `TypedUAVLoadAdditionalFormats` for each format used).
- [x] Storage buffers as raw (ByteAddress) buffers in the bindless heap, with the packed addresses from Phase 1; `allocFrameStorage` from a per-frame ring.
- [x] Barriers: `storageBufferBarrier` and `storageBufferWriteBarrier` as UAV barriers, plus resource state tracking for textures that switch between UAV, SRV and render target.
- [x] The bindless texture table (2D and cube): `getBindlessIndex`, registration and release with deferred freeing.
- [x] GPU compute skinning (`skinC.hlsl`) as the first user of all of the above.
- *Done when:* skinned meshes skin in compute on D3D12 and match Vulkan.

## Phase 4: DXR

- [x] `getRayTracingCaps` from `D3D12_FEATURE_DATA_D3D12_OPTIONS5`.
- [x] Bottom-level structures: `createBottomAccel` and `updateBottomAccel`, scratch buffers, opaque and non-opaque geometry, refit for skinned meshes, compaction (post-build info), memory stats for `getAccelStats`.
- [x] Top-level structures: instance descriptors from `GFXAccelInstance` (transform, `customIndex` as InstanceID, the 8-bit mask, cull-disable flag), the static TLAS kept across frames and the dynamic one rebuilt each frame.
- [x] `setAccelStructure`: the TLAS as a root SRV or in the heap.
- [x] A build budget per frame, as on Vulkan (`$pref::Video::RT::*`).
- *Done when:* the RT debug view (primary rays) matches Vulkan's on the same camera.

## Phase 5: the ray traced effects, in order

Each step is done when it matches Vulkan's picture (pixdiff with the denoiser frozen) and fits the same budget on the same GPU.

- [x] Sun shadows and AO (rtLighting), with the half- and quarter-rate modes.
- [x] Spot and point light shadows (rtLocalLights, `rtLocalShadow.hlsl`), with cookies.
- [x] Reflections, then water reflections.
- [x] GI and its cascades.
- [x] Motion vectors (rtMotion) and the denoisers.
- [x] The path tracer: all passes (camera, bounce, light, finish), its 128-byte-per-pixel buffer through the Phase 1 loads, and the lens effects.
- [x] The options menu's ray tracing presets, against the 8.5 ms budget.

## Phase 6: the fallback itself

- [x] Adapter choice on Windows (2026-12-16, `70cae40b2`): Vulkan, then D3D12 past the gate, then D3D11, then GL (`GFXInit::pickAutomatically`). Vulkan first by choice: the same renderer as Linux and macOS, and faster at rendering take003 here (22:26 against 25:27).
- [x] (`cc3366f56`, `86044394a`) Command line `-d3d12` and `-d3d11`, a renderer choice in Options → Video, saved in prefs. A saved D3D12 choice on a machine that no longer passes the gate falls back with a message.
- [x] If D3D12 creation fails at start, fall back in the same run (`70cae40b2`, `cc3366f56`): adapter enumeration makes a real D3D12 device, so a driver that can't leaves no D3D12 adapter and the request falls back to the automatic choice before any window exists. A failure after that (in `init`) still stops with a message. No Agility SDK is used.
- [x] Checked (`0f2122e64`): the Options ray tracing sub-group, the movie maker, the RT post effects and the world editor's path trace item ask `isRayTracingSupported()`. HDRPostFX and the hitch log didn't; fixed.

## Phase 7: testing and tools

- [x] The T3D-Demos harness on D3D12: pixdiff (against D3D11, and against Vulkan on the same GPU), the sweep, frametime. On the RTX 5060, all 11 levels: D3D12 within a 3.8 mean difference of Vulkan; 4 to 5% faster than Vulkan in raster and RT.
- [x] Debug layer and GPU-based validation over a full sweep: zero messages (after the per-kind null views; RTX 5060).
- [x] PIX captures of one frame per RT effect: every GPU timer section is a PIX event, so each RT pass shows by name with its dispatches.
- [ ] Run on both NVIDIA cards (RTX 5060 and 2080 Ti: first and fourth RT generations), then AMD RX 6000 or newer and Intel Arc on Windows.
- [ ] Check that a GPU failing the gate (GTX 10 series, or RX 5000) runs D3D11 cleanly.
- [ ] Hair (`HairStrands`) on D3D12 and D3D11: never drawn there yet. Its D3D12 shaders compile on Linux (`dxilCheckShaders()` after a Vulkan hair run: 0 of 107 stages fail). The test kit and Linux references are on the Windows handoff drive (`hair-test`, cases near, see-through, far, point light, no hair); compare each with the Vulkan reference and check the debug layer. Also build D3D11's include-aware cache check (`GFXShader::sourceNewerThan`, not compiled on Linux) and see a touched `lighting.hlsl` rebuild the light shaders.

## Phase 8: documentation

- [x] `gfx/D3D12/STATUS.md`, row by row against D3D11 and Vulkan, with a comparison table and what is not done.
- [x] README: Windows requirements for the ray traced renderer, the fallback order, and Windows build steps with the new `windows` CMake presets.
- [x] The script reference: rebuilt from a Windows export (`Tools/docgen`, 1524 pages, every link resolves). The exporter missed global functions while a package was active; fixed. Doc strings that said "Vulkan only" now name every backend. Publishing it is a separate step.

## Risks

* **Size.** Phase 2 is a full backend, roughly the size of the Vulkan one, and the largest single item. Phases 3–5 reuse the RT scene code unchanged, and that's what keeps the rest manageable.
* **The pointer-free buffer loads** (Phase 1) touch the hottest shader code. The path tracer's performance must be re-measured on Vulkan after the macro goes in.
* **Testing.** Verified on one Windows machine (RTX 5060). AMD, Intel and older NVIDIA cards are still untested.
