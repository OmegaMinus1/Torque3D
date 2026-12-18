#ifndef GL_FRAMEALLOCATOR_LOCKABLE_HELPER_H
#define GL_FRAMEALLOCATOR_LOCKABLE_HELPER_H

#include "core/frameAllocator.h"
#include "platform/platformMemory.h"

/// Helper class for simulate lock/unlock on gfx buffers using FrameAllocator.
/// A lock bigger than what is left of the frame allocator (32 MB in all)
/// gets a heap block instead, freed at the unlock: a large static buffer,
/// such as a head of strand hair, would otherwise get no memory.
class FrameAllocatorLockableHelper
{
public:
   FrameAllocatorLockableHelper()
      : mFrameAllocatorMark(0),
      mFrameAllocatorPtr(NULL),
      mHeap(false)
#if TORQUE_DEBUG
      , mFrameAllocatorMarkGuard(0)
#endif
   {

   }

   U8* lock(const U32 size)
   {
      AssertFatal(!mFrameAllocatorMark && !mFrameAllocatorPtr, "");
      mFrameAllocatorMark = FrameAllocator::getWaterMark();
      // With room to spare for the alignment padding.
      mHeap = (dsize_t)size + 64 > (dsize_t)FrameAllocator::getHighWaterMark() - FrameAllocator::getWaterMarkBytes();
      mFrameAllocatorPtr = mHeap ? (U8*)dMalloc(size) : (U8*)FrameAllocator::alloc( size );
#if TORQUE_DEBUG
      mFrameAllocatorMarkGuard = FrameAllocator::getWaterMark();
#endif

      return mFrameAllocatorPtr;
   }

   void unlock()
   {
#if TORQUE_DEBUG
      AssertFatal(mFrameAllocatorMarkGuard == FrameAllocator::getWaterMark(), "");
#endif
      if (mHeap)
         dFree(mFrameAllocatorPtr);
      else
         FrameAllocator::setWaterMark(mFrameAllocatorMark);
      mHeap = false;
      mFrameAllocatorMark = 0;
      mFrameAllocatorPtr = NULL;
   }

   U8* getlockedPtr() const { return mFrameAllocatorPtr; }

protected:
   U32 mFrameAllocatorMark;
   U8 *mFrameAllocatorPtr;
   bool mHeap; ///< mFrameAllocatorPtr is a heap block, not the frame allocator's.

#if TORQUE_DEBUG
   U32 mFrameAllocatorMarkGuard;
#endif
};

#endif //GL_FRAMEALLOCATOR_LOCKABLE_HELPER_H
