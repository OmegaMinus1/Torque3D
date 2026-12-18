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
#include "gfx/Metal/gfxMetalTexture.h"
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
   const U32 w = getMax(mSize.x, 1), h = getMax(mSize.y, 1);
   mNative->layer.drawableSize = CGSizeMake(w, h);
   mNative->layer.displaySyncEnabled = !Con::getBoolVariable("$pref::Video::disableVerticalSync", false);

   // The back buffer and depth-stencil buffer, as D3D11's swap chain has.
   if (!mNative->depth || mNative->depth.width != w || mNative->depth.height != h)
   {
      MTLTextureDescriptor* color =
         [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm_sRGB width:w height:h
                                                        mipmapped:NO];
      color.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
      color.storageMode = MTLStorageModePrivate;
      mNative->backBuffer = [mDevice->getNative()->device newTextureWithDescriptor:color];
      mNative->backBuffer.label = @"Window back buffer";

      MTLTextureDescriptor* desc =
         [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float_Stencil8 width:w height:h
                                                        mipmapped:NO];
      desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
      desc.storageMode = MTLStorageModePrivate;
      mNative->depth = [mDevice->getNative()->device newTextureWithDescriptor:desc];
      mNative->depth.label = @"Window depth";
   }
}

void GFXMetalWindowTarget::getPass(GFXMetalPassDesc& pass)
{
   pass.color[0] = mNative->backBuffer;
   pass.colorCount = 1;
   pass.depth = mNative->depth;
   mDevice->getNative()->windowDepth = mNative->depth;
}

bool GFXMetalWindowTarget::acquireDrawable()
{
   if (!mNative->drawable && mNative->layer)
   {
      // SDL's Metal view sets the drawable to the view's size whenever the
      // window resizes. A window macOS holds smaller than the engine's size
      // (1920 wide on a screen 1710 points wide) then got a drawable narrower
      // than the back buffer, and the frame's right edge was smeared across.
      const CGSize size = CGSizeMake(getMax(mSize.x, 1), getMax(mSize.y, 1));
      if (!CGSizeEqualToSize(mNative->layer.drawableSize, size))
      {
         static bool sSaid = false;
         if (!sSaid)
         {
            sSaid = true;
            Con::printf("Metal: the window's drawable was %.0fx%.0f; drawing at %dx%d",
                        mNative->layer.drawableSize.width, mNative->layer.drawableSize.height, mSize.x, mSize.y);
         }
         mNative->layer.drawableSize = size;
      }
      mNative->drawable = [mNative->layer nextDrawable];
   }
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
   // What this frame has drawn to the window, into a texture (the back
   // buffer copy post effects read).
   GFXMetalTextureObject* dst = static_cast<GFXMetalTextureObject*>(tex);
   id<MTLTexture> to = dst ? dst->getNative()->texture : nil;
   id<MTLTexture> from = mNative->backBuffer;
   if (!to || !from)
      return;
   if (from.pixelFormat != to.pixelFormat)
   {
      static bool sWarned = false;
      if (!sWarned)
         Con::warnf("Metal: resolveTo from the window into format %u (the window is %u) isn't implemented",
                    (U32)to.pixelFormat, (U32)from.pixelFormat);
      sWarned = true;
      return;
   }
   const U32 w = (U32)std::min(from.width, to.width), h = (U32)std::min(from.height, to.height);
   [GFXMetalFrameBlitEncoder() copyFromTexture:from sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                                    sourceSize:MTLSizeMake(w, h, 1) toTexture:to destinationSlice:0
                              destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
}

//-----------------------------------------------------------------------------
// GFXMetalTextureTarget
//-----------------------------------------------------------------------------

GFXMetalTextureTarget::GFXMetalTextureTarget(bool genMips)
   : mDefaultDepth(false)
{
   mGenMips = genMips;
   for (U32 i = 0; i < MaxRenderSlotId; i++)
      mMipLevels[i] = mSlices[i] = 0;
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

   // The default depth buffer is the window's (as on D3D11).
   if (slot == DepthStencil)
      mDefaultDepth = tex == GFXTextureTarget::sDefaultDepthStencil;
   if (tex == GFXTextureTarget::sDefaultDepthStencil)
      tex = NULL;

   mTextures[slot] = tex;
   mCubemaps[slot] = NULL;
   mMipLevels[slot] = mipLevel;
   // A slice of a 3D texture, or a face or layer of an array.
   mSlices[slot] = tex && tex->getDepth() > 0 ? zOffset : faceIndex;
   invalidateState();
}

void GFXMetalTextureTarget::attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel)
{
   AssertFatal(slot < MaxRenderSlotId, "GFXMetalTextureTarget::attachTexture - bad slot");

   if (slot == DepthStencil)
      mDefaultDepth = false;
   mTextures[slot] = NULL;
   mCubemaps[slot] = tex;
   mMipLevels[slot] = mipLevel;
   mSlices[slot] = face;
   invalidateState();
}

