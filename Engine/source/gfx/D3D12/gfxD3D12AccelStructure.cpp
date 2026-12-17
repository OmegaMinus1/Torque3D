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
#include "gfx/D3D12/gfxD3D12AccelStructure.h"
#include "gfx/D3D12/gfxD3D12Api.h"
#include "console/console.h"
#include <chrono>
#include <algorithm>

// DXR (inline ray queries only): the structures behind the GFXDevice
// acceleration structure API, as gfxVulkanAccelStructure.cpp does it on
// Vulkan. Builds are recorded into the frame's command list; a global UAV
// barrier orders bottom-level builds before top-level ones, and those before
// the shaders that trace them. Structure memory stays in the
// RAYTRACING_ACCELERATION_STRUCTURE state for good.

static const U32 kCompactionQueries = 1024;
static const U64 kMinScratch = 4ull << 20;
static const U64 kAlign = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT;

static F32 msSince(std::chrono::steady_clock::time_point start)
{
   return std::chrono::duration<F32, std::milli>(std::chrono::steady_clock::now() - start).count();
}

static ID3D12Resource* createBuffer(ID3D12Device* device, D3D12_HEAP_TYPE heapType, U64 size, bool uav,
                                    D3D12_RESOURCE_STATES state, const wchar_t* name)
{
   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = heapType;
   D3D12_RESOURCE_DESC desc = {};
   desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width = size;
   desc.Height = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   desc.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
   ID3D12Resource* resource = NULL;
   if (!D3D12_CHECK(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL,
                                                    IID_PPV_ARGS(&resource))))
      return NULL;
   resource->SetName(name);
   return resource;
}

//-----------------------------------------------------------------------------
// GFXD3D12AccelStructure
//-----------------------------------------------------------------------------

GFXD3D12AccelStructure::GFXD3D12AccelStructure(Level level)
   : mLevel(level),
     mPrimitiveCount(0),
     mAllowUpdate(false),
     mUpdateScratch(0),
     mBuildScratch(0),
     mTopCurrent(-1)
{
   dMemset(&mBottom, 0, sizeof(mBottom));
   dMemset(mTop, 0, sizeof(mTop));
}

GFXD3D12AccelStructure::~GFXD3D12AccelStructure()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device)
      return;
   if (mLevel == Bottom)
   {
      if (mBottom.size)
         device->onAccelMemory(true, -(S64)mBottom.size, -1);
      device->freeAccel(mBottom);
      return;
   }
   for (U32 i = 0; i < GFXD3D12Device::FramesInFlight; i++)
   {
      device->onAccelMemory(false, -(S64)mTop[i].size, 0);
      device->releaseLater(mTop[i].storage);
   }
}

U64 GFXD3D12AccelStructure::getMemorySize() const
{
   if (mLevel == Bottom)
      return mBottom.size;
   U64 total = 0;
   for (U32 i = 0; i < GFXD3D12Device::FramesInFlight; i++)
      total += mTop[i].size;
   return total;
}

const String GFXD3D12AccelStructure::describeSelf() const
{
   return String::ToString("%s-level, %u %s, %llu bytes", mLevel == Bottom ? "bottom" : "top", mPrimitiveCount,
                           mLevel == Bottom ? "triangles" : "instances", (unsigned long long)getMemorySize());
}

U64 GFXD3D12AccelStructure::getGpuAddress() const
{
   if (mLevel == Bottom)
      return mBottom.gpu;
   return mTopCurrent >= 0 ? mTop[mTopCurrent].gpu : 0;
}

//-----------------------------------------------------------------------------
// Device: memory, set-up and per frame
//-----------------------------------------------------------------------------

