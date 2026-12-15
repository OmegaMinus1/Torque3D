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

// Apple's headers first (gfxMetalNative.h explains).
#include "gfx/Metal/gfxMetalNative.h"

#include "platform/platform.h"
#include "gfx/Metal/gfxMetalDevice.h"
#include "gfx/Metal/gfxMetalUtils.h"
#include "gfx/Metal/gfxMetalBuffer.h"
#include "gfx/Metal/gfxMetalTexture.h"
#include "gfx/Metal/gfxMetalShader.h"
#include "gfx/Metal/gfxMetalTarget.h"
#include "gfx/Metal/gfxMetalResources.h"
#include "gfx/Metal/gfxMetalAccel.h"
#include "gfx/screenshot.h"
#include "gfx/video/videoCapture.h"
#include "materials/shaderData.h"
#include "shaderGen/shaderGen.h"
#include "console/simBase.h"
#include "core/util/safeDelete.h"
#include "windowManager/platformWindow.h"
#include "windowManager/platformWindowMgr.h"
#include "gfx/bitmap/gBitmap.h"
#include "materials/matTextureTarget.h"
#include "console/engineAPI.h"

GFXAdapter::CreateDeviceInstanceDelegate GFXMetalDevice::mCreateDeviceInstance(GFXMetalDevice::createInstance);

GFXDevice* GFXMetalDevice::createInstance(U32 adapterIndex)
{
   return new GFXMetalDevice(adapterIndex);
}

static GFXMetalDevice* metalDevice()
{
   return static_cast<GFXMetalDevice*>(GFX);
}

/// The window's back buffer as RGB, read once the GPU has drawn it (NULL without a window).
static GBitmap* GFXMetalReadBackBuffer()
{
   GFXMetalWindowTarget* target = dynamic_cast<GFXMetalWindowTarget*>(GFX->getActiveRenderTarget());
   // Outside rendering the active target may be a texture target: use
   // the first window's.
   if (!target && WindowManager && WindowManager->getFirstWindow())
      target = dynamic_cast<GFXMetalWindowTarget*>(WindowManager->getFirstWindow()->getGFXTarget());
   id<MTLTexture> backBuffer = target ? target->getNative()->backBuffer : nil;
   if (!backBuffer)
      return NULL;

   const U32 w = (U32)backBuffer.width, h = (U32)backBuffer.height;
   Vector<U8> texels;
   if (!GFXMetalReadTexture(backBuffer, 0, 0, w, h, 4, texels))
      return NULL;
   GBitmap* bitmap = new GBitmap(w, h, false, GFXFormatR8G8B8);
   U8* dst = bitmap->getWritableBits();
   const U8* src = texels.address();
   for (U32 i = 0; i < w * h; i++, src += 4, dst += 3)
   {
      dst[0] = src[0];
      dst[1] = src[1];
      dst[2] = src[2];
   }
   return bitmap;
}

/// Screenshots: the window's back buffer.
class GFXMetalScreenShot : public ScreenShot
{
protected:
   GBitmap* _captureBackBuffer() override { return GFXMetalReadBackBuffer(); }
};

/// Video capture (startVideoCapture) frames. The canvas asks before it draws the next frame, so
/// the back buffer (a texture of its own, copied to the drawable at present) still holds the
/// last one; the read waits for the GPU.
class GFXMetalFrameGrabber : public VideoFrameGrabber
{
   GBitmap* mLast;

protected:
   void captureBackBuffer() override
   {
      if (GBitmap* bitmap = GFXMetalReadBackBuffer())
      {
         delete mLast;
         mLast = bitmap;
      }
   }

   void makeBitmap() override
   {
      if (!mLast)
         return;
      // Frames go out at the encoder's size (mResolution), which can be larger than the back buffer:
      // Theora rounds both sides up to a multiple of 16 and reads rows that wide. The edge pixels
      // repeat into the extra columns and rows, as on Vulkan.
      const U32 srcW = mLast->getWidth(), srcH = mLast->getHeight();
      const U32 outW = mResolution.x > 0 ? (U32)mResolution.x : srcW;
      const U32 outH = mResolution.y > 0 ? (U32)mResolution.y : srcH;
      if (outW == srcW && outH == srcH)
      {
         pushNewBitmap(new GBitmap(*mLast));
         return;
      }
      GBitmap* out = new GBitmap(outW, outH, false, mLast->getFormat());
      const U32 bpp = mLast->getBytesPerPixel();
      const U32 copyW = getMin(srcW, outW);
      for (U32 y = 0; y < outH; y++)
      {
         const U8* src = mLast->getAddress(0, getMin(y, srcH - 1));
         U8* dst = out->getAddress(0, y);
         dMemcpy(dst, src, copyW * bpp);
         for (U32 x = copyW; x < outW; x++)
            dMemcpy(dst + x * bpp, src + (copyW - 1) * bpp, bpp);
      }
      pushNewBitmap(out);
   }

   void releaseTextures() override
   {
      delete mLast;
      mLast = NULL;
   }

public:
   GFXMetalFrameGrabber() : mLast(NULL) {}
   ~GFXMetalFrameGrabber() { delete mLast; }
};

static GFXMetalFrameGrabber* sFrameGrabber = NULL;

/// Each frame's memory starts as one chunk this size; larger requests get
/// chunks of their own size.
static const U32 kTransientChunkSize = 4 << 20;

//-----------------------------------------------------------------------------
// Lifecycle
//-----------------------------------------------------------------------------

GFXMetalDevice::GFXMetalDevice(U32 adapterIndex)
   : mNative(new GFXMetalNative()),
     mReportedGpuError(false),
     mAdapterIndex(adapterIndex),
     mPixVersion(5.0f),
     mFrameNumber(0),
     mSubmitSerial(1),
     mActiveQuery(-1),
     mFrameOpen(false),
     mCurrentState(NULL),
     mCurrentDecl(NULL),
     mDrawInstances(0)
{
   mClipRect.set(0, 0, 0, 0);
   for (U32 i = 0; i < GFX_TEXTURE_STAGE_COUNT; i++)
      mUnitTextures[i] = NULL;
   for (U32 i = 0; i < GS_COUNT; i++)
      mModelViewProjSC[i] = NULL;
   mTextureManager = new GFXMetalTextureManager();
}

GFXMetalDevice::~GFXMetalDevice()
{
   for (VertexDeclMap::Iterator i = mVertexDecls.begin(); i != mVertexDecls.end(); ++i)
      delete i->value;
   mVertexDecls.clear();

   if (sFrameGrabber)
   {
      // At shutdown the video capture singleton may be gone before the device.
      if (VideoCapture* vidcap = ManagedSingleton<VideoCapture>::instanceOrNull())
         vidcap->setFrameGrabber(NULL);
      delete sFrameGrabber;
      sFrameGrabber = NULL;
   }
   SAFE_DELETE(mCardProfiler);
   SAFE_DELETE(gScreenShot);
   delete mNative;
}

void GFXMetalDevice::init(const GFXVideoMode& mode, PlatformWindow* window)
{
   if (mInitialized)
      return;

   // The GPU the adapter was listed for (the same order as enumeration).
   @autoreleasepool
   {
      NSArray<id<MTLDevice>>* devices = GFXMetalCopyDevices();
      if (mAdapterIndex < devices.count)
         mNative->device = devices[mAdapterIndex];
   }
   if (!mNative->device)
      mNative->device = MTLCreateSystemDefaultDevice();
   AssertISV(mNative->device, "Metal: no GPU for the chosen adapter");

   mNative->queue = [mNative->device newCommandQueue];
   mNative->queue.label = @"Torque3D";
   mNative->frames = dispatch_semaphore_create(GFXMetalFramesInFlight);
   GFXMetalInitFormats(mNative->device);
   _initDefaults();

   // Metal's API validation is turned on from outside the process
   // (MTL_DEBUG_LAYER=1, or Xcode's scheme), not by the device.
   Con::printf("Metal: %s, %s, %llu MB working set%s", mNative->device.name.UTF8String,
               mNative->device.hasUnifiedMemory ? "unified memory" : "dedicated memory",
               (unsigned long long)(mNative->device.recommendedMaxWorkingSetSize >> 20),
               mNative->device.supportsRaytracing ? ", ray tracing" : "");

   mCardProfiler = new GFXMetalCardProfiler(getAdapter().getName(),
                                            (U32)(mNative->device.recommendedMaxWorkingSetSize >> 20));
   mCardProfiler->init();

   gScreenShot = new GFXMetalScreenShot();
   if (!sFrameGrabber)
   {
      sFrameGrabber = new GFXMetalFrameGrabber();
      VIDCAP->setFrameGrabber(sFrameGrabber);
   }

   mInitialized = true;
   deviceInited();
}

