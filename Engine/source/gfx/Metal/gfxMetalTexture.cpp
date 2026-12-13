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
#include "gfx/Metal/gfxMetalTexture.h"
#include "gfx/Metal/gfxMetalUtils.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxFormatUtils.h"
#include "gfx/bitmap/gBitmap.h"
#include "gfx/bitmap/ddsFile.h"

//-----------------------------------------------------------------------------
// GFXMetalTextureObject
//-----------------------------------------------------------------------------

GFXMetalTextureObject::GFXMetalTextureObject(GFXDevice* device, GFXTextureProfile* profile)
   : GFXTextureObject(device, profile),
     mLocked(false)
{
   mLockRect.pitch = 0;
   mLockRect.bits = NULL;
}

GFXMetalTextureObject::~GFXMetalTextureObject()
{
   kill();
}

GFXLockedRect* GFXMetalTextureObject::lock(U32 mipLevel, RectI* inRect, U32 faceIndex)
{
   AssertFatal(!mLocked, "GFXMetalTextureObject::lock - already locked");

   // A scratch buffer the size of the locked region, so callers can write
   // their texels. Milestone 2 replaces it with a shared-storage staging
   // buffer that unlock() blits into the texture.
   const U32 mipW = getMax(1, mTextureSize.x >> mipLevel);
   const U32 mipH = getMax(1, mTextureSize.y >> mipLevel);
   const U32 w = inRect ? (U32)inRect->extent.x : mipW;
   const U32 h = inRect ? (U32)inRect->extent.y : mipH;

   const GFXFormatInfo info(mFormat);
   U32 pitch, rows;
   if (info.isCompressed())
   {
      // 16 bytes per 4x4 block covers every BC format.
      pitch = ((w + 3) / 4) * 16;
      rows = (h + 3) / 4;
   }
   else
   {
      const U32 bpp = info.getBytesPerPixel() ? info.getBytesPerPixel() : 16;
      pitch = w * bpp;
      rows = h;
   }

   mLockBuffer.setSize(pitch * rows);
   mLockRect.pitch = pitch;
   mLockRect.bits = mLockBuffer.address();
   mLocked = true;
   return &mLockRect;
}

void GFXMetalTextureObject::unlock(U32 mipLevel, U32 faceIndex)
{
   AssertFatal(mLocked, "GFXMetalTextureObject::unlock - not locked");
   mLocked = false;
   mLockRect.bits = NULL;
   GFXMETAL_NOT_IMPLEMENTED();
}

bool GFXMetalTextureObject::copyToBmp(GBitmap* bmp)
{
   GFXMETAL_NOT_IMPLEMENTED();
   return false;
}

