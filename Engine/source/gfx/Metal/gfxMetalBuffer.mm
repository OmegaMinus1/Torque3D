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

// Apple's headers first (gfxMetalNative.h explains).
#include "gfx/Metal/gfxMetalNative.h"

#include "platform/platform.h"
#include "gfx/Metal/gfxMetalBuffer.h"
#include "gfx/Metal/gfxMetalDevice.h"

struct GFXMetalBufferNative
{
   /// Static: the buffer. Volatile and dynamic: this frame's memory.
   id<MTLBuffer> buffer;
   U32 offset = 0;
   U8* ptr = NULL;
};

static GFXMetalDevice* metalDevice()
{
   return static_cast<GFXMetalDevice*>(GFX);
}

GFXMetalBufferStorage::GFXMetalBufferStorage()
   : mNative(new GFXMetalBufferNative()),
     mType(GFXBufferTypeStatic),
     mSize(0),
     mShadow(NULL),
     mShadowDirty(false),
     mLocked(false),
     mFrame(0),
     mLastUsedFrame(0),
     mResident(false)
{
}

GFXMetalBufferStorage::~GFXMetalBufferStorage()
{
   if (mResident && GFX)
      metalDevice()->retireResident((__bridge void*)mNative->buffer);
   delete[] mShadow;
   delete mNative;
}

U64 GFXMetalBufferStorage::getAddress()
{
   if ((mType != GFXBufferTypeStatic && mType != GFXBufferTypeImmutable) || !mNative->buffer)
      return 0;
   if (!mResident)
   {
      metalDevice()->makeResident((__bridge void*)mNative->buffer);
      mResident = true;
   }
   return mNative->buffer.gpuAddress;
}

//-----------------------------------------------------------------------------
// GFXMetalStorageBuffer
//-----------------------------------------------------------------------------

GFXMetalStorageBuffer::GFXMetalStorageBuffer(const void* data, U32 size)
   : mNative(new GFXMetalBufferNative()),
     mSize(size),
     mAddress(0)
{
   id<MTLDevice> device = metalDevice()->getNative()->device;
   // Unified memory: the CPU's copy is the GPU's, there before any work
   // committed after this.
   mNative->buffer = data ? [device newBufferWithBytes:data length:getMax(size, 4U) options:MTLResourceStorageModeShared]
                          : [device newBufferWithLength:getMax(size, 4U) options:MTLResourceStorageModeShared];
   mNative->buffer.label = @"Storage buffer";
   metalDevice()->makeResident((__bridge void*)mNative->buffer);
   mAddress = mNative->buffer.gpuAddress;
}

GFXMetalStorageBuffer::~GFXMetalStorageBuffer()
{
   if (GFX)
      metalDevice()->retireResident((__bridge void*)mNative->buffer);
   delete mNative;
}

const String GFXMetalStorageBuffer::describeSelf() const
{
   return String::ToString("Metal storage buffer (%u bytes)", mSize);
}

void GFXMetalBufferStorage::init(GFXBufferType type, U32 size, const void* data)
{
   mType = type;
   mSize = size;

   if (type == GFXBufferTypeStatic || type == GFXBufferTypeImmutable)
   {
      id<MTLDevice> device = metalDevice()->getNative()->device;
      mNative->buffer = data ? [device newBufferWithBytes:data length:getMax(size, 4U) options:MTLResourceStorageModeShared]
                             : [device newBufferWithLength:getMax(size, 4U) options:MTLResourceStorageModeShared];
      mNative->ptr = (U8*)mNative->buffer.contents;
   }
   else if (type == GFXBufferTypeDynamic)
   {
      mShadow = new U8[getMax(size, 4U)];
      if (data)
         dMemcpy(mShadow, data, size);
      else
         dMemset(mShadow, 0, size);
      mShadowDirty = true;
   }
   else if (data)
   {
      // Volatile with data: as a lock and unlock of all of it.
      dMemcpy(lock(0, size), data, size);
      unlock();
   }
}

