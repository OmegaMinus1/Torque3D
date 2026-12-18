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
#include "gfx/D3D12/gfxD3D12Api.h"
#include "gfx/D3D12/gfxD3D12Shader.h"
#include "gfx/Vulkan/gfxVulkanShaderCompiler.h"
#include "console/console.h"

#include "platform/tmm_off.h"
#include <d3d12shader.h>
#include "platform/tmm_on.h"

static const char* const kProfiles[GFXD3D12Shader::StageCount] = { "vs_6_0", "ps_6_0", "gs_6_0", "cs_6_0" };
static const char* const kStageNames[GFXD3D12Shader::StageCount] = { "vertex", "pixel", "geometry", "compute" };
static const GFXShaderStage kGfxStages[GFXD3D12Shader::StageCount] = { VERTEX_SHADER, PIXEL_SHADER, GEOMETRY_SHADER, COMPUTE_SHADER };

static U32 sNextSerial = 1;

//-----------------------------------------------------------------------------
// GFXD3D12ShaderConstHandle
//-----------------------------------------------------------------------------

GFXD3D12ShaderConstHandle::GFXD3D12ShaderConstHandle(GFXD3D12Shader* shader)
   : mStageMask(0),
     mShader(shader),
     mInstancingConstant(false)
{
   mValid = false;
}

GFXD3D12ShaderConstHandle::GFXD3D12ShaderConstHandle(GFXD3D12Shader* shader, const GFXShaderConstDesc& desc)
   : mDesc(desc),
     mStageMask(0),
     mShader(shader),
     mInstancingConstant(false)
{
   mValid = desc.constType != GFXSCT_ConstBuffer;
}

void GFXD3D12ShaderConstHandle::addDesc(U32 stageIndex, const GFXShaderConstDesc& desc)
{
   mStageDesc[stageIndex] = desc;
   mStageMask |= BIT(stageIndex);
}

void GFXD3D12ShaderConstHandle::clear()
{
   mStageMask = 0;
   mInstancingConstant = false;
   mValid = false;
}

//-----------------------------------------------------------------------------
// GFXD3D12ShaderConstBuffer
//-----------------------------------------------------------------------------

GFXD3D12ShaderConstBuffer::GFXD3D12ShaderConstBuffer(GFXD3D12Shader* shader)
   : mShader(shader)
{
   _setBlocks(shader);
}

GFXD3D12ShaderConstBuffer::~GFXD3D12ShaderConstBuffer()
{
   _freeBlocks();
   if (mShader)
      mShader->_unlinkBuffer(this);
}

GFXShader* GFXD3D12ShaderConstBuffer::getShader()
{
   return mShader;
}

void GFXD3D12ShaderConstBuffer::_setBlocks(GFXD3D12Shader* shader)
{
   _freeBlocks();
   for (U32 i = 0; i < shader->mCBuffers.size(); i++)
   {
      const GFXD3D12Shader::CBufferDesc& cb = shader->mCBuffers[i];
      Block block;
      block.stage = cb.stage;
      block.bindPoint = cb.bindPoint;
      block.size = cb.size;
      block.data = new U8[cb.size];
      dMemset(block.data, 0, cb.size);
      mBlocks.push_back(block);
   }
}

void GFXD3D12ShaderConstBuffer::_freeBlocks()
{
   for (U32 i = 0; i < mBlocks.size(); i++)
      delete[] mBlocks[i].data;
   mBlocks.clear();
}

U8* GFXD3D12ShaderConstBuffer::_blockData(U32 stage, U32 bindPoint)
{
   for (U32 i = 0; i < mBlocks.size(); i++)
      if (mBlocks[i].stage == stage && mBlocks[i].bindPoint == bindPoint)
         return mBlocks[i].data;
   return NULL;
}

