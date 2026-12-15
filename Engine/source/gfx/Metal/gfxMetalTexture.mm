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
#include "gfx/Metal/gfxMetalTexture.h"
#include "gfx/Metal/gfxMetalDevice.h"
#include "gfx/Metal/gfxMetalUtils.h"
#include "gfx/gfxDevice.h"
#include "gfx/bitmap/gBitmap.h"
#include "gfx/bitmap/ddsFile.h"
#include "console/console.h"

static GFXMetalDevice* metalDevice()
{
   return static_cast<GFXMetalDevice*>(GFX);
}

static U32 fullMipChain(U32 size)
{
   U32 levels = 1;
   for (; size > 1; size >>= 1)
      levels++;
   return levels;
}

/// Packs rows of texels as Metal takes them: 24-bit RGB expanded to RGBA8.
/// Returns data itself when nothing needs changing.
static const U8* packRows(GFXFormat format, const U8* data, U32 srcRowPitch, U32 w, U32 rows, U32 slices,
                          Vector<U8>& scratch, U32& outRowPitch)
{
   const GFXMetalFormatInfo& info = GFXMetalGetFormat(format);
   outRowPitch = GFXMetalGetRowPitch(format, w);
   if (!info.expandRGB)
   {
      if (srcRowPitch == 0)
         srcRowPitch = outRowPitch;
      if (srcRowPitch == outRowPitch)
         return data;
   }
   else if (srcRowPitch == 0)
      srcRowPitch = w * 3;

   scratch.setSize(outRowPitch * rows * slices);
   for (U32 row = 0; row < rows * slices; row++)
   {
      const U8* src = data + row * srcRowPitch;
      U8* dst = scratch.address() + row * outRowPitch;
      if (info.expandRGB)
      {
         for (U32 i = 0; i < w; i++)
         {
            dst[i * 4 + 0] = src[i * 3 + 0];
            dst[i * 4 + 1] = src[i * 3 + 1];
            dst[i * 4 + 2] = src[i * 3 + 2];
            dst[i * 4 + 3] = 255;
         }
      }
      else
         dMemcpy(dst, src, getMin(srcRowPitch, outRowPitch));
   }
   return scratch.address();
}

//-----------------------------------------------------------------------------
// GFXMetalTextureObject
//-----------------------------------------------------------------------------

GFXMetalTextureObject::GFXMetalTextureObject(GFXDevice* device, GFXTextureProfile* profile)
   : GFXTextureObject(device, profile),
     mNative(new GFXMetalTextureNative()),
     mLockBuffer(NULL)
{
   mLockRect.pitch = 0;
   mLockRect.bits = NULL;
}

GFXMetalTextureObject::~GFXMetalTextureObject()
{
   delete[] mLockBuffer;
   // kill() frees the texture through the manager, which reads mNative.
   kill();
   delete mNative;
}

void GFXMetalTextureObject::upload(U32 mip, U32 slice, const U8* data, U32 srcRowPitch, U32 x, U32 y, U32 w, U32 h,
                                   U32 depth)
{
   id<MTLTexture> texture = mNative->texture;
   if (!texture || !data || mip >= texture.mipmapLevelCount)
      return;

   const U32 levelW = getMax(1U, (U32)texture.width >> mip);
   const U32 levelH = getMax(1U, (U32)texture.height >> mip);
   if (w == 0) w = levelW;
   if (h == 0) h = levelH;
   depth = getMax(depth, 1U);

   Vector<U8> scratch;
   U32 rowPitch;
   const U32 rows = GFXMetalGetRowCount(mFormat, h);
   const U8* packed = packRows(mFormat, data, srcRowPitch, w, rows, depth, scratch, rowPitch);
   const MTLRegion region = MTLRegionMake3D(x, y, 0, w, h, depth);
   const U32 sliceBytes = rowPitch * rows;

   if (mNative->shared)
   {
      // On the CPU, now. A frame the GPU is still drawing may read the old
      // texels or the new, as when D3D11 maps a texture it is using.
      [texture replaceRegion:region mipmapLevel:mip slice:slice withBytes:packed
                 bytesPerRow:rowPitch bytesPerImage:(depth > 1 ? sliceBytes : 0)];
      return;
   }

   // Private: through frame memory and a copy before the frame's drawing.
   GFXMetalTransient staging = GFXMetalAllocTransient(sliceBytes * depth, 16);
   dMemcpy(staging.ptr, packed, sliceBytes * depth);
   [GFXMetalUploadEncoder() copyFromBuffer:staging.buffer sourceOffset:staging.offset
                         sourceBytesPerRow:rowPitch sourceBytesPerImage:sliceBytes
                                sourceSize:MTLSizeMake(w, h, depth)
                                 toTexture:texture destinationSlice:slice destinationLevel:mip
                         destinationOrigin:MTLOriginMake(x, y, 0)];
}

