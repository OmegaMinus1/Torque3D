# Direct3D 12 GFX device: status

Date: 2026-12-16. Branch: `vulkan/m0-shader-prep`.

**Milestone 1 is done** (2026-12-16, Windows 11, RTX 5060, driver 621.47): the device, the debug layer and DRED, the capability gate, the direct queue with frames in flight, and the window's flip-model swap chain. The main menu clears and presents, the window resizes, and the debug layer reports nothing. On this card: feature level 12_2, raytracing tier 1.2, shader model 6.8, binding tier 3, so it passes the ray tracing gate. Run with `-d3d12`; `TORQUE_D3D12_DEBUG=1` turns the debug layer and DRED on, `=2` adds GPU-based validation. Pacific loads and runs on it (nothing but clears is drawn yet).

**Milestones 2 and 3 are done** (2026-12-16): Pacific loads and draws on D3D12 (terrain, water, foliage, deferred lighting, post effects, HUD) with the debug layer silent. Multiple windows work too. The rows below say what is done. What is left is still the **skeleton** described below.

This folder holds a **skeleton** D3D12 device. Every pure virtual of `GFXDevice` and of the abstract GFX resource classes has an override here, so the backend compiles as a complete device. Apart from adapter enumeration, no override calls D3D12 yet. Each one returns a safe default. Calls that still need real work go through `GFXD3D12_NOT_IMPLEMENTED()` (`gfxD3D12Utils.h`), which logs a warning the first time each call site runs. A run on the skeleton therefore leaves a list of the entry points it reached.

The plan for DXR, with D3D11 kept as the fallback, is in `WORKLIST.md` next to this file. It covers the shader work, the capability gate, the Agility SDK and the decisions still open. This file tracks the device itself, milestone by milestone, like `gfx/Vulkan/STATUS.md`.

## Building

* CMake option `TORQUE_D3D12`, **off** by default. It exists on Windows only. `Engine/source/CMakeLists.txt` forces it off everywhere else, so Linux and macOS builds never compile this folder.
* It links `d3d12` and `dxgi`.
* The adapter type is `Direct3D12`, named `"D3D12"` (`$pref::Video::displayDevice = "D3D12"`). Automatic selection (`GFXInit::getBestAdapterChoice`) never picks it, not even as a last resort. It runs only when asked for by name.
* Builds on Windows with MSVC 2026 (2026-12-16), alongside Vulkan and D3D11 in one executable.

## Files

| File | Contents |
|---|---|
| `gfxD3D12Device.h/.cpp` | `GFXD3D12Device`: every `GFXDevice` pure virtual, resource creation, GFXInit registration |
| `gfxD3D12Adapters.cpp` | `enumerateAdapters`: DXGI adapters that can create a feature level 12_0 device, with their display modes. The only file that includes D3D12 or DXGI headers. |
| `gfxD3D12Buffer.h/.cpp` | Vertex and primitive (index) buffers: default-heap buffers filled by copies, volatile ones in the frame's upload memory |
| `gfxD3D12Texture.h/.cpp` | Format table, `GFXD3D12Image` (resource, view, uploads, copies, readback), texture object and manager, cubemap, cubemap array, texture array |
| `gfxD3D12Shader.h/.cpp` | Shader (HLSL to DXIL with DXC, reflection), constant buffer (D3D11 layout, root CBVs in upload memory), constant handles |
| `gfxD3D12Target.h/.cpp` | Window target (swap chain placeholder) and texture target (tracks attachments) |
| `gfxD3D12Resources.h/.cpp` | Card profiler, state block, vertex declaration, occlusion query (occlusion query heap, read back without stalling), fence (reports "processed") |
| `gfxD3D12Utils.h` | `GFXD3D12_NOT_IMPLEMENTED()` |

The ray tracing and compute virtuals on `GFXDevice` (`supportsCompute`, `dispatch`, `createBottomAccel`, `getRayTracingCaps`, ...) are not overridden yet. Their base defaults report "not supported", so the RT scene code stays off on this device.

## Milestones

Legend: **Done** / **Skeleton** (the override exists and returns a safe default) / **Missing**.

### 1. Device and the first presented frame

