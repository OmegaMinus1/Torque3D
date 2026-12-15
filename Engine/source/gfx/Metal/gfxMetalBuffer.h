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
#include "gfx/gfxAccelStructure.h"

struct GFXMetalBufferNative;

/// The memory behind a vertex or index buffer, by buffer type (as the Vulkan
/// device's GFXVulkanBufferStorage):
/// - volatile: fresh frame memory every lock;
/// - dynamic: a CPU copy, copied into frame memory the first time a frame
///   draws from it after a change;
/// - static and immutable: a GPU buffer written in place, or replaced by a
///   copy when a frame still to finish on the GPU reads it.
/// Every buffer is shared storage: the Apple silicon GPU reads memory the
/// CPU writes.
class GFXMetalBufferStorage
{
public:
   GFXMetalBufferStorage();
   ~GFXMetalBufferStorage();

   void init(GFXBufferType type, U32 size, const void* data);
   void* lock(U32 start, U32 end);
   void unlock();

   /// The MTLBuffer (id<MTLBuffer>, bridged) and offset to draw from this
   /// frame; false if there is nothing to draw from.
   bool getBinding(void*& outBuffer, U32& outOffset);
   /// A static buffer's GPU address, for shaders that reach it by address;
   /// it is made resident from then on. 0 for other kinds.
   U64 getAddress();

private:
   GFXMetalBufferNative* mNative;
   GFXBufferType mType;
   U32 mSize;
   U8* mShadow;          ///< Dynamic buffers' CPU copy.
   bool mShadowDirty;
   bool mLocked;
   U64 mFrame;           ///< The frame mNative's frame memory belongs to.
   U64 mLastUsedFrame;   ///< Static: the last frame that drew from it.
   bool mResident;       ///< In the device's residency set.
};

class GFXMetalVertexBuffer : public GFXVertexBuffer
{
public:
   GFXMetalVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                        U32 vertexSize, GFXBufferType bufferType, void* data);

   void lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr) override;
   void unlock() override;
   void prepare() override {}
   void zombify() override {}
   void resurrect() override {}

   GFXMetalBufferStorage& getStorage() { return mStorage; }

   /// For allocComputeVertexBuffer's buffers: their address.
   U64 getDeviceAddress() const override { return mCompute ? mStorage.getAddress() : 0; }
   void setCompute() { mCompute = true; }

private:
   mutable GFXMetalBufferStorage mStorage;
   bool mCompute = false;
};

/// A buffer shaders reach by address (GFXDevice::createStorageBuffer).
class GFXMetalStorageBuffer : public GFXStorageBuffer
{
public:
   GFXMetalStorageBuffer(const void* data, U32 size);
   ~GFXMetalStorageBuffer();

   U64 getAddress() const override { return mAddress; }
   U32 getSize() const override { return mSize; }
   const String describeSelf() const override;

private:
   GFXMetalBufferNative* mNative;
   U32 mSize;
   U64 mAddress;
};

/// Index buffer, 16-bit indices.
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

   GFXMetalBufferStorage& getStorage() { return mStorage; }

private:
   GFXMetalBufferStorage mStorage;
};

#endif // _GFXMETALBUFFER_H_