GFXLockedRect* GFXMetalTextureObject::lock(U32 mipLevel, RectI* inRect, U32 faceIndex)
{
   const U32 levelW = getMax(1, mTextureSize.x >> mipLevel);
   const U32 levelH = getMax(1, mTextureSize.y >> mipLevel);
   if (inRect)
      mLockArea = *inRect;
   else
      mLockArea.set(0, 0, levelW, levelH);

   // The caller writes in the texture's own format (3 bytes for RGB).
   const GFXMetalFormatInfo& info = GFXMetalGetFormat(mFormat);
   const U32 pitch = info.blockBytes ? GFXMetalGetRowPitch(mFormat, mLockArea.extent.x)
                                     : mLockArea.extent.x * (info.expandRGB ? 3 : getMax(info.texelBytes, 1U));
   const U32 rows = GFXMetalGetRowCount(mFormat, mLockArea.extent.y);

   delete[] mLockBuffer;
   mLockBuffer = new U8[pitch * rows];
   mLockRect.pitch = pitch;
   mLockRect.bits = mLockBuffer;
   return &mLockRect;
}

void GFXMetalTextureObject::unlock(U32 mipLevel, U32 faceIndex)
{
   if (mLockBuffer)
      upload(mipLevel, faceIndex, mLockBuffer, mLockRect.pitch, mLockArea.point.x, mLockArea.point.y,
             mLockArea.extent.x, mLockArea.extent.y);
   delete[] mLockBuffer;
   mLockBuffer = NULL;
   mLockRect.bits = NULL;
}

bool GFXMetalTextureObject::copyToBmp(GBitmap* bmp)
{
   id<MTLTexture> texture = mNative->texture;
   if (!bmp || !texture)
      return false;
   PROFILE_SCOPE(GFXMetalTextureObject_copyToBmp);

   // The formats GL and D3D11 read back.
   const bool fp16 = mFormat == GFXFormatR16G16B16A16F;
   if (!fp16 && mFormat != GFXFormatR8G8B8A8 && mFormat != GFXFormatR8G8B8A8_LINEAR_FORCE &&
       mFormat != GFXFormatR8G8B8A8_SRGB && mFormat != GFXFormatR8G8B8 && mFormat != GFXFormatB8G8R8A8)
   {
      Con::errorf("GFXMetalTextureObject::copyToBmp - unsupported source format %d", (S32)mFormat);
      return false;
   }
   if (bmp->getWidth() != getWidth() || bmp->getHeight() != getHeight())
   {
      Con::errorf("GFXMetalTextureObject::copyToBmp - size mismatch");
      return false;
   }

   const U32 faces = (texture.textureType == MTLTextureTypeCube && bmp->getNumFaces() == 6) ? 6 : 1;
   const U32 mips = getMin((U32)texture.mipmapLevelCount, bmp->getNumMipLevels());
   const U32 srcBpp = GFXMetalGetFormat(mFormat).texelBytes;
   const U32 dstBpp = GFXFormat_getByteSize(bmp->getFormat());
   const bool bgra = texture.pixelFormat == MTLPixelFormatBGRA8Unorm || texture.pixelFormat == MTLPixelFormatBGRA8Unorm_sRGB;
   bmp->setHasTransparency(mHasTransparency);

   Vector<U8> data;
   for (U32 mip = 0; mip < mips; mip++)
      for (U32 face = 0; face < faces; face++)
      {
         const U32 w = bmp->getWidth(mip), h = bmp->getHeight(mip);
         if (!GFXMetalReadTexture(texture, mip, face, w, h, srcBpp, data))
            return false;
         const U8* src = data.address();
         U8* dst = bmp->getWritableBits(mip, face);
         if (!dst)
            continue;
         const U32 pixels = w * h;
         if (fp16 || (srcBpp == dstBpp && !bgra))
         {
            dMemcpy(dst, src, pixels * getMin(srcBpp, dstBpp));
            continue;
         }
         for (U32 i = 0; i < pixels; i++, src += srcBpp, dst += dstBpp)
         {
            dst[0] = src[bgra ? 2 : 0];
            dst[1] = src[1];
            dst[2] = src[bgra ? 0 : 2];
            if (dstBpp >= 4)
               dst[3] = src[3];
         }
      }
   return true;
}