void GFXMetalDevice::_initDefaults()
{
   id<MTLDevice> device = mNative->device;

   // Compute: buffers reached by address stay resident through a set on
   // the queue (macOS 15); a fence orders encoders around them.
   if (@available(macOS 15.0, *))
   {
      MTLResidencySetDescriptor* residency = [MTLResidencySetDescriptor new];
      residency.label = @"Buffers reached by address";
      NSError* error = nil;
      mNative->residency = [device newResidencySetWithDescriptor:residency error:&error];
      if (mNative->residency)
         [mNative->queue addResidencySet:mNative->residency];
      else
         Con::errorf("Metal: no residency set: %s", error.localizedDescription.UTF8String);
   }
   mNative->addressFence = [device newFence];
   mNative->addressFence.label = @"Memory reached by address";
   MTLTextureDescriptor* storage =
      [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float width:1 height:1 mipmapped:NO];
   storage.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
   storage.storageMode = MTLStorageModePrivate;
   mNative->dummyStorage = [device newTextureWithDescriptor:storage];
   mNative->dummyStorage.label = @"Unbound storage texture";

   // Shaders read buffers by address; there are no acceleration structures
   // or bindless tables yet.
   mRayTracingCaps = RayTracingCaps();
   mRayTracingCaps.bufferDeviceAddress = mNative->residency != nil;
   mRayTracingCaps.int64 = true;

   // The bindless table: an argument buffer of texture IDs (tier 2, which
   // every Apple silicon GPU has), its textures resident through the set.
   if (mNative->residency && device.argumentBuffersSupport >= MTLArgumentBuffersTier2)
   {
      const NSUInteger bytes = (GFXMetalBindless2DCount + GFXMetalBindlessCubeCount) * sizeof(MTLResourceID);
      mNative->bindless = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
      mNative->bindless.label = @"Bindless textures";
      dMemset(mNative->bindless.contents, 0, bytes);
      mRayTracingCaps.bindless = true;
      mRayTracingCaps.maxBindlessTextures = GFXMetalBindless2DCount;
      Con::printf("Metal: bindless texture table with %u slots, %u for cube maps",
                  (U32)GFXMetalBindless2DCount, (U32)GFXMetalBindlessCubeCount);
   }

   // Ray tracing: inline ray queries in any stage, on GPUs that have it
   // (the M3 generation on, in hardware); the instance table starts small.
   if (mRayTracingCaps.bindless && device.supportsRaytracing && device.supportsRaytracingFromRender)
   {
      mRayTracingCaps.accelerationStructures = true;
      mRayTracingCaps.rayQuery = true;
      mRayTracingCaps.maxInstances = 1 << 24;
      mRayTracingCaps.maxPrimitives = 1 << 28;
      allocInstanceRows(1);
      releaseInstanceRows(0, 1);
      // Bound where a shader traces a slot with nothing set.
      mEmptyTop = createTopAccel();
      buildTopAccel(mEmptyTop, NULL, 0);
      Con::printf("Metal: ray tracing with acceleration structures and ray queries");
   }

   // Occlusion query results, one 64-bit count per query.
   mNative->visibility = [device newBufferWithLength:MaxQueries * sizeof(U64) options:MTLResourceStorageModeShared];
   dMemset(mNative->visibility.contents, 0, MaxQueries * sizeof(U64));
   mNative->visibility.label = @"Occlusion queries";
   for (S32 i = MaxQueries - 1; i >= 0; i--)
      mFreeQuerySlots.push_back(i);

   // Zeros for vertex inputs the format lacks, read with a constant step.
   mNative->dummyVertices = [device newBufferWithLength:256 options:MTLResourceStorageModeShared];
   dMemset(mNative->dummyVertices.contents, 0, 256);

   MTLSamplerDescriptor* sampler = [MTLSamplerDescriptor new];
   sampler.minFilter = MTLSamplerMinMagFilterLinear;
   sampler.magFilter = MTLSamplerMinMagFilterLinear;
   mNative->defaultSampler = [device newSamplerStateWithDescriptor:sampler];

   // 1x1 zero textures of each kind a shader can declare.
   const MTLTextureType types[5] = { MTLTextureType2D, MTLTextureType2DArray, MTLTextureType3D, MTLTextureTypeCube,
                                     MTLTextureTypeCubeArray };
   const U32 zeros[6] = {};
   for (U32 i = 0; i < 5; i++)
   {
      MTLTextureDescriptor* desc = [MTLTextureDescriptor new];
      desc.textureType = types[i];
      desc.pixelFormat = MTLPixelFormatRGBA8Unorm;
      desc.width = desc.height = 1;
      desc.usage = MTLTextureUsageShaderRead;
      desc.storageMode = MTLStorageModeShared;
      id<MTLTexture> tex = [device newTextureWithDescriptor:desc];
      const U32 slices = (types[i] == MTLTextureTypeCube || types[i] == MTLTextureTypeCubeArray) ? 6 : 1;
      for (U32 s = 0; s < slices; s++)
         [tex replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 slice:s withBytes:zeros bytesPerRow:4
              bytesPerImage:0];
      tex.label = @"Unbound texture unit";
      mNative->dummyTextures[i] = tex;
   }
}

void GFXMetalDevice::preDestroy()
{
   // Everything recorded runs, and finishes before resources are freed.
   if (mNative->queue)
   {
      submitAndWait();
      id<MTLCommandBuffer> last = [mNative->queue commandBuffer];
      [last commit];
      [last waitUntilCompleted];
   }

   for (U32 i = 0; i < GS_COUNT; i++)
   {
      mGenericShaderBuffer[i] = NULL;
      mGenericShader[i] = NULL;
   }
   mCurrentShader = NULL;
   for (U32 i = 0; i < GFX_TEXTURE_STAGE_COUNT; i++)
      mUnitTextures[i] = NULL;

   // Kill the textures while this device's texture manager can still free
   // them, as the GL and Vulkan devices do: textures still referenced (the
   // manager's pooled render targets, say) are otherwise freed by the base
   // manager's destructor, through a pure virtual.
   if (mTextureManager)
      mTextureManager->kill();
   Parent::preDestroy();
}

void GFXMetalDevice::enumerateVideoModes()
{
   mVideoModes.clear();
   for (U32 i = 0; i < getAdapter().mAvailableModes.size(); i++)
      mVideoModes.push_back(getAdapter().mAvailableModes[i]);
}

//-----------------------------------------------------------------------------
// Debug groups
//-----------------------------------------------------------------------------

void GFXMetalDevice::enterDebugEvent(ColorI color, const char* name)
{
   if (mNative->encoder)
      [mNative->encoder pushDebugGroup:@(name ? name : "")];
}

void GFXMetalDevice::leaveDebugEvent()
{
   if (mNative->encoder)
      [mNative->encoder popDebugGroup];
}

void GFXMetalDevice::setDebugMarker(ColorI color, const char* name)
{
   if (mNative->encoder)
      [mNative->encoder insertDebugSignpost:@(name ? name : "")];
}

GFXFormat GFXMetalDevice::selectSupportedFormat(GFXTextureProfile* profile, const Vector<GFXFormat>& formats,
                                                bool texture, bool mustblend, bool mustfilter)
{
   // The first that Metal holds (gfxMetalFormats.mm).
   for (U32 i = 0; i < formats.size(); i++)
      if (GFXMetalGetFormat(formats[i]).format != MTLPixelFormatInvalid)
         return formats[i];
   return GFXFormatR8G8B8A8;
}

//-----------------------------------------------------------------------------
// Resource creation
//-----------------------------------------------------------------------------

GFXCubemap* GFXMetalDevice::createCubemap()
{
   GFXMetalCubemap* cube = new GFXMetalCubemap();
   cube->registerResourceWithDevice(this);
   return cube;
}

GFXCubemapArray* GFXMetalDevice::createCubemapArray()
{
   GFXMetalCubemapArray* cubeArray = new GFXMetalCubemapArray();
   cubeArray->registerResourceWithDevice(this);
   return cubeArray;
}

GFXTextureArray* GFXMetalDevice::createTextureArray()
{
   GFXMetalTextureArray* texArray = new GFXMetalTextureArray();
   texArray->registerResourceWithDevice(this);
   return texArray;
}

GFXTextureTarget* GFXMetalDevice::allocRenderToTextureTarget(bool genMips)
{
   GFXMetalTextureTarget* target = new GFXMetalTextureTarget(genMips);
   target->registerResourceWithDevice(this);
   return target;
}

GFXWindowTarget* GFXMetalDevice::allocWindowTarget(PlatformWindow* window)
{
   AssertFatal(window, "GFXMetalDevice::allocWindowTarget - no window");

   // The window manager makes the first window before anything else asks
   // the device for work, as on Vulkan: the device starts here.
   if (!mInitialized)
      init(window->getVideoMode(), window);

   GFXMetalWindowTarget* target = new GFXMetalWindowTarget(this, window);
   target->registerResourceWithDevice(this);
   return target;
}

GFXShader* GFXMetalDevice::createShader()
{
   GFXMetalShader* shader = new GFXMetalShader();
   shader->registerResourceWithDevice(this);
   return shader;
}

GFXFence* GFXMetalDevice::createFence()
{
   GFXMetalFence* fence = new GFXMetalFence(this);
   fence->registerResourceWithDevice(this);
   return fence;
}

GFXOcclusionQuery* GFXMetalDevice::createOcclusionQuery()
{
   GFXMetalOcclusionQuery* query = new GFXMetalOcclusionQuery(this);
   query->registerResourceWithDevice(this);
   return query;
}

GFXStateBlockRef GFXMetalDevice::createStateBlockInternal(const GFXStateBlockDesc& desc)
{
   return new GFXMetalStateBlock(desc);
}

GFXVertexBuffer* GFXMetalDevice::allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                                   GFXBufferType bufferType, void* data)
{
   GFXMetalVertexBuffer* buffer = new GFXMetalVertexBuffer(this, numVerts, vertexFormat, vertSize, bufferType, data);
   buffer->registerResourceWithDevice(this);
   return buffer;
}

GFXPrimitiveBuffer* GFXMetalDevice::allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives,
                                                         GFXBufferType bufferType, void* data)
{
   GFXMetalPrimitiveBuffer* buffer = new GFXMetalPrimitiveBuffer(this, numIndices, numPrimitives, bufferType, data);
   buffer->registerResourceWithDevice(this);
   return buffer;
}

GFXVertexDecl* GFXMetalDevice::allocVertexDecl(const GFXVertexFormat* vertexFormat)
{
   const String& key = vertexFormat->getDescription();
   VertexDeclMap::Iterator i = mVertexDecls.find(key);
   if (i != mVertexDecls.end())
      return i->value;

   GFXMetalVertexDecl* decl = new GFXMetalVertexDecl(vertexFormat);
   mVertexDecls.insert(key, decl);
   return decl;
}

//-----------------------------------------------------------------------------
// Shaders
//-----------------------------------------------------------------------------

void GFXMetalDevice::setShader(GFXShader* shader, bool force)
{
   if (shader)
      mCurrentShader = shader;
   else
      setupGenericShaders();
}

void GFXMetalDevice::setupGenericShaders(GenericShaderType type)
{
   AssertFatal(type != GSTargetRestore, "");

   // The same fixed-function shaders as the D3D11 and Vulkan devices.
   if (mGenericShader[GSColor] == NULL)
   {
      static const char* files[][2] = {
         { "/fixedFunction/colorV.hlsl", "/fixedFunction/colorP.hlsl" },                     // GSColor
         { "/fixedFunction/modColorTextureV.hlsl", "/fixedFunction/modColorTextureP.hlsl" }, // GSModColorTexture
         { "/fixedFunction/addColorTextureV.hlsl", "/fixedFunction/addColorTextureP.hlsl" }, // GSAddColorTexture
         { "/fixedFunction/textureV.hlsl", "/fixedFunction/textureP.hlsl" },                 // GSTexture
      };
      const GenericShaderType types[] = { GSColor, GSModColorTexture, GSAddColorTexture, GSTexture };

      for (U32 i = 0; i < 4; i++)
      {
         ShaderData* shaderData = new ShaderData();
         shaderData->setField("DXVertexShaderFile", ShaderGen::smCommonShaderPath + String(files[i][0]));
         shaderData->setField("DXPixelShaderFile", ShaderGen::smCommonShaderPath + String(files[i][1]));
         shaderData->setField("pixVersion", "5.0");
         shaderData->registerObject();
         mGenericShader[types[i]] = shaderData->getShader();
         if (mGenericShader[types[i]])
         {
            mGenericShaderBuffer[types[i]] = mGenericShader[types[i]]->allocConstBuffer();
            mModelViewProjSC[types[i]] = mGenericShader[types[i]]->getShaderConstHandle("$modelView");
         }
         Sim::getRootGroup()->addObject(shaderData);
      }
   }

   if (!mGenericShader[type])
      return;

   MatrixF tempMatrix = mProjectionMatrix * mViewMatrix * mWorldMatrix[mWorldStackSize];
   mGenericShaderBuffer[type]->setSafe(mModelViewProjSC[type], tempMatrix);

   setShader(mGenericShader[type]);
   setShaderConstBuffer(mGenericShaderBuffer[type]);
}

//-----------------------------------------------------------------------------
// State
//-----------------------------------------------------------------------------

void GFXMetalDevice::setStateBlockInternal(GFXStateBlock* block, bool force)
{
   mCurrentState = static_cast<GFXMetalStateBlock*>(block);
}

