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
#include "gfx/D3D12/gfxD3D12Shader.h"
#include "gfx/D3D12/gfxD3D12Utils.h"

//-----------------------------------------------------------------------------
// GFXD3D12ShaderConstBuffer
//-----------------------------------------------------------------------------

GFXD3D12ShaderConstBuffer::GFXD3D12ShaderConstBuffer(GFXD3D12Shader* shader)
   : mShader(shader)
{
}

GFXD3D12ShaderConstBuffer::~GFXD3D12ShaderConstBuffer()
{
   if (mShader)
      mShader->_unlinkBuffer(this);
}

GFXShader* GFXD3D12ShaderConstBuffer::getShader()
{
   return mShader;
}

const String GFXD3D12ShaderConstBuffer::describeSelf() const
{
   return String("D3D12 shader constant buffer (skeleton)");
}

//-----------------------------------------------------------------------------
// GFXD3D12Shader
//-----------------------------------------------------------------------------

GFXD3D12Shader::GFXD3D12Shader()
{
}

GFXD3D12Shader::~GFXD3D12Shader()
{
   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
      delete i->value;
   mHandles.clear();
}

bool GFXD3D12Shader::_init()
{
   GFXD3D12_NOT_IMPLEMENTED();

   // Nothing is compiled: every constant handle stays invalid. A reload
   // must still mark the buffers lost, as the real path will.
   for (U32 i = 0; i < mActiveBuffers.size(); i++)
      static_cast<GFXD3D12ShaderConstBuffer*>(mActiveBuffers[i])->markLost();
   return true;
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

   // An invalid handle, as for any constant the shader does not have.
   GFXD3D12ShaderConstHandle* handle = new GFXD3D12ShaderConstHandle(name);
   mHandles.insert(name, handle);
   return handle;
}

GFXShaderConstHandle* GFXD3D12Shader::findShaderConstHandle(const String& name)
{
   // No constants exist until reflection does.
   return NULL;
}

U32 GFXD3D12Shader::getAlignmentValue(const GFXShaderConstType constType) const
{
   // HLSL constant buffer packing, as on D3D11: arrays and matrices align
   // each element to a 16-byte register.
   return 16;
}