void GFXMetalTextureObject::updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face)
{
   // Slices as the D3D11 and Vulkan devices pick them: the face indexes
   // cube maps, the slot indexes arrays; a plain 2D source is slice 0.
   GFXMetalTextureObject* src = static_cast<GFXMetalTextureObject*>(texHandle.getPointer());
   id<MTLTexture> from = src ? src->mNative->texture : nil;
   id<MTLTexture> to = mNative->texture;
   if (!from || !to)
      return;
   auto isCube = [](id<MTLTexture> t) {
      return t.textureType == MTLTextureTypeCube || t.textureType == MTLTextureTypeCubeArray;
   };
   const bool srcCube = isCube(from), dstCube = isCube(to);
   const U32 srcArray = (U32)from.arrayLength, dstArray = (U32)to.arrayLength;
   const U32 startFace = face >= 0 ? U32(face) : 0;
   const U32 endFace = face >= 0 ? U32(face) + 1 : (srcCube ? 6 : 1);
   for (U32 f = startFace; f < endFace; f++)
   {
      const U32 srcSlice = srcCube ? (srcArray > 1 ? f + slot * 6 : f) : (srcArray > 1 ? f + slot : 0);
      const U32 dstSlice = dstCube ? (dstArray > 1 ? f + slot * 6 : f) : (dstArray > 1 ? f + slot : 0);
      GFXMetalCopySlices(src, srcSlice, this, dstSlice, 1);
   }
}

bool GFXMetalCopySlices(GFXMetalTextureObject* src, U32 fromSlice, GFXMetalTextureObject* dst, U32 toSlice,
                        U32 sliceCount)
{
   id<MTLTexture> from = src ? src->getNative()->texture : nil;
   id<MTLTexture> to = dst ? dst->getNative()->texture : nil;
   if (!from || !to)
      return false;
   auto slices = [](id<MTLTexture> t) {
      const bool cube = t.textureType == MTLTextureTypeCube || t.textureType == MTLTextureTypeCubeArray;
      return (U32)t.arrayLength * (cube ? 6 : 1);
   };
   if (from.pixelFormat != to.pixelFormat || from.width != to.width || from.height != to.height ||
       fromSlice + sliceCount > slices(from) || toSlice + sliceCount > slices(to))
   {
      Con::errorf("Metal: can't copy between textures of different formats or sizes (%ux%u format %u into %ux%u "
                  "format %u)", (U32)from.width, (U32)from.height, (U32)from.pixelFormat, (U32)to.width,
                  (U32)to.height, (U32)to.pixelFormat);
      return false;
   }
   const U32 mips = (U32)std::min(from.mipmapLevelCount, to.mipmapLevelCount);
   // A texture the GPU draws into (a baked probe) is copied after what this
   // frame has drawn; loaded textures before the frame's drawing.
   id<MTLBlitCommandEncoder> blit =
      from.storageMode == MTLStorageModeShared ? GFXMetalUploadEncoder() : GFXMetalFrameBlitEncoder();
   [blit copyFromTexture:from sourceSlice:fromSlice sourceLevel:0 toTexture:to
                           destinationSlice:toSlice destinationLevel:0 sliceCount:sliceCount levelCount:mips];
   return true;
}

void GFXMetalTextureObject::copyTo(GFXTextureObject* dstTex)
{
   GFXMetalTextureObject* dst = static_cast<GFXMetalTextureObject*>(dstTex);
   if (!dst || !dst->mNative->texture || !mNative->texture)
      return;
   id<MTLTexture> from = mNative->texture, to = dst->mNative->texture;
   if (from.width != to.width || from.height != to.height || from.pixelFormat != to.pixelFormat)
   {
      Con::errorf("GFXMetalTextureObject::copyTo - the textures differ in size or format");
      return;
   }
   const U32 slices = (U32)std::min(from.arrayLength * (from.textureType == MTLTextureTypeCube ? 6 : 1),
                                  to.arrayLength * (to.textureType == MTLTextureTypeCube ? 6 : 1));
   const U32 mips = (U32)std::min(from.mipmapLevelCount, to.mipmapLevelCount);
   [GFXMetalFrameBlitEncoder() copyFromTexture:from sourceSlice:0 sourceLevel:0 toTexture:to
                              destinationSlice:0 destinationLevel:0 sliceCount:slices levelCount:mips];
}

