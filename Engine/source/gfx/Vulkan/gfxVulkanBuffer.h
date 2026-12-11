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

#ifndef _GFXVULKANBUFFER_H_
#define _GFXVULKANBUFFER_H_

#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/gfxVertexBuffer.h"
#include "gfx/gfxPrimitiveBuffer.h"

/// Storage shared by vertex and index buffers.
///
/// - Static and immutable: a device-local buffer. A lock hands out transient
///   staging memory; unlock copies it into place on the GPU.
/// - Dynamic: a CPU copy of the whole buffer. Each lock/unlock marks it dirty,
///   and the next draw that uses it copies it into this frame's transient
///   memory, so draws before and after a lock in one frame each see their
///   own contents.
/// - Volatile: every lock takes fresh transient memory for this frame.
class GFXVulkanBufferStorage
{
public:
   GFXVulkanBufferStorage();
   ~GFXVulkanBufferStorage();

   void init(GFXBufferType type, U32 size, VkBufferUsageFlags usage);

   /// Returns a pointer to write bytes [start, end) through.
   void* lock(U32 start, U32 end);
   void unlock();

   /// Gives the static buffer back (when the device is going away).
   void release();

   /// The static buffer's device address (needs VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT at init), or 0.
   U64 getDeviceAddress() const;

   /// The buffer and offset a draw binds, valid for the current frame.
   /// Records that the frame uses it.
   bool getBinding(VkBuffer& outBuffer, VkDeviceSize& outOffset);

private:
   GFXBufferType mType;
   U32 mSize;
   VkBufferUsageFlags mUsage;

   /// Static/immutable storage.
   VkBuffer mBuffer;
   VmaAllocation mAllocation;
   U64 mLastUsedFrame;

   /// Dynamic: the CPU copy and the frame copy made from it.
   U8* mShadow;
   bool mShadowDirty;

   /// Volatile and dynamic: the current frame copy.
   GFXVulkanBufferAlloc mFrameAlloc;
   U64 mFrameAllocFrame;
   U32 mFrameAllocSize; ///< Bytes written into mFrameAlloc (volatile)

   /// Static lock in progress.
   GFXVulkanBufferAlloc mStaging;
   U32 mLockStart;
   U32 mLockEnd;
   bool mLocked;
};

class GFXVulkanVertexBuffer : public GFXVertexBuffer
{
public:
   GFXVulkanVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                         U32 vertexSize, GFXBufferType bufferType, VkBufferUsageFlags extraUsage = 0);

   U64 getDeviceAddress() const override { return mAddress; }

   void lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr) override;
   void unlock() override;
   void prepare() override {}
   void zombify() override { mStorage.release(); }   // the device is going away
   void resurrect() override {}

   bool getBinding(VkBuffer& outBuffer, VkDeviceSize& outOffset) { return mStorage.getBinding(outBuffer, outOffset); }

private:
   GFXVulkanBufferStorage mStorage;
   U64 mAddress;
};

class GFXVulkanPrimitiveBuffer : public GFXPrimitiveBuffer
{
public:
   GFXVulkanPrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount, GFXBufferType bufferType);

   void lock(U32 indexStart, U32 indexEnd, void** indexPtr) override;
   void unlock() override;
   void prepare() override {}
   void zombify() override { mStorage.release(); }   // the device is going away
   void resurrect() override {}

   bool getBinding(VkBuffer& outBuffer, VkDeviceSize& outOffset) { return mStorage.getBinding(outBuffer, outOffset); }

private:
   GFXVulkanBufferStorage mStorage;
};

#endif // _GFXVULKANBUFFER_H_
