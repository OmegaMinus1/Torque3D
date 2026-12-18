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
#include "gfx/Vulkan/gfxVulkanAccelStructure.h"
#include "gfx/Vulkan/gfxVulkanUtils.h"
#include "console/console.h"
#include <chrono>
#include <algorithm>

static const U32 kCompactionQueries = 1024;
static const U32 kTimestampQueries = 64; ///< Per frame slot: 32 timed builds.
static const VkDeviceSize kMinScratch = 4 * 1024 * 1024;

static F32 msSince(std::chrono::steady_clock::time_point start)
{
   return std::chrono::duration<F32, std::milli>(std::chrono::steady_clock::now() - start).count();
}

static VkDeviceAddress bufferAddress(VkBuffer buffer)
{
   VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
   info.buffer = buffer;
   return vkGetBufferDeviceAddress(VKDEVICE->getDevice(), &info);
}

/// Earlier builds and copies finish before @a dstStage reads their results.
static void accelBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
   VkMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
   barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
   barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
   barrier.dstStageMask = dstStage;
   barrier.dstAccessMask = dstAccess;
   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.memoryBarrierCount = 1;
   dep.pMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(cmd, &dep);
}

/// Host-visible buffer for build inputs (geometry, instance records).
static bool createInputBuffer(VkDeviceSize size, VkBuffer& buffer, VmaAllocation& allocation, void*& ptr)
{
   VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
   info.size = size;
   info.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
   allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   VmaAllocationInfo result;
   if (!VK_CHECK(vmaCreateBuffer(VKDEVICE->getAllocator(), &info, &allocInfo, &buffer, &allocation, &result)))
   {
      buffer = VK_NULL_HANDLE;
      allocation = VK_NULL_HANDLE;
      return false;
   }
   ptr = result.pMappedData;
   return true;
}

//-----------------------------------------------------------------------------
// GFXVulkanAccelStructure
//-----------------------------------------------------------------------------

GFXVulkanAccelStructure::GFXVulkanAccelStructure(Level level)
   : mLevel(level),
     mPrimitiveCount(0),
     mTopCurrent(-1)
{
}

GFXVulkanAccelStructure::~GFXVulkanAccelStructure()
{
   if (!GFX)
      return;
   GFXVulkanDevice* device = VKDEVICE;
   if (mLevel == Bottom)
   {
      device->onAccelMemory(true, -(S64)mBottom.size, -1);
      releaseStorage(mBottom);
      if (mKept.buffer)
         device->deferDestroyBuffer(mKept.buffer, mKept.allocation);
      return;
   }

   VmaAllocator allocator = device->getAllocator();
   for (U32 i = 0; i < GFXVulkanDevice::FramesInFlight; i++)
   {
      TopSlot& slot = mTop[i];
      device->onAccelMemory(false, -(S64)slot.storage.size, 0);
      releaseStorage(slot.storage);
      if (slot.instances)
      {
         VkBuffer buffer = slot.instances;
         VmaAllocation allocation = slot.instanceAllocation;
         device->deferDestroy([allocator, buffer, allocation]() { vmaDestroyBuffer(allocator, buffer, allocation); });
      }
      slot = TopSlot();
   }
}

U64 GFXVulkanAccelStructure::getMemorySize() const
{
   if (mLevel == Bottom)
      return mBottom.size;
   U64 total = 0;
   for (U32 i = 0; i < GFXVulkanDevice::FramesInFlight; i++)
      total += mTop[i].storage.size;
   return total;
}

const String GFXVulkanAccelStructure::describeSelf() const
{
   return String::ToString("%s-level, %u %s, %llu bytes", mLevel == Bottom ? "bottom" : "top", mPrimitiveCount,
                           mLevel == Bottom ? "triangles" : "instances", (unsigned long long)getMemorySize());
}

VkAccelerationStructureKHR GFXVulkanAccelStructure::getHandle() const
{
   if (mLevel == Bottom)
      return mBottom.handle;
   return mTopCurrent >= 0 ? mTop[mTopCurrent].storage.handle : VK_NULL_HANDLE;
}