void GFXMetalTextureObject::updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalTextureObject::copyTo(GFXTextureObject* dstTex)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalTextureObject::generateMipMaps()
{
   GFXMETAL_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXMetalTextureManager
//-----------------------------------------------------------------------------

GFXMetalTextureManager::GFXMetalTextureManager()
{
}

GFXMetalTextureManager::~GFXMetalTextureManager()
{
}

GFXTextureObject* GFXMetalTextureManager::_createTextureObject(U32 height, U32 width, U32 depth, GFXFormat format,
                                                               GFXTextureProfile* profile, U32 numMipLevels,
                                                               bool forceMips, S32 antialiasLevel,
                                                               U32 arraySize, GFXTextureObject* inTex)
{
   GFXMetalTextureObject* tex;
   if (inTex)
   {
      AssertFatal(dynamic_cast<GFXMetalTextureObject*>(inTex), "GFXMetalTextureManager::_createTextureObject - bad inTex type");
      tex = static_cast<GFXMetalTextureObject*>(inTex);
   }
   else
   {
      tex = new GFXMetalTextureObject(GFX, profile);
      tex->registerResourceWithDevice(GFX);
   }

   if (numMipLevels == 0)
   {
      // A full chain.
      U32 largest = getMax(width, getMax(height, depth));
      numMipLevels = 1;
      while (largest > 1)
      {
         largest >>= 1;
         numMipLevels++;
      }
   }

   tex->mTextureSize.set(width, height, depth);
   tex->mMipLevels = numMipLevels;
   tex->mFormat = format;
   tex->mArraySize = getMax(arraySize, 1U);
   tex->mAntialiasLevel = antialiasLevel;
   return tex;
}

bool GFXMetalTextureManager::_loadTexture(GFXTextureObject* texture, DDSFile* dds)
{
   GFXMETAL_NOT_IMPLEMENTED();
   return true;
}

bool GFXMetalTextureManager::_loadTexture(GFXTextureObject* texture, GBitmap* bmp)
{
   GFXMETAL_NOT_IMPLEMENTED();
   return true;
}

bool GFXMetalTextureManager::_loadTexture(GFXTextureObject* texture, void* raw)
{
   GFXMETAL_NOT_IMPLEMENTED();
   return true;
}

bool GFXMetalTextureManager::_refreshTexture(GFXTextureObject* texture)
{
   GFXMETAL_NOT_IMPLEMENTED();
   return true;
}

bool GFXMetalTextureManager::_freeTexture(GFXTextureObject* texture, bool zombify)
{
   // Nothing on the GPU to free yet.
   return true;
}

//-----------------------------------------------------------------------------
// GFXMetalCubemap
//-----------------------------------------------------------------------------

GFXMetalCubemap::GFXMetalCubemap()
   : mSize(0),
     mFormat(GFXFormatR8G8B8A8)
{
}

GFXMetalCubemap::~GFXMetalCubemap()
{
}

void GFXMetalCubemap::initStatic(GFXTexHandle* faces)
{
   AssertFatal(faces, "GFXMetalCubemap::initStatic - no faces");
   if (faces[0].isValid())
   {
      mSize = faces[0]->getWidth();
      mFormat = faces[0]->getFormat();
      mMipMapLevels = faces[0]->getMipLevels();
   }
   mInitialized = true;
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalCubemap::initStatic(DDSFile* dds)
{
   AssertFatal(dds, "GFXMetalCubemap::initStatic - no DDS");
   mSize = dds->getWidth();
   mFormat = dds->getFormat();
   mMipMapLevels = dds->getMipLevels();
   mInitialized = true;
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalCubemap::initDynamic(U32 texSize, GFXFormat faceFormat, U32 mipLevels)
{
   mSize = texSize;
   mFormat = faceFormat;
   mMipMapLevels = mipLevels ? mipLevels : 1;
   mInitialized = true;
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalCubemap::generateMipMaps()
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalCubemap::setToTexUnit(U32 tuNum)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXMetalCubemapArray
//-----------------------------------------------------------------------------

GFXMetalCubemapArray::GFXMetalCubemapArray()
{
}

GFXMetalCubemapArray::~GFXMetalCubemapArray()
{
}

void GFXMetalCubemapArray::init(GFXCubemapHandle* cubemaps, const U32 cubemapCount)
{
   AssertFatal(cubemaps && cubemapCount, "GFXMetalCubemapArray::init - no cubemaps");
   mNumCubemaps = cubemapCount;
   mSize = cubemaps[0]->getSize();
   mFormat = cubemaps[0]->getFormat();
   mMipMapLevels = cubemaps[0]->getMipMapLevels();
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalCubemapArray::init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format)
{
   mNumCubemaps = cubemapCount;
   mSize = cubemapFaceSize;
   mFormat = format;
   mMipMapLevels = 1;
   U32 size = cubemapFaceSize;
   while (size > 1)
   {
      size >>= 1;
      mMipMapLevels++;
   }
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalCubemapArray::updateTexture(const GFXCubemapHandle& cubemap, const U32 slot)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalCubemapArray::copyTo(GFXCubemapArray* pDstCubemap)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalCubemapArray::setToTexUnit(U32 tuNum)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXMetalTextureArray
//-----------------------------------------------------------------------------

GFXMetalTextureArray::GFXMetalTextureArray()
{
}

void GFXMetalTextureArray::init()
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalTextureArray::setToTexUnit(U32 tuNum)
{
   GFXMETAL_NOT_IMPLEMENTED();
}

void GFXMetalTextureArray::_setTexture(const GFXTexHandle& texture, U32 slot)
{
   GFXMETAL_NOT_IMPLEMENTED();
}
