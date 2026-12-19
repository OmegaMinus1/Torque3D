//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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


// Ray traced shadows for point and spot lights (Vulkan): one ray from the
// surface to the light, through the scene's TLAS. Alpha-tested materials
// are tested through the RT scene's tables (see postFX/scripts/RT/rtScene.hlsl,
// whose layouts this mirrors); their texels are read without a sampler.

#ifndef _RTLOCALSHADOW_HLSL_
#define _RTLOCALSHADOW_HLSL_

// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
Texture2D rtTextures[] : register(t0, space2);

uniform uint2 rtInstances;
uniform uint2 rtMaterialSlots;
uniform uint2 rtMaterials;
uniform int rtInstanceCount;
uniform int rtSlotCount;
uniform int rtMaterialCount;
uniform int rtTablesValid;

uint64_t rtShadowAddress(uint2 a)
{
   return (uint64_t(a.y) << 32) | uint64_t(a.x);
}

// True if the surface the ray met keeps its texel there: no alpha test, or one it passes.
bool rtShadowAlphaPasses(uint instanceIndex, uint primitiveIndex, float2 barycentrics)
{
   if (rtTablesValid == 0 || instanceIndex >= (uint)rtInstanceCount)
      return true;
   const uint64_t inst = rtShadowAddress(rtInstances) + uint64_t(instanceIndex) * 32;
   const uint4 r0 = vk::RawBufferLoad<uint4>(inst, 16);
   const uint4 r1 = vk::RawBufferLoad<uint4>(inst + 16, 16);
   if ((r1.y & 0xFFu) != 0) // not a mesh (the high bits hold its geometry split)
      return true;
   const uint64_t triangles = rtShadowAddress(r0.xy);
   const uint64_t vertices = rtShadowAddress(r0.zw);
   const uint materialBase = r1.x & 0x3FFFFFu;   // (a shape's weather coat above)
   const uint4 tri = vk::RawBufferLoad<uint4>(triangles + uint64_t(primitiveIndex) * 16, 16);
   if (tri.w == 0xFFFFFFFFu || materialBase + tri.w >= (uint)rtSlotCount)
      return true;
   const uint material = vk::RawBufferLoad<uint>(rtShadowAddress(rtMaterialSlots) + uint64_t(materialBase + tri.w) * 4, 4);
   if (material >= (uint)rtMaterialCount)
      return true;
   // RTSceneManager::GPUMaterial, 96 bytes (as rtScene.hlsl's rtLoadMaterial).
   const uint64_t mat = rtShadowAddress(rtMaterials) + uint64_t(material) * 96;
   const float4 baseColor = vk::RawBufferLoad<float4>(mat, 16);
   const uint4 m1 = vk::RawBufferLoad<uint4>(mat + 16, 16);
   const uint4 m2 = vk::RawBufferLoad<uint4>(mat + 32, 16);
   if ((m1.z & 2u) == 0) // no alpha test
      return true;

   float alpha = baseColor.a;
   const uint diffuseTex = m1.w;
   if (diffuseTex != 0xFFFFFFFFu)
   {
      const float3 w = float3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
      float2 uv = 0;
      [unroll]
      for (uint k = 0; k < 3; k++)
         // RTSceneManager::VertexStride bytes a vertex, uv at 12.
         uv += w[k] * vk::RawBufferLoad<float2>(vertices + uint64_t(tri[k]) * 24 + 12, 4);
      // The cut-out's bit mask (RTSceneManager::AlphaMask), with base colour
      // and threshold baked in: texel loads inside traversal cost far more.
      const uint4 m3 = vk::RawBufferLoad<uint4>(mat + 48, 16);
      const uint64_t maskAddress = rtShadowAddress(m3.yz);
      if (maskAddress != 0)
      {
         const uint2 maskSize = uint2(1u << (m3.w & 0xFFu), 1u << (m3.w >> 8));
         const uint2 m = min(uint2(frac(uv) * float2(maskSize)), maskSize - 1);
         const uint bit = m.y * maskSize.x + m.x;
         return (vk::RawBufferLoad<uint>(maskAddress + uint64_t(bit >> 5) * 4, 4) >> (bit & 31u)) & 1u;
      }
      // Bilinear over the top mip, wrapping, as the rasteriser's alpha test sees it.
      uint width, height;
      rtTextures[NonUniformResourceIndex(diffuseTex)].GetDimensions(width, height);
      const int2 size = int2(width, height);
      const float2 p = frac(uv) * float2(size) - 0.5;
      const int2 p0 = int2(floor(p));
      const float2 f = p - float2(p0);
      float4 a;
      [unroll]
      for (int c = 0; c < 4; c++)
      {
         const int2 t = (p0 + int2(c & 1, c >> 1) + size) % size;
         a[c] = rtTextures[NonUniformResourceIndex(diffuseTex)].Load(int3(t, 0)).a;
      }
      alpha *= lerp(lerp(a.x, a.y, f.x), lerp(a.z, a.w, f.x), f.y);
   }
   return alpha >= asfloat(m2.z);
}

