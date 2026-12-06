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

// Milestone M1 stand-ins for the Vulkan backend's resources.
//
// M1 only brings up the device, the swapchain and clear/present. Everything
// else the engine asks the device for (textures, buffers, shaders, state
// blocks, render-to-texture targets) is an inert CPU-side object that
// remembers its size and format and accepts every call, so the full game can
// run on top of the device. Later milestones replace these one by one:
// M2 buffers, M3 textures, M4 shaders and pipelines (see the design doc).

#ifndef _GFXVULKANRESOURCES_H_
#define _GFXVULKANRESOURCES_H_

#include "gfx/gfxDevice.h"
#include "gfx/gfxCardProfile.h"
#include "gfx/gfxCubemap.h"
#include "gfx/gfxPrimitiveBuffer.h"
#include "gfx/gfxShader.h"
#include "gfx/gfxStateBlock.h"
#include "gfx/gfxTarget.h"
#include "gfx/gfxTextureArray.h"
#include "gfx/gfxTextureManager.h"
#include "gfx/gfxTextureObject.h"
#include "gfx/gfxVertexBuffer.h"
#include "core/util/tDictionary.h"

//-----------------------------------------------------------------------------
// Card profiler
//-----------------------------------------------------------------------------

class GFXVulkanCardProfiler : public GFXCardProfiler
{
   typedef GFXCardProfiler Parent;
public:
   GFXVulkanCardProfiler(const String& deviceName, const String& driverVersion, U32 videoMemoryMB);

   const String& getRendererString() const override { return mRendererString; }
   void init() override;

protected:
   void setupCardCapabilities() override {}
   bool _queryCardCap(const String& query, U32& foundResult) override { return false; }
   bool _queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips) override { return true; }

private:
   String mRendererString;
   String mDeviceName;
   String mDriverVersion;
   U32 mVideoMemoryMB;
};

//-----------------------------------------------------------------------------
// Textures
//-----------------------------------------------------------------------------

class GFXVulkanTextureObject : public GFXTextureObject
{
public:
   GFXVulkanTextureObject(GFXDevice* device, GFXTextureProfile* profile);
   ~GFXVulkanTextureObject();

#ifdef TORQUE_DEBUG
   void pureVirtualCrash() override {}
#endif

   /// Returns a CPU scratch buffer the size of the locked mip.
   GFXLockedRect* lock(U32 mipLevel = 0, RectI* inRect = NULL, U32 faceIndex = 0) override;
   void unlock(U32 mipLevel = 0, U32 faceIndex = 0) override;
   bool copyToBmp(GBitmap* bmp) override { return false; }
   void updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face = -1) override {}
   void copyTo(GFXTextureObject* dstTex) override {}
   void generateMipMaps() override {}
   void zombify() override {}
   void resurrect() override {}

private:
   GFXLockedRect mLockRect;
   U8* mLockBuffer;
};

class GFXVulkanTextureManager : public GFXTextureManager
{
protected:
   GFXTextureObject* _createTextureObject(U32 height, U32 width, U32 depth, GFXFormat format,
                                          GFXTextureProfile* profile, U32 numMipLevels,
                                          bool forceMips = false, S32 antialiasLevel = 0,
                                          U32 arraySize = 1, GFXTextureObject* inTex = NULL) override;
   bool _loadTexture(GFXTextureObject* texture, DDSFile* dds) override { return true; }
   bool _loadTexture(GFXTextureObject* texture, GBitmap* bmp) override { return true; }
   bool _loadTexture(GFXTextureObject* texture, void* raw) override { return true; }
   bool _refreshTexture(GFXTextureObject* texture) override { return true; }
   bool _freeTexture(GFXTextureObject* texture, bool zombify = false) override { return true; }
};

class GFXVulkanCubemap : public GFXCubemap
{
public:
   GFXVulkanCubemap() : mSize(0), mFormat(GFXFormatR8G8B8A8) {}

   void initStatic(GFXTexHandle* faces) override;
   void initStatic(DDSFile* dds) override;
   void initDynamic(U32 texSize, GFXFormat faceFormat = GFXFormatR8G8B8A8, U32 mipLevels = 0) override;
   void generateMipMaps() override {}
   U32 getSize() const override { return mSize; }
   GFXFormat getFormat() const override { return mFormat; }
   void zombify() override {}
   void resurrect() override {}

protected:
   void setToTexUnit(U32 tuNum) override {}

private:
   U32 mSize;
   GFXFormat mFormat;
};

class GFXVulkanCubemapArray : public GFXCubemapArray
{
public:
   void init(GFXCubemapHandle* cubemaps, const U32 cubemapCount) override;
   void init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format) override;
   void updateTexture(const GFXCubemapHandle& cubemap, const U32 slot) override {}
   void copyTo(GFXCubemapArray* pDstCubemap) override {}
   void zombify() override {}
   void resurrect() override {}

protected:
   void setToTexUnit(U32 tuNum) override {}
};

class GFXVulkanTextureArray : public GFXTextureArray
{
public:
   void init() override {}
   void setToTexUnit(U32 tuNum) override {}
   void zombify() override {}
   void resurrect() override {}

protected:
   void _setTexture(const GFXTexHandle& texture, U32 slot) override {}
};

/// Render-to-texture target. Remembers its attachments so getSize() and
/// getFormat() answer like a real target; rendering into it is M3.
class GFXVulkanTextureTarget : public GFXTextureTarget
{
public:
   explicit GFXVulkanTextureTarget(bool genMips);

