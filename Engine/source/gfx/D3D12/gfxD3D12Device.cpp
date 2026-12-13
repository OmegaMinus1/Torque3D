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
#include "gfx/D3D12/gfxD3D12Device.h"
#include "gfx/D3D12/gfxD3D12Utils.h"
#include "gfx/D3D12/gfxD3D12Buffer.h"
#include "gfx/D3D12/gfxD3D12Texture.h"
#include "gfx/D3D12/gfxD3D12Shader.h"
#include "gfx/D3D12/gfxD3D12Target.h"
#include "gfx/D3D12/gfxD3D12Resources.h"
#include "gfx/screenshot.h"
#include "core/util/safeDelete.h"

GFXAdapter::CreateDeviceInstanceDelegate GFXD3D12Device::mCreateDeviceInstance(GFXD3D12Device::createInstance);

GFXDevice* GFXD3D12Device::createInstance(U32 adapterIndex)
{
   return new GFXD3D12Device(adapterIndex);
}

//-----------------------------------------------------------------------------
// Lifecycle
//-----------------------------------------------------------------------------

GFXD3D12Device::GFXD3D12Device(U32 adapterIndex)
   : mAdapterIndex(adapterIndex),
     mPixVersion(5.0f)
{
   mClipRect.set(0, 0, 0, 0);
   mTextureManager = new GFXD3D12TextureManager();
}

GFXD3D12Device::~GFXD3D12Device()
{
   for (VertexDeclMap::Iterator i = mVertexDecls.begin(); i != mVertexDecls.end(); ++i)
      delete i->value;
   mVertexDecls.clear();

   SAFE_DELETE(mCardProfiler);
   SAFE_DELETE(gScreenShot);
}

void GFXD3D12Device::init(const GFXVideoMode& mode, PlatformWindow* window)
{
   // Milestone 1 (STATUS.md): D3D12CreateDevice on adapter mAdapterIndex,
   // the debug layer and DRED, the direct queue, per-frame command
   // allocators and fences, and the descriptor heaps.
   Con::warnf("D3D12: '%s' is a skeleton device; nothing is drawn yet", getAdapter().getName());

   mCardProfiler = new GFXD3D12CardProfiler(getAdapter().getName());
   mCardProfiler->init();

   gScreenShot = new ScreenShot();

   mInitialized = true;
   deviceInited();
}

void GFXD3D12Device::preDestroy()
{
   // Milestone 1: wait for the GPU before resources are freed.
   Parent::preDestroy();
}

void GFXD3D12Device::enumerateVideoModes()
{
   mVideoModes.clear();
   for (U32 i = 0; i < getAdapter().mAvailableModes.size(); i++)
      mVideoModes.push_back(getAdapter().mAvailableModes[i]);
}

//-----------------------------------------------------------------------------
// Debug events
//-----------------------------------------------------------------------------

void GFXD3D12Device::enterDebugEvent(ColorI color, const char* name)
{
   // PIX markers (PIXBeginEvent on the command list) later.
}

void GFXD3D12Device::leaveDebugEvent()
{
}

void GFXD3D12Device::setDebugMarker(ColorI color, const char* name)
{
}

GFXFormat GFXD3D12Device::selectSupportedFormat(GFXTextureProfile* profile, const Vector<GFXFormat>& formats,
                                                bool texture, bool mustblend, bool mustfilter)
{
   // Milestone 2: CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT) as
   // D3D11 does with CheckFormatSupport. Until then the first choice wins.
   return formats.size() ? formats[0] : GFXFormatR8G8B8A8;
}

//-----------------------------------------------------------------------------
// Resource creation
//-----------------------------------------------------------------------------

GFXCubemap* GFXD3D12Device::createCubemap()
{
   GFXD3D12Cubemap* cube = new GFXD3D12Cubemap();
   cube->registerResourceWithDevice(this);
   return cube;
}

GFXCubemapArray* GFXD3D12Device::createCubemapArray()
{
   GFXD3D12CubemapArray* cubeArray = new GFXD3D12CubemapArray();
   cubeArray->registerResourceWithDevice(this);
   return cubeArray;
}

GFXTextureArray* GFXD3D12Device::createTextureArray()
{
   GFXD3D12TextureArray* texArray = new GFXD3D12TextureArray();
   texArray->registerResourceWithDevice(this);
   return texArray;
}

GFXTextureTarget* GFXD3D12Device::allocRenderToTextureTarget(bool genMips)
{
   GFXD3D12TextureTarget* target = new GFXD3D12TextureTarget(genMips);
   target->registerResourceWithDevice(this);
   return target;
}

