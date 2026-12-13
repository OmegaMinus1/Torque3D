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
#include "gfx/Metal/gfxMetalBuffer.h"
#include "gfx/Metal/gfxMetalUtils.h"
#include "gfx/gfxDevice.h"

//-----------------------------------------------------------------------------
// GFXMetalVertexBuffer
//-----------------------------------------------------------------------------

GFXMetalVertexBuffer::GFXMetalVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                                           U32 vertexSize, GFXBufferType bufferType, void* data)
   : GFXVertexBuffer(device, numVerts, vertexFormat, vertexSize, bufferType)
{
   mShadow.setSize(numVerts * vertexSize);
   if (data && mShadow.size())
      dMemcpy(mShadow.address(), data, mShadow.size());
}

void GFXMetalVertexBuffer::lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr)
{
   AssertFatal(!isLocked, "GFXMetalVertexBuffer::lock - already locked");
   if (vertexEnd == 0 || vertexEnd > mNumVerts)
      vertexEnd = mNumVerts;
   AssertFatal(vertexStart <= vertexEnd, "GFXMetalVertexBuffer::lock - bad range");

   lockedVertexStart = vertexStart;
   lockedVertexEnd = vertexEnd;
   isLocked = true;
   *vertexPtr = mShadow.size() ? mShadow.address() + vertexStart * mVertexSize : NULL;
}

void GFXMetalVertexBuffer::unlock()
{
   AssertFatal(isLocked, "GFXMetalVertexBuffer::unlock - not locked");
   isLocked = false;
   lockedVertexStart = 0;
   lockedVertexEnd = 0;
   // Milestone 2: copy the locked range to the GPU buffer here.
}

void GFXMetalVertexBuffer::prepare()
{
   GFXMETAL_NOT_IMPLEMENTED();
}

//-----------------------------------------------------------------------------
// GFXMetalPrimitiveBuffer
//-----------------------------------------------------------------------------

GFXMetalPrimitiveBuffer::GFXMetalPrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount,
                                                 GFXBufferType bufferType, void* data)
   : GFXPrimitiveBuffer(device, indexCount, primitiveCount, bufferType),
     mLocked(false)
{
   mShadow.setSize(indexCount);
   if (data && indexCount)
      dMemcpy(mShadow.address(), data, indexCount * sizeof(U16));
}

void GFXMetalPrimitiveBuffer::lock(U32 indexStart, U32 indexEnd, void** indexPtr)
{
   AssertFatal(!mLocked, "GFXMetalPrimitiveBuffer::lock - already locked");
   if (indexEnd == 0 || indexEnd > mIndexCount)
      indexEnd = mIndexCount;
   AssertFatal(indexStart <= indexEnd, "GFXMetalPrimitiveBuffer::lock - bad range");

   mLocked = true;
   *indexPtr = mShadow.size() ? mShadow.address() + indexStart : NULL;
}

void GFXMetalPrimitiveBuffer::unlock()
{
   AssertFatal(mLocked, "GFXMetalPrimitiveBuffer::unlock - not locked");
   mLocked = false;
   // Milestone 2: copy the locked range to the GPU buffer here.
}

void GFXMetalPrimitiveBuffer::prepare()
{
   // Binding the index buffer goes through the device; nothing to do until
   // the device records command lists.
   GFXMETAL_NOT_IMPLEMENTED();
}
