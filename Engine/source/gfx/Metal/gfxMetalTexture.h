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

#ifndef _GFXMETALTEXTURE_H_
#define _GFXMETALTEXTURE_H_

#include "gfx/gfxTextureObject.h"
#include "gfx/gfxTextureManager.h"
#include "gfx/gfxCubemap.h"
#include "gfx/gfxTextureArray.h"

struct GFXMetalTextureNative;

/// Texture: an MTLTexture. Textures that are sampled only are shared storage
/// and written straight from the CPU; render and depth targets are private
/// to the GPU and written through copies.
class GFXMetalTextureObject : public GFXTextureObject
{
public:
   GFXMetalTextureObject(GFXDevice* device, GFXTextureProfile* profile);
   ~GFXMetalTextureObject();

#ifdef TORQUE_DEBUG
   void pureVirtualCrash() override {}
#endif

   GFXLockedRect* lock(U32 mipLevel = 0, RectI* inRect = NULL, U32 faceIndex = 0) override;
   void unlock(U32 mipLevel = 0, U32 faceIndex = 0) override;
   bool copyToBmp(GBitmap* bmp) override;
   void updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face = -1) override;
   void copyTo(GFXTextureObject* dstTex) override;
   void generateMipMaps() override;

   void zombify() override {}
   void resurrect() override {}

   /// The texture (gfxMetalNative.h); its texture is nil if creation failed.
   GFXMetalTextureNative* getNative() const { return mNative; }

   /// Writes texels into a mip level and slice: a level's rows of mFormat
   /// data (3 bytes a texel for 24-bit RGB) from srcRowPitch apart.
   void upload(U32 mip, U32 slice, const U8* data, U32 srcRowPitch, U32 x, U32 y, U32 w, U32 h, U32 depth = 1);

private:
   friend class GFXMetalTextureManager;
   friend class GFXMetalCubemap;

   GFXMetalTextureNative* mNative;
   U8* mLockBuffer;
   RectI mLockArea;
   GFXLockedRect mLockRect;
};

class GFXMetalTextureManager : public GFXTextureManager
{
public:
   GFXMetalTextureManager();
   virtual ~GFXMetalTextureManager();

   /// Makes tex's MTLTexture (a cube map if tex is one, an array if
   /// arraySize > 1, 3D if depth > 0).
   /// forceArray makes an array texture (2D array, or cube array for a cube
   /// profile) even of one element, as shaders that declare arrays need.
   static void createTexture(GFXMetalTextureObject* tex, U32 height, U32 width, U32 depth, GFXFormat format,
                             U32 numMipLevels, U32 arraySize, bool forceArray = false);

protected:
   GFXTextureObject* _createTextureObject(U32 height, U32 width, U32 depth, GFXFormat format,
                                          GFXTextureProfile* profile, U32 numMipLevels,
                                          bool forceMips = false, S32 antialiasLevel = 0,
                                          U32 arraySize = 1, GFXTextureObject* inTex = NULL) override;
   bool _loadTexture(GFXTextureObject* texture, DDSFile* dds) override;
   bool _loadTexture(GFXTextureObject* texture, GBitmap* bmp) override;
   bool _loadTexture(GFXTextureObject* texture, void* raw) override;
   bool _refreshTexture(GFXTextureObject* texture) override;
   bool _freeTexture(GFXTextureObject* texture, bool zombify = false) override;
};

/// Takes a texture out of the bindless table (before it is freed or made
/// again).
void GFXMetalReleaseBindless(GFXMetalTextureObject* tex);

/// Cube map: a cube GFXMetalTextureObject.
class GFXMetalCubemap : public GFXCubemap
{
public:
   GFXMetalCubemap();
   virtual ~GFXMetalCubemap();

   void initStatic(GFXTexHandle* faces) override;
   void initStatic(DDSFile* dds) override;
   void initDynamic(U32 texSize, GFXFormat faceFormat = GFXFormatR8G8B8A8, U32 mipLevels = 0) override;
   U32 getSize() const override { return mSize; }
   GFXFormat getFormat() const override { return mFormat; }
   void generateMipMaps() override;
   bool isInitialized() override { return mInitialized; }

   void zombify() override {}
   void resurrect() override {}

   GFXMetalTextureObject* getTexture() const { return static_cast<GFXMetalTextureObject*>(mTexture.getPointer()); }

protected:
   void setToTexUnit(U32 tuNum) override;

private:
   void _create(U32 size, GFXFormat format, U32 mipLevels, bool renderTarget);

   GFXTexHandle mTexture;
   U32 mSize;
   GFXFormat mFormat;
};

/// Copies slices of one Metal texture into another before this frame's
/// drawing (the upload encoder), every mip level both have; false if the
/// formats or sizes differ.
bool GFXMetalCopySlices(GFXMetalTextureObject* from, U32 fromSlice, GFXMetalTextureObject* to, U32 toSlice,
                        U32 sliceCount);

/// Cube map array: a cube array texture with each cube map's faces
/// copied into its slices.
class GFXMetalCubemapArray : public GFXCubemapArray
{
public:
   GFXMetalCubemapArray();
   virtual ~GFXMetalCubemapArray();

   void init(GFXCubemapHandle* cubemaps, const U32 cubemapCount) override;
   void init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format) override;
   void updateTexture(const GFXCubemapHandle& cubemap, const U32 slot) override;
   void copyTo(GFXCubemapArray* pDstCubemap) override;

   void zombify() override {}
   void resurrect() override {}

protected:
   void setToTexUnit(U32 tuNum) override;

private:
   void _create(U32 cubemapCount, U32 size, GFXFormat format);
   GFXTexHandle mTexture;
};

/// Texture array: a 2D array texture with each texture copied into a slice.
class GFXMetalTextureArray : public GFXTextureArray
{
public:
   GFXMetalTextureArray();

   void init() override;
   void setToTexUnit(U32 tuNum) override;
   void Release() override;

   void zombify() override {}
   void resurrect() override {}

protected:
   void _setTexture(const GFXTexHandle& texture, U32 slot) override;

private:
   GFXTexHandle mTexture;
};

#endif // _GFXMETALTEXTURE_H_
