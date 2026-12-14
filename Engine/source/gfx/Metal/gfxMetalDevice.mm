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
#include "gfx/screenshot.h"
#include "core/util/safeDelete.h"
#include "windowManager/platformWindow.h"

GFXAdapter::CreateDeviceInstanceDelegate GFXMetalDevice::mCreateDeviceInstance(GFXMetalDevice::createInstance);

GFXDevice* GFXMetalDevice::createInstance(U32 adapterIndex)
{
   return new GFXMetalDevice(adapterIndex);
}

//-----------------------------------------------------------------------------
// Lifecycle
//-----------------------------------------------------------------------------

GFXMetalDevice::GFXMetalDevice(U32 adapterIndex)
   : mNative(new GFXMetalNative()),
     mReportedGpuError(false),
     mAdapterIndex(adapterIndex),
     mPixVersion(5.0f)
{
   mClipRect.set(0, 0, 0, 0);
   mTextureManager = new GFXMetalTextureManager();
}

GFXMetalDevice::~GFXMetalDevice()
{
   for (VertexDeclMap::Iterator i = mVertexDecls.begin(); i != mVertexDecls.end(); ++i)
      delete i->value;
   mVertexDecls.clear();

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

   // Metal's API validation is turned on from outside the process
   // (MTL_DEBUG_LAYER=1, or Xcode's scheme), not by the device.
   Con::printf("Metal: %s, %s, %llu MB working set%s", mNative->device.name.UTF8String,
               mNative->device.hasUnifiedMemory ? "unified memory" : "dedicated memory",
               (unsigned long long)(mNative->device.recommendedMaxWorkingSetSize >> 20),
               mNative->device.supportsRaytracing ? ", ray tracing" : "");
   Con::warnf("Metal: the device clears and presents the window; drawing is not implemented yet");

   mCardProfiler = new GFXMetalCardProfiler(getAdapter().getName(),
                                            (U32)(mNative->device.recommendedMaxWorkingSetSize >> 20));
   mCardProfiler->init();

   gScreenShot = new ScreenShot();

   mInitialized = true;
   deviceInited();
}

void GFXMetalDevice::preDestroy()
{
   // Everything submitted finishes before resources are freed: a command
   // buffer committed last completes after the ones before it on the queue.
   if (mNative->queue)
   {
      if (mNative->commands)
      {
         [mNative->commands commit];
         mNative->commands = nil;
      }
      id<MTLCommandBuffer> last = [mNative->queue commandBuffer];
      [last commit];
      [last waitUntilCompleted];
   }
   Parent::preDestroy();
}

void GFXMetalDevice::enumerateVideoModes()
{
   mVideoModes.clear();
   for (U32 i = 0; i < getAdapter().mAvailableModes.size(); i++)
      mVideoModes.push_back(getAdapter().mAvailableModes[i]);
}

//-----------------------------------------------------------------------------
// Debug events
//-----------------------------------------------------------------------------

void GFXMetalDevice::enterDebugEvent(ColorI color, const char* name)
{
   // pushDebugGroup / popDebugGroup on the command encoder later, for
   // Xcode's frame capture.
}

void GFXMetalDevice::leaveDebugEvent()
{
}

void GFXMetalDevice::setDebugMarker(ColorI color, const char* name)
{
}