   const Point2I getSize() override;
   GFXFormat getFormat() override;
   void attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel = 0, U32 zOffset = 0, U32 faceIndex = 0) override;
   void attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel = 0) override;
   void resolve() override {}
   void zombify() override {}
   void resurrect() override {}

private:
   GFXTexHandle mTextures[MaxRenderSlotId];
   GFXCubemapHandle mCubemaps[MaxRenderSlotId];
};

//-----------------------------------------------------------------------------
// Buffers
//-----------------------------------------------------------------------------

class GFXVulkanVertexBuffer : public GFXVertexBuffer
{
public:
   GFXVulkanVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                         U32 vertexSize, GFXBufferType bufferType);
   ~GFXVulkanVertexBuffer();

   void lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr) override;
   void unlock() override;
   void prepare() override {}
   void zombify() override {}
   void resurrect() override {}

private:
   U8* mLockBuffer;
};

class GFXVulkanPrimitiveBuffer : public GFXPrimitiveBuffer
{
public:
   GFXVulkanPrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount, GFXBufferType bufferType);
   ~GFXVulkanPrimitiveBuffer();

   void lock(U32 indexStart, U32 indexEnd, void** indexPtr) override;
   void unlock() override;
   void prepare() override {}
   void zombify() override {}
   void resurrect() override {}

private:
   U16* mLockBuffer;
};

//-----------------------------------------------------------------------------
// State block
//-----------------------------------------------------------------------------

class GFXVulkanStateBlock : public GFXStateBlock
{
public:
   explicit GFXVulkanStateBlock(const GFXStateBlockDesc& desc)
      : mDesc(desc), mHash(desc.getHashValue()) {}

   U32 getHashValue() const override { return mHash; }
   const GFXStateBlockDesc& getDesc() const override { return mDesc; }
   void zombify() override {}
   void resurrect() override {}

private:
   GFXStateBlockDesc mDesc;
   U32 mHash;
};

//-----------------------------------------------------------------------------
// Shaders
//-----------------------------------------------------------------------------

/// Every handle is invalid, so materials skip setting constants and textures.
class GFXVulkanShaderConstHandle : public GFXShaderConstHandle
{
public:
   explicit GFXVulkanShaderConstHandle(const String& name) : mName(name) {}

   const String& getName() const override { return mName; }
   GFXShaderConstType getType() const override { return GFXSCT_Float4; }
   U32 getArraySize() const override { return 1; }
   S32 getSamplerRegister() const override { return -1; }

private:
   String mName;
};

class GFXVulkanShader;

class GFXVulkanShaderConstBuffer : public GFXShaderConstBuffer
{
public:
   explicit GFXVulkanShaderConstBuffer(GFXVulkanShader* shader);
   ~GFXVulkanShaderConstBuffer();

   GFXShader* getShader() override;

   void set(GFXShaderConstHandle* handle, const F32 f) override {}
   void set(GFXShaderConstHandle* handle, const Point2F& fv) override {}
   void set(GFXShaderConstHandle* handle, const Point3F& fv) override {}
   void set(GFXShaderConstHandle* handle, const Point4F& fv) override {}
   void set(GFXShaderConstHandle* handle, const PlaneF& fv) override {}
   void set(GFXShaderConstHandle* handle, const LinearColorF& fv) override {}
   void set(GFXShaderConstHandle* handle, const S32 f) override {}
   void set(GFXShaderConstHandle* handle, const Point2I& fv) override {}
   void set(GFXShaderConstHandle* handle, const Point3I& fv) override {}
   void set(GFXShaderConstHandle* handle, const Point4I& fv) override {}
   void set(GFXShaderConstHandle* handle, const AlignedArray<F32>& fv) override {}
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point2F>& fv) override {}
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point3F>& fv) override {}
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point4F>& fv) override {}
   void set(GFXShaderConstHandle* handle, const AlignedArray<S32>& fv) override {}
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point2I>& fv) override {}
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point3I>& fv) override {}
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point4I>& fv) override {}
   void set(GFXShaderConstHandle* handle, const MatrixF& mat, const GFXShaderConstType matType = GFXSCT_Float4x4) override {}
   void set(GFXShaderConstHandle* handle, const MatrixF* mat, const U32 arraySize, const GFXShaderConstType matrixType = GFXSCT_Float4x4) override {}

   void zombify() override {}
   void resurrect() override {}
   const String describeSelf() const override { return String("GFXVulkanShaderConstBuffer"); }

private:
   GFXShaderRef mShader;
};

/// Accepts any shader without compiling it. M4 compiles HLSL to SPIR-V with
/// DXC and reflects the real constants.
class GFXVulkanShader : public GFXShader
{
public:
   GFXVulkanShader() {}
   ~GFXVulkanShader();

   GFXShaderConstBufferRef allocConstBuffer() override;
   const Vector<GFXShaderConstDesc>& getShaderConstDesc() const override { return mConstDesc; }
   GFXShaderConstHandle* getShaderConstHandle(const String& name) override;
   GFXShaderConstHandle* findShaderConstHandle(const String& name) override { return NULL; }
   U32 getAlignmentValue(const GFXShaderConstType constType) const override { return 16; }
   void zombify() override {}
   void resurrect() override {}

protected:
   bool _init() override { return true; }

private:
   Vector<GFXShaderConstDesc> mConstDesc;
   Map<String, GFXVulkanShaderConstHandle*> mHandles;
};

#endif // _GFXVULKANRESOURCES_H_
