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


// Where a G-buffer point was last frame, for the denoisers' reprojection.
// A short ray from the eye finds the scene object the point lies on; the
// object's motion (world now to world last frame) then moves the point.
// The ray is only cast for points inside the box of an object that moved;
// other points, and points on nothing in the TLAS, stay put.
// Needs rtCommon.hlsl and the TLAS (rtScene, t0 space1).

#ifndef _RTMOTION_HLSL_
#define _RTMOTION_HLSL_

uniform uint2 rtObjectMotion;
uniform int rtObjectCount;
uniform uint2 rtMovingBoxes;
uniform int rtMovingCount;   // -1: too many moved to list, look everywhere

float3 rtObjectPreviousPosition(uint objectIndex, float3 p)
{
   if (objectIndex >= (uint)rtObjectCount)
      return p;
   const uint64_t a = ((uint64_t(rtObjectMotion.y) << 32) | uint64_t(rtObjectMotion.x)) + uint64_t(objectIndex) * 48;
   const float4 p1 = float4(p, 1.0);
   return float3(dot(vk::RawBufferLoad<float4>(a, 16), p1),
                 dot(vk::RawBufferLoad<float4>(a + 16, 16), p1),
                 dot(vk::RawBufferLoad<float4>(a + 32, 16), p1));
}

// @a distance is the point's distance from the eye along its pixel's ray.
#ifndef RT_INSTANCE_ID
/// An instance's InstanceID and InstanceContributionToHitGroupIndex, of a
/// query's Committed or Candidate hit. Metal's ray queries can't read the
/// second, and give each instance one 32-bit user ID: the Metal device
/// makes that a row of rtMetalInstances, which holds both.
#ifdef TORQUE_METAL
StructuredBuffer<uint2> rtMetalInstances : register(t2, space1);
#define RT_INSTANCE_ID(q, which) rtMetalInstances[q.which##InstanceID()].x
#define RT_HIT_GROUP_INDEX(q, which) rtMetalInstances[q.which##InstanceID()].y
#else
#define RT_INSTANCE_ID(q, which) q.which##InstanceID()
#define RT_HIT_GROUP_INDEX(q, which) q.which##InstanceContributionToHitGroupIndex()
#endif
#endif

float3 rtPreviousPosition(RaytracingAccelerationStructure scene, float3 position, float distance)
{
   if (rtObjectCount <= 0 || rtMovingCount == 0 || distance <= 0.0)
      return position;
   if (rtMovingCount > 0)
   {
      const uint64_t boxes = (uint64_t(rtMovingBoxes.y) << 32) | uint64_t(rtMovingBoxes.x);
      bool inside = false;
      for (int i = 0; i < rtMovingCount && !inside; i++)
      {
         const float3 lo = vk::RawBufferLoad<float4>(boxes + uint64_t(i) * 32, 16).xyz;
         const float3 hi = vk::RawBufferLoad<float4>(boxes + uint64_t(i) * 32 + 16, 16).xyz;
         inside = all(position >= lo) && all(position <= hi);
      }
      if (!inside)
         return position;
   }
   // The G-buffer's depth is only so precise: search a band around it.
   RayDesc ray;
   ray.Origin = eyePosWorld;
   ray.Direction = (position - eyePosWorld) / distance;
   ray.TMin = distance * 0.97;
   ray.TMax = distance * 1.03 + 0.01;
   RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
   query.TraceRayInline(scene, RAY_FLAG_NONE, 0xFF, ray);
   query.Proceed();
   if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      return position;
   return rtObjectPreviousPosition(RT_INSTANCE_ID(query, Committed), position);
}

// For readers of the #rtVelocity target (rtMotionC.hlsl): the pixel of
// the viewport @a pixel's point was on last frame, and its linear depth
// then; false if it was off screen or behind the camera.
bool rtPreviousPixel(float4 velocity, uint2 pixel, out int2 prevPixel, out float prevDepth)
{
   prevPixel = int2(floor(float2(pixel) + 0.5 + velocity.xy));
   prevDepth = velocity.z;
   return velocity.w > 0.0 && all(prevPixel >= 0) && all(prevPixel < int2(viewport.zw));
}

#endif
