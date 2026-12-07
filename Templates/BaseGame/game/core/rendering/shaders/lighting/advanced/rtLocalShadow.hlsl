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

RaytracingAccelerationStructure rtScene : register(t0, space1);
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
   const uint materialBase = r1.x;
   const uint4 tri = vk::RawBufferLoad<uint4>(triangles + uint64_t(primitiveIndex) * 16, 16);
   if (tri.w == 0xFFFFFFFFu || materialBase + tri.w >= (uint)rtSlotCount)
      return true;
   const uint material = vk::RawBufferLoad<uint>(rtShadowAddress(rtMaterialSlots) + uint64_t(materialBase + tri.w) * 4, 4);
   if (material >= (uint)rtMaterialCount)
      return true;
   // RTSceneManager::GPUMaterial, 64 bytes.
   const uint64_t mat = rtShadowAddress(rtMaterials) + uint64_t(material) * 64;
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
#ifndef RT_TERRAIN_MASK
#define RT_TERRAIN_MASK
uint rtTerrainMask(float3 dir)
{
   const float climb = dir.z / max(length(dir.xy), 1.0e-6);
   uint mask = 0x0F | 0x80;
   if (climb < 0.25) mask |= 0x10;
   if (climb < 0.5) mask |= 0x20;
   if (climb < 1.0) mask |= 0x40;
   return mask;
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
   // Back faces are skipped, as for the sun: a ray starting just inside a mesh would meet its own.
   RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, rtTerrainMask(ray.Direction), ray);
   while (query.Proceed())
   {
      if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
          rtShadowAlphaPasses(query.CandidateInstanceIndex(), query.CandidatePrimitiveIndex(),
                              query.CandidateTriangleBarycentrics()))
         query.CommitNonOpaqueTriangleHit();
   }
   return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}

#endif