| Item | Status | Notes |
|---|---|---|
| Adapter enumeration (DXGI) | Done | `gfxD3D12Adapters.cpp`. Software adapters (WARP) are flagged `mSoftware`. |
| Register with GFXInit | Done | `GFXD3D12RegisterDevice`, as on Vulkan. The first `allocWindowTarget` calls `init`, as on the other devices. |
| `D3D12CreateDevice`, debug layer, DRED, object names | Done | `GFXD3D12Device::_createDevice`, on the adapter found again by LUID. `TORQUE_D3D12_DEBUG=1`: debug layer, DRED breadcrumbs and page faults, debug messages into the console through `ID3D12InfoQueue1` and counted at exit; `=2` adds GPU-based validation. |
| Capability gate (feature level, DXR tier, SM 6.6, binding tier) | Done | Checked twice: by adapter enumeration (`gfxD3D12Adapters.cpp`, a short-lived device per adapter, into `GFXAdapter::mRayTracingGate`) and by the device (`_logCapabilities`). Automatic selection takes D3D12 only past it, after Vulkan and before D3D11; a D3D12 request that fails it falls back with the reason (WORKLIST.md Phase 6). |
| Direct queue, per-frame command allocators and lists, fences | Done | 2 frames in flight; `executeCommandList`, `advanceFrame`, `flushAndWait` |
| Flip-model swap chain, present, resize, vsync | Done | `GFXD3D12WindowTarget`: 3 RGBA8 buffers viewed as sRGB, `FLIP_DISCARD`, tearing allowed without vsync; follows the window's client size after present and in `resetMode`. Exclusive full screen is not handled: the window manager's borderless full screen is used. |
| Clear the back buffer and present | Done | The main menu shows the clear colour, a resize from 1920x1080 to 1280x720 rebuilds the buffers, the debug layer reports 0 messages (2026-12-16). |
| Card profiler strings and VRAM from `DXGI_ADAPTER_DESC1` | Partial | VRAM is logged; the profiler still has the adapter name only |
| Fences on an `ID3D12Fence` | Skeleton | `GFXD3D12Fence` (the device's own frame fence is real) |
| Device removed: report once and quit | Done | `checkResult`: logs the reason and DRED's unfinished command lists and page fault, then quits, as the Vulkan device does |
| RTV heap | Done | 256 CPU-only RTVs with a free list; the window target takes 3 |

### 2. Buffers, textures, shaders and draws

| Item | Status | Notes |
|---|---|---|
| Memory allocator (D3D12MA) | Missing | |
| Static vertex and index buffers in default heaps | Done | `GFXD3D12BufferStorage`: a lock hands out upload memory, unlock records the copy between barriers. States follow the decay to COMMON after each command list (`getListSerial`). Committed resources, no D3D12MA yet. |
| Volatile and dynamic data through a per-frame upload ring | Done | `allocUpload`: 8 MB pages per frame slot. Volatile buffers are read where they were written; dynamic ones are copied like static ones. |
| Textures: 2D, 3D, cube, arrays, mips, BC formats, uploads | Done | `GFXD3D12Image`: committed resources in the shader-read state, a view in a CPU-only SRV heap (65536 slots), uploads through `GetCopyableFootprints` and `CopyTextureRegion`, readback for `copyToBmp`. RGBA byte order as on Vulkan; 32-bit DDS data has red and blue swapped at load. A bitmap's missing mips are built on the CPU (no `GenerateMips`); `generateMipMaps` draws them on the GPU (row "Mip generation after rendering"). |
| Format support (`CheckFeatureSupport`) | Done | `getFormatSupport`; `selectSupportedFormat` as D3D11; render targets in an unsupported format fall back to RGBA8 |
| Descriptor heaps: CBV/SRV/UAV, sampler, per-draw tables | Done | Texture views are copied at draw time into a shader-visible page of 65536 per frame slot; a full page adds another and rebinds the heaps, never a flush. Sampler sets are deduplicated in a 2048-entry heap. Unbound units read a null view, unset constant buffers a zeroed 64 KB buffer. |
| Root signature for the engine's register layout | Done | One 1.0 signature: root CBVs b0-b3 for VS, PS and GS, and t0-t15 / s0-s15 tables visible to every stage. The bindless tables and addressable memory are read through `ResourceDescriptorHeap` (both signatures index the heap directly), not through ranges in the signature. |
| HLSL to DXIL with DXC, reflection, constant handles | Done | `vs/ps/gs_6_0`, `TORQUE_D3D12=1`; `ID3D12ShaderReflection` gives the buffers, constants and sampler registers. Compute waits for milestone 4. |
| Constant buffers (per-frame ring, D3D11 layout) | Done | Each `activate` copies the buffers into upload memory and sets root CBVs b0-b3 per stage |
| Pipeline state objects from state block, vertex format and shader; cache | Done | Cached by shader, input layout, state block, topology type and target formats. Blending is turned off for targets that cannot blend. Depth is off until a depth buffer is bound (milestone 3). |
| Vertex declarations to input layouts | Done | D3D11's semantics; stream 1 is per-instance when instancing |
| `drawPrimitive`, `drawIndexedPrimitive`, instancing | Done | Volatile vertex data written in the other frame slot is copied forward, as D3D11 keeps it until the next lock |
| Timestamp queries (GPU timers, `getFrameTiming`) | Done | `gfxD3D12GpuTimer.cpp`: a timestamp query heap and a readback buffer per frame slot, as on Vulkan. Sections, the whole frame and each acceleration structure build; `present` resolves the frame's queries before its last submit, and they are read after the slot's fence wait |
| Occlusion queries | Done | `GFXD3D12OcclusionQuery`: 4 slots in a `D3D12_QUERY_HEAP_TYPE_OCCLUSION` heap, each resolved into a readback buffer as it ends and tagged with the fence value of its command list. As on Vulkan, a blocking `getStatus` returns the newest result the GPU has finished instead of waiting on the frame in flight. One query runs at a time; the device ends it before closing the list. Pacific: real sample counts, about a quarter of reads occluded, debug layer silent. |
| Debug events (PIX markers) | Done | `enterDebugEvent`/`leaveDebugEvent`/`setDebugMarker` call the command list's `BeginEvent`/`EndEvent`/`SetMarker` with the pix3.h event record (`WINPIX_EVENT_PIX3BLOB_VERSION`: header, colour, ANSI name), written without WinPixEventRuntime. Seen in a PIX 2612.02 capture of Pacific RT: 68 named events in the frame, nested as the engine opens them. A list closes with its open events ended and the next list begins them again. Pacific RT: about 67 events a frame, debug layer silent, 132 fps. GPU captures from a script: start with `TORQUE_D3D12_PIX=1` (loads PIX's `WinPixGpuCapturer.dll` before the device is made) and call `pixCaptureFrames(file, frames)`. |
| *Done when:* the menus and a demo level draw, matching D3D11 within the tolerance the Vulkan renderer meets against GL. | | |

