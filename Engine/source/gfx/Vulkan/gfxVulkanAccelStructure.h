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

#ifndef _GFXVULKANACCELSTRUCTURE_H_
#define _GFXVULKANACCELSTRUCTURE_H_

#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/gfxAccelStructure.h"

/// A bottom-level structure is one VkAccelerationStructureKHR, swapped for a
/// compacted copy once its build has finished. A top-level structure keeps
/// one per frame in flight, so it can be rebuilt every frame while earlier
/// frames still trace the previous contents.
class GFXVulkanAccelStructure : public GFXAccelStructure
{
public:
   struct Storage
   {
      VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
      VkBuffer buffer = VK_NULL_HANDLE;
      VmaAllocation allocation = VK_NULL_HANDLE;
      VkDeviceSize size = 0;
      VkDeviceAddress address = 0;
   };

   struct TopSlot
   {
      Storage storage;
      VkBuffer instances = VK_NULL_HANDLE;
      VmaAllocation instanceAllocation = VK_NULL_HANDLE;
      VkAccelerationStructureInstanceKHR* instancePtr = NULL;
      VkDeviceAddress instanceAddress = 0;
      U32 capacity = 0; ///< Instances the storage was sized for.
   };

   explicit GFXVulkanAccelStructure(Level level);
   virtual ~GFXVulkanAccelStructure();

   Level getLevel() const override { return mLevel; }
   U64 getMemorySize() const override;
   U32 getPrimitiveCount() const override { return mPrimitiveCount; }
   const String describeSelf() const override;

   /// The structure shaders should trace: the bottom one, or the top slot
   /// built last.
   VkAccelerationStructureKHR getHandle() const;

   /// Device address of a bottom-level structure, for instance records.
   VkDeviceAddress getAddress() const { return mBottom.address; }

   /// An updatable structure's indices and curve radii, kept from its build:
   /// an update moves only the positions, so only they are sent again.
   struct KeptInput
   {
      VkBuffer buffer = VK_NULL_HANDLE;
      VmaAllocation allocation = VK_NULL_HANDLE;
      Vector<VkDeviceAddress> indices; ///< A geometry's indices (0 where it was skipped).
      Vector<VkDeviceAddress> radii;   ///< Its curve radii.
   };
   KeptInput mKept;

   /// Creates an acceleration structure with its own device-local buffer.
   static bool createStorage(VkAccelerationStructureTypeKHR type, VkDeviceSize size, Storage& out);
   /// Destroys it once the frames in flight are done with it.
   static void releaseStorage(Storage& storage);

private:
   friend class GFXVulkanDevice;

   Level mLevel;
   U32 mPrimitiveCount;
   Storage mBottom;
   bool mAllowUpdate = false;   ///< Built with ALLOW_UPDATE (and no compaction).
   VkDeviceSize mUpdateScratch = 0;
   VkDeviceSize mBuildScratch = 0;
   TopSlot mTop[GFXVulkanDevice::FramesInFlight];
   S32 mTopCurrent; ///< Slot built last, -1 before the first build.
};

#endif // _GFXVULKANACCELSTRUCTURE_H_
