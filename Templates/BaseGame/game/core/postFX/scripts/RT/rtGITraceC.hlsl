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

// Ray traced GI, pass 1: rays from every probe of the volume, in directions
// spread evenly over the sphere and turned at random each frame. Each ray
// writes one texel of the ray texture (x the ray, y the probe):
//    rgb  the light coming back along it
//    a    how far it went; negative when it hit a back face, which means
//         the probe is inside something
// Hits glow as their materials do (Material glow and glowMap), and are
// lit by the sun and nearby point and spot lights (each with a
// shadow ray) and by last frame's volume,
// which carries the light bounce after bounce; misses see the sky.

#include "rtCommon.hlsl"

TextureCubeArray skySpecular : register(t0);
TextureCubeArray skyIrradiance : register(t1);
SamplerState materialSampler : register(s0);   // wrapping, linear
SamplerState cubeSampler : register(s1);       // clamped, linear

#define RT_SAMPLER materialSampler
#include "rtScene.hlsl"

#define GI_SAMPLE_VOLUME
#define GI_IRRADIANCE_REGISTER t2
#define GI_DISTANCE_REGISTER t3
#define GI_OFFSETS_REGISTER t4
#define GI_SAMPLER_REGISTER s2
#include "rtGIVolume.hlsl"

RaytracingAccelerationStructure rtScene : register(t0, space1);
RWTexture2D<float4> outRays : register(u0);

uniform float4x4 giRotation;    // this frame's turn of the ray pattern
// Each cascade's first cell this frame (giCascades holds the atlases'),
// and in w 1 if it's traced this frame; coarser cascades take turns.
uniform float4 giNewCascades[GI_MAX_CASCADES];
uniform int giRays;             // rays per probe
uniform int giVolumeValid;      // 0 until the volume holds a frame
uniform int giFrameIndex;
uniform float giMaxDistance;
uniform float3 sunDir;          // toward the sun
uniform float3 sunColor;        // colour times brightness; 0 without a sun
uniform int sunShadows;
uniform float3 ambientColor;
uniform int skylightIdx;        // -1 without a skylight

// Point and spot lights reaching the volume (RTGI::_gatherLights).
#define GI_MAX_LIGHTS 32
uniform int giLightCount;
uniform float4 giLightPos[GI_MAX_LIGHTS];    // xyz, radius
uniform float4 giLightColor[GI_MAX_LIGHTS];  // colour times intensity, w casts shadows
uniform float4 giLightDir[GI_MAX_LIGHTS];    // spot direction, w 1 for a spot
uniform float4 giLightSpot[GI_MAX_LIGHTS];   // cos of the outer half angle, inner minus outer

// Ray i of n, spread evenly over the sphere (a spherical Fibonacci set).
float3 giRayDirection(uint i, uint n)
{
   const float golden = 2.39996323;
   const float z = 1.0 - (2.0 * i + 1.0) / n;
   const float r = sqrt(saturate(1.0 - z * z));
   const float phi = i * golden;
   return mul((float3x3)giRotation, float3(cos(phi) * r, sin(phi) * r, z));
}

bool sunVisible(float3 origin)
{
   if (sunShadows == 0)
      return true;
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = sunDir;
   ray.TMin = 0.0;
   ray.TMax = 1.0e5;
   RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, rtTerrainMask(sunDir), ray);
   RT_RESOLVE_ALPHA_TEST(query);
   return query.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

bool lightVisible(float3 origin, float3 toLight, float dist)
{
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = toLight;
   ray.TMin = 0.0;
   ray.TMax = max(dist - 0.05, 0.0);
   RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, rtTerrainMask(toLight), ray);
   RT_RESOLVE_ALPHA_TEST(query);
   return query.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

// Point and spot light at a hit, as pointLightP and spotLightP compute it
// (lighting.hlsl's getPunctualLight and getSpotlight).
float3 localLights(RTSurface surf, float3 V)
{
   float3 light = 0;
   for (int i = 0; i < giLightCount; i++)
   {
      const float4 pos = giLightPos[i];
      const float3 L = pos.xyz - surf.P;
      const float sqrDist = dot(L, L);
      if (sqrDist >= pos.w * pos.w)
         continue;
      const float dist = sqrt(sqrDist);
      const float3 Ln = L / max(dist, 1e-4);
      if (dot(surf.N, Ln) <= 0.0)
         continue;
      const float f = saturate(1.0 - (sqrDist / (pos.w * pos.w)) * (sqrDist / (pos.w * pos.w)));
      float attenuation = f * f / max(sqrDist, 1e-4);
      if (giLightDir[i].w > 0.5)
      {
         const float cd = max(dot(giLightDir[i].xyz, -Ln), 0.0);
         const float a = saturate((cd - giLightSpot[i].x / (cd * 1.001)) / giLightSpot[i].y);
         attenuation *= a * a;
      }
      if (attenuation <= 0.0)
         continue;
      const float4 color = giLightColor[i];
      const float shadow = color.w > 0.5 && !lightVisible(surf.P + surf.N * 0.02, Ln, dist) ? 0.0 : 1.0;
      light += rtDirectLight(surf, V, Ln, color.rgb, attenuation, shadow);
   }
   return light;
}

