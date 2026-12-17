# Direct3D 12 GFX device: status

Date: 2026-12-17. Branch: `vulkan/m0-shader-prep`. Tested on Windows 11 with an RTX 5060 (driver 32.0.16.2147).

**A complete renderer.** Every milestone below is done: raster at parity with D3D11, compute and bindless, and DXR 1.1 (inline ray queries) running every ray traced effect and the path tracer, as the Vulkan renderer does. All 11 FPSGameplay levels pass with the debug layer and with GPU-based validation, with no messages; pictures match Vulkan's within noise and frames take 4-5% less time (`WORKLIST.md` Phase 7). What is left is under **Compared with D3D11 and Vulkan** and **Not done** at the end.

The plan behind it, phase by phase, is `WORKLIST.md` next to this file.

## Building and choosing it

* CMake option `TORQUE_D3D12`, **off** by default; it exists on Windows only (`Engine/source/CMakeLists.txt` forces it off elsewhere). It links `d3d12` and `dxgi`. Shaders compile to DXIL with the DXC the Vulkan build already uses. No Agility SDK: shader model 6.6 comes from the system's D3D12 (Windows 11 with a current driver).
* Builds with MSVC 2026 alongside Vulkan and D3D11 in one executable.
* The adapter type is `Direct3D12`, named `"D3D12"`. Run with `-d3d12`, or choose it in Options → Video (`$pref::Video::displayDevice = "D3D12"`).
* **The ray tracing gate:** feature level 12_1, raytracing tier 1.1, shader model 6.6 and resource binding tier 3. Adapter enumeration makes a short-lived device per adapter to check it (`GFXAdapter::mRayTracingGate`).
* **Automatic choice** (an empty `displayDevice`, the default on new installs): Vulkan, then D3D12 if it passes the gate, then D3D11, then OpenGL (`GFXInit::pickAutomatically`). A D3D12 request on a GPU that fails the gate logs the reason and takes the automatic choice instead.
* Environment: `TORQUE_D3D12_DEBUG=1` turns on the debug layer and DRED, `=2` adds GPU-based validation. `TORQUE_D3D12_PIX=1` loads PIX's GPU capturer so a script can call `pixCaptureFrames(file, frames)`.

## Files

