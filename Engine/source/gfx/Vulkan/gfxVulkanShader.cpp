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
#include "gfx/Vulkan/gfxVulkanShader.h"
#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/Vulkan/gfxVulkanResources.h"
#include "gfx/Vulkan/gfxVulkanShaderCompiler.h"
#include "gfx/Vulkan/gfxVulkanTexture.h"

#include "gfx/gfxStateBlock.h"
#include "gfx/gfxVertexFormat.h"
#include "core/stream/fileStream.h"
#include "core/util/hashFunction.h"
#include "core/volume.h"

#include <spirv-reflect/spirv_reflect.h>

U32 GFXVulkanShader::smNextPipelineId = 1;
U32 GFXVulkanShader::smNextBlockLayoutId = 1;

static const U32 kUniformBase[GFXVulkanShader::StageCount] = { 0, 16, 32, 48 };
// Compute uses 6.5 so ray queries (RT1+) need no profile change.
static const char* const kProfiles[GFXVulkanShader::StageCount] = { "vs_6_0", "ps_6_0", "gs_6_0", "cs_6_5" };
static const GFXShaderStage kGfxStages[GFXVulkanShader::StageCount] = { VERTEX_SHADER, PIXEL_SHADER, GEOMETRY_SHADER, COMPUTE_SHADER };
static const VkShaderStageFlags kVkStages[GFXVulkanShader::StageCount] =
{
   VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_GEOMETRY_BIT, VK_SHADER_STAGE_COMPUTE_BIT
};

/// Bit index of a stage flag: the stage number D3D11 keys constant buffers by.
static U32 stageIndexOf(U32 stageFlag)
{
   for (U32 i = 0; i < 32; i++)
      if (stageFlag & (1 << i))
         return i;
   return 0;
}

//-----------------------------------------------------------------------------
// Handles
//-----------------------------------------------------------------------------

GFXVulkanShaderConstHandle::GFXVulkanShaderConstHandle(GFXVulkanShader* shader)
   : mShader(shader),
     mStageFlags(0),
     mInstancingConstant(false),
     mLayoutId(0)
{
   mValid = false;
   for (U32 i = 0; i < StageSlotCount; i++)
      mBlockIndex[i] = -1;
}

GFXVulkanShaderConstHandle::GFXVulkanShaderConstHandle(GFXVulkanShader* shader, const GFXShaderConstDesc& desc)
   : mDesc(desc),
     mShader(shader),
     mStageFlags(desc.shaderStage),
     mInstancingConstant(false),
     mLayoutId(0)
{
   mValid = desc.constType != GFXSCT_ConstBuffer;
   for (U32 i = 0; i < StageSlotCount; i++)
      mBlockIndex[i] = -1;
   addDesc(desc.shaderStage, desc);
}

void GFXVulkanShaderConstHandle::addDesc(GFXShaderStage stage, const GFXShaderConstDesc& desc)
{
   const U32 slot = stageIndexOf(stage);
   AssertFatal(slot < StageSlotCount && (U32)stage == (1U << slot), "GFXVulkanShaderConstHandle::addDesc - bad stage");
   if (slot < StageSlotCount)
      mStageDescs[slot] = desc;
}

const GFXShaderConstDesc& GFXVulkanShaderConstHandle::getDesc(GFXShaderStage stage) const
{
   const U32 slot = stageIndexOf(stage);
   AssertFatal(slot < StageSlotCount && (U32)stage == (1U << slot), "GFXVulkanShaderConstHandle::getDesc - bad stage");
   return mStageDescs[slot < StageSlotCount ? slot : 0];
}

void GFXVulkanShaderConstHandle::_clearDescs()
{
   for (U32 i = 0; i < StageSlotCount; i++)
   {
      mStageDescs[i] = GFXShaderConstDesc();
      mBlockIndex[i] = -1;
   }
}

//-----------------------------------------------------------------------------
// Constant buffer (CPU side mirrors GFXD3D11ShaderConstBuffer)
//-----------------------------------------------------------------------------

GFXVulkanShaderConstBuffer::GFXVulkanShaderConstBuffer(GFXVulkanShader* shader)
   : mLayoutId(0)
{
   mShader = shader;
}

GFXVulkanShaderConstBuffer::~GFXVulkanShaderConstBuffer()
{
   _clearBlocks();
   if (mShader)
      mShader->_unlinkBuffer(this);
}

GFXShader* GFXVulkanShaderConstBuffer::getShader()
{
   return mShader;
}

void GFXVulkanShaderConstBuffer::_clearBlocks()
{
   for (U32 i = 0; i < mBlocks.size(); i++)
      delete[] mBlocks[i].data;
   mBlocks.clear();
   mLayoutId = 0;
}

void GFXVulkanShaderConstBuffer::_buildBlocks(GFXVulkanShader* shader)
{
   _clearBlocks();
   const Vector<GFXVulkanShader::BlockInfo>& layout = shader->mBlockLayout;
   mBlocks.setSize(layout.size());
   for (U32 i = 0; i < layout.size(); i++)
   {
      Block& block = mBlocks[i];
      block.data = new U8[layout[i].size];
      dMemset(block.data, 0, layout[i].size);
      block.size = layout[i].size;
      block.bindPoint = layout[i].bindPoint;
      block.stageIndex = layout[i].stageIndex;
      block.dirty = true;
      block.frame = 0;
   }
   mLayoutId = shader->mBlockLayoutId;
}

S32 GFXVulkanShaderConstBuffer::_findBlock(U32 layoutId, S32 index, U32 bindPoint, U32 stageIndex) const
{
   // The index is good for a buffer laid out as the caller's layout says;
   // otherwise (a buffer from before a failed reload) look the block up.
   if (layoutId == mLayoutId)
      return index;
   for (U32 i = 0; i < mBlocks.size(); i++)
      if (mBlocks[i].bindPoint == bindPoint && mBlocks[i].stageIndex == stageIndex)
         return i;
   return -1;
}

void GFXVulkanShaderConstBuffer::onShaderReload(GFXVulkanShader* shader)
{
   AssertFatal(shader == mShader, "GFXVulkanShaderConstBuffer::onShaderReload - wrong shader");
   _buildBlocks(shader);
   mWasLost = true;
}

bool GFXVulkanShaderConstBuffer::getBlockMemory(U32 layoutId, S32 index, U32 bindPoint, U32 stageIndex,
                                                GFXVulkanBufferAlloc& out)
{
   const S32 i = _findBlock(layoutId, index, bindPoint, stageIndex);
   if (i < 0 || !mBlocks[i].data)
      return false;

   Block& block = mBlocks[i];
   GFXVulkanDevice* device = VKDEVICE;
   const U64 frame = device->getFrameNumber();
   if (block.dirty || block.frame != frame || !block.alloc.buffer)
   {
      block.alloc = device->allocUniform(block.size);
      dMemcpy(block.alloc.ptr, block.data, block.size);
      block.dirty = false;
      block.frame = frame;
   }
   out = block.alloc;
   mWasLost = false;
   return true;
}

void GFXVulkanShaderConstBuffer::_setMatrix(const GFXShaderConstDesc& desc, const U32 inSize, const void* data, Block& block)
{
   U8* base = block.data + desc.offset;
   const U32 room = desc.offset < block.size ? block.size - desc.offset : 0;

   if (desc.constType == GFXSCT_Float4x4)
   {
      const U32 size = getMin(inSize, room);
      if (dMemcmp(base, data, size) != 0)
      {
         dMemcpy(base, data, size);
         block.dirty = true;
      }
      return;
   }

   // Copy N rows of 4 columns per matrix, as D3D11 lays them out.
   U32 rowBytes;
   switch (desc.constType)
   {
   case GFXSCT_Float2x2: rowBytes = 24; break;
   case GFXSCT_Float3x3: rowBytes = 44; break;
   case GFXSCT_Float3x4: rowBytes = 48; break;
   case GFXSCT_Float4x3: rowBytes = 48; break;
   default:
      AssertFatal(false, "GFXVulkanShaderConstBuffer::_setMatrix - unhandled matrix type");
      return;
   }

   U32 dstOffset = 0;
   const U8* src = static_cast<const U8*>(data);
   const U8* end = src + inSize;
   for (; src < end && dstOffset + rowBytes <= room; src += sizeof(MatrixF), dstOffset += rowBytes)
   {
      if (dMemcmp(base + dstOffset, src, rowBytes) != 0)
      {
         dMemcpy(base + dstOffset, src, rowBytes);
         block.dirty = true;
      }
   }
}

