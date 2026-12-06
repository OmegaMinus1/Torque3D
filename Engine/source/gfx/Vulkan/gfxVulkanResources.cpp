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
#include "gfx/Vulkan/gfxVulkanResources.h"

#include "gfx/bitmap/ddsFile.h"
#include "gfx/bitmap/gBitmap.h"
#include "core/util/safeDelete.h"

//-----------------------------------------------------------------------------
// Card profiler
//-----------------------------------------------------------------------------

GFXVulkanCardProfiler::GFXVulkanCardProfiler(const String& deviceName, const String& driverVersion, U32 videoMemoryMB)
   : mRendererString("Vulkan"),
     mDeviceName(deviceName),
     mDriverVersion(driverVersion),
     mVideoMemoryMB(videoMemoryMB)
{
}

void GFXVulkanCardProfiler::init()
{
   mCardDescription = mDeviceName;
   mChipSet = mDeviceName;
   mVersionString = mDriverVersion;
   mVideoMemory = mVideoMemoryMB;

   Parent::init();
}

//-----------------------------------------------------------------------------
// Textures
//-----------------------------------------------------------------------------

GFXVulkanTextureObject::GFXVulkanTextureObject(GFXDevice* device, GFXTextureProfile* profile)
   : GFXTextureObject(device, profile),
     mLockBuffer(NULL)
{
   mLockRect.pitch = 0;
   mLockRect.bits = NULL;
}

GFXVulkanTextureObject::~GFXVulkanTextureObject()
{
   delete[] mLockBuffer;
   kill();
}

GFXLockedRect* GFXVulkanTextureObject::lock(U32 mipLevel, RectI* inRect, U32 faceIndex)
{
   U32 width = getMax(1, mTextureSize.x >> mipLevel);
   U32 height = getMax(1, mTextureSize.y >> mipLevel);
   if (inRect)
   {
      width = inRect->extent.x;
      height = inRect->extent.y;
   }

   // Compressed formats report a small byte size; 4 bytes per texel covers
   // every format a caller writes into.
   const U32 bpp = getMax(getFormatByteSize(), (U32)4);

   delete[] mLockBuffer;
   mLockBuffer = new U8[width * height * bpp];
   mLockRect.pitch = width * bpp;
   mLockRect.bits = mLockBuffer;
   return &mLockRect;
}

void GFXVulkanTextureObject::unlock(U32 mipLevel, U32 faceIndex)
{
   delete[] mLockBuffer;
   mLockBuffer = NULL;
   mLockRect.bits = NULL;
}

GFXTextureObject* GFXVulkanTextureManager::_createTextureObject(U32 height, U32 width, U32 depth,
                                                                GFXFormat format, GFXTextureProfile* profile,
                                                                U32 numMipLevels, bool forceMips,
                                                                S32 antialiasLevel, U32 arraySize,
                                                                GFXTextureObject* inTex)
{
   GFXVulkanTextureObject* tex;
   if (inTex)
   {
      AssertFatal(dynamic_cast<GFXVulkanTextureObject*>(inTex), "GFXVulkanTextureManager - bad inTex type");
      tex = static_cast<GFXVulkanTextureObject*>(inTex);
   }
   else
   {
      tex = new GFXVulkanTextureObject(GFX, profile);
      tex->registerResourceWithDevice(GFX);
   }

   // 0 mips means the full chain.
   if (numMipLevels == 0)
   {
      numMipLevels = 1;
      for (U32 size = getMax(width, height); size > 1; size >>= 1)
         numMipLevels++;
   }

   tex->mTextureSize.set(width, height, depth);
   tex->mMipLevels = numMipLevels;
   tex->mFormat = format;
   tex->mArraySize = arraySize;
   tex->mAntialiasLevel = antialiasLevel;
   return tex;
}

void GFXVulkanCubemap::initStatic(GFXTexHandle* faces)
{
   AssertFatal(faces, "GFXVulkanCubemap::initStatic - no faces");
   mSize = faces[0].getWidth();
   mFormat = faces[0].getFormat();
   mMipMapLevels = faces[0]->getMipLevels();
}

void GFXVulkanCubemap::initStatic(DDSFile* dds)
{
   AssertFatal(dds, "GFXVulkanCubemap::initStatic - no DDS");
   mSize = dds->getWidth();
   mFormat = dds->getFormat();
   mMipMapLevels = dds->getMipLevels();
}

void GFXVulkanCubemap::initDynamic(U32 texSize, GFXFormat faceFormat, U32 mipLevels)
{
   mSize = texSize;
   mFormat = faceFormat;
   mMipMapLevels = mipLevels;
}

void GFXVulkanCubemapArray::init(GFXCubemapHandle* cubemaps, const U32 cubemapCount)
{
   AssertFatal(cubemaps && cubemapCount, "GFXVulkanCubemapArray::init - no cubemaps");
   mNumCubemaps = cubemapCount;
   mSize = cubemaps[0]->getSize();
   mFormat = cubemaps[0]->getFormat();
   mMipMapLevels = cubemaps[0]->getMipMapLevels();
}

