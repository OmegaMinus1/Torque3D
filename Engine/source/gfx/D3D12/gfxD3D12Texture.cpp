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
#include "gfx/D3D12/gfxD3D12Texture.h"
#include "gfx/D3D12/gfxD3D12Utils.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxFormatUtils.h"
#include "gfx/bitmap/gBitmap.h"
#include "gfx/bitmap/ddsFile.h"

//-----------------------------------------------------------------------------
// GFXD3D12TextureObject
//-----------------------------------------------------------------------------

GFXD3D12TextureObject::GFXD3D12TextureObject(GFXDevice* device, GFXTextureProfile* profile)
   : GFXTextureObject(device, profile),
     mLocked(false)
{
   mLockRect.pitch = 0;
   mLockRect.bits = NULL;
}

GFXD3D12TextureObject::~GFXD3D12TextureObject()
{
   kill();
}

GFXLockedRect* GFXD3D12TextureObject::lock(U32 mipLevel, RectI* inRect, U32 faceIndex)
{
   AssertFatal(!mLocked, "GFXD3D12TextureObject::lock - already locked");

   // A scratch buffer the size of the locked region, so callers can write
   // their texels. Milestone 2 replaces it with an upload-heap allocation
   // that unlock() copies into the texture.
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

void GFXD3D12TextureObject::unlock(U32 mipLevel, U32 faceIndex)
{
   AssertFatal(mLocked, "GFXD3D12TextureObject::unlock - not locked");
   mLocked = false;
   mLockRect.bits = NULL;
   GFXD3D12_NOT_IMPLEMENTED();
}

bool GFXD3D12TextureObject::copyToBmp(GBitmap* bmp)
{
   GFXD3D12_NOT_IMPLEMENTED();
   return false;
}

void GFXD3D12TextureObject::updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12TextureObject::copyTo(GFXTextureObject* dstTex)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12TextureObject::generateMipMaps()
{
   GFXD3D12_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXD3D12TextureManager
//-----------------------------------------------------------------------------

GFXD3D12TextureManager::GFXD3D12TextureManager()
{
}

GFXD3D12TextureManager::~GFXD3D12TextureManager()
{
}

GFXTextureObject* GFXD3D12TextureManager::_createTextureObject(U32 height, U32 width, U32 depth, GFXFormat format,
                                                               GFXTextureProfile* profile, U32 numMipLevels,
                                                               bool forceMips, S32 antialiasLevel,
                                                               U32 arraySize, GFXTextureObject* inTex)
{
   GFXD3D12TextureObject* tex;
   if (inTex)
   {
      AssertFatal(dynamic_cast<GFXD3D12TextureObject*>(inTex), "GFXD3D12TextureManager::_createTextureObject - bad inTex type");
      tex = static_cast<GFXD3D12TextureObject*>(inTex);
   }
   else
   {
      tex = new GFXD3D12TextureObject(GFX, profile);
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

bool GFXD3D12TextureManager::_loadTexture(GFXTextureObject* texture, DDSFile* dds)
{
   GFXD3D12_NOT_IMPLEMENTED();
   return true;
}

bool GFXD3D12TextureManager::_loadTexture(GFXTextureObject* texture, GBitmap* bmp)
{
   GFXD3D12_NOT_IMPLEMENTED();
   return true;
}

bool GFXD3D12TextureManager::_loadTexture(GFXTextureObject* texture, void* raw)
{
   GFXD3D12_NOT_IMPLEMENTED();
   return true;
}

bool GFXD3D12TextureManager::_refreshTexture(GFXTextureObject* texture)
{
   GFXD3D12_NOT_IMPLEMENTED();
   return true;
}

bool GFXD3D12TextureManager::_freeTexture(GFXTextureObject* texture, bool zombify)
{
   // Nothing on the GPU to free yet.
   return true;
}

//-----------------------------------------------------------------------------
// GFXD3D12Cubemap
//-----------------------------------------------------------------------------

GFXD3D12Cubemap::GFXD3D12Cubemap()
   : mSize(0),
     mFormat(GFXFormatR8G8B8A8)
{
}

GFXD3D12Cubemap::~GFXD3D12Cubemap()
{
}

void GFXD3D12Cubemap::initStatic(GFXTexHandle* faces)
{
   AssertFatal(faces, "GFXD3D12Cubemap::initStatic - no faces");
   if (faces[0].isValid())
   {
      mSize = faces[0]->getWidth();
      mFormat = faces[0]->getFormat();
      mMipMapLevels = faces[0]->getMipLevels();
   }
   mInitialized = true;
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Cubemap::initStatic(DDSFile* dds)
{
   AssertFatal(dds, "GFXD3D12Cubemap::initStatic - no DDS");
   mSize = dds->getWidth();
   mFormat = dds->getFormat();
   mMipMapLevels = dds->getMipLevels();
   mInitialized = true;
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Cubemap::initDynamic(U32 texSize, GFXFormat faceFormat, U32 mipLevels)
{
   mSize = texSize;
   mFormat = faceFormat;
   mMipMapLevels = mipLevels ? mipLevels : 1;
   mInitialized = true;
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Cubemap::generateMipMaps()
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Cubemap::setToTexUnit(U32 tuNum)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXD3D12CubemapArray
//-----------------------------------------------------------------------------

GFXD3D12CubemapArray::GFXD3D12CubemapArray()
{
}

GFXD3D12CubemapArray::~GFXD3D12CubemapArray()
{
}

void GFXD3D12CubemapArray::init(GFXCubemapHandle* cubemaps, const U32 cubemapCount)
{
   AssertFatal(cubemaps && cubemapCount, "GFXD3D12CubemapArray::init - no cubemaps");
   mNumCubemaps = cubemapCount;
   mSize = cubemaps[0]->getSize();
   mFormat = cubemaps[0]->getFormat();
   mMipMapLevels = cubemaps[0]->getMipMapLevels();
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12CubemapArray::init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format)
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
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12CubemapArray::updateTexture(const GFXCubemapHandle& cubemap, const U32 slot)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12CubemapArray::copyTo(GFXCubemapArray* pDstCubemap)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12CubemapArray::setToTexUnit(U32 tuNum)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXD3D12TextureArray
//-----------------------------------------------------------------------------

GFXD3D12TextureArray::GFXD3D12TextureArray()
{
}

void GFXD3D12TextureArray::init()
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12TextureArray::setToTexUnit(U32 tuNum)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12TextureArray::_setTexture(const GFXTexHandle& texture, U32 slot)
{
   GFXD3D12_NOT_IMPLEMENTED();
}