void GFXMetalDevice::setShaderConstBufferInternal(GFXShaderConstBuffer* buffer)
{
   // Read from mCurrentShaderConstBuffer when drawing.
}

void GFXMetalDevice::setTextureInternal(U32 textureUnit, const GFXTextureObject* texture)
{
   setTextureUnit(textureUnit, static_cast<GFXMetalTextureObject*>(const_cast<GFXTextureObject*>(texture)));
}

void GFXMetalDevice::setTextureUnit(U32 unit, GFXMetalTextureObject* texture)
{
   if (unit < GFX_TEXTURE_STAGE_COUNT)
      mUnitTextures[unit] = texture;
}

void GFXMetalDevice::setVertexDecl(const GFXVertexDecl* decl)
{
   mCurrentDecl = static_cast<const GFXMetalVertexDecl*>(decl);
}

void GFXMetalDevice::setVertexStreamFrequency(U32 stream, U32 frequency)
{
   if (stream == 0)
      mDrawInstances = frequency;
}

//-----------------------------------------------------------------------------
// Frames
//-----------------------------------------------------------------------------

U64 GFXMetalDevice::getCompletedFrame() const
{
   return mNative->completedFrame.load(std::memory_order_acquire);
}

void GFXMetalDevice::ensureCommandBuffer()
{
   if (mNative->commands)
      return;

   if (!mFrameOpen)
   {
      // A frame's count comes back when the GPU has finished its commands;
      // that frame's memory slot is then free.
      dispatch_semaphore_wait(mNative->frames, DISPATCH_TIME_FOREVER);
      mFrameNumber++;
      mFrameOpen = true;
      mNative->frameSlot = (U32)(mFrameNumber % GFXMetalFramesInFlight);
      mNative->frameStartPending = true;
      // Last frame's build counts.
      mAccelStats.bottomBuildsLastFrame = mAccelFrameStats.bottomBuildsLastFrame;
      mAccelStats.topInstancesLastFrame = mAccelFrameStats.topInstancesLastFrame;
      mAccelStats.buildCpuMsLastFrame = mAccelFrameStats.buildCpuMsLastFrame;
      mAccelFrameStats = AccelStats();
      _freeRetiredRows();
      mNative->transientChunk = 0;
      for (auto& chunk : mNative->transient[mNative->frameSlot])
         chunk.used = 0;
      updateResidency();

      // As the Vulkan device on device loss: say so once.
      if (mNative->gpuFailed.load(std::memory_order_acquire) && !mReportedGpuError)
      {
         mReportedGpuError = true;
         Con::errorf("Metal: the GPU failed a frame: %s", mNative->gpuErrorText.UTF8String);
      }
   }
   const bool newFrame = mNative->frameStartPending;
   mNative->frameStartPending = false;

   mNative->commands = [mNative->queue commandBuffer];
   GFXMetalNative* native = mNative;
   const U64 serial = mSubmitSerial;
   [mNative->commands addCompletedHandler:^(id<MTLCommandBuffer> done) {
      // Command buffers complete in order on the queue.
      native->completedSerial.store(serial, std::memory_order_release);
      // Metal's thread: the console is the main thread's.
      if (done.status == MTLCommandBufferStatusError && !native->gpuFailed.load(std::memory_order_relaxed))
      {
         native->gpuErrorText = done.error.localizedDescription;
         native->gpuFailed.store(true, std::memory_order_release);
      }
   }];
   // Compactions whose sizes the GPU wrote in a finished frame.
   if (newFrame && !mPendingCompactions.empty())
      _processCompactions();
}

GFXMetalTransient GFXMetalAllocTransient(U32 size, U32 align)
{
   GFXMetalDevice* device = metalDevice();
   GFXMetalNative* native = device->getNative();
   device->ensureCommandBuffer();

   std::vector<GFXMetalNative::Chunk>& chunks = native->transient[native->frameSlot];
   align = getMax(align, 16U);
   for (;; native->transientChunk++)
   {
      if (native->transientChunk >= chunks.size())
      {
         GFXMetalNative::Chunk chunk;
         chunk.buffer = [native->device newBufferWithLength:getMax(kTransientChunkSize, size)
                                                    options:MTLResourceStorageModeShared |
                                                            MTLResourceCPUCacheModeWriteCombined];
         chunk.buffer.label = @"Frame memory";
         chunk.used = 0;
         // allocFrameStorage hands out addresses in it.
         device->makeResident((__bridge void*)chunk.buffer);
         chunks.push_back(chunk);
      }
      GFXMetalNative::Chunk& chunk = chunks[native->transientChunk];
      const U32 offset = (chunk.used + align - 1) & ~(align - 1);
      if (offset + size <= chunk.buffer.length)
      {
         chunk.used = offset + size;
         GFXMetalTransient out;
         out.buffer = chunk.buffer;
         out.offset = offset;
         out.ptr = (U8*)chunk.buffer.contents + offset;
         return out;
      }
   }
}

id<MTLBlitCommandEncoder> GFXMetalUploadEncoder()
{
   GFXMetalNative* native = metalDevice()->getNative();
   if (!native->uploads)
   {
      native->uploads = [native->queue commandBuffer];
      native->uploads.label = @"Uploads";
   }
   if (!native->uploadBlit)
      native->uploadBlit = [native->uploads blitCommandEncoder];
   return native->uploadBlit;
}

id<MTLBlitCommandEncoder> GFXMetalFrameBlitEncoder()
{
   GFXMetalDevice* device = metalDevice();
   GFXMetalNative* native = device->getNative();
   device->endRenderPass();
   device->ensureCommandBuffer();
   if (!native->frameBlit)
   {
      GFXMetalEndSideEncoders(native);
      native->frameBlit = [native->commands blitCommandEncoder];
   }
   return native->frameBlit;
}

void GFXMetalResolve(id<MTLTexture> msaa, id<MTLTexture> dst)
{
   GFXMetalDevice* device = metalDevice();
   GFXMetalNative* native = device->getNative();
   if (!msaa || !dst)
      return;
   device->endRenderPass();
   device->ensureCommandBuffer();
   GFXMetalEndSideEncoders(native);
   // A pass that draws nothing: its store action resolves.
   MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
   const bool depth = GFXMetalGetFormatIsDepth(msaa.pixelFormat);
   MTLRenderPassAttachmentDescriptor* attachment =
      depth ? (MTLRenderPassAttachmentDescriptor*)pass.depthAttachment : pass.colorAttachments[0];
   attachment.texture = msaa;
   attachment.loadAction = MTLLoadActionLoad;
   attachment.storeAction = MTLStoreActionStoreAndMultisampleResolve;
   attachment.resolveTexture = dst;
   if (depth)
      pass.depthAttachment.depthResolveFilter = MTLMultisampleDepthResolveFilterSample0;
   [[native->commands renderCommandEncoderWithDescriptor:pass] endEncoding];
}

bool GFXMetalReadTexture(id<MTLTexture> texture, U32 mip, U32 slice, U32 width, U32 height, U32 texelBytes,
                         Vector<U8>& out)
{
   GFXMetalDevice* device = metalDevice();
   GFXMetalNative* native = device->getNative();
   device->submitAndWait();

   const U32 rowBytes = width * texelBytes;
   out.setSize(rowBytes * height);
   const MTLRegion region = MTLRegionMake2D(0, 0, width, height);
   if (texture.storageMode == MTLStorageModeShared)
   {
      [texture getBytes:out.address() bytesPerRow:rowBytes bytesPerImage:0 fromRegion:region mipmapLevel:mip
                  slice:slice];
      return true;
   }

   id<MTLBuffer> readback = [native->device newBufferWithLength:getMax((U32)out.size(), 4U)
                                                         options:MTLResourceStorageModeShared];
   id<MTLCommandBuffer> commands = [native->queue commandBuffer];
   id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
   [blit copyFromTexture:texture sourceSlice:slice sourceLevel:mip sourceOrigin:MTLOriginMake(0, 0, 0)
              sourceSize:MTLSizeMake(width, height, 1) toBuffer:readback destinationOffset:0
     destinationBytesPerRow:rowBytes destinationBytesPerImage:rowBytes * height];
   [blit endEncoding];
   [commands commit];
   [commands waitUntilCompleted];
   dMemcpy(out.address(), readback.contents, out.size());
   return commands.status == MTLCommandBufferStatusCompleted;
}

void GFXMetalDevice::flushUploads()
{
   if (mNative->uploadBlit)
   {
      [mNative->uploadBlit endEncoding];
      mNative->uploadBlit = nil;
   }
   if (mNative->uploads)
   {
      [mNative->uploads commit];
      mNative->uploads = nil;
   }
}

void GFXMetalDevice::submitAndWait()
{
   endRenderPass();
   GFXMetalEndSideEncoders(mNative);
   flushUploads();
   if (mNative->commands)
   {
      updateResidency();
      [mNative->commands commit];
      [mNative->commands waitUntilCompleted];
      mNative->lastCommitted = nil;
      mNative->commands = nil;
      mSubmitSerial++;
   }
}

U64 GFXMetalDevice::getCompletedSerial() const
{
   return mNative->completedSerial.load(std::memory_order_acquire);
}

void GFXMetalDevice::waitForSerial(U64 serial)
{
   if (getCompletedSerial() >= serial)
      return;
   if (serial >= mSubmitSerial)
   {
      submitAndWait();
      return;
   }
   // The last one committed finishes after the ones before it.
   id<MTLCommandBuffer> last = mNative->lastCommitted;
   if (last)
      [last waitUntilCompleted];
}

S32 GFXMetalDevice::allocQuerySlot()
{
   if (mFreeQuerySlots.empty())
      return -1;
   const S32 slot = mFreeQuerySlots.last();
   mFreeQuerySlots.pop_back();
   return slot;
}

void GFXMetalDevice::freeQuerySlot(S32 slot)
{
   if (slot < 0)
      return;
   if (mActiveQuery == slot)
      endQuery();
   mFreeQuerySlots.push_back(slot);
}

void GFXMetalDevice::beginQuery(S32 slot)
{
   mActiveQuery = slot;
   if (mNative->encoder)
      [mNative->encoder setVisibilityResultMode:MTLVisibilityResultModeCounting offset:slot * sizeof(U64)];
}

void GFXMetalDevice::endQuery()
{
   if (mNative->encoder && mActiveQuery >= 0)
      [mNative->encoder setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];
   mActiveQuery = -1;
}

U64* GFXMetalDevice::getQueryResults() const
{
   return (U64*)mNative->visibility.contents;
}

bool GFXMetalDevice::beginSceneInternal()
{
   ensureCommandBuffer();
   mCanCurrentlyRender = true;
   return mCanCurrentlyRender;
}

void GFXMetalDevice::endSceneInternal()
{
   mCanCurrentlyRender = false;
}

