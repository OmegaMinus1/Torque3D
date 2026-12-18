# Vulkan GFX device: completeness against D3D11 and GL

Date: 2026-12-09. Branch: `vulkan/m0-shader-prep`.

This compares `Engine/source/gfx/Vulkan` with the reference backends `gfx/D3D11` and `gfx/gl`. It covers every virtual in `GFXDevice` (`gfxDevice.h`) and in the other abstract GFX classes (`GFXTextureManager`, `GFXTextureObject`, `GFXTarget` / `GFXWindowTarget` / `GFXTextureTarget`, `GFXCubemap` / `GFXCubemapArray`, `GFXTextureArray`, `GFXShader` / `GFXShaderConstBuffer` / `GFXShaderConstHandle`, `GFXStateBlock`, `GFXOcclusionQuery`, `GFXFence`, `GFXCardProfiler`, `GFXVertexBuffer`, `GFXPrimitiveBuffer`, `ScreenShot`, `GFXResource`). It also covers the capabilities D3D11 and GL implement behind those interfaces.

Everything here comes from reading the code. Nothing was built or run for this document. "Done" means the code path exists and is complete as far as reading can tell. "Unverified" means the code exists but whether it works needs a runtime test, which the row names.

Legend: **Done** / **Partial** (what is missing is stated) / **Missing** / **N/A** (not applicable to Vulkan, or no backend implements it) / **Unverified**.
In the D3D11 and GL columns: Yes = implemented, No = not implemented, Part = partly.

## Summary

| Status | Count |
|---|---|
| Done | 94 |
| Partial | 0 |
| Missing | 0 |
| N/A | 4 |
| Unverified | 1 |
| **Total parity rows** | **99** |

The Vulkan backend also implements features that neither D3D11 nor GL has. They are listed separately at the end and are not counted above.

Comments in `Engine/source/gfx/Vulkan`: there are no `TODO`, `FIXME`, `XXX` or `HACK` comments. No function body is a "not implemented" stub. No empty override matters for parity.

---

## A. Device lifecycle and adapters

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| Lifecycle | Adapter enumeration | Yes | Yes | Done | `gfxVulkanDevice.cpp: GFXVulkanDevice::enumerateAdapters`. Needs Vulkan 1.3 with dynamicRendering, synchronization2, timelineSemaphore and scalarBlockLayout (`isDeviceSuitable`). Returns nothing in `TORQUE_TESTS_ENABLED` builds. |
| Lifecycle | Device init | Yes | Yes | Done | `GFXVulkanDevice::init`, `_createInstance`, `_createDevice`, `_createFrameSlots`. Calls `AssertISV` on failure. |
| Lifecycle | preDestroy / shutdown | Yes | Yes | Done | `GFXVulkanDevice::preDestroy` (waitIdle, drops generic shaders) and `_destroy` (zombifies the remaining resources, `mTextureManager->kill()`, frees pools and the device). |
| Lifecycle | enumerateVideoModes | Yes | Yes | Done | `GFXVulkanDevice::enumerateVideoModes` uses SDL modes, display 0 only (`enumerateSDLVideoModes`). |
| Lifecycle | getAdapterType / getShaderLanguage | Yes | Yes | Done | `gfxVulkanDevice.h`: `Vulkan`, `GFXShaderLanguage_HLSL`. |
| Lifecycle | Card profiler (strings, VRAM, maxTexture*, autoMipMapLevel, _queryFormat) | Yes | Yes | Done | `gfxVulkanResources.cpp: GFXVulkanCardProfiler::setupCardCapabilities`, `_queryFormat`. `_queryCardCap` returns false, as on D3D11 and GL. |
| Lifecycle | Device-loss handling | Part (AssertFatal on DXGI_ERROR_DEVICE_REMOVED/RESET in present) | No | Done | The first `VK_ERROR_DEVICE_LOST` from any `VK_CHECK` is logged once, with the failing call, and the engine is asked to quit (`_vkReportFailure`, `gfxVulkanDevice.cpp`); later failures are not logged. No assert dialog, so unattended runs end too. Nothing recovers, as on D3D11. |
| Lifecycle | zombify / resurrect for device reset | Yes | Yes | N/A | Vulkan resources survive mode changes. `zombify()` frees objects only at device teardown, and every Vulkan `resurrect()` is empty (e.g. `gfxVulkanTexture.h`, `gfxVulkanBuffer.h`). `_freeTexture(zombify=true)` does nothing on purpose (`gfxVulkanTexture.cpp: GFXVulkanTextureManager::_freeTexture`). |
| Lifecycle | Validation layer, object names | not checked | not checked | Done | `validationRequested`, `_debugCallback`, `setObjectName` (whenever `VK_EXT_debug_utils` is available; the messenger only with validation). Validation errors are counted (`getValidationErrorCount`). With the best-practices setting on (or `$pref::Video::vulkanPerformanceWarnings`), performance messages print as warnings, not counted. |
| Lifecycle | interpretDebugResult | Yes | No (stub) | **Done** | Returns `vkResultToString` for the VkResult. |

## B. Frames and presentation

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| Frame | beginSceneInternal / endSceneInternal | Yes | Yes | Done | `GFXVulkanDevice::beginSceneInternal/endSceneInternal`. Recording starts lazily (`_beginFrame`). |
| Frame | Frames in flight | Yes (driver) | Yes (driver) | Done | `FramesInFlight = 2`. Each frame slot has a fence, transient/uniform rings and descriptor pools (`_beginFrame`, `submitFrame`). |
| Present | GFXWindowTarget::present | Yes | Yes | Done | `gfxVulkanTarget.cpp: GFXVulkanWindowTarget::present`. Still submits when nothing was acquired (minimized). |
| Present | Swapchain recreate on resize / OUT_OF_DATE / SUBOPTIMAL | Yes | Yes | Done | `acquireImage`, `_createSwapchain`. |
| Present | Fullscreen / resolution change (resetMode) | Yes (DXGI) | Yes (SDL) | Done | `GFXVulkanWindowTarget::resetMode`. SDL handles the window and the swapchain follows its size. No exclusive fullscreen, same as GL. |
| Present | Minimized window | Yes | Yes | Done | `acquireImage` returns false when the extent is 0 or the window is minimized. |
| Present | VSync / present modes | Yes | Yes | Done | FIFO when vsync is on. Without it, MAILBOX then IMMEDIATE (`$Video::vulkanImmediatePresent` reverses that order). Toggling recreates the swapchain (`acquireImage`). |
| Present | sRGB back buffer | Yes | Yes | Done | `_createSwapchain` picks B8G8R8A8/R8G8B8A8_SRGB with SRGB_NONLINEAR. |
| Present | Multiple windows / canvases | Yes | Yes | **Done** | One surface and swapchain per window (`allocWindowTarget`); `submitFrame` waits on every pending acquire (up to 8). The default depth buffer is the first window's (`getDefaultDepthImage`). Verified on AMD (2026-12-10, `T3D-Demos/scripts/multiwin.tscript`): a second GuiCanvas with its own GameTSCtrl over Pacific, opened, resized, closed and reopened twice with validation on, 0 errors over 4048 frames. On Wayland the second window stays 1024x720 whatever `setVideoMode` asks for, on GL too, so that is the window layer, not Vulkan. |
| Present | Window target resolveTo (copy back buffer) | Yes | Yes | Done | `GFXVulkanWindowTarget::resolveTo` via `GFXVulkanCopyToTexture`, which blits when the formats differ. |
| Readback | Screenshot (`_captureBackBuffer`) | Yes | Yes | Done | `GFXVulkanScreenShot` → `captureBackBuffer`. `present()` records the copy when `gScreenShot->isPending()` (`_recordCapture`). Output is RGB8, as on D3D11 and GL. |
| Readback | Tiled screenshots (view matrix in setClipRect) | Yes | Yes | Done | `GFXVulkanDevice::setClipRect` transforms by the view matrix, as D3D11 does. |

