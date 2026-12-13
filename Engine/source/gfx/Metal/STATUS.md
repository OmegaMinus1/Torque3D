# Metal GFX device: status

Date: 2026-12-13. Branch: `vulkan/m0-shader-prep`.

This folder holds a **skeleton** native Metal device. The target is macOS on Apple silicon (an M5 first), including ray tracing; MoltenVK is not used. Every pure virtual of `GFXDevice` and of the abstract GFX resource classes has an override here, so the backend compiles as a complete device. Apart from adapter enumeration, no override calls Metal yet. Each one returns a safe default. Calls that still need real work go through `GFXMETAL_NOT_IMPLEMENTED()` (`gfxMetalUtils.h`), which logs a warning the first time each call site runs. A run on the skeleton therefore leaves a list of the entry points it reached.

The layout matches `gfx/D3D12` (same classes, same milestones), so the two backends can be filled in side by side. Like D3D12, Metal is an explicit API close to Vulkan, so `gfx/Vulkan` is the model for frames in flight, upload rings, pipeline caching, bindless resources and the ray tracing entry points.

## Building

* CMake option `TORQUE_METAL`, **off** by default. It exists on Apple platforms only. `Engine/source/CMakeLists.txt` forces it off everywhere else, so Linux and Windows builds never compile this folder.
* It links the `Metal` and `QuartzCore` frameworks.
* Only `gfxMetalAdapters.mm` is Objective-C++. The other files are plain C++ with no Apple headers. The real device can use metal-cpp in `.cpp` files or Objective-C++ in `.mm` files; on Apple, `torqueAddSourceDirectories` picks up both.
* The adapter type is `Metal`, named `"Metal"` (`$pref::Video::displayDevice = "Metal"`). Automatic selection (`GFXInit::getBestAdapterChoice`) never picks it, not even as a last resort. It runs only when asked for by name.
* The shader language is HLSL (`GFXDevice::getShaderLanguage`), so shaderGen and the ShaderData sources stay shared with D3D11, D3D12 and Vulkan. The device translates the HLSL (milestone 2).
* Nothing here has been compiled on macOS yet. Every `.cpp` file passes a syntax check with the Linux build's flags (2026-12-13). `gfxMetalAdapters.mm` has not been compiled.

## Files

| File | Contents |
|---|---|
| `gfxMetalDevice.h/.cpp` | `GFXMetalDevice`: every `GFXDevice` pure virtual, resource creation, GFXInit registration |
| `gfxMetalAdapters.mm` | `enumerateAdapters`: `MTLCopyAllDevices` on macOS, keeping GPUs of the Metal 3 family, with SDL's display modes. Logs whether each GPU supports ray tracing. The only file that includes Metal headers. |
| `gfxMetalBuffer.h/.cpp` | Vertex and primitive (index) buffers. The data stays in system memory, so lock and unlock work. |
| `gfxMetalTexture.h/.cpp` | Texture object (lock returns a scratch buffer), texture manager, cubemap, cubemap array, texture array |
| `gfxMetalShader.h/.cpp` | Shader (`_init` succeeds without compiling), constant buffer (values dropped), constant handles (always invalid) |
| `gfxMetalTarget.h/.cpp` | Window target (CAMetalLayer placeholder) and texture target (tracks attachments) |
| `gfxMetalResources.h/.cpp` | Card profiler, state block, vertex declaration, occlusion query (reports "not occluded"), fence (reports "processed") |
| `gfxMetalUtils.h` | `GFXMETAL_NOT_IMPLEMENTED()` |

The ray tracing and compute virtuals on `GFXDevice` (`supportsCompute`, `dispatch`, `createBottomAccel`, `getRayTracingCaps`, ...) are not overridden yet. Their base defaults report "not supported", so the RT scene code stays off on this device.

## Milestones

Legend: **Done** / **Skeleton** (the override exists and returns a safe default) / **Missing**.

### 1. Device and the first presented frame

| Item | Status | Notes |
|---|---|---|
| Adapter enumeration | Done, not compiled | `gfxMetalAdapters.mm` |
| Register with GFXInit | Done | `GFXMetalRegisterDevice`, as on Vulkan |
| `MTLDevice` for the chosen adapter, command queue, API validation in debug builds | Missing | `GFXMetalDevice::init` |
| Window layer: `SDL_Metal_CreateView`, `CAMetalLayer` pixel format, sRGB, `drawableSize` with Retina scaling | Skeleton | `GFXMetalWindowTarget`: `present()` returns true; `resetMode()` re-reads the window size |
| Frames in flight (2, as on Vulkan) with a semaphore and command buffer completion handlers | Missing | |
| Clear the drawable and present (`presentDrawable`), resize, vsync (`displaySyncEnabled`) | Missing | *Done when:* the main menu window shows the clear colour and resizes cleanly, with Metal validation silent. |
| Card profiler: name, `recommendedMaxWorkingSetSize` | Skeleton | Adapter name only |
| Fences on an `MTLSharedEvent` | Skeleton | `GFXMetalFence` |
| GPU errors (command buffer status): report once and quit | Missing | As the Vulkan device does on device loss |

