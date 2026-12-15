//-----------------------------------------------------------------------------
// Copyright (c) Torque3D contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
//-----------------------------------------------------------------------------

#ifndef _GFXMETALNATIVE_H_
#define _GFXMETALNATIVE_H_

// The Metal objects behind the device and its window targets, for the
// backend's Objective-C++ files (.mm, built with ARC) only. The C++ headers
// hold pointers to these structs and never see an Apple header.
//
// Include it before any Torque header: core/util/delegate.h defines a macro
// "Delegate" that breaks Apple's headers when it comes first.

#if !defined(__OBJC__) || !__has_feature(objc_arc)
#error "gfxMetalNative.h is for the Metal backend's Objective-C++ files, built with -fobjc-arc"
#endif

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <unordered_map>
#include <vector>
#include <map>

// Torque's headers may follow Apple's.
#include "platform/platform.h"
#include "gfx/gfxEnums.h"
#include "core/util/tVector.h"

/// Frames the CPU may record ahead of the GPU, as on Vulkan.
static const long GFXMetalFramesInFlight = 2;

/// Buffer argument table, per stage. HLSL constant buffers keep their
/// register (b0-b15); vertex streams follow them.
enum GFXMetalBufferIndex
{
   GFXMetalConstantBufferCount = 16,
   GFXMetalVertexBufferBase = 24,   ///< Vertex stream s at 24 + s (four streams).
   GFXMetalDummyVertexBuffer = 30,  ///< Zeros, for inputs the vertex format lacks.
};

/// Texture argument table: texture units (t#) keep their numbers; a compute
/// shader's storage textures (u#) follow them.
enum GFXMetalTextureIndex
{
   GFXMetalStorageTextureBase = 16,
   GFXMetalStorageTextureCount = 8,
};

/// Ray tracing's bindings, in the buffer argument table after the constant
/// buffers: the top-level structures (HLSL space1 t0, t1), the instance
/// table (rtMetalInstances, space1 t2) and the bindless table (space2).
enum GFXMetalRayTracingIndex
{
   GFXMetalAccelBufferBase = 16,
   GFXMetalAccelSlotCount = 2,
   GFXMetalInstanceTableBuffer = 18,
   GFXMetalBindlessBuffer = 19,
   /// The bindless table's sizes, as the Vulkan device's.
   GFXMetalBindless2DCount = 15360,
   GFXMetalBindlessCubeCount = 1024,
};

/// How a GFXFormat is held in Metal.
struct GFXMetalFormatInfo
{
   MTLPixelFormat format = MTLPixelFormatInvalid;  ///< Invalid: unsupported.
   MTLTextureSwizzleChannels swizzle = MTLTextureSwizzleChannelsDefault;
   U32 texelBytes = 0;   ///< As uploaded; 0 for block formats.
   U32 blockBytes = 0;   ///< Bytes per 4x4 block for BC formats, else 0.
   bool expandRGB = false;  ///< 24-bit RGB is expanded to RGBA8 on upload.
   bool isDepth = false;
   bool hasStencil = false;
};

void GFXMetalInitFormats(id<MTLDevice> device);
const GFXMetalFormatInfo& GFXMetalGetFormat(GFXFormat format);
MTLVertexFormat GFXMetalGetVertexFormat(GFXDeclType type);
/// Bytes in a row of texels (or of 4x4 blocks), and the rows, as uploaded.
U32 GFXMetalGetRowPitch(GFXFormat format, U32 width);
U32 GFXMetalGetRowCount(GFXFormat format, U32 height);

/// Memory for one frame: GPU-visible, written by the CPU, reused once the
/// frame's commands have run.
struct GFXMetalTransient
{
   id<MTLBuffer> buffer = nil;
   U32 offset = 0;
   U8* ptr = NULL;
};

/// What a render pass draws into: from the window target (its drawable and
/// depth buffer) or a texture target (its attachments).
struct GFXMetalPassDesc
{
   static const U32 MaxColor = 8;
   id<MTLTexture> color[MaxColor];
   U32 colorLevel[MaxColor] = {};
   U32 colorSlice[MaxColor] = {};
   U32 colorCount = 0;
   id<MTLTexture> depth;
   U32 depthLevel = 0;
   U32 depthSlice = 0;
};

