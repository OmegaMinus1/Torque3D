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
#include "gfx/Vulkan/gfxVulkanDevice.h"

/// Device-local, filled once through staging memory.
class GFXVulkanStorageBuffer : public GFXStorageBuffer
{
public:
   GFXVulkanStorageBuffer() : mBuffer(VK_NULL_HANDLE), mAllocation(VK_NULL_HANDLE), mAddress(0), mSize(0) {}

   ~GFXVulkanStorageBuffer()
   {
      if (mBuffer && GFX)
         VKDEVICE->deferDestroyBuffer(mBuffer, mAllocation);
   }

   U64 getAddress() const override { return mAddress; }
   U32 getSize() const override { return mSize; }
   const String describeSelf() const override { return String::ToString("storage buffer, %u bytes", mSize); }

   VkBuffer mBuffer;
   VmaAllocation mAllocation;
   U64 mAddress;
   U32 mSize;
};

static VkDeviceAddress storageAddress(VkDevice device, VkBuffer buffer)
{
   VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
   info.buffer = buffer;
   return vkGetBufferDeviceAddress(device, &info);
}

GFXStorageBuffer* GFXVulkanDevice::createStorageBuffer(const void* data, U32 size)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !size)
      return NULL;

   VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
   info.size = size;
   info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                // positions a compute shader writes, for acceleration structure builds
                (mRayTracingCaps.accelerationStructures ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0);
   info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

   GFXVulkanStorageBuffer* buffer = new GFXVulkanStorageBuffer();
   if (!VK_CHECK(vmaCreateBuffer(mAllocator, &info, &allocInfo, &buffer->mBuffer, &buffer->mAllocation, NULL)))
   {
      buffer->mBuffer = VK_NULL_HANDLE;
      delete buffer;
      return NULL;
   }
   buffer->mSize = size;
   buffer->mAddress = storageAddress(mDevice, buffer->mBuffer);
   if (!data)
      return buffer;

   // The upload command buffer is submitted ahead of the frame's main one,
   // and ends with a barrier that makes its copies visible to all of it.
   flushUploadsIfNeeded();
   GFXVulkanBufferAlloc staging = allocTransient(size, 16);
   dMemcpy(staging.ptr, data, size);
   VkBufferCopy region;
   region.srcOffset = staging.offset;
   region.dstOffset = 0;
   region.size = size;
   vkCmdCopyBuffer(getUploadCommandBuffer(), staging.buffer, buffer->mBuffer, 1, &region);
   return buffer;
}

U64 GFXVulkanDevice::allocFrameStorage(const void* data, U32 size)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !size)
      return 0;
   GFXVulkanBufferAlloc alloc = allocTransient(size, 16);
   if (!alloc.ptr)
      return 0;
   if (data)
      dMemcpy(alloc.ptr, data, size);
   return storageAddress(mDevice, alloc.buffer) + alloc.offset;
}

void GFXVulkanDevice::storageBufferBarrier()
{
   VkMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
   barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
   barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
   barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
   // (acceleration structure builds read their vertices as shader reads; draws
   // read the vertex buffers compute skinning wrote as vertex attributes)
   // (compute passes that write what the one before wrote: storage writes)
   barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT |
                           VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.memoryBarrierCount = 1;
   dep.pMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(getInlineTransferCommandBuffer(), &dep);
}

void GFXVulkanDevice::storageBufferWriteBarrier()
{
   // Everything submitted before, this frame's and earlier frames', is in the
   // first scope: its reads finish before the writes start.
   VkMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
   barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
   barrier.srcAccessMask = 0;
   barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
   barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.memoryBarrierCount = 1;
   dep.pMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(getInlineTransferCommandBuffer(), &dep);
}