/// Draws a back buffer into a drawable of the same size: one triangle over
/// the window, reading texels one to one. sRGB in and out, so the bytes
/// come through unchanged.
static const char* kPresentShader = R"(
#include <metal_stdlib>
using namespace metal;
struct PresentVertex { float4 pos [[position]]; };
vertex PresentVertex presentVertex(uint id [[vertex_id]])
{
   float2 uv = float2((id << 1) & 2, id & 2);
   PresentVertex out;
   out.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
   return out;
}
fragment float4 presentPixel(PresentVertex in [[stage_in]], texture2d<float> src [[texture(0)]])
{
   uint2 size = uint2(src.get_width(), src.get_height());
   return src.read(min(uint2(in.pos.xy), size - 1));
}
)";

static id<MTLRenderPipelineState> presentPipeline(GFXMetalNative* native, MTLPixelFormat format)
{
   if (native->presentPipeline && native->presentFormat == format)
      return native->presentPipeline;
   NSError* error = nil;
   id<MTLLibrary> library = [native->device newLibraryWithSource:@(kPresentShader) options:nil error:&error];
   if (!library)
   {
      Con::errorf("Metal: the present shader didn't compile: %s", error.localizedDescription.UTF8String);
      return nil;
   }
   MTLRenderPipelineDescriptor* desc = [MTLRenderPipelineDescriptor new];
   desc.label = @"Present";
   desc.vertexFunction = [library newFunctionWithName:@"presentVertex"];
   desc.fragmentFunction = [library newFunctionWithName:@"presentPixel"];
   desc.colorAttachments[0].pixelFormat = format;
   native->presentPipeline = [native->device newRenderPipelineStateWithDescriptor:desc error:&error];
   native->presentFormat = format;
   if (!native->presentPipeline)
      Con::errorf("Metal: no present pipeline: %s", error.localizedDescription.UTF8String);
   return native->presentPipeline;
}

void GFXMetalDevice::presentWindow(GFXMetalWindowTarget* target)
{
   ensureCommandBuffer();
   endRenderPass();

   // The back buffer into the drawable.
   GFXMetalWindowNative* window = target->getNative();
   if (window->backBuffer && target->acquireDrawable())
   {
      id<MTLTexture> drawable = window->drawable.texture;
      id<MTLRenderPipelineState> pipeline = presentPipeline(mNative, drawable.pixelFormat);
      GFXMetalEndSideEncoders(mNative);
      MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
      pass.colorAttachments[0].texture = drawable;
      pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
      pass.colorAttachments[0].storeAction = MTLStoreActionStore;
      id<MTLRenderCommandEncoder> encoder = [mNative->commands renderCommandEncoderWithDescriptor:pass];
      if (pipeline)
      {
         [encoder setRenderPipelineState:pipeline];
         [encoder setFragmentTexture:window->backBuffer atIndex:0];
         [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
      }
      [encoder endEncoding];
   }

   endRenderPass();
   GFXMetalEndSideEncoders(mNative);
   // Copies for textures loaded this frame run first.
   flushUploads();

   if (window->drawable)
      [mNative->commands presentDrawable:window->drawable];
   window->drawable = nil;

   // The frame's memory and its count of frames in flight come back when
   // the GPU has finished it.
   GFXMetalNative* native = mNative;
   dispatch_semaphore_t frames = mNative->frames;
   const U64 frame = mFrameNumber;
   [mNative->commands addCompletedHandler:^(id<MTLCommandBuffer> done) {
      native->completedFrame.store(frame, std::memory_order_release);
      dispatch_semaphore_signal(frames);
   }];
   updateResidency();
   [mNative->commands commit];
   mNative->lastCommitted = mNative->commands;
   mNative->commands = nil;
   mSubmitSerial++;
   mFrameOpen = false;
}

//-----------------------------------------------------------------------------
// Targets and render passes
//-----------------------------------------------------------------------------

void GFXMetalDevice::_updateRenderTargets()
{
   if (mRTDirty || (mCurrentRT && mCurrentRT->isPendingState()))
   {
      // A new target is a new render pass.
      endRenderPass();

      if (mRTDeactivate)
      {
         mRTDeactivate->deactivate();
         mRTDeactivate = NULL;
      }

      mDeviceStatistics.mRenderTargetChanges++;
      if (mCurrentRT)
         mCurrentRT->activate();
      mRTDirty = false;
   }

   // The viewport is set on the render pass when drawing.
   mViewportDirty = false;
}

void* GFXMetalDevice::_beginRenderPass()
{
   if (mNative->encoder)
      return (__bridge void*)mNative->encoder;

   ensureCommandBuffer();
   GFXMetalEndSideEncoders(mNative);

   GFXMetalPassDesc& pass = mNative->pass;
   pass = GFXMetalPassDesc();
   if (GFXMetalWindowTarget* window = dynamic_cast<GFXMetalWindowTarget*>(mCurrentRT.getPointer()))
      window->getPass(pass);
   else if (GFXMetalTextureTarget* texture = dynamic_cast<GFXMetalTextureTarget*>(mCurrentRT.getPointer()))
      texture->getPass(pass);
   if (pass.colorCount == 0 && !pass.depth)
      return NULL;

   MTLRenderPassDescriptor* desc = [MTLRenderPassDescriptor renderPassDescriptor];
   for (U32 i = 0; i < pass.colorCount; i++)
   {
      if (!pass.color[i])
         continue;
      MTLRenderPassColorAttachmentDescriptor* color = desc.colorAttachments[i];
      color.texture = pass.color[i];
      color.level = pass.colorLevel[i];
      if (pass.color[i].textureType == MTLTextureType3D)
         color.depthPlane = pass.colorSlice[i];
      else
         color.slice = pass.colorSlice[i];
      const bool clear = mNative->clearColorMask & (1 << i);
      color.loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
      if (clear)
         color.clearColor = mNative->clearColors[i];
      color.storeAction = MTLStoreActionStore;
   }
   if (pass.depth)
   {
      desc.depthAttachment.texture = pass.depth;
      desc.depthAttachment.level = pass.depthLevel;
      desc.depthAttachment.slice = pass.depthSlice;
      desc.depthAttachment.loadAction = mNative->clearDepth ? MTLLoadActionClear : MTLLoadActionLoad;
      desc.depthAttachment.clearDepth = mNative->clearZ;
      desc.depthAttachment.storeAction = MTLStoreActionStore;
      if (GFXMetalNativeFormatHasStencil(pass.depth.pixelFormat))
      {
         desc.stencilAttachment.texture = pass.depth;
         desc.stencilAttachment.level = pass.depthLevel;
         desc.stencilAttachment.slice = pass.depthSlice;
         desc.stencilAttachment.loadAction = mNative->clearStencil ? MTLLoadActionClear : MTLLoadActionLoad;
         desc.stencilAttachment.clearStencil = mNative->clearStencilValue;
         desc.stencilAttachment.storeAction = MTLStoreActionStore;
      }
   }
   mNative->clearColorMask = 0;
   mNative->clearDepth = mNative->clearStencil = false;

   desc.visibilityResultBuffer = mNative->visibility;
   mNative->encoder = [mNative->commands renderCommandEncoderWithDescriptor:desc];
   // What dispatches wrote through addresses, before the vertex stage reads it.
   if (mNative->computeSinceRender)
   {
      [mNative->encoder waitForFence:mNative->addressFence beforeStages:MTLRenderStageVertex];
      mNative->computeSinceRender = false;
   }
   // A query spanning passes counts on in this one.
   if (mActiveQuery >= 0)
      [mNative->encoder setVisibilityResultMode:MTLVisibilityResultModeCounting offset:mActiveQuery * sizeof(U64)];
   mNative->boundPipeline = nil;
   mNative->boundDepthStencil = nil;
   for (U32 i = 0; i < 4; i++)
      mNative->boundViewport[i] = -1;
   mNative->boundCull = mNative->boundFill = mNative->boundClamp = mNative->boundStencilRef = -1;
   mNative->boundBias[0] = mNative->boundBias[1] = -1.0f;
   return (__bridge void*)mNative->encoder;
}

void GFXMetalDevice::endRenderPass()
{
   // Clears asked for but not drawn under still happen.
   if (!mNative->encoder && (mNative->clearColorMask || mNative->clearDepth || mNative->clearStencil))
      _beginRenderPass();
   if (mNative->encoder)
   {
      // Later dispatches that rewrite what this pass read wait for it.
      [mNative->encoder updateFence:mNative->addressFence afterStages:MTLRenderStageFragment];
      mNative->fenceUpdated = true;
      [mNative->encoder endEncoding];
      mNative->encoder = nil;
   }
   mNative->clearColorMask = 0;
   mNative->clearDepth = mNative->clearStencil = false;
}

void GFXMetalDevice::setClipRect(const RectI& inRect)
{
   // As D3D11: the rect goes through the view matrix (tiled screenshots),
   // is clipped to the target, and sets an orthographic projection.
   Point3F pos(inRect.point.x, inRect.point.y, 0.0f);
   Point3F extent(inRect.extent.x, inRect.extent.y, 0.0f);
   getViewMatrix().mulP(pos);
   getViewMatrix().mulV(extent);
   RectI rect(pos.x, pos.y, extent.x, extent.y);

   if (mCurrentRT)
      rect.intersect(RectI(Point2I(0, 0), mCurrentRT->getSize()));
   mClipRect = rect;

   const F32 l = F32(mClipRect.point.x);
   const F32 r = F32(mClipRect.point.x + mClipRect.extent.x);
   const F32 b = F32(mClipRect.point.y + mClipRect.extent.y);
   const F32 t = F32(mClipRect.point.y);

   MatrixF proj(true);
   if (r != l && t != b)
   {
      proj.setColumn(0, Point4F(2.0f / (r - l), 0.0f, 0.0f, 0.0f));
      proj.setColumn(1, Point4F(0.0f, 2.0f / (t - b), 0.0f, 0.0f));
      proj.setColumn(2, Point4F(0.0f, 0.0f, 1.0f, 0.0f));
      proj.setColumn(3, Point4F((l + r) / (l - r), (t + b) / (b - t), 1.0f, 1.0f));
   }
   setProjectionMatrix(proj);

   MatrixF world(true);
   setWorldMatrix(world);

   setViewport(mClipRect);
}

void GFXMetalDevice::clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil)
{
   // Render target changes are applied here, as on the other devices.
   _updateRenderTargets();

   // Clears are load actions of the next render pass: end the one open.
   endRenderPass();
   if (flags & GFXClearTarget)
   {
      mNative->clearColorMask = (1 << GFXMetalPassDesc::MaxColor) - 1;
      for (U32 i = 0; i < GFXMetalPassDesc::MaxColor; i++)
         mNative->clearColors[i] = MTLClearColorMake(color.red, color.green, color.blue, color.alpha);
   }
   if (flags & GFXClearZBuffer)
   {
      mNative->clearDepth = true;
      mNative->clearZ = z;
   }
   if (flags & GFXClearStencil)
   {
      mNative->clearStencil = true;
      mNative->clearStencilValue = stencil;
   }
}

void GFXMetalDevice::clearColorAttachment(const U32 attachment, const LinearColorF& color)
{
   _updateRenderTargets();
   if (attachment >= GFXMetalPassDesc::MaxColor)
      return;
   endRenderPass();
   mNative->clearColorMask |= 1 << attachment;
   mNative->clearColors[attachment] = MTLClearColorMake(color.red, color.green, color.blue, color.alpha);
}