void GFXD3D12ShaderConstBuffer::_setMatrix(const GFXShaderConstDesc& desc, U32 size, const void* data, U8* base)
{
   if (desc.constType == GFXSCT_Float4x4)
   {
      dMemcpy(base + desc.offset, data, getMin(size, desc.size ? desc.size : size));
      return;
   }

   // Smaller matrices: each row of a MatrixF lands on a 16-byte register,
   // the last one only as wide as the matrix (as on D3D11).
   U32 rowBytes;
   switch (desc.constType)
   {
   case GFXSCT_Float2x2: rowBytes = 24; break;
   case GFXSCT_Float3x3: rowBytes = 44; break;
   case GFXSCT_Float4x3: rowBytes = 48; break;
   case GFXSCT_Float3x4: rowBytes = 60; break;
   default:
      AssertFatal(false, "GFXD3D12ShaderConstBuffer::_setMatrix - unhandled matrix type");
      return;
   }

   U8* dst = base + desc.offset;
   const U8* src = (const U8*)data;
   const U8* end = src + size;
   while (src < end)
   {
      dMemcpy(dst, src, rowBytes);
      dst += rowBytes;
      src += sizeof(MatrixF);
   }
}

void GFXD3D12ShaderConstBuffer::_internalSet(GFXShaderConstHandle* handle, U32 size, const void* data)
{
   AssertFatal(handle && handle->isValid(), "GFXD3D12ShaderConstBuffer - invalid handle");
   GFXD3D12ShaderConstHandle* h = static_cast<GFXD3D12ShaderConstHandle*>(handle);
   AssertFatal(h->mShader == mShader, "GFXD3D12ShaderConstBuffer - the handle belongs to another shader");

   if (h->mInstancingConstant)
   {
      if (mInstPtr)
         dMemcpy(mInstPtr + h->mDesc.offset, data, size);
      return;
   }

   for (U32 stage = 0; stage < GFXD3D12Shader::StageCount; stage++)
   {
      if (!(h->mStageMask & BIT(stage)))
         continue;
      const GFXShaderConstDesc& desc = h->mStageDesc[stage];
      U8* base = _blockData(stage, desc.bindPoint);
      if (!base)
         continue;

      switch (desc.constType)
      {
      case GFXSCT_Float2x2:
      case GFXSCT_Float3x3:
      case GFXSCT_Float4x3:
      case GFXSCT_Float3x4:
      case GFXSCT_Float4x4:
         _setMatrix(desc, size, data, base);
         continue;
      default:
         break;
      }

      // Never past the constant: arrays from script may be longer.
      const U32 n = desc.size ? getMin(size, (U32)desc.size) : size;
      dMemcpy(base + desc.offset, data, n);
   }
}

void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const F32 fv) { _internalSet(handle, sizeof(F32), &fv); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point2F& fv) { _internalSet(handle, sizeof(Point2F), &fv); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point3F& fv) { _internalSet(handle, sizeof(Point3F), &fv); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point4F& fv) { _internalSet(handle, sizeof(Point4F), &fv); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const PlaneF& fv) { _internalSet(handle, sizeof(PlaneF), &fv); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const LinearColorF& fv) { _internalSet(handle, sizeof(Point4F), &fv); }

void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const S32 fv)
{
   // Sampler registers are fixed in HLSL; only GLSL sets them.
   if (static_cast<GFXD3D12ShaderConstHandle*>(handle)->isSampler())
      return;
   _internalSet(handle, sizeof(S32), &fv);
}

void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point2I& fv) { _internalSet(handle, sizeof(Point2I), &fv); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point3I& fv) { _internalSet(handle, sizeof(Point3I), &fv); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const Point4I& fv) { _internalSet(handle, sizeof(Point4I), &fv); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<F32>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point2F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point3F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point4F>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<S32>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point2I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point3I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }
void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const AlignedArray<Point4I>& fv) { _internalSet(handle, fv.getElementSize() * fv.size(), fv.getBuffer()); }

void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const MatrixF& mat, const GFXShaderConstType matrixType)
{
   AssertFatal(handle && handle->isValid(), "GFXD3D12ShaderConstBuffer::set - invalid handle");
   GFXD3D12ShaderConstHandle* h = static_cast<GFXD3D12ShaderConstHandle*>(handle);
   AssertFatal(!h->isSampler(), "GFXD3D12ShaderConstBuffer::set - a matrix for a sampler");

   if (h->mInstancingConstant)
   {
      if (matrixType == GFXSCT_Float4x4 && mInstPtr)
         dMemcpy(mInstPtr + h->mDesc.offset, mat, sizeof(mat));
      return;
   }

   // HLSL reads constant buffer matrices column-major: transpose, except
   // 4x3, which D3D11 also sends as it is.
   MatrixF transposed;
   if (matrixType == GFXSCT_Float4x3)
      transposed = mat;
   else
      mat.transposeTo(transposed);
   _internalSet(handle, sizeof(MatrixF), &transposed);
}

