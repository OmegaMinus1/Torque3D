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

#ifndef _TSCOMPUTESKIN_H_
#define _TSCOMPUTESKIN_H_

#ifndef _MMATRIX_H_
#include "math/mMatrix.h"
#endif
#ifndef _TVECTOR_H_
#include "core/util/tVector.h"
#endif

class TSSkinMesh;
class TSMesh;
class GFXVertexBuffer;

/// Skinning in a compute shader (SkinComputeShader, skinC.hlsl), one thread a
/// vertex, shared by drawing and ray tracing.
///
/// With $pref::TS::computeSkinning on a device that can, each shape instance
/// with skinned meshes draws from its own vertex buffer, which a dispatch
/// skins once a frame for each skinned mesh it draws. Every pass (shadows,
/// the G-buffer, reflections) then draws the skinned vertices as they are, so
/// materials compile without hardware skinning and there is no bone limit.
/// Elsewhere shapes skin as before, in the vertex shader ($pref::TS::...
/// hardware skinning) or on the CPU.
///
/// The shader reaches its buffers one of two ways, chosen once per device:
/// - by device address (skinC.hlsl), where getRayTracingCaps().bufferDeviceAddress
///   (Vulkan, D3D12): for drawing and ray tracing;
/// - bound by slot (skinBufC.hlsl, DirectCompute cs_5_0), where the device
///   supportsBufferCompute() instead (D3D11): for drawing only.
///
/// The ray traced copies of skinned meshes are skinned with the same shader
/// (RTSceneManager, $pref::Video::RT::gpuSkinning).
class TSComputeSkin
{
public:
   /// $pref::TS::computeSkinning: skin shape instances in a compute shader for drawing, where the device can.
   /// Materials compile for it, so a change takes effect when the engine next starts.
   static bool smEnabled;

   /// True when shape instances skin in compute for drawing. Decided once, the first time it is asked after
   /// the device exists.
   static bool isActive();

   /// True when dispatches reach their buffers by device address (and so can write ray tracing output);
   /// false when they bind them by slot (D3D11) or the device can't skin in compute.
   static bool usesAddresses();

   /// The shader, compiled the first time it is asked for; false (with the reason in the console) if it
   /// can't be.
   static bool initShader();

   /// Where a dispatch writes.
   struct Output
   {
      U64 raster = 0;         ///< The mesh's first vertex in a vertex buffer (address), or 0.
      U32 rasterStride = 0;   ///< Bytes from one vertex to the next there.
      U64 rt = 0;             ///< Ray tracing positions and hit vertices (address), or 0.
      U32 rtAttrOffset = 0;   ///< Where the hit vertices start in it, in bytes.
      /// Without device addresses: the vertex buffer to write (made by GFXDevice::allocComputeVertexBuffer)
      /// and the mesh's first vertex in it, in bytes, in place of raster. rt must be 0 then.
      GFXVertexBuffer* rasterBuffer = NULL;
      U32 rasterOffset = 0;
   };

   /// Skins @a mesh into @a out: with @a bones, one per bone the mesh names (batchData.nodeIndex; the bone
   /// transforms as TSSkinMesh::updateSkinBones makes them, before dual quaternion packing), from its rest
   /// pose or from @a restVerts and @a restNorms (a morphed rest pose, one per vertex) when given. Draws and
   /// structure builds after it see what it wrote. False if it couldn't (no shader, no input).
   static bool dispatch(TSSkinMesh* mesh, const Vector<MatrixF>& bones, const Vector<Point3F>* restVerts,
                        const Vector<Point3F>* restNorms, const Output& out);

   /// The bone transforms of @a mesh for a dispatch, from a shape instance's node transforms.
   static void getBones(TSSkinMesh* mesh, const Vector<MatrixF>& nodeTransforms, Vector<MatrixF>& outBones);

   /// Dispatches since the engine started, for statistics.
   static U32 smDispatches;

   /// Gives up the shader and every mesh's input (when the device goes away).
   static void clear();
};

#endif