/// The multisampled texture a slot's texture draws into, if it has one.
static id<MTLTexture> slotMsaa(const GFXTexHandle& tex)
{
   return tex.isValid() ? static_cast<GFXMetalTextureObject*>(tex.getPointer())->getNative()->msaa : nil;
}

static id<MTLTexture> slotTexture(const GFXTexHandle& tex, const GFXCubemapHandle& cube)
{
   if (tex.isValid())
      return static_cast<GFXMetalTextureObject*>(tex.getPointer())->getNative()->texture;
   if (cube.isValid())
   {
      GFXMetalTextureObject* obj = static_cast<GFXMetalCubemap*>(cube.getPointer())->getTexture();
      return obj ? obj->getNative()->texture : nil;
   }
   return nil;
}

void GFXMetalTextureTarget::getPass(GFXMetalPassDesc& pass)
{
   for (U32 i = 0; i < GFXMetalPassDesc::MaxColor && Color0 + i < MaxRenderSlotId; i++)
   {
      const U32 slot = Color0 + i;
      id<MTLTexture> tex = slotTexture(mTextures[slot], mCubemaps[slot]);
      if (!tex)
         continue;
      id<MTLTexture> msaa = slotMsaa(mTextures[slot]);
      pass.color[i] = msaa ? msaa : tex;
      pass.colorLevel[i] = msaa ? 0 : mMipLevels[slot];
      pass.colorSlice[i] = msaa ? 0 : mSlices[slot];
      pass.colorCount = i + 1;
   }
   id<MTLTexture> depthMsaa = slotMsaa(mTextures[DepthStencil]);
   pass.depth = depthMsaa ? depthMsaa : slotTexture(mTextures[DepthStencil], mCubemaps[DepthStencil]);
   pass.depthLevel = depthMsaa ? 0 : mMipLevels[DepthStencil];
   pass.depthSlice = depthMsaa ? 0 : mSlices[DepthStencil];

   // The window's depth buffer serves a target its size only.
   if (!pass.depth && mDefaultDepth)
   {
      id<MTLTexture> windowDepth = static_cast<GFXMetalDevice*>(GFX)->getNative()->windowDepth;
      const Point2I size = getSize();
      if (windowDepth && windowDepth.width == (NSUInteger)size.x && windowDepth.height == (NSUInteger)size.y)
         pass.depth = windowDepth;
   }
}

void GFXMetalTextureTarget::activate()
{
   // The device begins a render pass on the attachments when drawing.
   stateApplied();
}

void GFXMetalTextureTarget::deactivate()
{
   // As D3D11: mips of what was drawn, when the target stops being one.
   if (!mGenMips)
      return;
   for (U32 slot = Color0; slot < MaxRenderSlotId; slot++)
   {
      if (mTextures[slot].isValid())
         mTextures[slot]->generateMipMaps();
      else if (mCubemaps[slot].isValid())
         mCubemaps[slot]->generateMipMaps();
   }
}

void GFXMetalTextureTarget::resolve()
{
   // Multisampled attachments into their textures.
   for (U32 slot = 0; slot < MaxRenderSlotId; slot++)
   {
      id<MTLTexture> msaa = slotMsaa(mTextures[slot]);
      if (msaa)
         GFXMetalResolve(msaa, slotTexture(mTextures[slot], mCubemaps[slot]));
   }
}

void GFXMetalTextureTarget::resolveTo(GFXTextureObject* tex)
{
   if (slotMsaa(mTextures[Color0]))
      resolve();
   // Colour 0 into a texture of the same format.
   id<MTLTexture> from = slotTexture(mTextures[Color0], mCubemaps[Color0]);
   GFXMetalTextureObject* dst = static_cast<GFXMetalTextureObject*>(tex);
   id<MTLTexture> to = dst ? dst->getNative()->texture : nil;
   if (!from || !to || from.pixelFormat != to.pixelFormat)
      return;
   const U32 mip = mMipLevels[Color0];
   const U32 w = (U32)getMin(getMax(1U, (U32)from.width >> mip), (U32)to.width);
   const U32 h = (U32)getMin(getMax(1U, (U32)from.height >> mip), (U32)to.height);
   [GFXMetalFrameBlitEncoder() copyFromTexture:from sourceSlice:mSlices[Color0] sourceLevel:mip
                                  sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1) toTexture:to
                              destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
}
