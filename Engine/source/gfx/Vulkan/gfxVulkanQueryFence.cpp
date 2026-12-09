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
#include "gfx/Vulkan/gfxVulkanQueryFence.h"

GFXVulkanOcclusionQuery::GFXVulkanOcclusionQuery(GFXDevice* device)
   : GFXOcclusionQuery(device),
     mPool(VK_NULL_HANDLE),
     mLatest(-1),
     mActive(-1)
{
   for (U32 i = 0; i < SlotCount; i++)
      mSlotFrame[i] = NeverUsed;
}

GFXVulkanOcclusionQuery::~GFXVulkanOcclusionQuery()
{
   if (mActive >= 0 && GFX)
      VKDEVICE->removeActiveQuery(this);
   _destroyPool();
}

void GFXVulkanOcclusionQuery::_createPool()
{
   if (mPool)
      return;
   VkQueryPoolCreateInfo info = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
   info.queryType = VK_QUERY_TYPE_OCCLUSION;
   info.queryCount = SlotCount;
   VK_CHECK(vkCreateQueryPool(VKDEVICE->getDevice(), &info, NULL, &mPool));
   for (U32 i = 0; i < SlotCount; i++)
      mSlotFrame[i] = NeverUsed;
   mLatest = -1;
}

void GFXVulkanOcclusionQuery::_destroyPool()
{
   if (!mPool || !GFX)
      return;
   VkQueryPool pool = mPool;
   VkDevice device = VKDEVICE->getDevice();
   VKDEVICE->deferDestroy([device, pool]() { vkDestroyQueryPool(device, pool, NULL); });
   mPool = VK_NULL_HANDLE;
   mLatest = -1;
}

bool GFXVulkanOcclusionQuery::begin()
{
   if (GFXDevice::getDisableOcclusionQuery())
      return true;
   if (mActive >= 0)
      return true;

   GFXVulkanDevice* device = VKDEVICE;
   _createPool();
   if (!device->ensureRendering())
      return true;

   // Only one occlusion query may run at a time in Vulkan.
   VkCommandBuffer cmd = device->getCommandBuffer();
   device->endActiveQueries();

   // Pick the oldest slot that isn't the newest result and wasn't used in
   // this frame already.
   const U64 frame = device->getFrameNumber();
   S32 slot = -1;
   for (S32 i = 0; i < SlotCount; i++)
   {
      if (i == mLatest && SlotCount > 1)
         continue;
      if (mSlotFrame[i] == frame)
         continue;
      if (slot < 0 || mSlotFrame[i] == NeverUsed ||
          (mSlotFrame[slot] != NeverUsed && mSlotFrame[i] < mSlotFrame[slot]))
         slot = i;
   }
   if (slot < 0)
      return true; // every slot already ran this frame

   // Resets can't be recorded inside a rendering scope; the upload command
   // buffer runs ahead of this frame's draws.
   vkCmdResetQueryPool(device->getUploadCommandBuffer(), mPool, slot, 1);

   const VkQueryControlFlags flags = device->getFeatures().occlusionQueryPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0;
   vkCmdBeginQuery(cmd, mPool, slot, flags);
   mSlotFrame[slot] = frame;
   mActive = slot;
   device->addActiveQuery(this);
   return true;
}

void GFXVulkanOcclusionQuery::endInScope(VkCommandBuffer cmd)
{
   if (mActive < 0)
      return;
   vkCmdEndQuery(cmd, mPool, mActive);
   mLatest = mActive;
   mActive = -1;
   VKDEVICE->removeActiveQuery(this);
}

void GFXVulkanOcclusionQuery::end()
{
   if (mActive < 0)
      return;
   endInScope(VKDEVICE->getCommandBuffer());
}