void GFXD3D12ShaderConstBuffer::set(GFXShaderConstHandle* handle, const MatrixF* mat, const U32 arraySize,
                                    const GFXShaderConstType matrixType)
{
   AssertFatal(handle && handle->isValid(), "GFXD3D12ShaderConstBuffer::set - invalid handle");
   GFXD3D12ShaderConstHandle* h = static_cast<GFXD3D12ShaderConstHandle*>(handle);
   AssertFatal(!h->isSampler(), "GFXD3D12ShaderConstBuffer::set - a matrix for a sampler");
   if (h->mInstancingConstant)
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

void GFXD3D12ShaderConstBuffer::activate()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device)
      return;
   for (U32 i = 0; i < mBlocks.size(); i++)
   {
      const Block& block = mBlocks[i];
      GFXD3D12Device::UploadAlloc upload;
      if (!device->allocUpload(block.size, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT, upload))
         continue;
      dMemcpy(upload.cpu, block.data, block.size);
      device->setConstantBuffer(block.stage, block.bindPoint, upload.gpu);
   }
   mWasLost = false;
}

void GFXD3D12ShaderConstBuffer::onShaderReload(GFXD3D12Shader* shader)
{
   AssertFatal(shader == mShader, "GFXD3D12ShaderConstBuffer::onShaderReload - another shader");
   _setBlocks(shader);
   mWasLost = true;
}

const String GFXD3D12ShaderConstBuffer::describeSelf() const
{
   return String::ToString("GFXD3D12ShaderConstBuffer: %u constant buffers", mBlocks.size());
}

//-----------------------------------------------------------------------------
// GFXD3D12Shader
//-----------------------------------------------------------------------------

GFXD3D12Shader::GFXD3D12Shader()
   : mSerial(0),
     mTextureDimKey(0)
{
   dMemset(mTextureDims, 0, sizeof(mTextureDims));
}

GFXD3D12Shader::~GFXD3D12Shader()
{
   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
      delete i->value;
   mHandles.clear();
}

bool GFXD3D12Shader::_init()
{
   PROFILE_SCOPE(GFXD3D12Shader_Init);

   for (U32 i = 0; i < StageCount; i++)
      mCode[i].clear();
   mCBuffers.clear();
   mShaderConsts.clear();
   mSamplerDescriptions.clear();
   mTextureOnlySamplers.clear();
   dMemset(mTextureDims, 0, sizeof(mTextureDims));
   mTextureDimKey = 0;

   // As on Vulkan: the system-wide macros, the shader's own, what D3D11
   // adds, and TORQUE_D3D12 for code that needs to know.
   Vector<GFXShaderMacro> macros;
   macros.merge(smGlobalMacros);
   macros.merge(mMacros);
   macros.increment();
   macros.last().name = "TORQUE_SM";
   macros.last().value = "50";
   macros.increment();
   macros.last().name = "TORQUE_D3D12";
   macros.last().value = "1";
   // Where the bindless tables start in the shader-visible heap (the
   // compiler turns the space2 arrays into ResourceDescriptorHeap reads).
   macros.increment();
   macros.last().name = "TORQUE_BINDLESS_T0_BASE";
   macros.last().value = String::ToString("%uu", (U32)GFXD3D12Device::Bindless2DBase);
   macros.increment();
   macros.last().name = "TORQUE_BINDLESS_T1_BASE";
   macros.last().value = String::ToString("%uu", (U32)GFXD3D12Device::BindlessCubeBase);

   if (!mVertexFile.isEmpty() && !_compileStage(mVertexFile, StageVertex, macros))
      return false;
   if (!mPixelFile.isEmpty() && !_compileStage(mPixelFile, StagePixel, macros))
      return false;
   if (!mGeometryFile.isEmpty() && !_compileStage(mGeometryFile, StageGeometry, macros))
      return false;
   if (!mComputeFile.isEmpty() && !_compileStage(mComputeFile, StageCompute, macros))
      return false;

   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
      i->value->clear();
   _buildShaderConstantHandles();

   mSerial = sNextSerial++;
   for (U32 i = 0; i < mActiveBuffers.size(); i++)
      static_cast<GFXD3D12ShaderConstBuffer*>(mActiveBuffers[i])->onShaderReload(this);
   return true;
}