## C. Render targets

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| RT | Multiple render targets (MRT) | Yes (reports 8) | Yes (reports GL max) | **Done** | `GFXVulkanTextureTarget::getAttachments` fills Color0..Color5 (`MaxColorAttachments = 6`); `getNumRenderTargets()` reports 6, or fewer if the device's `maxColorAttachments` is lower. |
| RT | Depth attachment, `sDefaultDepthStencil` | Yes | Yes | Done | `attachTexture` marks `defaultDepth`. `getAttachments` drops the default depth when a colour target is larger than the window's depth buffer, so the target renders without depth rather than being clipped. |
| RT | Cubemap face targets | Yes | Yes | Done | `GFXVulkanTextureTarget::attachTexture(RenderSlot, GFXCubemap*, face, mip)`. |
| RT | Texture-array / cube-texture slice (faceIndex) | Yes | Yes | Done | `attachTexture(..., faceIndex)` → `s.layer`. |
| RT | Render to a mip level | Yes | Yes | Done | `_fillAttachment` → `getAttachmentView(mip, layer)`. |
| RT | 3D texture slice targets (zOffset) | No | Yes | Done | Volume render targets are created `VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT`; `attachTexture` takes `zOffset` as the slice and renders through a 2D view of it (`getAttachmentView`). Layout changes cover the whole mip. `resolveTo` from a slice isn't supported (warning). Checked 2026-12-10 with a temporary hook: four slices of a 16×16×4 target cleared to four colours read back distinct, 0 validation messages. Nothing shipped attaches a slice; only GL had this. |
| RT | Mip generation after rendering (genMips) | Yes | Yes | Done | `GFXVulkanTextureTarget::deactivate` → `generateMipMaps`. |
| RT | Texture target resolveTo | Yes | Yes | Done | `GFXVulkanTextureTarget::resolveTo`. |
| RT | MSAA textures / targets and `resolve()` | Part (MSAA textures via antialiasLevel; back buffer 1x) | No | Done | A 2D render-target texture made with an antialias level gets a multisampled render image of the nearest supported count (`GFXVulkanTextureObject::getRenderImage`), as D3D11 gets an MSAA surface; targets draw into it and `resolve()` resolves it into the texture with `vkCmdResolveImage` (D3D11 copies with `CopySubresourceRegion`, which can't resolve). `resolveTo` resolves first. Pipelines key on the sample count; attachments of differing counts are left out with a warning. Depth isn't resolved (as on D3D11). Checked 2026-12-10 with a temporary hook: a triangle edge resolves to 128 at 4x and 96 at 8x, 0 validation messages. The engine never asks for it: nothing passes an antialias level and SDL makes the back buffer 1x. |
| RT | clear (colour/depth/stencil, whole target) | Yes | Yes | Done | `GFXVulkanDevice::clear` (vkCmdClearAttachments over the scope extent). Stencil is cleared only when the format has stencil. |
| RT | clearColorAttachment | Yes | Yes | Done | `GFXVulkanDevice::clearColorAttachment`. |
| RT | copyResource (cube face → 2D) | Yes | Yes | Done | `GFXVulkanDevice::copyResource`. |

## D. Textures

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| Texture | 2D create and load from GBitmap | Yes | Yes | Done | `GFXVulkanTextureManager::_createTextureObject`, `_createImage`, `_loadTexture(GBitmap*)`. Mips below the top level are built on the GPU. |
| Texture | DDS load (incl. BC, cubemap DDS) | Yes | Yes | Done | `_loadTexture(DDSFile*)` swaps R and B for 32-bit DDS (`ddsNeedsRedBlueSwap`). Cube DDS goes through `GFXVulkanCubemap::initStatic(DDSFile*)` with `zUpFaceIndex`. |
| Texture | Colour formats: 8/16/32/64/128-bit, float, sRGB, BC1–BC5, BC1–3 sRGB | Yes | Yes | Done | `gfxVulkanFormats.cpp: GFXVulkanInitFormats`. A8 uses a view swizzle; RGB8 is stored as RGBA8 (`expandRGB`). `GFXFormatA4L4` and `GFXFormatR5G5B5X1` have no mapping, and D3D11 has none for them either. |
| Texture | Depth formats (D16, D24X8, D24S8, D24FS8, D32, D32FS8X24) | Yes (no D24FS8) | Yes | Done | D24S8 falls back to D32_SFLOAT_S8 where unsupported (AMD) (`GFXVulkanInitFormats`). A sampled depth view reads depth (`GFXVulkanImage::create`). |
| Texture | 3D (volume) textures | Yes | Yes | Done | `_createImage` (depth > 0 → VIEW_TYPE_3D) and `_loadTexture(void* raw)`, which is the only volume upload path, as on D3D11. |
| Texture | Cubemaps (static faces, DDS, dynamic) | Yes | Yes | Done | `gfxVulkanTexture.cpp: GFXVulkanCubemap::initStatic` ×2, `initDynamic`, `generateMipMaps`, `setToTexUnit`. |
| Texture | Cubemap arrays | Yes | Yes | Done | `GFXVulkanCubemapArray::init` ×2, `updateTexture`, `copyTo`. Needs the `imageCubeArray` feature (enabled when present). |
| Texture | Texture arrays | Yes | Yes | Done | `GFXVulkanTextureArray::init` zeroes every layer and mip; `_setTexture`. |
| Texture | Mip generation | Yes | Yes | Done | `GFXVulkanImage::generateMips` (blit chain). It returns without making mips for formats that can't be blitted with linear filtering. `_queryFormat` reports autogen off for those formats. |
| Texture | lock / unlock | Yes (write-only staging map) | Yes | Done | `GFXVulkanTextureObject::lock/unlock` is write-only, like D3D11's `D3D11_MAP_WRITE`. It uploads on unlock. |
| Texture | copyToBmp / readback | Yes | Yes | Done | `GFXVulkanTextureObject::copyToBmp` → `GFXVulkanImage::readback`. Handles RGBA8/sRGB/RGB8/BGRA8/RGBA16F, cube faces and mips. It blocks (`flushAndWait`), as D3D11's Map does. |
| Texture | copyTo / updateTextureSlot | Yes | Yes | Done | `GFXVulkanTextureObject::copyTo`, `updateTextureSlot`. |
| Texture | _refreshTexture / _freeTexture | Yes | Yes | Done | `GFXVulkanTextureManager::_refreshTexture`, `_freeTexture`. |
| Texture | selectSupportedFormat | Yes | Yes | Done | `GFXVulkanDevice::selectSupportedFormat` checks format features. |
| Texture | Unbound texture units read zero | Yes | Yes | Done | `_createDummyResources` creates zero-filled 1×1 images per view type. Used in `GFXVulkanShader::bindResources`. |

## E. Shaders

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| Shader | Compile path (HLSL → SPIR-V via DXC, #include) | Yes (FXC) | Yes (GLSL) | Done | `gfxVulkanShaderCompiler.cpp: GFXVulkanShaderCompiler::compile` with `IncludeHandler`. Needs the DXC library at run time (`isAvailable`). |
| Shader | Macros (global, per-shader, TORQUE_SM, TORQUE_VULKAN) | Yes | Yes | Done | `GFXVulkanShader::_init`. `TORQUE_RAY_QUERY` switches the profiles to SM 6.5 (`_loadStage`). |
| Shader | Compiled-shader cache | Yes (.tso) | No | Done | `_loadStage` keeps `<name>_<hash>.spv` next to the source and checks its modification time against the source. |
| Shader | Vertex and pixel shaders | Yes | Yes | Done | `_loadStage`, `_reflectResources`, `_linkStages` (matched by semantic). |
| Shader | Geometry shaders | Yes | No | Done | Stage is wired into `_createPipeline`. The `geometryShader` feature is enabled when present, but nothing checks it before using a GS. |
| Shader | Constants: float/int/uint/bool scalars and vectors, arrays | Yes | Yes | Done | `GFXVulkanShaderConstBuffer::set` overloads, `_internalSet`. Reflection in `constTypeFromReflection`. |
| Shader | Matrix constants (2x2, 3x3, 3x4, 4x3, 4x4, arrays) | Yes | Yes | Done | `set(MatrixF)`, `set(MatrixF*, arraySize)`, `_setMatrix`. `getAlignmentValue` has no Float3x4 case and asserts (`gfxVulkanShader.cpp:1478`); D3D11 has the same gap. |
| Shader | Sampler-register constants | Yes | Yes | Done | `set(handle, S32)` ignores samplers, as D3D11 does (registers are fixed in HLSL). |
| Shader | Instancing constants | Yes | Yes | Done | `GFXVulkanShader::_buildInstancingShaderConstantHandles`. |
| Shader | Reload (const buffers follow, pipelines dropped) | Yes | Yes | Done | `_init` → `onShaderReload`; `GFXVulkanDevice::releaseShaderPipelines`. |
| Shader | Resource kinds bound | cbuffer/Texture/Sampler | uniforms/samplers | Done | Binds uniform buffers, sampled images, samplers, RWTexture2D (u0–u7) and acceleration structures. Anything else (e.g. StructuredBuffer, RWTexture3D) logs "doesn't bind yet" (`gfxVulkanShader.cpp:906`). D3D11 doesn't bind those either. |
| Shader | Generic (fixed-function) shaders | Yes | Yes | Done | `GFXVulkanDevice::setupGenericShaders` uses the same HLSL files as D3D11. `GSTargetRestore` asserts on all three backends. |
| Shader | getDisassembly | No | No | N/A | No backend overrides it. |

## F. State blocks

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| State | Blend factors and ops (incl. min/max, SrcAlphaSat) | Yes | Yes | Done | `kBlendFactors`, `kBlendOps`, `alphaFactor` in `gfxVulkanDevice.cpp`, used in `_createPipeline`. |
| State | Separate alpha blend | Yes | Yes | Done | `_createPipeline`. |
| State | Colour write mask | Yes | Yes | Done | `_createPipeline`. |
| State | Blend across MRT | Yes (same blend for all) | Yes | Done | The same blend applies to every target. Formats without `COLOR_ATTACHMENT_BLEND` draw unblended (`_createPipeline`). |
| State | Depth test, write, func | Yes | Yes | Done | `_createPipeline`. Disabled when the scope has no depth attachment. |
| State | Depth bias (constant + slope) | Yes | Yes | Done | `zBias` is a fraction of the depth range in D24 steps, as on D3D11 and GL. With `VK_EXT_depth_bias_control` (float representation) the constant factor is passed in depth units, so it means the same on D24S8 and on AMD's D32_SFLOAT_S8 stand-in. Without the extension it is scaled by 2^24−1, exact for D24 only. |
| State | Depth clip off when the z test is off | Yes | not checked | Done | `depthClampEnable` when `!zEnable` and the `depthClamp` feature is present. |
| State | Stencil (ops, func, read/write masks, ref) | Yes | Yes | Done | `_createPipeline` sets back = front, as D3D11 does. The reference is dynamic (`_prepareDraw`). Only applies when the depth format has stencil. |
| State | Cull modes | Yes | Yes | Done | `_createPipeline` uses a negative-height viewport and clockwise front faces, the D3D convention. |
| State | Fill mode wireframe / point | Yes (no point) | Yes | Done | Needs the `fillModeNonSolid` feature. Without it the fill is silently solid. |
| State | Alpha test (`alphaTestEnable`) | No (shader) | No | N/A | Ignored, as on D3D11; shaders do the test. |

## G. Samplers

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| Sampler | Min/mag/mip filters incl. None | Yes | Yes | Done | `GFXVulkanDevice::getSampler`. A mip filter of None clamps maxLod to 0.25. |
| Sampler | Address modes incl. MirrorOnce | Yes | Yes | Done | MirrorOnce needs `samplerMirrorClampToEdge`; without it, it falls back to mirrored repeat (`gfxVulkanDevice.cpp:2345`). |
| Sampler | Border colour | Yes (arbitrary) | Yes | **Done** | Transparent black, opaque black and opaque white use the core colours. Any other colour uses `VK_EXT_custom_border_color` when the device has it (with `customBorderColorWithoutFormat`, up to `maxCustomBorderColorSamplers`), converted as D3D11 does. Without it the nearest core colour is used and a warning is logged once. |
| Sampler | Comparison samplers | Yes | Yes | Done | `compareEnable` when `samplerFunc != GFXCmpNever`. |
| Sampler | Anisotropy | Yes | Yes | Done | Needs the `samplerAnisotropy` feature. Also on when `maxAnisotropy > 1` with linear min filter, the GL behaviour. |
| Sampler | LOD bias | Yes | Yes | Done | `mipLodBias`. minLod 0, maxLod unclamped, as D3D11. |

## H. Geometry and draws

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| Buffers | Vertex buffers: static, immutable, dynamic, volatile | Yes | Yes | Done | `gfxVulkanBuffer.cpp: GFXVulkanBufferStorage::init/lock/unlock/getBinding`. Static is device-local with staged copies; dynamic is a shadow copy re-uploaded per frame; volatile is per-lock transient memory. |
| Buffers | Index buffers (16-bit), all types | Yes | Yes | Done | `GFXVulkanPrimitiveBuffer`; `drawIndexedPrimitive` uses `VK_INDEX_TYPE_UINT16`. |
| Buffers | Lock modes (sub-range, re-lock after drawing in the same frame) | Yes | Yes | Done | `GFXVulkanBufferStorage::unlock` copies inline with barriers when the buffer was already drawn from this frame. |
| Input | Vertex declarations by semantic; missing inputs read zero | Yes | Yes | Done | `allocVertexDecl`; `_createPipeline` matches by semantic and points missing inputs at a dummy zero binding. |
| Input | Multiple vertex streams | Yes | Yes | Done | `_prepareDraw` binds each stream with `vkCmdBindVertexBuffers2` and dynamic strides. |
| Input | Instancing / setVertexStreamFrequency | Yes | Yes | Done | `setVertexStreamFrequency` (stream 0 = instance count). Stream 1 is per-instance when the format has instancing, as on D3D11. |
| Draw | Primitive types (point, line list/strip, tri list/strip) | Yes | Yes | Done | `toVkTopology`, with dynamic topology. Points are 1 px through `VK_KHR_maintenance5` (shaders from HLSL never write a point size, which core Vulkan leaves undefined); without it a warning is logged at start-up. Checked 2026-12-10: a `GuiGraphCtrl` point plot lights 199 pixels on Vulkan, 200 on GL. |
| Draw | drawPrimitive / drawIndexedPrimitive (base vertex) | Yes | Yes | Done | `GFXVulkanDevice::drawPrimitive`, `drawIndexedPrimitive`. |
| Raster | Viewport | Yes | Yes | Done | `_prepareDraw` flips Y with a negative-height viewport. |
| Raster | Clip rect / scissor | Yes | Yes | Done | `setClipRect` sets the viewport and an ortho projection, as on D3D11. The scissor always covers the whole target, matching D3D11's scissor-off. |
| Draw | getMaxDynamicVerts / Indices | Yes | Yes | Done | `gfxVulkanDevice.h`. |
| Draw | getFillConventionOffset | Yes | Yes | Done | Returns 0, as D3D11 and GL. |

## I. Queries, synchronisation, profiling, debugging

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| Query | Occlusion queries | Yes | Yes | Done | `gfxVulkanQueryFence.cpp: GFXVulkanOcclusionQuery`. By default a blocking `getStatus(true)` returns the newest result from a frame that has already completed, a frame older than D3D11's busy-wait on `GetData`, which keeps the CPU and GPU overlapped. `$pref::Video::vulkanOcclusionWait` makes it wait for the newest query as D3D11 does (submitting its frame when no target is rendering). Ending a rendering scope (a render target change) ends any open query (`endActiveQueries`), and only one query can be active at a time. |
| Sync | Fences (createFence) | Yes (`GFXD3D11QueryFence`) | Part (Apple fence, else GFXGeneralFence) | Done | `GFXVulkanFence` (`gfxVulkanQueryFence.cpp`) records the frame it was issued in; `getStatus` checks that frame's submit fence, `block()` waits on it (`waitForFrame`), submitting the frame first if it is still being recorded and no target is rendering. Used by `GuiCanvas` when `$pref::Video::defaultFenceCount` > 0. |
| Profiling | GPU timers | No | Part (`TORQUE_BASIC_GPU_PROFILER`) | Done | `gfxVulkanGpuTimer.cpp`: `beginGpuTimer`, `endGpuTimer`, `getGpuTimerMs`, `getFrameTiming` (timestamp queries, 16-frame mean). |
| Debug | Debug events / markers (enterDebugEvent, leaveDebugEvent, setDebugMarker) | Yes (D3DPERF) | Yes (KHR_debug / EXT_debug_marker) | Done | `vkCmdBegin/End/InsertDebugUtilsLabelEXT` in the frame's command buffer (`gfxVulkanDevice.cpp`). `VK_EXT_debug_utils` is on whenever the loader has it, so captures are labelled with validation off. Labels still open at submit are closed there; events outside a frame are skipped. |

## K. Miscellaneous

| Area | Feature | D3D11 | GL | Vulkan status | Notes / where |
|---|---|---|---|---|---|
| Misc | Stereo rendering (side-by-side / separate) | (engine-level) | (engine-level) | N/A | Stereo lives in `GFXDevice` and the render code (viewports, `mStereoTargets`); neither reference backend has stereo code. Vulkan provides the viewports and targets it uses. Not run here. |
| Misc | GFXDrawUtil needs (volatile VBs, generic shaders, clip rect, A8 font textures, line lists) | Yes | Yes | Done | All of these are covered by the rows above. |
| Misc | Resource tracking (listResources, describeSelf) | Yes | Yes | Done | Each resource registers with the device and overrides `describeSelf` where the base doesn't supply one. |
| Platform | Windows build and surface | Yes | Yes | **Unverified** | The surface comes from `SDL_Vulkan_CreateSurface` (`_createSurface`), so it needs the SDL window manager. Project notes say only AMD on Linux has been tested so far. Confirm with a Windows build plus NVIDIA and Intel runs. |

---

## Vulkan-only features (beyond D3D11/GL; not counted)

These implement virtuals added to `gfxDevice.h` on this branch. `git diff development...HEAD -- Engine/source/gfx/gfxDevice.h` adds 21 `virtual` lines. D3D11 and GL inherit no-op defaults.

| Feature | Vulkan status | Where |
|---|---|---|
| Compute dispatch, storage images (RWTexture2D u0–u7) | Done | `GFXVulkanDevice::dispatch`, `setStorageTexture`, `_getComputePipeline`. Needs `shaderStorageImageWriteWithoutFormat` and `shaderStorageImageReadWithoutFormat` (the compiler declares both); a storage format without the read/write-without-format format bits logs a warning. |
| Storage buffers by device address, per-frame storage | Done | `gfxVulkanStorageBuffer.cpp: createStorageBuffer`, `allocFrameStorage`, `storageBufferBarrier`. |
| Bindless texture table (2D + cube) | Done | `_createBindless`, `registerBindless`, `releaseBindless`, `getBindlessIndex`. |
| Acceleration structures + ray query | Done | `gfxVulkanAccelStructure.cpp` (build, update, compaction, stats). |
| Ray tracing pipelines | Not enabled | `gfxVulkanDevice.cpp:775`: `rayTracingPipeline = false; // not enabled until an effect needs it`. |
| Hair curves (linear swept spheres) | Step 1 done | `VK_NV_ray_tracing_linear_swept_spheres` (with the pipeline extension it depends on, not its feature), `RayTracingCaps::curves`, `$pref::Video::RT::curves`. `GFXAccelGeometryDesc::Curves` builds in `prepareBottomInput` (successive indexing, chained end caps). `HairStrands` (a procedural fur ball) is traced as `RTSceneManager::KindCurve`; the raster draws its strands as lines into the G-buffer. See "Hair (RTXCR-style)" below. |

## Hair (RTXCR-style)

Hair and fur traced as NVIDIA's RTX Character Rendering does it: strands as linear swept spheres the hardware intersects, shaded with a fibre BSDF. Written from the papers (Chiang et al. 2016 hair scattering; d'Eon's far-field model), not from the RTXCR SDK, whose code licence doesn't allow it in this repository.

1. Done: curves on Vulkan. The device enables swept spheres where the GPU has them (RTX 50 here); bottom-level structures take curve geometry; `HairStrands` is a test object; the scene manager traces it as `KindCurve`; `rtGetSurface` decodes a hit into a round surface (place along the segment, normal leaning by its taper). Swept sphere hits commit as their own kind, not `COMMITTED_TRIANGLE_HIT`, so every trace site takes any committed hit. Hair shades with the standard surface model for now. Tested on the RTX 5060: 40,000 strands path traced, 0 validation errors; a scene without hair renders byte-identical, raster and path traced.
2. Done: a hair BSDF in the path tracer (`rtHair.hlsl`, included by `rtPathTraceC.hlsl` alone, so the RT lighting shaders don't change). Chiang et al. 2016: R, TT, TRT and the residual; absorption from the hair's colour by their fit; longitudinal roughness (`HairStrands.roughness`, the material's roughness) and azimuthal roughness (`azimuthalRoughness`, kept in the material's metalness); a fixed 2-degree cuticle tilt; index 1.55. The sun and local lights (`rtLocalLightRadiance`) light hair from every side; the light pass's record keeps the fibre direction for hair in place of Ng; bounces sample the BSDF and count as neither diffuse nor glossy (Russian roulette ends them); the GI cache is skipped for hair. Direct light on hair takes the scale the engine's lights have for diffuse surfaces (pi squared over 2). Tested on the RTX 5060: front lit and backlit (the TT rim), 0 validation errors; a scene without hair path traces identical to the shaders before. In RT mode (not path traced) hair surfaces read the azimuthal roughness as metalness; fixed since: `rtGetSurface` zeroes metalness on hair unless the shader defines `RT_HAIR_BSDF` (only the path tracer does), so GI and reflections light hair as a rough dielectric. The path tracer's SPIR-V is byte-identical (all three stages); in RT mode the hair itself comes out slightly brighter, nothing else changes, 0 validation errors.
3. Done: hair as triangles on every device, the default (Vulkan on any vendor, D3D12, Metal once its RT lands): each segment two crossed ribbons through its axis, square to each other, 10% wider than the strand (two ribbons show 0.71 to 1 of their width from the side, 0.90 on average), their frame carried along each strand so segments meet edge to edge. Four triangles a segment, each with its segment's hit record, so the hit data and decode are the curves'. A ribbon's hit lies inside the strand: `rtGetSurface` gives its distance from the axis over the radius (`fibreOffset`), and the path tracer turns that into the round strand's normal where the ray crossed it (`rtHairViewNormal`; seen across the strand every point of the ray inside it is equally far off the axis, so Chiang's h comes out exact). The instance hits both faces (`cullDisable`): shadow rays cull back faces, and without it a sector of the hair let sunlight through. Swept spheres stay behind `$pref::Video::RT::hairCurves` (default off) where the device has them. `$pref::Video::RT::hairRibbonStep` (1-8, default 1) traces ribbons with one segment for every N of each strand's, its tip kept; curves and raster lines keep them all. Measured on the 40,000-strand ball (10 segments a strand; structures compacted, as all are that aren't updated in place: ribbons 94.5 MB built, 45.6 MB compacted): step 1 45.6 MB, 5.9 ms build, 7.14 ms path trace; step 2 23.0 MB, 3.0 ms, 7.24 ms; step 3 18.5 MB, 2.5 ms, 7.45 ms (curves 19.5 MB, 2.6 ms, 6.75 ms; no hair 4.52 ms). Step 2 looks the same as step 1 at 1.2 m and 3 m. On the RTX 5060 (40,000 strands, front lit and backlit) ribbons and curves render alike, within 0.5% in brightness; 0 validation errors; a scene without hair path traces identical to before. D3D12 needs no shader work for it, only its device building the triangles as it builds any mesh's: untested there yet.
4. Hair from assets. Done: `HairStrands.hairFile` reads Cem Yuksel's `.hair` format (strands' segment counts, points, thickness as diameters; `fileScale` to metres, `fileYUp`), and `writeHairFile()` writes one. Mounted on a shape (`%shape.mountObject(%hair, 0, offset)`) with `attachNode` naming a node ("head"), the client places the hair on that node as the shape was last posed, every frame (`advanceTime`, and again as it draws): the same pose the ray traced copy of a skinned shape takes, so hair and head stay together in raster and traced views. No structure rebuild: the hair's instance moves. Tested on the RTX 5060: a 30,000-strand file on the Playerbot's head, the bot moved 0.6 m and turned 60 degrees, the hair stayed on it in raster and path traced views, 0 validation errors. And under a playing animation: on the `.ma` loader's test column, a fur ball mounted half a metre out along `joint2`'s x axis (`attachNode = "joint2"`) swung 45 degrees with the joint as the column's sequence bent it, held straight and bent (raster and path traced) and while it played (raster), 0 validation errors. Done too: `skinned` strands. Mounted on a skinned shape, each strand takes the bone weights (up to four) of the skin vertex nearest its root, found with the skin posed at rest (`TSShape::getNodeWorldTransform`: a skin's bind vertices sit in its mesh's own space, before the shape's axis turn), and keeps its points in that skin space. Each frame (`advanceTime`, the pose the ray traced skins take) the strand moves as one by its root's blend of bones, so strands either side of a joint part the way the skin does; the raster's lines move with it; the ray traced structure is refit (rebuilt every `$pref::Video::RT::skinRebuildInterval` refits) and the points go up per frame for shading. A pose unchanged since the last frame (bones equal) skins nothing and refits nothing. Tested on the RTX 5060 with the `.ma` loader's test column (two joints; its sequence bends the top 45 degrees): a fur ball on the top followed the bend and one on the base stayed, raster and path traced, 0 validation errors. Cost, two balls of 12,000 strands (8 segments): 9.6 ms of CPU a frame moving (4.7 ms of it the refit's upload, which sends the unchanged indices again), 1.8 ms posed still (the points sent again), 0.26 ms GPU refit. Refits since send only positions (Vulkan): a structure built with `allowUpdate` keeps its indices and curve radii in a buffer of its own, and `updateBottomAccel` points at them, for skinned meshes too; moving hair went to 6.3 ms of CPU a frame (the refit's upload 2.0 ms), images as before, a no-hair path trace of the skinned column within the run-to-run noise of the old code. D3D12 and Metal still send everything. Skinned on the GPU since (`$pref::HairStrands::gpuSkinning`, on; where the device reaches buffers by address): `hairSkinC.hlsl` (`HairSkinComputeShader`) moves each point and its four ribbon corners, built once at rest in the skin's space, by its strand's blend of bones, into one storage buffer the structure is refit from and hits are shaded from, and into the raster's vertex buffer; the CPU only blends the bone matrices and bounds the box (every bone's move of the rest box). GPU-skinned hair traces at full detail (`hairRibbonStep` is for CPU strands); without the shader it falls back to the CPU. Moving: 0.25 ms of CPU a frame (it was 6.3), 0.36 ms GPU (skin and refit), posed still 0.06 ms; images as the CPU's but for the ribbons' turn about each strand (their frame starts from the skin space's up), the path traced fur's mean level 171.2 against 171.3; 0 validation errors; static hair unchanged (45.58 MB). D3D12: untested (the shader reads by `vk::RawBufferLoad`, as `skinC.hlsl` does). Swept spheres on skinned hair (`$pref::Video::RT::hairCurves`, RTX 5060): refit from the GPU's points (float4, 16 bytes apart) or the CPU's, the path traced fur's mean level 183.74 against 183.67, 0 validation errors; 0.19 ms of CPU a frame moving on the GPU, 2.3 on the CPU. Bending along the strands since (`bendWithSkin`, off by default): each strand's tip takes the weights of the skin vertex nearest it too, and each point blends from the root's bones to the tip's by its way along the strand (on the CPU and in `hairSkinC.hlsl`); ribbons for the GPU are now built where the strands stand at rest and put into the skin's space with their points. Tested with 30 cm strands from a ball at the column's joint: with it the fur above the joint sweeps over with the top, without it the ball moves as one; GPU and CPU alike, 0 validation errors. Colours since: a `.hair` file's per-point colours (linear, as `hairColor`) colour the strands in place of `hairColor`: the traced views from each segment's hit record (its two points' colours, packed in the uint4's spare words as 8-bit square roots, blended along it; 0 for none), the raster from its vertices (`GFXVertexPCN` then, `GFXVertexHair` since; the material's vertex colour; `hairSkinC.hlsl` leaves them as they are); `writeHairFile` writes them. Tested on the RTX 5060 with an 8,000-strand file shading from dark roots to red and to blond tips, raster and path traced, 0 validation errors; a scene without hair path traces byte for byte as before, and the GPU-skinned column draws as before. Transparency since: see item 6. Done since: the raster draws hair with its width, as the same crossed ribbons the ray traced views trace (`HairStrands::buildRibbons`, built once a pose and shared by both; double-sided, into the G-buffer), so close hair (inside `PT_VIEW_REACH`) has raster depth where the path tracer traces it; `rasterLines` keeps the one-pixel lines. Tested on the RTX 5060: a 40,000-strand ball at 1.2 m and 3 m, and the skinned column straight and bent, raster and path traced, 0 validation errors; skinned hair moving costs 9.0 ms CPU (it was 9.6: one ribbon build a pose now).

5. Done: hair shading in the raster's deferred lights (raster and RT modes; the path tracer is untouched). The strands' material sets `Material::mHairShading` (not a field); its deferred shader then has the `MFT_HairTangent` feature (`HairTangentHLSL`), which writes each pixel's strand direction (the vertices' tangent, world space, octahedral) into the material info target's g and a in place of AO and metalness, and the material info flag 2 (unused till now) marks the pixel. The hair's vertices are `GFXVertexHair` (position, normal, colour, tangent; 40 bytes), the tangent from the CPU along each strand and from `hairSkinC.hlsl` square to the ribbons' spans. `lighting.hlsl`'s `createSurface` reads the flag (AO 1, metalness 0 for hair) and the directional, point and spot lights shade such pixels with `evaluateHairBRDF`: Kajiya and Kay's fibre diffuse (the sine between strand and light, floored at half for light scattered between strands) under the tuft's wrapped normal (N.L/2 + 1/2: light reaches the far side, as the path tracer's multiple scattering does), and Scheuermann's two shifted highlights standing for Chiang's R (white, 0.05) and TRT (the hair's colour squared) lobes, sharpness from the roughness. RT reflections skip hair (`gbufferMetalness` in `rtCommon.hlsl`; the probes already see metalness 0). Tested on the RTX 5060: a 6,000-strand ball at 1.2 m and 3 m, raster and RT mode, 0 validation errors; the far side of the ball no longer goes black and the strands read as strands; a scene without hair renders pixel-identical in the raster, the path tracer's SPIR-V is byte-identical (and the other RT passes'). GLSL has no `HairTangent` feature: there hair keeps the standard surface model. D3D12: untested.
6. Done: see-through strands. A `.hair` file's transparency (its array a point, or the header's default throughout; 0 opaque) is kept in `Curves::transparency` and written back by `writeHairFile`. The traced views: each point's word in its segment's hit record is now RGB8 of the colour's square roots, a bit for "has a colour" and 7 bits of transparency (0, as before, is the material's colour, opaque); ribbons of a see-through file are built non-opaque, and `rtAlphaTestPasses` (which every trace's `RT_RESOLVE_ALPHA_TEST` calls) keeps a candidate on a segment with the chance of its opacity (its two points' mean), by a hash of the segment and `rtHairAlphaSeed`. The path tracer seeds it from each ray, so its samples average to the opacity; elsewhere it stays 0 and a fixed share of the segments shows. Curves (`hairCurves`) too, since: a see-through file's swept spheres are built non-opaque, and a ray query reports their candidates as neither triangles nor procedural boxes (committing every candidate showed them; only triangle candidates hid them), with the segment as the primitive. The scene has no procedural geometry, so `RT_RESOLVE_ALPHA_TEST` takes any candidate that isn't a triangle as a strand and passes it by `rtAlphaTestPasses`; the point and spot lights' traced shadows (`rtLocalShadow.hlsl`) keep such candidates whole, as they do ribbons. Tested on the RTX 5060 with 6,000 strands at 0.6 throughout: path traced, the fur's mean difference from the sky 28.3 against the ribbons' 28.2 (opaque curves 32.0); RT mode with the sun and with a point light, 0 validation errors; a scene without hair byte-identical to before, raster and path traced. The raster: the opacity is the vertices' alpha, and the hair's deferred shader (`HairTangentHLSL`) keeps that share of its pixels by a screen dither offset by the strand's direction, so strands over one another don't line up; opaque hair discards nothing. The raster's shadow maps too, since: the shadow material (`ShadowMaterialHook`) asks for `MFT_HairTangent`, which only hair's material has, and in a depth-out pass `HairTangentHLSL` does the same dither alone (over the shadow map, from the vertices' alpha), so a see-through strand casts that share of its shadow; sun, spot and point (paraboloid) maps alike. Tested on the RTX 5060 with 400 strands at 0.6 throughout, sun shadow on the ground: its dark pixels 665 against 1,967 opaque (1,957 before the change), 0 validation errors; without hair raster byte-identical, path traced within 1 level. Tested on the RTX 5060 with an 8,000-strand file opaque, fading to 0.95 at the tips, and 0.6 throughout (header default): raster and path traced, and RT mode, 0 validation errors; the colours file renders as before; a scene without hair renders byte-identical, raster and path traced. Shadergen keeps generated shaders on disk named by their features alone, so the hair shader the item 5 commit generated was reused without the dither; since then a cached shader is generated again the first time a run asks for it and written only if it differs (`ShaderGen::generateShader`, "changed, written again" in the log), so a change in a feature's code reaches every machine's cache, and the compiled SPIR-V beside an unchanged shader is kept. Tested: the hair shader made stale by hand came back with the dither, as did two vertex shaders stale from before; the next run rewrote none of 292 cached files. The conditioner include (`autogenConditioners.h`) is no longer deleted at each start and written again: it is brought up to date before shaders compile, as before, but written only if it changed, so the four shaders that include it stopped compiling again every run. Tested: a second run touched none of the cache's files, raster identical.
7. Done: hair's far side in RT mode. RT mode's sun shadow rays started only where the G-buffer normal faced the sun; hair's normal points out of the tuft, so its far side had no sun at all and went black (the raster's shadow maps have no such test, and its hair shading wraps the light round). `rtLightingTraceC.hlsl` now reads the material info's hair flag (bound at t1): hair pixels trace whichever way they face, and their rays pass up to 4 strands (hair instances), each letting 0.7 through, hit after hit from the nearest; anything else stops them. Tested on the RTX 5060: the 6,000-strand ball at 1.2 m, the far side lit as the path tracer lights it, 0 validation errors; RT mode without hair within 1 level, raster identical; the path tracer doesn't use the shader. Point and spot lights since, both ways they shadow in RT mode: hair is traced whichever way it faces (`pointLightP.hlsl`, `spotLightP.hlsl`), through up to 4 strands at 0.7 each: per pixel by `rtLocalShadowHair` (`rtLocalShadow.hlsl`), and in the half resolution pass (`rtLocalShadowTraceC.hlsl`, material info bound at t1), whose hair pixels write that fraction to their channels in place of 0 or 1. Before, hair facing away from a local light was never traced (lit, unshadowed), and the side facing it was blacked out by its own strands. Tested on the RTX 5060 with a point light beside the 6,000-strand ball (per pixel, `localShadowsHalfRes` off): the side facing the light lit through the strands, the far side dim; 0 validation errors; RT mode without hair within 1 level. The half resolution pass (the default) gives the same picture since the masks reach the light shaders (below): the ground beside the light within 1 level of per pixel without hair, and the hair as per pixel.
8. Done: raster strands thinner than a pixel. Rasterized as they were, a strand narrower than a pixel hit a pixel here and there: a dotted run of solid pixels, tips crumbling, where the path tracer shows thin continuous strands. Each ribbon vertex now carries its offset from the strand's axis and the strand's own number (`GFXVertexHair`'s `HAIROFFSET`, float4, 56 bytes a vertex; `hairSkinC.hlsl` writes the offset, leaving the number), and the hair's deferred vertex shader (`HairTangentHLSL`) widens each ribbon on screen to at least half a pixel either side of its axis (up to 8 times), keeping the share it really covers (1 / the widening) with the strand's opacity through the dither. The dither's threshold is the strand's number (spread evenly over 0-1 by the golden ratio) plus the pixel's dither scaled by (1 - kept)²: a strand mostly kept is kept whole, one line, and a faint one (far, or see-through) is dithered by the pixel, fine fuzz as before rather than fewer, coarser strands; either way the share of pixels kept stays the strand's. Lines (`rasterLines`, no offset) and the shadow maps are as before. Tested on the RTX 5060: the 8,000-strand ball's silhouette at 1.2 m, lone hair pixels 228 to 123 and strand ends 635 to 262 at the same coverage (23.0% / 23.6%); at 4 m and see-through at 0.6 as before; lines, the GPU-skinned column, and RT mode draw; 0 validation errors; without hair raster byte-identical, path traced within 1 level, RT mode within 2. The path tracer's near hair (inside `PT_VIEW_REACH`, which follows the raster's depth) follows the raster's strands, so it draws them more continuous too. Tried and dropped: whole strands only (no lone pixels, 26 ends, but far and see-through hair went to sparse coarse spikes), and the pixel dither only (no better than before).

