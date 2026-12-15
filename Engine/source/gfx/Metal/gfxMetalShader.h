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

#ifndef _GFXMETALSHADER_H_
#define _GFXMETALSHADER_H_

#include "gfx/gfxShader.h"
#include "core/util/tDictionary.h"

class GFXMetalShader;
struct GFXMetalShaderNative;

/// A named constant, possibly present in several stages (as on D3D11). The
/// same as the Vulkan device's handle.
class GFXMetalShaderConstHandle : public GFXShaderConstHandle
{
   friend class GFXMetalShader;
   friend class GFXMetalShaderConstBuffer;
public:
   /// Stages a constant can live in: VERTEX_SHADER (bit 0) to COMPUTE_SHADER (bit 5).
   enum { StageSlotCount = 6 };

   explicit GFXMetalShaderConstHandle(GFXMetalShader* shader);
   GFXMetalShaderConstHandle(GFXMetalShader* shader, const GFXShaderConstDesc& desc);

   void addDesc(GFXShaderStage stage, const GFXShaderConstDesc& desc);
   /// The default description for a stage the constant isn't in.
   const GFXShaderConstDesc& getDesc(GFXShaderStage stage) const;

   const String& getName() const override { return mDesc.name; }
   GFXShaderConstType getType() const override { return mDesc.constType; }
   U32 getArraySize() const override { return mDesc.arraySize; }
   S32 getSamplerRegister() const override { return (!isSampler() || !mValid) ? -1 : mDesc.samplerReg; }

   bool isSampler() const { return getType() >= GFXSCT_Sampler; }
   void setValid(bool valid) { mValid = valid; }

   void clear()
   {
      mShader = NULL;
      mInstancingConstant = false;
      mValid = false;
   }

   GFXShaderConstDesc mDesc;
   GFXMetalShader* mShader;
   U32 mStageFlags;
   bool mInstancingConstant;

private:
   void _clearDescs();

   /// Per stage (by bit index): the constant's description, and the index of
   /// its block in a constant buffer of block layout mLayoutId (-1: none).
   GFXShaderConstDesc mStageDescs[StageSlotCount];
   S32 mBlockIndex[StageSlotCount];
   U32 mLayoutId;
};

/// CPU copies of a shader's constant blocks. A draw copies each block into
/// the frame's memory when it has changed (or the frame has), and binds it at
/// the block's register.
class GFXMetalShaderConstBuffer : public GFXShaderConstBuffer
{
   friend class GFXMetalShader;
public:
   struct Block
   {
      U8* data = NULL;
      U32 size = 0;
      U32 bindPoint = 0;   ///< b#
      U32 stageIndex = 0;  ///< Bit index of the GFXShaderStage.
      bool dirty = true;
      U64 frame = 0;
      /// This frame's copy: an MTLBuffer (kept alive by the frame's memory)
      /// and the offset in it.
      void* gpuBuffer = NULL;
      U32 gpuOffset = 0;
   };

   explicit GFXMetalShaderConstBuffer(GFXMetalShader* shader);
   ~GFXMetalShaderConstBuffer();

   GFXShader* getShader() override;

   void set(GFXShaderConstHandle* handle, const F32 fv) override;
   void set(GFXShaderConstHandle* handle, const Point2F& fv) override;
   void set(GFXShaderConstHandle* handle, const Point3F& fv) override;
   void set(GFXShaderConstHandle* handle, const Point4F& fv) override;
   void set(GFXShaderConstHandle* handle, const PlaneF& fv) override;
   void set(GFXShaderConstHandle* handle, const LinearColorF& fv) override;
   void set(GFXShaderConstHandle* handle, const S32 f) override;
   void set(GFXShaderConstHandle* handle, const Point2I& fv) override;
   void set(GFXShaderConstHandle* handle, const Point3I& fv) override;
   void set(GFXShaderConstHandle* handle, const Point4I& fv) override;
   void set(GFXShaderConstHandle* handle, const AlignedArray<F32>& fv) override;
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point2F>& fv) override;
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point3F>& fv) override;
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point4F>& fv) override;
   void set(GFXShaderConstHandle* handle, const AlignedArray<S32>& fv) override;
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point2I>& fv) override;
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point3I>& fv) override;
   void set(GFXShaderConstHandle* handle, const AlignedArray<Point4I>& fv) override;
   void set(GFXShaderConstHandle* handle, const MatrixF& mat, const GFXShaderConstType matType = GFXSCT_Float4x4) override;
   void set(GFXShaderConstHandle* handle, const MatrixF* mat, const U32 arraySize, const GFXShaderConstType matrixType = GFXSCT_Float4x4) override;

   const String describeSelf() const override { return String("GFXMetalShaderConstBuffer"); }
   void zombify() override {}
   void resurrect() override {}

   /// The block (bindPoint, stageIndex) as this frame's GPU memory.
   /// @param index The block's index in block layout layoutId; the block is
   ///              found by bind point and stage if that isn't this buffer's.
   const Block* getBlockMemory(U32 layoutId, S32 index, U32 bindPoint, U32 stageIndex);

   void onShaderReload(GFXMetalShader* shader);

protected:
   void _buildBlocks(GFXMetalShader* shader);
   void _clearBlocks();
   /// Index in mBlocks of the block (bindPoint, stageIndex), or -1.
   S32 _findBlock(U32 layoutId, S32 index, U32 bindPoint, U32 stageIndex) const;
   void _setMatrix(const GFXShaderConstDesc& desc, const U32 inSize, const void* data, Block& block);
   void _internalSet(GFXShaderConstHandle* handle, const U32 inSize, const void* data);

   WeakRefPtr<GFXMetalShader> mShader;
   Vector<Block> mBlocks;
   U32 mLayoutId;   ///< The shader's block layout mBlocks follows.
};