bool GFXD3D12Device::allocAccel(U64 size, AccelAlloc& out)
{
   dMemset(&out, 0, sizeof(out));
   size = (size + kAlign - 1) & ~(kAlign - 1);
   if (!size || size > 0x80000000ull)
      return false;
   for (U32 c = 0; c < mAccelPool.size(); c++)
   {
      Vector<ArenaRange>& free = mAccelPool[c].free;
      for (U32 i = 0; i < free.size(); i++)
      {
         if (free[i].size < size)
            continue;
         out.chunk = c;
         out.offset = free[i].offset;
         out.size = (U32)size;
         out.gpu = mAccelPool[c].gpu + out.offset;
         free[i].offset += (U32)size;
         free[i].size -= (U32)size;
         if (!free[i].size)
            free.erase(i);
         return true;
      }
   }

   // A new chunk; a big structure gets one of its own size.
   AccelChunk chunk;
   chunk.size = (U32)std::max<U64>((U64)AccelChunkBytes, (size + 0xFFFF) & ~0xFFFFull);
   chunk.resource = createBuffer(mD3DDevice, D3D12_HEAP_TYPE_DEFAULT, chunk.size, true,
                                 D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                 L"Torque acceleration structures");
   if (!chunk.resource)
      return false;
   chunk.gpu = chunk.resource->GetGPUVirtualAddress();
   if (size < chunk.size)
   {
      ArenaRange rest = { (U32)size, chunk.size - (U32)size };
      chunk.free.push_back(rest);
   }
   mAccelPool.push_back(chunk);
   out.chunk = mAccelPool.size() - 1;
   out.offset = 0;
   out.size = (U32)size;
   out.gpu = chunk.gpu;
   return true;
}

void GFXD3D12Device::freeAccel(const AccelAlloc& alloc)
{
   if (!alloc.size || alloc.chunk >= mAccelPool.size())
      return;
   AccelFree f = { alloc, mFrameSlot, mSlotEpoch[mFrameSlot] };
   mAccelPending.push_back(f);
}

void GFXD3D12Device::onAccelMemory(bool bottom, S64 bytesDelta, S32 countDelta)
{
   if (bottom)
   {
      mAccelStats.bottomBytes = (U64)std::max<S64>((S64)0, (S64)mAccelStats.bottomBytes + bytesDelta);
      mAccelStats.bottomCount = (U32)std::max<S32>((S32)0, (S32)mAccelStats.bottomCount + countDelta);
   }
   else
      mAccelStats.topBytes = (U64)std::max<S64>((S64)0, (S64)mAccelStats.topBytes + bytesDelta);
}

void GFXD3D12Device::_createAccel()
{
   if (!mRayTracingCaps.accelerationStructures)
      return;
   if (FAILED(mD3DDevice->QueryInterface(IID_PPV_ARGS(&mDevice5))) ||
       FAILED(mCmdList->QueryInterface(IID_PPV_ARGS(&mCmdList4))))
   {
      Con::errorf("D3D12: the device reports ray tracing but has no ID3D12Device5: ray tracing is off");
      d3d12Release(mDevice5);
      d3d12Release(mCmdList4);
      mRayTracingCaps.accelerationStructures = false;
      mRayTracingCaps.rayQuery = false;
      return;
   }

   // Compacted sizes: each build writes its own into the default buffer;
   // the list copies them to the readback buffer before it closes.
   mCompactInfo = createBuffer(mD3DDevice, D3D12_HEAP_TYPE_DEFAULT, kCompactionQueries * sizeof(U64), true,
                               D3D12_RESOURCE_STATE_COMMON, L"Torque compacted sizes");
   mCompactReadback = createBuffer(mD3DDevice, D3D12_HEAP_TYPE_READBACK, kCompactionQueries * sizeof(U64), false,
                                   D3D12_RESOURCE_STATE_COPY_DEST, L"Torque compacted sizes (readback)");
   void* mapped = NULL;
   if (mCompactInfo && mCompactReadback && SUCCEEDED(mCompactReadback->Map(0, NULL, &mapped)))
   {
      mCompactMapped = (const U64*)mapped;
      mCompactFree.reserve(kCompactionQueries);
      for (S32 i = kCompactionQueries - 1; i >= 0; i--)
         mCompactFree.push_back((U32)i);
   }

   // Shaders that declare a structure always have one bound.
   mEmptyTop = createTopAccel();
   buildTopAccel(mEmptyTop, NULL, 0);
}