void GFXVulkanShaderConstBuffer::_internalSet(GFXShaderConstHandle* handle, const U32 inSize, const void* data)
{
   AssertFatal(handle && handle->isValid(), "GFXVulkanShaderConstBuffer::_internalSet - invalid handle");
   GFXVulkanShaderConstHandle* vkHandle = static_cast<GFXVulkanShaderConstHandle*>(handle);
   AssertFatal(mShader == vkHandle->mShader, "GFXVulkanShaderConstBuffer::_internalSet - handle from another shader");

   for (U32 slot = 0; slot < GFXVulkanShaderConstHandle::StageSlotCount; slot++)
   {
      if (!(vkHandle->mStageFlags & (1U << slot)))
         continue;

      const GFXShaderConstDesc& desc = vkHandle->mStageDescs[slot];

      if (vkHandle->mInstancingConstant)
      {
         if (mInstPtr)
            dMemcpy(mInstPtr + desc.offset, data, inSize);
         return;
      }

      const S32 index = _findBlock(vkHandle->mLayoutId, vkHandle->mBlockIndex[slot], (U32)desc.bindPoint, slot);
      if (index < 0 || !mBlocks[index].data)
         continue;
      Block& block = mBlocks[index];

      switch (desc.constType)
      {
      case GFXSCT_Float2x2:
      case GFXSCT_Float3x3:
      case GFXSCT_Float3x4:
      case GFXSCT_Float4x3:
      case GFXSCT_Float4x4:
         _setMatrix(desc, inSize, data, block);
         continue;
      default:
         break;
      }

      U32 size = inSize;
      if (desc.constType == GFXSCT_Float2 && size > sizeof(Point2F))
         size = desc.size;
      if (desc.offset >= block.size)
         continue;
      size = getMin(size, block.size - desc.offset);

      U8* dst = block.data + desc.offset;
      if (dMemcmp(dst, data, size) != 0)
      {
         dMemcpy(dst, data, size);
         block.dirty = true;
      }
   }
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const F32 fv) { _internalSet(handle, sizeof(F32), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point2F& fv) { _internalSet(handle, sizeof(Point2F), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point3F& fv) { _internalSet(handle, sizeof(Point3F), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point4F& fv) { _internalSet(handle, sizeof(Point4F), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const PlaneF& fv) { _internalSet(handle, sizeof(PlaneF), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const LinearColorF& fv) { _internalSet(handle, sizeof(Point4F), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point2I& fv) { _internalSet(handle, sizeof(Point2I), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point3I& fv) { _internalSet(handle, sizeof(Point3I), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point4I& fv) { _internalSet(handle, sizeof(Point4I), &fv); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<F32>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point2F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point3F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point4F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<S32>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point2I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point3I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point4I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const S32 fv)
{
   // Sampler registers are fixed in HLSL; only GLSL sets them.
   if (static_cast<GFXVulkanShaderConstHandle*>(handle)->isSampler())
      return;
   _internalSet(handle, sizeof(S32), &fv);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const MatrixF& mat, const GFXShaderConstType matrixType)
{
   GFXVulkanShaderConstHandle* vkHandle = static_cast<GFXVulkanShaderConstHandle*>(handle);
   AssertFatal(!vkHandle->isSampler(), "GFXVulkanShaderConstBuffer::set - handle is a sampler");

   // Instance data takes the matrix as it is; only the constant buffer
   // wants it transposed, so don't transpose for instanced draws (the
   // object transform of every instanced mesh, shadow passes included).
   if (vkHandle->mInstancingConstant)
   {
      if (matrixType == GFXSCT_Float4x4 && mInstPtr)
      {
         const GFXShaderConstDesc& desc = vkHandle->getDesc(PIXEL_SHADER);
         dMemcpy(mInstPtr + desc.offset, mat, sizeof(mat));
      }
      return;
   }

   // The same data D3D11 uploads: transposed, except 4x3 (skinning).
   if (matrixType == GFXSCT_Float4x3)
   {
      _internalSet(handle, sizeof(MatrixF), &mat);
      return;
   }
   MatrixF transposed;
   mat.transposeTo(transposed);
   _internalSet(handle, sizeof(MatrixF), &transposed);
}

void GFXVulkanShaderConstBuffer::set(GFXShaderConstHandle* handle, const MatrixF* mat, const U32 arraySize,
                                     const GFXShaderConstType matrixType)
{
   GFXVulkanShaderConstHandle* vkHandle = static_cast<GFXVulkanShaderConstHandle*>(handle);
   AssertFatal(!vkHandle->isSampler(), "GFXVulkanShaderConstBuffer::set - handle is a sampler");
   if (vkHandle->mInstancingConstant)
      return;

   static Vector<MatrixF> transposed;
   if (arraySize > transposed.size())
      transposed.setSize(arraySize);
   if (matrixType == GFXSCT_Float4x3)
      dMemcpy(transposed.address(), mat, arraySize * sizeof(MatrixF));
   else
      for (U32 i = 0; i < arraySize; i++)
         mat[i].transposeTo(transposed[i]);

   _internalSet(handle, sizeof(MatrixF) * arraySize, transposed.address());
}

//-----------------------------------------------------------------------------
// Shader
//-----------------------------------------------------------------------------

GFXVulkanShader::GFXVulkanShader()
   : mPipelineLayout(VK_NULL_HANDLE),
     mPipelineId(0),
     mUniformSetFrame(0),
     mUniformSet(VK_NULL_HANDLE),
     mTextureSetFrame(0),
     mTextureSetHash(0),
     mTextureSet(VK_NULL_HANDLE),
     mUsesBindless(false),
     mBlockLayoutId(0)
{
   for (U32 i = 0; i < StageCount; i++)
      mModules[i] = VK_NULL_HANDLE;
   mSetLayouts[0] = mSetLayouts[1] = VK_NULL_HANDLE;
}

GFXVulkanShader::~GFXVulkanShader()
{
   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
      delete i->value;
   mHandles.clear();
   _destroyVulkanObjects();
}

void GFXVulkanShader::_destroyVulkanObjects()
{
   if (!GFX)
      return;
   GFXVulkanDevice* device = VKDEVICE;
   if (mPipelineId)
      device->releaseShaderPipelines(mPipelineId);
   mPipelineId = 0;

   VkShaderModule modules[StageCount];
   for (U32 i = 0; i < StageCount; i++)
   {
      modules[i] = mModules[i];
      mModules[i] = VK_NULL_HANDLE;
   }
   VkDescriptorSetLayout set0 = mSetLayouts[0];
   VkDescriptorSetLayout set1 = mSetLayouts[1];
   VkPipelineLayout layout = mPipelineLayout;
   mSetLayouts[0] = mSetLayouts[1] = VK_NULL_HANDLE;
   mPipelineLayout = VK_NULL_HANDLE;

   device->deferDestroy([device, modules, set0, set1, layout]()
   {
      VkDevice dev = device->getDevice();
      for (U32 i = 0; i < StageCount; i++)
         if (modules[i])
            vkDestroyShaderModule(dev, modules[i], NULL);
      if (layout) vkDestroyPipelineLayout(dev, layout, NULL);
      if (set0) vkDestroyDescriptorSetLayout(dev, set0, NULL);
      if (set1) vkDestroyDescriptorSetLayout(dev, set1, NULL);
   });

   mUniformSet = VK_NULL_HANDLE;
   mTextureSet = VK_NULL_HANDLE;
   mUniformSetFrame = mTextureSetFrame = 0;
}

bool GFXVulkanShader::_init()
{
   PROFILE_SCOPE(GFXVulkanShader_init);

   _destroyVulkanObjects();
   mUniformBlocks.clear();
   mTextureSlots.clear();
   mSamplerUnits.clear();
   mStorageUnits.clear();
   mAccelUnits.clear();
   mUsesBindless = false;
   mVertexInputs.clear();
   mShaderConsts.clear();
   mSamplerDescriptions.clear();
   mTextureOnlySamplers.clear();
   mBuffers.clear();

   // The system-wide macros, the shader's own, then what D3D11 adds plus
   // TORQUE_VULKAN for code that needs to know.
   Vector<GFXShaderMacro> macros;
   macros.merge(smGlobalMacros);
   macros.merge(mMacros);
   macros.increment();
   macros.last().name = "TORQUE_SM";
   macros.last().value = "50";
   macros.increment();
   macros.last().name = "TORQUE_VULKAN";
   macros.last().value = "1";

   StageCode stages[StageCount];
   const Torque::Path* files[StageCount] = { &mVertexFile, &mPixelFile, &mGeometryFile, &mComputeFile };
   // A compute shader stands alone, as on D3D11.
   const bool compute = !mComputeFile.isEmpty();
   bool ok = true;
   for (U32 i = 0; i < StageCount && ok; i++)
   {
      if (files[i]->isEmpty() || compute != (i == StageCompute))
         continue;
      ok = _loadStage(*files[i], (Stage)i, macros, stages[i]);
      if (ok)
      {
         // For dxilCheckShaders(): the same file and macros, as D3D12's.
         static const char* const kStagePrefixes[StageCount] = { "vs", "ps", "gs", "cs" };
         Vector<GFXVulkanShaderCompiler::Macro> noted;
         for (U32 k = 0; k < macros.size(); k++)
         {
            GFXVulkanShaderCompiler::Macro m = { macros[k].name, macros[k].value };
            noted.push_back(m);
         }
         GFXVulkanShaderCompiler::noteLoaded(files[i]->getFullPath(), kStagePrefixes[i], noted);
      }
   }
   if (ok && compute && !VKDEVICE->supportsCompute())
   {
      Con::errorf("GFXVulkanShader::_init - the device can't run compute shaders ('%s')", mDescription.c_str());
      ok = false;
   }
   if (ok && !compute && stages[StageVertex].code.empty())
   {
      Con::errorf("GFXVulkanShader::_init - no vertex shader in '%s'", mDescription.c_str());
      ok = false;
   }

   if (ok)
   {
      // Reflection runs on the code as compiled; the patches below only
      // change decoration values, so its word offsets stay valid.
      for (U32 i = 0; i < StageCount; i++)
      {
         if (stages[i].code.empty())
            continue;
         SpvReflectShaderModule* module = new SpvReflectShaderModule;
         if (spvReflectCreateShaderModule(stages[i].code.size() * sizeof(U32), stages[i].code.address(), module) != SPV_REFLECT_RESULT_SUCCESS)
         {
            delete module;
            Con::errorf("GFXVulkanShader::_init - could not reflect SPIR-V for '%s'", files[i]->getFullPath().c_str());
            ok = false;
            break;
         }
         stages[i].reflection = module;
      }
   }

   if (ok)
   {
      for (U32 i = 0; i < StageCount; i++)
         if (stages[i].reflection)
            _reflectResources((Stage)i, stages[i]);
      _addTextureOnlySamplers();

      // A sampler takes its type from the texture on its unit, so callers
      // that pick setCubeTexture by type (light cookies) bind a cube map.
      for (U32 i = 0; i < mSamplerDescriptions.size(); i++)
         for (U32 j = 0; j < mTextureSlots.size(); j++)
            if (mTextureSlots[j].unit == mSamplerDescriptions[i].samplerReg)
            {
               if (mTextureSlots[j].viewType == VK_IMAGE_VIEW_TYPE_CUBE)
                  mSamplerDescriptions[i].constType = GFXSCT_SamplerCube;
               else if (mTextureSlots[j].viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY)
                  mSamplerDescriptions[i].constType = GFXSCT_SamplerCubeArray;
               break;
            }

      // Match each stage's inputs to the previous stage's outputs by
      // semantic, as D3D does.
      StageCode* previous = &stages[StageVertex];
      if (stages[StageGeometry].reflection)
      {
         _linkStages(*previous, stages[StageGeometry]);
         previous = &stages[StageGeometry];
      }
      if (stages[StagePixel].reflection)
         _linkStages(*previous, stages[StagePixel]);

      ok = _createVulkanObjects(stages);
   }

   for (U32 i = 0; i < StageCount; i++)
   {
      if (stages[i].reflection)
      {
         SpvReflectShaderModule* module = (SpvReflectShaderModule*)stages[i].reflection;
         spvReflectDestroyShaderModule(module);
         delete module;
      }
   }

   // Constant buffers allocated from here on hold mBuffers' blocks.
   _buildBlockLayout();

   if (!ok)
   {
      _destroyVulkanObjects();
      return false;
   }

   mPipelineId = smNextPipelineId++;

   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
      i->value->clear();
   _buildShaderConstantHandles();

   for (U32 i = 0; i < mActiveBuffers.size(); i++)
      static_cast<GFXVulkanShaderConstBuffer*>(mActiveBuffers[i])->onShaderReload(this);

   return true;
}

bool GFXVulkanShader::_loadStage(const Torque::Path& path, Stage stage, const Vector<GFXShaderMacro>& macros, StageCode& out)
{
   PROFILE_SCOPE(GFXVulkanShader_loadStage);

   // Shaders that trace rays (TORQUE_RAY_QUERY) need shader model 6.5 in every stage.
   const char* profile = kProfiles[stage];
   for (U32 i = 0; i < macros.size(); i++)
      if (macros[i].name == String("TORQUE_RAY_QUERY"))
      {
         static const char* const rayQueryProfiles[StageCount] = { "vs_6_5", "ps_6_5", "gs_6_5", "cs_6_5" };
         profile = rayQueryProfiles[stage];
      }

   // Cached SPIR-V lives next to the source, like D3D11's .tso files, named
   // by a hash of everything that changes the output.
   String key = String::ToString("%s;vk3;", profile);
   for (U32 i = 0; i < macros.size(); i++)
      key += macros[i].name + "=" + macros[i].value + ";";
   Torque::Path cachePath = path;
   cachePath.setExtension("spv");
   cachePath.setFileName(cachePath.getFileName() + "_" + Torque::getStringHash64(key));

   // The files it included, one a line, beside it: the cache is stale once
   // any of them is newer, as much as the source itself. One cached without
   // the list (before it was kept) compiles again.
   Torque::Path depsPath = cachePath;
   depsPath.setExtension("spvdeps");

   if (Torque::FS::IsFile(cachePath) && _cacheIsCurrent(path, cachePath, depsPath))
   {
      FileStream fs;
      if (fs.open(cachePath, Torque::FS::File::Read))
      {
         const U32 size = fs.getStreamSize();
         if (size >= 20 && (size % 4) == 0)
         {
            out.code.setSize(size / 4);
            fs.read(size, out.code.address());
            if (out.code[0] == 0x07230203)
               return true;
         }
         out.code.clear();
      }
   }

   Vector<GFXVulkanShaderCompiler::Macro> compileMacros;
   for (U32 i = 0; i < macros.size(); i++)
   {
      compileMacros.increment();
      compileMacros.last().name = macros[i].name;
      compileMacros.last().value = macros[i].value;
   }

   String log;
   Vector<String> includes;
   const bool compiled = GFXVulkanShaderCompiler::compile(path.getFullPath(), profile, compileMacros,
                                                          kUniformBase[stage], out.code, log, &includes);
   if (log.isNotEmpty())
   {
      if (!compiled && smLogErrors)
         Con::errorf("GFXVulkanShader - failed to compile '%s':\n%s", path.getFullPath().c_str(), log.c_str());
      else if (compiled && smLogWarnings)
         Con::warnf("GFXVulkanShader - '%s' compiled with warnings:\n%s", path.getFullPath().c_str(), log.c_str());
   }
   if (!compiled)
   {
      if (log.isEmpty() && smLogErrors)
         Con::errorf("GFXVulkanShader - failed to compile '%s'", path.getFullPath().c_str());
      return false;
   }

   FileStream fs;
   if (fs.open(cachePath, Torque::FS::File::Write))
   {
      fs.write(out.code.size() * sizeof(U32), out.code.address());
      fs.close();
      FileStream deps;
      if (deps.open(depsPath, Torque::FS::File::Write))
         for (U32 i = 0; i < includes.size(); i++)
            deps.writeLine((const U8*)includes[i].c_str());
   }
   return true;
}

bool GFXVulkanShader::_cacheIsCurrent(const Torque::Path& source, const Torque::Path& cachePath,
                                      const Torque::Path& depsPath)
{
   Torque::FS::FileNodeRef cached = Torque::FS::GetFileNode(cachePath);
   Torque::FS::FileNodeRef src = Torque::FS::GetFileNode(source);
   if (cached == NULL || src == NULL || cached->getModifiedTime() < src->getModifiedTime())
      return false;
   FileStream deps;
   if (!deps.open(depsPath, Torque::FS::File::Read))
      return false;
   char line[1024];
   while (deps.getStatus() == Stream::Ok)
   {
      deps.readLine((U8*)line, sizeof(line));
      if (!line[0])
         continue;
      Torque::FS::FileNodeRef include = Torque::FS::GetFileNode(line);
      if (include == NULL || cached->getModifiedTime() < include->getModifiedTime())
         return false;
   }
   return true;
}

/// Upper-case semantic and index from a DXC stage variable name such as
/// "in.var.TEXCOORD3" (TEXCOORD, 3).
static String parseSemantic(const char* name, U32& outIndex)
{
   String s(name ? name : "");
   const char* prefixes[] = { "in.var.", "out.var." };
   for (U32 i = 0; i < 2; i++)
      if (s.find(prefixes[i]) == 0)
         s = s.substr(dStrlen(prefixes[i]));

   U32 end = s.length();
   while (end > 0 && dIsdigit(s[end - 1]))
      end--;
   outIndex = end < s.length() ? dAtoui(s.c_str() + end) : 0;
   return String::ToUpper(s.substr(0, end));
}

static GFXShaderConstType constTypeFromReflection(const SpvReflectTypeDescription* type)
{
   if (!type)
      return GFXSCT_Uknown;
   const SpvReflectTypeFlags flags = type->type_flags;
   const SpvReflectNumericTraits& numeric = type->traits.numeric;

   if (flags & SPV_REFLECT_TYPE_FLAG_MATRIX)
   {
      // DXC turns HLSL floatRxC into C-component vectors x R, so SPIR-V's
      // column count is HLSL's row count.
      const U32 rows = numeric.matrix.column_count;
      const U32 cols = numeric.matrix.row_count;
      if (rows == 2 && cols == 2) return GFXSCT_Float2x2;
      if (rows == 3) return cols == 4 ? GFXSCT_Float3x4 : GFXSCT_Float3x3;
      if (rows == 4) return cols == 3 ? GFXSCT_Float4x3 : GFXSCT_Float4x4;
      return GFXSCT_Uknown;
   }

   const U32 components = (flags & SPV_REFLECT_TYPE_FLAG_VECTOR) ? getMax(numeric.vector.component_count, 1U) : 1;
   if (components > 4)
      return GFXSCT_Uknown;
   if (flags & SPV_REFLECT_TYPE_FLAG_FLOAT)
      return (GFXShaderConstType)(GFXSCT_Float + components - 1);
   if (flags & SPV_REFLECT_TYPE_FLAG_BOOL)
      return (GFXShaderConstType)(GFXSCT_Bool + components - 1);
   if (flags & SPV_REFLECT_TYPE_FLAG_INT)
      return numeric.scalar.signedness ? (GFXShaderConstType)(GFXSCT_Int + components - 1)
                                       : (GFXShaderConstType)(GFXSCT_UInt + components - 1);
   return GFXSCT_Uknown;
}

static VkImageViewType viewTypeFromReflection(const SpvReflectImageTraits& image)
{
   switch (image.dim)
   {
   case SpvDim3D:   return VK_IMAGE_VIEW_TYPE_3D;
   case SpvDimCube: return image.arrayed ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
   default:         return image.arrayed ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
   }
}

void GFXVulkanShader::_reflectResources(Stage stage, StageCode& stageCode)
{
   SpvReflectShaderModule* module = (SpvReflectShaderModule*)stageCode.reflection;
   const GFXShaderStage gfxStage = kGfxStages[stage];
   const Torque::Path* files[StageCount] = { &mVertexFile, &mPixelFile, &mGeometryFile, &mComputeFile };

   U32 count = 0;
   spvReflectEnumerateDescriptorBindings(module, &count, NULL);
   Vector<SpvReflectDescriptorBinding*> bindings;
   bindings.setSize(count);
   spvReflectEnumerateDescriptorBindings(module, &count, bindings.address());

   // Textures and samplers declared without a register (effect-style
   // "SamplerState s { ... };") get DXC's implicit set 0 bindings. D3D gives
   // them the lowest register not taken explicitly, so do the same.
   U32 usedTex = 0, usedSamp = 0;
   for (U32 b = 0; b < count; b++)
   {
      const SpvReflectDescriptorBinding* binding = bindings[b];
      if (binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE && binding->binding >= (U32)GFXVulkanShaderCompiler::TextureCompileBase)
         usedTex |= 1U << ((binding->binding - GFXVulkanShaderCompiler::TextureCompileBase) & 31);
      else if (binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER && binding->binding >= (U32)GFXVulkanShaderCompiler::SamplerCompileBase)
         usedSamp |= 1U << ((binding->binding - GFXVulkanShaderCompiler::SamplerCompileBase) & 31);
   }
   Vector<SpvReflectDescriptorBinding*> implicit;
   for (U32 b = 0; b < count; b++)
   {
      SpvReflectDescriptorBinding* binding = bindings[b];
      if (binding->set == GFXVulkanDevice::BindlessSet)
         continue;
      const bool tex = binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE && binding->binding < (U32)GFXVulkanShaderCompiler::TextureCompileBase;
      const bool samp = binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER && binding->binding < (U32)GFXVulkanShaderCompiler::SamplerCompileBase;
      if (tex || samp)
         implicit.push_back(binding);
   }
   for (U32 i = 1; i < implicit.size(); i++)
      for (U32 j = i; j > 0 && implicit[j]->binding < implicit[j - 1]->binding; j--)
         std::swap(implicit[j], implicit[j - 1]);
   Vector<U32> implicitUnit;
   for (U32 i = 0; i < implicit.size(); i++)
   {
      U32& used = implicit[i]->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER ? usedSamp : usedTex;
      U32 unit = 0;
      while (unit < 31 && (used & (1U << unit)))
         unit++;
      used |= 1U << unit;
      implicitUnit.push_back(unit);
   }
   auto unitOf = [&](const SpvReflectDescriptorBinding* binding, U32 base) -> U32
   {
      for (U32 i = 0; i < implicit.size(); i++)
         if (implicit[i] == binding)
            return implicitUnit[i];
      return binding->binding - base;
   };

   for (U32 b = 0; b < count; b++)
   {
      SpvReflectDescriptorBinding* binding = bindings[b];
      if (binding->set == GFXVulkanDevice::BindlessSet)
      {
         // space2: the device's bindless tables, runtime arrays of 2D textures (t0)
         // and cube maps (t1).
         if (binding->binding > 1 || binding->descriptor_type != SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
            Con::errorf("GFXVulkanShader - '%s': space2 holds only the bindless texture arrays at t0 and t1 ('%s')",
                        files[stage]->getFullPath().c_str(), binding->name ? binding->name : "?");
         else if (!VKDEVICE->hasBindless())
            Con::errorf("GFXVulkanShader - '%s' indexes the bindless table, which this device lacks",
                        files[stage]->getFullPath().c_str());
         else
            mUsesBindless = true;
         continue;
      }
      switch (binding->descriptor_type)
      {
      case SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
      {
         const SpvReflectBlockVariable& block = binding->block;
         U32 size = getMax(block.size, block.padded_size);
         for (U32 m = 0; m < block.member_count; m++)
            size = getMax(size, block.members[m].offset + block.members[m].size);
         size = (size + 15) & ~15U;

         GFXShaderConstDesc desc;
         desc.name = binding->name && binding->name[0] ? String(binding->name) : String("$Globals");
         if (desc.name == String("$Globals") || desc.name == String("$Params"))
            desc.name = desc.name + "_" + files[stage]->getFileName();
         desc.size = size;
         desc.constType = GFXSCT_ConstBuffer;
         desc.shaderStage = gfxStage;
         desc.samplerReg = -1;
         desc.bindPoint = (S32)binding->binding - (S32)kUniformBase[stage];
         desc.arraySize = 1;
         mBuffers[desc.name] = desc;

         UniformBlock ub;
         ub.stageIndex = stageIndexOf(gfxStage);
         ub.bindPoint = desc.bindPoint;
         ub.binding = binding->binding;
         ub.size = size;
         mUniformBlocks.push_back(ub);

         for (U32 m = 0; m < block.member_count; m++)
         {
            const SpvReflectBlockVariable& member = block.members[m];
            if (member.type_description && (member.type_description->type_flags & SPV_REFLECT_TYPE_FLAG_STRUCT))
               continue; // structs aren't exposed on D3D11 either

            GFXShaderConstDesc varDesc;
            varDesc.name = String(member.name ? member.name : "");
            if (varDesc.name.find("$") != 0)
               varDesc.name = String::ToString("$%s", varDesc.name.c_str());
            varDesc.bindPoint = desc.bindPoint;
            varDesc.offset = member.offset;
            varDesc.size = member.size;
            varDesc.shaderStage = gfxStage;
            varDesc.samplerReg = -1;
            varDesc.constType = constTypeFromReflection(member.type_description);
            U32 elements = 1;
            for (U32 d = 0; d < member.array.dims_count; d++)
               elements *= getMax(member.array.dims[d], 1U);
            varDesc.arraySize = elements;
            mShaderConsts.push_back(varDesc);
         }
         break;
      }

      case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
      {
         const U32 unit = unitOf(binding, GFXVulkanShaderCompiler::TextureCompileBase);
         stageCode.code[binding->word_offset.set] = 1;
         stageCode.code[binding->word_offset.binding] = GFXVulkanDevice::TextureBindingBase + unit;

         bool known = false;
         for (U32 i = 0; i < mTextureSlots.size(); i++)
            known |= mTextureSlots[i].unit == unit;
         if (!known)
         {
            TextureSlot slot;
            slot.unit = unit;
            slot.viewType = viewTypeFromReflection(binding->image);
            mTextureSlots.push_back(slot);
         }

         // TORQUE_UNIFORM_SAMPLER2D(X) declares texture_X and sampler X;
         // the sampler's handle, $X, is the one materials bind texture_X by.
         const char* name = binding->name ? binding->name : "";
         if (dStrStartsWith(name, "texture_") && name[8])
         {
            GFXShaderConstDesc desc;
            desc.name = String::ToString("$%s", name + 8);
            desc.constType = GFXSCT_Sampler;
            desc.samplerReg = unit;
            desc.bindPoint = -1;
            desc.shaderStage = gfxStage;
            desc.arraySize = 1;
            mTextureOnlySamplers.push_back(desc);
         }
         break;
      }

      case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER:
      {
         const U32 unit = unitOf(binding, GFXVulkanShaderCompiler::SamplerCompileBase);
         stageCode.code[binding->word_offset.set] = 1;
         stageCode.code[binding->word_offset.binding] = GFXVulkanDevice::SamplerBindingBase + unit;

         if (mSamplerUnits.find_next(unit) == -1)
            mSamplerUnits.push_back(unit);

         GFXShaderConstDesc desc;
         desc.name = String(binding->name ? binding->name : "");
         if (desc.name.find("$") != 0)
            desc.name = String::ToString("$%s", desc.name.c_str());
         desc.constType = GFXSCT_Sampler;
         desc.samplerReg = unit;
         desc.bindPoint = -1;
         desc.shaderStage = gfxStage;
         desc.arraySize = getMax(binding->count, 1U);
         mSamplerDescriptions.push_back(desc);
         break;
      }

      case SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_IMAGE:
      {
         const U32 unit = binding->binding >= (U32)GFXVulkanShaderCompiler::UavCompileBase
                              ? binding->binding - GFXVulkanShaderCompiler::UavCompileBase : 0;
         if (unit >= GFXVulkanDevice::MaxStorageUnits || binding->image.dim != SpvDim2D || binding->image.arrayed)
         {
            Con::errorf("GFXVulkanShader - '%s': storage image '%s' must be an RWTexture2D at u0-u%u",
                        files[stage]->getFullPath().c_str(), binding->name ? binding->name : "?",
                        GFXVulkanDevice::MaxStorageUnits - 1);
            break;
         }
         stageCode.code[binding->word_offset.set] = 1;
         stageCode.code[binding->word_offset.binding] = GFXVulkanDevice::StorageImageBindingBase + unit;
         if (mStorageUnits.find_next(unit) == -1)
            mStorageUnits.push_back(unit);
         break;
      }

      case SPV_REFLECT_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
      {
         // Declared at t#, space1 (set 1 to DXC) so it doesn't take a texture register.
         const U32 unit = binding->set == 1 ? binding->binding : GFXVulkanDevice::MaxAccelUnits;
         if (unit >= GFXVulkanDevice::MaxAccelUnits || !VKDEVICE->getRayTracingCaps().accelerationStructures)
         {
            Con::errorf("GFXVulkanShader - '%s': acceleration structure '%s' needs ray tracing support and "
                        "register(t0-t%u, space1)",
                        files[stage]->getFullPath().c_str(), binding->name ? binding->name : "?",
                        GFXVulkanDevice::MaxAccelUnits - 1);
            break;
         }
         stageCode.code[binding->word_offset.set] = 1;
         stageCode.code[binding->word_offset.binding] = GFXVulkanDevice::AccelBindingBase + unit;
         if (mAccelUnits.find_next(unit) == -1)
            mAccelUnits.push_back(unit);
         break;
      }

      default:
         Con::warnf("GFXVulkanShader - '%s' uses resource '%s' of a kind the Vulkan backend doesn't bind yet",
                    files[stage]->getFullPath().c_str(), binding->name ? binding->name : "?");
         break;
      }
   }

   if (stage == StageVertex)
   {
      U32 inputCount = 0;
      spvReflectEnumerateInputVariables(module, &inputCount, NULL);
      Vector<SpvReflectInterfaceVariable*> inputs;
      inputs.setSize(inputCount);
      spvReflectEnumerateInputVariables(module, &inputCount, inputs.address());
      for (U32 i = 0; i < inputCount; i++)
      {
         const SpvReflectInterfaceVariable* var = inputs[i];
         if (var->built_in != -1 || (var->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN))
            continue;
         VertexInput input;
         input.location = var->location;
         input.semantic = parseSemantic(var->name, input.index);
         input.isInteger = var->type_description &&
                           (var->type_description->type_flags & SPV_REFLECT_TYPE_FLAG_INT) &&
                           !(var->type_description->type_flags & SPV_REFLECT_TYPE_FLAG_FLOAT);

         // A matrix or array input takes one location per row/element; D3D
         // feeds each from the next semantic index (TEXCOORD5, 6, 7, ...).
         U32 locations = 1;
         if (var->type_description && (var->type_description->type_flags & SPV_REFLECT_TYPE_FLAG_MATRIX))
            locations = getMax(var->numeric.matrix.column_count, 1U);
         for (U32 d = 0; d < var->array.dims_count; d++)
            locations *= getMax(var->array.dims[d], 1U);
         for (U32 l = 0; l < locations; l++)
         {
            VertexInput element = input;
            element.location = input.location + l;
            element.index = input.index + l;
            mVertexInputs.push_back(element);
         }
      }
   }
}

void GFXVulkanShader::_linkStages(StageCode& producer, StageCode& consumer)
{
   SpvReflectShaderModule* out = (SpvReflectShaderModule*)producer.reflection;
   SpvReflectShaderModule* in = (SpvReflectShaderModule*)consumer.reflection;

   U32 outCount = 0;
   spvReflectEnumerateOutputVariables(out, &outCount, NULL);
   Vector<SpvReflectInterfaceVariable*> outputs;
   outputs.setSize(outCount);
   spvReflectEnumerateOutputVariables(out, &outCount, outputs.address());

   Map<String, U32> locations;
   U32 nextFree = 0;
   for (U32 i = 0; i < outCount; i++)
   {
      const SpvReflectInterfaceVariable* var = outputs[i];
      if (var->built_in != -1 || (var->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN))
         continue;
      U32 index;
      const String semantic = parseSemantic(var->name, index);
      locations[String::ToString("%s%u", semantic.c_str(), index)] = var->location;
      nextFree = getMax(nextFree, var->location + 4); // matrices take up to 4
   }

   U32 inCount = 0;
   spvReflectEnumerateInputVariables(in, &inCount, NULL);
   Vector<SpvReflectInterfaceVariable*> inputs;
   inputs.setSize(inCount);
   spvReflectEnumerateInputVariables(in, &inCount, inputs.address());
   for (U32 i = 0; i < inCount; i++)
   {
      const SpvReflectInterfaceVariable* var = inputs[i];
      if (var->built_in != -1 || (var->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN))
         continue;
      U32 index;
      const String semantic = parseSemantic(var->name, index);
      Map<String, U32>::Iterator it = locations.find(String::ToString("%s%u", semantic.c_str(), index));
      const U32 location = it != locations.end() ? it->value : nextFree++;
      consumer.code[var->word_offset.location] = location;
   }
}

bool GFXVulkanShader::_createVulkanObjects(StageCode* stages)
{
   GFXVulkanDevice* device = VKDEVICE;
   VkDevice dev = device->getDevice();

   for (U32 i = 0; i < StageCount; i++)
   {
      if (stages[i].code.empty())
         continue;
      VkShaderModuleCreateInfo info = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
      info.codeSize = stages[i].code.size() * sizeof(U32);
      info.pCode = stages[i].code.address();
      if (!VK_CHECK(vkCreateShaderModule(dev, &info, NULL, &mModules[i])))
         return false;
      const Torque::Path& file = i == StageVertex ? mVertexFile : i == StagePixel ? mPixelFile :
                                 i == StageGeometry ? mGeometryFile : mComputeFile;
      device->setObjectName(VK_OBJECT_TYPE_SHADER_MODULE, (U64)mModules[i], file.getFullPath().c_str());
   }

   // Set 0: one dynamic uniform buffer per constant block.
   Vector<VkDescriptorSetLayoutBinding> set0;
   for (U32 i = 0; i < mUniformBlocks.size(); i++)
   {
      VkDescriptorSetLayoutBinding b = {};
      b.binding = mUniformBlocks[i].binding;
      b.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      b.descriptorCount = 1;
      b.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
      for (U32 s = 0; s < StageCount; s++)
         if (stageIndexOf(kGfxStages[s]) == mUniformBlocks[i].stageIndex)
            b.stageFlags = kVkStages[s];
      set0.push_back(b);
   }
   if (set0.size() > device->getDeviceProperties().limits.maxDescriptorSetUniformBuffersDynamic)
      Con::errorf("GFXVulkanShader - '%s' has %u constant blocks; the device allows %u", mDescription.c_str(),
                  set0.size(), device->getDeviceProperties().limits.maxDescriptorSetUniformBuffersDynamic);

   // Set 1: textures at t#, samplers at 16 + s#, storage images at 32 + u#.
   const VkShaderStageFlags set1Stages = mModules[StageCompute] ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_ALL_GRAPHICS;
   Vector<VkDescriptorSetLayoutBinding> set1;
   for (U32 i = 0; i < mTextureSlots.size(); i++)
   {
      VkDescriptorSetLayoutBinding b = {};
      b.binding = GFXVulkanDevice::TextureBindingBase + mTextureSlots[i].unit;
      b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      b.descriptorCount = 1;
      b.stageFlags = set1Stages;
      set1.push_back(b);
   }
   for (U32 i = 0; i < mSamplerUnits.size(); i++)
   {
      VkDescriptorSetLayoutBinding b = {};
      b.binding = GFXVulkanDevice::SamplerBindingBase + mSamplerUnits[i];
      b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
      b.descriptorCount = 1;
      b.stageFlags = set1Stages;
      set1.push_back(b);
   }

   for (U32 i = 0; i < mStorageUnits.size(); i++)
   {
      VkDescriptorSetLayoutBinding b = {};
      b.binding = GFXVulkanDevice::StorageImageBindingBase + mStorageUnits[i];
      b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      b.descriptorCount = 1;
      b.stageFlags = set1Stages;
      set1.push_back(b);
   }

   for (U32 i = 0; i < mAccelUnits.size(); i++)
   {
      VkDescriptorSetLayoutBinding b = {};
      b.binding = GFXVulkanDevice::AccelBindingBase + mAccelUnits[i];
      b.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
      b.descriptorCount = 1;
      b.stageFlags = set1Stages;
      set1.push_back(b);
   }

   Vector<VkDescriptorSetLayoutBinding>* sets[2] = { &set0, &set1 };
   for (U32 s = 0; s < 2; s++)
   {
      VkDescriptorSetLayoutCreateInfo info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
      info.bindingCount = sets[s]->size();
      info.pBindings = sets[s]->address();
      if (!VK_CHECK(vkCreateDescriptorSetLayout(dev, &info, NULL, &mSetLayouts[s])))
         return false;
   }

   // Set 2 is the device's, shared by every shader that indexes it.
   VkDescriptorSetLayout layouts[3] = { mSetLayouts[0], mSetLayouts[1], device->getBindlessLayout() };
   VkPipelineLayoutCreateInfo layoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
   layoutInfo.setLayoutCount = mUsesBindless ? 3 : 2;
   layoutInfo.pSetLayouts = layouts;
   return VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, NULL, &mPipelineLayout));
}

void GFXVulkanShader::bindResources(VkCommandBuffer cmd, GFXVulkanShaderConstBuffer* constants,
                                    GFXVulkanImage* const* units, GFXVulkanStateBlock* state,
                                    VkPipelineBindPoint bindPoint, GFXVulkanImage* const* storageImages,
                                    const U32* storageMips)
{
   GFXVulkanDevice* device = VKDEVICE;
   const U64 frame = device->getFrameNumber();

   // Set 0: constants. The set points at whole ring chunks; the block
   // offsets are dynamic, so it only changes when the chunks do.
   if (!mUniformBlocks.empty())
   {
      static Vector<VkBuffer> buffers;
      static Vector<U32> offsets;
      buffers.clear();
      offsets.clear();

      if (constants && constants->getShader() != this)
         constants = NULL;

      for (U32 i = 0; i < mUniformBlocks.size(); i++)
      {
         const UniformBlock& ub = mUniformBlocks[i];
         GFXVulkanBufferAlloc alloc;
         if (!constants || !constants->getBlockMemory(mBlockLayoutId, ub.blockIndex, ub.bindPoint, ub.stageIndex, alloc))
         {
            alloc = device->allocUniform(ub.size);
            dMemset(alloc.ptr, 0, ub.size);
         }
         buffers.push_back(alloc.buffer);
         offsets.push_back((U32)alloc.offset);
      }

      bool reuse = mUniformSet && mUniformSetFrame == frame && mUniformSetBuffers.size() == buffers.size();
      for (U32 i = 0; reuse && i < buffers.size(); i++)
         reuse = mUniformSetBuffers[i] == buffers[i];

      if (!reuse)
      {
         mUniformSet = device->allocFrameDescriptorSet(mSetLayouts[0]);
         mUniformSetFrame = frame;
         // Copied into place: assignment reallocates every time.
         mUniformSetBuffers.setSize(buffers.size());
         dMemcpy(mUniformSetBuffers.address(), buffers.address(), buffers.size() * sizeof(VkBuffer));

         static Vector<VkDescriptorBufferInfo> infos;
         static Vector<VkWriteDescriptorSet> writes;
         infos.setSize(buffers.size());
         writes.setSize(buffers.size());
         for (U32 i = 0; i < buffers.size(); i++)
         {
            infos[i].buffer = buffers[i];
            infos[i].offset = 0;
            infos[i].range = mUniformBlocks[i].size;
            VkWriteDescriptorSet& w = writes[i];
            w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w.dstSet = mUniformSet;
            w.dstBinding = mUniformBlocks[i].binding;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            w.pBufferInfo = &infos[i];
         }
         vkUpdateDescriptorSets(device->getDevice(), writes.size(), writes.address(), 0, NULL);
      }

      vkCmdBindDescriptorSets(cmd, bindPoint, mPipelineLayout, 0, 1, &mUniformSet,
                              offsets.size(), offsets.address());
   }

   // Set 1: textures, samplers and storage images.
   if (!mTextureSlots.empty() || !mSamplerUnits.empty() || !mStorageUnits.empty() || !mAccelUnits.empty())
   {
      static Vector<VkImageView> views;
      static Vector<VkSampler> samplers;
      static Vector<VkImageView> storageViews;
      static Vector<VkAccelerationStructureKHR> accels;
      views.setSize(mTextureSlots.size());
      samplers.setSize(mSamplerUnits.size());
      storageViews.setSize(mStorageUnits.size());

      U64 hash = 1469598103934665603ULL;
      accels.setSize(mAccelUnits.size());
      for (U32 i = 0; i < mAccelUnits.size(); i++)
      {
         accels[i] = device->getBoundAccel(mAccelUnits[i]);
         hash = (hash ^ (U64)accels[i]) * 1099511628211ULL;
      }
      for (U32 i = 0; i < mTextureSlots.size(); i++)
      {
         const TextureSlot& slot = mTextureSlots[i];
         GFXVulkanImage* image = slot.unit < GFXVulkanDevice::MaxTextureUnits ? units[slot.unit] : NULL;
         // An image being rendered into reads as the dummy, as D3D11 unbinds it.
         if (image && image->isValid() && !image->attached && image->viewType == slot.viewType)
         {
            views[i] = image->view;
            image->lastUsedFrame = frame;
         }
         else
            views[i] = device->getDummyView(slot.viewType);
         hash = (hash ^ (U64)views[i]) * 1099511628211ULL;
      }
      for (U32 i = 0; i < mSamplerUnits.size(); i++)
      {
         const U32 unit = mSamplerUnits[i];
         samplers[i] = state && unit < GFX_TEXTURE_STAGE_COUNT ? state->getSampler(unit)
                                                               : device->getSampler(GFXSamplerStateDesc());
         // A format that can't be filtered (32-bit floats on V3D) is read with point sampling: linear filtering of
         // it is undefined. Comparison samplers are left as they are.
         GFXVulkanImage* image = unit < GFXVulkanDevice::MaxTextureUnits ? units[unit] : NULL;
         if (image && !image->linearFilterable && image->isValid() && !image->attached)
         {
            const GFXSamplerStateDesc desc = state && unit < GFX_TEXTURE_STAGE_COUNT ? state->getDesc().samplers[unit]
                                                                                    : GFXSamplerStateDesc();
            if (desc.samplerFunc == GFXCmpNever)
               samplers[i] = device->getPointSampler(desc);
         }
         hash = (hash ^ (U64)samplers[i]) * 1099511628211ULL;
      }
      for (U32 i = 0; i < mStorageUnits.size(); i++)
      {
         const U32 unit = mStorageUnits[i];
         GFXVulkanImage* image = storageImages ? storageImages[unit] : NULL;
         // Unset: the dummy storage image, so the write goes nowhere.
         storageViews[i] = image ? image->getAttachmentView(storageMips ? storageMips[unit] : 0, 0) : VK_NULL_HANDLE;
         if (!storageViews[i])
            storageViews[i] = device->getDummyStorageView();
         else
            image->lastUsedFrame = frame;
         hash = (hash ^ (U64)storageViews[i]) * 1099511628211ULL;
      }

      if (!mTextureSet || mTextureSetFrame != frame || mTextureSetHash != hash)
      {
         mTextureSet = device->allocFrameDescriptorSet(mSetLayouts[1]);
         mTextureSetFrame = frame;
         mTextureSetHash = hash;

         static Vector<VkDescriptorImageInfo> infos;
         static Vector<VkWriteDescriptorSet> writes;
         static Vector<VkWriteDescriptorSetAccelerationStructureKHR> accelInfos;
         const U32 imageCount = mTextureSlots.size() + mSamplerUnits.size() + mStorageUnits.size();
         const U32 total = imageCount + mAccelUnits.size();
         infos.setSize(total);
         writes.setSize(total);
         accelInfos.setSize(mAccelUnits.size());
         for (U32 i = 0; i < total; i++)
         {
            VkDescriptorImageInfo& info = infos[i];
            VkWriteDescriptorSet& w = writes[i];
            info = {};
            w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w.dstSet = mTextureSet;
            w.descriptorCount = 1;
            w.pImageInfo = &info;
            if (i < mTextureSlots.size())
            {
               info.imageView = views[i];
               info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
               w.dstBinding = GFXVulkanDevice::TextureBindingBase + mTextureSlots[i].unit;
               w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            }
            else if (i < mTextureSlots.size() + mSamplerUnits.size())
            {
               const U32 s = i - mTextureSlots.size();
               info.sampler = samplers[s];
               w.dstBinding = GFXVulkanDevice::SamplerBindingBase + mSamplerUnits[s];
               w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            }
            else if (i >= imageCount)
            {
               const U32 a = i - imageCount;
               VkWriteDescriptorSetAccelerationStructureKHR& as = accelInfos[a];
               as = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
               as.accelerationStructureCount = 1;
               as.pAccelerationStructures = &accels[a];
               w.pNext = &as;
               w.pImageInfo = NULL;
               w.dstBinding = GFXVulkanDevice::AccelBindingBase + mAccelUnits[a];
               w.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            }
            else
            {
               const U32 u = i - mTextureSlots.size() - mSamplerUnits.size();
               info.imageView = storageViews[u];
               info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
               w.dstBinding = GFXVulkanDevice::StorageImageBindingBase + mStorageUnits[u];
               w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            }
         }
         vkUpdateDescriptorSets(device->getDevice(), writes.size(), writes.address(), 0, NULL);
      }

      vkCmdBindDescriptorSets(cmd, bindPoint, mPipelineLayout, 1, 1, &mTextureSet, 0, NULL);
   }

   if (mUsesBindless)
   {
      VkDescriptorSet set = device->getBindlessSet();
      vkCmdBindDescriptorSets(cmd, bindPoint, mPipelineLayout, GFXVulkanDevice::BindlessSet, 1, &set, 0, NULL);
   }
}

void GFXVulkanShader::_buildShaderConstantHandles()
{
   for (U32 i = 0; i < mShaderConsts.size(); i++)
   {
      GFXShaderConstDesc& desc = mShaderConsts[i];
      HandleMap::Iterator j = mHandles.find(desc.name);
      if (j != mHandles.end())
      {
         GFXVulkanShaderConstHandle* handle = j->value;
         if (!handle->mValid)
         {
            // Reset by _init (or never found before): take this desc.
            handle->mDesc = desc;
            handle->mStageFlags = 0;
            handle->_clearDescs();
         }
         handle->mShader = this;
         handle->mStageFlags |= (U32)desc.shaderStage;
         handle->addDesc(desc.shaderStage, desc);
         handle->setValid(true);
      }
      else
         mHandles[desc.name] = new GFXVulkanShaderConstHandle(this, desc);
   }

   for (U32 i = 0; i < mSamplerDescriptions.size(); i++)
   {
      const GFXShaderConstDesc& desc = mSamplerDescriptions[i];
      HandleMap::Iterator k = mHandles.find(desc.name);
      GFXVulkanShaderConstHandle* handle;
      if (k != mHandles.end())
      {
         handle = k->value;
         handle->mDesc = desc;
      }
      else
      {
         handle = new GFXVulkanShaderConstHandle(this, desc);
         mHandles[desc.name] = handle;
      }
      handle->mShader = this;
      handle->setValid(true);
   }

   _buildInstancingShaderConstantHandles();
   _resolveHandleBlocks();
}

void GFXVulkanShader::_addTextureOnlySamplers()
{
   // A texture only read with Load or GetDimensions leaves its sampler unused,
   // and DXC drops it, and with it the handle the material would bind the
   // texture by: the unit then reads whatever was set on it last. Such a
   // texture gets the handle its sampler would have had.
   for (U32 i = 0; i < mTextureOnlySamplers.size(); i++)
   {
      const GFXShaderConstDesc& desc = mTextureOnlySamplers[i];
      bool known = false;
      for (U32 j = 0; j < mSamplerDescriptions.size() && !known; j++)
         known = mSamplerDescriptions[j].name.equal(desc.name, String::NoCase);
      if (!known)
         mSamplerDescriptions.push_back(desc);
   }
   mTextureOnlySamplers.clear();
}

void GFXVulkanShader::_buildBlockLayout()
{
   // One block per (bind point, stage); a later buffer with the same key
   // replaces an earlier one's size, as it did its storage.
   mBlockLayout.clear();
   for (BufferMap::Iterator i = mBuffers.begin(); i != mBuffers.end(); ++i)
   {
      const GFXShaderConstDesc& desc = i->value;
      const U32 bindPoint = (U32)desc.bindPoint;
      const U32 stageIndex = stageIndexOf(desc.shaderStage);
      S32 index = _findBlockInfo(bindPoint, stageIndex);
      if (index < 0)
      {
         index = mBlockLayout.size();
         mBlockLayout.increment();
         mBlockLayout.last().bindPoint = bindPoint;
         mBlockLayout.last().stageIndex = stageIndex;
      }
      mBlockLayout[index].size = desc.size;
   }

   for (U32 i = 0; i < mUniformBlocks.size(); i++)
      mUniformBlocks[i].blockIndex = _findBlockInfo(mUniformBlocks[i].bindPoint, mUniformBlocks[i].stageIndex);

   mBlockLayoutId = smNextBlockLayoutId++;
}

S32 GFXVulkanShader::_findBlockInfo(U32 bindPoint, U32 stageIndex) const
{
   for (U32 i = 0; i < mBlockLayout.size(); i++)
      if (mBlockLayout[i].bindPoint == bindPoint && mBlockLayout[i].stageIndex == stageIndex)
         return i;
   return -1;
}

void GFXVulkanShader::_resolveHandleBlocks()
{
   // Every handle, also those this build didn't find (still settable, with
   // what they had before), so each resolves to the block it looked up by key.
   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
   {
      GFXVulkanShaderConstHandle* handle = i->value;
      for (U32 slot = 0; slot < GFXVulkanShaderConstHandle::StageSlotCount; slot++)
         handle->mBlockIndex[slot] = _findBlockInfo((U32)handle->mStageDescs[slot].bindPoint, slot);
      handle->mLayoutId = mBlockLayoutId;
   }
}

void GFXVulkanShader::_buildInstancingShaderConstantHandles()
{
   if (!mInstancingFormat)
      return;

   U32 offset = 0;
   for (U32 i = 0; i < mInstancingFormat->getElementCount(); i++)
   {
      const GFXVertexElement& element = mInstancingFormat->getElement(i);
      const String constName = String::ToString("$%s", element.getSemantic().c_str());

      GFXShaderConstDesc desc;
      desc.name = constName;
      desc.offset = offset;
      desc.constType = element.getType() == GFXDeclType_Float4 ? GFXSCT_Float4 : GFXSCT_Float;
      desc.shaderStage = PIXEL_SHADER;
      desc.samplerReg = -1;
      desc.size = 0;
      desc.arraySize = 1;

      GFXVulkanShaderConstHandle* handle;
      HandleMap::Iterator j = mHandles.find(constName);
      if (j != mHandles.end())
         handle = j->value;
      else
      {
         handle = new GFXVulkanShaderConstHandle(this, desc);
         mHandles[constName] = handle;
      }
      handle->mShader = this;
      handle->setValid(true);
      handle->mInstancingConstant = true;

      // A matrix is several elements with the same semantic.
      for (; i < mInstancingFormat->getElementCount(); i++)
      {
         const GFXVertexElement& next = mInstancingFormat->getElement(i);
         if (next.getSemantic() != element.getSemantic())
         {
            i--;
            break;
         }
         offset += next.getSizeInBytes();
      }
   }
}

GFXShaderConstBufferRef GFXVulkanShader::allocConstBuffer()
{
   GFXVulkanShaderConstBuffer* buffer = new GFXVulkanShaderConstBuffer(this);
   buffer->_buildBlocks(this);
   mActiveBuffers.push_back(buffer);
   buffer->registerResourceWithDevice(getOwningDevice());
   return buffer;
}

GFXShaderConstHandle* GFXVulkanShader::getShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   if (i != mHandles.end())
      return i->value;

   GFXVulkanShaderConstHandle* handle = new GFXVulkanShaderConstHandle(this);
   handle->mDesc.name = name;
   handle->setValid(false);
   mHandles[name] = handle;
   return handle;
}

GFXShaderConstHandle* GFXVulkanShader::findShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   return i != mHandles.end() ? i->value : NULL;
}

U32 GFXVulkanShader::getAlignmentValue(const GFXShaderConstType constType) const
{
   const U32 rowSize = 16;
   switch (constType)
   {
   case GFXSCT_Float:
   case GFXSCT_Float2:
   case GFXSCT_Float3:
   case GFXSCT_Float4:
   case GFXSCT_Int:
   case GFXSCT_Int2:
   case GFXSCT_Int3:
   case GFXSCT_Int4:
   case GFXSCT_UInt:
   case GFXSCT_UInt2:
   case GFXSCT_UInt3:
   case GFXSCT_UInt4:
   case GFXSCT_Bool:
   case GFXSCT_Bool2:
   case GFXSCT_Bool3:
   case GFXSCT_Bool4:
      return rowSize;
   case GFXSCT_Float2x2: return rowSize * 2;
   case GFXSCT_Float3x3: return rowSize * 3;
   case GFXSCT_Float4x3: return rowSize * 3;
   case GFXSCT_Float4x4: return rowSize * 4;
   default:
      AssertFatal(false, "GFXVulkanShader::getAlignmentValue - unsupported type");
      return 0;
   }
}