bool GFXD3D12Shader::_compileStage(const Torque::Path& file, Stage stage, const Vector<GFXShaderMacro>& macros)
{
   PROFILE_SCOPE(GFXD3D12Shader_CompileStage);

   Vector<GFXVulkanShaderCompiler::Macro> compileMacros;
   for (U32 i = 0; i < macros.size(); i++)
   {
      GFXVulkanShaderCompiler::Macro m;
      m.name = macros[i].name;
      m.value = macros[i].value;
      compileMacros.push_back(m);
   }

   Vector<U8> reflection;
   String log;
   // Shader model 6.6 where the device has it: addresses, the bindless
   // tables and ray queries need it.
   String profile = kProfiles[stage];
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (device && device->getRayTracingCaps().bufferDeviceAddress)
      profile = profile.substr(0, 3) + "6_6";
   const bool compiled = GFXVulkanShaderCompiler::compileDxil(file.getFullPath(), profile.c_str(), compileMacros,
                                                              mCode[stage], reflection, log);
   if (log.isNotEmpty())
   {
      if (!compiled && smLogErrors)
         Con::errorf("GFXD3D12Shader: %s shader %s failed to compile:\n%s", kStageNames[stage], file.getFullPath().c_str(), log.c_str());
      else if (compiled && smLogWarnings)
         Con::warnf("GFXD3D12Shader: %s shader %s:\n%s", kStageNames[stage], file.getFullPath().c_str(), log.c_str());
   }
   if (!compiled)
   {
      mCode[stage].clear();
      return false;
   }

   ID3D12ShaderReflection* refl = NULL;
   if (!GFXVulkanShaderCompiler::createReflection(reflection, &__uuidof(ID3D12ShaderReflection), (void**)&refl) || !refl)
   {
      Con::errorf("GFXD3D12Shader: no reflection for %s", file.getFullPath().c_str());
      mCode[stage].clear();
      return false;
   }
   _reflect(refl, stage);
   refl->Release();
   return true;
}

static GFXShaderConstType convertConstType(const D3D12_SHADER_TYPE_DESC& typeDesc)
{
   if (typeDesc.Class == D3D_SVC_SCALAR || typeDesc.Class == D3D_SVC_VECTOR)
   {
      switch (typeDesc.Type)
      {
      case D3D_SVT_BOOL:  return (GFXShaderConstType)((U32)GFXSCT_Bool + typeDesc.Columns - 1);
      case D3D_SVT_INT:   return (GFXShaderConstType)((U32)GFXSCT_Int + typeDesc.Columns - 1);
      case D3D_SVT_FLOAT: return (GFXShaderConstType)((U32)GFXSCT_Float + typeDesc.Columns - 1);
      case D3D_SVT_UINT:  return (GFXShaderConstType)((U32)GFXSCT_UInt + typeDesc.Columns - 1);
      default: break;
      }
   }
   else if ((typeDesc.Class == D3D_SVC_MATRIX_COLUMNS || typeDesc.Class == D3D_SVC_MATRIX_ROWS) &&
            typeDesc.Type == D3D_SVT_FLOAT)
   {
      if (typeDesc.Rows == 2 && typeDesc.Columns == 2)
         return GFXSCT_Float2x2;
      if (typeDesc.Rows == 3)
         return typeDesc.Columns == 4 ? GFXSCT_Float3x4 : GFXSCT_Float3x3;
      if (typeDesc.Rows == 4)
         return typeDesc.Columns == 3 ? GFXSCT_Float4x3 : GFXSCT_Float4x4;
   }
   return GFXSCT_Uknown;
}