void GFXD3D12Device::_destroyAccel()
{
   for (U32 i = 0; i < MaxAccelUnits; i++)
      mAccelUnits[i] = NULL;
   mEmptyTop = NULL;
   mPendingCompactions.clear();
   mAccelPending.clear();
   for (U32 i = 0; i < mAccelPool.size(); i++)
      d3d12Release(mAccelPool[i].resource);
   mAccelPool.clear();
   for (U32 i = 0; i < FramesInFlight; i++)
   {
      d3d12Release(mScratch[i].buffer);
      mScratch[i].size = mScratch[i].used = 0;
   }
   if (mCompactReadback && mCompactMapped)
      mCompactReadback->Unmap(0, NULL);
   mCompactMapped = NULL;
   d3d12Release(mCompactReadback);
   d3d12Release(mCompactInfo);
   mCompactFree.clear();
   d3d12Release(mCmdList4);
   d3d12Release(mDevice5);
}

void GFXD3D12Device::_recycleAccel(U32 slot)
{
   mScratch[slot].used = 0;
   for (U32 p = 0; p < mAccelPending.size(); )
   {
      const AccelFree& f = mAccelPending[p];
      if (f.slot != slot || mSlotEpoch[slot] <= f.epoch)
      {
         p++;
         continue;
      }
      Vector<ArenaRange>& free = mAccelPool[f.alloc.chunk].free;
      U32 i = 0;
      while (i < free.size() && free[i].offset < f.alloc.offset)
         i++;
      ArenaRange r = { f.alloc.offset, f.alloc.size };
      free.insert(i, r);
      if (i + 1 < free.size() && free[i].offset + free[i].size == free[i + 1].offset)
      {
         free[i].size += free[i + 1].size;
         free.erase(i + 1);
      }
      if (i > 0 && free[i - 1].offset + free[i - 1].size == free[i].offset)
      {
         free[i - 1].size += free[i].size;
         free.erase(i);
      }
      mAccelPending.erase(p);
   }
}