float3 skyRadiance(float3 dir)
{
   if (skylightIdx < 0)
      return giToLinear(ambientColor);
   return skySpecular.SampleLevel(cubeSampler, float4(dir, skylightIdx), 0).rgb;
}

float3 skyIrradianceAt(float3 n)
{
   if (skylightIdx < 0)
      return giToLinear(ambientColor);
   return giToLinear(skyIrradiance.SampleLevel(cubeSampler, float4(n, skylightIdx), 0).rgb);
}

[numthreads(32, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint rayIndex = id.x;
   const uint probe = id.y;
   if (rayIndex >= (uint)giRays)
      return;
   int3 s;
   const uint c = giProbeCascade(probe, s);
   if (c >= (uint)giCascadeCount || giNewCascades[c].w < 0.5)
      return;
   const int3 cell = giCellOf(s, giNewCascades[c].xyz);
   // A probe inside geometry waits for its turn (rtGIUpdateC.hlsl skips it
   // too); one that just scrolled in is always traced.
   const bool kept = giVolumeValid != 0 && all(cell == giCellOf(s, giCascades[c].xyz));
   if (kept && giSkipProbe(giIrradiance.Load(int3(giTileOrigin(s, c) + 1, 0)).a, probe, (uint)giFrameIndex))
      return;
   // Where the probe was moved to, unless it's new.
   const float3 offset = kept ? giOffsets.Load(int3(giProbeTexel(s, c), 0)).xyz : 0;
   const float3 origin = giProbePosition(cell, giCascades[c].w) + offset;
   const float3 dir = giRayDirection(rayIndex, (uint)giRays);

   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = dir;
   ray.TMin = 0.0;
   ray.TMax = giMaxDistance;
   RayQuery<RAY_FLAG_NONE> query;
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, 0xFF, ray);
   RT_RESOLVE_ALPHA_TEST(query);

   if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
   {
      outRays[int2(rayIndex, probe)] = float4(min(skyRadiance(dir), 64.0), giMaxDistance);
      return;
   }
   const float hitT = query.CommittedRayT();
   if (!query.CommittedTriangleFrontFace())
   {
      outRays[int2(rayIndex, probe)] = float4(0.0, 0.0, 0.0, -hitT);
      return;
   }

   RTHitInput hit;
   hit.instanceIndex = query.CommittedInstanceIndex();
   hit.primitiveIndex = query.CommittedPrimitiveIndex();
   hit.barycentrics = query.CommittedTriangleBarycentrics();
   hit.worldToObject = query.CommittedWorldToObject3x4();
   hit.position = origin + dir * hitT;
   hit.frontFace = true;
   // Probe rays are few and far apart; textures are read at a coarse level.
   hit.coneWidth = hitT * 0.25;
   RTSurface surf = rtGetSurface(hit);
   const float3 V = -dir;
   if (dot(surf.N, V) < 0.0)
      surf.N = -surf.N;

   float3 light = 0;
   if (dot(sunColor, sunColor) > 0.0 && dot(surf.N, sunDir) > 0.0)
   {
      const float shadow = sunVisible(surf.P + surf.N * 0.02) ? 1.0 : 0.0;
      light += rtDirectLight(surf, V, sunDir, sunColor, 1.0, shadow);
   }

   light += localLights(surf, V);
   light += surf.emission;

   // Last frame's volume at the hit; the skylight where it doesn't reach.
   float3 irradiance = skyIrradianceAt(surf.N);
   if (giVolumeValid != 0)
   {
      const float4 vol = giSampleVolume(surf.P, surf.N, V);
      irradiance = lerp(irradiance, vol.rgb, vol.a);
   }
   light += irradiance * lerp(rtToLinear(surf.baseColor), 0.04, surf.metalness) * surf.ao;

   outRays[int2(rayIndex, probe)] = float4(min(light, 64.0), hitT);
}