// Instance mask for a ray in direction @a dir. Heightfield cells carry one
// slope class bit each (GFXAccelInstance::MaskTerrainSlope*, same limits). A
// ray from above can only cross a triangle steeper than it climbs, and one
// from below meets back faces; so for rays that cull back faces (shadow and
// AO) every class the ray outclimbs is left out, and traversal never visits
// those cells. The result is the same as tracing them.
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

#ifndef RT_TERRAIN_MASK
#define RT_TERRAIN_MASK
uint rtTerrainMask(float3 dir)
{
   const float climb = dir.z / max(length(dir.xy), 1.0e-6);
   // Opaque, alpha tested and shadow casting: not instances seen in
   // reflections only (MaskReflection alone; the first person weapon).
   uint mask = 0x07 | 0x80;
   if (climb < 0.25) mask |= 0x10;
   if (climb < 0.5) mask |= 0x20;
   if (climb < 1.0) mask |= 0x40;
   return mask;
}
/// Only instances that cast point and spot lights' shadows (MaskShadow).
uint rtLocalShadowMask(float3 dir)
{
   return (rtTerrainMask(dir) & 0xF0) | 0x04;
}
#endif

// How much of the light at @a lightPos reaches @a position (0 or 1), with @a normal the surface's.
float rtLocalShadow(float3 position, float3 normal, float3 lightPos)
{
   // Off the surface, further for far pixels whose depth is coarser.
   const float eyeDistance = length(position - eyePosWorld);
   const float3 origin = position + normal * (0.02 + eyeDistance * 0.002);
   const float3 toLight = lightPos - origin;
   const float distance = length(toLight);
   if (distance <= 0.01)
      return 1.0;

   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = toLight / distance;
   ray.TMin = 0.0;
   ray.TMax = distance - 0.01;
   // A NaN or infinite ray is forbidden and, on AMD's drivers, can fault the GPU: lit.
   if (!all(isfinite(ray.Origin)) || !all(isfinite(ray.Direction)) || isnan(ray.TMax))
      return 1.0;
   // Back faces are skipped, as for the sun: a ray starting just inside a mesh would meet its own.
   // Both structures: the one rebuilt every frame first (it holds the terrain, which ends most blocked rays),
   // then the static part.
   RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
   query.TraceRayInline(rtDynamicScene, RAY_FLAG_NONE, rtLocalShadowMask(ray.Direction), ray);
   while (query.Proceed())
   {
      // Not a triangle: a see-through hair strand's swept sphere, which
      // casts these lights' shadows whole, as its ribbons do.
      if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE ||
          rtShadowAlphaPasses(RT_HIT_GROUP_INDEX(query, Candidate), query.CandidatePrimitiveIndex(),
                              query.CandidateTriangleBarycentrics()))
         query.CommitNonOpaqueTriangleHit();
   }
   if (query.CommittedStatus() != COMMITTED_NOTHING)
      return 0.0;
   // The same query object again: a second would double its traversal state.
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, rtLocalShadowMask(ray.Direction), ray);
   while (query.Proceed())
   {
      // Not a triangle: a see-through hair strand's swept sphere, which
      // casts these lights' shadows whole, as its ribbons do.
      if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE ||
          rtShadowAlphaPasses(RT_HIT_GROUP_INDEX(query, Candidate), query.CandidatePrimitiveIndex(),
                              query.CandidateTriangleBarycentrics()))
         query.CommitNonOpaqueTriangleHit();
   }
   return query.CommittedStatus() != COMMITTED_NOTHING ? 0.0 : 1.0;
}

