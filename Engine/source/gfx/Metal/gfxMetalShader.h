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

/// Shader constant handle. Every handle is invalid until reflection exists
/// (milestone 2, STATUS.md), so setSafe() skips them.
class GFXMetalShaderConstHandle : public GFXShaderConstHandle
{
public:
   GFXMetalShaderConstHandle(const String& name) : mName(name) {}

   const String& getName() const override { return mName; }
   GFXShaderConstType getType() const override { return GFXSCT_Float4; }
   U32 getArraySize() const override { return 1; }
   S32 getSamplerRegister() const override { return -1; }

private:
   String mName;
};

/// Shader constant buffer. Values are accepted and dropped; milestone 2
/// writes them into the per-frame constant ring bound with setVertexBuffer
/// / setFragmentBuffer.
class GFXMetalShaderConstBuffer : public GFXShaderConstBuffer
{
public:
   GFXMetalShaderConstBuffer(GFXMetalShader* shader);
   virtual ~GFXMetalShaderConstBuffer();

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
   WeakRefPtr<GFXMetalShader> mShader;
};

/// Shader. _init() succeeds without compiling anything, so materials load.
/// Milestone 2 turns the engine's HLSL into a metallib: DXC (the compiler
/// the Vulkan backend already uses) to DXIL, then Apple's Metal shader
/// converter; or DXC to SPIR-V, then SPIRV-Cross to MSL. Either way the
/// constants come from reflection, as on the other devices.
class GFXMetalShader : public GFXShader
{
   typedef GFXShader Parent;

public:
   GFXMetalShader();
   virtual ~GFXMetalShader();

   GFXShaderConstBufferRef allocConstBuffer() override;
   const Vector<GFXShaderConstDesc>& getShaderConstDesc() const override { return mConstDesc; }
   GFXShaderConstHandle* getShaderConstHandle(const String& name) override;
   GFXShaderConstHandle* findShaderConstHandle(const String& name) override;
   U32 getAlignmentValue(const GFXShaderConstType constType) const override;

   // GFXResource
   void zombify() override {}
   void resurrect() override {}

protected:
   friend class GFXMetalShaderConstBuffer;
   bool _init() override;

private:
   Vector<GFXShaderConstDesc> mConstDesc;
   typedef Map<String, GFXMetalShaderConstHandle*> HandleMap;
   HandleMap mHandles;
};

#endif // _GFXMETALSHADER_H_