void GFXMetalDevice::copyResource(GFXTextureObject* pDst, GFXCubemap* pSrc, const U32 face)
{
   // One face of a cube map, every mip, into a 2D texture (probe baking).
   GFXMetalTextureObject* dst = static_cast<GFXMetalTextureObject*>(pDst);
   GFXMetalCubemap* src = static_cast<GFXMetalCubemap*>(pSrc);
   if (!dst || !src || !src->getTexture())
      return;
   id<MTLTexture> from = src->getTexture()->getNative()->texture;
   id<MTLTexture> to = dst->getNative()->texture;
   if (!from || !to || from.pixelFormat != to.pixelFormat || from.width != to.width)
      return;
   [GFXMetalFrameBlitEncoder() copyFromTexture:from sourceSlice:face sourceLevel:0 toTexture:to
                              destinationSlice:0 destinationLevel:0 sliceCount:1
                                    levelCount:std::min(from.mipmapLevelCount, to.mipmapLevelCount)];
}

//-----------------------------------------------------------------------------
// Pipeline states
//-----------------------------------------------------------------------------

static U64 fnv1a(U64 hash, const void* data, U32 size)
{
   const U8* bytes = (const U8*)data;
   for (U32 i = 0; i < size; i++)
   {
      hash ^= bytes[i];
      hash *= 1099511628211ULL;
   }
   return hash;
}

static MTLPrimitiveTopologyClass topologyClass(GFXPrimitiveType type)
{
   switch (type)
   {
   case GFXPointList:   return MTLPrimitiveTopologyClassPoint;
   case GFXLineList:
   case GFXLineStrip:   return MTLPrimitiveTopologyClassLine;
   default:             return MTLPrimitiveTopologyClassTriangle;
   }
}

static const MTLBlendFactor kBlendFactors[GFXBlend_COUNT] = {
   MTLBlendFactorZero,                      // GFXBlendZero
   MTLBlendFactorOne,                       // GFXBlendOne
   MTLBlendFactorSourceColor,               // GFXBlendSrcColor
   MTLBlendFactorOneMinusSourceColor,       // GFXBlendInvSrcColor
   MTLBlendFactorSourceAlpha,               // GFXBlendSrcAlpha
   MTLBlendFactorOneMinusSourceAlpha,       // GFXBlendInvSrcAlpha
   MTLBlendFactorDestinationAlpha,          // GFXBlendDestAlpha
   MTLBlendFactorOneMinusDestinationAlpha,  // GFXBlendInvDestAlpha
   MTLBlendFactorDestinationColor,          // GFXBlendDestColor
   MTLBlendFactorOneMinusDestinationColor,  // GFXBlendInvDestColor
   MTLBlendFactorSourceAlphaSaturated,      // GFXBlendSrcAlphaSat
};

/// Alpha blend factors: colour factors read their alpha (as D3D11 maps them).
static MTLBlendFactor alphaFactor(GFXBlend blend)
{
   switch (blend)
   {
   case GFXBlendSrcColor:     return MTLBlendFactorSourceAlpha;
   case GFXBlendInvSrcColor:  return MTLBlendFactorOneMinusSourceAlpha;
   case GFXBlendDestColor:    return MTLBlendFactorDestinationAlpha;
   case GFXBlendInvDestColor: return MTLBlendFactorOneMinusDestinationAlpha;
   case GFXBlendSrcAlphaSat:  return MTLBlendFactorOne;
   default:                   return kBlendFactors[blend];
   }
}

static const MTLBlendOperation kBlendOps[GFXBlendOp_COUNT] = {
   MTLBlendOperationAdd, MTLBlendOperationSubtract, MTLBlendOperationReverseSubtract, MTLBlendOperationMin,
   MTLBlendOperationMax,
};

/// Formats Apple GPUs can't blend into: draws to them go unblended.
static bool canBlend(MTLPixelFormat format)
{
   switch (format)
   {
   case MTLPixelFormatR32Float:
   case MTLPixelFormatRG32Float:
   case MTLPixelFormatRGBA32Float:
      return false;
   default:
      return true;
   }
}

bool GFXMetalGetFormatIsDepth(MTLPixelFormat format)
{
   return format == MTLPixelFormatDepth16Unorm || format == MTLPixelFormatDepth32Float ||
          format == MTLPixelFormatDepth32Float_Stencil8;
}

bool GFXMetalNativeFormatHasStencil(MTLPixelFormat format)
{
   return format == MTLPixelFormatDepth32Float_Stencil8 || format == MTLPixelFormatStencil8;
}

void* GFXMetalDevice::_getPipeline(GFXPrimitiveType primType, bool& outUsesDummyStream)
{
   GFXMetalShader* shader = static_cast<GFXMetalShader*>(mCurrentShader.getPointer());
   const GFXStateBlockDesc& desc = mCurrentState->getDesc();
   const GFXMetalVertexDecl* decl = mCurrentDecl;
   const GFXMetalPassDesc& pass = mNative->pass;

   // What the pipeline depends on.
   struct Key
   {
      U32 shaderId, declId;
      U32 strides[GFXDevice::VERTEX_STREAM_COUNT];
      U32 colorFormats[GFXMetalPassDesc::MaxColor];
      U32 depthFormat, samples, topology;
      U8 blendEnable, blendSrc, blendDest, blendOp, separate, alphaSrc, alphaDest, alphaOp, writeMask;
   } key;
   dMemset(&key, 0, sizeof(key));
   key.shaderId = shader->getPipelineId();
   key.declId = decl->id;
   for (U32 s = 0; s < GFXDevice::VERTEX_STREAM_COUNT; s++)
      if (decl->streamMask & (1 << s))
         key.strides[s] = mCurrentVertexBuffer[s] ? mCurrentVertexBuffer[s]->mVertexSize : 0;
   for (U32 i = 0; i < pass.colorCount; i++)
      key.colorFormats[i] = pass.color[i] ? (U32)pass.color[i].pixelFormat : 0;
   key.depthFormat = pass.depth ? (U32)pass.depth.pixelFormat : 0;
   key.samples = pass.colorCount && pass.color[0] ? (U32)pass.color[0].sampleCount
                                                  : (pass.depth ? (U32)pass.depth.sampleCount : 1);
   key.topology = (U32)topologyClass(primType);
   key.blendEnable = desc.blendEnable;
   if (desc.blendEnable)
   {
      key.blendSrc = desc.blendSrc;
      key.blendDest = desc.blendDest;
      key.blendOp = desc.blendOp;
      key.separate = desc.separateAlphaBlendEnable;
      key.alphaSrc = desc.separateAlphaBlendSrc;
      key.alphaDest = desc.separateAlphaBlendDest;
      key.alphaOp = desc.separateAlphaBlendOp;
   }
   key.writeMask = (desc.colorWriteRed ? 1 : 0) | (desc.colorWriteGreen ? 2 : 0) | (desc.colorWriteBlue ? 4 : 0) |
                   (desc.colorWriteAlpha ? 8 : 0);
   const U64 hash = fnv1a(14695981039346656037ULL, &key, sizeof(key));

   // The dummy stream is part of what the shader and declaration decide,
   // so it can be found again without building anything.
   outUsesDummyStream = false;
   const Vector<GFXMetalShader::VertexInput>& inputs = shader->getVertexInputs();
   for (U32 i = 0; i < inputs.size() && !outUsesDummyStream; i++)
   {
      bool found = false;
      for (U32 e = 0; e < decl->elements.size() && !found; e++)
         found = decl->elements[e].index == inputs[i].index &&
                 decl->elements[e].semantic.equal(inputs[i].semantic, String::NoCase);
      outUsesDummyStream = !found;
   }
   for (U32 s = 0; s < GFXDevice::VERTEX_STREAM_COUNT; s++)
      if ((decl->streamMask & (1 << s)) && !key.strides[s])
         outUsesDummyStream = true;

   auto it = mNative->pipelines.find(hash);
   if (it != mNative->pipelines.end())
      return (__bridge void*)it->second;

   // Vertex layout: shader inputs matched to the format's elements by
   // semantic, as D3D11's input layouts are. Streams the declaration names
   // without a buffer bound read zeros, as D3D11's empty slots do.
   MTLVertexDescriptor* vertex = [MTLVertexDescriptor vertexDescriptor];
   for (U32 s = 0; s < GFXDevice::VERTEX_STREAM_COUNT; s++)
   {
      if (!(decl->streamMask & (1 << s)))
         continue;
      MTLVertexBufferLayoutDescriptor* layout = vertex.layouts[GFXMetalVertexBufferBase + s];
      if (key.strides[s])
      {
         layout.stride = key.strides[s];
         if (decl->instancing && s == 1)
            layout.stepFunction = MTLVertexStepFunctionPerInstance;
      }
      else
      {
         layout.stride = 16;
         layout.stepFunction = MTLVertexStepFunctionConstant;
         layout.stepRate = 0;
      }
   }
   bool dummyLayout = false;
   for (U32 i = 0; i < inputs.size(); i++)
   {
      const GFXMetalShader::VertexInput& input = inputs[i];
      MTLVertexAttributeDescriptor* attr = vertex.attributes[input.location];
      const GFXMetalVertexDecl::Element* match = NULL;
      for (U32 e = 0; e < decl->elements.size() && !match; e++)
      {
         const GFXMetalVertexDecl::Element& el = decl->elements[e];
         if (el.index == input.index && el.semantic.equal(input.semantic, String::NoCase))
            match = &el;
      }
      if (match)
      {
         attr.format = GFXMetalGetVertexFormat(match->type);
         attr.offset = match->offset;
         attr.bufferIndex = key.strides[match->stream] ? GFXMetalVertexBufferBase + match->stream
                                                       : GFXMetalDummyVertexBuffer;
         if (!key.strides[match->stream])
            attr.offset = 0;
      }
      else
      {
         attr.format = input.isInteger ? MTLVertexFormatUInt4 : MTLVertexFormatFloat4;
         attr.offset = 0;
         attr.bufferIndex = GFXMetalDummyVertexBuffer;
      }
      dummyLayout |= attr.bufferIndex == GFXMetalDummyVertexBuffer;
   }
   if (dummyLayout)
   {
      MTLVertexBufferLayoutDescriptor* layout = vertex.layouts[GFXMetalDummyVertexBuffer];
      layout.stride = 16;
      layout.stepFunction = MTLVertexStepFunctionConstant;
      layout.stepRate = 0;
   }

   MTLRenderPipelineDescriptor* pipe = [MTLRenderPipelineDescriptor new];
   pipe.label = @(Torque::Path(shader->getVertexShaderFile()).getFileName().c_str());
   pipe.vertexFunction = shader->getNative()->functions[GFXMetalShader::StageVertex];
   pipe.fragmentFunction = shader->getNative()->functions[GFXMetalShader::StagePixel];
   pipe.vertexDescriptor = vertex;
   pipe.rasterSampleCount = getMax(key.samples, 1U);
   pipe.inputPrimitiveTopology = topologyClass(primType);

   // The same blend for every target, as D3D11 has without independent
   // blending.
   for (U32 i = 0; i < pass.colorCount; i++)
   {
      if (!pass.color[i])
         continue;
      MTLRenderPipelineColorAttachmentDescriptor* color = pipe.colorAttachments[i];
      color.pixelFormat = pass.color[i].pixelFormat;
      color.writeMask = (desc.colorWriteRed ? MTLColorWriteMaskRed : 0) |
                        (desc.colorWriteGreen ? MTLColorWriteMaskGreen : 0) |
                        (desc.colorWriteBlue ? MTLColorWriteMaskBlue : 0) |
                        (desc.colorWriteAlpha ? MTLColorWriteMaskAlpha : 0);
      if (desc.blendEnable && canBlend(color.pixelFormat))
      {
         color.blendingEnabled = YES;
         color.sourceRGBBlendFactor = kBlendFactors[desc.blendSrc];
         color.destinationRGBBlendFactor = kBlendFactors[desc.blendDest];
         color.rgbBlendOperation = kBlendOps[desc.blendOp];
         if (desc.separateAlphaBlendEnable)
         {
            color.sourceAlphaBlendFactor = alphaFactor(desc.separateAlphaBlendSrc);
            color.destinationAlphaBlendFactor = alphaFactor(desc.separateAlphaBlendDest);
            color.alphaBlendOperation = kBlendOps[desc.separateAlphaBlendOp];
         }
         else
         {
            color.sourceAlphaBlendFactor = alphaFactor(desc.blendSrc);
            color.destinationAlphaBlendFactor = alphaFactor(desc.blendDest);
            color.alphaBlendOperation = color.rgbBlendOperation;
         }
      }
   }
   if (pass.depth)
   {
      pipe.depthAttachmentPixelFormat = pass.depth.pixelFormat;
      if (GFXMetalNativeFormatHasStencil(pass.depth.pixelFormat))
         pipe.stencilAttachmentPixelFormat = pass.depth.pixelFormat;
   }

   NSError* error = nil;
   id<MTLRenderPipelineState> state = [mNative->device newRenderPipelineStateWithDescriptor:pipe error:&error];
   if (!state)
      Con::errorf("Metal: no pipeline state for '%s' / '%s': %s", shader->getVertexShaderFile().c_str(),
                  shader->getPixelShaderFile().c_str(), error.localizedDescription.UTF8String);
   // Failures too, so a broken combination isn't rebuilt every draw.
   mNative->pipelines[hash] = state;
   return (__bridge void*)state;
}

