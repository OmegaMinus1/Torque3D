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
#include "gfx/D3D12/gfxD3D12Device.h"
#include "gfx/D3D12/gfxD3D12Api.h"
#include "core/stringTable.h"
#include "console/console.h"
#include <chrono>

// GPU timers, as gfxVulkanGpuTimer.cpp does them on Vulkan: a timestamp pair
// around each named section, in a query heap per frame slot. Sections nest:
// each times what it encloses, its inner sections included. A frame may run
// over several command lists (flushAndWait); timestamps on one queue compare
// across them, and the frame's last list resolves them all.

static const U32 kSectionQueries = 510;                        ///< 255 sections
static const U32 kFrameQuery = kSectionQueries;                ///< the frame's start; its end follows
static const U32 kAccelQuery = kFrameQuery + 2;                ///< build pairs from here
static const U32 kAccelQueries = 64;                           ///< 32 timed builds
static const U32 kTimerQueries = kAccelQuery + kAccelQueries;

F64 GFXD3D12Device::_cpuNowMs()
{
   return std::chrono::duration<F64, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void GFXD3D12Device::_addTimerSample(GpuTimerHistory& history, F32 ms)
{
   history.ms[history.next] = ms;
   history.next = (history.next + 1) % GpuTimerWindow;
   history.count = std::min<U32>(history.count + 1, (U32)GpuTimerWindow);
   F32 sum = 0.0f;
   for (U32 i = 0; i < history.count; i++)
      sum += history.ms[i];
   history.mean = sum / history.count;
}

void GFXD3D12Device::_createGpuTimers()
{
   if (mTimers[0].heap || !mQueue)
      return;
   UINT64 frequency = 0;
   if (FAILED(mQueue->GetTimestampFrequency(&frequency)) || frequency == 0)
      return;

   D3D12_QUERY_HEAP_DESC heapDesc = {};
   heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
   heapDesc.Count = kTimerQueries;

   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = D3D12_HEAP_TYPE_READBACK;
   D3D12_RESOURCE_DESC desc = {};
   desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width = kTimerQueries * sizeof(U64);
   desc.Height = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

   for (U32 i = 0; i < FramesInFlight; i++)
   {
      TimerSlot& slot = mTimers[i];
      if (!D3D12_CHECK(mD3DDevice->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&slot.heap))) ||
          !D3D12_CHECK(mD3DDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                           D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                           IID_PPV_ARGS(&slot.readback))))
      {
         _destroyGpuTimers();
         return;
      }
      slot.heap->SetName(L"Torque GPU timers");
      slot.readback->SetName(L"Torque GPU timer readback");
   }
   mMsPerTick = 1000.0 / F64(frequency);

   // The other slots start theirs as their frames begin; this one has begun.
   if (mCmdListOpen)
      mCmdList->EndQuery(mTimers[mFrameSlot].heap, D3D12_QUERY_TYPE_TIMESTAMP, kFrameQuery);
}

void GFXD3D12Device::_destroyGpuTimers()
{
   for (U32 i = 0; i < FramesInFlight; i++)
   {
      TimerSlot& slot = mTimers[i];
      if (slot.heap)
         slot.heap->Release();
      if (slot.readback)
         slot.readback->Release();
      slot = TimerSlot();
   }
   mMsPerTick = 0.0;
   mGpuTimerMs.clear();
   mGpuTimerStack.clear();
   mGpuTimerEvents.clear();
   mGpuFrameMs = GpuTimerHistory();
}

