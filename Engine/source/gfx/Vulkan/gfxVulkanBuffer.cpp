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
#include "gfx/Vulkan/gfxVulkanBuffer.h"
#include "gfx/Vulkan/gfxVulkanDevice.h"

GFXVulkanBufferStorage::GFXVulkanBufferStorage()
   : mType(GFXBufferTypeStatic),
     mSize(0),
     mUsage(0),
     mBuffer(VK_NULL_HANDLE),
     mAllocation(VK_NULL_HANDLE),
     mLastUsedFrame(0),
     mShadow(NULL),
     mShadowDirty(false),
     mFrameAllocFrame(0),
     mFrameAllocSize(0),
     mLockStart(0),
     mLockEnd(0),
     mLocked(false)
{
}

GFXVulkanBufferStorage::~GFXVulkanBufferStorage()
{
   release();
   delete[] mShadow;
}

void GFXVulkanBufferStorage::release()
{
   if (mBuffer && GFX)
      VKDEVICE->deferDestroyBuffer(mBuffer, mAllocation);
   mBuffer = VK_NULL_HANDLE;
   mAllocation = VK_NULL_HANDLE;
}

void GFXVulkanBufferStorage::init(GFXBufferType type, U32 size, VkBufferUsageFlags usage)
{
   mType = type;
   mSize = size;
   mUsage = usage;

   if (type == GFXBufferTypeStatic || type == GFXBufferTypeImmutable)
   {
      VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
      info.size = getMax(size, 4U);
      info.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

      VmaAllocationCreateInfo allocInfo = {};
      allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

      VK_CHECK(vmaCreateBuffer(VKDEVICE->getAllocator(), &info, &allocInfo, &mBuffer, &mAllocation, NULL));
   }
   else if (type == GFXBufferTypeDynamic)
   {
      mShadow = new U8[getMax(size, 4U)];
      dMemset(mShadow, 0, size);
      mShadowDirty = true;
   }
}

void* GFXVulkanBufferStorage::lock(U32 start, U32 end)
{
   AssertFatal(!mLocked, "GFXVulkanBufferStorage::lock - already locked");
   mLocked = true;
   mLockStart = start;
   mLockEnd = end;

   switch (mType)
   {
   case GFXBufferTypeVolatile:
      // Fresh memory every lock, sized for the range asked for.
      mFrameAlloc = VKDEVICE->allocTransient(end, 16);
      mFrameAllocFrame = VKDEVICE->getFrameNumber();
      mFrameAllocSize = end;
      return mFrameAlloc.ptr + start;

   case GFXBufferTypeDynamic:
      return mShadow + start;

   default:
      VKDEVICE->flushUploadsIfNeeded();
      mStaging = VKDEVICE->allocTransient(getMax(end - start, 4U), 16);
      return mStaging.ptr;
   }
}

void GFXVulkanBufferStorage::unlock()
{
   AssertFatal(mLocked, "GFXVulkanBufferStorage::unlock - not locked");
   mLocked = false;

   if (mType == GFXBufferTypeDynamic)
   {
      mShadowDirty = true;
      return;
   }
   if (mType == GFXBufferTypeVolatile || mLockEnd <= mLockStart)
      return;

   // Static: copy the staged range into the device buffer. If this frame
   // already drew from the buffer, the copy has to go in the frame's own
   // command buffer, after those draws.
   GFXVulkanDevice* device = VKDEVICE;
   const bool usedThisFrame = mLastUsedFrame == device->getFrameNumber() && device->isRecording();
   VkCommandBuffer cmd = usedThisFrame ? device->getInlineTransferCommandBuffer() : device->getUploadCommandBuffer();

   if (usedThisFrame)
   {
      VkMemoryBarrier2 before = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
      before.srcStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
      before.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      before.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
      dep.memoryBarrierCount = 1;
      dep.pMemoryBarriers = &before;
      vkCmdPipelineBarrier2(cmd, &dep);
   }

   VkBufferCopy region;
   region.srcOffset = mStaging.offset;
   region.dstOffset = mLockStart;
   region.size = mLockEnd - mLockStart;
   vkCmdCopyBuffer(cmd, mStaging.buffer, mBuffer, 1, &region);

   if (usedThisFrame)
   {
      VkMemoryBarrier2 after = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
      after.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      after.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      after.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
      after.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
      VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
      dep.memoryBarrierCount = 1;
      dep.pMemoryBarriers = &after;
      vkCmdPipelineBarrier2(cmd, &dep);
   }
   mStaging = GFXVulkanBufferAlloc();
}

