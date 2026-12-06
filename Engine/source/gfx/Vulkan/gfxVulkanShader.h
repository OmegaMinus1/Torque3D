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

#ifndef _GFXVULKANSHADER_H_
#define _GFXVULKANSHADER_H_

#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/gfxShader.h"
#include "core/util/tDictionary.h"

class GFXVulkanShader;
struct GFXVulkanImage;
struct GFXStateBlockDesc;

/// A named constant, possibly present in several stages (as on D3D11).
class GFXVulkanShaderConstHandle : public GFXShaderConstHandle
{
   friend class GFXVulkanShader;
public:
   typedef Map<GFXShaderStage, GFXShaderConstDesc> DescMap;

   explicit GFXVulkanShaderConstHandle(GFXVulkanShader* shader);
   GFXVulkanShaderConstHandle(GFXVulkanShader* shader, const GFXShaderConstDesc& desc);

   void addDesc(GFXShaderStage stage, const GFXShaderConstDesc& desc) { mDescMap[stage] = desc; }
   const GFXShaderConstDesc getDesc(GFXShaderStage stage) { return mDescMap[stage]; }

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
   GFXVulkanShader* mShader;
   DescMap mDescMap;
   U32 mStageFlags;
   bool mInstancingConstant;
};

/// CPU copies of a shader's constant blocks. A draw copies each block into
/// the frame's uniform memory when it has changed (or the frame has).
class GFXVulkanShaderConstBuffer : public GFXShaderConstBuffer
{
   friend class GFXVulkanShader;
public:
   typedef CompoundKey<U32, U32> BlockKey; ///< (bind point, stage index)

   struct Block
   {
      U8* data = NULL;
      U32 size = 0;
      bool dirty = true;
      U64 frame = 0;
      GFXVulkanBufferAlloc alloc;
   };
   typedef Map<BlockKey, Block> BlockMap;

   explicit GFXVulkanShaderConstBuffer(GFXVulkanShader* shader);
   ~GFXVulkanShaderConstBuffer();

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

   const String describeSelf() const override { return String("GFXVulkanShaderConstBuffer"); }
   void zombify() override {}
   void resurrect() override {}

   /// Uniform memory holding the block's current contents this frame.
   bool getBlockMemory(U32 bindPoint, U32 stageIndex, GFXVulkanBufferAlloc& out);

   void onShaderReload(GFXVulkanShader* shader);

protected:
   void _addBlock(const GFXShaderConstDesc& desc);
   void _clearBlocks();
   void _setMatrix(const GFXShaderConstDesc& desc, const U32 inSize, const void* data, Block& block);
   void _internalSet(GFXShaderConstHandle* handle, const U32 inSize, const void* data);

   WeakRefPtr<GFXVulkanShader> mShader;
   BlockMap mBlocks;
};

/// HLSL compiled to SPIR-V with DXC, reflected with SPIRV-Reflect.
class GFXVulkanShader : public GFXShader
{
   friend class GFXVulkanShaderConstBuffer;
   friend class GFXVulkanDevice;
public:
   typedef Map<String, GFXVulkanShaderConstHandle*> HandleMap;
   typedef Map<String, GFXShaderConstDesc> BufferMap;

   enum Stage { StageVertex, StagePixel, StageGeometry, StageCompute, StageCount };

   struct UniformBlock
   {
      U32 stageIndex;   ///< Bit index of the GFXShaderStage, as D3D11 keys buffers.
      U32 bindPoint;    ///< b#
      U32 binding;      ///< Binding in set 0.
      U32 size;
   };

   struct TextureSlot
   {
      U32 unit;
      VkImageViewType viewType;
   };

   struct VertexInput
   {
      U32 location;
      String semantic;  ///< Upper case, without the index.
      U32 index;
      bool isInteger;
   };

   GFXVulkanShader();
   virtual ~GFXVulkanShader();

   GFXShaderConstBufferRef allocConstBuffer() override;
   const Vector<GFXShaderConstDesc>& getShaderConstDesc() const override { return mShaderConsts; }
   GFXShaderConstHandle* getShaderConstHandle(const String& name) override;
   GFXShaderConstHandle* findShaderConstHandle(const String& name) override;
   U32 getAlignmentValue(const GFXShaderConstType constType) const override;
   void zombify() override { _destroyVulkanObjects(); }   // the device is going away
   void resurrect() override {}

   bool isValid() const { return mModules[StageVertex] != VK_NULL_HANDLE || mModules[StageCompute] != VK_NULL_HANDLE; }
   bool isCompute() const { return mModules[StageCompute] != VK_NULL_HANDLE; }
   /// u# registers the shader writes, bound with GFXDevice::setStorageTexture.
   const Vector<U32>& getStorageUnits() const { return mStorageUnits; }
   /// Whether the shader indexes the bindless table (HLSL space2).
   bool usesBindless() const { return mUsesBindless; }
   VkShaderModule getModule(Stage stage) const { return mModules[stage]; }
   VkPipelineLayout getPipelineLayout() const { return mPipelineLayout; }
   const Vector<VertexInput>& getVertexInputs() const { return mVertexInputs; }

   /// Changes every time the shader is (re)built; pipelines key on it.
   U32 getPipelineId() const { return mPipelineId; }

   /// Binds descriptor sets 0 (constants), 1 (textures, samplers and storage
   /// images) and, if the shader uses it, 2 (the bindless table).
   void bindResources(VkCommandBuffer cmd, GFXVulkanShaderConstBuffer* constants,
                      GFXVulkanImage* const* units, const GFXStateBlockDesc* stateDesc,
                      VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
                      GFXVulkanImage* const* storageImages = NULL, const U32* storageMips = NULL);

protected:
   bool _init() override;

private:
   struct StageCode
   {
      Vector<U32> code;
      void* reflection = NULL; ///< SpvReflectShaderModule*
   };

   void _destroyVulkanObjects();
   bool _loadStage(const Torque::Path& path, Stage stage, const Vector<GFXShaderMacro>& macros, StageCode& out);
   void _reflectResources(Stage stage, StageCode& stageCode);
   void _linkStages(StageCode& producer, StageCode& consumer);
   bool _createVulkanObjects(StageCode* stages);
   void _buildShaderConstantHandles();
   void _buildInstancingShaderConstantHandles();

   VkShaderModule mModules[StageCount];
   VkDescriptorSetLayout mSetLayouts[2];
   VkPipelineLayout mPipelineLayout;
   U32 mPipelineId;

   Vector<UniformBlock> mUniformBlocks;
   Vector<TextureSlot> mTextureSlots;
   Vector<U32> mSamplerUnits;
   Vector<U32> mStorageUnits;
   Vector<U32> mAccelUnits;   ///< t# (space1) of RaytracingAccelerationStructure resources
   bool mUsesBindless;
   Vector<VertexInput> mVertexInputs;

   HandleMap mHandles;
   BufferMap mBuffers;
   Vector<GFXShaderConstDesc> mShaderConsts;
   Vector<GFXShaderConstDesc> mSamplerDescriptions;

   /// @name Descriptor sets reused within a frame
   /// @{
   U64 mUniformSetFrame;
   Vector<VkBuffer> mUniformSetBuffers;
   VkDescriptorSet mUniformSet;
   U64 mTextureSetFrame;
   U64 mTextureSetHash;
   VkDescriptorSet mTextureSet;
   /// @}

   static U32 smNextPipelineId;
};

#endif // _GFXVULKANSHADER_H_