void GFXD3D12Shader::_reflect(void* reflection, Stage stage)
{
   ID3D12ShaderReflection* refl = (ID3D12ShaderReflection*)reflection;
   D3D12_SHADER_DESC shaderDesc;
   if (FAILED(refl->GetDesc(&shaderDesc)))
      return;

   for (U32 i = 0; i < shaderDesc.ConstantBuffers; i++)
   {
      ID3D12ShaderReflectionConstantBuffer* cb = refl->GetConstantBufferByIndex(i);
      D3D12_SHADER_BUFFER_DESC cbDesc;
      if (FAILED(cb->GetDesc(&cbDesc)) || cbDesc.Type != D3D_CT_CBUFFER)
         continue;

      D3D12_SHADER_INPUT_BIND_DESC bind;
      if (FAILED(refl->GetResourceBindingDescByName(cbDesc.Name, &bind)))
         continue;
      if (bind.Space != 0 || bind.BindPoint >= MaxCBuffers)
      {
         Con::errorf("GFXD3D12Shader: constant buffer %s at b%u space%u is outside the root signature (b0-b%u, space0)",
                     cbDesc.Name, bind.BindPoint, bind.Space, MaxCBuffers - 1);
         continue;
      }

      CBufferDesc desc;
      desc.stage = stage;
      desc.bindPoint = bind.BindPoint;
      desc.size = cbDesc.Size;
      mCBuffers.push_back(desc);

      for (U32 j = 0; j < cbDesc.Variables; j++)
      {
         ID3D12ShaderReflectionVariable* var = cb->GetVariableByIndex(j);
         D3D12_SHADER_VARIABLE_DESC varDesc;
         D3D12_SHADER_TYPE_DESC typeDesc;
         var->GetDesc(&varDesc);
         var->GetType()->GetDesc(&typeDesc);
         // Structs are skipped, as on D3D11.
         if (typeDesc.Class == D3D_SVC_STRUCT)
            continue;

         GFXShaderConstDesc c;
         c.name = String(varDesc.Name);
         if (c.name.find("$") != 0)
            c.name = String::ToString("$%s", c.name.c_str());
         c.bindPoint = bind.BindPoint;
         c.offset = varDesc.StartOffset;
         c.arraySize = getMax(typeDesc.Elements, 1U);
         c.size = varDesc.Size;
         c.shaderStage = kGfxStages[stage];
         c.samplerReg = -1;
         c.constType = convertConstType(typeDesc);
         mShaderConsts.push_back(c);
      }
   }

   for (U32 i = 0; i < shaderDesc.BoundResources; i++)
   {
      D3D12_SHADER_INPUT_BIND_DESC bind;
      refl->GetResourceBindingDesc(i, &bind);
      // The kind of texture each unit reads: the device binds a null view of
      // that kind where the unit has none (a cube where a 2D view sits is
      // undefined, and GPU-based validation reports it).
      if (bind.Type == D3D_SIT_TEXTURE && bind.Space == 0)
      {
         for (U32 k = 0; k < bind.BindCount && bind.BindPoint + k < GFX_TEXTURE_STAGE_COUNT; k++)
         {
            const U32 unit = bind.BindPoint + k;
            mTextureDims[unit] = (U8)bind.Dimension;
            mTextureDimKey = (mTextureDimKey & ~(0xFull << (unit * 4))) | ((U64)(bind.Dimension & 0xF) << (unit * 4));
         }
         if (bind.BindCount == 1)
         {
            // TORQUE_UNIFORM_SAMPLER2D(X) declares texture_X and sampler X;
            // the sampler's handle, $X, is the one materials bind texture_X by.
            if (dStrStartsWith(bind.Name, "texture_") && bind.Name[8])
            {
               GFXShaderConstDesc tex;
               tex.name = String::ToString("$%s", bind.Name + 8);
               tex.constType = GFXSCT_Sampler;
               tex.samplerReg = bind.BindPoint;
               tex.bindPoint = -1;
               tex.shaderStage = kGfxStages[stage];
               tex.arraySize = 1;
               mTextureOnlySamplers.push_back(tex);
            }
         }
      }
      if (bind.Type != D3D_SIT_SAMPLER)
         continue;

      GFXShaderConstDesc c;
      c.name = String(bind.Name);
      if (c.name.find("$") != 0)
         c.name = String::ToString("$%s", c.name.c_str());
      c.constType = GFXSCT_Sampler;
      c.samplerReg = bind.BindPoint;
      c.bindPoint = -1;
      c.shaderStage = kGfxStages[stage];
      c.arraySize = bind.BindCount;
      mSamplerDescriptions.push_back(c);
   }
}