//-----------------------------------------------------------------------------
// Drawing
//-----------------------------------------------------------------------------

static MTLPrimitiveType toMetalPrimitive(GFXPrimitiveType type)
{
   switch (type)
   {
   case GFXPointList:     return MTLPrimitiveTypePoint;
   case GFXLineList:      return MTLPrimitiveTypeLine;
   case GFXLineStrip:     return MTLPrimitiveTypeLineStrip;
   case GFXTriangleStrip: return MTLPrimitiveTypeTriangleStrip;
   default:               return MTLPrimitiveTypeTriangle;
   }
}

static U32 primCountToIndexCount(GFXPrimitiveType primType, U32 primitiveCount)
{
   switch (primType)
   {
   case GFXPointList:     return primitiveCount;
   case GFXLineList:      return primitiveCount * 2;
   case GFXLineStrip:     return primitiveCount + 1;
   case GFXTriangleList:  return primitiveCount * 3;
   case GFXTriangleStrip: return primitiveCount + 2;
   default:               return 0;
   }
}

bool GFXMetalDevice::_prepareDraw(GFXPrimitiveType primType)
{
   _updateRenderTargets();
   if (mStateDirty)
      updateStates();

   GFXMetalShader* shader = static_cast<GFXMetalShader*>(mCurrentShader.getPointer());
   if (!shader || !shader->isValid() || !mCurrentDecl || !mCurrentState)
      return false;
   if (mViewport.extent.x <= 0 || mViewport.extent.y <= 0)
      return false;

   id<MTLRenderCommandEncoder> encoder = (__bridge id<MTLRenderCommandEncoder>)_beginRenderPass();
   if (!encoder)
      return false;
   const GFXMetalPassDesc& pass = mNative->pass;

   bool usesDummy = false;
   id<MTLRenderPipelineState> pipeline = (__bridge id<MTLRenderPipelineState>)_getPipeline(primType, usesDummy);
   if (!pipeline)
      return false;
   if (pipeline != mNative->boundPipeline)
   {
      [encoder setRenderPipelineState:pipeline];
      mNative->boundPipeline = pipeline;
   }

   // Depth and stencil, as far as the target has them.
   const GFXStateBlockDesc& desc = mCurrentState->getDesc();
   const U32 depthKind = !pass.depth ? 0 : GFXMetalNativeFormatHasStencil(pass.depth.pixelFormat) ? 2 : 1;
   id<MTLDepthStencilState> depthStencil = mCurrentState->getNative()->depthStencil[depthKind];
   if (depthStencil != mNative->boundDepthStencil)
   {
      [encoder setDepthStencilState:depthStencil];
      mNative->boundDepthStencil = depthStencil;
   }
   const S32 stencilRef = desc.stencilEnable ? (S32)desc.stencilRef : 0;
   if (stencilRef != mNative->boundStencilRef)
   {
      [encoder setStencilReferenceValue:(uint32_t)stencilRef];
      mNative->boundStencilRef = stencilRef;
   }

   // Rasterizer: D3D's winding, clockwise front faces, so GFXCullCW culls
   // front faces.
   const S32 cull = desc.cullMode == GFXCullCW ? MTLCullModeFront : desc.cullMode == GFXCullCCW ? MTLCullModeBack
                                                                                                : MTLCullModeNone;
   if (cull != mNative->boundCull)
   {
      [encoder setFrontFacingWinding:MTLWindingClockwise];
      [encoder setCullMode:(MTLCullMode)cull];
      mNative->boundCull = cull;
   }
   const S32 fill = desc.fillMode == GFXFillWireframe ? MTLTriangleFillModeLines : MTLTriangleFillModeFill;
   if (fill != mNative->boundFill)
   {
      [encoder setTriangleFillMode:(MTLTriangleFillMode)fill];
      mNative->boundFill = fill;
   }
   // D3D11 turns depth clipping off when the depth test is off.
   const S32 clamp = desc.zEnable ? MTLDepthClipModeClip : MTLDepthClipModeClamp;
   if (clamp != mNative->boundClamp)
   {
      [encoder setDepthClipMode:(MTLDepthClipMode)clamp];
      mNative->boundClamp = clamp;
   }
   // zBias is a fraction of the depth range, counted in D24 steps (as GL
   // and D3D11 take it); a step of a float depth buffer near 1 is the same.
   const F32 bias = F32(S32(desc.zBias * F32((1 << 24) - 1)));
   if (bias != mNative->boundBias[0] || desc.zSlopeBias != mNative->boundBias[1])
   {
      [encoder setDepthBias:bias slopeScale:desc.zSlopeBias clamp:0.0f];
      mNative->boundBias[0] = bias;
      mNative->boundBias[1] = desc.zSlopeBias;
   }

   // Viewport, as D3D's (top-left origin), and no scissor test (the whole
   // target), as D3D11 runs.
   const S32 vp[4] = { mViewport.point.x, mViewport.point.y, mViewport.extent.x, mViewport.extent.y };
   if (dMemcmp(vp, mNative->boundViewport, sizeof(vp)) != 0)
   {
      MTLViewport viewport = { (double)vp[0], (double)vp[1], (double)vp[2], (double)vp[3], 0.0, 1.0 };
      [encoder setViewport:viewport];
      id<MTLTexture> target = pass.colorCount && pass.color[0] ? pass.color[0] : pass.depth;
      const U32 level = pass.colorCount && pass.color[0] ? pass.colorLevel[0] : pass.depthLevel;
      MTLScissorRect scissor = { 0, 0, getMax(1U, (U32)target.width >> level), getMax(1U, (U32)target.height >> level) };
      [encoder setScissorRect:scissor];
      dMemcpy(mNative->boundViewport, vp, sizeof(vp));
   }

   // Vertex streams.
   for (U32 s = 0; s < GFXDevice::VERTEX_STREAM_COUNT; s++)
   {
      if (!(mCurrentDecl->streamMask & (1 << s)))
         continue;
      GFXMetalVertexBuffer* vb = static_cast<GFXMetalVertexBuffer*>(mCurrentVertexBuffer[s].getPointer());
      void* buffer = NULL;
      U32 offset = 0;
      if (vb && vb->getStorage().getBinding(buffer, offset))
         [encoder setVertexBuffer:(__bridge id<MTLBuffer>)buffer offset:offset atIndex:GFXMetalVertexBufferBase + s];
      else
         [encoder setVertexBuffer:mNative->dummyVertices offset:0 atIndex:GFXMetalVertexBufferBase + s];
   }
   if (usesDummy)
      [encoder setVertexBuffer:mNative->dummyVertices offset:0 atIndex:GFXMetalDummyVertexBuffer];
   _bindRayTracing((__bridge void*)encoder, false);

   // Constant buffers, at their registers.
   GFXMetalShaderConstBuffer* constants = static_cast<GFXMetalShaderConstBuffer*>(mCurrentShaderConstBuffer);
   if (constants && constants->getShader() != shader)
      constants = NULL;
   const Vector<GFXMetalShader::UniformBlock>& blocks = shader->getUniformBlocks();
   for (U32 i = 0; i < blocks.size(); i++)
   {
      const GFXMetalShader::UniformBlock& ub = blocks[i];
      const GFXMetalShaderConstBuffer::Block* block =
         constants ? constants->getBlockMemory(shader->getBlockLayoutId(), ub.blockIndex, ub.bindPoint, ub.stageIndex)
                   : NULL;
      id<MTLBuffer> buffer;
      U32 offset;
      if (block)
      {
         buffer = (__bridge id<MTLBuffer>)block->gpuBuffer;
         offset = block->gpuOffset;
      }
      else
      {
         // No constants set: zeros, as an unset D3D11 constant buffer reads.
         GFXMetalTransient zeros = GFXMetalAllocTransient(ub.size, 256);
         dMemset(zeros.ptr, 0, ub.size);
         buffer = zeros.buffer;
         offset = zeros.offset;
      }
      if (ub.stageIndex == 0) // VERTEX_SHADER is bit 0
         [encoder setVertexBuffer:buffer offset:offset atIndex:ub.bindPoint];
      else
         [encoder setFragmentBuffer:buffer offset:offset atIndex:ub.bindPoint];
   }

   // Textures by unit, of the kind each slot declares.
   static const MTLTextureType kSlotTypes[5] = { MTLTextureType2D, MTLTextureType2DArray, MTLTextureType3D,
                                                 MTLTextureTypeCube, MTLTextureTypeCubeArray };
   const Vector<GFXMetalShader::TextureSlot>& textures = shader->getTextureSlots();
   for (U32 i = 0; i < textures.size(); i++)
   {
      const GFXMetalShader::TextureSlot& slot = textures[i];
      GFXMetalTextureObject* tex = mUnitTextures[slot.unit];
      id<MTLTexture> texture = tex ? tex->getNative()->texture : nil;
      if (!texture || texture.textureType != kSlotTypes[slot.dim])
         texture = mNative->dummyTextures[slot.dim];
      if (slot.stageMask & (1 << GFXMetalShader::StageVertex))
         [encoder setVertexTexture:texture atIndex:slot.unit];
      if (slot.stageMask & (1 << GFXMetalShader::StagePixel))
         [encoder setFragmentTexture:texture atIndex:slot.unit];
   }
   const Vector<GFXMetalShader::TextureSlot>& samplers = shader->getSamplerSlots();
   for (U32 i = 0; i < samplers.size(); i++)
   {
      const GFXMetalShader::TextureSlot& slot = samplers[i];
      id<MTLSamplerState> sampler = mCurrentState->getNative()->samplers[slot.unit];
      if (!sampler)
         sampler = mNative->defaultSampler;
      if (slot.stageMask & (1 << GFXMetalShader::StageVertex))
         [encoder setVertexSamplerState:sampler atIndex:slot.unit];
      if (slot.stageMask & (1 << GFXMetalShader::StagePixel))
         [encoder setFragmentSamplerState:sampler atIndex:slot.unit];
   }
   return true;
}