bool GFXVulkanAccelStructure::createStorage(VkAccelerationStructureTypeKHR type, VkDeviceSize size, Storage& out)
{
   out = Storage();
   GFXVulkanDevice* device = VKDEVICE;

   VkBufferCreateInfo bufferInfo = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
   bufferInfo.size = size;
   bufferInfo.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
   if (!VK_CHECK(vmaCreateBuffer(device->getAllocator(), &bufferInfo, &allocInfo, &out.buffer, &out.allocation, NULL)))
   {
      out = Storage();
      return false;
   }

   VkAccelerationStructureCreateInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
   info.buffer = out.buffer;
   info.size = size;
   info.type = type;
   if (!VK_CHECK(vkCreateAccelerationStructureKHR(device->getDevice(), &info, NULL, &out.handle)))
   {
      vmaDestroyBuffer(device->getAllocator(), out.buffer, out.allocation);
      out = Storage();
      return false;
   }

   VkAccelerationStructureDeviceAddressInfoKHR addressInfo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
   addressInfo.accelerationStructure = out.handle;
   out.address = vkGetAccelerationStructureDeviceAddressKHR(device->getDevice(), &addressInfo);
   out.size = size;
   return true;
}

void GFXVulkanAccelStructure::releaseStorage(Storage& storage)
{
   if (!storage.handle && !storage.buffer)
      return;
   GFXVulkanDevice* device = VKDEVICE;
   const Storage s = storage;
   device->deferDestroy([device, s]()
   {
      if (s.handle)
         vkDestroyAccelerationStructureKHR(device->getDevice(), s.handle, NULL);
      if (s.buffer)
         vmaDestroyBuffer(device->getAllocator(), s.buffer, s.allocation);
   });
   storage = Storage();
}

//-----------------------------------------------------------------------------
// Device: set-up and per frame
//-----------------------------------------------------------------------------

void GFXVulkanDevice::_createAccel()
{
   if (!mRayTracingCaps.accelerationStructures)
      return;

   // No compaction on RADV. Its compacted copies of bottom-level structures
   // are now and then corrupt (Mesa 26.2, RX 7600S): rays traversing them
   // read wild addresses and the device is lost, in about one RT-mode start
   // in eight. Proved by elimination: copies kept from use, no crash in 48
   // starts; with full barriers, padded and 256-aligned copies, and the
   // originals never freed, it still crashes. Uncompacted structures cost
   // about a third more memory (some 10 MB in the demo).
   VkPhysicalDeviceDriverProperties driver = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
   VkPhysicalDeviceProperties2 props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
   props.pNext = &driver;
   vkGetPhysicalDeviceProperties2(mPhysicalDevice, &props);
   const bool compaction = driver.driverID != VK_DRIVER_ID_MESA_RADV;

   VkQueryPoolCreateInfo info = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
   info.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
   info.queryCount = kCompactionQueries;
   if (!compaction)
      mCompactionQueries = VK_NULL_HANDLE;
   else if (VK_CHECK(vkCreateQueryPool(mDevice, &info, NULL, &mCompactionQueries)))
   {
      mCompactionFree.reserve(kCompactionQueries);
      for (S32 i = kCompactionQueries - 1; i >= 0; i--)
         mCompactionFree.push_back((U32)i);
   }
   else
      mCompactionQueries = VK_NULL_HANDLE;

   // Build timing, where the queue can time stamps.
   U32 familyCount = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(mPhysicalDevice, &familyCount, NULL);
   Vector<VkQueueFamilyProperties> families;
   families.setSize(familyCount);
   vkGetPhysicalDeviceQueueFamilyProperties(mPhysicalDevice, &familyCount, families.address());
   if (mQueueFamily < familyCount && families[mQueueFamily].timestampValidBits > 0)
   {
      mTimestampPeriod = mDeviceProperties.limits.timestampPeriod;
      VkQueryPoolCreateInfo tsInfo = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
      tsInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
      tsInfo.queryCount = kTimestampQueries;
      for (U32 i = 0; i < FramesInFlight; i++)
         if (!VK_CHECK(vkCreateQueryPool(mDevice, &tsInfo, NULL, &mFrames[i].timestamps)))
            mFrames[i].timestamps = VK_NULL_HANDLE;
      // The other slots reset theirs as their frames begin; this one has begun.
      if (mFrames[mFrameSlot].timestamps)
         vkCmdResetQueryPool(getCommandBuffer(), mFrames[mFrameSlot].timestamps, 0, kTimestampQueries);
   }

   // Shaders that declare a structure always have one bound.
   mEmptyTop = createTopAccel();
   buildTopAccel(mEmptyTop, NULL, 0);
}

void GFXVulkanDevice::_destroyAccel()
{
   for (U32 i = 0; i < MaxAccelUnits; i++)
      mAccelUnits[i] = NULL;
   mEmptyTop = NULL;
   mPendingCompactions.clear();

   for (U32 i = 0; i < FramesInFlight; i++)
   {
      FrameSlot& frame = mFrames[i];
      if (frame.scratch)
         vmaDestroyBuffer(mAllocator, frame.scratch, frame.scratchAllocation);
      if (frame.timestamps)
         vkDestroyQueryPool(mDevice, frame.timestamps, NULL);
      frame.scratch = VK_NULL_HANDLE;
      frame.scratchAllocation = VK_NULL_HANDLE;
      frame.scratchSize = frame.scratchUsed = 0;
      frame.timestamps = VK_NULL_HANDLE;
      frame.timestampsUsed = 0;
   }
   if (mCompactionQueries)
      vkDestroyQueryPool(mDevice, mCompactionQueries, NULL);
   mCompactionQueries = VK_NULL_HANDLE;
   mCompactionFree.clear();
}