### 3. Render targets

| Item | Status | Notes |
|---|---|---|
| Texture targets: MRT, depth, cube faces, mips, array slices | Done | Images make RTVs and DSVs per mip and layer on demand (4096 RTV, 1024 DSV slots). The default depth stencil is the first window's D24S8 buffer. A depth buffer smaller than the colour target is left off, with a warning. |
| `clear`, `clearColorAttachment` | Done | Depth and stencil through `ClearDepthStencilView`; the debug layer's hint about missing optimized clear values is filtered |
| Resolve, MSAA, `resolveTo`, mip generation after rendering | Partly | `resolveTo` copies the target's subresource (RGBA8 family or the same format). No MSAA, so `resolve` has nothing to do; mips of `genMips` targets are drawn (row "Mip generation after rendering"). |
| `copyResource` (cube face to 2D) | Done | `GFXD3D12Image::copyFrom` |
| Window target `resolveTo`, screenshots | Done | Screenshots copy the back buffer out at present into a readback buffer, as on Vulkan; `resolveTo` copies the back buffer |
| Resource state tracking and barriers | Done | One state per image. Bound targets are in the render target or depth write state and go back to shader read when another target is bound and at the end of each command list. A unit sampling a bound target reads a null view, as D3D11 unbinds it. |
| Multiple windows (the editors) | Done | One flip-model swap chain per window (`allocWindowTarget`); each window presents on its own. Verified 2026-12-16 with `C:\T3D-Handoff\tests\multiwin.tscript` (from `T3D-Demos/scripts/multiwin.tscript`): a second GuiCanvas with its own GameTSCtrl over Pacific, opened, resized, closed and reopened twice, debug layer silent. The second window draws the full scene, as on Vulkan. |
| *Done when:* every demo level, the editors and screenshots match D3D11. | | |

### 4. Compute and bindless

`WORKLIST.md` Phase 3.

