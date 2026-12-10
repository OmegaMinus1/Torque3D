# Preparing the Vulkan work for `development`

Nothing here is to be opened as a pull request until the maintainers ask for
it. This is the plan for when they do: how the branch would be cut into
reviewable pieces, what each piece changes outside `gfx/Vulkan`, and what
must be true first.

The branch (`vulkan/m0-shader-prep`) is 159 commits on top of
`development` at `9521d4361`. About a third of them have nothing to do with
Vulkan: they are engine and script fixes found along the way. Reviewers
should not have to read those inside a renderer PR.

## Before any of it

- Run on NVIDIA (RTX 5060 from 2026-12-16, RTX 2080 Ti from 2026-12-17) and
  Intel with the checklist in `STATUS.md` ("First run on new hardware").
- Build on Windows through SDL, and run D3D11 there, so the D3D11 parity
  claims in `STATUS.md` are checked on D3D11 itself, not from reading code.
- Rebase on the current `development` and rerun `fullcheck.sh`.

## Proposed series, in merge order

Each part builds and runs on its own, and none needs a later one.

1. **Engine and script fixes (no renderer changes).** Console, math, sim,
   sound, vehicles, editors, GUI controls, TSShape, assets, doc-comment
   fixes. Independent of Vulkan; could be several small PRs by area. Includes
   the SDL fix that removes destroyed windows from `mWindowMap`.
2. **Shader portability.** HLSL that DXC (SM 5.0 to SPIR-V) accepts and FXC
   still compiles: `TORQUE_SM`/`TORQUE_VULKAN` defines, no writes to uniform
   globals (including ShaderGen's `invertRoughness` line, which never took
   effect on D3D11), the GLSL ports that went with them. Changes no image on
   D3D11 or GL; `pixdiff.sh` against `development` should show that.
3. **Shared GFX additions** (below). Every new `GFXDevice` function has a
   no-op default and sits behind a capability query, so D3D11 and GL compile
   and behave exactly as before. Small enough to review alone; parts 4 and 5
   need it.
4. **The Vulkan backend.** `Engine/source/gfx/Vulkan`, its CMake option
   (`TORQUE_VULKAN`, off by default upstream; this fork turns it on for
   Linux), `defaults.tscript` choosing it on Linux, and automatic selection
   preferring a hardware Vulkan adapter. `STATUS.md` is the reviewer's map.
5. **Ray-traced effects (optional, later).** The `Vulkan RT*` commits:
   reflections, shadows, GI and their post effects. Off unless
   `$pref::Video::RT::enable` is set. Could stay in the fork until there is
   interest.

## Shared GFX additions (part 3)

| File | Change | Why |
|---|---|---|
| `gfxDevice.h/.cpp` | Compute (`supportsCompute`, `setStorageTexture`, `dispatch`) | Post effects that write images (RT denoise, GI) |
| | `RayTracingCaps`, bindless indices, storage buffers, `allocFrameStorage` | Shaders that look up materials and geometry by index |
| | Acceleration structures (`createBottomAccel`, `updateBottomAccel`, `createTopAccel`, `buildTopAccel`, `setAccelStructure`, `getAccelStats`) | Ray queries |
| | GPU timers (`beginGpuTimer`, `endGpuTimer`, `getGpuTimerNames`, `getGpuTimerMs`, `getFrameTiming`) | Profiling without a vendor tool; D3D11 and GL could implement them later |
| | `getShaderLanguage()` | ShaderGen and shader loading pick HLSL or GLSL by language, not by "is this GL" |
| `gfxAccelStructure.h` | New: geometry and instance descriptions | Part of the above |
| `gfxEnums.h` | `GFXAdapterType::Vulkan`, shader language enum | |
| `gfxAdapter.h` | `mSoftware` | Automatic selection takes CPU renderers last (all three backends set it) |
| `gfxInit.cpp` | Blank or unknown renderer name chooses automatically (Vulkan GPU, D3D11, GL); "D3D" means D3D11 | `-autoVideo` and `-directX` were falling through to D3D11/GL by accident |
| `gfxShader.h/.cpp` | Compute shader file (`mComputeFile`); macro lookup; `mViewGeneration` to skip re-setting unchanged view constants | Compute effects; constant-upload cost |
| `gfxTextureProfile.h` | `UnorderedAccess` flag (storage image) | Compute targets; other backends ignore it |
| `gfxAPI.cpp` | Vulkan's adapter name | |

Bug and doc fixes in shared GFX files, which belong in part 1 instead:
`screenshot.cpp` (tiled screenshots wrote the image twice and leaked the
last tile), `gfxTextureManager.cpp` (a generated texture swapped width and
height and left white mip levels), `gfxCardProfile.cpp` (a wrong doc string).

GUI controls that read the screen (`GuiColorPickerCtrl` eyedropper,
`GuiGradientCtrl` pick) now go through `ScreenShot::_captureBackBuffer` and
retry a frame later if the device can only capture at present (Vulkan).
D3D11 and GL capture at once, as before.

## Splitting the history

The commits are not in this order, and many touch more than one part.
Rather than rewriting the fork's history, cut each part as a fresh branch
from `development`, check out its files from this branch, and commit them
with a message that points back here:

```bash
git switch -c upstream/p3-gfx-additions origin/development
git checkout vulkan/m0-shader-prep -- Engine/source/gfx/gfxDevice.h Engine/source/gfx/gfxDevice.cpp   # and the rest of part 3
```

Part 1 needs care: some fixes sit in files that later parts also change.
Take those hunks with `git checkout -p`.

## What reviewers will ask, and where the answers are

- *Does it change D3D11 or GL?* Only parts 1 and 2 touch shared rendering,
  and `pixdiff.sh` against `development` on GL (and on D3D11, once the
  Windows build runs) should show no change.
- *What isn't done?* `STATUS.md`, Summary and "Gap sweep".
- *How was it tested?* `STATUS.md`, "Measured state", and the T3D-Demos
  scripts (`sweep.sh`, `pixdiff.sh`, `fullcheck.sh`, `deepval.sh`,
  `edtour.sh`).

## OpenVR on Vulkan (not started)

OpenVR (`platform/input/openVR`) submits eye textures only for D3D11 and
GL. It is not in the CMake build upstream (last changed 2018) and includes
D3D11 headers unconditionally, so today it builds nowhere but Windows, and
only by hand. A Vulkan path needs:

1. **Building it at all**: a CMake option, the OpenVR SDK under
   `Engine/lib`, and the D3D11/GL includes behind `TORQUE_D3D11` /
   `TORQUE_OPENGL`.
2. **Extensions at device creation**: `IVRCompositor::GetVulkanInstanceExtensionsRequired`
   and `GetVulkanDeviceExtensionsRequired` must be added when the instance
   and device are made, so the VR provider has to be asked before GFX
   initialises (a hook in `GFXVulkanDevice::init` and `enumerateAdapters`).
3. **The right GPU**: `IVRSystem::GetOutputDevice(..., TextureType_Vulkan, instance)`
   returns the `VkPhysicalDevice` the headset is on; adapter choice
   (`OpenVRProvider::getDisplayDeviceId`, today D3D11 LUIDs only) must
   match it.
4. **Submitting**: fill `vr::VRVulkanTextureData_t` (VkImage, device,
   physical device, instance, queue, queue family, size, format, sample
   count) and pass it as `TextureType_Vulkan` to `Submit` and to
   `IVROverlay::SetOverlayTexture`. The image must be in
   `TRANSFER_SRC_OPTIMAL`, made with `TRANSFER_SRC` and `SAMPLED` usage,
   and the commands that drew it must be submitted before the call; the
   compositor then uses Torque's queue, which nothing else touches during
   the call. That means a small `GFXVulkanDevice` API: the handles above,
   and "prepare this texture for an external reader" (transition, submit,
   transition back after).
5. **Orientation**: Vulkan here renders with D3D's orientation, so the
   D3D11 texture bounds apply unchanged.
6. **Testing**: SteamVR's null headset driver works without hardware for
   submit and validation; a real headset for the rest.

Alternative worth weighing first: OpenXR, which Valve now recommends over
OpenVR and SteamVR runs. `XR_KHR_vulkan_enable2` has the runtime create the
instance and device through callbacks, which covers points 2 and 3.

## Wide view (not part of the Vulkan series)

`GuiTSCtrl` can draw a wide field of view without stretching the edges
(`wideProjection`, `wideFov`, `paniniDistance`, `wideQuality`,
`wideSkipEffects`; `gui/3d/guiTSWideView.cpp`, shaders in
`core/rendering/shaders/wideView`). It renders up to six 90-degree views
around the camera, each through the full pipeline, and a full-control pass
fuses them with a panini, cylindrical or stereographic projection
(`rectilinear` builds an ordinary perspective from the faces, for checking).
It uses no API-specific code, so it works on D3D11, GL and Vulkan alike and
would be its own PR. `project()` and `unproject()` go through the
projection, so HUD markers and picking stay on target.

Tested on PacificLevel (AMD, Linux, 1853x1048): every projection on Vulkan
(0 validation errors) and GL; the fused `rectilinear` view projects a test
point to the same pixel as the ordinary view (within 0.01 px), and no face
seams are visible. Frame rate on Vulkan without validation: ordinary 102-105,
panini 150 degrees 62, cylindrical 220 degrees 74, stereographic 200 degrees
87, panini 100 degrees 48 (narrower views render larger faces to keep the
centre sharp; `wideQuality` trades this off).

Known limits:

- Screen-space effects (SSAO, depth of field, light rays, bloom) run once
  per face. Lens effects that darken or smear a face's edge (vignette,
  chromatic aberration, camera motion blur) are skipped by default through
  `wideSkipEffects`; HDR eye adaptation runs once per face per frame.
- A first-person weapon and arms are left out of the faces and drawn
  unwarped, from one more render of the ordinary view. That render covers
  only the weapon's screen area (bounded from its animated bones) and is
  only as deep as the weapon, and it leaves HDR eye adaptation alone. It
  costs about 50 to 45 fps at panini 150 on the RX 7600S (the first version,
  a full ordinary view, cost 50 to 38).
- `drawLine()` and anything else that reads `getLastProjectionMatrix()`
  gets the front view's projection, which is right only near the centre.
- Tiled screenshots fall back to the ordinary view.

Found on the way: `WaterPlane::innerRender` built a singular matrix (fatal
assert) whenever the camera looked straight up or down; fixed separately, as
a bug fix for part 1.
