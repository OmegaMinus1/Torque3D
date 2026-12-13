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
#include "windowManager/platformWindow.h"

//-----------------------------------------------------------------------------
// GFXD3D12WindowTarget
//-----------------------------------------------------------------------------

GFXD3D12WindowTarget::GFXD3D12WindowTarget(PlatformWindow* window)
   : GFXWindowTarget(window),
     mSize(0, 0)
{
   if (mWindow)
      mSize = mWindow->getClientExtent();
}

GFXD3D12WindowTarget::~GFXD3D12WindowTarget()
{
}

const Point2I GFXD3D12WindowTarget::getSize()
{
   // The swap chain's size once there is one; the window's until then.
   return mSize;
}

bool GFXD3D12WindowTarget::present()
{
   GFXD3D12_NOT_IMPLEMENTED();
   return true;
}

void GFXD3D12WindowTarget::resetMode()
{
   // Milestone 1: ResizeBuffers on the swap chain, after the GPU is idle.
   if (mWindow)
      mSize = mWindow->getClientExtent();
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
   // Milestone 3: OMSetRenderTargets with this target's RTVs and DSV.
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