//-----------------------------------------------------------------------------
// Compute
//-----------------------------------------------------------------------------

void GFXMetalDevice::makeResident(void* allocation)
{
   if (!mNative->residency || !allocation)
      return;
   id<MTLAllocation> object = (__bridge id<MTLAllocation>)allocation;
   [mNative->residency addAllocation:object];
   mNative->residencyDirty = true;
   if ([object conformsToProtocol:@protocol(MTLBuffer)])
   {
      id<MTLBuffer> buffer = (id<MTLBuffer>)object;
      mNative->addressRanges[buffer.gpuAddress] = std::make_pair((U64)buffer.length, buffer);
   }
}

void* GFXMetalDevice::findBufferByAddress(U64 address, U64& outOffset) const
{
   auto it = mNative->addressRanges.upper_bound(address);
   if (it == mNative->addressRanges.begin())
      return NULL;
   --it;
   if (address >= it->first + it->second.first)
      return NULL;
   outOffset = address - it->first;
   return (__bridge void*)it->second.second;
}

void GFXMetalDevice::retireResident(void* allocation)
{
   if (!mNative->residency || !allocation)
      return;
   id<MTLAllocation> object = (__bridge id<MTLAllocation>)allocation;
   if ([object conformsToProtocol:@protocol(MTLBuffer)])
   {
      auto it = mNative->addressRanges.find(((id<MTLBuffer>)object).gpuAddress);
      if (it != mNative->addressRanges.end() && it->second.second == (id<MTLBuffer>)object)
         mNative->addressRanges.erase(it);
   }
   // Work already recorded may still reach it.
   mNative->retiredResident.push_back(std::make_pair(mFrameNumber, (__bridge id<MTLAllocation>)allocation));
}

U32 GFXMetalDevice::registerBindless(void* texture, bool cube)
{
   if (!mNative->bindless || !texture)
      return U32_MAX;
   const U32 kind = cube ? 1 : 0;
   const U32 capacity = cube ? GFXMetalBindlessCubeCount : GFXMetalBindless2DCount;
   U32 index;
   if (!mNative->bindlessFree[kind].empty())
   {
      index = mNative->bindlessFree[kind].back();
      mNative->bindlessFree[kind].pop_back();
   }
   else if (mNative->bindlessNext[kind] < capacity)
      index = mNative->bindlessNext[kind]++;
   else
      return U32_MAX; // full: the texture just isn't reachable by index

   // No frame in flight reads the slot, so it may be written now.
   id<MTLTexture> tex = (__bridge id<MTLTexture>)texture;
   MTLResourceID* table = (MTLResourceID*)mNative->bindless.contents;
   table[(cube ? GFXMetalBindless2DCount : 0) + index] = tex.gpuResourceID;
   makeResident(texture);
   return index;
}

void GFXMetalDevice::releaseBindless(U32 index, bool cube, void* texture)
{
   if (index == U32_MAX || !mNative->bindless)
      return;
   mNative->retiredBindless[cube ? 1 : 0].push_back(std::make_pair(mFrameNumber, index));
   retireResident(texture);
}

U32 GFXMetalDevice::getBindlessIndex(GFXTextureObject* texture) const
{
   GFXMetalTextureObject* tex = static_cast<GFXMetalTextureObject*>(texture);
   if (!tex || !tex->getNative()->texture || tex->getNative()->bindlessCube)
      return U32_MAX;
   return tex->getNative()->bindless;
}

U32 GFXMetalDevice::getBindlessIndex(GFXCubemap* cubemap) const
{
   GFXMetalCubemap* cube = static_cast<GFXMetalCubemap*>(cubemap);
   GFXMetalTextureObject* tex = cube ? cube->getTexture() : NULL;
   if (!tex || !tex->getNative()->texture || !tex->getNative()->bindlessCube)
      return U32_MAX;
   return tex->getNative()->bindless;
}

void GFXMetalDevice::updateResidency()
{
   if (!mNative->residency)
      return;
   const U64 completed = getCompletedFrame();
   for (U32 kind = 0; kind < 2; kind++)
   {
      std::vector<std::pair<U64, U32>>& slots = mNative->retiredBindless[kind];
      for (size_t i = 0; i < slots.size();)
      {
         if (slots[i].first <= completed)
         {
            mNative->bindlessFree[kind].push_back(slots[i].second);
            slots[i] = slots.back();
            slots.pop_back();
         }
         else
            i++;
      }
   }
   std::vector<std::pair<U64, id<MTLAllocation>>>& retired = mNative->retiredResident;
   for (size_t i = 0; i < retired.size();)
   {
      if (retired[i].first <= completed)
      {
         [mNative->residency removeAllocation:retired[i].second];
         mNative->residencyDirty = true;
         retired[i] = retired.back();
         retired.pop_back();
      }
      else
         i++;
   }
   if (mNative->residencyDirty)
   {
      [mNative->residency commit];
      mNative->residencyDirty = false;
   }
}

void GFXMetalDevice::setStorageTexture(U32 unit, GFXTextureObject* texture, U32 mip)
{
   if (unit >= GFXMetalStorageTextureCount)
      return;
   mStorageTextures[unit] = texture;
   mStorageMips[unit] = mip;
}

GFXStorageBuffer* GFXMetalDevice::createStorageBuffer(const void* data, U32 size)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !size)
      return NULL;
   GFXMetalStorageBuffer* buffer = new GFXMetalStorageBuffer(data, size);
   buffer->registerResourceWithDevice(this);
   return buffer;
}

GFXVertexBuffer* GFXMetalDevice::allocComputeVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat,
                                                          U32 vertSize, const void* data)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !numVerts)
      return NULL;
   GFXMetalVertexBuffer* buffer = new GFXMetalVertexBuffer(this, numVerts, vertexFormat, vertSize, GFXBufferTypeStatic,
                                                           (void*)data);
   buffer->registerResourceWithDevice(this);
   buffer->setCompute();
   if (!buffer->getDeviceAddress())
   {
      delete buffer;
      return NULL;
   }
   return buffer;
}

U64 GFXMetalDevice::allocFrameStorage(const void* data, U32 size)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !size)
      return 0;
   GFXMetalTransient memory = GFXMetalAllocTransient(size, 16);
   if (data)
      dMemcpy(memory.ptr, data, size);
   return memory.buffer.gpuAddress + memory.offset;
}

void GFXMetalDevice::_bindRayTracing(void* encoderPtr, bool compute)
{
   GFXMetalShader* shader = static_cast<GFXMetalShader*>(mCurrentShader.getPointer());
   const U32 vertexBit = 1 << GFXMetalShader::StageVertex, pixelBit = 1 << GFXMetalShader::StagePixel;
   auto bindBuffer = [&](U32 mask, id<MTLBuffer> buffer, U32 index)
   {
      if (!mask || !buffer)
         return;
      if (compute)
         [(__bridge id<MTLComputeCommandEncoder>)encoderPtr setBuffer:buffer offset:0 atIndex:index];
      else
      {
         id<MTLRenderCommandEncoder> encoder = (__bridge id<MTLRenderCommandEncoder>)encoderPtr;
         if (mask & vertexBit)
            [encoder setVertexBuffer:buffer offset:0 atIndex:index];
         if (mask & pixelBit)
            [encoder setFragmentBuffer:buffer offset:0 atIndex:index];
      }
   };
   for (U32 slot = 0; slot < GFXMetalAccelSlotCount; slot++)
   {
      const U32 mask = shader->getAccelStageMask(slot);
      if (!mask)
         continue;
      id<MTLAccelerationStructure> structure = (__bridge id<MTLAccelerationStructure>)getBoundAccel(slot);
      if (!structure)
         continue;
      if (compute)
         [(__bridge id<MTLComputeCommandEncoder>)encoderPtr setAccelerationStructure:structure
                                                                  atBufferIndex:GFXMetalAccelBufferBase + slot];
      else
      {
         id<MTLRenderCommandEncoder> encoder = (__bridge id<MTLRenderCommandEncoder>)encoderPtr;
         if (mask & vertexBit)
            [encoder setVertexAccelerationStructure:structure atBufferIndex:GFXMetalAccelBufferBase + slot];
         if (mask & pixelBit)
            [encoder setFragmentAccelerationStructure:structure atBufferIndex:GFXMetalAccelBufferBase + slot];
      }
   }
   bindBuffer(shader->getInstanceTableStageMask(), mNative->instanceTable, GFXMetalInstanceTableBuffer);
   bindBuffer(shader->getBindlessStageMask(), mNative->bindless, GFXMetalBindlessBuffer);
}

