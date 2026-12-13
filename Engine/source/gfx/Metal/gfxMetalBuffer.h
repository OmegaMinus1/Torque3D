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

#ifndef _GFXMETALBUFFER_H_
#define _GFXMETALBUFFER_H_

#include "gfx/gfxVertexBuffer.h"
#include "gfx/gfxPrimitiveBuffer.h"
#include "core/util/tVector.h"

/// Vertex buffer. For now the data lives in system memory, so lock() and
/// unlock() behave and callers can fill it; nothing reaches the GPU yet.
/// Milestone 2 (STATUS.md) moves static buffers into private-storage
/// MTLBuffers and volatile/dynamic ones into a per-frame shared-storage ring.
class GFXMetalVertexBuffer : public GFXVertexBuffer
{
public:
   GFXMetalVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                        U32 vertexSize, GFXBufferType bufferType, void* data);

   void lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr) override;
   void unlock() override;
   void prepare() override;

   void zombify() override {}
   void resurrect() override {}

private:
   Vector<U8> mShadow;
};

/// Index buffer, 16-bit indices. Same system-memory stand-in as the
/// vertex buffer.
class GFXMetalPrimitiveBuffer : public GFXPrimitiveBuffer
{
public:
   GFXMetalPrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount,
                           GFXBufferType bufferType, void* data);

   void lock(U32 indexStart, U32 indexEnd, void** indexPtr) override;
   void unlock() override;
   void prepare() override;

   void zombify() override {}
   void resurrect() override {}

private:
   Vector<U16> mShadow;
   bool mLocked;
};

#endif // _GFXMETALBUFFER_H_