GFXVulkanOcclusionQuery::OcclusionQueryStatus GFXVulkanOcclusionQuery::getStatus(bool block, U32* data)
{
   PROFILE_SCOPE(GFXVulkanOcclusionQuery_getStatus);

   if (GFXDevice::getDisableOcclusionQuery())
      return NotOccluded;
   if (!mPool || mLatest < 0)
      return Unset;

   GFXVulkanDevice* device = VKDEVICE;
   S32 slot = mLatest;

   // $pref::Video::vulkanOcclusionWait: a blocking read waits for the newest
   // query, as D3D11's does, submitting the frame that holds it if no target
   // is rendering. It costs the CPU/GPU overlap the default keeps.
   if (block && mActive < 0 && Con::getBoolVariable("$pref::Video::vulkanOcclusionWait", false))
   {
      if (mSlotFrame[slot] >= device->getFrameNumber() && !device->isRendering())
         device->flushAndWait();
      if (mSlotFrame[slot] < device->getFrameNumber())
      {
         U64 samples = 0;
         if (!VK_CHECK(vkGetQueryPoolResults(device->getDevice(), mPool, slot, 1, sizeof(samples), &samples,
                                             sizeof(samples), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT)))
            return Error;
         if (data)
            *data = (U32)samples;
         return samples > 0 ? NotOccluded : Occluded;
      }
      // Still in the frame being recorded inside a target: fall back below.
   }

   if (block)
   {
      // A blocking read takes the newest result from a frame the device has
      // already waited for, which is always ready. Waiting on a newer one
      // would stall the CPU until the GPU drains the frame in flight, every
      // frame (the shadow pass asks for each shadowed light), so the CPU and
      // GPU would no longer overlap. The answer is a frame older for it.
      slot = -1;
      for (S32 i = 0; i < SlotCount; i++)
         if (mSlotFrame[i] != NeverUsed && mSlotFrame[i] <= device->getCompletedFrame() &&
             (slot < 0 || mSlotFrame[i] > mSlotFrame[slot]))
            slot = i;
      if (slot < 0)
         return NotOccluded;
   }
   else if (mSlotFrame[slot] >= device->getFrameNumber())
   {
      // Not submitted yet.
      return Waiting;
   }

   U64 result[2] = { 0, 0 };
   const VkQueryResultFlags flags = VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT;
   VkResult res = vkGetQueryPoolResults(device->getDevice(), mPool, slot, 1, sizeof(result), result,
                                        sizeof(result), flags);
   if (res == VK_NOT_READY || result[1] == 0)
      return block ? NotOccluded : Waiting;
   if (res != VK_SUCCESS)
      return Error;

   if (data)
      *data = (U32)result[0];
   return result[0] > 0 ? NotOccluded : Occluded;
}

void GFXVulkanOcclusionQuery::zombify()
{
   if (mActive >= 0)
      endInScope(VKDEVICE->getCommandBuffer());
   _destroyPool();
}

void GFXVulkanOcclusionQuery::resurrect()
{
}

const String GFXVulkanOcclusionQuery::describeSelf() const
{
   return String::ToString(" Vulkan occlusion query, latest slot %d", mLatest);
}

//-----------------------------------------------------------------------------

void GFXVulkanFence::issue()
{
   // Recording or not, everything so far belongs to frame mFrameNumber or
   // earlier.
   mFrame = VKDEVICE->getFrameNumber();
   mIssued = true;
}

GFXFence::FenceStatus GFXVulkanFence::getStatus() const
{
   if (!mIssued)
      return Unset;
   return VKDEVICE->isFrameDone(mFrame) ? Processed : Pending;
}

void GFXVulkanFence::block()
{
   if (mIssued)
      VKDEVICE->waitForFrame(mFrame);
}

GFXFence* GFXVulkanDevice::createFence()
{
   return new GFXVulkanFence(this);
}

GFXOcclusionQuery* GFXVulkanDevice::createOcclusionQuery()
{
   GFXVulkanOcclusionQuery* query = new GFXVulkanOcclusionQuery(this);
   query->registerResourceWithDevice(this);
   return query;
}
