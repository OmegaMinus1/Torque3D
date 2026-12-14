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
#include "gfx/Metal/gfxMetalTarget.h"
#include "gfx/Metal/gfxMetalDevice.h"
#include "gfx/Metal/gfxMetalUtils.h"
#include "gfx/gfxCubemap.h"
#include "gfx/gfxTextureObject.h"
#include "windowManager/platformWindow.h"
#include "console/console.h"

//-----------------------------------------------------------------------------
// GFXMetalWindowTarget
//-----------------------------------------------------------------------------

GFXMetalWindowTarget::GFXMetalWindowTarget(GFXMetalDevice* device, PlatformWindow* window)
   : GFXWindowTarget(window),
     mDevice(device),
     mNative(new GFXMetalWindowNative()),
     mSize(0, 0)
{
   // The SDL window was made with SDL_WINDOW_METAL (sdlWindowMgr.cpp); its
   // view's backing layer is a CAMetalLayer.
   SDL_Window* sdlWindow = mWindow ? (SDL_Window*)mWindow->getPlatformDrawable() : NULL;
   if (sdlWindow)
      mNative->view = SDL_Metal_CreateView(sdlWindow);
   if (mNative->view)
      mNative->layer = (__bridge CAMetalLayer*)SDL_Metal_GetLayer(mNative->view);
   if (!mNative->layer)
   {
      Con::errorf("Metal: no Metal layer for the window: %s", SDL_GetError());
      return;
   }

   CAMetalLayer* layer = mNative->layer;
   layer.device = mDevice->getNative()->device;
   // GFXFormatR8G8B8A8_SRGB to the engine (getFormat); layers take BGRA.
   layer.pixelFormat = MTLPixelFormatBGRA8Unorm_sRGB;
   // Screenshots and resolveTo read the drawable back (milestone 3).
   layer.framebufferOnly = NO;
   layer.maximumDrawableCount = 3;
   _updateLayer();
}

GFXMetalWindowTarget::~GFXMetalWindowTarget()
{
   mNative->drawable = nil;
   mNative->layer = nil;
   if (mNative->view)
      SDL_Metal_DestroyView(mNative->view);
   delete mNative;
}

void GFXMetalWindowTarget::_updateLayer()
{
   if (mWindow)
      mSize = mWindow->getClientExtent();
   if (!mNative->layer)
      return;

   // The window's size in the engine's units, as the GL target renders it.
   // Retina's backing scale comes later: the GUI lays out in these units.
   mNative->layer.drawableSize = CGSizeMake(getMax(mSize.x, 1), getMax(mSize.y, 1));
   mNative->layer.displaySyncEnabled = !Con::getBoolVariable("$pref::Video::disableVerticalSync", false);
}

bool GFXMetalWindowTarget::acquireDrawable()
{
   if (!mNative->drawable && mNative->layer)
      mNative->drawable = [mNative->layer nextDrawable];
   return mNative->drawable != nil;
}

const Point2I GFXMetalWindowTarget::getSize()
{
   return mSize;
}

bool GFXMetalWindowTarget::present()
{
   mDevice->presentWindow(this);
   return true;
}

void GFXMetalWindowTarget::resetMode()
{
   // Drawables taken from now on have the new size.
   _updateLayer();
}

void GFXMetalWindowTarget::resolveTo(GFXTextureObject* tex)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXMetalTextureTarget
//-----------------------------------------------------------------------------

GFXMetalTextureTarget::GFXMetalTextureTarget(bool genMips)
{
   mGenMips = genMips;
   for (U32 i = 0; i < MaxRenderSlotId; i++)
      mMipLevels[i] = 0;
}

GFXMetalTextureTarget::~GFXMetalTextureTarget()
{
}

const Point2I GFXMetalTextureTarget::getSize()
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

GFXFormat GFXMetalTextureTarget::getFormat()
{
   if (mTextures[Color0].isValid())
      return mTextures[Color0]->getFormat();
   if (mCubemaps[Color0].isValid())
      return mCubemaps[Color0]->getFormat();
   return GFXFormatR8G8B8A8;
}

void GFXMetalTextureTarget::attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel, U32 zOffset, U32 faceIndex)
{
   AssertFatal(slot < MaxRenderSlotId, "GFXMetalTextureTarget::attachTexture - bad slot");

   // The default depth buffer is the window's: nothing to keep yet.
   if (tex == GFXTextureTarget::sDefaultDepthStencil)
      tex = NULL;

   mTextures[slot] = tex;
   mCubemaps[slot] = NULL;
   mMipLevels[slot] = mipLevel;
   invalidateState();
}

void GFXMetalTextureTarget::attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel)
{
   AssertFatal(slot < MaxRenderSlotId, "GFXMetalTextureTarget::attachTexture - bad slot");

   mTextures[slot] = NULL;
   mCubemaps[slot] = tex;
   mMipLevels[slot] = mipLevel;
   invalidateState();
}

void GFXMetalTextureTarget::activate()
{
   // Milestone 3: begin a render pass on this target's attachments.
   stateApplied();
}

void GFXMetalTextureTarget::resolve()
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalTextureTarget::resolveTo(GFXTextureObject* tex)
{
   GFXMETAL_NOT_IMPLEMENTED();
}
