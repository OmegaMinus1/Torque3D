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
#include "gfx/Metal/gfxMetalShader.h"
#include "gfx/Metal/gfxMetalUtils.h"

//-----------------------------------------------------------------------------
// GFXMetalShaderConstBuffer
//-----------------------------------------------------------------------------

GFXMetalShaderConstBuffer::GFXMetalShaderConstBuffer(GFXMetalShader* shader)
   : mShader(shader)
{
}

GFXMetalShaderConstBuffer::~GFXMetalShaderConstBuffer()
{
   if (mShader)
      mShader->_unlinkBuffer(this);
}

GFXShader* GFXMetalShaderConstBuffer::getShader()
{
   return mShader;
}

const String GFXMetalShaderConstBuffer::describeSelf() const
{
   return String("Metal shader constant buffer (skeleton)");
}

//-----------------------------------------------------------------------------
// GFXMetalShader
//-----------------------------------------------------------------------------

GFXMetalShader::GFXMetalShader()
{
}

GFXMetalShader::~GFXMetalShader()
{
   for (HandleMap::Iterator i = mHandles.begin(); i != mHandles.end(); ++i)
      delete i->value;
   mHandles.clear();
}

bool GFXMetalShader::_init()
{
   GFXMETAL_NOT_IMPLEMENTED();

   // Nothing is compiled: every constant handle stays invalid. A reload
   // must still mark the buffers lost, as the real path will.
   for (U32 i = 0; i < mActiveBuffers.size(); i++)
      static_cast<GFXMetalShaderConstBuffer*>(mActiveBuffers[i])->markLost();
   return true;
}

GFXShaderConstBufferRef GFXMetalShader::allocConstBuffer()
{
   GFXMetalShaderConstBuffer* buffer = new GFXMetalShaderConstBuffer(this);
   buffer->registerResourceWithDevice(getOwningDevice());
   mActiveBuffers.push_back(buffer);
   return buffer;
}

GFXShaderConstHandle* GFXMetalShader::getShaderConstHandle(const String& name)
{
   HandleMap::Iterator i = mHandles.find(name);
   if (i != mHandles.end())
      return i->value;

   // An invalid handle, as for any constant the shader does not have.
   GFXMetalShaderConstHandle* handle = new GFXMetalShaderConstHandle(name);
   mHandles.insert(name, handle);
   return handle;
}

GFXShaderConstHandle* GFXMetalShader::findShaderConstHandle(const String& name)
{
   // No constants exist until reflection does.
   return NULL;
}

U32 GFXMetalShader::getAlignmentValue(const GFXShaderConstType constType) const
{
   // The engine's HLSL packing, as on D3D11 and Vulkan: arrays and
   // matrices align each element to a 16-byte register.
   return 16;
}
