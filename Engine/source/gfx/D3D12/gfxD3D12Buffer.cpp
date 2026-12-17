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
#include "gfx/D3D12/gfxD3D12Api.h"
#include "gfx/D3D12/gfxD3D12Buffer.h"
#include "console/console.h"

//-----------------------------------------------------------------------------
// GFXD3D12BufferStorage
//-----------------------------------------------------------------------------

GFXD3D12BufferStorage::GFXD3D12BufferStorage(GFXBufferType type, U32 size, U32 readState, const wchar_t* name)
   : mType(type),
     mSize(size),
     mReadState(readState),
     mState(D3D12_RESOURCE_STATE_COMMON),
     mStateSerial(0),
     mName(name),
     mBuffer(NULL),
     mGpuAddress(0),
     mViewSize(size),
     mArena(false),
     mArenaChunk(0),
     mArenaOffset(0),
     mArenaSize(0),
     mShaderAddress(0),
     mLocked(false),
     mLockStart(0),
     mLockEnd(0),
     mLockUpload(NULL),
     mVolatileCpu(NULL),
     mVolatileSlot(0),
     mVolatileEpoch(0),
     mLockUploadOffset(0)
{
}

GFXD3D12BufferStorage::~GFXD3D12BufferStorage()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (mArena)
   {
      if (device)
      {
         GFXD3D12Device::ArenaAlloc alloc = { mArenaChunk, mArenaOffset, mArenaSize };
         device->freeArena(alloc);
      }
      mBuffer = NULL;
   }
   if (mBuffer)
   {
      // Draws recorded this frame or the last may still read it.
      if (device)
         device->releaseLater(mBuffer);
      else
         mBuffer->Release();
      mBuffer = NULL;
   }
}

bool GFXD3D12BufferStorage::makeAddressable()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (mBuffer || mArena || mType == GFXBufferTypeVolatile || !device)
      return false;
   GFXD3D12Device::ArenaAlloc alloc;
   if (!device->allocArena(mSize, alloc))
      return false;
   mArena = true;
   mArenaChunk = alloc.chunk;
   mArenaOffset = alloc.offset;
   mArenaSize = alloc.size;
   mBuffer = device->getArenaResource(alloc.chunk);
   mGpuAddress = device->getArenaGpuAddress(alloc);
   mShaderAddress = device->getArenaShaderAddress(alloc);
   return true;
}

bool GFXD3D12BufferStorage::_createDefaultBuffer()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || !mSize)
      return false;

   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   D3D12_RESOURCE_DESC desc = {};
   desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width = (mSize + 3) & ~3u;
   desc.Height = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if (!D3D12_CHECK(device->getD3DDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                                     D3D12_RESOURCE_STATE_COMMON, NULL,
                                                                     IID_PPV_ARGS(&mBuffer))))
      return false;
   mBuffer->SetName(mName);
   mState = D3D12_RESOURCE_STATE_COMMON;
   mGpuAddress = mBuffer->GetGPUVirtualAddress();
   return true;
}

U32 GFXD3D12BufferStorage::_currentState()
{
   // Buffers decay to COMMON when the command list that used them finishes.
   const U64 serial = GFXD3D12Device::getInstance()->getListSerial();
   if (mStateSerial != serial)
   {
      mState = D3D12_RESOURCE_STATE_COMMON;
      mStateSerial = serial;
   }
   return mState;
}

void GFXD3D12BufferStorage::_transition(U32 to)
{
   const U32 from = _currentState();
   if (from == to)
      return;
   // COMMON is promoted to a copy destination by the copy itself.
   if (!(from == D3D12_RESOURCE_STATE_COMMON && to == D3D12_RESOURCE_STATE_COPY_DEST))
   {
      D3D12_RESOURCE_BARRIER barrier = d3d12Transition(mBuffer, (D3D12_RESOURCE_STATES)from, (D3D12_RESOURCE_STATES)to);
      GFXD3D12Device::getInstance()->getCommandList()->ResourceBarrier(1, &barrier);
   }
   mState = to;
}

bool GFXD3D12BufferStorage::prepareForDraw()
{
   if (mType != GFXBufferTypeVolatile)
      return mGpuAddress != 0;
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || !mVolatileCpu || device->getSlotEpoch(mVolatileSlot) != mVolatileEpoch)
      return false;
   const U32 slot = device->getFrameSlot();
   if (mVolatileSlot == slot)
      return true;

   // The other slot is recycled once its frame is done, which may be before
   // this one's is: take a copy here.
   GFXD3D12Device::UploadAlloc upload;
   if (!device->allocUpload(mViewSize, 16, upload))
      return false;
   dMemcpy(upload.cpu, mVolatileCpu, mViewSize);
   mVolatileCpu = upload.cpu;
   mGpuAddress = upload.gpu;
   mVolatileSlot = slot;
   mVolatileEpoch = device->getSlotEpoch(slot);
   return true;
}

void GFXD3D12BufferStorage::noteRead()
{
   // The arena's state is the device's (draws move it to the read state).
   if (mBuffer && !mArena && _currentState() == D3D12_RESOURCE_STATE_COMMON)
      mState = mReadState;
}

