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
#include "gfx/D3D12/gfxD3D12Target.h"
#include "gfx/D3D12/gfxD3D12Utils.h"
#include "gfx/gfxCubemap.h"
#include "gfx/gfxTextureObject.h"
#include "gfx/D3D12/gfxD3D12Api.h"
#include "windowManager/platformWindow.h"
#include "gfx/bitmap/gBitmap.h"
#include "gfx/screenshot.h"

//-----------------------------------------------------------------------------
// GFXD3D12WindowTarget
//-----------------------------------------------------------------------------

GFXD3D12WindowTarget::GFXD3D12WindowTarget(PlatformWindow* window)
   : GFXWindowTarget(window),
     mSize(0, 0),
     mSwapChain(NULL),
     mCurrent(0),
     mCurrentIsTarget(false),
     mCaptureBuffer(NULL),
     mCaptureBytes(0),
     mCaptureWidth(0),
     mCaptureHeight(0),
     mCaptureRowPitch(0),
     mCaptureReady(false),
     mCaptureRequested(false)
{
   for (U32 i = 0; i < BufferCount; i++)
   {
      mBuffers[i] = NULL;
      mRtvs[i] = U32_MAX;
   }
   mSize = _wantedSize();
}

GFXD3D12WindowTarget::~GFXD3D12WindowTarget()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (device && mSwapChain)
      device->flushAndWait();
   _releaseBuffers();
   if (device)
   {
      for (U32 i = 0; i < BufferCount; i++)
         device->freeRtv(mRtvs[i]);
   }
   d3d12Release(mCaptureBuffer);
   d3d12Release(mSwapChain);
}

Point2I GFXD3D12WindowTarget::_wantedSize() const
{
   if (!mWindow)
      return Point2I(0, 0);
   Point2I size = mWindow->getClientExtent();
   if (size.x <= 0 || size.y <= 0)
      size = mWindow->getVideoMode().resolution;
   return size;
}

bool GFXD3D12WindowTarget::_ensureSwapChain()
{
   if (mSwapChain)
      return true;
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || !device->getD3DDevice() || !mWindow)
      return false;
   HWND hwnd = (HWND)mWindow->getSystemWindow(PlatformWindow::WindowSystem_Windows);
   if (!hwnd)
      return false;

   const Point2I size = _wantedSize();
   DXGI_SWAP_CHAIN_DESC1 desc = {};
   desc.Width = getMax(1, size.x);
   desc.Height = getMax(1, size.y);
   desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;   // flip model: sRGB only through the views
   desc.SampleDesc.Count = 1;
   desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
   desc.BufferCount = BufferCount;
   desc.Scaling = DXGI_SCALING_STRETCH;
   desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
   desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
   desc.Flags = device->allowsTearing() ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

   IDXGISwapChain1* swapChain1 = NULL;
   if (!D3D12_CHECK(device->getFactory()->CreateSwapChainForHwnd(device->getQueue(), hwnd, &desc, NULL, NULL, &swapChain1)))
      return false;
   const bool ok = D3D12_CHECK(swapChain1->QueryInterface(IID_PPV_ARGS(&mSwapChain)));
   swapChain1->Release();
   if (!ok)
      return false;

   // The window manager handles full screen; DXGI must not take Alt+Enter.
   device->getFactory()->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

   for (U32 i = 0; i < BufferCount; i++)
      mRtvs[i] = device->allocRtv();
   _getBuffers();
   return true;
}

void GFXD3D12WindowTarget::_getBuffers()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
   rtvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
   rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;

   for (U32 i = 0; i < BufferCount; i++)
   {
      if (!D3D12_CHECK(mSwapChain->GetBuffer(i, IID_PPV_ARGS(&mBuffers[i]))))
         continue;
      mBuffers[i]->SetName(L"Torque back buffer");
      if (mRtvs[i] != U32_MAX)
      {
         D3D12_CPU_DESCRIPTOR_HANDLE h;
         h.ptr = (SIZE_T)device->getRtvHandle(mRtvs[i]);
         device->getD3DDevice()->CreateRenderTargetView(mBuffers[i], &rtvDesc, h);
      }
   }

   DXGI_SWAP_CHAIN_DESC1 desc;
   mSwapChain->GetDesc1(&desc);
   mSize.set((S32)desc.Width, (S32)desc.Height);
   mCurrent = mSwapChain->GetCurrentBackBufferIndex();
   mCurrentIsTarget = false;
}

void GFXD3D12WindowTarget::_releaseBuffers()
{
   for (U32 i = 0; i < BufferCount; i++)
      d3d12Release(mBuffers[i]);
   mCurrentIsTarget = false;
}