// On Metal, one trace of rtLocalShadowHair into @a scene, with a query
// object of its own: the nearest hit's distance and instance into @a t and
// @a inst. Elsewhere one query object serves both scenes, but SPIRV-Cross's
// Metal declared it inside the first scene's branch and the second didn't
// compile (every point and spot light in RT mode failed on Metal).
#ifdef TORQUE_METAL
#define RT_LOCAL_HAIR_TRACE_(scene, r, t, inst) \
   { \
      RayQuery<RAY_FLAG_NONE> query; \
      query.TraceRayInline(scene, RAY_FLAG_NONE, rtLocalShadowMask(ray.Direction), r); \
      while (query.Proceed()) \
      { \
         /* Not a triangle: a see-through hair strand's swept sphere, which */ \
         /* casts these lights' shadows whole, as its ribbons do. */ \
         if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE || \
             rtShadowAlphaPasses(RT_HIT_GROUP_INDEX(query, Candidate), query.CandidatePrimitiveIndex(), \
                                 query.CandidateTriangleBarycentrics())) \
            query.CommitNonOpaqueTriangleHit(); \
      } \
      if (query.CommittedStatus() != COMMITTED_NOTHING) \
      { \
         t = query.CommittedRayT(); \
         inst = RT_HIT_GROUP_INDEX(query, Committed); \
      } \
   }
#endif

// How much of the light at @a lightPos reaches hair at @a position: strands
// in the way (hair instances) let a share through each, as light scatters on
// through hair, up to RT_HAIR_SHADOW_CROSSINGS of them (as RT mode's sun,
// rtLightingTraceC.hlsl); anything else stops it. Nearest hit first, so
// nothing solid is skipped. Back faces count: hair has none.
#define RT_HAIR_SHADOW_CROSSINGS 4
#define RT_HAIR_SHADOW_TRANSMIT 0.7
float rtLocalShadowHair(float3 position, float3 normal, float3 lightPos)
{
   const float eyeDistance = length(position - eyePosWorld);
   const float3 origin = position + normal * (0.02 + eyeDistance * 0.002);
   const float3 toLight = lightPos - origin;
   const float distance = length(toLight);
   if (distance <= 0.01)
      return 1.0;
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = toLight / distance;
   ray.TMin = 0.0;
   ray.TMax = distance - 0.01;
   if (!all(isfinite(ray.Origin)) || !all(isfinite(ray.Direction)) || isnan(ray.TMax))
      return 1.0;
   float visibility = 1.0;
#ifndef TORQUE_METAL
   RayQuery<RAY_FLAG_NONE> query;
#endif
   [loop]
   for (int k = 0; k <= RT_HAIR_SHADOW_CROSSINGS; k++)
   {
      // The nearest hit in either structure.
      float t = ray.TMax;
      uint instanceIndex = 0xFFFFFFFFu;
      [unroll]
      for (int s = 0; s < 2; s++)
      {
         RayDesc r = ray;
         r.TMax = t;
#ifdef TORQUE_METAL
         if (s == 0)
            RT_LOCAL_HAIR_TRACE_(rtDynamicScene, r, t, instanceIndex)
         else
            RT_LOCAL_HAIR_TRACE_(rtScene, r, t, instanceIndex)
#else
         if (s == 0)
            query.TraceRayInline(rtDynamicScene, RAY_FLAG_NONE, rtLocalShadowMask(ray.Direction), r);
         else
            query.TraceRayInline(rtScene, RAY_FLAG_NONE, rtLocalShadowMask(ray.Direction), r);
         while (query.Proceed())
         {
            // Not a triangle: a see-through hair strand's swept sphere, which
            // casts these lights' shadows whole, as its ribbons do.
            if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE ||
                rtShadowAlphaPasses(RT_HIT_GROUP_INDEX(query, Candidate), query.CandidatePrimitiveIndex(),
                                    query.CandidateTriangleBarycentrics()))
               query.CommitNonOpaqueTriangleHit();
         }
         if (query.CommittedStatus() != COMMITTED_NOTHING)
         {
            t = query.CommittedRayT();
            instanceIndex = RT_HIT_GROUP_INDEX(query, Committed);
         }
#endif
      }
      if (instanceIndex == 0xFFFFFFFFu)
         return visibility;
      bool strand = false;
      if (rtTablesValid != 0 && instanceIndex < (uint)rtInstanceCount)
         strand = (vk::RawBufferLoad<uint4>(rtShadowAddress(rtInstances) + uint64_t(instanceIndex) * 32 + 16, 16).y & 0xFFu) == 2u;
      if (!strand)
         return 0.0;
      if (k == RT_HAIR_SHADOW_CROSSINGS)
         return visibility;
      visibility *= RT_HAIR_SHADOW_TRANSMIT;
      ray.TMin = t + 1e-4;
   }
   return visibility;
}

