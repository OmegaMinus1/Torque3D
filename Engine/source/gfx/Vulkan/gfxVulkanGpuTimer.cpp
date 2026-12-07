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
#include "gfx/Vulkan/gfxVulkanUtils.h"
#include "core/stringTable.h"

// GPU timers: a timestamp pair around each named section, in a query pool
// per frame slot, read back when the slot comes round again.

static const U32 kGpuTimerQueries = 64; ///< Per frame slot: 32 sections.

void GFXVulkanDevice::_createGpuTimers()
{
   U32 familyCount = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(mPhysicalDevice, &familyCount, NULL);
   Vector<VkQueueFamilyProperties> families;
   families.setSize(familyCount);
   vkGetPhysicalDeviceQueueFamilyProperties(mPhysicalDevice, &familyCount, families.address());
   if (mQueueFamily >= familyCount || families[mQueueFamily].timestampValidBits == 0)
      return;

   mTimestampPeriod = mDeviceProperties.limits.timestampPeriod;
   VkQueryPoolCreateInfo info = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
   info.queryType = VK_QUERY_TYPE_TIMESTAMP;
   info.queryCount = kGpuTimerQueries;
   for (U32 i = 0; i < FramesInFlight; i++)
      if (!VK_CHECK(vkCreateQueryPool(mDevice, &info, NULL, &mFrames[i].gpuTimers)))
         mFrames[i].gpuTimers = VK_NULL_HANDLE;
   // The other slots reset theirs as their frames begin; this one has begun.
   if (mFrames[mFrameSlot].gpuTimers)
      vkCmdResetQueryPool(getCommandBuffer(), mFrames[mFrameSlot].gpuTimers, 0, kGpuTimerQueries);
}

void GFXVulkanDevice::_destroyGpuTimers()
{
   for (U32 i = 0; i < FramesInFlight; i++)
   {
      FrameSlot& frame = mFrames[i];
      if (frame.gpuTimers)
         vkDestroyQueryPool(mDevice, frame.gpuTimers, NULL);
      frame.gpuTimers = VK_NULL_HANDLE;
      frame.gpuTimersUsed = 0;
      frame.gpuTimerNames.clear();
   }
   mGpuTimerMs.clear();
   mGpuTimerOpen = false;
}

void GFXVulkanDevice::_beginGpuTimerFrame(FrameSlot& frame)
{
   mGpuTimerOpen = false;
   if (!frame.gpuTimers)
      return;

   // This slot's last frame has completed: its sections join their
   // histories, and a section that stopped running drops out.
   const U32 pairs = frame.gpuTimersUsed / 2;
   Map<StringTableEntry, GpuTimerHistory> previous = mGpuTimerMs;
   mGpuTimerMs.clear();
   if (pairs > 0)
   {
      U64 ticks[kGpuTimerQueries];
      if (vkGetQueryPoolResults(mDevice, frame.gpuTimers, 0, pairs * 2, sizeof(ticks), ticks, sizeof(U64),
                                VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
      {
         Map<StringTableEntry, F32> results;
         for (U32 i = 0; i < pairs; i++)
         {
            const F32 ms = F32(F64(ticks[i * 2 + 1] - ticks[i * 2]) * mTimestampPeriod / 1.0e6);
            // "Group/Pass" also counts toward "Group".
            StringTableEntry names[2] = { frame.gpuTimerNames[i], NULL };
            if (const char* slash = dStrrchr(names[0], '/'))
               names[1] = StringTable->insertn(names[0], (S32)(slash - names[0]));
            for (U32 n = 0; n < 2 && names[n]; n++)
            {
               Map<StringTableEntry, F32>::Iterator it = results.find(names[n]);
               if (it == results.end())
                  results.insert(names[n], ms);
               else
                  it->value += ms;
            }
         }
         for (Map<StringTableEntry, F32>::Iterator r = results.begin(); r != results.end(); ++r)
         {
            GpuTimerHistory history;
            Map<StringTableEntry, GpuTimerHistory>::Iterator old = previous.find(r->key);
            if (old != previous.end())
               history = old->value;
            else
               history.count = history.next = 0;
            history.ms[history.next] = r->value;
            history.next = (history.next + 1) % GpuTimerWindow;
            history.count = getMin(history.count + 1, (U32)GpuTimerWindow);
            F32 sum = 0.0f;
            for (U32 i = 0; i < history.count; i++)
               sum += history.ms[i];
            history.mean = sum / history.count;
            mGpuTimerMs.insert(r->key, history);
         }
      }
   }
   vkCmdResetQueryPool(frame.commandBuffer, frame.gpuTimers, 0, kGpuTimerQueries);
   frame.gpuTimersUsed = 0;
   frame.gpuTimerNames.clear();
}

void GFXVulkanDevice::beginGpuTimer(const char* name)
{
   FrameSlot& frame = mFrames[mFrameSlot];
   if (!frame.gpuTimers || mGpuTimerOpen || frame.gpuTimersUsed + 2 > kGpuTimerQueries)
      return;
   VkCommandBuffer cmd = getCommandBuffer();
   vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.gpuTimers, frame.gpuTimersUsed++);
   frame.gpuTimerNames.push_back(StringTable->insert(name));
   mGpuTimerOpen = true;
}

void GFXVulkanDevice::endGpuTimer()
{
   if (!mGpuTimerOpen)
      return;
   FrameSlot& frame = mFrames[mFrameSlot];
   vkCmdWriteTimestamp2(getCommandBuffer(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.gpuTimers,
                        frame.gpuTimersUsed++);
   mGpuTimerOpen = false;
}

F32 GFXVulkanDevice::getGpuTimerMs(const char* name) const
{
   Map<StringTableEntry, GpuTimerHistory>::ConstIterator it = mGpuTimerMs.find(StringTable->insert(name));
   return it != mGpuTimerMs.end() ? it->value.mean : -1.0f;
}