void* GFXMetalBufferStorage::lock(U32 start, U32 end)
{
   AssertFatal(!mLocked, "GFXMetalBufferStorage::lock - already locked");
   mLocked = true;
   GFXMetalDevice* device = metalDevice();

   switch (mType)
   {
   case GFXBufferTypeVolatile:
   {
      // Fresh memory every lock, sized for the range asked for.
      GFXMetalTransient memory = GFXMetalAllocTransient(getMax(end, 4U), 16);
      mNative->buffer = memory.buffer;
      mNative->offset = memory.offset;
      mNative->ptr = memory.ptr;
      mFrame = device->getFrameNumber();
      return mNative->ptr + start;
   }

   case GFXBufferTypeDynamic:
      return mShadow + start;

   default:
      // A frame the GPU hasn't finished may read this buffer: write a copy
      // instead, which later frames draw from.
      if (mLastUsedFrame && mLastUsedFrame > device->getCompletedFrame())
      {
         id<MTLBuffer> fresh = [device->getNative()->device newBufferWithLength:mNative->buffer.length
                                                                         options:MTLResourceStorageModeShared];
         dMemcpy(fresh.contents, mNative->ptr, mNative->buffer.length);
         mNative->buffer = fresh;
         mNative->ptr = (U8*)fresh.contents;
         mLastUsedFrame = 0;
      }
      return mNative->ptr + start;
   }
}

void GFXMetalBufferStorage::unlock()
{
   AssertFatal(mLocked, "GFXMetalBufferStorage::unlock - not locked");
   mLocked = false;
   if (mType == GFXBufferTypeDynamic)
      mShadowDirty = true;
}

bool GFXMetalBufferStorage::getBinding(void*& outBuffer, U32& outOffset)
{
   GFXMetalDevice* device = metalDevice();
   const U64 frame = device->getFrameNumber();

   switch (mType)
   {
   case GFXBufferTypeVolatile:
      if (!mNative->buffer)
         return false;
      if (mFrame != frame)
      {
         // Written in an earlier frame (D3D11 keeps the contents until the
         // next lock). That frame's memory is reused only when its slot
         // comes round again, so copy it into this frame's while it lasts.
         if (frame - mFrame >= (U64)GFXMetalFramesInFlight)
            return false;
         GFXMetalTransient fresh = GFXMetalAllocTransient(getMax(mSize, 4U), 16);
         dMemcpy(fresh.ptr, mNative->ptr, mSize);
         mNative->buffer = fresh.buffer;
         mNative->offset = fresh.offset;
         mNative->ptr = fresh.ptr;
         mFrame = frame;
      }
      break;

   case GFXBufferTypeDynamic:
      if (mShadowDirty || !mNative->buffer || mFrame != frame)
      {
         GFXMetalTransient memory = GFXMetalAllocTransient(getMax(mSize, 4U), 16);
         dMemcpy(memory.ptr, mShadow, mSize);
         mNative->buffer = memory.buffer;
         mNative->offset = memory.offset;
         mNative->ptr = memory.ptr;
         mFrame = frame;
         mShadowDirty = false;
      }
      break;

   default:
      if (!mNative->buffer)
         return false;
      mLastUsedFrame = frame;
      break;
   }

   outBuffer = (__bridge void*)mNative->buffer;
   outOffset = mNative->offset;
   return true;
}

//-----------------------------------------------------------------------------

GFXMetalVertexBuffer::GFXMetalVertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                                           U32 vertexSize, GFXBufferType bufferType, void* data)
   : GFXVertexBuffer(device, numVerts, vertexFormat, vertexSize, bufferType)
{
   mStorage.init(bufferType, numVerts * vertexSize, data);
}

void GFXMetalVertexBuffer::lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr)
{
   AssertFatal(mBufferType != GFXBufferTypeVolatile || vertexStart == 0,
               "GFXMetalVertexBuffer::lock - cannot get a subrange of a volatile buffer");
   if (vertexEnd == 0)
      vertexEnd = mNumVerts;
   lockedVertexStart = vertexStart;
   lockedVertexEnd = vertexEnd;
   *vertexPtr = mStorage.lock(vertexStart * mVertexSize, vertexEnd * mVertexSize);
}

void GFXMetalVertexBuffer::unlock()
{
   mStorage.unlock();
   lockedVertexStart = lockedVertexEnd = 0;
}

//-----------------------------------------------------------------------------

GFXMetalPrimitiveBuffer::GFXMetalPrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount,
                                                 GFXBufferType bufferType, void* data)
   : GFXPrimitiveBuffer(device, indexCount, primitiveCount, bufferType)
{
   mStorage.init(bufferType, indexCount * sizeof(U16), data);
}

void GFXMetalPrimitiveBuffer::lock(U32 indexStart, U32 indexEnd, void** indexPtr)
{
   if (indexEnd == 0)
      indexEnd = mIndexCount;
   *indexPtr = mStorage.lock(indexStart * sizeof(U16), indexEnd * sizeof(U16));
}

void GFXMetalPrimitiveBuffer::unlock()
{
   mStorage.unlock();
}

void GFXMetalPrimitiveBuffer::prepare()
{
   // The device reads it from mCurrentPrimitiveBuffer when it draws.
}
