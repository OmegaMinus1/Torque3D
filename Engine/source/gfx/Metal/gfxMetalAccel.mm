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

// Acceleration structures on Metal: bottom-level structures from indexed
// triangle lists, top-level ones from GFXAccelInstance lists, for the inline
// ray queries the HLSL ray tracing shaders make (SPIRV-Cross turns RayQuery
// into Metal's intersection_query).
//
// Metal gives an instance one 32-bit user ID; shaders read the instance's
// InstanceID and hit table index from the row of the device's instance
// table (rtMetalInstances) that ID names. Every top-level build takes
// fresh rows, as the CPU writes them while earlier frames may still read
// the old ones.

#include "gfx/Metal/gfxMetalNative.h"

#include "platform/platform.h"
#include "gfx/Metal/gfxMetalAccel.h"
#include "gfx/Metal/gfxMetalDevice.h"
#include "console/console.h"

#include <chrono>

struct GFXMetalAccelNative
{
   id<MTLAccelerationStructure> structure;

   /// Bottom: what it was built from, for refits and rebuilds.
   MTLPrimitiveAccelerationStructureDescriptor* descriptor;
   NSUInteger buildScratch = 0, refitScratch = 0;
   /// Compaction: the size the GPU wrote, read once the build's frame is done.
   id<MTLBuffer> compactedSize;

   /// Top: the bottom-level structures its instances name (kept alive while
   /// it may be traced), and its rows of the instance table.
   NSArray<id<MTLAccelerationStructure>>* bottoms;
   U32 rowStart = 0, rowCount = 0;
};

static GFXMetalDevice* metalDevice()
{
   return static_cast<GFXMetalDevice*>(GFX);
}

static F32 msSince(const std::chrono::steady_clock::time_point& start)
{
   return std::chrono::duration<F32, std::milli>(std::chrono::steady_clock::now() - start).count();
}

//-----------------------------------------------------------------------------
// GFXMetalAccelStructure
//-----------------------------------------------------------------------------

GFXMetalAccelStructure::GFXMetalAccelStructure(Level level)
   : mLevel(level),
     mPrimitiveCount(0),
     mAllowUpdate(false),
     mNative(new GFXMetalAccelNative())
{
}

GFXMetalAccelStructure::~GFXMetalAccelStructure()
{
   if (GFX)
   {
      GFXMetalDevice* device = metalDevice();
      device->forgetAccel(this);
      if (mNative->structure)
         device->retireResident((__bridge void*)mNative->structure);
      if (mNative->rowCount)
         device->releaseInstanceRows(mNative->rowStart, mNative->rowCount);
   }
   delete mNative;
}

U64 GFXMetalAccelStructure::getMemorySize() const
{
   return mNative->structure ? mNative->structure.size : 0;
}

const String GFXMetalAccelStructure::describeSelf() const
{
   return String::ToString("Metal %s acceleration structure (%u %s, %llu bytes)", mLevel == Bottom ? "bottom" : "top",
                           mPrimitiveCount, mLevel == Bottom ? "triangles" : "instances",
                           (unsigned long long)getMemorySize());
}

//-----------------------------------------------------------------------------
// Device: shared pieces
//-----------------------------------------------------------------------------

void* GFXMetalDevice::_accelEncoder()
{
   GFXMetalNative* native = mNative;
   if (native->accelEncoder)
      return (__bridge void*)native->accelEncoder;
   endRenderPass();
   ensureCommandBuffer();
   GFXMetalEndSideEncoders(native);
   native->accelEncoder = [native->commands accelerationStructureCommandEncoder];
   // After what earlier passes, dispatches and builds did: compute-written
   // positions, and rays still reading structures a build rewrites.
   if (native->fenceUpdated)
      [native->accelEncoder waitForFence:native->addressFence];
   return (__bridge void*)native->accelEncoder;
}

/// A private buffer for a build's scratch; the command buffer keeps it
/// until the build has run.
static id<MTLBuffer> scratchBuffer(GFXMetalNative* native, NSUInteger size)
{
   id<MTLBuffer> scratch = [native->device newBufferWithLength:std::max(size, (NSUInteger)16)
                                                       options:MTLResourceStorageModePrivate];
   scratch.label = @"Acceleration structure scratch";
   return scratch;
}