GFXWindowTarget* GFXD3D12Device::allocWindowTarget(PlatformWindow* window)
{
   AssertFatal(window, "GFXD3D12Device::allocWindowTarget - no window");
   GFXD3D12WindowTarget* target = new GFXD3D12WindowTarget(window);
   target->registerResourceWithDevice(this);
   return target;
}

GFXShader* GFXD3D12Device::createShader()
{
   GFXD3D12Shader* shader = new GFXD3D12Shader();
   shader->registerResourceWithDevice(this);
   return shader;
}

GFXFence* GFXD3D12Device::createFence()
{
   GFXD3D12Fence* fence = new GFXD3D12Fence(this);
   fence->registerResourceWithDevice(this);
   return fence;
}

GFXOcclusionQuery* GFXD3D12Device::createOcclusionQuery()
{
   GFXD3D12OcclusionQuery* query = new GFXD3D12OcclusionQuery(this);
   query->registerResourceWithDevice(this);
   return query;
}

GFXStateBlockRef GFXD3D12Device::createStateBlockInternal(const GFXStateBlockDesc& desc)
{
   return new GFXD3D12StateBlock(desc);
}

GFXVertexBuffer* GFXD3D12Device::allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                                   GFXBufferType bufferType, void* data)
{
   GFXD3D12VertexBuffer* buffer = new GFXD3D12VertexBuffer(this, numVerts, vertexFormat, vertSize, bufferType, data);
   buffer->registerResourceWithDevice(this);
   return buffer;
}

GFXPrimitiveBuffer* GFXD3D12Device::allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives,
                                                         GFXBufferType bufferType, void* data)
{
   GFXD3D12PrimitiveBuffer* buffer = new GFXD3D12PrimitiveBuffer(this, numIndices, numPrimitives, bufferType, data);
   buffer->registerResourceWithDevice(this);
   return buffer;
}

GFXVertexDecl* GFXD3D12Device::allocVertexDecl(const GFXVertexFormat* vertexFormat)
{
   const String& key = vertexFormat->getDescription();
   VertexDeclMap::Iterator i = mVertexDecls.find(key);
   if (i != mVertexDecls.end())
      return i->value;

   GFXD3D12VertexDecl* decl = new GFXD3D12VertexDecl(vertexFormat);
   mVertexDecls.insert(key, decl);
   return decl;
}

//-----------------------------------------------------------------------------
// State
//-----------------------------------------------------------------------------

void GFXD3D12Device::setStateBlockInternal(GFXStateBlock* block, bool force)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Device::setShaderConstBufferInternal(GFXShaderConstBuffer* buffer)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Device::setTextureInternal(U32 textureUnit, const GFXTextureObject* texture)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Device::setVertexDecl(const GFXVertexDecl* decl)
{
}

void GFXD3D12Device::setVertexStream(U32 stream, GFXVertexBuffer* buffer)
{
}

void GFXD3D12Device::setVertexStreamFrequency(U32 stream, U32 frequency)
{
}

void GFXD3D12Device::initStates()
{
}

//-----------------------------------------------------------------------------
// Frames and targets
//-----------------------------------------------------------------------------

bool GFXD3D12Device::beginSceneInternal()
{
   mCanCurrentlyRender = true;
   return mCanCurrentlyRender;
}

void GFXD3D12Device::endSceneInternal()
{
   mCanCurrentlyRender = false;
}

void GFXD3D12Device::_updateRenderTargets()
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

   // Milestone 3: RSSetViewports from mViewport.
   mViewportDirty = false;
}

void GFXD3D12Device::setClipRect(const RectI& inRect)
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

void GFXD3D12Device::copyResource(GFXTextureObject* pDst, GFXCubemap* pSrc, const U32 face)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Device::clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil)
{
   // Render target changes are applied here, as on the other devices.
   _updateRenderTargets();
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Device::clearColorAttachment(const U32 attachment, const LinearColorF& color)
{
   _updateRenderTargets();
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Device::drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount)
{
   if (mStateDirty)
      updateStates();
   GFXD3D12_NOT_IMPLEMENTED();

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount;
}

void GFXD3D12Device::drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                                          U32 startIndex, U32 primitiveCount)
{
   if (mStateDirty)
      updateStates();
   GFXD3D12_NOT_IMPLEMENTED();

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount;
}

//-----------------------------------------------------------------------------
// Registration with GFXInit
//-----------------------------------------------------------------------------

class GFXD3D12RegisterDevice
{
public:
   GFXD3D12RegisterDevice()
   {
      GFXInit::getRegisterDeviceSignal().notify(&GFXD3D12Device::enumerateAdapters);
   }
};

static GFXD3D12RegisterDevice pD3D12RegisterDevice;