GFXFormat GFXMetalDevice::selectSupportedFormat(GFXTextureProfile* profile, const Vector<GFXFormat>& formats,
                                                bool texture, bool mustblend, bool mustfilter)
{
   // Milestone 2: answer from the device's GPU family (the Metal feature
   // set tables), as D3D11 does with CheckFormatSupport. Until then the
   // first choice wins.
   return formats.size() ? formats[0] : GFXFormatR8G8B8A8;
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
// State
//-----------------------------------------------------------------------------

void GFXMetalDevice::setStateBlockInternal(GFXStateBlock* block, bool force)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalDevice::setShaderConstBufferInternal(GFXShaderConstBuffer* buffer)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalDevice::setTextureInternal(U32 textureUnit, const GFXTextureObject* texture)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalDevice::setVertexDecl(const GFXVertexDecl* decl)
{
}

void GFXMetalDevice::setVertexStream(U32 stream, GFXVertexBuffer* buffer)
{
}

void GFXMetalDevice::setVertexStreamFrequency(U32 stream, U32 frequency)
{
}

void GFXMetalDevice::initStates()
{
}

//-----------------------------------------------------------------------------
// Frames and targets
//-----------------------------------------------------------------------------

void GFXMetalDevice::ensureCommandBuffer()
{
   if (mNative->commands)
      return;

   // A frame's count comes back when the GPU has finished its commands.
   dispatch_semaphore_wait(mNative->frames, DISPATCH_TIME_FOREVER);

   // As the Vulkan device on device loss: say so once.
   if (mNative->gpuFailed.load(std::memory_order_acquire) && !mReportedGpuError)
   {
      mReportedGpuError = true;
      Con::errorf("Metal: the GPU failed a frame: %s", mNative->gpuErrorText.UTF8String);
   }

   mNative->commands = [mNative->queue commandBuffer];
   GFXMetalNative* native = mNative;
   dispatch_semaphore_t frames = mNative->frames;
   [mNative->commands addCompletedHandler:^(id<MTLCommandBuffer> done) {
      // Metal's thread: the console is the main thread's.
      if (done.status == MTLCommandBufferStatusError && !native->gpuFailed.load(std::memory_order_relaxed))
      {
         native->gpuErrorText = done.error.localizedDescription;
         native->gpuFailed.store(true, std::memory_order_release);
      }
      dispatch_semaphore_signal(frames);
   }];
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

void GFXMetalDevice::_updateRenderTargets()
{
   if (mRTDirty || (mCurrentRT && mCurrentRT->isPendingState()))
   {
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

   // Milestone 3: setViewport on the render encoder from mViewport.
   mViewportDirty = false;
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

//-----------------------------------------------------------------------------
// Drawing
//-----------------------------------------------------------------------------

void GFXMetalDevice::copyResource(GFXTextureObject* pDst, GFXCubemap* pSrc, const U32 face)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalDevice::clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil)
{
   // Render target changes are applied here, as on the other devices.
   _updateRenderTargets();

   // The window's colour; texture targets and depth come with milestone 3.
   GFXMetalWindowTarget* window = dynamic_cast<GFXMetalWindowTarget*>(mCurrentRT.getPointer());
   if (window && (flags & GFXClearTarget))
      _clearWindow(window, color);
   else
      GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalDevice::_clearWindow(GFXMetalWindowTarget* target, const LinearColorF& color)
{
   ensureCommandBuffer();
   if (!target->acquireDrawable())
      return;
   id<CAMetalDrawable> drawable = target->getNative()->drawable;

   MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
   pass.colorAttachments[0].texture = drawable.texture;
   pass.colorAttachments[0].loadAction = MTLLoadActionClear;
   pass.colorAttachments[0].storeAction = MTLStoreActionStore;
   pass.colorAttachments[0].clearColor = MTLClearColorMake(color.red, color.green, color.blue, color.alpha);
   id<MTLRenderCommandEncoder> encoder = [mNative->commands renderCommandEncoderWithDescriptor:pass];
   encoder.label = @"Clear window";
   [encoder endEncoding];
}

void GFXMetalDevice::presentWindow(GFXMetalWindowTarget* target)
{
   ensureCommandBuffer();

   // A frame that never drew to the window still shows: cleared to black.
   GFXMetalWindowNative* window = target->getNative();
   if (!window->drawable)
      _clearWindow(target, LinearColorF::BLACK);

   if (window->drawable)
      [mNative->commands presentDrawable:window->drawable];
   window->drawable = nil;
   [mNative->commands commit];
   mNative->commands = nil;
}

void GFXMetalDevice::clearColorAttachment(const U32 attachment, const LinearColorF& color)
{
   _updateRenderTargets();
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalDevice::drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount)
{
   if (mStateDirty)
      updateStates();
   GFXMETAL_NOT_IMPLEMENTED();

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount;
}

void GFXMetalDevice::drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                                          U32 startIndex, U32 primitiveCount)
{
   if (mStateDirty)
      updateStates();
   GFXMETAL_NOT_IMPLEMENTED();

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount;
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