// The first lights' shadows, traced once per 2x2 pixels in a pass of their
// own (RTLighting::traceLocalShadows, rtLocalShadowTraceC.hlsl): texel h of
// the masks is the view's pixel 2h, a light a channel.
TORQUE_UNIFORM_SAMPLER2D(rtLocalShadowMask0, 7);
TORQUE_UNIFORM_SAMPLER2D(rtLocalShadowMask1, 8);
TORQUE_UNIFORM_SAMPLER2D(rtLocalShadowMask2, 9);
TORQUE_UNIFORM_SAMPLER2D(rtLocalShadowMask3, 10);
uniform float4 rtShadowChannel;   // one-hot: this light's channel
uniform int rtShadowMask;         // the mask holding it, or -1 to trace per pixel
uniform float2 rtShadowOffset;    // the view's offset in the G-buffer

// A G-buffer texel's linear depth and view space normal (as rtCommon.hlsl).
float rtShadowGBuffer(Texture2D deferredTex, int2 t, out float3 n)
{
   const float4 g = deferredTex.Load(int3(t, 0));
   const float q = dot(g.xy, g.xy);
   const float a = sqrt(max(1.0 - q * 0.25, 0.0));
   n = float3(a * g.x, -1.0 + q * 0.5, a * g.y);
   return dot(g.zw, float2(1.0, 1.0 / 65535.0));
}

// The light's visibility at pixel @a svPos from the traced samples around it
// (the pixel's own when it was traced, else the two or four nearest), each
// weighted by how near its depth and normal are to the pixel's; where none
// is near, as on geometry thinner than a block, the one nearest in depth.
// The pixel doesn't trace its own then: one such pixel would hold its whole
// wave for the length of a ray, which costs as much as tracing them all.
float rtLocalShadowUpsampled(Texture2D deferredTex, float2 svPos)
{
   const int2 t = int2(svPos);
   const int2 view = max(t - int2(rtShadowOffset), 0);
   float3 n;
   const float depth = rtShadowGBuffer(deferredTex, t, n);
   uint width, height;
   texture_rtLocalShadowMask0.GetDimensions(width, height);
   const int2 last = int2(width, height) - 1;
   const int2 h0 = view >> 1;
   const int2 odd = view & 1;
   float sum = 0.0;
   float weight = 0.0;
   float nearest = 1.0;
   float nearestGap = 1.0e30;
   [unroll]
   for (int k = 0; k < 4; k++)
   {
      const int2 o = int2(k & 1, k >> 1);
      if (o.x > odd.x || o.y > odd.y)
         continue;
      const int2 h = min(h0 + o, last);
      float3 hn;
      const float hd = rtShadowGBuffer(deferredTex, h * 2 + int2(rtShadowOffset), hn);
      // Normals carry their normal maps, so only turns past about 70
      // degrees, a different surface rather than bumps on this one, count.
      const float w = saturate(1.0 - abs(hd - depth) / (depth * 0.05 + 1.0e-5)) * saturate(dot(hn, n) * 3.0);
      float4 m;
      if (rtShadowMask == 0)
         m = texture_rtLocalShadowMask0.Load(int3(h, 0));
      else if (rtShadowMask == 1)
         m = texture_rtLocalShadowMask1.Load(int3(h, 0));
      else if (rtShadowMask == 2)
         m = texture_rtLocalShadowMask2.Load(int3(h, 0));
      else
         m = texture_rtLocalShadowMask3.Load(int3(h, 0));
      const float v = dot(m, rtShadowChannel);
      sum += w * v;
      weight += w;
      if (abs(hd - depth) < nearestGap)
      {
         nearestGap = abs(hd - depth);
         nearest = v;
      }
   }
   return weight >= 0.05 ? sum / weight : nearest;
}

// The light's visibility at the pixel: from the masks when it has a channel, else traced.
float rtLocalShadowAt(Texture2D deferredTex, float2 svPos, float3 position, float3 normal, float3 lightPos,
                      bool hair = false)
{
   [branch]
   if (rtShadowMask >= 0)
      return rtLocalShadowUpsampled(deferredTex, svPos);
   [branch]
   if (hair)
      return rtLocalShadowHair(position, normal, lightPos);
   return rtLocalShadow(position, normal, lightPos);
}

#endif