### 2. Buffers, textures, shaders and draws

| Item | Status | Notes |
|---|---|---|
| Static vertex and index buffers in private storage | Skeleton | System-memory shadow; `prepare()` warns |
| Volatile and dynamic data through a per-frame shared-storage ring | Missing | |
| Textures: 2D, 3D, cube, arrays, mips, BC formats (Apple silicon samples BC), blit uploads | Skeleton | The texture manager records size, format and mips. `_loadTexture` and `unlock` warn. |
| Format support from the GPU family tables | Skeleton | Every format reported supported; `selectSupportedFormat` takes the first |
| HLSL to Metal: DXC to DXIL then Apple's Metal shader converter, or DXC to SPIR-V then SPIRV-Cross to MSL; reflection; constant handles | Skeleton | `GFXMetalShader::_init` returns true; handles stay invalid. Choose the route first (the converter maps the bindless and RT HLSL more directly). |
| Constant buffers (per-frame ring, the engine's HLSL layout) | Skeleton | Values dropped |
| Render pipeline states from state block, vertex format and shader; depth-stencil and sampler states; a pipeline cache | Skeleton | `GFXMetalStateBlock` keeps the description |
| Vertex declarations to `MTLVertexDescriptor` | Skeleton | `GFXMetalVertexDecl` keeps the format |
| `drawPrimitive`, `drawIndexedPrimitive`, instancing | Skeleton | Count draw calls and polygons only. Metal has no line loops or triangle fans; the engine's primitive types (lists and strips) all map. |
| Occlusion queries (visibility result buffer), GPU timers (counter sample buffers) | Skeleton | Always "not occluded" |
| Debug events (encoder debug groups) | Skeleton | No-ops |
| *Done when:* the menus and a demo level draw, matching GL on the same Mac within the tolerance the Vulkan renderer meets against GL. | | |

### 3. Render targets

| Item | Status | Notes |
|---|---|---|
| Texture targets: MRT, depth, cube faces, mips, array slices, through render pass descriptors | Skeleton | `GFXMetalTextureTarget` tracks attachments and reports size and format |
| `clear`, `clearColorAttachment` (load actions, or a clear draw inside a pass) | Skeleton | |
| MSAA resolve (store actions), `resolveTo`, mip generation after rendering (blit `generateMipmapsForTexture`) | Skeleton | |
| `copyResource` (cube face to 2D) | Skeleton | |
| Window target `resolveTo`, screenshots | Skeleton | `gScreenShot` is the base class: captures nothing |
| Multiple windows (the editors) | Missing | One layer per window |
| *Done when:* every demo level, the editors and screenshots match GL on the same Mac. | | |

### 4. Compute and bindless

`supportsCompute` and `dispatch` on compute encoders, storage textures and buffers, memory barriers, and the bindless texture table as argument buffers (tier 2 on Apple silicon). The shader side needs the pointer-free buffer loads from `gfx/D3D12/WORKLIST.md` Phase 1, or Metal's GPU addresses, which can serve `vk::RawBufferLoad` more directly. GPU skinning (`skinC.hlsl`) is the first user. All **Missing**.

### 5. Ray tracing (Metal RT)

| Item | Status | Notes |
|---|---|---|
| `getRayTracingCaps` from `supportsRaytracing` and the GPU family | Missing | The M3 generation onward has hardware ray tracing; the M5 is the first test machine. |
| Bottom-level structures (`MTLPrimitiveAccelerationStructureDescriptor`): build, refit for skinned meshes, compaction | Missing | |
| Top-level structures (`MTLInstanceAccelerationStructureDescriptor`) from `GFXAccelInstance`: transform, instance ID, mask, cull flags; static and per-frame | Missing | |
| `setAccelStructure`, and `useResource` for everything the structures reference | Missing | Metal requires residency to be declared |
| Inline ray queries from the HLSL `RayQuery<>` code (`intersector` in MSL) | Missing | |
| The ray traced effects and the path tracer, each matched against Vulkan's picture | Missing | As in `gfx/D3D12/WORKLIST.md` Phase 5 |

## Testing

Real testing needs the Mac (M5). Until then nothing past "it compiles" can be verified, and even that only for the `.cpp` files on Linux.
