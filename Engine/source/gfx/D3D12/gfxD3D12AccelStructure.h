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

#ifndef _GFXD3D12ACCELSTRUCTURE_H_
#define _GFXD3D12ACCELSTRUCTURE_H_

#include "gfx/gfxAccelStructure.h"
#include "gfx/D3D12/gfxD3D12Device.h"

/// A DXR acceleration structure. A bottom-level one lives in the device's
/// pool of structure memory (most are a few kilobytes); a top-level one has
/// a buffer per frame in flight, built in turn, as on Vulkan
/// (gfxVulkanAccelStructure.h).
class GFXD3D12AccelStructure : public GFXAccelStructure
{
public:
   GFXD3D12AccelStructure(Level level);
   ~GFXD3D12AccelStructure();

   Level getLevel() const override { return mLevel; }
   U64 getMemorySize() const override;
   U32 getPrimitiveCount() const override { return mPrimitiveCount; }
   const String describeSelf() const override;

   /// What instances and shaders name: the bottom-level structure's memory,
   /// or the top-level slot built last (0 before the first build).
   U64 getGpuAddress() const;
   /// After compaction moved it (top-level structures naming it are rebuilt).
   void bumpVersion() { mVersion++; }

   Level mLevel;
   U32 mPrimitiveCount;

   // Bottom level
   GFXD3D12Device::AccelAlloc mBottom;
   bool mAllowUpdate;
   U64 mUpdateScratch;
   U64 mBuildScratch;

   // Top level
   struct TopSlot
   {
      ID3D12Resource* storage;
      U64 gpu;
      U64 size;
      U32 capacity;     ///< instances it was sized for
   };
   TopSlot mTop[GFXD3D12Device::FramesInFlight];
   S32 mTopCurrent;
};

#endif // _GFXD3D12ACCELSTRUCTURE_H_