void GFXMetalTextureObject::generateMipMaps()
{
   id<MTLTexture> texture = mNative->texture;
   if (!texture || texture.mipmapLevelCount < 2 || GFXMetalGetFormat(mFormat).blockBytes)
      return;
   // After whatever this frame drew into it, as D3D11's GenerateMips.
   [GFXMetalFrameBlitEncoder() generateMipmapsForTexture:texture];
}

//-----------------------------------------------------------------------------
// GFXMetalTextureManager
//-----------------------------------------------------------------------------

GFXMetalTextureManager::GFXMetalTextureManager()
{
}

GFXMetalTextureManager::~GFXMetalTextureManager()
{
   // As the D3D11 and Vulkan managers do: destroy the table now, so texture
   // objects still alive don't call back into a half-destroyed manager.
   SAFE_DELETE_ARRAY(mHashTable);
}

void GFXMetalTextureManager::createTexture(GFXMetalTextureObject* tex, U32 height, U32 width, U32 depth,
                                           GFXFormat format, U32 numMipLevels, U32 arraySize, bool forceArray)
{
   GFXTextureProfile* profile = tex->mProfile;
   GFXMetalReleaseBindless(tex);
   tex->mNative->texture = nil;

   GFXMetalFormatInfo info = GFXMetalGetFormat(format);
   if (info.format == MTLPixelFormatInvalid)
   {
      Con::errorf("GFXMetalTextureManager - format %d isn't supported ('%s'); using RGBA8", (S32)format,
                  profile ? profile->getName().c_str() : "");
      format = GFXFormatR8G8B8A8;
      info = GFXMetalGetFormat(format);
   }

   const bool renderTarget = profile && profile->isRenderTarget();
   const bool depthTarget = (profile && profile->isZTarget()) || info.isDepth;
   const bool cube = tex->isCubeMap();
   arraySize = getMax(arraySize, 1U);

   if (numMipLevels == 0)
      numMipLevels = depth > 0 ? fullMipChain(getMax(width, getMax(height, depth))) : fullMipChain(getMax(width, height));
   // Depth buffers and block formats too small for a block per level don't mip.
   if (depthTarget)
      numMipLevels = 1;

   MTLTextureDescriptor* desc = [MTLTextureDescriptor new];
   desc.pixelFormat = info.format;
   desc.width = getMax(width, 1U);
   desc.height = getMax(height, 1U);
   desc.mipmapLevelCount = numMipLevels;
   if (depth > 0)
   {
      desc.textureType = MTLTextureType3D;
      desc.depth = depth;
   }
   else if (cube)
   {
      desc.textureType = (arraySize > 1 || forceArray) ? MTLTextureTypeCubeArray : MTLTextureTypeCube;
      desc.arrayLength = arraySize;
   }
   else if (arraySize > 1 || forceArray)
   {
      desc.textureType = MTLTextureType2DArray;
      desc.arrayLength = arraySize;
   }
   else
      desc.textureType = MTLTextureType2D;

   desc.usage = MTLTextureUsageShaderRead;
   if (renderTarget || depthTarget)
      desc.usage |= MTLTextureUsageRenderTarget;
   if (profile && profile->isUnorderedAccess())
      desc.usage |= MTLTextureUsageShaderWrite;
   // Mip generation renders on some GPUs; sampled-only textures of colour
   // formats may have it.
   if (numMipLevels > 1 && !info.blockBytes && !depthTarget)
      desc.usage |= MTLTextureUsageRenderTarget;

   const bool shared = !renderTarget && !depthTarget;
   desc.storageMode = shared ? MTLStorageModeShared : MTLStorageModePrivate;
   desc.swizzle = info.swizzle;

   id<MTLDevice> device = metalDevice()->getNative()->device;
   tex->mNative->texture = [device newTextureWithDescriptor:desc];
   tex->mNative->shared = shared;

   // An antialias level on a 2D render target: passes draw into a
   // multisampled texture of the nearest supported count, resolved into
   // this one (GFXMetalTextureTarget::resolve), as on Vulkan.
   tex->mNative->msaa = nil;
   if (tex->mAntialiasLevel > 1 && desc.textureType == MTLTextureType2D && (renderTarget || depthTarget))
   {
      U32 count = 1;
      while ((count << 1) <= (U32)tex->mAntialiasLevel && (count << 1) <= 8 &&
             [device supportsTextureSampleCount:count << 1])
         count <<= 1;
      if (count > 1)
      {
         MTLTextureDescriptor* ms = [MTLTextureDescriptor new];
         ms.textureType = MTLTextureType2DMultisample;
         ms.pixelFormat = info.format;
         ms.width = desc.width;
         ms.height = desc.height;
         ms.sampleCount = count;
         ms.usage = MTLTextureUsageRenderTarget;
         ms.storageMode = MTLStorageModePrivate;
         tex->mNative->msaa = [device newTextureWithDescriptor:ms];
         tex->mNative->msaa.label = @"Multisampled target";
      }
   }
   if (!tex->mNative->texture)
      Con::errorf("GFXMetalTextureManager - could not make a %ux%u texture of format %d ('%s')", width, height,
                  (S32)format, profile ? profile->getName().c_str() : "");
   else if (profile)
      tex->mNative->texture.label = @(profile->getName().c_str());

   tex->mTextureSize.set(width, height, depth);
   tex->mMipLevels = numMipLevels;
   tex->mFormat = format;
   tex->mArraySize = arraySize;

   // In the bindless table, as on Vulkan: 2D textures and cube maps that
   // shaders sample.
   id<MTLTexture> made = tex->mNative->texture;
   if (made && !depthTarget && (made.textureType == MTLTextureType2D || made.textureType == MTLTextureTypeCube))
   {
      tex->mNative->bindlessCube = made.textureType == MTLTextureTypeCube;
      tex->mNative->bindless = metalDevice()->registerBindless((__bridge void*)made, tex->mNative->bindlessCube);
   }
}