/// Triangle geometry descriptors for a bottom-level structure: positions
/// and indices copied into frame memory, or positions a compute shader
/// wrote, found by address among the resident buffers.
static NSArray<MTLAccelerationStructureTriangleGeometryDescriptor*>* geometryDescriptors(
   GFXMetalDevice* device, const GFXAccelGeometryDesc* geometries, U32 count, U32& outTriangles)
{
   NSMutableArray<MTLAccelerationStructureTriangleGeometryDescriptor*>* out = [NSMutableArray arrayWithCapacity:count];
   outTriangles = 0;
   for (U32 g = 0; g < count; g++)
   {
      const GFXAccelGeometryDesc& in = geometries[g];
      if (!in.vertexCount || in.indexCount < 3 || !in.indices || (!in.positions && !in.positionAddress))
         return nil;

      MTLAccelerationStructureTriangleGeometryDescriptor* geo = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
      if (in.positionAddress)
      {
         U64 offset = 0;
         id<MTLBuffer> buffer = (__bridge id<MTLBuffer>)device->findBufferByAddress(in.positionAddress, offset);
         if (!buffer)
         {
            Con::errorf("GFXMetalDevice - no resident buffer holds the positions at 0x%llx",
                        (unsigned long long)in.positionAddress);
            return nil;
         }
         geo.vertexBuffer = buffer;
         geo.vertexBufferOffset = offset;
      }
      else
      {
         // The last position needs only its own 12 bytes.
         const U32 bytes = (in.vertexCount - 1) * in.positionStride + sizeof(Point3F);
         GFXMetalTransient memory = GFXMetalAllocTransient(bytes, 16);
         dMemcpy(memory.ptr, in.positions, bytes);
         geo.vertexBuffer = memory.buffer;
         geo.vertexBufferOffset = memory.offset;
      }
      geo.vertexStride = in.positionStride;
      geo.vertexFormat = MTLAttributeFormatFloat3;

      const U32 triangles = in.indexCount / 3;
      GFXMetalTransient indices = GFXMetalAllocTransient(triangles * 3 * sizeof(U32), 16);
      dMemcpy(indices.ptr, in.indices, triangles * 3 * sizeof(U32));
      geo.indexBuffer = indices.buffer;
      geo.indexBufferOffset = indices.offset;
      geo.indexType = MTLIndexTypeUInt32;
      geo.triangleCount = triangles;
      // Not opaque: ray queries report its hits as candidates (alpha tests).
      geo.opaque = in.opaque;
      [out addObject:geo];
      outTriangles += triangles;
   }
   return out;
}

//-----------------------------------------------------------------------------
// Bottom-level structures
//-----------------------------------------------------------------------------