void GFXD3D12WindowTarget::_resize(const Point2I& size)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mSwapChain || !device || size.x <= 0 || size.y <= 0)
      return;

   // Back to the present state, submitted, and the GPU idle: ResizeBuffers
   // needs every reference to the old buffers gone.
   if (mCurrentIsTarget && mBuffers[mCurrent])
   {
      D3D12_RESOURCE_BARRIER b = d3d12Transition(mBuffers[mCurrent], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
      device->getCommandList()->ResourceBarrier(1, &b);
   }
   device->flushAndWait();
   _releaseBuffers();

   DXGI_SWAP_CHAIN_DESC1 desc;
   mSwapChain->GetDesc1(&desc);
   D3D12_CHECK(mSwapChain->ResizeBuffers(BufferCount, (UINT)size.x, (UINT)size.y, DXGI_FORMAT_UNKNOWN, desc.Flags));
   _getBuffers();
   invalidateState();
}

const Point2I GFXD3D12WindowTarget::getSize()
{
   // The swap chain's size once there is one; the window's until then.
   return mSize;
}

void GFXD3D12WindowTarget::activate()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || !_ensureSwapChain() || !mBuffers[mCurrent])
   {
      if (device)
         device->setRenderTargetViews(NULL, NULL, 0);
      stateApplied();
      return;
   }

   if (!mCurrentIsTarget)
   {
      D3D12_RESOURCE_BARRIER b = d3d12Transition(mBuffers[mCurrent], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
      device->getCommandList()->ResourceBarrier(1, &b);
      mCurrentIsTarget = true;
   }

   const U64 rtv = device->getRtvHandle(mRtvs[mCurrent]);
   const U32 format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;   // the views of _getBuffers
   device->setRenderTargetViews(&rtv, &format, 1);
   stateApplied();
}

bool GFXD3D12WindowTarget::present()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || GFXD3D12Device::isDeviceLost() || !_ensureSwapChain())
      return false;

   if ((gScreenShot && gScreenShot->isPending()) || mCaptureRequested)
   {
      _recordCapture();
      mCaptureRequested = false;
   }
   if (mCurrentIsTarget && mBuffers[mCurrent])
   {
      D3D12_RESOURCE_BARRIER b = d3d12Transition(mBuffers[mCurrent], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
      device->getCommandList()->ResourceBarrier(1, &b);
      mCurrentIsTarget = false;
   }
   device->executeCommandList();

   // No vsync: present at once, tearing allowed when the system supports it
   // (windowed flip model needs the flag for that).
   const bool vsync = GFXD3D12Device::vsyncEnabled();
   const UINT flags = (!vsync && device->allowsTearing()) ? DXGI_PRESENT_ALLOW_TEARING : 0;
   const bool ok = D3D12_CHECK(mSwapChain->Present(vsync ? 1 : 0, flags));

   device->advanceFrame();
   mCurrent = mSwapChain->GetCurrentBackBufferIndex();

   // The window changed size: follow it before the next frame draws.
   const Point2I wanted = _wantedSize();
   if (wanted.x > 0 && wanted.y > 0 && wanted != mSize)
      _resize(wanted);

   // The next frame's activate binds the next back buffer.
   invalidateState();
   return ok;
}

void GFXD3D12WindowTarget::resetMode()
{
   mWindow->setSuppressReset(true);
   if (mSwapChain)
   {
      const Point2I wanted = _wantedSize();
      if (wanted != mSize)
         _resize(wanted);
   }
   else
      mSize = _wantedSize();
   mWindow->setSuppressReset(false);
}

void GFXD3D12WindowTarget::_recordCapture()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   ID3D12Resource* buffer = mBuffers[mCurrent];
   if (!device || !buffer || !device->getCommandList())
      return;

   const D3D12_RESOURCE_DESC desc = buffer->GetDesc();
   D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
   UINT rows = 0;
   UINT64 rowSize = 0, total = 0;
   device->getD3DDevice()->GetCopyableFootprints(&desc, 0, 1, 0, &fp, &rows, &rowSize, &total);
   if (!mCaptureBuffer || mCaptureBytes < total)
   {
      d3d12Release(mCaptureBuffer);
      D3D12_HEAP_PROPERTIES heap = {};
      heap.Type = D3D12_HEAP_TYPE_READBACK;
      D3D12_RESOURCE_DESC bufDesc = {};
      bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      bufDesc.Width = total;
      bufDesc.Height = 1;
      bufDesc.DepthOrArraySize = 1;
      bufDesc.MipLevels = 1;
      bufDesc.SampleDesc.Count = 1;
      bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      if (!D3D12_CHECK(device->getD3DDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufDesc,
                                                                        D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                                        IID_PPV_ARGS(&mCaptureBuffer))))
      {
         mCaptureBuffer = NULL;
         return;
      }
      mCaptureBuffer->SetName(L"Torque back buffer capture");
      mCaptureBytes = total;
   }

   // Rendered (or only presented, when nothing drew this frame) -> copy
   // source -> present; present() then has no barrier left to record.
   const D3D12_RESOURCE_STATES from = mCurrentIsTarget ? D3D12_RESOURCE_STATE_RENDER_TARGET : D3D12_RESOURCE_STATE_PRESENT;
   D3D12_RESOURCE_BARRIER b = d3d12Transition(buffer, from, D3D12_RESOURCE_STATE_COPY_SOURCE);
   device->getCommandList()->ResourceBarrier(1, &b);
   D3D12_TEXTURE_COPY_LOCATION src = {};
   src.pResource = buffer;
   src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   src.SubresourceIndex = 0;
   D3D12_TEXTURE_COPY_LOCATION dst = {};
   dst.pResource = mCaptureBuffer;
   dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   dst.PlacedFootprint = fp;
   device->getCommandList()->CopyTextureRegion(&dst, 0, 0, 0, &src, NULL);
   b = d3d12Transition(buffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
   device->getCommandList()->ResourceBarrier(1, &b);
   mCurrentIsTarget = false;

   mCaptureWidth = (U32)desc.Width;
   mCaptureHeight = desc.Height;
   mCaptureRowPitch = fp.Footprint.RowPitch;
   mCaptureReady = true;
}

