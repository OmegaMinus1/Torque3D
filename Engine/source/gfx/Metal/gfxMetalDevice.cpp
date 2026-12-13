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

GFXAdapter::CreateDeviceInstanceDelegate GFXMetalDevice::mCreateDeviceInstance(GFXMetalDevice::createInstance);

GFXDevice* GFXMetalDevice::createInstance(U32 adapterIndex)
{
   return new GFXMetalDevice(adapterIndex);
}

//-----------------------------------------------------------------------------
// Lifecycle
//-----------------------------------------------------------------------------

GFXMetalDevice::GFXMetalDevice(U32 adapterIndex)
   : mAdapterIndex(adapterIndex),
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
}

void GFXMetalDevice::init(const GFXVideoMode& mode, PlatformWindow* window)
{
   // Milestone 1 (STATUS.md): the MTLDevice for adapter mAdapterIndex,
   // a command queue, frames in flight with a semaphore, the CAMetalLayer
   // for the window (SDL_Metal_CreateView), and the API validation layer
   // in debug builds.
   Con::warnf("Metal: '%s' is a skeleton device; nothing is drawn yet", getAdapter().getName());

   mCardProfiler = new GFXMetalCardProfiler(getAdapter().getName());
   mCardProfiler->init();

   gScreenShot = new ScreenShot();

   mInitialized = true;
   deviceInited();
}

void GFXMetalDevice::preDestroy()
{
   // Milestone 1: wait for the GPU before resources are freed.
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
   GFXMetalWindowTarget* target = new GFXMetalWindowTarget(window);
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

bool GFXMetalDevice::beginSceneInternal()
{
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
   GFXMETAL_NOT_IMPLEMENTED();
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
