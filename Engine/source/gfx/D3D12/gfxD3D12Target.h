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

#ifndef _GFXD3D12TARGET_H_
#define _GFXD3D12TARGET_H_

#include "gfx/gfxTarget.h"
#include "gfx/gfxTextureHandle.h"
#include "gfx/gfxCubemap.h"
#include "gfx/D3D12/gfxD3D12Texture.h"

struct IDXGISwapChain3;
struct ID3D12Resource;

/// Window target: a flip-model DXGI swap chain on the window's HWND. The
/// buffers are RGBA8 viewed as sRGB; they follow the window's client size.
class GFXD3D12WindowTarget : public GFXWindowTarget
{
public:
   enum { BufferCount = 3 };

   GFXD3D12WindowTarget(PlatformWindow* window);
   virtual ~GFXD3D12WindowTarget();

   const Point2I getSize() override;
   GFXFormat getFormat() override { return GFXFormatR8G8B8A8_SRGB; }
   bool present() override;
   void resetMode() override;
   void resolveTo(GFXTextureObject* tex) override;
   void activate() override;

   void zombify() override {}
   void resurrect() override {}

   /// The back buffer copied out at the last present while a screenshot was
   /// pending or a capture asked for (RGB, as the D3D11 capture); NULL when
   /// nothing was copied. The caller owns it.
   class GBitmap* captureBackBuffer();
   void requestCapture() { mCaptureRequested = true; }

private:
   /// Records the copy of the current back buffer into mCaptureBuffer.
   void _recordCapture();
   /// Makes the swap chain the first time it is needed. False without one.
   bool _ensureSwapChain();
   void _getBuffers();
   void _releaseBuffers();
   /// Resizes the buffers to the window's client area, after the GPU is idle.
   void _resize(const Point2I& size);
   Point2I _wantedSize() const;

   Point2I mSize;
   IDXGISwapChain3* mSwapChain;
   ID3D12Resource* mBuffers[BufferCount];
   U32 mRtvs[BufferCount];
   U32 mCurrent;           ///< the back buffer being drawn
   bool mCurrentIsTarget;  ///< it is in the render target state (else present)

   /// Depth-stencil buffer the size of the back buffers (D24S8, as D3D11);
   /// the first window's is the default depth texture targets attach.
   GFXD3D12Image mDepth;

   ID3D12Resource* mCaptureBuffer;   ///< readback
   U64 mCaptureBytes;
   U32 mCaptureWidth, mCaptureHeight, mCaptureRowPitch;
   bool mCaptureReady;
   bool mCaptureRequested;
};

/// Render-to-texture target. Keeps what is attached to each slot; milestone
/// 3 creates the RTVs and DSV and records the clears, resolves and mips.
class GFXD3D12TextureTarget : public GFXTextureTarget
{
public:
   GFXD3D12TextureTarget(bool genMips);
   virtual ~GFXD3D12TextureTarget();

   const Point2I getSize() override;
   GFXFormat getFormat() override;
   void attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel = 0, U32 zOffset = 0, U32 faceIndex = 0) override;
   void attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel = 0) override;
   /// Targets made with genMips fill their textures' mips, as D3D11 does.
   void deactivate() override;
   void resolve() override;
   void resolveTo(GFXTextureObject* tex) override;
   void activate() override;

   void zombify() override {}
   void resurrect() override {}

private:
   GFXTexHandle mTextures[MaxRenderSlotId];
   GFXCubemapHandle mCubemaps[MaxRenderSlotId];
   U32 mMipLevels[MaxRenderSlotId];
   U32 mLayers[MaxRenderSlotId];        ///< cube face, array slice or 3D slice
   bool mDefaultDepth[MaxRenderSlotId]; ///< the window's depth buffer is attached

   /// The image attached to a slot, NULL for none.
   GFXD3D12Image* _getImage(U32 slot);
};

#endif // _GFXD3D12TARGET_H_