void GFXMetalReleaseBindless(GFXMetalTextureObject* tex)
{
   GFXMetalTextureNative* native = tex->getNative();
   if (native->bindless != U32_MAX && GFX)
      metalDevice()->releaseBindless(native->bindless, native->bindlessCube, (__bridge void*)native->texture);
   native->bindless = U32_MAX;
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

   tex->mProfile = profile;
   tex->mAntialiasLevel = antialiasLevel;
   createTexture(tex, height, width, depth, format, numMipLevels, arraySize);
   return tex;
}

bool GFXMetalTextureManager::_loadTexture(GFXTextureObject* aTexture, GBitmap* bmp)
{
   PROFILE_SCOPE(GFXMetalTextureManager_loadTextureBitmap);
   GFXMetalTextureObject* texture = static_cast<GFXMetalTextureObject*>(aTexture);
   id<MTLTexture> mtl = texture->getNative()->texture;
   if (!mtl)
      return false;

   const bool isCube = texture->isCubeMap() && bmp->getNumFaces() > 1;
   const U32 numFaces = isCube ? 6 : 1;
   const GFXMetalFormatInfo& info = GFXMetalGetFormat(texture->mFormat);

   // As on Vulkan: an uncompressed bitmap's top level is uploaded and the
   // rest built on the GPU, as GL and D3D11 do (a bitmap may carry levels it
   // never filled).
   U32 levels = getMin(bmp->getNumMipLevels(), (U32)mtl.mipmapLevelCount);
   if (levels > 1 && !info.blockBytes)
      levels = 1;

   for (U32 face = 0; face < numFaces; face++)
      for (U32 mip = 0; mip < levels; mip++)
      {
         const U32 w = bmp->getWidth(mip);
         const U32 h = bmp->getHeight(mip);
         const U32 srcPitch = info.blockBytes ? 0 : w * bmp->getBytesPerPixel();
         texture->upload(mip, face, bmp->getBits(mip, face), srcPitch, 0, 0, w, h);
      }

   if (levels < mtl.mipmapLevelCount && !info.blockBytes)
      [GFXMetalUploadEncoder() generateMipmapsForTexture:mtl];
   return true;
}

// Uncompressed 32-bit DDS data in these formats is stored B,G,R,A in memory
// (A8R8G8B8 loads as GFXFormatR8G8B8A8, which is BGRA on D3D), while the
// texture is RGBA8: swap red and blue as GL and Vulkan do.
static bool ddsNeedsRedBlueSwap(GFXFormat fmt)
{
   return fmt == GFXFormatR8G8B8A8 || fmt == GFXFormatR8G8B8X8 || fmt == GFXFormatR8G8B8A8_SRGB ||
          fmt == GFXFormatR8G8B8A8_LINEAR_FORCE || fmt == GFXFormatB8G8R8A8;
}

static const U8* ddsLevelData(DDSFile* dds, U32 face, U32 mip, Vector<U8>& swapped)
{
   const U8* data = dds->mSurfaces[face]->mMips[mip];
   if (!ddsNeedsRedBlueSwap(dds->getFormat()) || dds->mBytesPerPixel != 4)
      return data;
   const U32 bytes = dds->getSurfaceSize(mip);
   swapped.setSize(bytes);
   for (U32 i = 0; i + 3 < bytes; i += 4)
   {
      swapped[i] = data[i + 2];
      swapped[i + 1] = data[i + 1];
      swapped[i + 2] = data[i];
      swapped[i + 3] = data[i + 3];
   }
   return swapped.address();
}

