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

struct ID3D12Resource;

/// How a GFXFormat is stored. The device swizzle is RGBA, as on Vulkan and
/// GL, so 8-bit colour formats are RGBA in memory where D3D11 uses BGRA.
struct GFXD3D12FormatInfo
{
   U32 resource;     ///< DXGI_FORMAT of the resource (typeless for depth)
   U32 srv;          ///< DXGI_FORMAT a shader samples
   U32 target;       ///< DXGI_FORMAT of a render target or depth view
   U32 mapping;      ///< D3D12 shader 4-component mapping of the view
   U32 texelBytes;   ///< 0 for block-compressed formats
   U32 blockBytes;   ///< bytes per 4x4 block, 0 for uncompressed
   bool expandRGB;   ///< 3-byte source texels stored as 4
   bool isDepth;
   bool hasStencil;
};

void GFXD3D12InitFormats();
const GFXD3D12FormatInfo& GFXD3D12GetFormat(GFXFormat format);

/// A texture resource and its sampled view, shared by the texture object,
/// cubemaps and arrays. Every resource is in one state at a time (all its
/// subresources together); between uses that is the shader-read state.
class GFXD3D12Image
{
public:
   enum ViewType { View2D, View2DArray, View3D, ViewCube, ViewCubeArray };
   enum Usage { UsageRenderTarget = 1, UsageDepth = 2, UsageUnordered = 4 };

   GFXD3D12Image();
   ~GFXD3D12Image();

   /// layers counts array slices (6 per cube). mips 0 means the full chain.
   bool create(GFXFormat format, ViewType viewType, U32 width, U32 height, U32 depth, U32 mips, U32 layers,
               U32 usage, const wchar_t* name);
   void release();
   bool isValid() const { return mResource != NULL; }

   /// Uploads start with beginUpload and end with endUpload (which returns
   /// the image to the shader-read state). srcRowPitch 0 means tightly packed
   /// in the source format (3 bytes per texel for RGB). w/h 0 means the level.
   void beginUpload();
   void uploadLevel(U32 mip, U32 layer, const U8* data, U32 srcRowPitch, U32 x = 0, U32 y = 0,
                    U32 w = 0, U32 h = 0, U32 d = 0);
   void endUpload();

   /// Copies src's layers [srcLayer, srcLayer + layerCount) into this image's
   /// from dstLayer on, the first mips levels.
   void copyFrom(GFXD3D12Image& src, U32 srcLayer, U32 dstLayer, U32 layerCount, U32 mips);

   /// Reads the first mips of the first layerCount layers back, rows packed
   /// tightly in the stored format; offsets[mip * layerCount + layer].
   /// Submits and waits.
   bool readback(U32 mips, U32 layerCount, Vector<U8>& out, Vector<U32>& offsets);

   /// Records a barrier to state (D3D12_RESOURCE_STATES) when it differs.
   void transition(U32 state);
   U32 getReadState() const;
   U32 getState() const { return mState; }

   /// A render target view (CPU handle) of one mip of one layer (a 3D
   /// texture's depth slice), made the first time it is asked for; 0 when
   /// the image can't be one.
   U64 getRtv(U32 mip, U32 layer);
   /// The same for a depth-stencil view.
   U64 getDsv(U32 mip, U32 layer);
   /// An unordered access view of one mip (all layers), as a slot in the
   /// device's CPU-only SRV heap; U32_MAX when the image can't be one.
   U32 getUav(U32 mip);
   /// A view of one mip of one layer for sampling (mip generation reads
   /// each level through one), as a slot in the CPU-only SRV heap.
   U32 getMipSrv(U32 mip, U32 layer);
   /// Fills mips 1 and on of every layer from mip 0 (render target images).
   void generateMips();
   bool isDepth() const;

   ID3D12Resource* getResource() const { return mResource; }
   U32 getSrv() const { return mSrv; }
   /// Its slot in the device's bindless tables (GFXD3D12Device::registerBindless), or U32_MAX.
   U32 getBindless() const { return mBindless; }
   GFXFormat getGFXFormat() const { return mFormat; }
   ViewType getViewType() const { return mViewType; }
   bool isCube() const { return mViewType == ViewCube || mViewType == ViewCubeArray; }
   U32 getMipLevels() const { return mMipLevels; }
   U32 getLayers() const { return mLayers; }
   U32 getWidth() const { return mWidth; }
   U32 getHeight() const { return mHeight; }
   U32 getDepth() const { return mDepth; }
   U32 getLevelWidth(U32 mip) const { return getMax(1U, mWidth >> mip); }
   U32 getLevelHeight(U32 mip) const { return getMax(1U, mHeight >> mip); }
   U32 getLevelDepth(U32 mip) const { return mViewType == View3D ? getMax(1U, mDepth >> mip) : 1U; }
   U32 subresource(U32 mip, U32 layer) const { return mip + layer * mMipLevels; }

private:
   ID3D12Resource* mResource;
   U32 mState;
   U32 mSrv;
   U32 mBindless;
   GFXFormat mFormat;
   ViewType mViewType;
   U32 mWidth, mHeight, mDepth;
   U32 mMipLevels;
   U32 mLayers;
   U32 mUsage;

   struct TargetView
   {
      U32 key;     ///< mip | layer << 16 | mip SRV << 29 | UAV << 30 | depth view << 31
      U32 index;   ///< slot in the device's RTV or DSV heap
   };
   Vector<TargetView> mTargetViews;
};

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

   GFXD3D12Image& getImage() { return mImage; }
   void release() { mImage.release(); }

private:
   friend class GFXD3D12TextureManager;

   GFXD3D12Image mImage;
   Vector<U8> mLockBuffer;
   GFXLockedRect mLockRect;
   RectI mLockArea;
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

private:
   void _createImage(GFXD3D12TextureObject* tex, U32 height, U32 width, U32 depth, GFXFormat format,
                     U32 numMipLevels, U32 arraySize);
};

class GFXD3D12Cubemap : public GFXCubemap
{
public:
   GFXD3D12Cubemap();
   virtual ~GFXD3D12Cubemap();

   void initStatic(GFXTexHandle* faces) override;
   void initStatic(DDSFile* dds) override;
   void initDynamic(U32 texSize, GFXFormat faceFormat = GFXFormatR8G8B8A8, U32 mipLevels = 0) override;
   U32 getSize() const override { return mImage.getWidth(); }
   GFXFormat getFormat() const override { return mImage.getGFXFormat(); }
   void generateMipMaps() override;
   bool isInitialized() override { return mInitialized; }

   void zombify() override {}
   void resurrect() override {}

   GFXD3D12Image& getImage() { return mImage; }

protected:
   void setToTexUnit(U32 tuNum) override;

private:
   void _create(U32 size, GFXFormat format, U32 mipLevels, bool renderTarget);

   GFXD3D12Image mImage;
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

private:
   void _create(U32 cubemapCount, U32 size, GFXFormat format);

   GFXD3D12Image mImage;
};

class GFXD3D12TextureArray : public GFXTextureArray
{
public:
   GFXD3D12TextureArray();
   ~GFXD3D12TextureArray();

   void init() override;
   void setToTexUnit(U32 tuNum) override;
   void Release() override;

   void zombify() override {}
   void resurrect() override {}

protected:
   void _setTexture(const GFXTexHandle& texture, U32 slot) override;

private:
   GFXD3D12Image mImage;
};

#endif // _GFXD3D12TEXTURE_H_