| File | Contents |
|---|---|
| `gfxD3D12Api.h` | The D3D12 and DXGI includes and helpers |
| `gfxD3D12Device.h/.cpp` | `GFXD3D12Device`: device and queue, frames in flight, upload pages, descriptor heaps, root signatures, pipeline states, draws and dispatches, storage buffers and the bindless tables, debug events, GFXInit registration |
| `gfxD3D12Adapters.cpp` | `enumerateAdapters`: DXGI adapters, the ray tracing gate, display modes |
| `gfxD3D12Buffer.h/.cpp` | Vertex and primitive (index) buffers: default-heap buffers filled by copies, volatile ones in the frame's upload memory |
| `gfxD3D12Texture.h/.cpp` | Format table, `GFXD3D12Image` (resource, views, uploads, copies, readback, mip generation), texture object and manager, cubemap, cubemap array, texture array |
| `gfxD3D12Shader.h/.cpp` | HLSL to DXIL with DXC, reflection (constants, samplers, each texture unit's dimension), constant buffers in upload memory |
| `gfxD3D12Target.h/.cpp` | Window target (flip-model swap chain) and texture target |
| `gfxD3D12Pipeline.h` | State block and vertex declaration data that pipeline states are made from |
| `gfxD3D12Resources.h/.cpp` | Card profiler, state block, vertex declaration, occlusion query, fence |
| `gfxD3D12AccelStructure.h/.cpp` | Bottom- and top-level acceleration structures, pooled, with compaction and updates |
| `gfxD3D12GpuTimer.cpp` | Timestamp queries: GPU timers, frame timing, build timing |
| `gfxD3D12Utils.h` | `GFXD3D12_NOT_IMPLEMENTED()` (no longer used) |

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
| Card profiler strings and VRAM from `DXGI_ADAPTER_DESC1` | Done | The adapter name, its dedicated memory and the user-mode driver version (`729013ea2`). Its format query still accepts every format; the device answers from `CheckFeatureSupport` instead (`getFormatSupport`). |
| Fences (`GFXFence`) | Skeleton | `GFXD3D12Fence` reports "processed" at once. Only GuiCanvas makes them, and none by default (`$pref::Video::defaultFenceCount` is 0); the device's own frame fence keeps the CPU within 2 frames of the GPU. |
| Device removed: report once and quit | Done | `checkResult`: logs the reason and DRED's unfinished command lists and page fault, then quits, as the Vulkan device does |
| RTV heap | Done | 256 CPU-only RTVs with a free list; the window target takes 3 |

### 2. Buffers, textures, shaders and draws

| Item | Status | Notes |
|---|---|---|
| Memory allocator (D3D12MA) | Not used | Committed resources, plus the device's own pools: 64 MB arenas for storage buffers, 16 MB pools for acceleration structures, 8 MB upload pages. Fine on an 8 GB card. |
| Static vertex and index buffers in default heaps | Done | `GFXD3D12BufferStorage`: a lock hands out upload memory, unlock records the copy between barriers. States follow the decay to COMMON after each command list (`getListSerial`). Committed resources, no D3D12MA yet. |
| Volatile and dynamic data through a per-frame upload ring | Done | `allocUpload`: 8 MB pages per frame slot. Volatile buffers are read where they were written; dynamic ones are copied like static ones. |
| Textures: 2D, 3D, cube, arrays, mips, BC formats, uploads | Done | `GFXD3D12Image`: committed resources in the shader-read state, a view in a CPU-only SRV heap (65536 slots), uploads through `GetCopyableFootprints` and `CopyTextureRegion`, readback for `copyToBmp`. RGBA byte order as on Vulkan; 32-bit DDS data has red and blue swapped at load. A bitmap's missing mips are built on the CPU (no `GenerateMips`); `generateMipMaps` draws them on the GPU (row "Mip generation after rendering"). |
| Format support (`CheckFeatureSupport`) | Done | `getFormatSupport`; `selectSupportedFormat` as D3D11; render targets in an unsupported format fall back to RGBA8 |
| Descriptor heaps: CBV/SRV/UAV, sampler, per-draw tables | Done | Texture views are copied at draw time into a shader-visible page of 65536 per frame slot; a full page adds another and rebinds the heaps, never a flush. Sampler sets are deduplicated in a 2048-entry heap. Unbound units read a null view of the kind the shader declares (2D, 2D array, 3D, cube, cube array; `63d478700`, found by GPU-based validation), unset constant buffers a zeroed 64 KB buffer. |
| Root signature for the engine's register layout | Done | One 1.0 signature: root CBVs b0-b3 for VS, PS and GS, and t0-t15 / s0-s15 tables visible to every stage. The bindless tables and addressable memory are read through `ResourceDescriptorHeap` (both signatures index the heap directly), not through ranges in the signature. |
| HLSL to DXIL with DXC, reflection, constant handles | Done | `vs/ps/gs_6_0`, `TORQUE_D3D12=1`; `ID3D12ShaderReflection` gives the buffers, constants, sampler registers and each texture unit's dimension. Compute shaders: milestone 4. |
| Constant buffers (per-frame ring, D3D11 layout) | Done | Each `activate` copies the buffers into upload memory and sets root CBVs b0-b3 per stage |
| Pipeline state objects from state block, vertex format and shader; cache | Done | Cached by shader, input layout, state block, topology type and target formats. Blending is turned off for targets that cannot blend. Depth is off until a depth buffer is bound (milestone 3). |
| Vertex declarations to input layouts | Done | D3D11's semantics; stream 1 is per-instance when instancing |
| `drawPrimitive`, `drawIndexedPrimitive`, instancing | Done | Volatile vertex data written in the other frame slot is copied forward, as D3D11 keeps it until the next lock |
| Timestamp queries (GPU timers, `getFrameTiming`) | Done | `gfxD3D12GpuTimer.cpp`: a timestamp query heap and a readback buffer per frame slot, as on Vulkan. Sections, the whole frame and each acceleration structure build; `present` resolves the frame's queries before its last submit, and they are read after the slot's fence wait |
| Occlusion queries | Done | `GFXD3D12OcclusionQuery`: 4 slots in a `D3D12_QUERY_HEAP_TYPE_OCCLUSION` heap, each resolved into a readback buffer as it ends and tagged with the fence value of its command list. As on Vulkan, a blocking `getStatus` returns the newest result the GPU has finished instead of waiting on the frame in flight. One query runs at a time; the device ends it before closing the list. Pacific: real sample counts, about a quarter of reads occluded, debug layer silent. |
| Debug events (PIX markers) | Done | `enterDebugEvent`/`leaveDebugEvent`/`setDebugMarker` call the command list's `BeginEvent`/`EndEvent`/`SetMarker` with the pix3.h event record (`WINPIX_EVENT_PIX3BLOB_VERSION`: header, colour, ANSI name), written without WinPixEventRuntime. Seen in a PIX 2612.02 capture of Pacific RT: 68 named events in the frame, nested as the engine opens them. A list closes with its open events ended and the next list begins them again. Pacific RT: about 67 events a frame, debug layer silent, 132 fps. GPU captures from a script: start with `TORQUE_D3D12_PIX=1` (loads PIX's `WinPixGpuCapturer.dll` before the device is made) and call `pixCaptureFrames(file, frames)`. Each GPU timer section is also an event of its name (`83df22851`), so every RT pass shows in PIX. |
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

Windows 11, RTX 5060 (`WORKLIST.md` Phase 7, 2026-12-17): all 11 levels pass with the debug layer and with GPU-based validation, with no messages. With time frozen, pixels match Vulkan within a mean difference of 3.8 (out of 255) on every level and view. Frame times: 27.1 against Vulkan's 28.6 ms summed over the levels in raster, 37.6 against 39.1 ms with RT. PIX captures name every RT pass.

## Compared with D3D11 and Vulkan

| Area | D3D11 | Vulkan | D3D12 |
|---|---|---|---|
| Ray tracing, path tracer | No | Yes | Yes |
| Compute skinning | Yes (DirectCompute) | Yes | Yes |
| Shaders | FXC, SM 5.0 | DXC to SPIR-V | DXC to DXIL, SM 6.6 (`vk::RawBufferLoad` rewritten to `ResourceDescriptorHeap`) |
| Mip generation after rendering | `GenerateMips` | Yes | Drawn level by level; 3D, depth and non-renderable formats skipped with a warning |
| MSAA render-target textures | Yes | Yes | No |
| Exclusive full screen | Yes | No (borderless) | No (borderless) |
| Pipeline cache on disk | n/a | Yes | No (built at first use each run) |
| Memory | Driver | VMA | Committed resources and own pools |
| Fences (`GFXFence`) | Queries | Real | Report "processed" |
| Debug tools | Debug layer | Validation layers | Debug layer, GPU-based validation, DRED, PIX events and captures |

## Not done

* Other GPUs: the 2080 Ti, AMD RX 6000 or newer, Intel Arc; and a real GPU that fails the gate (tested so far by forcing the gate off).
* A D3D12 failure after enumeration (in `init`) stops with a message instead of trying D3D11.
* MSAA, exclusive full screen, a pipeline cache on disk, real `GFXFence`s, D3D12MA.