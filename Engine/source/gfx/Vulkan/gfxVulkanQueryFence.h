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

#ifndef _GFXVULKANQUERYFENCE_H_
#define _GFXVULKANQUERYFENCE_H_

#include "gfx/gfxOcclusionQuery.h"
#include "gfx/gfxFence.h"
#include "gfx/Vulkan/gfxVulkanDevice.h"

/// An occlusion query backed by a small VkQueryPool. Each begin() takes a
/// slot that isn't still waiting on the GPU, so results are read back without
/// stalling the frames in flight; getStatus() reports the newest finished one.
class GFXVulkanOcclusionQuery : public GFXOcclusionQuery
{
public:
   explicit GFXVulkanOcclusionQuery(GFXDevice* device);
   virtual ~GFXVulkanOcclusionQuery();

   bool begin() override;
   void end() override;
   OcclusionQueryStatus getStatus(bool block, U32* data = NULL) override;

   /// Ends the running query; the device calls this when the rendering
   /// scope it began in closes.
   void endInScope(VkCommandBuffer cmd);

   // GFXResource
   void zombify() override;
   void resurrect() override;
   const String describeSelf() const override;

private:
   enum { SlotCount = 4 };
   static const U64 NeverUsed = ~0ULL;

   void _createPool();
   void _destroyPool();

   VkQueryPool mPool;
   U64 mSlotFrame[SlotCount];   ///< Frame each slot's query ran in.
   S32 mLatest;                  ///< Slot of the last ended query, or -1.
   S32 mActive;                  ///< Slot running now, or -1.
};

/// A fence on the frame it was issued in: processed once the GPU has
/// finished that frame's submit. The canvas uses these to keep the CPU at
/// most $pref::Video::defaultFenceCount frames ahead of the GPU.
class GFXVulkanFence : public GFXFence
{
public:
   explicit GFXVulkanFence(GFXDevice* device) : GFXFence(device), mFrame(0), mIssued(false) {}

   void issue() override;
   FenceStatus getStatus() const override;
   void block() override;

   // Holds no Vulkan objects.
   void zombify() override {}
   void resurrect() override {}
   const String describeSelf() const override { return String::ToString(" Vulkan fence on frame %llu", (unsigned long long)mFrame); }

private:
   U64 mFrame;    ///< Frame recorded (or last submitted) when issued.
   bool mIssued;
};

#endif