**Textures read only with `Load` get their handle (all three devices).** `TORQUE_UNIFORM_SAMPLER2D(X, n)` declares `texture_X` and `SamplerState X`, and materials bind `texture_X` by `$X`, the sampler's handle. A shader that only `Load`s or `GetDimensions`es the texture leaves the sampler unused, the compiler drops it, and the handle was never made, so the material skipped the texture and the unit read whatever was set on it last. That's how RT mode's half resolution local light shadows (`rtLocalShadowMask0`-`3`, only `Load`ed by `rtLocalShadow.hlsl`) never reached the point and spot light shaders: they read another texture on units 7-10, so lights shadowed by the half resolution pass (the default) lit next to nothing. The reflection (`gfxVulkanShader.cpp`, `gfxD3D11Shader.cpp`, `gfxD3D12Shader.cpp`) now gives such a texture the handle its sampler would have had, at the texture's unit. Tested on Vulkan (RTX 5060), against the reflection before: raster and PT without hair byte-identical, RT reflections and GI within 1 level, 0 validation errors; RT mode's point light now lit and shadowed by the half resolution pass, within 1 level of per pixel. D3D11 and D3D12 aren't built or tested here (Windows session).

Close to the camera: the path tracer traces near shapes within `PT_VIEW_REACH` (2 m) only where the raster drew one there, so hair that close must be in the G-buffer (it is, as the same crossed ribbons the traced views trace; `rasterLines` draws one-pixel lines instead).