void GFXVulkanCubemapArray::init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format)
{
   mNumCubemaps = cubemapCount;
   mSize = cubemapFaceSize;
   mFormat = format;
   mMipMapLevels = 1;
   for (U32 size = cubemapFaceSize; size > 1; size >>= 1)
      mMipMapLevels++;
}

GFXVulkanTextureTarget::GFXVulkanTextureTarget(bool genMips)
{
   mGenMips = genMips;
}

const Point2I GFXVulkanTextureTarget::getSize()
{
   for (U32 slot = Color0; slot < MaxRenderSlotId; slot++)
   {
      if (mTextures[slot].isValid())
         return mTextures[slot].getWidthHeight();
      if (mCubemaps[slot].isValid())
         return Point2I(mCubemaps[slot]->getSize(), mCubemaps[slot]->getSize());
   }
   if (mTextures[DepthStencil].isValid())
      return mTextures[DepthStencil].getWidthHeight();
   return Point2I(0, 0);
}

GFXFormat GFXVulkanTextureTarget::getFormat()
{
   if (mTextures[Color0].isValid())
      return mTextures[Color0].getFormat();
   if (mCubemaps[Color0].isValid())
      return mCubemaps[Color0]->getFormat();
   return GFXFormatR8G8B8A8;
}

void GFXVulkanTextureTarget::attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel, U32 zOffset, U32 faceIndex)
{
   // GFXTextureTarget::sDefaultDepthStencil is a marker meaning "the device's
   // own depth buffer", not a real texture.
   if (tex == GFXTextureTarget::sDefaultDepthStencil)
      tex = NULL;
   mTextures[slot] = tex;
   mCubemaps[slot] = NULL;
   invalidateState();
}

void GFXVulkanTextureTarget::attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel)
{
   mTextures[slot] = NULL;
   mCubemaps[slot] = tex;
   invalidateState();
}

//-----------------------------------------------------------------------------
// Buffers
//-----------------------------------------------------------------------------

GFXVulkanVertexBuffer::GFXVulkanVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                                             U32 vertexSize, GFXBufferType bufferType)
   : GFXVertexBuffer(device, numVerts, vertexFormat, vertexSize, bufferType),
     mLockBuffer(NULL)
{
}

GFXVulkanVertexBuffer::~GFXVulkanVertexBuffer()
{
   delete[] mLockBuffer;
}

void GFXVulkanVertexBuffer::lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr)
{
   const U32 count = vertexEnd > vertexStart ? vertexEnd - vertexStart : 1;
   delete[] mLockBuffer;
   mLockBuffer = new U8[count * mVertexSize];
   *vertexPtr = mLockBuffer;
   lockedVertexStart = vertexStart;
   lockedVertexEnd = vertexEnd;
}

void GFXVulkanVertexBuffer::unlock()
{
   delete[] mLockBuffer;
   mLockBuffer = NULL;
   lockedVertexStart = 0;
   lockedVertexEnd = 0;
}

GFXVulkanPrimitiveBuffer::GFXVulkanPrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount,
                                                   GFXBufferType bufferType)
   : GFXPrimitiveBuffer(device, indexCount, primitiveCount, bufferType),
     mLockBuffer(NULL)
{
}

GFXVulkanPrimitiveBuffer::~GFXVulkanPrimitiveBuffer()
{
   delete[] mLockBuffer;
}

void GFXVulkanPrimitiveBuffer::lock(U32 indexStart, U32 indexEnd, void** indexPtr)
{
   const U32 count = indexEnd > indexStart ? indexEnd - indexStart : 1;
   delete[] mLockBuffer;
   mLockBuffer = new U16[count];
   *indexPtr = mLockBuffer;
}

void GFXVulkanPrimitiveBuffer::unlock()
{
   delete[] mLockBuffer;
   mLockBuffer = NULL;
}

//-----------------------------------------------------------------------------
// Shaders
//-----------------------------------------------------------------------------

GFXVulkanShaderConstBuffer::GFXVulkanShaderConstBuffer(GFXVulkanShader* shader)
   : mShader(shader)
{
}

GFXVulkanShaderConstBuffer::~GFXVulkanShaderConstBuffer()
{
}

GFXShader* GFXVulkanShaderConstBuffer::getShader()
{
   return mShader;
}

GFXVulkanShader::~GFXVulkanShader()
{
   for (Map<String, GFXVulkanShaderConstHandle*>::Iterator it = mHandles.begin(); it != mHandles.end(); ++it)
      delete it->value;
}

GFXShaderConstBufferRef GFXVulkanShader::allocConstBuffer()
{
   return new GFXVulkanShaderConstBuffer(this);
}

GFXShaderConstHandle* GFXVulkanShader::getShaderConstHandle(const String& name)
{
   Map<String, GFXVulkanShaderConstHandle*>::Iterator it = mHandles.find(name);
   if (it != mHandles.end())
      return it->value;

   GFXVulkanShaderConstHandle* handle = new GFXVulkanShaderConstHandle(name);
   mHandles.insert(name, handle);
   return handle;
}