void GFXMetalDevice::dispatch(U32 groupsX, U32 groupsY, U32 groupsZ)
{
   if (mStateDirty)
      updateStates();
   GFXMetalShader* shader = static_cast<GFXMetalShader*>(mCurrentShader.getPointer());
   if (!shader || !shader->isCompute() || !shader->isValid() || !groupsX || !groupsY || !groupsZ)
      return;

   endRenderPass();
   ensureCommandBuffer();
   GFXMetalEndSideEncoders(mNative);
   updateResidency();

   id<MTLComputeCommandEncoder> encoder = [mNative->commands computeCommandEncoder];
   // After what earlier passes and dispatches did through addresses.
   if (mNative->fenceUpdated)
      [encoder waitForFence:mNative->addressFence];
   [encoder setComputePipelineState:shader->getNative()->computePipeline];
   _bindRayTracing((__bridge void*)encoder, true);

   // Constant buffers, at their registers.
   const U32 computeIndex = 5; // COMPUTE_SHADER is bit 5
   GFXMetalShaderConstBuffer* constants = static_cast<GFXMetalShaderConstBuffer*>(mCurrentShaderConstBuffer);
   if (constants && constants->getShader() != shader)
      constants = NULL;
   const Vector<GFXMetalShader::UniformBlock>& blocks = shader->getUniformBlocks();
   for (U32 i = 0; i < blocks.size(); i++)
   {
      const GFXMetalShader::UniformBlock& ub = blocks[i];
      if (ub.stageIndex != computeIndex)
         continue;
      const GFXMetalShaderConstBuffer::Block* block =
         constants ? constants->getBlockMemory(shader->getBlockLayoutId(), ub.blockIndex, ub.bindPoint, ub.stageIndex)
                   : NULL;
      if (block)
         [encoder setBuffer:(__bridge id<MTLBuffer>)block->gpuBuffer offset:block->gpuOffset atIndex:ub.bindPoint];
      else
      {
         GFXMetalTransient zeros = GFXMetalAllocTransient(ub.size, 256);
         dMemset(zeros.ptr, 0, ub.size);
         [encoder setBuffer:zeros.buffer offset:zeros.offset atIndex:ub.bindPoint];
      }
   }

   // Textures and samplers by unit, as for draws.
   static const MTLTextureType kSlotTypes[5] = { MTLTextureType2D, MTLTextureType2DArray, MTLTextureType3D,
                                                 MTLTextureTypeCube, MTLTextureTypeCubeArray };
   const Vector<GFXMetalShader::TextureSlot>& textures = shader->getTextureSlots();
   for (U32 i = 0; i < textures.size(); i++)
   {
      const GFXMetalShader::TextureSlot& slot = textures[i];
      GFXMetalTextureObject* tex = mUnitTextures[slot.unit];
      id<MTLTexture> texture = tex ? tex->getNative()->texture : nil;
      if (!texture || texture.textureType != kSlotTypes[slot.dim])
         texture = mNative->dummyTextures[slot.dim];
      [encoder setTexture:texture atIndex:slot.unit];
   }
   const Vector<GFXMetalShader::TextureSlot>& samplers = shader->getSamplerSlots();
   for (U32 i = 0; i < samplers.size(); i++)
   {
      const GFXMetalShader::TextureSlot& slot = samplers[i];
      id<MTLSamplerState> sampler = mCurrentState ? mCurrentState->getNative()->samplers[slot.unit] : nil;
      [encoder setSamplerState:sampler ? sampler : mNative->defaultSampler atIndex:slot.unit];
   }

   // Storage textures: the mip asked for, as a view of that level.
   const Vector<GFXMetalShader::TextureSlot>& storage = shader->getStorageSlots();
   for (U32 i = 0; i < storage.size(); i++)
   {
      const U32 unit = storage[i].unit;
      GFXMetalTextureObject* tex = static_cast<GFXMetalTextureObject*>(mStorageTextures[unit].getPointer());
      id<MTLTexture> texture = tex ? tex->getNative()->texture : nil;
      if (texture && !(texture.usage & MTLTextureUsageShaderWrite))
      {
         Con::errorf("GFXMetalDevice::dispatch - storage texture u%u wasn't made with UnorderedAccess", unit);
         texture = nil;
      }
      if (texture && (mStorageMips[unit] > 0 || texture.mipmapLevelCount > 1))
      {
         const U32 mip = getMin(mStorageMips[unit], (U32)texture.mipmapLevelCount - 1);
         texture = [texture newTextureViewWithPixelFormat:texture.pixelFormat textureType:texture.textureType
                                                   levels:NSMakeRange(mip, 1)
                                                   slices:NSMakeRange(0, texture.textureType == MTLTextureType2DArray ? texture.arrayLength : 1)];
      }
      [encoder setTexture:texture ? texture : mNative->dummyStorage atIndex:GFXMetalStorageTextureBase + unit];
   }

   const U32* size = shader->getThreadGroupSize();
   [encoder dispatchThreadgroups:MTLSizeMake(groupsX, groupsY, groupsZ)
           threadsPerThreadgroup:MTLSizeMake(size[0], size[1], size[2])];
   [encoder updateFence:mNative->addressFence];
   [encoder endEncoding];
   mNative->fenceUpdated = true;
   mNative->computeSinceRender = true;
}

void GFXMetalDevice::drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount)
{
   if (!_prepareDraw(primType))
      return;

   const U32 instances = mDrawInstances ? mDrawInstances : 1;
   [mNative->encoder drawPrimitives:toMetalPrimitive(primType) vertexStart:vertexStart
                        vertexCount:primCountToIndexCount(primType, primitiveCount) instanceCount:instances];

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount * instances;
}

void GFXMetalDevice::drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                                          U32 startIndex, U32 primitiveCount)
{
   GFXMetalPrimitiveBuffer* pb = static_cast<GFXMetalPrimitiveBuffer*>(mCurrentPrimitiveBuffer.getPointer());
   AssertFatal(pb, "GFXMetalDevice::drawIndexedPrimitive - no index buffer set");
   void* indexBuffer = NULL;
   U32 indexOffset = 0;
   if (!pb || !pb->getStorage().getBinding(indexBuffer, indexOffset))
      return;
   if (!_prepareDraw(primType))
      return;

   const U32 count = primCountToIndexCount(primType, primitiveCount);
   id<MTLBuffer> buffer = (__bridge id<MTLBuffer>)indexBuffer;
   U32 offset = indexOffset + startIndex * sizeof(U16);
   if (offset & 3)
   {
      // Index offsets must be 4-byte aligned: draw from an aligned copy.
      GFXMetalTransient copy = GFXMetalAllocTransient(count * sizeof(U16), 16);
      dMemcpy(copy.ptr, (const U8*)buffer.contents + offset, count * sizeof(U16));
      buffer = copy.buffer;
      offset = copy.offset;
   }

   const U32 instances = mDrawInstances ? mDrawInstances : 1;
   [mNative->encoder drawIndexedPrimitives:toMetalPrimitive(primType) indexCount:count indexType:MTLIndexTypeUInt16
                               indexBuffer:buffer indexBufferOffset:offset instanceCount:instances
                                baseVertex:startVertex baseInstance:0];

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount * instances;
}

//-----------------------------------------------------------------------------
// Debugging: render targets as images
//-----------------------------------------------------------------------------

static bool dumpTarget(const char* name, const char* file);

DefineEngineFunction(metalListTargets, void, (const char* dumpFolder), (""), "Metal device: lists the named render "
                     "targets with their sizes and Metal pixel formats, and saves each as <dumpFolder>/<name>.png "
                     "if a folder is given.\n@ingroup GFX")
{
   NamedTexTarget::TargetMap targets = NamedTexTarget::getTargetMap();
   for (NamedTexTarget::TargetMap::Iterator i = targets.begin(); i != targets.end(); ++i)
   {
      GFXMetalTextureObject* tex = static_cast<GFXMetalTextureObject*>(i->value->getTexture());
      id<MTLTexture> mtl = tex ? tex->getNative()->texture : nil;
      if (mtl)
         Con::printf("   %s: %ux%u format %u, %u mips", i->key.c_str(), (U32)mtl.width, (U32)mtl.height,
                     (U32)mtl.pixelFormat, (U32)mtl.mipmapLevelCount);
      else
         Con::printf("   %s: (no texture)", i->key.c_str());
      if (mtl && dumpFolder && dumpFolder[0])
         dumpTarget(i->key.c_str(), (String(dumpFolder) + "/" + i->key + ".png").c_str());
   }
}

static bool dumpTarget(const char* name, const char* file)
{
   NamedTexTarget* target = NamedTexTarget::find(name);
   GFXMetalTextureObject* tex = target ? static_cast<GFXMetalTextureObject*>(target->getTexture()) : NULL;
   id<MTLTexture> mtl = tex ? tex->getNative()->texture : nil;
   if (!mtl)
   {
      Con::errorf("metalDumpTarget - no texture for '%s'", name);
      return false;
   }

   U32 channels, bytes;
   bool half = false, single = false;
   switch (mtl.pixelFormat)
   {
   case MTLPixelFormatRGBA8Unorm: case MTLPixelFormatRGBA8Unorm_sRGB:
   case MTLPixelFormatBGRA8Unorm: case MTLPixelFormatBGRA8Unorm_sRGB:
      channels = 4; bytes = 4; break;
   case MTLPixelFormatR8Unorm: channels = 1; bytes = 1; break;
   case MTLPixelFormatRG8Unorm: channels = 2; bytes = 2; break;
   case MTLPixelFormatRGBA16Float: channels = 4; bytes = 8; half = true; break;
   case MTLPixelFormatRG16Float: channels = 2; bytes = 4; half = true; break;
   case MTLPixelFormatR16Float: channels = 1; bytes = 2; half = true; break;
   case MTLPixelFormatR32Float: channels = 1; bytes = 4; single = true; break;
   case MTLPixelFormatRG32Float: channels = 2; bytes = 8; single = true; break;
   case MTLPixelFormatRGBA32Float: channels = 4; bytes = 16; single = true; break;
   default:
      Con::errorf("metalDumpTarget - '%s' has Metal format %u, which this can't read", name, (U32)mtl.pixelFormat);
      return false;
   }

   const U32 w = (U32)mtl.width, h = (U32)mtl.height;
   Vector<U8> texels;
   if (!GFXMetalReadTexture(mtl, 0, 0, w, h, bytes, texels))
      return false;
   const bool bgra = mtl.pixelFormat == MTLPixelFormatBGRA8Unorm || mtl.pixelFormat == MTLPixelFormatBGRA8Unorm_sRGB;
   GBitmap bitmap(w, h, false, GFXFormatR8G8B8);
   U8* dst = bitmap.getWritableBits();
   F32 lo = 1e30f, hi = -1e30f;
   for (U32 i = 0; i < w * h; i++, dst += 3)
   {
      const U8* src = texels.address() + i * bytes;
      F32 c[4] = {};
      for (U32 k = 0; k < channels; k++)
      {
         if (half)
            c[k] = (F32)((const __fp16*)src)[k];
         else if (single)
            c[k] = ((const F32*)src)[k];
         else
            c[k] = src[k] / 255.0f;
         lo = getMin(lo, c[k]);
         hi = getMax(hi, c[k]);
      }
      if (bgra)
         std::swap(c[0], c[2]);
      if (channels == 1)
         c[1] = c[2] = c[0];
      for (U32 k = 0; k < 3; k++)
         dst[k] = (U8)mClampF(c[k] * 255.0f + 0.5f, 0.0f, 255.0f);
   }
   Con::printf("metalDumpTarget - '%s' %ux%u format %u: values %g to %g", name, w, h, (U32)mtl.pixelFormat, lo, hi);
   return bitmap.writeBitmap("png", Torque::Path(file));
}

DefineEngineFunction(metalDumpTarget, bool, (const char* name, const char* file), ,
                     "Metal device: saves a named render target's top level as a PNG (colours clamped to 0-1; "
                     "a one-channel target shows as grey).\n@ingroup GFX")
{
   return dumpTarget(name, file);
}

//-----------------------------------------------------------------------------
// Registration with GFXInit
//-----------------------------------------------------------------------------

class GFXMetalRegisterDevice
{
public:
   GFXMetalRegisterDevice()
   {
      GFXInit::getRegisterDeviceSignal().notify(&GFXMetalDevice::enumerateAdapters);
   }
};

static GFXMetalRegisterDevice pMetalRegisterDevice;
