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

#ifndef _GFXD3D12SHADER_H_
#define _GFXD3D12SHADER_H_

#include "gfx/gfxShader.h"
#include "core/util/tDictionary.h"

class GFXD3D12Shader;

/// Shader constant handle: the constant's place in each stage's constant
/// buffer, from DXC's reflection, as on D3D11.
class GFXD3D12ShaderConstHandle : public GFXShaderConstHandle
{
   friend class GFXD3D12Shader;
   friend class GFXD3D12ShaderConstBuffer;

public:
   GFXD3D12ShaderConstHandle(GFXD3D12Shader* shader);
   GFXD3D12ShaderConstHandle(GFXD3D12Shader* shader, const GFXShaderConstDesc& desc);

   const String& getName() const override { return mDesc.name; }
   GFXShaderConstType getType() const override { return mDesc.constType; }
   U32 getArraySize() const override { return mDesc.arraySize; }
   S32 getSamplerRegister() const override { return (!isSampler() || !mValid) ? -1 : mDesc.samplerReg; }

   bool isSampler() const { return getType() >= GFXSCT_Sampler; }
   void setValid(bool valid) { mValid = valid; }
   void addDesc(U32 stageIndex, const GFXShaderConstDesc& desc);

   /// Back to the state of a handle the shader does not have (before a reload).
   void clear();

private:
   GFXShaderConstDesc mDesc;
   GFXShaderConstDesc mStageDesc[4];   ///< by GFXD3D12Shader::Stage
   U32 mStageMask;                     ///< bit per GFXD3D12Shader::Stage
   GFXD3D12Shader* mShader;
   bool mInstancingConstant;
};

/// Shader constant buffer: a CPU copy of each stage's constant buffers in
/// the D3D11 layout. activate() copies them into the frame's upload memory
/// and hands their addresses to the device as root constant buffer views.
class GFXD3D12ShaderConstBuffer : public GFXShaderConstBuffer
{
public:
   GFXD3D12ShaderConstBuffer(GFXD3D12Shader* shader);
   virtual ~GFXD3D12ShaderConstBuffer();

   GFXShader* getShader() override;

   /// Uploads the buffers and binds them for the next draw.
   void activate();
   /// The shader was rebuilt: the buffers take its new layout.
   void onShaderReload(GFXD3D12Shader* shader);

   void set(GFXShaderConstHandle* handle, const F32 f) override;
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
   void set(GFXShaderConstHandle* handle, const MatrixF& mat,
            const GFXShaderConstType matrixType = GFXSCT_Float4x4) override;
   void set(GFXShaderConstHandle* handle, const MatrixF* mat, const U32 arraySize,
            const GFXShaderConstType matrixType = GFXSCT_Float4x4) override;

   // GFXResource
   const String describeSelf() const override;
   void zombify() override {}
   void resurrect() override {}

private:
   struct Block
   {
      U32 stage;        ///< GFXD3D12Shader::Stage
      U32 bindPoint;    ///< b#
      U32 size;
      U8* data;
   };

   void _setBlocks(GFXD3D12Shader* shader);
   void _freeBlocks();
   U8* _blockData(U32 stage, U32 bindPoint);
   void _internalSet(GFXShaderConstHandle* handle, U32 size, const void* data);
   static void _setMatrix(const GFXShaderConstDesc& desc, U32 size, const void* data, U8* base);

   /// Weak: a buffer can outlive its shader.
   WeakRefPtr<GFXD3D12Shader> mShader;
   Vector<Block> mBlocks;
};

/// Shader: the HLSL compiled to DXIL by DXC (the compiler the Vulkan
/// backend uses for SPIR-V), with the constants reflected as on D3D11.
class GFXD3D12Shader : public GFXShader
{
   typedef GFXShader Parent;
   friend class GFXD3D12ShaderConstBuffer;

public:
   enum Stage
   {
      StageVertex,
      StagePixel,
      StageGeometry,
      StageCompute,
      StageCount,
   };

   /// Constant buffers b0..b(MaxCBuffers-1) per stage: the root signature's
   /// root constant buffer views.
   enum { MaxCBuffers = 4 };

   GFXD3D12Shader();
   virtual ~GFXD3D12Shader();

   GFXShaderConstBufferRef allocConstBuffer() override;
   const Vector<GFXShaderConstDesc>& getShaderConstDesc() const override { return mShaderConsts; }
   GFXShaderConstHandle* getShaderConstHandle(const String& name) override;
   GFXShaderConstHandle* findShaderConstHandle(const String& name) override;
   U32 getAlignmentValue(const GFXShaderConstType constType) const override;

   // GFXResource
   void zombify() override {}
   void resurrect() override {}

   /// The stage's DXIL; empty when the shader has no such stage.
   const Vector<U8>& getCode(Stage stage) const { return mCode[stage]; }
   /// Changes on every (re)compile, so pipeline states built on an older
   /// build are not reused.
   U32 getSerial() const { return mSerial; }
   bool isValidForDraw() const { return !mCode[StageVertex].empty(); }
   bool isValidForDispatch() const { return !mCode[StageCompute].empty(); }
   /// The view dimension (D3D_SRV_DIMENSION) texture unit t# is declared
   /// with; 0 where no stage reads it.
   U32 getTextureDim(U32 unit) const { return unit < GFX_TEXTURE_STAGE_COUNT ? mTextureDims[unit] : 0; }
   /// Every unit's dimension, four bits each: the texture table is written
   /// again when a draw's shader declares other kinds.
   U64 getTextureDimKey() const { return mTextureDimKey; }

protected:
   bool _init() override;

private:
   struct CBufferDesc
   {
      U32 stage;
      U32 bindPoint;
      U32 size;
   };

   bool _compileStage(const Torque::Path& file, Stage stage, const Vector<GFXShaderMacro>& macros);
   void _reflect(void* reflection, Stage stage);
   void _buildShaderConstantHandles();
   void _buildInstancingShaderConstantHandles();

   Vector<U8> mCode[StageCount];
   U32 mSerial;
   Vector<CBufferDesc> mCBuffers;
   Vector<GFXShaderConstDesc> mShaderConsts;
   Vector<GFXShaderConstDesc> mSamplerDescriptions;
   /// TORQUE_UNIFORM_SAMPLER2D's textures (texture_X), as the sampler X's
   /// handle would name them: for those only read with Load, whose sampler
   /// the compiler drops, _buildShaderConstantHandles adds it.
   Vector<GFXShaderConstDesc> mTextureOnlySamplers;
   U8 mTextureDims[GFX_TEXTURE_STAGE_COUNT];
   U64 mTextureDimKey;
   typedef Map<String, GFXD3D12ShaderConstHandle*> HandleMap;
   HandleMap mHandles;
};

#endif // _GFXD3D12SHADER_H_