/// The device's Metal objects.
struct GFXMetalNative
{
   id<MTLDevice> device;
   id<MTLCommandQueue> queue;
   /// One count a frame in flight: taken when a frame's command buffer is
   /// made, given back when the GPU has finished it.
   dispatch_semaphore_t frames;
   /// This frame's command buffer, from the first thing the frame records
   /// until the window target presents (or the next frame starts).
   id<MTLCommandBuffer> commands;
   /// The render pass being recorded into commands, if any, and what it
   /// draws into.
   id<MTLRenderCommandEncoder> encoder;
   GFXMetalPassDesc pass;
   /// Copies in this frame's commands (GFXMetalFrameBlitEncoder), between
   /// render passes.
   id<MTLBlitCommandEncoder> frameBlit;
   /// The latest frame the GPU has finished, set on Metal's thread.
   std::atomic<U64> completedFrame{ 0 };
   /// The latest submission the GPU has finished, set on Metal's thread,
   /// and the last command buffer committed with a frame's commands.
   std::atomic<U64> completedSerial{ 0 };
   id<MTLCommandBuffer> lastCommitted;
   /// Occlusion query results (GFXMetalDevice::MaxQueries 64-bit counts).
   id<MTLBuffer> visibility;

   /// Buffers shaders reach by address: storage buffers, compute-written
   /// vertex buffers and the frame memory. Metal doesn't see those uses,
   /// so they stay resident through this set on the queue.
   id<MTLResidencySet> residency;
   bool residencyDirty = false;
   /// Orders encoders around memory shaders reach by address, which Metal
   /// doesn't track: compute encoders wait for it and update it; render
   /// encoders update it, and wait for it after a dispatch.
   id<MTLFence> addressFence;
   bool computeSinceRender = false;
   /// A frame has begun and its first command buffer isn't made yet.
   bool frameStartPending = false;
   bool fenceUpdated = false;
   /// Acceleration structure builds of this frame not yet followed by other
   /// work share this encoder.
   id<MTLAccelerationStructureCommandEncoder> accelEncoder;
   /// Allocations no longer resident once the frame they were last used in
   /// (the first) is done.
   std::vector<std::pair<U64, id<MTLAllocation>>> retiredResident;

   /// The bindless table: an argument buffer (tier 2) of MTLResourceIDs,
   /// the 2D textures' then the cube maps' (HLSL space2 t0 and t1).
   id<MTLBuffer> bindless;
   /// Slots free now, and slots freed once their frame is done.
   std::vector<U32> bindlessFree[2];
   U32 bindlessNext[2] = { 0, 0 };
   std::vector<std::pair<U64, U32>> retiredBindless[2];

   /// Resident buffers by GPU address (start: length, buffer), to find the
   /// buffer a shader-written address is in.
   std::map<U64, std::pair<U64, id<MTLBuffer>>> addressRanges;

   /// Ray tracing's instance table (rtMetalInstances): uint2 rows of
   /// (InstanceID, hit table index), named by instances' user IDs.
   id<MTLBuffer> instanceTable;
   U32 instanceTableRows = 0;
   /// Free row ranges (start, count) in order, and ranges freed once their
   /// frame is done.
   std::vector<std::pair<U32, U32>> freeRows;
   std::vector<std::pair<U64, std::pair<U32, U32>>> retiredRows;
   /// Bound where a compute shader has a storage texture unit with none.
   id<MTLTexture> dummyStorage;

   /// @name Clears waiting for the next render pass's load actions
   /// @{
   U32 clearColorMask = 0;
   MTLClearColor clearColors[GFXMetalPassDesc::MaxColor];
   bool clearDepth = false;
   double clearZ = 1.0;
   bool clearStencil = false;
   U32 clearStencilValue = 0;
   /// @}

   /// @name What the open render pass has bound, to skip repeats
   /// @{
   id<MTLRenderPipelineState> boundPipeline;
   id<MTLDepthStencilState> boundDepthStencil;
   S32 boundViewport[4] = { -1, -1, -1, -1 };
   S32 boundCull = -1, boundFill = -1, boundClamp = -1;
   F32 boundBias[2] = { -1.0f, -1.0f };
   S32 boundStencilRef = -1;
   /// @}
   /// Work for before this frame's commands (mip generation, copies into
   /// textures): its own command buffer, committed first.
   id<MTLCommandBuffer> uploads;
   id<MTLBlitCommandEncoder> uploadBlit;
   /// A command buffer failed: its error, set on Metal's completion thread
   /// (text first, then the flag), reported on the main thread.
   NSString* gpuErrorText;
   std::atomic<bool> gpuFailed{ false };

   /// @name Per-frame memory: chunks for each frame in flight
   /// @{
   struct Chunk
   {
      id<MTLBuffer> buffer;
      U32 used;
   };
   std::vector<Chunk> transient[GFXMetalFramesInFlight];
   U32 transientChunk = 0;   ///< The chunk being filled in this frame's list.
   U32 frameSlot = 0;        ///< Which list this frame fills.
   /// @}