void GFXD3D12Device::_beginAccelFrame()
{
   if (!mRayTracingCaps.accelerationStructures || !mCmdListOpen)
      return;

   // The previous frame's counters become the reported ones.
   mAccelStats.bottomBuildsLastFrame = mAccelFrameStats.bottomBuildsLastFrame;
   mAccelStats.topInstancesLastFrame = mAccelFrameStats.topInstancesLastFrame;
   mAccelStats.buildCpuMsLastFrame = mAccelFrameStats.buildCpuMsLastFrame;
   mAccelFrameStats = AccelStats();

   // Compact bottom-level structures whose builds have completed. Top-level
   // structures built from now on point at the compacted copies; the
   // originals go once this frame completes.
   const U64 completed = mFence ? mFence->GetCompletedValue() : 0;
   bool copied = false;
   for (S32 i = 0; i < mPendingCompactions.size(); i++)
   {
      PendingCompaction& pending = mPendingCompactions[i];
      if (pending.fence > completed)
         continue;

      GFXD3D12AccelStructure* accel = static_cast<GFXD3D12AccelStructure*>(pending.accel.getPointer());
      const U64 compacted = mCompactMapped ? mCompactMapped[pending.query] : 0;
      mCompactFree.push_back(pending.query);

      // Nothing to gain if the structure is the last reference (it's going).
      AccelAlloc smaller;
      if (compacted > 0 && compacted + kAlign <= accel->mBottom.size && accel->getRefCount() > 1 &&
          allocAccel(compacted, smaller))
      {
         mCmdList4->CopyRaytracingAccelerationStructure(smaller.gpu, accel->mBottom.gpu,
                                                        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
         copied = true;
         const S64 saved = (S64)accel->mBottom.size - (S64)smaller.size;
         mAccelStats.compactionSaved += saved;
         onAccelMemory(true, -saved, 0);
         freeAccel(accel->mBottom);
         accel->mBottom = smaller;
         accel->bumpVersion();
      }
      mPendingCompactions.erase(i);
      i--;
   }
   if (copied)
      _accelBarrier();
}

void GFXD3D12Device::_flushAccelReadback()
{
   // Called as the list closes: the compacted sizes its builds wrote.
   if (!mCompactCopyPending || !mCompactInfo || !mCompactReadback)
      return;
   mCompactCopyPending = false;
   D3D12_RESOURCE_BARRIER b = d3d12Transition(mCompactInfo, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                              D3D12_RESOURCE_STATE_COPY_SOURCE);
   mCmdList->ResourceBarrier(1, &b);
   mCmdList->CopyBufferRegion(mCompactReadback, 0, mCompactInfo, 0, kCompactionQueries * sizeof(U64));
   // It decays to COMMON when the list completes.
}

U64 GFXD3D12Device::_allocScratch(U64 size)
{
   ScratchSlot& s = mScratch[mFrameSlot];
   U64 offset = (s.used + kAlign - 1) & ~(kAlign - 1);
   if (!s.buffer || offset + size > s.size)
   {
      // Builds already recorded keep using the old buffer until this frame
      // completes; later ones start on the new one.
      if (s.buffer)
      {
         releaseLater(s.buffer);
         s.buffer = NULL;
         mAccelStats.scratchBytes -= std::min<U64>(mAccelStats.scratchBytes, s.size);
      }
      U64 bytes = kMinScratch;
      while (bytes < size + kAlign)
         bytes *= 2;
      s.buffer = createBuffer(mD3DDevice, D3D12_HEAP_TYPE_DEFAULT, bytes, true, D3D12_RESOURCE_STATE_COMMON,
                              L"Torque acceleration structure scratch");
      if (!s.buffer)
      {
         s.size = s.used = 0;
         return 0;
      }
      s.size = bytes;
      s.gpu = s.buffer->GetGPUVirtualAddress();
      s.serial = 0;
      mAccelStats.scratchBytes += bytes;
      offset = 0;
   }
   // Buffers start every list in COMMON; builds want unordered access.
   if (s.serial != mListSerial)
   {
      D3D12_RESOURCE_BARRIER b = d3d12Transition(s.buffer, D3D12_RESOURCE_STATE_COMMON,
                                                 D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
      mCmdList->ResourceBarrier(1, &b);
      s.serial = mListSerial;
   }
   s.used = offset + size;
   return s.gpu + offset;
}

void GFXD3D12Device::_accelBarrier()
{
   D3D12_RESOURCE_BARRIER b = {};
   b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
   b.UAV.pResource = NULL;
   mCmdList->ResourceBarrier(1, &b);
}

U64 GFXD3D12Device::shaderAddressToGpu(U64 address)
{
   // A shader address names a persistent raw view (high word) and an offset.
   const U32 view = (U32)(address >> 32) & 0x7FFFFFFFu;
   const U64 offset = address & 0xFFFFFFFFull;
   if (!view)
      return 0;
   for (U32 i = 0; i < mArena.size(); i++)
      if ((mArena[i].view & 0x7FFFFFFFu) == view)
         return mArena[i].gpu + offset;
   for (U32 s = 0; s < FramesInFlight; s++)
      for (U32 i = 0; i < mUploadPages[s].size(); i++)
         if ((mUploadPages[s][i].view & 0x7FFFFFFFu) == view)
            return mUploadPages[s][i].gpu + offset;
   return 0;
}

U64 GFXD3D12Device::_boundAccelAddress(U32 unit) const
{
   const GFXD3D12AccelStructure* accel =
      unit < MaxAccelUnits ? static_cast<const GFXD3D12AccelStructure*>(mAccelUnits[unit].getPointer()) : NULL;
   U64 address = accel ? accel->getGpuAddress() : 0;
   if (!address && mEmptyTop)
      address = static_cast<const GFXD3D12AccelStructure*>(mEmptyTop.getPointer())->getGpuAddress();
   return address;
}

//-----------------------------------------------------------------------------
// Device: builds and binding
//-----------------------------------------------------------------------------

/// A bottom-level build's inputs: positions and indices copied into upload
/// memory (read as the structure builds, this frame), and the geometry
/// records that point into it.
struct D3D12BottomInput
{
   Vector<D3D12_RAYTRACING_GEOMETRY_DESC> geoms;
   U32 triangles = 0;
   bool readsArena = false;
};

static bool prepareBottomInput(GFXD3D12Device* device, const GFXAccelGeometryDesc* geometries, U32 count,
                               D3D12BottomInput& out)
{
   U64 total = 0;
   Vector<U64> positionOffsets, indexOffsets;
   for (U32 i = 0; i < count; i++)
   {
      positionOffsets.push_back(total);
      if (!geometries[i].positionAddress)
         total += (U64)geometries[i].vertexCount * sizeof(Point3F);
      total = (total + 15) & ~15ull;
      indexOffsets.push_back(total);
      total += (U64)geometries[i].indexCount * sizeof(U32);
      total = (total + 15) & ~15ull;
   }
   if (total == 0)
      return false;

   GFXD3D12Device::UploadAlloc upload;
   if (!device->allocUpload(total, 16, upload))
      return false;

   for (U32 i = 0; i < count; i++)
   {
      const GFXAccelGeometryDesc& desc = geometries[i];
      const U32 prims = desc.indexCount / 3;
      if (!prims || !desc.vertexCount || (!desc.positions && !desc.positionAddress) || !desc.indices)
         continue;

      U64 vertexAddress;
      U32 stride;
      if (desc.positionAddress)
      {
         // Positions a compute shader wrote are read where they lie.
         vertexAddress = device->shaderAddressToGpu(desc.positionAddress);
         if (!vertexAddress)
            return false;
         stride = desc.positionStride;
         out.readsArena = true;
      }
      else
      {
         const U8* src = (const U8*)desc.positions;
         U8* dst = upload.cpu + positionOffsets[i];
         for (U32 v = 0; v < desc.vertexCount; v++)
            dMemcpy(dst + v * sizeof(Point3F), src + (dsize_t)v * desc.positionStride, sizeof(Point3F));
         vertexAddress = upload.gpu + positionOffsets[i];
         stride = sizeof(Point3F);
      }
      dMemcpy(upload.cpu + indexOffsets[i], desc.indices, (dsize_t)prims * 3 * sizeof(U32));

      D3D12_RAYTRACING_GEOMETRY_DESC geom = {};
      geom.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
      geom.Flags = desc.opaque ? D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE
                               : D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION;
      D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC& tri = geom.Triangles;
      tri.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
      tri.VertexCount = desc.vertexCount;
      tri.VertexBuffer.StartAddress = vertexAddress;
      tri.VertexBuffer.StrideInBytes = stride;
      tri.IndexFormat = DXGI_FORMAT_R32_UINT;
      tri.IndexCount = prims * 3;
      tri.IndexBuffer = upload.gpu + indexOffsets[i];
      out.geoms.push_back(geom);
      out.triangles += prims;
   }
   return !out.geoms.empty();
}

GFXAccelStructure* GFXD3D12Device::createBottomAccel(const GFXAccelGeometryDesc* geometries, U32 count,
                                                     bool allowCompaction, bool allowUpdate)
{
   if (!mRayTracingCaps.accelerationStructures || !geometries || !count || !mCmdListOpen || smDeviceLost)
      return NULL;
   const auto started = std::chrono::steady_clock::now();
   maybeFlushUploads();

   D3D12BottomInput input;
   if (!prepareBottomInput(this, geometries, count, input))
      return NULL;

   allowCompaction = !allowUpdate && allowCompaction && mCompactMapped && !mCompactFree.empty();
   D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs = {};
   inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
   inputs.Flags = allowUpdate ? (D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE |
                                 D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD)
                              : (D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
                                 (allowCompaction ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION
                                                  : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_NONE));
   inputs.NumDescs = input.geoms.size();
   inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
   inputs.pGeometryDescs = input.geoms.address();

   D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = {};
   mDevice5->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);
   if (!sizes.ResultDataMaxSizeInBytes)
      return NULL;

   GFXD3D12AccelStructure* accel = new GFXD3D12AccelStructure(GFXAccelStructure::Bottom);
   if (!allocAccel(sizes.ResultDataMaxSizeInBytes, accel->mBottom))
   {
      delete accel;
      return NULL;
   }
   accel->mPrimitiveCount = input.triangles;
   accel->mAllowUpdate = allowUpdate;
   accel->mUpdateScratch = sizes.UpdateScratchDataSizeInBytes;
   accel->mBuildScratch = sizes.ScratchDataSizeInBytes;
   onAccelMemory(true, (S64)accel->mBottom.size, 1);

   D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build = {};
   build.Inputs = inputs;
   build.DestAccelerationStructureData = accel->mBottom.gpu;
   build.ScratchAccelerationStructureData = _allocScratch(sizes.ScratchDataSizeInBytes);
   if (!build.ScratchAccelerationStructureData)
      return accel;   // empty, but a valid object; nothing hits it
   if (input.readsArena)
      setArenaState(ArenaReadState);

   if (allowCompaction)
   {
      const U32 query = mCompactFree.last();
      mCompactFree.pop_back();
      if (mCompactInfoSerial != mListSerial)
      {
         D3D12_RESOURCE_BARRIER b = d3d12Transition(mCompactInfo, D3D12_RESOURCE_STATE_COMMON,
                                                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
         mCmdList->ResourceBarrier(1, &b);
         mCompactInfoSerial = mListSerial;
      }
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC post = {};
      post.DestBuffer = mCompactInfo->GetGPUVirtualAddress() + (U64)query * sizeof(U64);
      post.InfoType = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE;
      _accelTimestamp(true);
      mCmdList4->BuildRaytracingAccelerationStructure(&build, 1, &post);
      _accelTimestamp(false);
      mCompactCopyPending = true;

      PendingCompaction pending;
      pending.accel = accel;
      pending.fence = mFenceValue + 1;   // the value this list's frame signals
      pending.query = query;
      mPendingCompactions.push_back(pending);
   }
   else
   {
      _accelTimestamp(true);
      mCmdList4->BuildRaytracingAccelerationStructure(&build, 0, NULL);
      _accelTimestamp(false);
   }

   mAccelFrameStats.bottomBuildsLastFrame++;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
   return accel;
}

bool GFXD3D12Device::updateBottomAccel(GFXAccelStructure* bottom, const GFXAccelGeometryDesc* geometries, U32 count,
                                       bool rebuild)
{
   GFXD3D12AccelStructure* accel = static_cast<GFXD3D12AccelStructure*>(bottom);
   if (!mRayTracingCaps.accelerationStructures || !accel || accel->getLevel() != GFXAccelStructure::Bottom ||
       !accel->mAllowUpdate || !accel->mBottom.size || !geometries || !count || !mCmdListOpen || smDeviceLost)
      return false;
   const auto started = std::chrono::steady_clock::now();

   D3D12BottomInput input;
   if (!prepareBottomInput(this, geometries, count, input) || input.triangles != accel->mPrimitiveCount)
      return false;   // not the geometry it was built from

   D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs = {};
   inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
   inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE |
                  D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
   if (!rebuild)
      inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
   inputs.NumDescs = input.geoms.size();
   inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
   inputs.pGeometryDescs = input.geoms.address();

   D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build = {};
   build.Inputs = inputs;
   build.DestAccelerationStructureData = accel->mBottom.gpu;
   build.SourceAccelerationStructureData = rebuild ? 0 : accel->mBottom.gpu;
   build.ScratchAccelerationStructureData = _allocScratch(rebuild ? accel->mBuildScratch : accel->mUpdateScratch);
   if (!build.ScratchAccelerationStructureData)
      return false;
   if (input.readsArena)
      setArenaState(ArenaReadState);

   // Rays recorded earlier in the list read the structure being rewritten.
   if (mAccelUpdateBarrierSerial != mListSerial)
   {
      mAccelUpdateBarrierSerial = mListSerial;
      _accelBarrier();
   }
   _accelTimestamp(true);
   mCmdList4->BuildRaytracingAccelerationStructure(&build, 0, NULL);
   _accelTimestamp(false);

   mAccelFrameStats.bottomBuildsLastFrame++;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
   return true;
}

GFXAccelStructure* GFXD3D12Device::createTopAccel()
{
   if (!mRayTracingCaps.accelerationStructures)
      return NULL;
   return new GFXD3D12AccelStructure(GFXAccelStructure::Top);
}

void GFXD3D12Device::buildTopAccel(GFXAccelStructure* top, const GFXAccelInstance* instances, U32 count)
{
   GFXD3D12AccelStructure* accel = static_cast<GFXD3D12AccelStructure*>(top);
   if (!accel || accel->getLevel() != GFXAccelStructure::Top || !mCmdListOpen || smDeviceLost)
      return;
   const auto started = std::chrono::steady_clock::now();

   // The slot after the one built last: frames still in flight trace that
   // one (or ones built before it, for a structure rebuilt every frame),
   // never this. A structure kept across frames is traced from its last slot
   // until it is rebuilt.
   const U32 slotIndex = accel->mTopCurrent >= 0 ? (U32)(accel->mTopCurrent + 1) % FramesInFlight : mFrameSlot;
   GFXD3D12AccelStructure::TopSlot& slot = accel->mTop[slotIndex];

   D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs = {};
   inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
   inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
   inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;

   // Grow the slot (doubling) when the instances outgrow it.
   if (!slot.storage || count > slot.capacity)
   {
      U32 capacity = getMax(64U, slot.capacity);
      while (capacity < count)
         capacity *= 2;
      inputs.NumDescs = capacity;
      D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = {};
      mDevice5->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);

      onAccelMemory(false, -(S64)slot.size, 0);
      releaseLater(slot.storage);
      dMemset(&slot, 0, sizeof(slot));
      const U64 bytes = (sizes.ResultDataMaxSizeInBytes + kAlign - 1) & ~(kAlign - 1);
      slot.storage = createBuffer(mD3DDevice, D3D12_HEAP_TYPE_DEFAULT, bytes, true,
                                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                  L"Torque top-level acceleration structure");
      if (!slot.storage)
         return;
      slot.gpu = slot.storage->GetGPUVirtualAddress();
      slot.size = bytes;
      slot.capacity = capacity;
      onAccelMemory(false, (S64)slot.size, 0);
   }

   // Instance records: Torque's MatrixF is row-major with the translation in
   // the last column, the 3x4 layout DXR wants.
   UploadAlloc upload;
   dMemset(&upload, 0, sizeof(upload));
   if (count && !allocUpload((U64)count * sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
                             D3D12_RAYTRACING_INSTANCE_DESCS_BYTE_ALIGNMENT, upload))
      return;
   D3D12_RAYTRACING_INSTANCE_DESC* records = (D3D12_RAYTRACING_INSTANCE_DESC*)upload.cpu;
   for (U32 i = 0; i < count; i++)
   {
      const GFXAccelInstance& in = instances[i];
      const GFXD3D12AccelStructure* bottom = static_cast<const GFXD3D12AccelStructure*>(in.bottom);
      D3D12_RAYTRACING_INSTANCE_DESC rec = {};
      // One record per instance, so InstanceIndex() in shaders is the
      // caller's index; one without a usable BLAS stays inactive (no
      // structure, mask 0).
      if (bottom && bottom->getLevel() == GFXAccelStructure::Bottom && bottom->getGpuAddress())
      {
         const F32* m = in.transform;
         for (U32 r = 0; r < 3; r++)
            for (U32 c = 0; c < 4; c++)
               rec.Transform[r][c] = m[r * 4 + c];
         rec.InstanceID = in.customIndex & 0xFFFFFF;
         rec.InstanceMask = in.mask;
         // Carries the instance's index in the caller's tables, as on Vulkan.
         rec.InstanceContributionToHitGroupIndex = in.hitGroupOffset & 0xFFFFFF;
         // Torque's winding is the opposite of what DXR calls front by
         // default, so facing is flipped (as Vulkan's FLIP_FACING, the same
         // bit): rays hitting a surface from outside see a front face, as
         // the rasteriser does.
         rec.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE |
                     (in.cullDisable ? D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE : 0);
         rec.AccelerationStructure = bottom->getGpuAddress();
      }
      records[i] = rec;
   }

   inputs.NumDescs = count;
   inputs.InstanceDescs = count ? upload.gpu : 0;
   D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = {};
   mDevice5->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);

   D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build = {};
   build.Inputs = inputs;
   build.DestAccelerationStructureData = slot.gpu;
   build.ScratchAccelerationStructureData = _allocScratch(std::max<U64>(sizes.ScratchDataSizeInBytes, kAlign));
   if (!build.ScratchAccelerationStructureData)
      return;

   // Bottom-level builds and compaction copies recorded earlier come first;
   // then every shader that traces it.
   _accelBarrier();
   _accelTimestamp(true);
   mCmdList4->BuildRaytracingAccelerationStructure(&build, 0, NULL);
   _accelTimestamp(false);
   _accelBarrier();

   accel->mTopCurrent = (S32)slotIndex;
   accel->mPrimitiveCount = count;
   mAccelFrameStats.topInstancesLastFrame += count;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
}

void GFXD3D12Device::setAccelStructure(U32 slot, GFXAccelStructure* top)
{
   if (slot >= MaxAccelUnits)
      return;
   if (top && top->getLevel() != GFXAccelStructure::Top)
   {
      Con::errorf("GFXD3D12Device::setAccelStructure - only top-level structures can be bound");
      top = NULL;
   }
   mAccelUnits[slot] = top;
}