static U32 stageIndexOf(GFXShaderStage stage)
{
   for (U32 i = 0; i < GFXD3D12Shader::StageCount; i++)
      if (kGfxStages[i] == stage)
         return i;
   return 0;
}

void GFXD3D12Shader::_buildShaderConstantHandles()
{
   // A texture only read with Load or GetDimensions leaves its sampler unused,
   // and the compiler drops it, and with it the handle the material would bind
   // the texture by: the unit then reads whatever was set on it last. Such a
   // texture gets the handle its sampler would have had.
   for (U32 i = 0; i < mTextureOnlySamplers.size(); i++)
   {
      bool known = false;
      for (U32 j = 0; j < mSamplerDescriptions.size() && !known; j++)
         known = mSamplerDescriptions[j].name.equal(mTextureOnlySamplers[i].name, String::NoCase);
      if (!known)
         mSamplerDescriptions.push_back(mTextureOnlySamplers[i]);
   }
   mTextureOnlySamplers.clear();

   for (U32 i = 0; i < mShaderConsts.size(); i++)
   {
      const GFXShaderConstDesc& desc = mShaderConsts[i];
      GFXD3D12ShaderConstHandle* handle;
      HandleMap::Iterator j = mHandles.find(desc.name);
      if (j != mHandles.end())
      {
         handle = j->value;
         if (handle->mStageMask == 0)
            handle->mDesc = desc;
      }
      else
      {
         handle = new GFXD3D12ShaderConstHandle(this, desc);
         mHandles.insert(desc.name, handle);
      }
      handle->mShader = this;
      handle->addDesc(stageIndexOf(desc.shaderStage), desc);
      handle->setValid(true);
   }

   for (U32 i = 0; i < mSamplerDescriptions.size(); i++)
   {
      const GFXShaderConstDesc& desc = mSamplerDescriptions[i];
      GFXD3D12ShaderConstHandle* handle;
      HandleMap::Iterator j = mHandles.find(desc.name);
      if (j != mHandles.end())
      {
         handle = j->value;
         handle->mDesc = desc;
      }
      else
      {
         handle = new GFXD3D12ShaderConstHandle(this, desc);
         mHandles.insert(desc.name, handle);
      }
      handle->mShader = this;
      handle->setValid(true);
   }

   _buildInstancingShaderConstantHandles();
}

void GFXD3D12Shader::_buildInstancingShaderConstantHandles()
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

      GFXD3D12ShaderConstHandle* handle;
      HandleMap::Iterator j = mHandles.find(constName);
      if (j != mHandles.end())
      {
         handle = j->value;
         handle->mDesc = desc;
      }
      else
      {
         handle = new GFXD3D12ShaderConstHandle(this, desc);
         mHandles.insert(constName, handle);
      }
      handle->mShader = this;
      handle->setValid(true);
      handle->mInstancingConstant = true;

      // A matrix is 3 or 4 elements with the same semantic.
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

GFXShaderConstBufferRef GFXD3D12Shader::allocConstBuffer()
{
   GFXD3D12ShaderConstBuffer* buffer = new GFXD3D12ShaderConstBuffer(this);
   buffer->registerResourceWithDevice(getOwningDevice());
   mActiveBuffers.push_back(buffer);
   return buffer;
}

GFXShaderConstHandle* GFXD3D12Shader::getShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   if (i != mHandles.end())
      return i->value;

   GFXD3D12ShaderConstHandle* handle = new GFXD3D12ShaderConstHandle(this);
   handle->mDesc.name = name;
   mHandles.insert(name, handle);
   return handle;
}

GFXShaderConstHandle* GFXD3D12Shader::findShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   return i != mHandles.end() ? i->value : NULL;
}

U32 GFXD3D12Shader::getAlignmentValue(const GFXShaderConstType constType) const
{
   // HLSL constant buffer packing, as on D3D11.
   switch (constType)
   {
   case GFXSCT_Float2x2: return 16 * 2;
   case GFXSCT_Float3x3:
   case GFXSCT_Float4x3: return 16 * 3;
   case GFXSCT_Float4x4: return 16 * 4;
   default:              return 16;
   }
}
