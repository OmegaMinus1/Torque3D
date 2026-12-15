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

// SPIRV-Cross reports errors by throwing; this file alone is built with
// -fexceptions (Engine/source/CMakeLists.txt) to catch them.
#include <spirv_cross/spirv_msl.hpp>
#include <spirv-reflect/spirv_reflect.h>

// Apple's headers before Torque's (gfxMetalNative.h explains).
#include "gfx/Metal/gfxMetalNative.h"

#include "platform/platform.h"
#include "gfx/Metal/gfxMetalShader.h"
#include "gfx/Metal/gfxMetalDevice.h"
#include "gfx/Vulkan/gfxVulkanShaderCompiler.h"

#include "gfx/gfxVertexFormat.h"
#include "core/stream/fileStream.h"
#include "core/util/hashFunction.h"
#include "core/volume.h"
#include "console/console.h"

/// The compiled functions.

/// Code for one stage while the shader is built.
struct GFXMetalShader::StageCode
{
   Vector<U32> code;
   SpvReflectShaderModule* reflection = NULL;
   /// The resources the stage declares, as DXC numbered them (set,
   /// binding), and where Metal finds them.
   struct Binding
   {
      U32 set, binding;
      U32 buffer, texture, sampler;
   };
   Vector<Binding> bindings;
   /// It reads the bindless table (set 2), which goes in an argument buffer.
   bool bindless = false;
};

U32 GFXMetalShader::smNextPipelineId = 1;
U32 GFXMetalShader::smNextBlockLayoutId = 1;

// The same compile setup as the Vulkan device: b# of each stage at its own
// binding base, t#, s# and u# at fixed bases (gfxVulkanShaderCompiler.h).
static const U32 kUniformBase[GFXMetalShader::StageCount] = { 0, 16, 48 };
// Compute uses 6.5 as on Vulkan, so ray queries need no profile change.
static const char* const kProfiles[GFXMetalShader::StageCount] = { "vs_6_0", "ps_6_0", "cs_6_5" };
static const GFXShaderStage kGfxStages[GFXMetalShader::StageCount] = { VERTEX_SHADER, PIXEL_SHADER, COMPUTE_SHADER };
static const spv::ExecutionModel kModels[GFXMetalShader::StageCount] = { spv::ExecutionModelVertex,
                                                                        spv::ExecutionModelFragment,
                                                                        spv::ExecutionModelGLCompute };

/// Bit index of a stage flag: the stage number D3D11 keys constant buffers by.
static U32 stageIndexOf(U32 stageFlag)
{
   for (U32 i = 0; i < 32; i++)
      if (stageFlag & (1 << i))
         return i;
   return 0;
}

static GFXMetalDevice* metalDevice()
{
   return static_cast<GFXMetalDevice*>(GFX);
}

//-----------------------------------------------------------------------------
// Handles (as GFXVulkanShaderConstHandle)
//-----------------------------------------------------------------------------

GFXMetalShaderConstHandle::GFXMetalShaderConstHandle(GFXMetalShader* shader)
   : mShader(shader),
     mStageFlags(0),
     mInstancingConstant(false),
     mLayoutId(0)
{
   mValid = false;
   for (U32 i = 0; i < StageSlotCount; i++)
      mBlockIndex[i] = -1;
}

GFXMetalShaderConstHandle::GFXMetalShaderConstHandle(GFXMetalShader* shader, const GFXShaderConstDesc& desc)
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

void GFXMetalShaderConstHandle::addDesc(GFXShaderStage stage, const GFXShaderConstDesc& desc)
{
   const U32 slot = stageIndexOf(stage);
   AssertFatal(slot < StageSlotCount && (U32)stage == (1U << slot), "GFXMetalShaderConstHandle::addDesc - bad stage");
   if (slot < StageSlotCount)
      mStageDescs[slot] = desc;
}

const GFXShaderConstDesc& GFXMetalShaderConstHandle::getDesc(GFXShaderStage stage) const
{
   const U32 slot = stageIndexOf(stage);
   AssertFatal(slot < StageSlotCount && (U32)stage == (1U << slot), "GFXMetalShaderConstHandle::getDesc - bad stage");
   return mStageDescs[slot < StageSlotCount ? slot : 0];
}