void GFXVulkanDevice::_beginAccelFrame(FrameSlot& frame)
{
   if (!mRayTracingCaps.accelerationStructures)
      return;
   VkCommandBuffer cmd = frame.commandBuffer;

   // The previous frame's counters become the reported ones; GPU time comes
   // from this slot's last use, which has just completed.
   mAccelStats.bottomBuildsLastFrame = mAccelFrameStats.bottomBuildsLastFrame;
   mAccelStats.topInstancesLastFrame = mAccelFrameStats.topInstancesLastFrame;
   mAccelStats.buildCpuMsLastFrame = mAccelFrameStats.buildCpuMsLastFrame;
   mAccelFrameStats = AccelStats();

   if (frame.timestamps)
   {
      if (frame.timestampsUsed >= 2)
      {
         U64 ticks[kTimestampQueries];
         if (vkGetQueryPoolResults(mDevice, frame.timestamps, 0, frame.timestampsUsed, sizeof(ticks), ticks,
                                   sizeof(U64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
         {
            U64 total = 0;
            for (U32 i = 0; i + 1 < frame.timestampsUsed; i += 2)
               total += ticks[i + 1] - ticks[i];
            mAccelStats.buildGpuMsLastFrame = F32(F64(total) * mTimestampPeriod / 1.0e6);
         }
      }
      else
         mAccelStats.buildGpuMsLastFrame = 0.0f;
      vkCmdResetQueryPool(cmd, frame.timestamps, 0, kTimestampQueries);
      frame.timestampsUsed = 0;
   }

   frame.scratchUsed = 0;

   // Compact bottom-level structures whose builds have completed. Top-level
   // structures built from now on point at the compacted copies; the
   // originals go once this frame completes.
   bool copied = false;
   for (S32 i = 0; i < mPendingCompactions.size(); i++)
   {
      PendingCompaction& pending = mPendingCompactions[i];
      if (pending.frame > mCompletedFrame)
         continue;

      GFXVulkanAccelStructure* accel = static_cast<GFXVulkanAccelStructure*>(pending.accel.getPointer());
      U64 compacted = 0;
      const VkResult result = vkGetQueryPoolResults(mDevice, mCompactionQueries, pending.query, 1, sizeof(compacted),
                                                    &compacted, sizeof(U64), VK_QUERY_RESULT_64_BIT);
      mCompactionFree.push_back(pending.query);

      // Nothing to gain if the structure is the last reference (it's going).
      if (result == VK_SUCCESS && compacted > 0 && compacted < accel->mBottom.size && accel->getRefCount() > 1)
      {
         GFXVulkanAccelStructure::Storage smaller;
         if (GFXVulkanAccelStructure::createStorage(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, compacted, smaller))
         {
            VkCopyAccelerationStructureInfoKHR copy = { VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR };
            copy.src = accel->mBottom.handle;
            copy.dst = smaller.handle;
            copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
            vkCmdCopyAccelerationStructureKHR(cmd, &copy);
            copied = true;

            const S64 saved = (S64)accel->mBottom.size - (S64)compacted;
            mAccelStats.compactionSaved += saved;
            onAccelMemory(true, -saved, 0);
            GFXVulkanAccelStructure::releaseStorage(accel->mBottom);
            accel->mBottom = smaller;
            accel->mVersion++;
         }
      }
      mPendingCompactions.erase(i);
      i--;
   }
   if (copied)
      accelBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                   VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
}

VkDeviceAddress GFXVulkanDevice::_allocScratch(VkDeviceSize size)
{
   getCommandBuffer();
   FrameSlot& frame = mFrames[mFrameSlot];
   const VkDeviceSize align = std::max<VkDeviceSize>(256, mScratchAlignment);
   // The device address must be aligned, not just the offset.
   VkDeviceSize offset = frame.scratch ? (frame.scratchAddress + frame.scratchUsed + align - 1) / align * align - frame.scratchAddress : 0;

   if (!frame.scratch || offset + size > frame.scratchSize)
   {
      // Builds already recorded keep using the old buffer until this frame
      // completes; later ones start on the new one.
      if (frame.scratch)
         deferDestroyBuffer(frame.scratch, frame.scratchAllocation);
      mAccelStats.scratchBytes -= frame.scratchSize;

      frame.scratchSize = getMax(kMinScratch, getNextPow2((U32)std::min<VkDeviceSize>(size + align, 0x80000000ULL)));
      VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
      info.size = frame.scratchSize;
      info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
      VmaAllocationCreateInfo allocInfo = {};
      allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
      if (!VK_CHECK(vmaCreateBuffer(mAllocator, &info, &allocInfo, &frame.scratch, &frame.scratchAllocation, NULL)))
      {
         frame.scratch = VK_NULL_HANDLE;
         frame.scratchSize = 0;
         return 0;
      }
      frame.scratchAddress = bufferAddress(frame.scratch);
      mAccelStats.scratchBytes += frame.scratchSize;
      offset = (align - frame.scratchAddress % align) % align;
   }

   frame.scratchUsed = offset + size;
   return frame.scratchAddress + offset;
}

void GFXVulkanDevice::_accelTimestamp(VkCommandBuffer cmd)
{
   FrameSlot& frame = mFrames[mFrameSlot];
   if (frame.timestamps && frame.timestampsUsed < kTimestampQueries)
      vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, frame.timestamps,
                           frame.timestampsUsed++);
}

void GFXVulkanDevice::onAccelMemory(bool bottom, S64 bytesDelta, S32 countDelta)
{
   if (bottom)
   {
      mAccelStats.bottomBytes = (U64)std::max<S64>(0, (S64)mAccelStats.bottomBytes + bytesDelta);
      mAccelStats.bottomCount = (U32)std::max<S32>(0, (S32)mAccelStats.bottomCount + countDelta);
   }
   else
      mAccelStats.topBytes = (U64)std::max<S64>(0, (S64)mAccelStats.topBytes + bytesDelta);
}

//-----------------------------------------------------------------------------
// Device: builds and binding
//-----------------------------------------------------------------------------

/// A bottom-level build's inputs: positions and indices copied into one
/// host-visible buffer, and the geometry records that point into it.
struct BottomInput
{
   VkBuffer buffer = VK_NULL_HANDLE;
   VmaAllocation allocation = VK_NULL_HANDLE;
   Vector<VkAccelerationStructureGeometryKHR> geoms;
   Vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
   Vector<U32> maxPrims;
   /// Curves' data, which their geometry records chain (one a geometry).
   Vector<VkAccelerationStructureGeometryLinearSweptSpheresDataNV> curves;
   U32 triangles = 0; ///< Primitives: triangles and curve segments.
};

/// @a keep: the build of an updatable structure, whose indices and radii go
/// in a buffer of their own that it keeps. @a kept: an update of one, which
/// sends only positions and points at the indices and radii it kept.
static bool prepareBottomInput(const GFXAccelGeometryDesc* geometries, U32 count, BottomInput& out,
                               GFXVulkanAccelStructure::KeptInput* keep = NULL, const GFXVulkanAccelStructure* kept = NULL)
{
   if (kept && (kept->mKept.indices.size() != count || !kept->mKept.buffer))
      kept = NULL;
   // Positions (tightly packed), radii and indices of every geometry in one
   // buffer; or radii and indices in a second (keep), or none (kept).
   VkDeviceSize total = 0, staticTotal = 0;
   VkDeviceSize& fixedTotal = keep ? staticTotal : total;
   Vector<VkDeviceSize> positionOffsets, radiusOffsets, indexOffsets;
   for (U32 i = 0; i < count; i++)
   {
      positionOffsets.push_back(total);
      if (!geometries[i].positionAddress)
         total += (VkDeviceSize)geometries[i].vertexCount * sizeof(Point3F);
      total = (total + 15) & ~VkDeviceSize(15);
      if (kept)
      {
         radiusOffsets.push_back(0);
         indexOffsets.push_back(0);
         continue;
      }
      radiusOffsets.push_back(fixedTotal);
      if (geometries[i].type == GFXAccelGeometryDesc::Curves)
         fixedTotal += (VkDeviceSize)geometries[i].vertexCount * sizeof(F32);
      fixedTotal = (fixedTotal + 15) & ~VkDeviceSize(15);
      indexOffsets.push_back(fixedTotal);
      fixedTotal += (VkDeviceSize)geometries[i].indexCount * sizeof(U32);
      fixedTotal = (fixedTotal + 15) & ~VkDeviceSize(15);
   }
   // (Positions all on the GPU still want a buffer: keep it simple.)
   total = std::max<VkDeviceSize>(total, 16);

   void* mapped = NULL;
   if (!createInputBuffer(total, out.buffer, out.allocation, mapped))
      return false;
   const VkDeviceAddress inputAddress = bufferAddress(out.buffer);
   // Where radii and indices are written, and the address they are read at.
   U8* fixedMapped = (U8*)mapped;
   VkDeviceAddress fixedAddress = inputAddress;
   if (keep)
   {
      void* staticMapped = NULL;
      if (!createInputBuffer(std::max<VkDeviceSize>(staticTotal, 16), keep->buffer, keep->allocation, staticMapped))
      {
         vmaDestroyBuffer(VKDEVICE->getAllocator(), out.buffer, out.allocation);
         out.buffer = VK_NULL_HANDLE;
         return false;
      }
      fixedMapped = (U8*)staticMapped;
      fixedAddress = bufferAddress(keep->buffer);
      keep->indices.setSize(count);
      keep->radii.setSize(count);
      for (U32 i = 0; i < count; i++)
      {
         keep->indices[i] = fixedAddress + indexOffsets[i];
         keep->radii[i] = fixedAddress + radiusOffsets[i];
      }
   }
   auto indexAddress = [&](U32 i) { return kept ? kept->mKept.indices[i] : fixedAddress + indexOffsets[i]; };
   auto radiusAddress = [&](U32 i) { return kept ? kept->mKept.radii[i] : fixedAddress + radiusOffsets[i]; };
   // Geometry records point at these: no reallocation past here.
   out.curves.reserve(count);

   for (U32 i = 0; i < count; i++)
   {
      const GFXAccelGeometryDesc& desc = geometries[i];
      const bool curves = desc.type == GFXAccelGeometryDesc::Curves;
      if (curves && (!VKDEVICE->getRayTracingCaps().curves || !desc.radii))
         continue;
      const U32 prims = curves ? desc.indexCount : desc.indexCount / 3;
      if (!prims || !desc.vertexCount || (!desc.positions && !desc.positionAddress) || !desc.indices)
         continue;

      U8* dst = (U8*)mapped;
      if (!desc.positionAddress)
      {
         const U8* src = (const U8*)desc.positions;
         if (desc.positionStride == sizeof(Point3F))
            dMemcpy(dst + positionOffsets[i], src, (dsize_t)desc.vertexCount * sizeof(Point3F));
         else
            for (U32 v = 0; v < desc.vertexCount; v++)
               dMemcpy(dst + positionOffsets[i] + v * sizeof(Point3F), src + (dsize_t)v * desc.positionStride, sizeof(Point3F));
      }
      if (!kept)
         dMemcpy(fixedMapped + indexOffsets[i], desc.indices, (dsize_t)prims * (curves ? 1 : 3) * sizeof(U32));

      if (curves)
      {
         if (!kept)
            dMemcpy(fixedMapped + radiusOffsets[i], desc.radii, (dsize_t)desc.vertexCount * sizeof(F32));
         VkAccelerationStructureGeometryLinearSweptSpheresDataNV lss = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_LINEAR_SWEPT_SPHERES_DATA_NV };
         lss.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
         lss.vertexData.deviceAddress = desc.positionAddress ? desc.positionAddress : inputAddress + positionOffsets[i];
         lss.vertexStride = desc.positionAddress ? desc.positionStride : sizeof(Point3F);
         lss.radiusFormat = VK_FORMAT_R32_SFLOAT;
         lss.radiusData.deviceAddress = radiusAddress(i);
         lss.radiusStride = sizeof(F32);
         lss.indexType = VK_INDEX_TYPE_UINT32;
         lss.indexData.deviceAddress = indexAddress(i);
         lss.indexStride = sizeof(U32);
         // Each index a segment's first point, the next point its second;
         // a strand's inner joints are capped once, between its segments.
         lss.indexingMode = VK_RAY_TRACING_LSS_INDEXING_MODE_SUCCESSIVE_NV;
         lss.endCapsMode = VK_RAY_TRACING_LSS_PRIMITIVE_END_CAPS_MODE_CHAINED_NV;
         out.curves.push_back(lss);

         VkAccelerationStructureGeometryKHR geom = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
         geom.pNext = &out.curves.last();
         geom.geometryType = VK_GEOMETRY_TYPE_LINEAR_SWEPT_SPHERES_NV;
         geom.flags = desc.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
         out.geoms.push_back(geom);

         VkAccelerationStructureBuildRangeInfoKHR range = {};
         range.primitiveCount = prims;
         out.ranges.push_back(range);
         out.maxPrims.push_back(prims);
         out.triangles += prims;
         continue;
      }

      VkAccelerationStructureGeometryKHR geom = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
      geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
      geom.flags = desc.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
      VkAccelerationStructureGeometryTrianglesDataKHR& tri = geom.geometry.triangles;
      tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
      tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
      // positions written on the GPU are read where they lie
      tri.vertexData.deviceAddress = desc.positionAddress ? desc.positionAddress : inputAddress + positionOffsets[i];
      tri.vertexStride = desc.positionAddress ? desc.positionStride : sizeof(Point3F);
      tri.maxVertex = desc.vertexCount - 1;
      tri.indexType = VK_INDEX_TYPE_UINT32;
      tri.indexData.deviceAddress = indexAddress(i);
      out.geoms.push_back(geom);

      VkAccelerationStructureBuildRangeInfoKHR range = {};
      range.primitiveCount = prims;
      out.ranges.push_back(range);
      out.maxPrims.push_back(prims);
      out.triangles += prims;
   }
   vmaFlushAllocation(VKDEVICE->getAllocator(), out.allocation, 0, VK_WHOLE_SIZE);
   if (keep)
      vmaFlushAllocation(VKDEVICE->getAllocator(), keep->allocation, 0, VK_WHOLE_SIZE);
   if (out.geoms.empty())
   {
      vmaDestroyBuffer(VKDEVICE->getAllocator(), out.buffer, out.allocation);
      out.buffer = VK_NULL_HANDLE;
      if (keep && keep->buffer)
      {
         vmaDestroyBuffer(VKDEVICE->getAllocator(), keep->buffer, keep->allocation);
         *keep = GFXVulkanAccelStructure::KeptInput();
      }
      return false;
   }
   return true;
}

GFXAccelStructure* GFXVulkanDevice::createBottomAccel(const GFXAccelGeometryDesc* geometries, U32 count,
                                                      bool allowCompaction, bool allowUpdate)
{
   if (!mRayTracingCaps.accelerationStructures || !geometries || !count)
      return NULL;
   const auto started = std::chrono::steady_clock::now();

   BottomInput input;
   GFXVulkanAccelStructure::KeptInput kept;
   if (!prepareBottomInput(geometries, count, input, allowUpdate ? &kept : NULL))
      return NULL;

   allowCompaction = !allowUpdate && allowCompaction && mCompactionQueries && !mCompactionFree.empty();
   VkAccelerationStructureBuildGeometryInfoKHR build = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
   build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
   build.flags = allowUpdate ? (VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR |
                                VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR)
                             : (VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                                (allowCompaction ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR : 0));
   build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
   build.geometryCount = input.geoms.size();
   build.pGeometries = input.geoms.address();

   VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
   vkGetAccelerationStructureBuildSizesKHR(mDevice, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build,
                                           input.maxPrims.address(), &sizes);

   GFXVulkanAccelStructure* accel = new GFXVulkanAccelStructure(GFXAccelStructure::Bottom);
   if (!GFXVulkanAccelStructure::createStorage(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                                               sizes.accelerationStructureSize, accel->mBottom))
   {
      vmaDestroyBuffer(mAllocator, input.buffer, input.allocation);
      if (kept.buffer)
         vmaDestroyBuffer(mAllocator, kept.buffer, kept.allocation);
      delete accel;
      return NULL;
   }
   accel->mKept = kept;
   accel->mPrimitiveCount = input.triangles;
   accel->mAllowUpdate = allowUpdate;
   accel->mUpdateScratch = sizes.updateScratchSize;
   accel->mBuildScratch = sizes.buildScratchSize;
   onAccelMemory(true, (S64)accel->mBottom.size, 1);

   build.dstAccelerationStructure = accel->mBottom.handle;
   build.scratchData.deviceAddress = _allocScratch(sizes.buildScratchSize);

   VkCommandBuffer cmd = getCommandBuffer();
   endRendering();
   const VkAccelerationStructureBuildRangeInfoKHR* rangePtr = input.ranges.address();
   _accelTimestamp(cmd);
   vkCmdBuildAccelerationStructuresKHR(cmd, 1, &build, &rangePtr);
   _accelTimestamp(cmd);

   if (allowCompaction)
   {
      const U32 query = mCompactionFree.last();
      mCompactionFree.pop_back();
      accelBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                   VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
      vkCmdResetQueryPool(cmd, mCompactionQueries, query, 1);
      vkCmdWriteAccelerationStructuresPropertiesKHR(cmd, 1, &accel->mBottom.handle,
                                                    VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
                                                    mCompactionQueries, query);
      PendingCompaction pending;
      pending.accel = accel;
      pending.frame = mFrameNumber;
      pending.query = query;
      mPendingCompactions.push_back(pending);
   }

   deferDestroyBuffer(input.buffer, input.allocation);

   mAccelFrameStats.bottomBuildsLastFrame++;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
   return accel;
}

void GFXVulkanDevice::_accelUpdateBarrier(VkCommandBuffer cmd)
{
   if (mAccelUpdateBarrierFrame == mFrameNumber)
      return;
   mAccelUpdateBarrierFrame = mFrameNumber;
   // Rays of earlier submissions read the structures an update rewrites.
   VkMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
   barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
   barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT;
   barrier.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
   barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.memoryBarrierCount = 1;
   dep.pMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(cmd, &dep);
}

bool GFXVulkanDevice::updateBottomAccel(GFXAccelStructure* bottom, const GFXAccelGeometryDesc* geometries, U32 count,
                                        bool rebuild)
{
   GFXVulkanAccelStructure* accel = static_cast<GFXVulkanAccelStructure*>(bottom);
   if (!mRayTracingCaps.accelerationStructures || !accel || accel->getLevel() != GFXAccelStructure::Bottom ||
       !accel->mAllowUpdate || !geometries || !count)
      return false;
   const auto started = std::chrono::steady_clock::now();

   BottomInput input;
   if (!prepareBottomInput(geometries, count, input, NULL, accel))
      return false;
   if (input.triangles != accel->mPrimitiveCount)
   {
      // Not the geometry it was built from.
      deferDestroyBuffer(input.buffer, input.allocation);
      return false;
   }

   VkAccelerationStructureBuildGeometryInfoKHR build = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
   build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
   build.flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
   build.mode = rebuild ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
   build.srcAccelerationStructure = rebuild ? VK_NULL_HANDLE : accel->mBottom.handle;
   build.dstAccelerationStructure = accel->mBottom.handle;
   build.geometryCount = input.geoms.size();
   build.pGeometries = input.geoms.address();
   build.scratchData.deviceAddress = _allocScratch(rebuild ? accel->mBuildScratch : accel->mUpdateScratch);

   VkCommandBuffer cmd = getCommandBuffer();
   endRendering();
   _accelUpdateBarrier(cmd);
   const VkAccelerationStructureBuildRangeInfoKHR* rangePtr = input.ranges.address();
   _accelTimestamp(cmd);
   vkCmdBuildAccelerationStructuresKHR(cmd, 1, &build, &rangePtr);
   _accelTimestamp(cmd);
   deferDestroyBuffer(input.buffer, input.allocation);

   mAccelFrameStats.bottomBuildsLastFrame++;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
   return true;
}

GFXAccelStructure* GFXVulkanDevice::createTopAccel()
{
   if (!mRayTracingCaps.accelerationStructures)
      return NULL;
   return new GFXVulkanAccelStructure(GFXAccelStructure::Top);
}

void GFXVulkanDevice::buildTopAccel(GFXAccelStructure* top, const GFXAccelInstance* instances, U32 count)
{
   GFXVulkanAccelStructure* accel = static_cast<GFXVulkanAccelStructure*>(top);
   if (!accel || accel->getLevel() != GFXAccelStructure::Top)
      return;
   const auto started = std::chrono::steady_clock::now();

   VkCommandBuffer cmd = getCommandBuffer();
   endRendering();
   // The slot after the one built last: frames still in flight trace that one (or ones built before it, for a
   // structure rebuilt every frame), never this. A structure kept across frames (rebuilt now and then) is
   // traced from its last slot until it is rebuilt.
   const U32 slotIndex = accel->mTopCurrent >= 0 ? (U32)(accel->mTopCurrent + 1) % FramesInFlight : mFrameSlot;
   GFXVulkanAccelStructure::TopSlot& slot = accel->mTop[slotIndex];

   VkAccelerationStructureGeometryKHR geom = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
   geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
   geom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
   geom.geometry.instances.arrayOfPointers = VK_FALSE;

   VkAccelerationStructureBuildGeometryInfoKHR build = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
   build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
   build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
   build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
   build.geometryCount = 1;
   build.pGeometries = &geom;

   // Grow the slot (doubling) when the instances outgrow it.
   if (!slot.storage.handle || count > slot.capacity)
   {
      U32 capacity = getMax(64U, slot.capacity);
      while (capacity < count)
         capacity *= 2;

      onAccelMemory(false, -(S64)slot.storage.size, 0);
      GFXVulkanAccelStructure::releaseStorage(slot.storage);
      if (slot.instances)
         deferDestroyBuffer(slot.instances, slot.instanceAllocation);
      slot = GFXVulkanAccelStructure::TopSlot();

      VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
      vkGetAccelerationStructureBuildSizesKHR(mDevice, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build,
                                              &capacity, &sizes);
      void* mapped = NULL;
      if (!GFXVulkanAccelStructure::createStorage(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                                                  sizes.accelerationStructureSize, slot.storage) ||
          !createInputBuffer((VkDeviceSize)capacity * sizeof(VkAccelerationStructureInstanceKHR), slot.instances,
                             slot.instanceAllocation, mapped))
      {
         GFXVulkanAccelStructure::releaseStorage(slot.storage);
         slot = GFXVulkanAccelStructure::TopSlot();
            return;
      }
      slot.instancePtr = (VkAccelerationStructureInstanceKHR*)mapped;
      slot.instanceAddress = bufferAddress(slot.instances);
      slot.capacity = capacity;
      onAccelMemory(false, (S64)slot.storage.size, 0);
   }

   // Instance records: Torque's MatrixF is row-major with the translation in
   // the last column, the layout VkTransformMatrixKHR wants.
   U32 written = 0;
   for (U32 i = 0; i < count; i++)
   {
      const GFXAccelInstance& in = instances[i];
      GFXVulkanAccelStructure* bottom = static_cast<GFXVulkanAccelStructure*>(in.bottom);
      VkAccelerationStructureInstanceKHR rec = {};
      // One record per instance, so InstanceIndex() in shaders is the
      // caller's index; one without a usable BLAS is left inactive.
      if (!bottom || bottom->getLevel() != GFXAccelStructure::Bottom || !bottom->getAddress())
      {
         slot.instancePtr[written++] = rec;
         continue;
      }
      const F32* m = in.transform;
      for (U32 r = 0; r < 3; r++)
         for (U32 c = 0; c < 4; c++)
            rec.transform.matrix[r][c] = m[r * 4 + c];
      rec.instanceCustomIndex = in.customIndex & 0xFFFFFF;
      rec.mask = in.mask;
      // Unused by ray queries' hit shading as an SBT offset; it carries the instance's index in the caller's
      // tables (read as InstanceContributionToHitGroupIndex), for scenes split over several structures.
      rec.instanceShaderBindingTableRecordOffset = in.hitGroupOffset & 0xFFFFFF;
      // Torque's winding is the opposite of what Vulkan's ray facing test
      // calls front, so facing is flipped: rays hitting a surface from
      // outside see a front face, as the rasteriser does.
      rec.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FLIP_FACING_BIT_KHR |
                  (in.cullDisable ? VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR : 0);
      rec.accelerationStructureReference = bottom->getAddress();
      slot.instancePtr[written++] = rec;
   }
   if (written)
      vmaFlushAllocation(mAllocator, slot.instanceAllocation, 0, VK_WHOLE_SIZE);

   geom.geometry.instances.data.deviceAddress = slot.instanceAddress;
   build.dstAccelerationStructure = slot.storage.handle;
   VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
   vkGetAccelerationStructureBuildSizesKHR(mDevice, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build,
                                           &slot.capacity, &sizes);
   build.scratchData.deviceAddress = _allocScratch(sizes.buildScratchSize);

   // Bottom-level builds and compaction copies recorded earlier come first.
   accelBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
   VkAccelerationStructureBuildRangeInfoKHR range = {};
   range.primitiveCount = written;
   const VkAccelerationStructureBuildRangeInfoKHR* rangePtr = &range;
   _accelTimestamp(cmd);
   vkCmdBuildAccelerationStructuresKHR(cmd, 1, &build, &rangePtr);
   _accelTimestamp(cmd);
   // Then every shader that traces it.
   accelBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);

   accel->mTopCurrent = (S32)slotIndex;
   accel->mPrimitiveCount = written;
   mAccelFrameStats.topInstancesLastFrame += written;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
}

void GFXVulkanDevice::setAccelStructure(U32 slot, GFXAccelStructure* top)
{
   if (slot >= MaxAccelUnits)
      return;
   if (top && top->getLevel() != GFXAccelStructure::Top)
   {
      Con::errorf("GFXVulkanDevice::setAccelStructure - only top-level structures can be bound");
      top = NULL;
   }
   mAccelUnits[slot] = top;
}

VkAccelerationStructureKHR GFXVulkanDevice::getBoundAccel(U32 unit) const
{
   const GFXVulkanAccelStructure* accel = unit < MaxAccelUnits ? static_cast<const GFXVulkanAccelStructure*>(mAccelUnits[unit].getPointer()) : NULL;
   VkAccelerationStructureKHR handle = accel ? accel->getHandle() : VK_NULL_HANDLE;
   if (!handle && mEmptyTop)
      handle = static_cast<const GFXVulkanAccelStructure*>(mEmptyTop.getPointer())->getHandle();
   return handle;
}
