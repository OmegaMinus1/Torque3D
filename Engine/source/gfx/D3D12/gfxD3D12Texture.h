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

#ifndef _GFXD3D12TEXTURE_H_
#define _GFXD3D12TEXTURE_H_

#include "gfx/gfxTextureObject.h"
#include "gfx/gfxTextureManager.h"
#include "gfx/gfxCubemap.h"
#include "gfx/gfxTextureArray.h"
#include "core/util/tVector.h"

/// Texture. Records size, format and mips; lock() hands out a system-memory
/// scratch buffer so callers that fill textures keep working. Milestone 2
/// (STATUS.md) gives it a committed or placed ID3D12Resource, SRVs in the
/// shader-visible heap and copy-queue uploads.
class GFXD3D12TextureObject : public GFXTextureObject
{
public:
   GFXD3D12TextureObject(GFXDevice* device, GFXTextureProfile* profile);
   ~GFXD3D12TextureObject();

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

private:
   friend class GFXD3D12TextureManager;

   Vector<U8> mLockBuffer;
   GFXLockedRect mLockRect;
   bool mLocked;
};

class GFXD3D12TextureManager : public GFXTextureManager
{
public:
   GFXD3D12TextureManager();
   virtual ~GFXD3D12TextureManager();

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

class GFXD3D12Cubemap : public GFXCubemap
{
public:
   GFXD3D12Cubemap();
   virtual ~GFXD3D12Cubemap();

   void initStatic(GFXTexHandle* faces) override;
   void initStatic(DDSFile* dds) override;
   void initDynamic(U32 texSize, GFXFormat faceFormat = GFXFormatR8G8B8A8, U32 mipLevels = 0) override;
   U32 getSize() const override { return mSize; }
   GFXFormat getFormat() const override { return mFormat; }
   void generateMipMaps() override;
   bool isInitialized() override { return mInitialized; }

   void zombify() override {}
   void resurrect() override {}

protected:
   void setToTexUnit(U32 tuNum) override;

private:
   U32 mSize;
   GFXFormat mFormat;
};

class GFXD3D12CubemapArray : public GFXCubemapArray
{
public:
   GFXD3D12CubemapArray();
   virtual ~GFXD3D12CubemapArray();

   void init(GFXCubemapHandle* cubemaps, const U32 cubemapCount) override;
   void init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format) override;
   void updateTexture(const GFXCubemapHandle& cubemap, const U32 slot) override;
   void copyTo(GFXCubemapArray* pDstCubemap) override;

   void zombify() override {}
   void resurrect() override {}

protected:
   void setToTexUnit(U32 tuNum) override;
};

class GFXD3D12TextureArray : public GFXTextureArray
{
public:
   GFXD3D12TextureArray();

   void init() override;
   void setToTexUnit(U32 tuNum) override;

   void zombify() override {}
   void resurrect() override {}

protected:
   void _setTexture(const GFXTexHandle& texture, U32 slot) override;
};

#endif // _GFXD3D12TEXTURE_H_