void GFXMetalShaderConstHandle::_clearDescs()
{
   for (U32 i = 0; i < StageSlotCount; i++)
   {
      mStageDescs[i] = GFXShaderConstDesc();
      mBlockIndex[i] = -1;
   }
}

//-----------------------------------------------------------------------------
// Constant buffer (as GFXVulkanShaderConstBuffer)
//-----------------------------------------------------------------------------

GFXMetalShaderConstBuffer::GFXMetalShaderConstBuffer(GFXMetalShader* shader)
   : mLayoutId(0)
{
   mShader = shader;
}

GFXMetalShaderConstBuffer::~GFXMetalShaderConstBuffer()
{
   _clearBlocks();
   if (mShader)
      mShader->_unlinkBuffer(this);
}

GFXShader* GFXMetalShaderConstBuffer::getShader()
{
   return mShader;
}

void GFXMetalShaderConstBuffer::_clearBlocks()
{
   for (U32 i = 0; i < mBlocks.size(); i++)
      delete[] mBlocks[i].data;
   mBlocks.clear();
   mLayoutId = 0;
}

void GFXMetalShaderConstBuffer::_buildBlocks(GFXMetalShader* shader)
{
   _clearBlocks();
   const Vector<GFXMetalShader::BlockInfo>& layout = shader->mBlockLayout;
   mBlocks.setSize(layout.size());
   for (U32 i = 0; i < layout.size(); i++)
   {
      Block& block = mBlocks[i];
      block = Block();
      block.data = new U8[layout[i].size];
      dMemset(block.data, 0, layout[i].size);
      block.size = layout[i].size;
      block.bindPoint = layout[i].bindPoint;
      block.stageIndex = layout[i].stageIndex;
   }
   mLayoutId = shader->mBlockLayoutId;
}

S32 GFXMetalShaderConstBuffer::_findBlock(U32 layoutId, S32 index, U32 bindPoint, U32 stageIndex) const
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

void GFXMetalShaderConstBuffer::onShaderReload(GFXMetalShader* shader)
{
   AssertFatal(shader == mShader, "GFXMetalShaderConstBuffer::onShaderReload - wrong shader");
   _buildBlocks(shader);
   mWasLost = true;
}

const GFXMetalShaderConstBuffer::Block* GFXMetalShaderConstBuffer::getBlockMemory(U32 layoutId, S32 index,
                                                                                  U32 bindPoint, U32 stageIndex)
{
   const S32 i = _findBlock(layoutId, index, bindPoint, stageIndex);
   if (i < 0 || i >= (S32)mBlocks.size() || !mBlocks[i].data)
      return NULL;

   Block& block = mBlocks[i];
   GFXMetalDevice* device = metalDevice();
   const U64 frame = device->getFrameNumber();
   if (block.dirty || block.frame != frame || !block.gpuBuffer)
   {
      GFXMetalTransient memory = GFXMetalAllocTransient(block.size, 256);
      dMemcpy(memory.ptr, block.data, block.size);
      block.gpuBuffer = (__bridge void*)memory.buffer;
      block.gpuOffset = memory.offset;
      block.dirty = false;
      block.frame = frame;
   }
   mWasLost = false;
   return &block;
}

void GFXMetalShaderConstBuffer::_setMatrix(const GFXShaderConstDesc& desc, const U32 inSize, const void* data, Block& block)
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
      AssertFatal(false, "GFXMetalShaderConstBuffer::_setMatrix - unhandled matrix type");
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

