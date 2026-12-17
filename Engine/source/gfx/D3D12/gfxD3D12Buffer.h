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

#ifndef _GFXD3D12BUFFER_H_
#define _GFXD3D12BUFFER_H_

#include "gfx/gfxVertexBuffer.h"
#include "gfx/gfxPrimitiveBuffer.h"

struct ID3D12Resource;

/// The GPU side of a vertex or index buffer.
///
/// Volatile buffers (written and drawn once) live in the frame's upload
/// memory: every lock gets fresh memory, so draws already recorded keep
/// theirs. Static, dynamic and immutable buffers are default-heap buffers:
/// a lock hands out upload memory for the locked range, and unlock records
/// the copy into the buffer between two barriers, so it lands in order with
/// the draws around it. Locked memory starts uninitialized, as on D3D11.
class GFXD3D12BufferStorage
{
public:
   GFXD3D12BufferStorage(GFXBufferType type, U32 size, U32 readState, const wchar_t* name);
   ~GFXD3D12BufferStorage();

   /// Memory for bytes [start, end) of the buffer.
   void* lock(U32 start, U32 end);
   void unlock();
   bool isLocked() const { return mLocked; }
   /// Puts the buffer in the device's addressable memory (before any lock),
   /// for compute shaders to write by address. False when there is none.
   bool makeAddressable();
   /// The address shaders use; 0 unless addressable.
   U64 getShaderAddress() const { return mShaderAddress; }

   /// Where draws read the buffer; 0 when it holds nothing yet.
   U64 getGpuAddress() const { return mGpuAddress; }
   U32 getSize() const { return mSize; }
   /// Bytes a view may cover: the whole buffer, or a volatile buffer's last lock.
   U32 getViewSize() const { return mViewSize; }
   /// A draw reads the buffer: a buffer in COMMON is promoted to its read
   /// state, which a later copy in the same command list must leave by a barrier.
   void noteRead();
   /// Before a draw: a volatile buffer locked in the other frame slot is
   /// copied into this slot's upload memory (D3D11 keeps volatile contents
   /// until the next lock). False when there is nothing valid to draw.
   bool prepareForDraw();

private:
   bool _createDefaultBuffer();
   void _transition(U32 to);
   /// mState as it is in the open command list.
   U32 _currentState();

   GFXBufferType mType;
   U32 mSize;
   U32 mReadState;            ///< D3D12_RESOURCE_STATES draws read it in
   U32 mState;                ///< the state recorded last
   U64 mStateSerial;          ///< command list mState was recorded in (GFXD3D12Device::getListSerial)
   const wchar_t* mName;
   ID3D12Resource* mBuffer;   ///< default heap; NULL for volatile
   U64 mGpuAddress;
   U32 mViewSize;
   bool mArena;               ///< part of the device's arena (mBuffer is the chunk, not ours)
   U32 mArenaChunk;
   U32 mArenaOffset;
   U32 mArenaSize;
   U64 mShaderAddress;

   bool mLocked;
   U32 mLockStart;
   U32 mLockEnd;
   ID3D12Resource* mLockUpload;   ///< upload page the lock memory is in
   U8* mVolatileCpu;              ///< a volatile buffer's memory, from its start
   U32 mVolatileSlot;             ///< frame slot and epoch it was taken in
   U64 mVolatileEpoch;
   U64 mLockUploadOffset;
};

class GFXD3D12VertexBuffer : public GFXVertexBuffer
{
public:
   GFXD3D12VertexBuffer(GFXDevice* device, U32 numVerts, const GFXVertexFormat* vertexFormat,
                        U32 vertexSize, GFXBufferType bufferType, void* data);

   void lock(U32 vertexStart, U32 vertexEnd, void** vertexPtr) override;
   void unlock() override;
   void prepare() override {}

   void zombify() override {}
   void resurrect() override {}

   U64 getGpuAddress() const { return mStorage.getGpuAddress(); }
   U32 getByteSize() const { return mStorage.getViewSize(); }
   void noteRead() { mStorage.noteRead(); }
   bool prepareForDraw() { return mStorage.prepareForDraw(); }
   bool makeAddressable() { return mStorage.makeAddressable(); }
   U64 getDeviceAddress() const override { return mStorage.getShaderAddress(); }

private:
   GFXD3D12BufferStorage mStorage;
};

/// Index buffer, 16-bit indices.
class GFXD3D12PrimitiveBuffer : public GFXPrimitiveBuffer
{
public:
   GFXD3D12PrimitiveBuffer(GFXDevice* device, U32 indexCount, U32 primitiveCount,
                           GFXBufferType bufferType, void* data);

   void lock(U32 indexStart, U32 indexEnd, void** indexPtr) override;
   void unlock() override;
   void prepare() override;

   void zombify() override {}
   void resurrect() override {}

   U64 getGpuAddress() const { return mStorage.getGpuAddress(); }
   U32 getByteSize() const { return mStorage.getViewSize(); }
   void noteRead() { mStorage.noteRead(); }
   bool prepareForDraw() { return mStorage.prepareForDraw(); }

private:
   GFXD3D12BufferStorage mStorage;
};

#endif // _GFXD3D12BUFFER_H_
