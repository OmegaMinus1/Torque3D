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

// Ray tracing debug view: one primary ray per pixel against the scene's TLAS.
//
// mode 0: each object in its own colour, faceted by triangle; misses black.
// mode 1: compared with the raster G-buffer -
//         grey    both hit, at the same depth (within 1%)
//         yellow  both hit, depths differ
//         red     only the ray hit
//         green   only raster drew something
//         black   neither

Texture2D deferredTex : register(t0);
// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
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

RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
RWTexture2D<float4> outTex : register(u0);

uniform float2 targetSize;
uniform float4 rtParams0;   // where the view is in the G-buffer (editor viewports)
uniform float3 eyePosWorld;
uniform float4x4 cameraToWorld;
uniform float4x4 screenToCamera;
uniform float2 nearFar;
uniform float3 camForward;
uniform int debugMode;

float3 hashColor(uint id)
{
   uint h = id * 747796405u + 2891336453u;
   h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
   h = (h >> 22u) ^ h;
   return float3(h & 0xFF, (h >> 8) & 0xFF, (h >> 16) & 0xFF) / 255.0 * 0.8 + 0.2;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   // Threads run over the view, which may be part of the G-buffer; the
   // output lines up with it texel for texel.
   const float2 viewOffset = round(rtParams0.xy * targetSize);
   const float2 viewSize = round(rtParams0.zw * targetSize);
   if (id.x >= (uint)viewSize.x || id.y >= (uint)viewSize.y)
      return;
   const int2 tp = int2(id.xy) + int2(viewOffset);

   // The ray through the pixel centre, as the rasteriser samples it.
   const float2 uv = (float2(id.xy) + 0.5) / viewSize;
   const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
   float4 viewPos = mul(screenToCamera, float4(ndc, 0.5, 1.0));
   viewPos.xyz /= viewPos.w;
   const float3 dir = normalize(mul(cameraToWorld, float4(viewPos.xyz, 0.0)).xyz);

   // Between the near and far planes, as raster is.
   const float along = max(dot(dir, normalize(camForward)), 1e-4);
   RayDesc ray;
   ray.Origin = eyePosWorld;
   ray.Direction = dir;
   ray.TMin = nearFar.x / along;
   ray.TMax = nearFar.y / along;

   // The closest hit of the two structures.
   RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
   query.TraceRayInline(rtDynamicScene, RAY_FLAG_NONE, 0xFF, ray);
   query.Proceed();
   bool rtHit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
   float hitT = rtHit ? query.CommittedRayT() : 0.0;
   uint hitPrimitive = rtHit ? query.CommittedPrimitiveIndex() : 0;
   uint hitObject = rtHit ? RT_INSTANCE_ID(query, Committed) : 0;
   if (rtHit)
      ray.TMax = hitT;
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, 0xFF, ray);
   query.Proceed();
   if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
   {
      rtHit = true;
      hitT = query.CommittedRayT();
      hitPrimitive = query.CommittedPrimitiveIndex();
      hitObject = RT_INSTANCE_ID(query, Committed);
   }

   if (debugMode == 0)
   {
      float3 color = 0;
      if (rtHit)
      {
         const float facet = 0.75 + 0.25 * hashColor(hitPrimitive).x;
         color = hashColor(hitObject) * facet;
      }
      outTex[tp] = float4(color, 1.0);
      return;
   }

   // Raster: linear depth in far-plane units, packed in the G-buffer's zw.
   const float4 gbuffer = deferredTex.Load(int3(tp, 0));
   const float rasterDepth = dot(gbuffer.zw, float2(1.0, 1.0 / 65535.0));
   const bool rasterHit = rasterDepth < 0.9999;

   float3 color = 0;
   if (rtHit && rasterHit)
   {
      const float rtDepth = hitT * along / nearFar.y;
      color = abs(rtDepth - rasterDepth) <= 0.01 * rasterDepth ? float3(0.5, 0.5, 0.5) : float3(1, 1, 0);
   }
   else if (rtHit)
      color = float3(1, 0, 0);
   else if (rasterHit)
      color = float3(0, 1, 0);
   outTex[tp] = float4(color, 1.0);
}
