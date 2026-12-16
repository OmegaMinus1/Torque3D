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

/// Shader constant handle. Every handle is invalid until reflection exists
/// (milestone 2, STATUS.md), so setSafe() skips them.
class GFXD3D12ShaderConstHandle : public GFXShaderConstHandle
{
public:
   GFXD3D12ShaderConstHandle(const String& name) : mName(name) {}

   const String& getName() const override { return mName; }
   GFXShaderConstType getType() const override { return GFXSCT_Float4; }
   U32 getArraySize() const override { return 1; }
   // Stage 0 until milestone 2 reflects the real register: callers such as
   // CloudLayer pass it straight to GFX->setTexture, and -1 indexes past the
   // device's texture arrays.
   S32 getSamplerRegister() const override { return 0; }

private:
   String mName;
};

/// Shader constant buffer. Values are accepted and dropped; milestone 2
/// writes them into the per-frame constant ring the root signature reads.
class GFXD3D12ShaderConstBuffer : public GFXShaderConstBuffer
{
public:
   GFXD3D12ShaderConstBuffer(GFXD3D12Shader* shader);
   virtual ~GFXD3D12ShaderConstBuffer();

   GFXShader* getShader() override;

   /// The shader was (re)built: callers must set every constant again.
   void markLost() { mWasLost = true; }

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
   void set(GFXShaderConstHandle* handle, const MatrixF& mat,
            const GFXShaderConstType matrixType = GFXSCT_Float4x4) override {}
   void set(GFXShaderConstHandle* handle, const MatrixF* mat, const U32 arraySize,
            const GFXShaderConstType matrixType = GFXSCT_Float4x4) override {}

   // GFXResource
   const String describeSelf() const override;
   void zombify() override {}
   void resurrect() override {}

private:
   /// Weak: a buffer can outlive its shader.
   WeakRefPtr<GFXD3D12Shader> mShader;
};

/// Shader. _init() succeeds without compiling anything, so materials load.
/// Milestone 2 compiles the HLSL to DXIL with DXC (the compiler the Vulkan
/// backend already uses for SPIR-V) and reflects the constants.
class GFXD3D12Shader : public GFXShader
{
   typedef GFXShader Parent;

public:
   GFXD3D12Shader();
   virtual ~GFXD3D12Shader();

   GFXShaderConstBufferRef allocConstBuffer() override;
   const Vector<GFXShaderConstDesc>& getShaderConstDesc() const override { return mConstDesc; }
   GFXShaderConstHandle* getShaderConstHandle(const String& name) override;
   GFXShaderConstHandle* findShaderConstHandle(const String& name) override;
   U32 getAlignmentValue(const GFXShaderConstType constType) const override;

   // GFXResource
   void zombify() override {}
   void resurrect() override {}

protected:
   friend class GFXD3D12ShaderConstBuffer;
   bool _init() override;

private:
   Vector<GFXShaderConstDesc> mConstDesc;
   typedef Map<String, GFXD3D12ShaderConstHandle*> HandleMap;
   HandleMap mHandles;
};

#endif // _GFXD3D12SHADER_H_