bool GFXMetalTextureManager::_loadTexture(GFXTextureObject* aTexture, DDSFile* dds)
{
   PROFILE_SCOPE(GFXMetalTextureManager_loadTextureDDS);
   GFXMetalTextureObject* texture = static_cast<GFXMetalTextureObject*>(aTexture);
   id<MTLTexture> mtl = texture->getNative()->texture;
   if (!mtl)
      return false;

   const bool isCube = texture->isCubeMap() && dds->isCubemap();
   const U32 numFaces = isCube ? 6 : 1;
   const U32 levels = getMin(dds->getMipLevels() ? dds->getMipLevels() : 1, (U32)mtl.mipmapLevelCount);

   Vector<U8> swapped;
   for (U32 face = 0; face < numFaces && face < (U32)dds->mSurfaces.size(); face++)
      for (U32 mip = 0; mip < levels && mip < (U32)dds->mSurfaces[face]->mMips.size(); mip++)
         texture->upload(mip, face, ddsLevelData(dds, face, mip, swapped), 0, 0, 0, 0, 0);

   if (levels < mtl.mipmapLevelCount && !GFXMetalGetFormat(texture->mFormat).blockBytes)
      [GFXMetalUploadEncoder() generateMipmapsForTexture:mtl];
   return true;
}

bool GFXMetalTextureManager::_loadTexture(GFXTextureObject* aTexture, void* raw)
{
   PROFILE_SCOPE(GFXMetalTextureManager_loadTextureRaw);
   GFXMetalTextureObject* texture = static_cast<GFXMetalTextureObject*>(aTexture);

   // Only volume textures come through here, as on D3D11.
   if (!texture->getNative()->texture || texture->getDepth() < 1)
      return false;
   texture->upload(0, 0, (const U8*)raw, 0, 0, 0, texture->getWidth(), texture->getHeight(), texture->getDepth());
   return true;
}

bool GFXMetalTextureManager::_refreshTexture(GFXTextureObject* texture)
{
   GFXMetalTextureObject* realTex = static_cast<GFXMetalTextureObject*>(texture);

   if (texture->mProfile->doStoreBitmap())
   {
      if (texture->mBitmap)
         _loadTexture(texture, texture->mBitmap);
      if (texture->mDDS)
         _loadTexture(texture, texture->mDDS);
   }
   if (texture->mProfile->isRenderTarget() || texture->mProfile->isDynamic() || texture->mProfile->isZTarget())
      createTexture(realTex, texture->getHeight(), texture->getWidth(), texture->getDepth(), texture->mFormat,
                    texture->mMipLevels, texture->mArraySize);
   return true;
}

bool GFXMetalTextureManager::_freeTexture(GFXTextureObject* texture, bool zombify)
{
   // Frames still on the GPU keep their own reference to the texture.
   GFXMetalReleaseBindless(static_cast<GFXMetalTextureObject*>(texture));
   static_cast<GFXMetalTextureObject*>(texture)->getNative()->texture = nil;
   static_cast<GFXMetalTextureObject*>(texture)->getNative()->msaa = nil;
   return true;
}

//-----------------------------------------------------------------------------
// GFXMetalCubemap
//-----------------------------------------------------------------------------

/// A texture object a cube map or array owns, outside the manager's lists.
/// The caller counts it in its profile's stats once it is made
/// (GFXTextureProfile::updateStatsForCreation), as the manager does for its
/// own: freeing it takes it off them.
static GFXMetalTextureObject* newOwnedTexture(GFXTextureProfile* profile)
{
   GFXMetalTextureObject* tex = new GFXMetalTextureObject(GFX, profile);
   tex->registerResourceWithDevice(GFX);
   return tex;
}

GFXMetalCubemap::GFXMetalCubemap()
   : mSize(0),
     mFormat(GFXFormatR8G8B8A8)
{
   mMipMapLevels = 0;
}

GFXMetalCubemap::~GFXMetalCubemap()
{
}

