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
#include "console/console.h"

#include <chrono>

// GPU timers: a timestamp pair around each named section, in a query pool
// per frame slot, read back when the slot comes round again. Sections nest:
// each times what it encloses, its inner sections included.

static const U32 kGpuTimerQueries = 512; ///< Per frame slot: 255 sections, then the whole frame.
static const U32 kGpuSectionQueries = kGpuTimerQueries - 2;
static const U32 kGpuFrameQuery = kGpuSectionQueries; ///< The frame's start; its end follows.

F64 GFXVulkanDevice::_cpuNowMs()
{
   return std::chrono::duration<F64, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void GFXVulkanDevice::_addTimerSample(GpuTimerHistory& history, F32 ms)
{
   history.ms[history.next] = ms;
   history.next = (history.next + 1) % GpuTimerWindow;
   history.count = getMin(history.count + 1, (U32)GpuTimerWindow);
   F32 sum = 0.0f;
   for (U32 i = 0; i < history.count; i++)
      sum += history.ms[i];
   history.mean = sum / history.count;
}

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
   {
      vkCmdResetQueryPool(getCommandBuffer(), mFrames[mFrameSlot].gpuTimers, 0, kGpuTimerQueries);
      vkCmdWriteTimestamp2(getCommandBuffer(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, mFrames[mFrameSlot].gpuTimers,
                           kGpuFrameQuery);
   }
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
      frame.gpuTimerSections.clear();
   }
   mGpuTimerMs.clear();
   mGpuTimerStack.clear();
   mGpuFrameMs = GpuTimerHistory();
}

void GFXVulkanDevice::_beginGpuTimerFrame(FrameSlot& frame)
{
   mGpuTimerStack.clear();

   // A timestamp inside a render pass makes a tiling GPU flush its tiles:
   // on a Raspberry Pi 5 the ~60 a frame cut the frame rate from 4.9 to 1.8.
   // -1 (the default) times sections except on the mobile GPU vendors' tilers.
   const S32 sections = Con::getIntVariable("$pref::Video::vulkanGpuSectionTimers", -1);
   if (sections < 0)
   {
      switch (mDeviceProperties.vendorID)
      {
      case 0x14E4: // Broadcom (V3D)
      case 0x13B5: // ARM (Mali)
      case 0x5143: // Qualcomm (Adreno)
      case 0x1010: // Imagination (PowerVR)
      case 0x106B: // Apple
         mGpuSectionTimers = false;
         break;
      default:
         mGpuSectionTimers = true;
      }
   }
   else
      mGpuSectionTimers = sections != 0;
   if (!frame.gpuTimers)
      return;

   // This slot's last frame has completed: its sections join their
   // histories, and a section that stopped running drops out.
   Map<StringTableEntry, GpuTimerHistory> previous = mGpuTimerMs;
   mGpuTimerMs.clear();
   if (frame.gpuTimersUsed > 0)
   {
      static U64 ticks[kGpuTimerQueries];
      if (vkGetQueryPoolResults(mDevice, frame.gpuTimers, 0, frame.gpuTimersUsed, sizeof(ticks), ticks, sizeof(U64),
                                VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
      {
         Map<StringTableEntry, F32> results;
         for (U32 i = 0; i < frame.gpuTimerSections.size(); i++)
         {
            const GpuTimerSection& section = frame.gpuTimerSections[i];
            if (section.end == U32_MAX)
               continue;
            const F32 ms = F32(F64(ticks[section.end] - ticks[section.begin]) * mTimestampPeriod / 1.0e6);
            // "Group/Pass" also counts toward "Group".
            StringTableEntry names[2] = { section.name, NULL };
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
            _addTimerSample(history, r->value);
            mGpuTimerMs.insert(r->key, history);
         }
      }
   }
   if (frame.frameTimed)
   {
      U64 ticks[2];
      if (vkGetQueryPoolResults(mDevice, frame.gpuTimers, kGpuFrameQuery, 2, sizeof(ticks), ticks, sizeof(U64),
                                VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
         _addTimerSample(mGpuFrameMs, F32(F64(ticks[1] - ticks[0]) * mTimestampPeriod / 1.0e6));
   }
   vkCmdResetQueryPool(frame.commandBuffer, frame.gpuTimers, 0, kGpuTimerQueries);
   frame.gpuTimersUsed = 0;
   frame.gpuTimerSections.clear();
   frame.frameTimed = false;
   vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.gpuTimers, kGpuFrameQuery);
}

void GFXVulkanDevice::_endGpuTimerFrame(FrameSlot& frame)
{
   // Sections still open end with the submit; their ends do nothing.
   while (!mGpuTimerStack.empty())
      endGpuTimer();
   if (frame.gpuTimers)
   {
      vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.gpuTimers,
                           kGpuFrameQuery + 1);
      frame.frameTimed = true;
   }
   // The CPU's side: submit to submit, and the waits in between.
   const F64 now = _cpuNowMs();
   if (mLastSubmitMs > 0.0)
   {
      _addTimerSample(mCpuFrameMs, F32(now - mLastSubmitMs));
      _addTimerSample(mCpuWaitMs, F32(mCpuWaitThisFrame));
   }
   mLastSubmitMs = now;
   mCpuWaitThisFrame = 0.0;
}

bool GFXVulkanDevice::getFrameTiming(F32& cpuFrame, F32& cpuWait, F32& gpuFrame) const
{
   if (mCpuFrameMs.count == 0)
      return false;
   cpuFrame = mCpuFrameMs.mean;
   cpuWait = mCpuWaitMs.mean;
   gpuFrame = mGpuFrameMs.count ? mGpuFrameMs.mean : -1.0f;
   return true;
}

void GFXVulkanDevice::beginGpuTimer(const char* name)
{
   VkCommandBuffer cmd = getCommandBuffer();
   FrameSlot& frame = mFrames[mFrameSlot];
   // Room for its end, and for the ends of those already open.
   if (!mGpuSectionTimers || !frame.gpuTimers || frame.gpuTimersUsed + 2 + mGpuTimerStack.size() > kGpuSectionQueries)
   {
      mGpuTimerStack.push_back(U32_MAX); // Not timed; its end pops this.
      return;
   }
   GpuTimerSection section;
   section.name = StringTable->insert(name);
   section.begin = frame.gpuTimersUsed++;
   section.end = U32_MAX;
   vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.gpuTimers, section.begin);
   mGpuTimerStack.push_back(frame.gpuTimerSections.size());
   frame.gpuTimerSections.push_back(section);
}

void GFXVulkanDevice::endGpuTimer()
{
   if (mGpuTimerStack.empty())
      return;
   const U32 index = mGpuTimerStack.last();
   mGpuTimerStack.pop_back();
   if (index == U32_MAX)
      return;
   FrameSlot& frame = mFrames[mFrameSlot];
   GpuTimerSection& section = frame.gpuTimerSections[index];
   section.end = frame.gpuTimersUsed++;
   vkCmdWriteTimestamp2(getCommandBuffer(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.gpuTimers, section.end);
}

void GFXVulkanDevice::getGpuTimerNames(Vector<StringTableEntry>& names) const
{
   for (Map<StringTableEntry, GpuTimerHistory>::ConstIterator it = mGpuTimerMs.begin(); it != mGpuTimerMs.end(); ++it)
      names.push_back(it->key);
}

F32 GFXVulkanDevice::getGpuTimerMs(const char* name) const
{
   Map<StringTableEntry, GpuTimerHistory>::ConstIterator it = mGpuTimerMs.find(StringTable->insert(name));
   return it != mGpuTimerMs.end() ? it->value.mean : -1.0f;
}