## Other observations (not parity, worth knowing before review)

- The `VkPipelineCache` is saved to `data/cache/vulkanPipelines.bin` at shutdown and loaded at start-up. A file whose header names another GPU, device or driver (`pipelineCacheUUID`) is ignored. Pipelines are still built on first draw (`_getPipeline`), so the first run of a level or material can hitch; later runs take them from the cache.
- Optional features are enabled only when present, with silent fallbacks: `fillModeNonSolid` (wireframe draws solid), `depthClamp`, `imageCubeArray`, `samplerAnisotropy`, `samplerMirrorClampToEdge`. On a device without them the result differs from D3D11 without any warning.
- `GFXVulkanImage::create` gives every 2D or cube non-depth image a bindless slot whenever bindless is available (`registerBindless`). The capacity is at most 16384 2D slots, 1024 of them reserved for cubes. Once the table is full, further textures silently get no index.

---

## Measured state (AMD, Linux; T3D-Demos harness)

Not from reading code: these come from runs on the one machine tested so far.

- **Validation.** A full sweep (`scripts/deepval.sh`: every level, synchronization validation and best-practices on) gives 0 validation errors and 0 synchronization hazards over about 6,400 frames.
- **Best-practices warnings, by design:**
  - Descriptor pools chain per frame, so the layer flags `vkAllocateDescriptorSets` running out of pool memory: 18 times per sweep.
  - Clears use `vkCmdClear*Image` and `vkCmdClearAttachments` instead of load-op clears.
  - Separate samplers rather than combined image samplers.
  - D32 depth formats.

  Render targets under 1 MiB no longer get dedicated memory, which the layer also flagged.
