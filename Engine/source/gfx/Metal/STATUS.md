# Metal GFX device: status

Date: 2026-12-14. Branch: `vulkan/m0-shader-prep`.

This folder holds a native Metal device, in progress. The target is macOS on Apple silicon (an M5 first), including ray tracing; MoltenVK is not used. Every pure virtual of `GFXDevice` and of the abstract GFX resource classes has an override here, so the backend compiles as a complete device. **Milestone 1 is done** (2026-12-14, on an M5 with macOS 26.6): the device, its queue, frames in flight and the window's `CAMetalLayer` are real, and every frame clears and presents the window (the canvas's magenta, as no GUI is drawn yet), with Metal's API validation silent. **Milestone 2 is done** (2026-12-14): HLSL shaders, buffers, textures, pipeline states and draws are real, and the main menu and ExampleLevel draw on the M5 with validation silent; ExampleLevel matches GL on the same Mac (mean difference 0.00004 of 255). **Milestone 3 is done** (2026-12-14): every demo level and both editors draw on Metal as on GL on the same Mac (see milestone 3). **Milestones 4 and 5 are done** (2026-12-14): compute, bindless textures and ray tracing; GPU skinning, the FFT ocean, RT shadows, AO, GI, reflections and the path tracer run on the M5 with validation silent. Everything past that still returns a safe default. Calls that still need real work go through `GFXMETAL_NOT_IMPLEMENTED()` (`gfxMetalUtils.h`), which logs a warning the first time each call site runs. A run on the skeleton therefore leaves a list of the entry points it reached.

The layout matches `gfx/D3D12` (same classes, same milestones), so the two backends can be filled in side by side. Like D3D12, Metal is an explicit API close to Vulkan, so `gfx/Vulkan` is the model for frames in flight, upload rings, pipeline caching, bindless resources and the ray tracing entry points.

## Building