void GFXMetalCubemap::_create(U32 size, GFXFormat format, U32 mipLevels, bool renderTarget)
{
   mSize = size;
   mFormat = format;
   mMipMapLevels = mipLevels ? mipLevels : fullMipChain(size);

   GFXTextureProfile* profile = renderTarget ? &GFXCubemapRenderTargetProfile : &GFXCubemapStaticTextureProfile;
   GFXMetalTextureObject* tex = newOwnedTexture(profile);
   GFXMetalTextureManager::createTexture(tex, size, size, 0, format, mMipMapLevels, 1);
   GFXTextureProfile::updateStatsForCreation(tex);
   mTexture = tex;
   mInitialized = tex->getNative()->texture != nil;
}

void GFXMetalCubemap::initStatic(GFXTexHandle* faces)
{
   AssertFatal(faces && faces[0], "GFXMetalCubemap::initStatic - no faces");
   GFXMetalTextureObject* first = static_cast<GFXMetalTextureObject*>(faces[0].getPointer());
   _create(first->getWidth(), first->getFormat(), first->getMipLevels(), false);
   if (!mInitialized)
      return;

   id<MTLTexture> cube = getTexture()->getNative()->texture;
   id<MTLBlitCommandEncoder> blit = GFXMetalUploadEncoder();
   for (U32 face = 0; face < 6; face++)
   {
      GFXMetalTextureObject* tex = static_cast<GFXMetalTextureObject*>(faces[face].getPointer());
      id<MTLTexture> src = tex ? tex->getNative()->texture : nil;
      if (!src || src.pixelFormat != cube.pixelFormat || src.width != cube.width)
         continue;
      const U32 mips = (U32)std::min(src.mipmapLevelCount, cube.mipmapLevelCount);
      [blit copyFromTexture:src sourceSlice:0 sourceLevel:0 toTexture:cube destinationSlice:face destinationLevel:0
                 sliceCount:1 levelCount:mips];
   }
}

void GFXMetalCubemap::initStatic(DDSFile* dds)
{
   AssertFatal(dds && dds->isCubemap(), "GFXMetalCubemap::initStatic - not a cubemap DDS");
   _create(dds->getWidth(), dds->getFormat(), getMax(dds->getMipLevels(), 1U), false);
   if (!mInitialized)
      return;

   Vector<U8> swapped;
   for (U32 i = 0; i < 6 && i < (U32)dds->mSurfaces.size(); i++)
   {
      const U32 face = zUpFaceIndex(i);
      for (U32 mip = 0; mip < mMipMapLevels && mip < (U32)dds->mSurfaces[i]->mMips.size(); mip++)
         getTexture()->upload(mip, face, ddsLevelData(dds, i, mip, swapped), 0, 0, 0, 0, 0);
   }
}

void GFXMetalCubemap::initDynamic(U32 texSize, GFXFormat faceFormat, U32 mipLevels)
{
   _create(texSize, faceFormat, mipLevels, true);
}

void GFXMetalCubemap::generateMipMaps()
{
   if (mTexture)
      mTexture->generateMipMaps();
}

void GFXMetalCubemap::setToTexUnit(U32 tuNum)
{
   metalDevice()->setTextureUnit(tuNum, getTexture());
}

//-----------------------------------------------------------------------------
// Arrays
//-----------------------------------------------------------------------------

/// Zeros in every slice and level: slots nothing is copied into read zeros,
/// as GL and D3D11 drivers give (a terrain layer without a normal map).
static void zeroTexture(id<MTLTexture> texture, GFXFormat format)
{
   if (!texture || texture.storageMode != MTLStorageModeShared)
      return;
   const bool cube = texture.textureType == MTLTextureTypeCube || texture.textureType == MTLTextureTypeCubeArray;
   const U32 slices = (U32)texture.arrayLength * (cube ? 6 : 1);
   Vector<U8> zeros;
   for (U32 mip = 0; mip < texture.mipmapLevelCount; mip++)
   {
      const U32 w = getMax(1U, (U32)texture.width >> mip), h = getMax(1U, (U32)texture.height >> mip);
      const U32 pitch = GFXMetalGetRowPitch(format, w);
      const U32 bytes = pitch * GFXMetalGetRowCount(format, h);
      if ((U32)zeros.size() < bytes)
      {
         zeros.setSize(bytes);
         dMemset(zeros.address(), 0, bytes);
      }
      for (U32 s = 0; s < slices; s++)
         [texture replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:mip slice:s withBytes:zeros.address()
                    bytesPerRow:pitch bytesPerImage:0];
   }
}

GFXMetalCubemapArray::GFXMetalCubemapArray()
{
}

GFXMetalCubemapArray::~GFXMetalCubemapArray()
{
}