/// HLSL compiled to SPIR-V with DXC and reflected with SPIRV-Reflect, as on
/// the Vulkan device, then translated to Metal Shading Language with
/// SPIRV-Cross and compiled by Metal. Constant buffers keep their registers
/// as buffer indices, textures and samplers their units.
class GFXMetalShader : public GFXShader
{
   friend class GFXMetalShaderConstBuffer;
   friend class GFXMetalDevice;
public:
   typedef Map<String, GFXMetalShaderConstHandle*> HandleMap;
   typedef Map<String, GFXShaderConstDesc> BufferMap;

   enum Stage { StageVertex, StagePixel, StageCompute, StageCount };

   struct UniformBlock
   {
      U32 stageIndex;   ///< Bit index of the GFXShaderStage, as D3D11 keys buffers.
      U32 bindPoint;    ///< b#, and the Metal buffer index.
      U32 size;
      S32 blockIndex;   ///< In mBlockLayout (-1: none), set by _buildBlockLayout.
   };

   /// A block every constant buffer of the shader holds, as mBuffers lists them.
   struct BlockInfo
   {
      U32 bindPoint;
      U32 stageIndex;
      U32 size;
   };

   enum TextureDim { Dim2D, Dim2DArray, Dim3D, DimCube, DimCubeArray };

   struct TextureSlot
   {
      U32 unit;
      U32 stageMask;   ///< 1 << Stage for each stage that reads it.
      TextureDim dim;
   };

   struct VertexInput
   {
      U32 location;
      String semantic;  ///< Upper case, without the index.
      U32 index;
      bool isInteger;
   };

   GFXMetalShader();
   virtual ~GFXMetalShader();

   GFXShaderConstBufferRef allocConstBuffer() override;
   const Vector<GFXShaderConstDesc>& getShaderConstDesc() const override { return mShaderConsts; }
   GFXShaderConstHandle* getShaderConstHandle(const String& name) override;
   GFXShaderConstHandle* findShaderConstHandle(const String& name) override;
   U32 getAlignmentValue(const GFXShaderConstType constType) const override;
   void zombify() override {}
   void resurrect() override {}

   bool isValid() const;
   /// The Metal functions (gfxMetalNative.h, GFXMetalShaderNative).
   GFXMetalShaderNative* getNative() const { return mNative; }
   const Vector<VertexInput>& getVertexInputs() const { return mVertexInputs; }
   const Vector<UniformBlock>& getUniformBlocks() const { return mUniformBlocks; }
   const Vector<TextureSlot>& getTextureSlots() const { return mTextureSlots; }
   /// Sampler units, with the stages that read each (1 << Stage).
   const Vector<TextureSlot>& getSamplerSlots() const { return mSamplerSlots; }
   U32 mAccelStageMask[2];
   U32 mInstanceTableStageMask;
   U32 mBindlessStageMask;
   Vector<TextureSlot> mStorageSlots;
   U32 mThreadGroupSize[3];
   U32 getBlockLayoutId() const { return mBlockLayoutId; }
   /// Storage texture units (u#), at Metal texture index
   /// GFXMetalStorageTextureBase + unit.
   const Vector<TextureSlot>& getStorageSlots() const { return mStorageSlots; }
   bool isCompute() const { return !mComputeFile.isEmpty(); }
   /// Stages (1 << Stage) that trace a top-level structure slot, read the
   /// instance table, or read the bindless table.
   U32 getAccelStageMask(U32 slot) const { return mAccelStageMask[slot]; }
   U32 getInstanceTableStageMask() const { return mInstanceTableStageMask; }
   U32 getBindlessStageMask() const { return mBindlessStageMask; }
   /// A compute shader's [numthreads].
   const U32* getThreadGroupSize() const { return mThreadGroupSize; }

   /// Changes every time the shader is (re)built; pipelines key on it.
   U32 getPipelineId() const { return mPipelineId; }

protected:
   bool _init() override;

private:
   struct StageCode;

   bool _loadStage(const Torque::Path& path, Stage stage, const Vector<GFXShaderMacro>& macros, StageCode& out);
   /// True if the cached SPIR-V is newer than its source and every file it included (its .spvdeps list).
   static bool _cacheIsCurrent(const Torque::Path& source, const Torque::Path& cachePath, const Torque::Path& depsPath);
   void _reflectResources(Stage stage, StageCode& stageCode);
   void _linkStages(StageCode& producer, StageCode& consumer);
   bool _createFunctions(StageCode* stages);
   void _buildShaderConstantHandles();
   void _buildInstancingShaderConstantHandles();
   /// Lays out mBuffers' blocks as constant buffers hold them, under a new id.
   void _buildBlockLayout();
   /// Index in mBlockLayout of the block (bindPoint, stageIndex), or -1.
   S32 _findBlockInfo(U32 bindPoint, U32 stageIndex) const;
   /// Points every handle at its blocks in the current layout.
   void _resolveHandleBlocks();
   void _addSlot(Vector<TextureSlot>& slots, U32 unit, Stage stage, TextureDim dim);

   GFXMetalShaderNative* mNative;
   U32 mPipelineId;

   Vector<UniformBlock> mUniformBlocks;
   Vector<TextureSlot> mTextureSlots;
   Vector<TextureSlot> mSamplerSlots;
   Vector<VertexInput> mVertexInputs;

   HandleMap mHandles;
   BufferMap mBuffers;
   Vector<BlockInfo> mBlockLayout;
   U32 mBlockLayoutId;
   Vector<GFXShaderConstDesc> mShaderConsts;
   Vector<GFXShaderConstDesc> mSamplerDescriptions;

   static U32 smNextPipelineId;
   static U32 smNextBlockLayoutId;
};

#endif // _GFXMETALSHADER_H_