void* GFXD3D12BufferStorage::lock(U32 start, U32 end)
{
   AssertFatal(!mLocked, "GFXD3D12BufferStorage::lock - already locked");
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || end <= start || end > mSize)
      return NULL;

   // Before taking memory: a load with no present for a while reuses its
   // upload memory here (never between a volatile lock and its draw).
   if (mType != GFXBufferTypeVolatile)
      device->maybeFlushUploads();

   // A volatile buffer's draws read the upload memory itself, so it covers
   // the buffer from its start: a view can't begin before the memory does.
   const bool isVolatile = mType == GFXBufferTypeVolatile;
   const U32 allocStart = isVolatile ? 0 : start;
   GFXD3D12Device::UploadAlloc upload;
   if (!device->allocUpload(end - allocStart, 16, upload))
      return NULL;

   mLocked = true;
   mLockStart = start;
   mLockEnd = end;
   mLockUpload = upload.resource;
   mLockUploadOffset = upload.offset;

   if (isVolatile)
   {
      mGpuAddress = upload.gpu;
      mViewSize = end;
      mVolatileCpu = upload.cpu;
      mVolatileSlot = device->getFrameSlot();
      mVolatileEpoch = device->getSlotEpoch(mVolatileSlot);
      device->noteVolatileUpload();
      return upload.cpu + start;
   }
   return upload.cpu;
}

void GFXD3D12BufferStorage::unlock()
{
   AssertFatal(mLocked, "GFXD3D12BufferStorage::unlock - not locked");
   mLocked = false;
   if (mType == GFXBufferTypeVolatile)
      return;

   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || !device->getCommandList())
      return;
   if (!mBuffer && !_createDefaultBuffer())
      return;

   if (mArena)
   {
      device->setArenaState(D3D12_RESOURCE_STATE_COPY_DEST);
      device->getCommandList()->CopyBufferRegion(mBuffer, mArenaOffset + mLockStart, mLockUpload, mLockUploadOffset,
                                                 mLockEnd - mLockStart);
      return;
   }
   _transition(D3D12_RESOURCE_STATE_COPY_DEST);
   device->getCommandList()->CopyBufferRegion(mBuffer, mLockStart, mLockUpload, mLockUploadOffset, mLockEnd - mLockStart);
   _transition(mReadState);
}

//-----------------------------------------------------------------------------
// GFXD3D12VertexBuffer
//-----------------------------------------------------------------------------

GFXD3D12VertexBuffer::GFXD3D12VertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                                           U32 vertexSize, GFXBufferType bufferType, void* data)
   : GFXVertexBuffer(device, numVerts, vertexFormat, vertexSize, bufferType),
     mStorage(bufferType, numVerts * vertexSize, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, L"Torque vertex buffer")
{
   mVolatileStart = 0;
   if (data && numVerts && vertexSize)
   {
      void* dst = NULL;
      lock(0, numVerts, &dst);
      if (dst)
         dMemcpy(dst, data, numVerts * vertexSize);
      unlock();
   }
}

void GFXD3D12VertexBuffer::lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr)
{
   AssertFatal(!isLocked, "GFXD3D12VertexBuffer::lock - already locked");
   if (vertexEnd == 0 || vertexEnd > mNumVerts)
      vertexEnd = mNumVerts;
   AssertFatal(vertexStart <= vertexEnd, "GFXD3D12VertexBuffer::lock - bad range");

   lockedVertexStart = vertexStart;
   lockedVertexEnd = vertexEnd;
   isLocked = true;
   *vertexPtr = mStorage.lock(vertexStart * mVertexSize, vertexEnd * mVertexSize);
   lockedVertexPtr = *vertexPtr;
   if (!*vertexPtr)
      isLocked = false;
}

void GFXD3D12VertexBuffer::unlock()
{
   if (!isLocked)
      return;
   mStorage.unlock();
   isLocked = false;
   lockedVertexStart = 0;
   lockedVertexEnd = 0;
   lockedVertexPtr = NULL;
}

//-----------------------------------------------------------------------------
// GFXD3D12PrimitiveBuffer
//-----------------------------------------------------------------------------

GFXD3D12PrimitiveBuffer::GFXD3D12PrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount,
                                                 GFXBufferType bufferType, void* data)
   : GFXPrimitiveBuffer(device, indexCount, primitiveCount, bufferType),
     mStorage(bufferType, indexCount * sizeof(U16), D3D12_RESOURCE_STATE_INDEX_BUFFER, L"Torque index buffer")
{
   mVolatileStart = 0;
   if (data && indexCount)
   {
      void* dst = NULL;
      lock(0, indexCount, &dst);
      if (dst)
         dMemcpy(dst, data, indexCount * sizeof(U16));
      unlock();
   }
}

void GFXD3D12PrimitiveBuffer::lock(U32 indexStart, U32 indexEnd, void** indexPtr)
{
   if (indexEnd == 0 || indexEnd > mIndexCount)
      indexEnd = mIndexCount;
   AssertFatal(indexStart <= indexEnd, "GFXD3D12PrimitiveBuffer::lock - bad range");
   *indexPtr = mStorage.lock(indexStart * sizeof(U16), indexEnd * sizeof(U16));
}

void GFXD3D12PrimitiveBuffer::unlock()
{
   if (mStorage.isLocked())
      mStorage.unlock();
}

void GFXD3D12PrimitiveBuffer::prepare()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (device)
      device->setIndexBuffer(this);
}
