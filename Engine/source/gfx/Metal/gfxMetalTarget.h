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

#ifndef _GFXMETALTARGET_H_
#define _GFXMETALTARGET_H_

#include "gfx/gfxTarget.h"
#include "gfx/gfxTextureHandle.h"
#include "gfx/gfxCubemap.h"

class GFXMetalDevice;
struct GFXMetalWindowNative;
struct GFXMetalPassDesc;

/// Window target: the window's CAMetalLayer (from SDL_Metal_CreateView).
/// A frame takes one drawable from it, the first time it draws to the
/// window, and the device presents it with the frame's commands.
class GFXMetalWindowTarget : public GFXWindowTarget
{
public:
   GFXMetalWindowTarget(GFXMetalDevice* device, PlatformWindow* window);
   virtual ~GFXMetalWindowTarget();

   /// The layer and this frame's drawable (gfxMetalNative.h).
   GFXMetalWindowNative* getNative() const { return mNative; }
   /// Takes this frame's drawable from the layer if it has none yet.
   /// False if the layer has none to give (a minimised window).
   bool acquireDrawable();
   /// What a render pass on the window draws into (takes the drawable).
   void getPass(GFXMetalPassDesc& pass);

   const Point2I getSize() override;
   GFXFormat getFormat() override { return GFXFormatR8G8B8A8_SRGB; }
   bool present() override;
   void resetMode() override;
   void resolveTo(GFXTextureObject* tex) override;

   void zombify() override {}
   void resurrect() override {}

private:
   /// Sizes the layer's drawables to the window, and sets vsync.
   void _updateLayer();

   GFXMetalDevice* mDevice;
   GFXMetalWindowNative* mNative;
   Point2I mSize;
};

/// Render-to-texture target: what is attached to each slot, drawn into by
/// the device's render passes. Mips are generated when it stops being the
/// target, if asked for.
class GFXMetalTextureTarget : public GFXTextureTarget
{
public:
   GFXMetalTextureTarget(bool genMips);
   virtual ~GFXMetalTextureTarget();

   const Point2I getSize() override;
   GFXFormat getFormat() override;
   void attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel = 0, U32 zOffset = 0, U32 faceIndex = 0) override;
   void attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel = 0) override;
   void resolve() override;
   void resolveTo(GFXTextureObject* tex) override;
   void activate() override;
   void deactivate() override;

   /// What a render pass on this target draws into.
   void getPass(GFXMetalPassDesc& pass);

   void zombify() override {}
   void resurrect() override {}

private:
   GFXTexHandle mTextures[MaxRenderSlotId];
   GFXCubemapHandle mCubemaps[MaxRenderSlotId];
   U32 mMipLevels[MaxRenderSlotId];
   U32 mSlices[MaxRenderSlotId];
   bool mDefaultDepth;
};

#endif // _GFXMETALTARGET_H_
