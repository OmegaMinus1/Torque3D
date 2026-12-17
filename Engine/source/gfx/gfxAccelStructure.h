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

#ifndef _GFXACCELSTRUCTURE_H_
#define _GFXACCELSTRUCTURE_H_

#ifndef _GFXRESOURCE_H_
#include "gfx/gfxResource.h"
#endif
#ifndef _REFBASE_H_
#include "core/util/refBase.h"
#endif
#ifndef _MMATRIX_H_
#include "math/mMatrix.h"
#endif

/// A ray tracing acceleration structure.
///
/// A bottom-level structure (BLAS) holds triangles in object space; a
/// top-level structure (TLAS) holds placed instances of bottom-level ones
/// and is what shaders trace against (RaytracingAccelerationStructure).
///
/// Only devices whose getRayTracingCaps().accelerationStructures is true
/// create these.
class GFXAccelStructure : public StrongRefBase, public GFXResource
{
public:
   enum Level
   {
      Bottom,
      Top,
   };

   virtual ~GFXAccelStructure() {}

   virtual Level getLevel() const = 0;

   /// Device memory the structure holds now (after compaction, if any).
   virtual U64 getMemorySize() const = 0;

   /// Triangles (bottom) or instances (top) in the last build.
   virtual U32 getPrimitiveCount() const = 0;
   /// Changes when a bottom-level structure moves to new storage (compaction): top-level structures built
   /// before then name the old storage, which goes once the frame completes, and must be built again.
   U32 getVersion() const { return mVersion; }
protected:
   U32 mVersion = 0;
public:

   // GFXResource: the device keeps acceleration structures across resets.
   void zombify() override {}
   void resurrect() override {}
};

typedef StrongRefPtr<GFXAccelStructure> GFXAccelStructureRef;

/// Read-only data in device memory that shaders read by address
/// (vk::RawBufferLoad), such as the vertex attributes and material records
/// ray hits are shaded from. Made by GFXDevice::createStorageBuffer() on
/// devices with getRayTracingCaps().bufferDeviceAddress, or by
/// GFXDevice::createComputeInput() on devices with supportsBufferCompute(),
/// where it has no address (0) and is bound by slot.
class GFXStorageBuffer : public StrongRefBase, public GFXResource
{
public:
   virtual ~GFXStorageBuffer() {}

   /// The buffer's device address, for shader constants.
   virtual U64 getAddress() const = 0;
   virtual U32 getSize() const = 0;

   // GFXResource: the device keeps storage buffers across resets.
   void zombify() override {}
   void resurrect() override {}
};

typedef StrongRefPtr<GFXStorageBuffer> GFXStorageBufferRef;

/// One geometry of a bottom-level structure: an indexed triangle list in
/// object space, or curves. The data is copied; the arrays may be freed
/// after the call.
struct GFXAccelGeometryDesc
{
   enum Type
   {
      Triangles,
      /// Strands (hair, fur): round segments, each swept between two
      /// neighbouring points (@a positions) whose radii (@a radii) it
      /// blends, capped round where a strand ends. Each index names a
      /// segment's first point; the second is the one after it. Only on
      /// devices with getRayTracingCaps().curves; ray queries report hits on
      /// them as triangle hits whose primitive index is the segment's.
      Curves,
   };
   Type type = Triangles;
   /// Curves: one radius a point, object space.
   const F32* radii = NULL;

   const Point3F* positions = NULL;
   U32 positionStride = sizeof(Point3F); ///< Bytes between positions.
   /// Instead of @a positions: the device address of positions a compute
   /// shader wrote this frame (float3 each, @a positionStride apart), in a
   /// storage buffer, read as the structure builds. storageBufferBarrier()
   /// first.
   U64 positionAddress = 0;
   U32 vertexCount = 0;
   const U32* indices = NULL;            ///< Three per triangle; curves, one per segment.
   U32 indexCount = 0;

   /// False for alpha-tested geometry, which ray queries report as
   /// candidates for the shader to accept or reject.
   bool opaque = true;
};

/// One placed bottom-level structure in a top-level build.
struct GFXAccelInstance
{
   enum Masks
   {
      MaskOpaque     = BIT(0),
      MaskAlphaTest  = BIT(1),
      MaskShadow     = BIT(2), ///< Casts point and spot lights' shadows (all but ground cover).
      MaskReflection = BIT(3), ///< Seen in reflections. Alone: seen, but casting no shadow or AO (rtTerrainMask leaves it out).

      /// Heightfields (terrain cells, the ground plane) carry only one of
      /// these, by their steepest slope (rise over run). A ray climbing at
      /// least that steeply can't cross them from above, and from below it
      /// meets back faces; so shadow and AO rays, which cull back faces,
      /// leave those classes out of their mask. See rtTerrainMask() in the
      /// shaders, which uses the same limits.
      MaskTerrainSlope0 = BIT(4), ///< Slope up to 0.25 (flat ground).
      MaskTerrainSlope1 = BIT(5), ///< Up to 0.5.
      MaskTerrainSlope2 = BIT(6), ///< Up to 1 (45 degrees).
      MaskTerrainSlope3 = BIT(7), ///< Steeper.
      MaskTerrain       = 0xF0,
      MaskAll           = 0xFF,
   };

   /// The terrain class for a heightfield whose steepest slope is this.
   static U8 terrainSlopeMask(F32 slope)
   {
      return slope <= 0.25f ? MaskTerrainSlope0 : slope <= 0.5f ? MaskTerrainSlope1 :
             slope <= 1.0f ? MaskTerrainSlope2 : MaskTerrainSlope3;
   }

   MatrixF transform;               ///< Object to world (scale included).
   GFXAccelStructure* bottom = NULL;
   U32 customIndex = 0;             ///< 24 bits, read as CommittedInstanceID().
   /// 24 bits, read as CommittedInstanceContributionToHitGroupIndex(): free for the caller's own use with ray
   /// queries (RTSceneManager puts the instance's index in its hit tables there).
   U32 hitGroupOffset = 0;
   U8 mask = MaskAll;               ///< Tested against the ray's instance mask.
   /// Hit both faces of every triangle, even by rays that cull one side.
   /// Front faces are the ones raster draws (the device maps the winding).
   bool cullDisable = false;
};

#endif // _GFXACCELSTRUCTURE_H_