GBitmap* GFXD3D12WindowTarget::captureBackBuffer()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mCaptureReady || !mCaptureBuffer || !device)
      return NULL;

   // The copy was submitted with the last present.
   device->flushAndWait();
   void* mapped = NULL;
   D3D12_RANGE range = { 0, (SIZE_T)mCaptureBytes };
   if (!D3D12_CHECK(mCaptureBuffer->Map(0, &range, &mapped)))
      return NULL;

   // RGB like the GL and D3D11 captures: tiled screenshots copy rows
   // assuming three bytes a pixel. The buffers are RGBA.
   GBitmap* bitmap = new GBitmap(mCaptureWidth, mCaptureHeight, false, GFXFormatR8G8B8);
   U8* dest = bitmap->getWritableBits();
   for (U32 y = 0; y < mCaptureHeight; y++)
   {
      const U8* src = (const U8*)mapped + (U64)y * mCaptureRowPitch;
      for (U32 x = 0; x < mCaptureWidth; x++, src += 4, dest += 3)
      {
         dest[0] = src[0];
         dest[1] = src[1];
         dest[2] = src[2];
      }
   }
   D3D12_RANGE noWrite = { 0, 0 };
   mCaptureBuffer->Unmap(0, &noWrite);
   mCaptureReady = false;
   return bitmap;
}

void GFXD3D12WindowTarget::resolveTo(GFXTextureObject* tex)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXD3D12TextureTarget
//-----------------------------------------------------------------------------

GFXD3D12TextureTarget::GFXD3D12TextureTarget(bool genMips)
{
   mGenMips = genMips;
   for (U32 i = 0; i < MaxRenderSlotId; i++)
      mMipLevels[i] = 0;
}

GFXD3D12TextureTarget::~GFXD3D12TextureTarget()
{
}

const Point2I GFXD3D12TextureTarget::getSize()
{
   // Colour 0 sets the size, as on the other devices; depth alone otherwise.
   const RenderSlot slots[] = { Color0, DepthStencil };
   for (U32 i = 0; i < 2; i++)
   {
      const RenderSlot s = slots[i];
      const U32 mip = mMipLevels[s];
      if (mTextures[s].isValid())
      {
         const Point3I& size = mTextures[s]->getSize();
         return Point2I(getMax(1, size.x >> mip), getMax(1, size.y >> mip));
      }
      if (mCubemaps[s].isValid())
      {
         const S32 size = getMax(1, (S32)mCubemaps[s]->getSize() >> mip);
         return Point2I(size, size);
      }
   }
   return Point2I(0, 0);
}

GFXFormat GFXD3D12TextureTarget::getFormat()
{
   if (mTextures[Color0].isValid())
      return mTextures[Color0]->getFormat();
   if (mCubemaps[Color0].isValid())
      return mCubemaps[Color0]->getFormat();
   return GFXFormatR8G8B8A8;
}

void GFXD3D12TextureTarget::attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel, U32 zOffset, U32 faceIndex)
{
   AssertFatal(slot < MaxRenderSlotId, "GFXD3D12TextureTarget::attachTexture - bad slot");

   // The default depth buffer is the window's: nothing to keep yet.
   if (tex == GFXTextureTarget::sDefaultDepthStencil)
      tex = NULL;

   mTextures[slot] = tex;
   mCubemaps[slot] = NULL;
   mMipLevels[slot] = mipLevel;
   invalidateState();
}

void GFXD3D12TextureTarget::attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel)
{
   AssertFatal(slot < MaxRenderSlotId, "GFXD3D12TextureTarget::attachTexture - bad slot");

   mTextures[slot] = NULL;
   mCubemaps[slot] = tex;
   mMipLevels[slot] = mipLevel;
   invalidateState();
}

void GFXD3D12TextureTarget::activate()
{
   // Milestone 3: OMSetRenderTargets with this target's RTVs and DSV. Until
   // then nothing is bound, so clears meant for it don't hit the window.
   if (GFXD3D12Device* device = GFXD3D12Device::getInstance())
      device->setRenderTargetViews(NULL, NULL, 0);
   stateApplied();
}

void GFXD3D12TextureTarget::resolve()
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12TextureTarget::resolveTo(GFXTextureObject* tex)
{
   GFXD3D12_NOT_IMPLEMENTED();
}