void GFXMetalCubemapArray::_create(U32 cubemapCount, U32 size, GFXFormat format)
{
   mNumCubemaps = cubemapCount;
   mSize = size;
   mFormat = format;
   if (mMipMapLevels == 0)
      mMipMapLevels = fullMipChain(size);

   GFXMetalTextureObject* tex = newOwnedTexture(&GFXCubemapStaticTextureProfile);
   GFXMetalTextureManager::createTexture(tex, size, size, 0, format, mMipMapLevels, getMax(cubemapCount, 1U), true);
   GFXTextureProfile::updateStatsForCreation(tex);
   zeroTexture(tex->getNative()->texture, format);
   mTexture = tex;
}

void GFXMetalCubemapArray::init(GFXCubemapHandle* cubemaps, const U32 cubemapCount)
{
   AssertFatal(cubemaps && cubemaps[0], "GFXMetalCubemapArray::init - no cubemaps");
   setCubeTexSize(cubemaps);
   _create(cubemapCount, cubemaps[0]->getSize(), cubemaps[0]->getFormat());
   for (U32 i = 0; i < cubemapCount; i++)
   {
      GFXMetalCubemap* cube = static_cast<GFXMetalCubemap*>(cubemaps[i].getPointer());
      if (cube)
         GFXMetalCopySlices(cube->getTexture(), 0, static_cast<GFXMetalTextureObject*>(mTexture.getPointer()), i * 6, 6);
   }
}

void GFXMetalCubemapArray::init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format)
{
   setCubeTexSize(cubemapFaceSize);
   _create(cubemapCount, cubemapFaceSize, format);
}

void GFXMetalCubemapArray::updateTexture(const GFXCubemapHandle& cubemap, const U32 slot)
{
   GFXMetalCubemap* cube = static_cast<GFXMetalCubemap*>(cubemap.getPointer());
   if (!cube || slot >= mNumCubemaps)
      return;
   if (mSize != cube->getSize() || mFormat != cube->getFormat() || mMipMapLevels != cube->getMipMapLevels())
   {
      mMipMapLevels = cube->getMipMapLevels();
      _create(mNumCubemaps, cube->getSize(), cube->getFormat());
   }
   GFXMetalCopySlices(cube->getTexture(), 0, static_cast<GFXMetalTextureObject*>(mTexture.getPointer()), slot * 6, 6);
}

void GFXMetalCubemapArray::copyTo(GFXCubemapArray* pDstCubemap)
{
   GFXMetalCubemapArray* dst = static_cast<GFXMetalCubemapArray*>(pDstCubemap);
   if (!dst || !mTexture)
      return;
   if (dst->getSize() != mSize || dst->getFormat() != mFormat || dst->getMipMapLevels() != mMipMapLevels ||
       dst->getNumCubemaps() < mNumCubemaps)
   {
      dst->mMipMapLevels = mMipMapLevels;
      dst->init(mNumCubemaps, mSize, mFormat);
   }
   GFXMetalCopySlices(static_cast<GFXMetalTextureObject*>(mTexture.getPointer()), 0,
                      static_cast<GFXMetalTextureObject*>(dst->mTexture.getPointer()), 0, mNumCubemaps * 6);
}

void GFXMetalCubemapArray::setToTexUnit(U32 tuNum)
{
   metalDevice()->setTextureUnit(tuNum, static_cast<GFXMetalTextureObject*>(mTexture.getPointer()));
}

GFXMetalTextureArray::GFXMetalTextureArray()
{
}

void GFXMetalTextureArray::init()
{
   GFXMetalTextureObject* tex = newOwnedTexture(&GFXStaticTextureProfile);
   GFXMetalTextureManager::createTexture(tex, mHeight, mWidth, 0, mFormat, mMipLevels, getMax(mArraySize, 1U), true);
   GFXTextureProfile::updateStatsForCreation(tex);
   zeroTexture(tex->getNative()->texture, mFormat);
   mTexture = tex;
}

void GFXMetalTextureArray::Release()
{
   mTexture = NULL;
   GFXTextureArray::Release();
}

void GFXMetalTextureArray::_setTexture(const GFXTexHandle& texture, U32 slot)
{
   GFXMetalCopySlices(static_cast<GFXMetalTextureObject*>(texture.getPointer()), 0,
                      static_cast<GFXMetalTextureObject*>(mTexture.getPointer()), slot, 1);
}

void GFXMetalTextureArray::setToTexUnit(U32 tuNum)
{
   metalDevice()->setTextureUnit(tuNum, static_cast<GFXMetalTextureObject*>(mTexture.getPointer()));
}