U64 GFXVulkanBufferStorage::getDeviceAddress() const
{
   if (!mBuffer || !(mUsage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT))
      return 0;
   VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
   info.buffer = mBuffer;
   return vkGetBufferDeviceAddress(VKDEVICE->getDevice(), &info);
}

bool GFXVulkanBufferStorage::getBinding(VkBuffer& outBuffer, VkDeviceSize& outOffset)
{
   GFXVulkanDevice* device = VKDEVICE;
   const U64 frame = device->getFrameNumber();

   switch (mType)
   {
   case GFXBufferTypeVolatile:
      if (!mFrameAlloc.buffer)
         return false;
      if (mFrameAllocFrame != frame)
      {
         // Written before a mid-frame submit (flushAndWait for a readback,
         // another window's present): D3D11 keeps the contents until the
         // next lock. The old ring is reset only when its frame slot comes
         // round again, so the bytes are still there one frame on; copy
         // them into this frame's ring.
         if (frame - mFrameAllocFrame >= GFXVulkanDevice::FramesInFlight)
            return false;
         GFXVulkanBufferAlloc fresh = device->allocTransient(getMax(mFrameAllocSize, 4U), 16);
         dMemcpy(fresh.ptr, mFrameAlloc.ptr, mFrameAllocSize);
         mFrameAlloc = fresh;
         mFrameAllocFrame = frame;
      }
      outBuffer = mFrameAlloc.buffer;
      outOffset = mFrameAlloc.offset;
      return true;

   case GFXBufferTypeDynamic:
      if (mShadowDirty || !mFrameAlloc.buffer || mFrameAllocFrame != frame)
      {
         mFrameAlloc = device->allocTransient(getMax(mSize, 4U), 16);
         mFrameAllocFrame = frame;
         dMemcpy(mFrameAlloc.ptr, mShadow, mSize);
         mShadowDirty = false;
      }
      outBuffer = mFrameAlloc.buffer;
      outOffset = mFrameAlloc.offset;
      return true;

   default:
      if (!mBuffer)
         return false;
      mLastUsedFrame = frame;
      outBuffer = mBuffer;
      outOffset = 0;
      return true;
   }
}

//-----------------------------------------------------------------------------

GFXVulkanVertexBuffer::GFXVulkanVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                                             U32 vertexSize, GFXBufferType bufferType, VkBufferUsageFlags extraUsage)
   : GFXVertexBuffer(device, numVerts, vertexFormat, vertexSize, bufferType), mAddress(0)
{
   mStorage.init(bufferType, numVerts * vertexSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | extraUsage);
   if (extraUsage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)
      mAddress = mStorage.getDeviceAddress();
}

void GFXVulkanVertexBuffer::lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr)
{
   AssertFatal(mBufferType != GFXBufferTypeVolatile || vertexStart == 0,
               "GFXVulkanVertexBuffer::lock - cannot get a subrange of a volatile buffer");
   lockedVertexStart = vertexStart;
   lockedVertexEnd = vertexEnd;
   isLocked = true;
   *vertexPtr = mStorage.lock(vertexStart * mVertexSize, vertexEnd * mVertexSize);
}

void GFXVulkanVertexBuffer::unlock()
{
   mStorage.unlock();
   lockedVertexStart = lockedVertexEnd = 0;
   isLocked = false;
}

//-----------------------------------------------------------------------------

GFXVulkanPrimitiveBuffer::GFXVulkanPrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount,
                                                   GFXBufferType bufferType)
   : GFXPrimitiveBuffer(device, indexCount, primitiveCount, bufferType)
{
   mStorage.init(bufferType, indexCount * sizeof(U16), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
}

void GFXVulkanPrimitiveBuffer::lock(U32 indexStart, U32 indexEnd, void** indexPtr)
{
   *indexPtr = mStorage.lock(indexStart * sizeof(U16), indexEnd * sizeof(U16));
}

void GFXVulkanPrimitiveBuffer::unlock()
{
   mStorage.unlock();
}