- **Pixels against GL** (`scripts/pixdiff.sh`, 11 levels × 3 views, auto exposure settled per frame, sun reset to the level's start time). Every view is under 1% except Outpost c (1.3%) and Pacific c (2.4%). Both are the edges of alpha-tested foliage: removing the forest takes them to 0.15–0.35%, and both generators emit the same `clip()`. The large differences these replaced came from GL (anisotropic minification fell back to nearest) and from the harness (the sun moved until the freeze, by however long the level took to load).
- **Baseline before new hardware: `r9_pd` (2026-12-13).** fullcheck r9 against r8_pd: sweeps and play tests pass on both devices (22/22 each), deepval 0 errors and 0 sync hazards, frame time 5.87 ms Vulkan, 7.04 ms GL (Pacific). The 12 views that changed since r8 changed on both devices alike: Pacific's new PBR materials and fuller palms, Outpost's terrain from the ORM sampler fix, and Burg c's moon, which Vulkan now places where GL does. One extra Vulkan shot of Pacific c came out much darker (crop mean 72 against 94): the harness's first run used the play prefs left installed, with RT lighting on. The scripts now install the test prefs before the first run too; with that, 16 runs in a row match.
- **RT local shadows vary from run to run.** With `$pref::Video::RT::enable` and `localShadows` on, two runs of the same build differ by 0.03–0.85% of pixels on Mars and Burg (mean difference under 1.4 levels). A pixdiff baseline with RT on can't use the default 0.5% threshold.
- **Intermittent device loss when the World Editor opens (2026-12-13, not reproduced).** Six device losses in ten minutes on the RX 7600S: GPUVM read faults from the shader scalar cache (SQC data) at varied addresses, or ring timeouts, when the editor was opened mid-game or at startup with `-worldeditor`, in a game folder whose shaders had just been compiled. About 25 runs since, in the same setup and with validation (GPU-assisted descriptor checks and sync checks), turned up nothing; neither did forced shader recompiles and reloads, repeated resizes, or fresh shape imports. The fence-gated deferred-destroy paths (shaders, textures, the image pool) check out. A device loss now prints what to chase: each unfinished frame's debug events (the passes it recorded, kept without debug utils too) and, through `VK_EXT_device_fault`, the faulting address and access.
- **A hidden window no longer stops the game.** One run on GNOME (XWayland) stopped dead after the window lost focus, with no GPU fault: swapchain acquires waited without end, and a compositor that isn't showing a window may give no image back until it is shown. Acquires now wait at most 500 ms (50 ms while stalled); without an image the frame is submitted undrawn, as when minimized, and the game runs on, logging when drawing pauses and resumes. Checked with a forced stall (validation and sync checks on, 0 errors) and with real focus loss, a covering window and minimize/restore. The original hang itself didn't come back in those runs.
- **Uploading bitmaps' CPU mip chains** instead of building mips on the GPU made Outpost differ more (view b 0.65% → 3.9%), so that was not done. GL's `glGenerateMipmap` also replaces the uploaded levels.
- **CPU per draw.** `GFXVulkanShaderConstBuffer::set(MatrixF)` and `_internalSet` take about 8% of the main thread on Pacific, called from `ProcessedShaderMaterial::setTransforms` (mostly in shadow passes) and `setSceneInfo`. Removing the transposes that instanced draws threw away made no measurable difference, so the cost is in how many constants are set per draw. A fix belongs in the material code, not the backend. `setTransforms` now skips the per-view matrices (world-to-camera, camera-to-world, view-projection) while a buffer already holds the current view (`MatrixSet::getViewGeneration`); mean frame time moved 5.78 → 5.71 ms, within noise, as these frames are GPU-bound.

## Gap sweep (2026-12-10)

Four read-only audits (API branches outside `gfx/`, HLSL under DXC, behaviour behind the GFX interfaces, editor rendering paths) and runtime runs on AMD: lss and menu flow on all 11 levels (22/22 pass, 0 VUIDs), and a new editor tour (`T3D-Demos/scripts/edtour.sh`: World Editor, wireframe, Mission Area, terrain painter, decal, road, forest, particle, material and shape editors, Asset Browser, a shape thumbnail, imposters, a probe bake, GUI editor, colour-picker eyedropper) with validation on: 0 errors.

Fixed:
- **Eyedropper crash.** `GuiColorPickerCtrl::activateEyeDropper` calls `ScreenShot::_captureBackBuffer` on demand, which Vulkan answered with NULL unless a screenshot was pending (assert "Bitmap is NULL"). A presented swapchain image can't be read back, so the window target now copies the back buffer at the next present on request, and the picker retries each frame and samples when the capture arrives. D3D11 and GL still capture at once.
- **Point size** (see the Draw row).
- **RGB8 alpha.** `GFXFormatR8G8B8` / `_SRGB` are stored as RGBA8; alpha now reads as 1 after rendering or copying into them, as D3D11's B8G8R8X8 does.
- **Volumetric fog scale.** `VolumetricFogRTManager` forced full resolution only on D3D11; Vulkan took GL's scaled path while pairing the fog target with full-size scene depth. Only GL scales now.
- **Adapter order.** Vulkan adapters are listed discrete, integrated, virtual, other, CPU, so a software renderer (lavapipe) is never the first "Vulkan" adapter.
- **`invertRoughness` without an ORM map** (`deferredShadingFeaturesHLSL.cpp`, GLSL too): ShaderGen wrote `1-roughness` to the roughness uniform after storing it, so the inversion never took effect on D3D11, and the shader didn't compile under DXC or GLSL. The line is gone, matching D3D11; with an ORM map the texture value is still inverted, as RT does. Checked by setting it on all 984 Pacific materials: no compile errors on Vulkan or GL.
- **SDL** (found by the multi-window test): destroyed windows are removed from the event map.

Fixed in a second pass (2026-12-10):
- **Automatic selection** (`gfxInit.cpp: getBestAdapterChoice`): a blank or unknown `$pref::Video::displayDevice` (`-autoVideo`) now chooses a hardware Vulkan adapter, then D3D11, then GL, with software renderers last (`GFXAdapter::mSoftware`, set by all three backends: lavapipe, llvmpipe/softpipe, WARP). "D3D" (`-directX`) means D3D11. Checked: `-autoVideo` picks the RX 7600S on Vulkan; with only lavapipe visible it picks GL on the GPU.
- **Volatile buffers across a mid-frame submit**: the data is still in the previous frame slot's ring, so `getBinding` copies it into the current one instead of skipping the draw.
- **Zero-size viewport**: an empty scissor, so nothing is drawn, as on D3D11.
- **sRGB to UNORM copies** (`resolveTo` from the back buffer): blitted into a scratch image in the destination's channel order and the source's encoding, then copied, so the bytes are kept as D3D11's copy keeps them. Checked with a temporary hook: 200 99 50 in both a UNORM and an sRGB texture.
- **Back buffer reads between frames**: `GuiGradientCtrl`'s pick called `resolveTo` from a mouse event, when Vulkan holds no back buffer image. It now reads through `ScreenShot::_captureBackBuffer` like the eyedropper (retrying at the next frame on Vulkan). Not click-tested: script clicks didn't reach the control on GL either.
- **Texture `lock`** returns fresh memory, not earlier contents. D3D11 maps its own staging texture write-only, so it keeps what earlier locks wrote, not what the GPU rendered; every caller writes the whole locked area. Left as is.

Open:
- **OpenVR** (`openVRProvider.cpp:954-990`, `openVROverlay.cpp:482`): only D3D11 and GL submit eye textures. OpenVR isn't wired into CMake upstream (unchanged since 2018) and includes D3D11 headers unconditionally, so it doesn't build on Linux at all. What a Vulkan path needs is listed in `PR_PREP.md`.

Where this table overstated D3D11 (Vulkan's behaviour is the intended one):
- **Anisotropy:** D3D11's filter selection ignores `maxAnisotropy` for materials' linear filtering; Vulkan and GL apply it, so Vulkan is sharper at grazing angles.
- **Mip filter None:** D3D11 falls through to anisotropic over all mips; Vulkan and GL sample the top level only.
- **Cubemap targets:** D3D11 renders only mip 0 of cubemap faces; Vulkan honours the mip, so probe prefiltering differs (Vulkan's is correct).
- **Depth formats:** D3D11 turns D16/D32 targets into R32G8X24 (with stencil); Vulkan keeps them as asked. No engine code uses them.
- **Volume textures:** D3D11's raw upload swaps red and blue for RGBA8/RGB8; Vulkan's doesn't.

Not Vulkan: the Mission Area editor's level bitmap is black on GL too, and a second window on Wayland keeps its first size on GL too.

## Before a development PR (prioritised)

1. **Debug markers.** Done: labels via `VK_EXT_debug_utils`, enabled without validation. Was: implement `enterDebugEvent`, `leaveDebugEvent` and `setDebugMarker` with `vkCmdBegin/End/InsertDebugUtilsLabelEXT`. Enable `VK_EXT_debug_utils` when it is available even with validation off, so RenderDoc and Nsight captures are labelled. Both reference backends have this; Vulkan has empty bodies (`gfxVulkanDevice.h:140-142`).
2. **Real fence.** Done: `GFXVulkanFence` waits on the frame's `VkFence`. Was: replace `GFXGeneralFence` with a Vulkan fence. A timeline value or a per-frame `VkFence` works, since `mCompletedFrame` already tracks completion. The general fence's `block()` doesn't wait on Vulkan because texture lock is write-only.
3. **Occlusion-query blocking semantics.** Done: frame-old result by default, `$pref::Video::vulkanOcclusionWait` waits like D3D11; documented in the table. Was: decide whether the one-frame-stale blocking read in `GFXVulkanOcclusionQuery::getStatus` is acceptable for upstream, or add a mode that waits like D3D11. Either way, document that queries end at render-target changes.
4. **Depth bias on the D32S8 fallback.** Done: `VK_EXT_depth_bias_control` float representation. Was: scale `depthBiasConstantFactor` for float depth when `GFXFormatD24S8` resolves to `VK_FORMAT_D32_SFLOAT_S8_UINT`, and check shadows and decals on AMD (`gfxVulkanDevice.cpp:2013`).
5. **Device loss.** Done: reported once, then quit. Was: detect `VK_ERROR_DEVICE_LOST` once and fail clearly (assert or fatal message, as D3D11 does) instead of logging every frame (`gfxVulkanUtils.h: _vkCheck`).
6. **Hardware and platform coverage.** Run on NVIDIA (RTX 2080 Ti due) and Intel, and build on Windows through SDL. Today only AMD on Linux has been tested.
7. **Multiple windows.** Done: verified with a second canvas (see the table). The test found an SDL crash, now fixed: a destroyed window stayed in `PlatformWindowManagerSDL::mWindowMap`, so events still queued for it reached freed memory.
8. **`getNumRenderTargets()`.** Done: reports `MaxColorAttachments` (6), capped by the device limit.
9. **Border colour.** Done: `VK_EXT_custom_border_color` for colours other than the three core ones, with a one-time warning where it is missing.
10. **`interpretDebugResult`.** Done: routed to `vkResultToString`.
11. **MSAA and `zOffset`.** Done: see the table.
12. **Reviewer-facing.** The new `GFXDevice` virtuals all have no-op defaults behind capability queries. `PR_PREP.md` proposes splitting the branch into five parts, with the shared GFX additions as their own.

## First run on new hardware (NVIDIA, Intel)

The harness records the GPU and driver with every pixdiff run (`gpu.txt`) and warns when a baseline came from another; fullcheck prints them in its summary. On a new GPU:

1. `scripts/deepval.sh <tag>`: validation, synchronization and best-practices on, every level. Expect 0 errors and 0 sync hazards; read the vendor-tagged best-practices warnings (`[NVIDIA]`, `[AMD]`) against the by-design list above.
2. `scripts/fullcheck.sh <tag>` with no baseline. Pixels against GL show driver differences; the run becomes that GPU's baseline.
3. Things AMD couldn't exercise: D24S8 is native there (no D32 fallback; depth bias takes the same path either way), BC formats, `VK_EXT_depth_bias_control` may be missing (the D24 scaling then applies), different memory heaps (dedicated allocations, sub-allocation of small targets).
4. `scripts/frametime.sh` on Vulkan and GL, for a first performance line.
5. Wave size: no shader uses subgroup operations or assumes a lane count (audited 2026-12-10), so NVIDIA's 32-wide warps and Intel's SIMD8/16 need no changes for correctness. `rtGITraceC` uses 32-thread groups, which suits NVIDIA. Compute needs `shaderStorageImageReadWithoutFormat` as well as the write feature; a storage format lacking the read/write-without-format bits logs a warning, so check the log on Intel.
6. The first run builds `data/cache/vulkanPipelines.bin` for that GPU; time a level's first frames on the second run.

## TODO / FIXME comments in `Engine/source/gfx/Vulkan`

There are none. `grep -rni "todo\|fixme"` over the directory finds 0 matches, and there are no `XXX` or `HACK` markers.

Related markers, for completeness:

- `gfxVulkanDevice.cpp:775`: `mRayTracingCaps.rayTracingPipeline = false; // not enabled until an effect needs it`.
- `gfxVulkanShader.cpp:226`: `AssertFatal(false, "... _setMatrix - unhandled matrix type")`. Unreachable for the matrix types `_internalSet` passes in.
- `gfxVulkanShader.cpp:1478`: `AssertFatal(false, "... getAlignmentValue - unsupported type")`. Hit by Float3x4 and sampler types, as on D3D11.
- `gfxVulkanShader.cpp:906`: runtime warning "uses resource '%s' of a kind the Vulkan backend doesn't bind yet" for unsupported descriptor kinds.