GFXAccelStructure* GFXMetalDevice::createBottomAccel(const GFXAccelGeometryDesc* geometries, U32 count,
                                                     bool allowCompaction, bool allowUpdate)
{
   if (!mRayTracingCaps.accelerationStructures || !geometries || !count)
      return NULL;
   const auto started = std::chrono::steady_clock::now();

   U32 triangles = 0;
   NSArray<MTLAccelerationStructureTriangleGeometryDescriptor*>* geos =
      geometryDescriptors(this, geometries, count, triangles);
   if (!geos)
      return NULL;

   MTLPrimitiveAccelerationStructureDescriptor* desc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
   desc.geometryDescriptors = geos;
   desc.usage = allowUpdate ? (MTLAccelerationStructureUsageRefit | MTLAccelerationStructureUsagePreferFastBuild)
                            : MTLAccelerationStructureUsageNone;
   allowCompaction = allowCompaction && !allowUpdate;

   id<MTLDevice> device = mNative->device;
   const MTLAccelerationStructureSizes sizes = [device accelerationStructureSizesWithDescriptor:desc];
   id<MTLAccelerationStructure> structure = [device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
   if (!structure)
   {
      Con::errorf("GFXMetalDevice::createBottomAccel - no memory for %llu bytes",
                  (unsigned long long)sizes.accelerationStructureSize);
      return NULL;
   }
   structure.label = @"Bottom-level structure";

   GFXMetalAccelStructure* accel = new GFXMetalAccelStructure(GFXAccelStructure::Bottom);
   accel->registerResourceWithDevice(this);
   GFXMetalAccelNative* native = accel->getNative();
   native->structure = structure;
   native->descriptor = desc;
   native->buildScratch = sizes.buildScratchBufferSize;
   native->refitScratch = sizes.refitScratchBufferSize;
   accel->mPrimitiveCount = triangles;
   accel->mAllowUpdate = allowUpdate;
   makeResident((__bridge void*)structure);

   id<MTLAccelerationStructureCommandEncoder> encoder = (__bridge id<MTLAccelerationStructureCommandEncoder>)_accelEncoder();
   [encoder buildAccelerationStructure:structure descriptor:desc
                         scratchBuffer:scratchBuffer(mNative, sizes.buildScratchBufferSize) scratchBufferOffset:0];
   if (allowCompaction)
   {
      native->compactedSize = [device newBufferWithLength:sizeof(U64) options:MTLResourceStorageModeShared];
      [encoder writeCompactedAccelerationStructureSize:structure toBuffer:native->compactedSize offset:0
                                          sizeDataType:MTLDataTypeULong];
      PendingCompaction pending = { accel, mFrameNumber };
      mPendingCompactions.push_back(pending);
   }

   mAccelStats.bottomCount++;
   mAccelStats.bottomBytes += structure.size;
   mAccelFrameStats.bottomBuildsLastFrame++;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
   return accel;
}

bool GFXMetalDevice::updateBottomAccel(GFXAccelStructure* bottom, const GFXAccelGeometryDesc* geometries, U32 count,
                                       bool rebuild)
{
   GFXMetalAccelStructure* accel = static_cast<GFXMetalAccelStructure*>(bottom);
   if (!mRayTracingCaps.accelerationStructures || !accel || accel->getLevel() != GFXAccelStructure::Bottom ||
       !accel->mAllowUpdate || !geometries || !count)
      return false;
   const auto started = std::chrono::steady_clock::now();
   GFXMetalAccelNative* native = accel->getNative();

   U32 triangles = 0;
   NSArray<MTLAccelerationStructureTriangleGeometryDescriptor*>* geos =
      geometryDescriptors(this, geometries, count, triangles);
   if (!geos || triangles != accel->mPrimitiveCount || geos.count != native->descriptor.geometryDescriptors.count)
      return false; // not the geometry it was built from
   native->descriptor.geometryDescriptors = geos;

   // Rays of earlier work read the structure first: the encoder waits for
   // the address fence, which every pass and dispatch updates.
   id<MTLAccelerationStructureCommandEncoder> encoder = (__bridge id<MTLAccelerationStructureCommandEncoder>)_accelEncoder();
   if (rebuild)
      [encoder buildAccelerationStructure:native->structure descriptor:native->descriptor
                            scratchBuffer:scratchBuffer(mNative, native->buildScratch) scratchBufferOffset:0];
   else
      [encoder refitAccelerationStructure:native->structure descriptor:native->descriptor destination:nil
                            scratchBuffer:scratchBuffer(mNative, native->refitScratch) scratchBufferOffset:0];

   mAccelFrameStats.bottomBuildsLastFrame++;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
   return true;
}

void GFXMetalDevice::forgetAccel(GFXMetalAccelStructure* accel)
{
   for (U32 i = 0; i < mPendingCompactions.size(); i++)
      if (mPendingCompactions[i].accel == accel)
      {
         mPendingCompactions.erase_fast(i);
         break;
      }
   if (accel->getLevel() == GFXAccelStructure::Bottom && accel->getNative()->structure)
   {
      mAccelStats.bottomCount = mAccelStats.bottomCount ? mAccelStats.bottomCount - 1 : 0;
      const U64 bytes = accel->getNative()->structure.size;
      mAccelStats.bottomBytes = mAccelStats.bottomBytes > bytes ? mAccelStats.bottomBytes - bytes : 0;
   }
}

void GFXMetalDevice::_processCompactions()
{
   const U64 completed = getCompletedFrame();
   for (U32 i = 0; i < mPendingCompactions.size();)
   {
      PendingCompaction pending = mPendingCompactions[i];
      if (pending.frame > completed)
      {
         i++;
         continue;
      }
      mPendingCompactions.erase_fast(i);

      GFXMetalAccelStructure* accel = pending.accel;
      GFXMetalAccelNative* native = accel->getNative();
      const U64 size = *(const U64*)native->compactedSize.contents;
      native->compactedSize = nil;
      id<MTLAccelerationStructure> old = native->structure;
      if (!size || size >= old.size)
         continue;
      id<MTLAccelerationStructure> compacted = [mNative->device newAccelerationStructureWithSize:size];
      if (!compacted)
         continue;
      compacted.label = @"Bottom-level structure (compacted)";
      id<MTLAccelerationStructureCommandEncoder> encoder = (__bridge id<MTLAccelerationStructureCommandEncoder>)_accelEncoder();
      [encoder copyAndCompactAccelerationStructure:old toAccelerationStructure:compacted];

      // Top-level structures built before now name the old one, which
      // stays until this frame is done; they build again (getVersion).
      native->structure = compacted;
      makeResident((__bridge void*)compacted);
      retireResident((__bridge void*)old);
      accel->bumpVersion();
      mAccelStats.compactionSaved += old.size - compacted.size;
      mAccelStats.bottomBytes -= std::min<U64>(mAccelStats.bottomBytes, old.size - compacted.size);
   }
}

//-----------------------------------------------------------------------------
// Top-level structures
//-----------------------------------------------------------------------------

GFXAccelStructure* GFXMetalDevice::createTopAccel()
{
   if (!mRayTracingCaps.accelerationStructures)
      return NULL;
   GFXMetalAccelStructure* accel = new GFXMetalAccelStructure(GFXAccelStructure::Top);
   accel->registerResourceWithDevice(this);
   return accel;
}

void GFXMetalDevice::buildTopAccel(GFXAccelStructure* top, const GFXAccelInstance* instances, U32 count)
{
   GFXMetalAccelStructure* accel = static_cast<GFXMetalAccelStructure*>(top);
   if (!mRayTracingCaps.accelerationStructures || !accel || accel->getLevel() != GFXAccelStructure::Top)
      return;
   const auto started = std::chrono::steady_clock::now();
   GFXMetalAccelNative* native = accel->getNative();

   // The bottom-level structures, each once.
   NSMutableArray<id<MTLAccelerationStructure>>* bottoms = [NSMutableArray array];
   NSMapTable<id<MTLAccelerationStructure>, NSNumber*>* indexOf = [NSMapTable strongToStrongObjectsMapTable];
   for (U32 i = 0; i < count; i++)
   {
      GFXMetalAccelStructure* bottom = static_cast<GFXMetalAccelStructure*>(instances[i].bottom);
      if (!bottom || bottom->getLevel() != GFXAccelStructure::Bottom || !bottom->getNative()->structure)
         continue;
      id<MTLAccelerationStructure> structure = bottom->getNative()->structure;
      if (![indexOf objectForKey:structure])
      {
         [indexOf setObject:@(bottoms.count) forKey:structure];
         [bottoms addObject:structure];
      }
   }

   // Fresh rows of the instance table: earlier frames may read the old.
   if (native->rowCount)
      releaseInstanceRows(native->rowStart, native->rowCount);
   native->rowCount = 0;
   const U32 records = bottoms.count ? count : 0;
   if (records)
   {
      native->rowStart = allocInstanceRows(records);
      native->rowCount = records;
   }
   U32* rows = records ? (U32*)mNative->instanceTable.contents + native->rowStart * 2 : NULL;

   // One record per instance, so InstanceIndex() is the caller's index; one
   // without a usable structure is left inactive (mask 0).
   GFXMetalTransient memory = GFXMetalAllocTransient(getMax(records, 1U) * sizeof(MTLAccelerationStructureUserIDInstanceDescriptor), 16);
   MTLAccelerationStructureUserIDInstanceDescriptor* out = (MTLAccelerationStructureUserIDInstanceDescriptor*)memory.ptr;
   for (U32 i = 0; i < records; i++)
   {
      const GFXAccelInstance& in = instances[i];
      MTLAccelerationStructureUserIDInstanceDescriptor& rec = out[i];
      dMemset(&rec, 0, sizeof(rec));
      rec.userID = native->rowStart + i;
      rows[i * 2 + 0] = in.customIndex & 0xFFFFFF;
      rows[i * 2 + 1] = in.hitGroupOffset & 0xFFFFFF;

      GFXMetalAccelStructure* bottom = static_cast<GFXMetalAccelStructure*>(in.bottom);
      NSNumber* index = bottom && bottom->getLevel() == GFXAccelStructure::Bottom && bottom->getNative()->structure
                           ? [indexOf objectForKey:bottom->getNative()->structure] : nil;
      if (!index)
      {
         rec.mask = 0;
         continue;
      }
      rec.accelerationStructureIndex = index.unsignedIntValue;
      // Torque's MatrixF is row-major with the translation in the last
      // column; Metal's packed matrix is four float3 columns.
      const F32* m = in.transform;
      for (U32 c = 0; c < 4; c++)
         for (U32 r = 0; r < 3; r++)
            rec.transformationMatrix.columns[c].elements[r] = m[r * 4 + c];
      rec.mask = in.mask;
      // As on Vulkan (FLIP_FACING) and D3D12 (FRONT_COUNTERCLOCKWISE): rays
      // hitting a surface from outside see a front face, as raster does.
      rec.options = MTLAccelerationStructureInstanceOptionTriangleFrontFacingWindingCounterClockwise;
      if (in.cullDisable)
         rec.options |= MTLAccelerationStructureInstanceOptionDisableTriangleCulling;
   }

   MTLInstanceAccelerationStructureDescriptor* desc = [MTLInstanceAccelerationStructureDescriptor descriptor];
   desc.instancedAccelerationStructures = bottoms;
   desc.instanceCount = records;
   desc.instanceDescriptorBuffer = memory.buffer;
   desc.instanceDescriptorBufferOffset = memory.offset;
   desc.instanceDescriptorStride = sizeof(MTLAccelerationStructureUserIDInstanceDescriptor);
   desc.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeUserID;

   id<MTLDevice> device = mNative->device;
   MTLAccelerationStructureSizes sizes = [device accelerationStructureSizesWithDescriptor:desc];
   sizes.accelerationStructureSize = std::max(sizes.accelerationStructureSize, (NSUInteger)256);
   // Rebuilt in place when it fits: the build waits for the passes before
   // it (the address fence), which trace the old contents.
   if (!native->structure || native->structure.size < sizes.accelerationStructureSize)
   {
      id<MTLAccelerationStructure> structure = [device newAccelerationStructureWithSize:sizes.accelerationStructureSize];
      if (!structure)
         return;
      structure.label = @"Top-level structure";
      if (native->structure)
      {
         mAccelStats.topBytes -= std::min<U64>(mAccelStats.topBytes, native->structure.size);
         retireResident((__bridge void*)native->structure);
      }
      native->structure = structure;
      mAccelStats.topBytes += structure.size;
      makeResident((__bridge void*)structure);
   }
   native->bottoms = bottoms;
   accel->mPrimitiveCount = records;

   // Builds of the bottom-level structures come first, in their own encoder.
   GFXMetalEndSideEncoders(mNative);
   id<MTLAccelerationStructureCommandEncoder> encoder = (__bridge id<MTLAccelerationStructureCommandEncoder>)_accelEncoder();
   [encoder buildAccelerationStructure:native->structure descriptor:desc
                         scratchBuffer:scratchBuffer(mNative, sizes.buildScratchBufferSize) scratchBufferOffset:0];
   GFXMetalEndSideEncoders(mNative);

   mAccelFrameStats.topInstancesLastFrame += records;
   mAccelFrameStats.buildCpuMsLastFrame += msSince(started);
}

void GFXMetalDevice::setAccelStructure(U32 slot, GFXAccelStructure* top)
{
   if (slot >= GFXMetalAccelSlotCount)
      return;
   if (top && top->getLevel() != GFXAccelStructure::Top)
   {
      Con::errorf("GFXMetalDevice::setAccelStructure - only top-level structures can be bound");
      top = NULL;
   }
   mAccelUnits[slot] = top;
}

void* GFXMetalDevice::getBoundAccel(U32 slot)
{
   GFXMetalAccelStructure* accel = slot < GFXMetalAccelSlotCount
                                      ? static_cast<GFXMetalAccelStructure*>(mAccelUnits[slot].getPointer()) : NULL;
   id<MTLAccelerationStructure> structure = accel ? accel->getNative()->structure : nil;
   // An empty one (made with the device) for a slot with none.
   if (!structure && mEmptyTop)
      structure = static_cast<GFXMetalAccelStructure*>(mEmptyTop.getPointer())->getNative()->structure;
   return (__bridge void*)structure;
}

//-----------------------------------------------------------------------------
// Instance table
//-----------------------------------------------------------------------------

U32 GFXMetalDevice::allocInstanceRows(U32 count)
{
   GFXMetalNative* native = mNative;
   // First fit among the free ranges (start, count), kept in order.
   for (size_t i = 0; i < native->freeRows.size(); i++)
   {
      std::pair<U32, U32>& range = native->freeRows[i];
      if (range.second >= count)
      {
         const U32 start = range.first;
         range.first += count;
         range.second -= count;
         if (!range.second)
            native->freeRows.erase(native->freeRows.begin() + i);
         return start;
      }
   }

   // Grow: a new buffer with the old rows; frames in flight keep the old.
   const U32 oldRows = native->instanceTableRows;
   U32 rows = getMax(oldRows * 2, 4096U);
   while (rows - oldRows < count)
      rows *= 2;
   id<MTLBuffer> table = [native->device newBufferWithLength:rows * 2 * sizeof(U32) options:MTLResourceStorageModeShared];
   table.label = @"Ray tracing instance table";
   if (native->instanceTable)
      dMemcpy(table.contents, native->instanceTable.contents, oldRows * 2 * sizeof(U32));
   native->instanceTable = table;
   native->instanceTableRows = rows;
   // The new rows beyond this allocation are free, after any free range
   // that ended at the old end.
   U32 start = oldRows;
   if (!native->freeRows.empty() && native->freeRows.back().first + native->freeRows.back().second == oldRows)
   {
      start = native->freeRows.back().first;
      native->freeRows.pop_back();
   }
   if (rows > start + count)
      native->freeRows.push_back(std::make_pair(start + count, rows - start - count));
   return start;
}

void GFXMetalDevice::releaseInstanceRows(U32 start, U32 count)
{
   if (count)
      mNative->retiredRows.push_back(std::make_pair(mFrameNumber, std::make_pair(start, count)));
}

void GFXMetalDevice::_freeRetiredRows()
{
   GFXMetalNative* native = mNative;
   const U64 completed = getCompletedFrame();
   for (size_t i = 0; i < native->retiredRows.size();)
   {
      if (native->retiredRows[i].first > completed)
      {
         i++;
         continue;
      }
      const std::pair<U32, U32> range = native->retiredRows[i].second;
      native->retiredRows[i] = native->retiredRows.back();
      native->retiredRows.pop_back();

      // Into the ordered free list, joined with its neighbours.
      std::vector<std::pair<U32, U32>>& free = native->freeRows;
      size_t at = 0;
      while (at < free.size() && free[at].first < range.first)
         at++;
      free.insert(free.begin() + at, range);
      if (at + 1 < free.size() && free[at].first + free[at].second == free[at + 1].first)
      {
         free[at].second += free[at + 1].second;
         free.erase(free.begin() + at + 1);
      }
      if (at > 0 && free[at - 1].first + free[at - 1].second == free[at].first)
      {
         free[at - 1].second += free[at].second;
         free.erase(free.begin() + at);
      }
   }
}