| Item | Status | Notes |
|---|---|---|
| `supportsCompute`, compute shaders (`cs_6_0`), compute pipeline states, `dispatch` | Done | A compute root signature: b0-b3, the t0-t15 and s0-s15 tables, and u0-u7. Dispatches without a state block use default samplers. |
| `setStorageTexture` (u0-u7), per-mip UAVs | Done | Storage textures go to the unordered access state for the dispatch and back to shader read after it, which also orders their writes before later work. Bound targets return to shader read before a dispatch (the next draw binds them again). Textures without typed UAV support for their format can't be storage textures. |
| Storage buffers, compute vertex buffers, `allocFrameStorage`, the storage barriers; `bufferDeviceAddress` and `int64` caps | Done | HLSL on D3D12 has no loads from an address, so an address is a raw view's index in the shader-visible heap (high word) and a byte offset; the DXIL compile turns the shaders' `vk::RawBufferLoad/Store` into `ResourceDescriptorHeap` reads and writes (SM 6.6, `rewriteRawBufferAccess` in `gfxVulkanShaderCompiler.cpp`). Storage and compute vertex buffers are parts of 64 MB arena buffers in one tracked state (unordered access for dispatches, read for draws, copy destination for uploads); frame storage reads upload pages. Their raw views sit in a persistent range at the start of every view page. |
| Bindless texture table, `getBindlessIndex` | Done | 16384 2D textures and 1024 cube maps, in the persistent range at the start of every view page (after the raw views). DXIL allows one unbounded range per space, so the DXIL compile turns the shaders' `space2` arrays into functions over `ResourceDescriptorHeap` at the table's base (`TORQUE_BINDLESS_T0_BASE`, `T1_BASE`). Every D3D12 shader compiles at SM 6.6 on devices that have it. All the RT shaders compile on D3D12 (`compileAllShaderData`: 129 built; the 4 failures fail on Vulkan too). |
| GPU compute skinning | Done | `skinC.hlsl` through the rewrite; the third-person player skins in compute (7055 dispatches by the shot) in the same pose as on Vulkan, debug layer 0. |
| Mip generation after rendering (`genMips` targets, `generateMipMaps`) | Done | Each level is drawn from the one above with a linear filter (`fixedFunction/d3d12MipDownV/P.hlsl`), one layer at a time, so cubemaps and arrays work. Normal rendering uses it (a 960x540 5-mip target); a reflector cubemap test matches Vulkan (1.70 mean difference). 3D textures, depth and formats without render target views are not covered (warned once per format); none of the 11 FPSGameplay levels asks for one (RT mode, 2026-12-16), so no compute path was written. |
| *Done when:* the FFT ocean matches Vulkan (it does: 1.5-1.7 mean difference over four views), and skinned meshes skin in compute and match Vulkan (they do). | | |

### 5. Ray tracing (DXR)

`WORKLIST.md` Phases 4 and 5. Inline ray queries only (DXR 1.1), as on Vulkan; no ray tracing pipelines.

| Piece | State | Notes |
|---|---|---|
| Caps (`accelerationStructures`, `rayQuery`) | Done | Tier 1.0 and addressable memory for structures; tier 1.1 and SM 6.5 for ray queries |
| Bottom-level structures, compaction, updates | Done | `gfxD3D12AccelStructure.cpp`. Pooled in 16 MB buffers that stay in the acceleration structure state (levels hold up to ~1100, most a few KB). Inputs go through upload memory; positions a compute shader skinned are read from the arena where they lie. Compacted sizes come back through a readback buffer copied as the list closes; the copy is made a frame later, as on Vulkan |
| Top-level structures | Done | A buffer per frame in flight, built in turn; instance records in upload memory. Facing is flipped (`TRIANGLE_FRONT_COUNTERCLOCKWISE`, the bit Vulkan calls `FLIP_FACING`) |
| `setAccelStructure` | Done | Root SRVs at t0 and t1, space1, in both root signatures; an empty top-level structure when nothing is bound |
| Ray traced lighting, reflections, GI, local shadows | Done | Pacific, fixed views in RT mode: within 1.3-2.0 of Vulkan (mean absolute difference per channel; the ocean moves between runs), debug layer 0 |
| Path tracer | Done | Renders as on Vulkan, debug layer 0 |
| Build timing (`buildGpuMs`), GPU timers | Done | Timestamps around each build, update and top-level build (`gfxD3D12GpuTimer.cpp`). RT smoke test: section times within 0.1 ms of Vulkan's |

## Testing

Tested on Windows 11 with the RTX 5060 (`WORKLIST.md` Phase 7): every level passes with the debug layer and with GPU-based validation, with no messages; pixel comparisons and frame times against Vulkan; PIX captures show each RT pass by name. Still to test: the 2080 Ti, AMD and Intel, and a real GPU that fails the ray tracing gate.