void GFXMetalShaderConstBuffer::_internalSet(GFXShaderConstHandle* handle, const U32 inSize, const void* data)
{
   AssertFatal(handle && handle->isValid(), "GFXMetalShaderConstBuffer::_internalSet - invalid handle");
   GFXMetalShaderConstHandle* mtlHandle = static_cast<GFXMetalShaderConstHandle*>(handle);
   AssertFatal(mShader == mtlHandle->mShader, "GFXMetalShaderConstBuffer::_internalSet - handle from another shader");

   for (U32 slot = 0; slot < GFXMetalShaderConstHandle::StageSlotCount; slot++)
   {
      if (!(mtlHandle->mStageFlags & (1U << slot)))
         continue;

      const GFXShaderConstDesc& desc = mtlHandle->mStageDescs[slot];

      if (mtlHandle->mInstancingConstant)
      {
         if (mInstPtr)
            dMemcpy(mInstPtr + desc.offset, data, inSize);
         return;
      }

      const S32 index = _findBlock(mtlHandle->mLayoutId, mtlHandle->mBlockIndex[slot], (U32)desc.bindPoint, slot);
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

void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const F32 fv) { _internalSet(handle, sizeof(F32), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point2F& fv) { _internalSet(handle, sizeof(Point2F), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point3F& fv) { _internalSet(handle, sizeof(Point3F), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point4F& fv) { _internalSet(handle, sizeof(Point4F), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const PlaneF& fv) { _internalSet(handle, sizeof(PlaneF), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const LinearColorF& fv) { _internalSet(handle, sizeof(Point4F), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point2I& fv) { _internalSet(handle, sizeof(Point2I), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point3I& fv) { _internalSet(handle, sizeof(Point3I), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point4I& fv) { _internalSet(handle, sizeof(Point4I), &fv); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<F32>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point2F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point3F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point4F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<S32>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point2I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point3I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point4I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }

void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const S32 fv)
{
   // Sampler registers are fixed in HLSL; only GLSL sets them.
   if (static_cast<GFXMetalShaderConstHandle*>(handle)->isSampler())
      return;
   _internalSet(handle, sizeof(S32), &fv);
}

void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const MatrixF& mat, const GFXShaderConstType matrixType)
{
   GFXMetalShaderConstHandle* mtlHandle = static_cast<GFXMetalShaderConstHandle*>(handle);
   AssertFatal(!mtlHandle->isSampler(), "GFXMetalShaderConstBuffer::set - handle is a sampler");

   // Instance data takes the matrix as it is (see the Vulkan device).
   if (mtlHandle->mInstancingConstant)
   {
      if (matrixType == GFXSCT_Float4x4 && mInstPtr)
      {
         const GFXShaderConstDesc& desc = mtlHandle->getDesc(PIXEL_SHADER);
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

void GFXMetalShaderConstBuffer::set(GFXShaderConstHandle* handle, const MatrixF* mat, const U32 arraySize,
                                    const GFXShaderConstType matrixType)
{
   GFXMetalShaderConstHandle* mtlHandle = static_cast<GFXMetalShaderConstHandle*>(handle);
   AssertFatal(!mtlHandle->isSampler(), "GFXMetalShaderConstBuffer::set - handle is a sampler");
   if (mtlHandle->mInstancingConstant)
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

GFXMetalShader::GFXMetalShader()
   : mNative(new GFXMetalShaderNative()),
     mPipelineId(0),
     mBlockLayoutId(0),
     mInstanceTableStageMask(0),
     mBindlessStageMask(0)
{
   mAccelStageMask[0] = mAccelStageMask[1] = 0;
   mThreadGroupSize[0] = mThreadGroupSize[1] = mThreadGroupSize[2] = 1;
}

GFXMetalShader::~GFXMetalShader()
{
   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
      delete i->value;
   mHandles.clear();
   delete mNative;
}

bool GFXMetalShader::isValid() const
{
   return isCompute() ? mNative->computePipeline != nil : mNative->functions[StageVertex] != nil;
}

bool GFXMetalShader::_init()
{
   PROFILE_SCOPE(GFXMetalShader_init);

   for (U32 i = 0; i < StageCount; i++)
      mNative->functions[i] = nil;
   mNative->computePipeline = nil;
   mStorageSlots.clear();
   mAccelStageMask[0] = mAccelStageMask[1] = 0;
   mInstanceTableStageMask = mBindlessStageMask = 0;
   mThreadGroupSize[0] = mThreadGroupSize[1] = mThreadGroupSize[2] = 1;
   mUniformBlocks.clear();
   mTextureSlots.clear();
   mSamplerSlots.clear();
   mVertexInputs.clear();
   mShaderConsts.clear();
   mSamplerDescriptions.clear();
   mBuffers.clear();

   const bool compute = isCompute();
   // Metal has no geometry stage. The vertex shader feeds the pixel shader
   // directly, which works where the geometry shader only expands
   // primitives (the GUI's thick lines draw one pixel wide).
   if (!mGeometryFile.isEmpty())
      Con::warnf("GFXMetalShader::_init - '%s': Metal has no geometry shaders; drawing without '%s'",
                 mDescription.c_str(), mGeometryFile.getFullPath().c_str());

   // The system-wide macros, the shader's own, then what D3D11 adds plus
   // TORQUE_METAL for code that needs to know.
   Vector<GFXShaderMacro> macros;
   macros.merge(smGlobalMacros);
   macros.merge(mMacros);
   macros.increment();
   macros.last().name = "TORQUE_SM";
   macros.last().value = "50";
   macros.increment();
   macros.last().name = "TORQUE_METAL";
   macros.last().value = "1";

   StageCode stages[StageCount];
   const Torque::Path* files[StageCount] = { &mVertexFile, &mPixelFile, &mComputeFile };
   bool ok = true;
   for (U32 i = 0; i < StageCount && ok; i++)
      if (!files[i]->isEmpty() && compute == (i == StageCompute))
         ok = _loadStage(*files[i], (Stage)i, macros, stages[i]);
   if (ok && !compute && stages[StageVertex].code.empty())
   {
      Con::errorf("GFXMetalShader::_init - no vertex shader in '%s'", mDescription.c_str());
      ok = false;
   }

   for (U32 i = 0; i < StageCount && ok; i++)
   {
      if (stages[i].code.empty())
         continue;
      SpvReflectShaderModule* module = new SpvReflectShaderModule;
      if (spvReflectCreateShaderModule(stages[i].code.size() * sizeof(U32), stages[i].code.address(), module) != SPV_REFLECT_RESULT_SUCCESS)
      {
         delete module;
         Con::errorf("GFXMetalShader::_init - could not reflect SPIR-V for '%s'", files[i]->getFullPath().c_str());
         ok = false;
         break;
      }
      stages[i].reflection = module;
      if (i == StageCompute && module->entry_point_count)
      {
         const SpvReflectEntryPoint& entry = module->entry_points[0];
         mThreadGroupSize[0] = getMax(entry.local_size.x, 1U);
         mThreadGroupSize[1] = getMax(entry.local_size.y, 1U);
         mThreadGroupSize[2] = getMax(entry.local_size.z, 1U);
      }
   }

   if (ok)
   {
      for (U32 i = 0; i < StageCount; i++)
         if (stages[i].reflection)
            _reflectResources((Stage)i, stages[i]);

      // A sampler takes its type from the texture on its unit, so callers
      // that pick setCubeTexture by type (light cookies) bind a cube map.
      for (U32 i = 0; i < mSamplerDescriptions.size(); i++)
         for (U32 j = 0; j < mTextureSlots.size(); j++)
            if (mTextureSlots[j].unit == mSamplerDescriptions[i].samplerReg)
            {
               if (mTextureSlots[j].dim == DimCubeArray)
                  mSamplerDescriptions[i].constType = GFXSCT_SamplerCubeArray;
               else if (mTextureSlots[j].dim == DimCube)
                  mSamplerDescriptions[i].constType = GFXSCT_SamplerCube;
               break;
            }

      // The pixel shader's inputs take the locations of the vertex shader's
      // outputs with the same semantic, as D3D matches them.
      if (stages[StagePixel].reflection)
         _linkStages(stages[StageVertex], stages[StagePixel]);

      ok = _createFunctions(stages);
   }

   for (U32 i = 0; i < StageCount; i++)
   {
      if (stages[i].reflection)
      {
         spvReflectDestroyShaderModule(stages[i].reflection);
         delete stages[i].reflection;
      }
   }

   // Constant buffers allocated from here on hold mBuffers' blocks.
   _buildBlockLayout();

   if (!ok)
   {
      for (U32 i = 0; i < StageCount; i++)
         mNative->functions[i] = nil;
      return false;
   }

   mPipelineId = smNextPipelineId++;

   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
      i->value->clear();
   _buildShaderConstantHandles();

   for (U32 i = 0; i < mActiveBuffers.size(); i++)
      static_cast<GFXMetalShaderConstBuffer*>(mActiveBuffers[i])->onShaderReload(this);

   return true;
}

bool GFXMetalShader::_loadStage(const Torque::Path& path, Stage stage, const Vector<GFXShaderMacro>& macros, StageCode& out)
{
   PROFILE_SCOPE(GFXMetalShader_loadStage);

   const char* profile = kProfiles[stage];

   // Cached SPIR-V beside the source, as on Vulkan, under its own key.
   String key = String::ToString("%s;mtl1;", profile);
   for (U32 i = 0; i < macros.size(); i++)
      key += macros[i].name + "=" + macros[i].value + ";";
   Torque::Path cachePath = path;
   cachePath.setExtension("spv");
   cachePath.setFileName(cachePath.getFileName() + "_" + Torque::getStringHash64(key));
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
         Con::errorf("GFXMetalShader - failed to compile '%s':\n%s", path.getFullPath().c_str(), log.c_str());
      else if (compiled && smLogWarnings)
         Con::warnf("GFXMetalShader - '%s' compiled with warnings:\n%s", path.getFullPath().c_str(), log.c_str());
   }
   if (!compiled)
   {
      if (log.isEmpty() && smLogErrors)
         Con::errorf("GFXMetalShader - failed to compile '%s'", path.getFullPath().c_str());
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

bool GFXMetalShader::_cacheIsCurrent(const Torque::Path& source, const Torque::Path& cachePath,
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

void GFXMetalShader::_addSlot(Vector<TextureSlot>& slots, U32 unit, Stage stage, TextureDim dim)
{
   for (U32 i = 0; i < slots.size(); i++)
      if (slots[i].unit == unit)
      {
         slots[i].stageMask |= 1 << stage;
         return;
      }
   TextureSlot slot;
   slot.unit = unit;
   slot.stageMask = 1 << stage;
   slot.dim = dim;
   slots.push_back(slot);
}

void GFXMetalShader::_reflectResources(Stage stage, StageCode& stageCode)
{
   SpvReflectShaderModule* module = stageCode.reflection;
   const GFXShaderStage gfxStage = kGfxStages[stage];
   const Torque::Path* files[StageCount] = { &mVertexFile, &mPixelFile, &mComputeFile };

   U32 count = 0;
   spvReflectEnumerateDescriptorBindings(module, &count, NULL);
   Vector<SpvReflectDescriptorBinding*> bindings;
   bindings.setSize(count);
   spvReflectEnumerateDescriptorBindings(module, &count, bindings.address());

   // Textures and samplers declared without a register (effect-style
   // "SamplerState s { ... };") get DXC's implicit set 0 bindings. D3D gives
   // them the lowest register not taken explicitly, so do the same (as on
   // Vulkan).
   const U32 texBase = GFXVulkanShaderCompiler::TextureCompileBase;
   const U32 sampBase = GFXVulkanShaderCompiler::SamplerCompileBase;
   U32 usedTex = 0, usedSamp = 0;
   for (U32 b = 0; b < count; b++)
   {
      const SpvReflectDescriptorBinding* binding = bindings[b];
      if (binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE && binding->binding >= texBase)
         usedTex |= 1U << ((binding->binding - texBase) & 31);
      else if (binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER && binding->binding >= sampBase)
         usedSamp |= 1U << ((binding->binding - sampBase) & 31);
   }
   Vector<SpvReflectDescriptorBinding*> implicit;
   for (U32 b = 0; b < count; b++)
   {
      SpvReflectDescriptorBinding* binding = bindings[b];
      const bool tex = binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE && binding->binding < texBase;
      const bool samp = binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER && binding->binding < sampBase;
      if (binding->set == 0 && (tex || samp))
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
      StageCode::Binding mapped = { binding->set, binding->binding, 0, 0, 0 };

      // Ray tracing's sets: space1 holds the top-level structures (t0, t1)
      // and, on Metal, the instance table (t2); space2 the bindless table.
      if (binding->set == 1)
      {
         if (binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR &&
             binding->binding < GFXMetalAccelSlotCount)
         {
            mAccelStageMask[binding->binding] |= 1 << stage;
            mapped.buffer = GFXMetalAccelBufferBase + binding->binding;
            stageCode.bindings.push_back(mapped);
         }
         else if (binding->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER && binding->binding == 2)
         {
            mInstanceTableStageMask |= 1 << stage;
            mapped.buffer = GFXMetalInstanceTableBuffer;
            stageCode.bindings.push_back(mapped);
         }
         else
            Con::errorf("GFXMetalShader - '%s': resource '%s' in space1 isn't one Metal binds",
                        files[stage]->getFullPath().c_str(), binding->name ? binding->name : "?");
         continue;
      }
      if (binding->set == 2)
      {
         // Entries of the argument buffer: their [[id]]s, the cube maps'
         // after the 2D textures'.
         mBindlessStageMask |= 1 << stage;
         stageCode.bindless = true;
         mapped.texture = binding->binding == 0 ? 0 : (U32)GFXMetalBindless2DCount;
         stageCode.bindings.push_back(mapped);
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
         if (desc.bindPoint < 0 || desc.bindPoint >= GFXMetalConstantBufferCount)
         {
            Con::errorf("GFXMetalShader - '%s': constant buffer '%s' must be at b0-b%d",
                        files[stage]->getFullPath().c_str(), desc.name.c_str(), GFXMetalConstantBufferCount - 1);
            break;
         }
         mBuffers[desc.name] = desc;

         UniformBlock ub;
         ub.stageIndex = stageIndexOf(gfxStage);
         ub.bindPoint = desc.bindPoint;
         ub.size = size;
         ub.blockIndex = -1;
         mUniformBlocks.push_back(ub);

         mapped.buffer = desc.bindPoint;
         stageCode.bindings.push_back(mapped);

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
         const U32 unit = unitOf(binding, texBase);
         if (unit >= GFX_TEXTURE_STAGE_COUNT)
            break;
         TextureDim dim;
         if (binding->image.dim == SpvDimCube)
            dim = binding->image.arrayed ? DimCubeArray : DimCube;
         else if (binding->image.dim == SpvDim3D)
            dim = Dim3D;
         else
            dim = binding->image.arrayed ? Dim2DArray : Dim2D;
         _addSlot(mTextureSlots, unit, stage, dim);
         mapped.texture = unit;
         stageCode.bindings.push_back(mapped);
         break;
      }

      case SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER:
      {
         const U32 unit = unitOf(binding, sampBase);
         if (unit >= GFX_TEXTURE_STAGE_COUNT)
            break;
         _addSlot(mSamplerSlots, unit, stage, Dim2D);
         mapped.sampler = unit;
         stageCode.bindings.push_back(mapped);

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
         const U32 base = GFXVulkanShaderCompiler::UavCompileBase;
         if (binding->set != 0 || binding->binding < base || binding->binding - base >= GFXMetalStorageTextureCount)
         {
            Con::errorf("GFXMetalShader - '%s': storage texture '%s' must be at u0-u%d",
                        files[stage]->getFullPath().c_str(), binding->name ? binding->name : "?",
                        GFXMetalStorageTextureCount - 1);
            break;
         }
         const U32 unit = binding->binding - base;
         _addSlot(mStorageSlots, unit, stage, binding->image.arrayed ? Dim2DArray : Dim2D);
         mapped.texture = GFXMetalStorageTextureBase + unit;
         stageCode.bindings.push_back(mapped);
         break;
      }

      default:
         // The bindless table and acceleration structures come with the
         // ray tracing milestone.
         Con::warnf("GFXMetalShader - '%s' uses resource '%s' of a kind the Metal backend doesn't bind yet",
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

void GFXMetalShader::_linkStages(StageCode& producer, StageCode& consumer)
{
   SpvReflectShaderModule* out = producer.reflection;
   SpvReflectShaderModule* in = consumer.reflection;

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

bool GFXMetalShader::_createFunctions(StageCode* stages)
{
   const Torque::Path* files[StageCount] = { &mVertexFile, &mPixelFile, &mComputeFile };
   id<MTLDevice> device = metalDevice()->getNative()->device;

   for (U32 s = 0; s < StageCount; s++)
   {
      StageCode& stage = stages[s];
      if (stage.code.empty())
         continue;

      std::string source, entry;
      try
      {
         spirv_cross::CompilerMSL msl(stage.code.address(), stage.code.size());
         spirv_cross::CompilerMSL::Options options;
         options.platform = spirv_cross::CompilerMSL::Options::macOS;
         options.set_msl_version(3, 0);
         // A pixel shader that writes fewer components than its target has
         // still writes the target (D3D leaves the rest undefined).
         options.pad_fragment_output_components = true;
         // The bindless table is an argument buffer of texture IDs (tier 2);
         // everything else is bound on its own.
         if (stage.bindless)
         {
            options.argument_buffers = true;
            options.argument_buffers_tier = spirv_cross::CompilerMSL::Options::ArgumentBuffersTier::Tier2;
            msl.add_discrete_descriptor_set(0);
            msl.add_discrete_descriptor_set(1);
            spirv_cross::MSLResourceBinding table;
            table.stage = kModels[s];
            table.desc_set = 2;
            table.binding = spirv_cross::kArgumentBufferBinding;
            table.msl_buffer = GFXMetalBindlessBuffer;
            msl.add_msl_resource_binding(table);
         }
         msl.set_msl_options(options);

         // Every resource at the slot the device binds it to: constant
         // buffers at their registers, textures and samplers at their units.
         for (U32 i = 0; i < stage.bindings.size(); i++)
         {
            const StageCode::Binding& from = stage.bindings[i];
            spirv_cross::MSLResourceBinding to;
            to.stage = kModels[s];
            to.desc_set = from.set;
            to.binding = from.binding;
            to.msl_buffer = from.buffer;
            to.msl_texture = from.texture;
            to.msl_sampler = from.sampler;
            if (from.set == 2)
               to.count = from.binding == 0 ? GFXMetalBindless2DCount : GFXMetalBindlessCubeCount;
            msl.add_msl_resource_binding(to);
         }

         source = msl.compile();
         // SPIRV-Cross bitcasts 64-bit addresses (vk::RawBufferLoad) to
         // pointers with as_type, which Metal refuses for pointer types;
         // reinterpret_cast is the cast it takes.
         for (size_t at = source.find("as_type<"); at != std::string::npos; at = source.find("as_type<", at + 1))
         {
            const size_t close = source.find(">(", at);
            if (close != std::string::npos && close > at && source[close - 1] == '*' &&
                source.compare(at + 8, 6, "device") == 0)
               source.replace(at, 7, "reinterpret_cast");
         }
         entry = msl.get_cleansed_entry_point_name("main", kModels[s]);
      }
      catch (const std::exception& e)
      {
         Con::errorf("GFXMetalShader - '%s' could not be translated to Metal: %s",
                     files[s]->getFullPath().c_str(), e.what());
         return false;
      }

      @autoreleasepool
      {
         MTLCompileOptions* options = [MTLCompileOptions new];
         options.languageVersion = MTLLanguageVersion3_0;
         NSError* error = nil;
         id<MTLLibrary> library = [device newLibraryWithSource:@(source.c_str()) options:options error:&error];
         if (!library)
         {
            Con::errorf("GFXMetalShader - '%s' failed to compile as Metal:\n%s",
                        files[s]->getFullPath().c_str(), error.localizedDescription.UTF8String);
            if (smLogErrors)
               Con::errorf("%s", source.c_str());
            return false;
         }
         mNative->functions[s] = [library newFunctionWithName:@(entry.c_str())];
         if (!mNative->functions[s])
         {
            Con::errorf("GFXMetalShader - '%s' has no function '%s' after translation",
                        files[s]->getFullPath().c_str(), entry.c_str());
            return false;
         }
         mNative->functions[s].label = @(files[s]->getFileName().c_str());
         if (s == StageCompute)
         {
            mNative->computePipeline = [device newComputePipelineStateWithFunction:mNative->functions[s] error:&error];
            if (!mNative->computePipeline)
            {
               Con::errorf("GFXMetalShader - '%s': no compute pipeline: %s", files[s]->getFullPath().c_str(),
                           error.localizedDescription.UTF8String);
               return false;
            }
         }
      }
   }
   return true;
}

void GFXMetalShader::_buildShaderConstantHandles()
{
   for (U32 i = 0; i < mShaderConsts.size(); i++)
   {
      GFXShaderConstDesc& desc = mShaderConsts[i];
      HandleMap::Iterator j = mHandles.find(desc.name);
      if (j != mHandles.end())
      {
         GFXMetalShaderConstHandle* handle = j->value;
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
         mHandles[desc.name] = new GFXMetalShaderConstHandle(this, desc);
   }

   for (U32 i = 0; i < mSamplerDescriptions.size(); i++)
   {
      const GFXShaderConstDesc& desc = mSamplerDescriptions[i];
      HandleMap::Iterator k = mHandles.find(desc.name);
      GFXMetalShaderConstHandle* handle;
      if (k != mHandles.end())
      {
         handle = k->value;
         handle->mDesc = desc;
      }
      else
      {
         handle = new GFXMetalShaderConstHandle(this, desc);
         mHandles[desc.name] = handle;
      }
      handle->mShader = this;
      handle->setValid(true);
   }

   _buildInstancingShaderConstantHandles();
   _resolveHandleBlocks();
}

void GFXMetalShader::_buildBlockLayout()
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

S32 GFXMetalShader::_findBlockInfo(U32 bindPoint, U32 stageIndex) const
{
   for (U32 i = 0; i < mBlockLayout.size(); i++)
      if (mBlockLayout[i].bindPoint == bindPoint && mBlockLayout[i].stageIndex == stageIndex)
         return i;
   return -1;
}

void GFXMetalShader::_resolveHandleBlocks()
{
   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
   {
      GFXMetalShaderConstHandle* handle = i->value;
      for (U32 slot = 0; slot < GFXMetalShaderConstHandle::StageSlotCount; slot++)
         handle->mBlockIndex[slot] = _findBlockInfo((U32)handle->mStageDescs[slot].bindPoint, slot);
      handle->mLayoutId = mBlockLayoutId;
   }
}

void GFXMetalShader::_buildInstancingShaderConstantHandles()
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

      GFXMetalShaderConstHandle* handle;
      HandleMap::Iterator j = mHandles.find(constName);
      if (j != mHandles.end())
         handle = j->value;
      else
      {
         handle = new GFXMetalShaderConstHandle(this, desc);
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

GFXShaderConstBufferRef GFXMetalShader::allocConstBuffer()
{
   GFXMetalShaderConstBuffer* buffer = new GFXMetalShaderConstBuffer(this);
   buffer->_buildBlocks(this);
   mActiveBuffers.push_back(buffer);
   buffer->registerResourceWithDevice(getOwningDevice());
   return buffer;
}

GFXShaderConstHandle* GFXMetalShader::getShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   if (i != mHandles.end())
      return i->value;

   GFXMetalShaderConstHandle* handle = new GFXMetalShaderConstHandle(this);
   handle->mDesc.name = name;
   handle->setValid(false);
   mHandles[name] = handle;
   return handle;
}

GFXShaderConstHandle* GFXMetalShader::findShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   return i != mHandles.end() ? i->value : NULL;
}

U32 GFXMetalShader::getAlignmentValue(const GFXShaderConstType constType) const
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
      AssertFatal(false, "GFXMetalShader::getAlignmentValue - unsupported type");
      return 0;
   }
}