* CMake option `TORQUE_METAL`, **off** by default. It exists on Apple platforms only. `Engine/source/CMakeLists.txt` forces it off everywhere else, so Linux and Windows builds never compile this folder.
* It links the `Metal` and `QuartzCore` frameworks.
* The files that call Metal are Objective-C++ (`.mm`), built with ARC (`-fobjc-arc`, set for `gfx/Metal/*.mm` in `Engine/source/CMakeLists.txt`). Their Metal objects live in structs in `gfxMetalNative.h`, which only `.mm` files include; the C++ headers hold pointers to those structs. Apple's headers must come before Torque's: `core/util/delegate.h` defines a macro `Delegate` that breaks them otherwise.
* The adapter type is `Metal`, named `"Metal"`: run with `-metal`, or `$pref::Video::displayDevice = "Metal"`. Automatic selection (`GFXInit::getBestAdapterChoice`) never picks it, not even as a last resort. It runs only when asked for by name.
* API validation: launch with `MTL_DEBUG_LAYER=1` in the environment (`open --env MTL_DEBUG_LAYER=1 -a Torque3D.app --args -metal`).
* The macOS app runs from its own copy of the game folder inside `Torque3D.app/Contents/Resources`, copied at build time. Ninja copies a folder again only when the folder itself changes, so after editing scripts or shaders, copy them into the bundle (or delete the bundle's copy and rebuild).
* The shader language is HLSL (`GFXDevice::getShaderLanguage`), so shaderGen and the ShaderData sources stay shared with D3D11, D3D12 and Vulkan. The device compiles the HLSL with DXC to SPIR-V (the Vulkan flags and register shifts, cached as `.spv`), reflects it with SPIRV-Reflect, translates it to MSL with SPIRV-Cross, and compiles the MSL at run time (`newLibraryWithSource`). The offline `metal` tool is not needed.
* The `metal` vcpkg feature (turned on by `TORQUE_METAL`) brings SPIRV-Cross, SPIRV-Reflect and DXC. Microsoft ships no DXC for macOS: build it from source and configure with `-DTORQUE_DXC_ROOT=...` (`Tools/CMake/vcpkg/ports/directx-dxc/README.md`). `gfxMetalShader.mm` builds with `-fexceptions`, as SPIRV-Cross reports errors with exceptions.
* Shaders get `TORQUE_METAL=1` and `TORQUE_SM=50`. shaderGen writes Metal's procedural shaders under `/metal`, as Vulkan's go under `/vulkan`, and puts uniforms in globals as for Vulkan.
* Built and run on macOS 26.6 with Xcode 26.6 (2026-12-14), arm64 only.

## Files

| File | Contents |
|---|---|
| `gfxMetalDevice.h/.mm` | `GFXMetalDevice`: resource creation, GFXInit registration; frames in flight and per-frame memory, upload and frame blit encoders, render passes (clears as load actions), pipeline states, draws, the generic shaders |
| `gfxMetalNative.h` | The Metal objects of the device, window targets, textures, shaders and state blocks, for the `.mm` files |
| `gfxMetalFormats.mm` | `GFXFormat` to Metal pixel and vertex formats (RGB8 expands to RGBA8, D24 formats are `Depth32Float_Stencil8`, BC only where the GPU samples it) |
| `gfxMetalAdapters.mm` | `enumerateAdapters`: `MTLCopyAllDevices` on macOS (`GFXMetalCopyDevices`, shared with the device), keeping GPUs of the Metal 3 family, with SDL's display modes. Logs whether each GPU supports ray tracing. |
| `gfxMetalBuffer.h/.mm` | Vertex and index buffers: volatile data in frame memory, dynamic data from a CPU copy each frame, static data in a shared buffer (replaced if a frame in flight uses it) |
| `gfxMetalTexture.h/.mm` | Texture objects (shared storage written with `replaceRegion`; render targets private, written by blit), the texture manager (bitmaps, DDS, volumes, GPU mips), cube maps; cube map and texture arrays are stubs |
| `gfxMetalShader.h/.mm` | HLSL to MSL, reflection, constant handles and constant buffers (the Vulkan backend's layout); compute pipelines; argument buffers for the bindless table |
| `gfxMetalAccel.h/.mm` | Acceleration structures: bottom-level builds, refits and compaction, top-level builds with user-ID instances, the instance table, binding |
| `gfxMetalTarget.h/.mm` | Window target (the window's `CAMetalLayer`, a drawable a frame, a depth buffer) and texture target (attachments, mips after rendering) |
| `gfxMetalResources.h/.mm` | Card profiler, state block (sampler and depth-stencil states), vertex declaration (elements by semantic), occlusion query (a count in the device's visibility result buffer), fence (the submission it was issued in) |
| `gfxMetalUtils.h` | `GFXMETAL_NOT_IMPLEMENTED()` |

Buffers read by GPU address, storage buffers, bindless textures and acceleration structures are kept resident by one `MTLResidencySet` on the queue; one `MTLFence` (the address fence) orders compute passes, acceleration structure builds and render passes that read what the others write.

## Milestones

Legend: **Done** / **Skeleton** (the override exists and returns a safe default) / **Missing**.

### 1. Device and the first presented frame

| Item | Status | Notes |
|---|---|---|
| Adapter enumeration | Done | `gfxMetalAdapters.mm` |
| Register with GFXInit | Done | `GFXMetalRegisterDevice`, as on Vulkan |
| `MTLDevice` for the chosen adapter, command queue | Done | `GFXMetalDevice::init`, run from the first `allocWindowTarget` as on Vulkan. Validation comes from `MTL_DEBUG_LAYER=1`. |
| Window layer: `SDL_Metal_CreateView` (the SDL window gets `SDL_WINDOW_METAL`), `CAMetalLayer` in `BGRA8Unorm_sRGB`, `drawableSize` | Done | Sized to the window's client extent in points, as GL renders; macOS scales it on Retina screens. |
| Frames in flight (2, as on Vulkan) with a semaphore and command buffer completion handlers | Done | `ensureCommandBuffer` |
| Clear the drawable and present (`presentDrawable`), resize, vsync (`displaySyncEnabled`) | Done | A window clear is a render pass with a clear load action. *Done when* met 2026-12-14: the canvas's magenta, validation silent. Resizing is not yet checked by hand. |
| Card profiler: name, `recommendedMaxWorkingSetSize` | Done | |
| Fences | Done | `GFXMetalFence`: the submission (committed command buffer) it was issued in, finished when that buffer's completion handler has run; `block()` waits on it |
| GPU errors (command buffer status) | Done (reported once, no quit yet) | Recorded on Metal's completion thread, logged on the main thread |

### 2. Buffers, textures, shaders and draws

| Item | Status | Notes |
|---|---|---|
| Vertex and index buffers | Done | Static buffers in shared storage; volatile and dynamic data in per-frame chunks (4 MB, more as needed) reused two frames later |
| Textures: 2D, 3D, cube, mips, BC formats, uploads | Done | Shared storage with `replaceRegion`; private (render target) textures through a blit before the frame. Uncompressed bitmaps upload their top level and the GPU builds the mips. 32-bit DDS data swaps red and blue as on GL and Vulkan. |
| Texture arrays, cube map arrays, cube maps from face images (`updateTextureSlot`) | Done | Array textures own a texture object and blit slices in; copies from loaded textures run before the frame, from render targets after what the frame has drawn. Unset slices read zeros. |
| Format support | Done | From the format table (`gfxMetalFormats.mm`) |
| HLSL to MSL, reflection, constant handles | Done | DXC to SPIR-V, SPIRV-Cross to MSL (see Building). Geometry shaders are dropped with a warning (the vertex shader feeds the pixel shader: the GUI's thick lines draw one pixel wide); compute shaders fail. |
| Constant buffers | Done | Per-frame memory, at buffer index = register; unset buffers read zeros |
| Render pipeline states, depth-stencil and sampler states | Done | Pipelines keyed on shader, vertex layout, strides, blending, target formats, sample count and topology class, made once. Metal samplers have no LOD bias, and only three border colours. |
| Vertex declarations to `MTLVertexDescriptor` | Done | Shader inputs matched by semantic; missing inputs read zeros from a dummy buffer |
| `drawPrimitive`, `drawIndexedPrimitive`, instancing | Done | 16-bit indices; offsets that aren't 4-byte aligned draw from an aligned copy |
| Unbound texture units | Done | 1x1 zero textures of the declared kind, as D3D11 reads zeros |
| Occlusion queries (visibility result buffer), GPU timers (counter sample buffers) | Partial | Occlusion queries are done: each owns a 64-bit count in an 8192-slot visibility result buffer, counted across render passes, read when its submission completes. GPU timers are missing. |
| Debug events | Done | Encoder debug groups and signposts, for Xcode's frame capture |
| *Done when:* the menus and a demo level draw, matching GL on the same Mac within the tolerance the Vulkan renderer meets against GL. | Met | 2026-12-14: the main menu, ExampleLevel against GL's screenshot, and T3D-Demos' Pacific (terrain, foliage, water, sky, first-person weapon), validation silent and quitting cleanly. GL on the same Mac draws Pacific the same way (by eye: the spawn point varies, so the views differ slightly). |

### 3. Render targets

| Item | Status | Notes |
|---|---|---|
| Texture targets: MRT, depth, cube faces, mips, 3D slices | Done | Render pass descriptors from the attachments; `sDefaultDepthStencil` uses the window's depth buffer when the sizes match. Not yet checked against GL. |
| `clear`, `clearColorAttachment` | Done | Load actions of the next render pass; a clear with no draw after it still runs |
| Mip generation after rendering, `copyResource` (cube face to 2D), texture target `resolveTo` | Done | Blits in the frame's commands |
| MSAA targets and resolves | Done, untested | A 2D target with an antialias level draws into a multisampled texture of the nearest supported count; `resolve` and `resolveTo` resolve it with a store action. Advanced lighting turns antialiasing off, so no demo level uses it. |
| Window back buffer, `resolveTo`, screenshots, video capture | Done | The engine draws the window into an RGBA8 sRGB back buffer the window target owns; at present a built-in MSL shader draws it into the layer's BGRA drawable. Back buffer copies are blits; screenshots and `startVideoCapture` frames (the movie maker) read the back buffer. |
| Retina (drawables in pixels) | Deferred | GL on the Mac renders in points too. Pixels would need the GUI and input to scale, engine-wide. |
| The editors | Done | The World Editor (with the Material Editor's preview) and the GUI Editor match GL exactly. Each window target has its own layer. |
| *Done when:* every demo level, the editors and screenshots match GL on the same Mac. | **Met** | 2026-12-14: twelve demo levels from the same player position, mean difference 0.0 to 1.4 of 255 (foliage in the wind); both Pacific levels' windows came out 2 pixels apart, so their pixel numbers are higher, but by eye they match. No fatals; validation silent. Scripted by T3D-Demos' `scripts/mac/compare-levels.sh`. |

### 4. Compute and bindless

| Item | Status | Notes |
|---|---|---|
| `supportsCompute`, `dispatch`, compute shaders (`cs_6_5`) | Done | HLSL to SPIR-V to MSL as the other stages; thread group size from reflection |
| Storage textures and buffers, buffers by GPU address (`vk::RawBufferLoad`) | Done | SPIRV-Cross turns raw loads into device pointers; buffers read by address are resident. Its `as_type` pointer casts are rewritten to `reinterpret_cast`, which Metal accepts. |
| Memory barriers | Done | The address fence: compute and build encoders wait for it and update it; render passes update it and wait for it after a compute pass |
| Bindless texture table | Done | A tier 2 argument buffer at buffer 19: 15360 2D textures, then 1024 cube maps, by `gpuResourceID`; slots are freed once the frame is done |
| *Done when:* GPU skinning and the FFT ocean run. | **Met** | 2026-12-14: Convex Land with GPU skinning matches GL (mean difference 0.80 of 255); the FFT ocean renders. |

### 5. Ray tracing (Metal RT)

| Item | Status | Notes |
|---|---|---|
| `getRayTracingCaps` | Done | Where `supportsRaytracing` and `supportsRaytracingFromRender` hold and the bindless table exists |
| Bottom-level structures: build, refit, compaction | Done | Positions copied into frame memory, or compute-written ones found by address among the resident buffers; compaction once the build's frame is done |
| Top-level structures from `GFXAccelInstance` | Done | User-ID instances: the ID names a row of the instance table (`rtMetalInstances`, buffer 18) holding InstanceID and the hit table index, which SPIRV-Cross can't translate. Counter-clockwise front faces, as Vulkan's flipped facing; inactive instances get mask 0. |
| `setAccelStructure`, residency | Done | Structures at buffers 16-17 (an empty one where none is set); all structures are in the residency set |
| Inline ray queries (`intersection_query` in MSL) | Done | The shared HLSL reads instance IDs through `RT_INSTANCE_ID` and `RT_HIT_GROUP_INDEX` |
| The ray traced effects and the path tracer | Done, by eye | 2026-12-14 on Pacific: RT shadows (alpha-tested leaves included), AO, GI, reflections and the path tracer render; the facing debug view shows terrain and rocks front-facing. Not yet compared with Vulkan from the same camera. |

## Running the demo levels on the Mac

`~/T3D-Demos/Torque3D.app` on the Mac is a copy of the built app whose `Contents/Resources` holds T3D-Demos' `core`, `tools`, `main.tscript` and `data` (without the cache and the character folders). After a rebuild, copy `Contents/MacOS/Torque3D` into it. Start Pacific with `schedule(3000, 0, StartGame, "FPSGameplay:PacificLevel", "SinglePlayer");`. The first run generates and compiles every shader (about a minute and a half); `data/cache/shaderCache/metal` keeps them.

## Debugging

Console functions on this device only (`gfxMetalDevice.mm`): `metalListTargets(%folder)` lists the named render targets with their sizes and Metal pixel formats and, given a folder, saves each as a PNG; `metalDumpTarget(%name, %file)` saves one. Both print each target's value range. With `screenShot()` this shows the frame without anyone at the Mac.

## Testing

On the M5 over SSH: build with CMake and Ninja on the Mac (`-DTORQUE_METAL=ON`), copy the game scripts into the bundle, and launch with `open --env MTL_DEBUG_LAYER=1 -a Torque3D.app --stdout <log> --args -metal`. macOS refuses screen captures over SSH (no Screen Recording permission), but the engine's own `screenShot()` and `metalListTargets()` work: schedule them from a line appended to the bundle's `main.tscript` (restore it afterwards) and copy the PNGs back. To start a level at launch: `schedule(3000, 0, StartGame, "ExampleModule:ExampleLevel", "SinglePlayer");`.