void GFXD3D12Device::_beginGpuTimerFrame()
{
   // Sections left open close their debug events too.
   while (!mGpuTimerEvents.empty())
   {
      if (mGpuTimerEvents.last())
         leaveDebugEvent();
      mGpuTimerEvents.pop_back();
   }
   mGpuTimerStack.clear();
   mAccelTimingSkipped = false;
   mGpuFrameEnded = false;
   TimerSlot& slot = mTimers[mFrameSlot];
   if (!slot.heap)
      return;

   // This slot's last frame has completed: its sections join their
   // histories, and a section that stopped running drops out.
   if (slot.resolved)
   {
      const U64* ticks = NULL;
      D3D12_RANGE read = { 0, kTimerQueries * sizeof(U64) };
      if (SUCCEEDED(slot.readback->Map(0, &read, (void**)&ticks)) && ticks)
      {
         Map<StringTableEntry, GpuTimerHistory> previous = mGpuTimerMs;
         mGpuTimerMs.clear();
         Map<StringTableEntry, F32> results;
         for (U32 i = 0; i < slot.sections.size(); i++)
         {
            const GpuTimerSection& section = slot.sections[i];
            if (section.end == U32_MAX)
               continue;
            const F32 ms = F32(F64(ticks[section.end] - ticks[section.begin]) * mMsPerTick);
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

         if (slot.frameTimed)
            _addTimerSample(mGpuFrameMs, F32(F64(ticks[kFrameQuery + 1] - ticks[kFrameQuery]) * mMsPerTick));

         U64 build = 0;
         for (U32 i = 0; i + 1 < slot.accelUsed; i += 2)
            build += ticks[kAccelQuery + i + 1] - ticks[kAccelQuery + i];
         mAccelStats.buildGpuMsLastFrame = F32(F64(build) * mMsPerTick);

         D3D12_RANGE written = { 0, 0 };
         slot.readback->Unmap(0, &written);
      }
   }
   slot.sections.clear();
   slot.sectionsUsed = 0;
   slot.accelUsed = 0;
   slot.frameTimed = false;
   slot.resolved = false;
   if (mCmdListOpen)
      mCmdList->EndQuery(slot.heap, D3D12_QUERY_TYPE_TIMESTAMP, kFrameQuery);
}

void GFXD3D12Device::_endGpuTimerFrame()
{
   if (mGpuFrameEnded)
      return;
   mGpuFrameEnded = true;
   // Sections still open end with the frame.
   while (!mGpuTimerStack.empty())
      endGpuTimer();
   TimerSlot& slot = mTimers[mFrameSlot];
   if (slot.heap && mCmdListOpen)
   {
      mCmdList->EndQuery(slot.heap, D3D12_QUERY_TYPE_TIMESTAMP, kFrameQuery + 1);
      // Only queries this frame ended: resolving one it didn't is an error.
      if (slot.sectionsUsed)
         mCmdList->ResolveQueryData(slot.heap, D3D12_QUERY_TYPE_TIMESTAMP, 0, slot.sectionsUsed, slot.readback, 0);
      mCmdList->ResolveQueryData(slot.heap, D3D12_QUERY_TYPE_TIMESTAMP, kFrameQuery, 2, slot.readback,
                                 kFrameQuery * sizeof(U64));
      if (slot.accelUsed)
         mCmdList->ResolveQueryData(slot.heap, D3D12_QUERY_TYPE_TIMESTAMP, kAccelQuery, slot.accelUsed, slot.readback,
                                    kAccelQuery * sizeof(U64));
      slot.frameTimed = true;
      slot.resolved = true;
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

void GFXD3D12Device::_accelTimestamp(bool start)
{
   TimerSlot& slot = mTimers[mFrameSlot];
   if (!slot.heap || !mCmdListOpen)
      return;
   if (start)
   {
      mAccelTimingSkipped = slot.accelUsed + 2 > kAccelQueries;
      if (mAccelTimingSkipped)
         return;
   }
   else if (mAccelTimingSkipped)
   {
      mAccelTimingSkipped = false;
      return;
   }
   mCmdList->EndQuery(slot.heap, D3D12_QUERY_TYPE_TIMESTAMP, kAccelQuery + slot.accelUsed++);
}

bool GFXD3D12Device::getFrameTiming(F32& cpuFrame, F32& cpuWait, F32& gpuFrame) const
{
   if (mCpuFrameMs.count == 0)
      return false;
   cpuFrame = mCpuFrameMs.mean;
   cpuWait = mCpuWaitMs.mean;
   gpuFrame = mGpuFrameMs.count ? mGpuFrameMs.mean : -1.0f;
   return true;
}

void GFXD3D12Device::beginGpuTimer(const char* name)
{
   // Each timed section is also a debug event of its name, so PIX shows the
   // passes that have no event of their own (the ray traced effects, and
   // post effects by class) under the names the frame timers use.
   U8 opened = 0;
#ifdef TORQUE_ENABLE_GFXDEBUGEVENTS
   const U32 events = mDebugEvents.size();
   enterDebugEvent(ColorI(64, 160, 160), name);
   opened = mDebugEvents.size() > events ? 1 : 0;
#endif
   mGpuTimerEvents.push_back(opened);

   TimerSlot& slot = mTimers[mFrameSlot];
   // Room for its end, and for the ends of those already open.
   if (!slot.heap || !mCmdListOpen || slot.sectionsUsed + 2 + mGpuTimerStack.size() > kSectionQueries)
   {
      mGpuTimerStack.push_back(U32_MAX); // Not timed; its end pops this.
      return;
   }
   GpuTimerSection section;
   section.name = StringTable->insert(name);
   section.begin = slot.sectionsUsed++;
   section.end = U32_MAX;
   mCmdList->EndQuery(slot.heap, D3D12_QUERY_TYPE_TIMESTAMP, section.begin);
   mGpuTimerStack.push_back(slot.sections.size());
   slot.sections.push_back(section);
}

void GFXD3D12Device::endGpuTimer()
{
   if (mGpuTimerStack.empty())
      return;
   const U32 index = mGpuTimerStack.last();
   mGpuTimerStack.pop_back();
   if (!mGpuTimerEvents.empty())
   {
      if (mGpuTimerEvents.last())
         leaveDebugEvent();
      mGpuTimerEvents.pop_back();
   }
   if (index == U32_MAX || !mCmdListOpen)
      return;   // a section left open is skipped
   TimerSlot& slot = mTimers[mFrameSlot];
   GpuTimerSection& section = slot.sections[index];
   section.end = slot.sectionsUsed++;
   mCmdList->EndQuery(slot.heap, D3D12_QUERY_TYPE_TIMESTAMP, section.end);
}

void GFXD3D12Device::getGpuTimerNames(Vector<StringTableEntry>& names) const
{
   for (Map<StringTableEntry, GpuTimerHistory>::ConstIterator it = mGpuTimerMs.begin(); it != mGpuTimerMs.end(); ++it)
      names.push_back(it->key);
}

F32 GFXD3D12Device::getGpuTimerMs(const char* name) const
{
   Map<StringTableEntry, GpuTimerHistory>::ConstIterator it = mGpuTimerMs.find(StringTable->insert(name));
   return it != mGpuTimerMs.end() ? it->value.mean : -1.0f;
}