   /// Pipeline states by what built them (GFXMetalDevice::_getPipeline).
   std::unordered_map<U64, id<MTLRenderPipelineState>> pipelines;
   /// Depth-stencil states by state block description.
   std::unordered_map<U32, id<MTLDepthStencilState>> depthStencilStates;
   /// The depth buffer of the window drawn to last: texture targets given
   /// GFXTextureTarget::sDefaultDepthStencil draw with it, as on D3D11.
   id<MTLTexture> windowDepth;
   id<MTLBuffer> dummyVertices;
   id<MTLSamplerState> defaultSampler;
   /// Draws a window's back buffer into its drawable, by drawable format.
   id<MTLRenderPipelineState> presentPipeline;
   MTLPixelFormat presentFormat = MTLPixelFormatInvalid;
   /// Bound where a shader reads a texture unit that has none (D3D11 reads
   /// zeros), by GFXMetalShader::TextureDim.
   id<MTLTexture> dummyTextures[5];
};

/// Ends the frame's open blit and acceleration structure encoders, so
/// other work can be recorded after them. Builds update the address fence,
/// so passes and dispatches after them wait for them.
inline void GFXMetalEndSideEncoders(GFXMetalNative* native)
{
   if (native->frameBlit)
   {
      [native->frameBlit endEncoding];
      native->frameBlit = nil;
   }
   if (native->accelEncoder)
   {
      [native->accelEncoder updateFence:native->addressFence];
      [native->accelEncoder endEncoding];
      native->accelEncoder = nil;
      native->fenceUpdated = true;
      native->computeSinceRender = true;
   }
}


/// A shader's Metal functions, by GFXMetalShader::Stage (vertex, pixel).
struct GFXMetalShaderNative
{
   id<MTLFunction> functions[3];   ///< By GFXMetalShader::Stage.
   /// A compute shader's pipeline, made with its function.
   id<MTLComputePipelineState> computePipeline;
};

/// A texture object's Metal texture.
struct GFXMetalTextureNative
{
   id<MTLTexture> texture;
   /// For a render target with an antialias level: what passes draw into,
   /// resolved into texture by GFXMetalResolve.
   id<MTLTexture> msaa;
   bool shared = false;   ///< CPU-visible: written with replaceRegion.
   /// Its slot in the bindless table (GFXMetalDevice::registerBindless).
   U32 bindless = U32_MAX;
   bool bindlessCube = false;
};

/// A state block's Metal objects (blending is in the pipeline state).
struct GFXMetalStateBlockNative
{
   id<MTLSamplerState> samplers[GFX_TEXTURE_STAGE_COUNT];
   /// For a target with no depth buffer, depth only, and depth and stencil.
   id<MTLDepthStencilState> depthStencil[3];
};

/// A window target's Metal objects.
struct GFXMetalWindowNative
{
   SDL_MetalView view = NULL;
   CAMetalLayer* layer = nil;
   /// This frame's drawable, taken when the frame first draws to the window.
   id<CAMetalDrawable> drawable = nil;
   /// What the engine draws the window into, RGBA8 sRGB as the engine
   /// takes the window's format, drawn into the drawable (BGRA) at present.
   /// Copies of the back buffer are then plain blits.
   id<MTLTexture> backBuffer = nil;
   /// The window's depth-stencil buffer, the drawable's size.
   id<MTLTexture> depth = nil;
};

/// @name The device's frame, for the backend's other files
/// @{

/// Memory for this frame (starting the frame if none is recording).
GFXMetalTransient GFXMetalAllocTransient(U32 size, U32 align);
/// A blit encoder on the command buffer that runs before this frame's:
/// copies into textures and mip generation for textures being loaded.
id<MTLBlitCommandEncoder> GFXMetalUploadEncoder();
/// A blit encoder in this frame's commands, after what the frame has drawn
/// so far (ends the render pass being recorded).
id<MTLBlitCommandEncoder> GFXMetalFrameBlitEncoder();
/// Resolves a multisampled texture into a single-sampled one of the same
/// size and format, after what this frame has drawn into it.
void GFXMetalResolve(id<MTLTexture> msaa, id<MTLTexture> dst);
/// Reads a mip level and slice of a texture into out, rows of
/// width * texelBytes, once the GPU has done everything recorded so far.
bool GFXMetalReadTexture(id<MTLTexture> texture, U32 mip, U32 slice, U32 width, U32 height, U32 texelBytes,
                         Vector<U8>& out);
/// @}

/// Depth formats.
bool GFXMetalGetFormatIsDepth(MTLPixelFormat format);
/// Depth formats with a stencil plane.
bool GFXMetalNativeFormatHasStencil(MTLPixelFormat format);

/// The GPUs Metal offers, in the order the adapters are numbered
/// (gfxMetalAdapters.mm): every GPU on a Mac, the system default elsewhere.
NSArray<id<MTLDevice>>* GFXMetalCopyDevices();

#endif // _GFXMETALNATIVE_H_
