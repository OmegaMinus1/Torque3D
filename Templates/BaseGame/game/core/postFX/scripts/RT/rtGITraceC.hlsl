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
#define RT_STOCHASTIC_ALPHA
#define RT_NAN_GUARD   // NaN rays are skipped (rtScene.hlsl)
#include "rtScene.hlsl"

#define GI_SAMPLE_VOLUME
#define GI_IRRADIANCE_REGISTER t2
#define GI_DISTANCE_REGISTER t3
#define GI_OFFSETS_REGISTER t4
#define GI_SAMPLER_REGISTER s2
#include "rtGIVolume.hlsl"

// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
RWTexture2D<float4> outRays : register(u0);

#include "rtLocalLights.hlsl"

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
   RTTraceHit h;
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, rtTerrainMask(sunDir), ray, h);
   return !h.hit;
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

// True if a back face hit is on a surface meant to be seen from both sides:
// foliage and other alpha-tested cards, GroundCover's grass and materials
// marked double-sided. Those backs are seen from outside, so they don't
// mean the probe is inside something.
bool giTwoSidedHit(RTTraceHit h)
{
   if (rtTablesValid == 0 || h.instanceIndex >= (uint)rtInstanceCount)
      return false;
   const RTInstance inst = rtLoadInstance(h.instanceIndex);
   if (inst.kind != RT_KIND_MESH)
      return false;
   const uint triIndex = h.primitiveIndex + (h.geometryIndex != 0 ? inst.split : 0);
   const uint4 tri = vk::RawBufferLoad<uint4>(inst.triangles + uint64_t(triIndex) * 16, 16);
   if (tri.w == 0xFFFFFFFFu || inst.materialBase + tri.w >= (uint)rtSlotCount)
      return false;
   const RTMaterial mat =
      rtLoadMaterial(vk::RawBufferLoad<uint>(rtAddress(rtMaterialSlots) + uint64_t(inst.materialBase + tri.w) * 4, 4));
   return (mat.flags & (RT_MAT_ALPHA_TEST | RT_MAT_GROUND_COVER | RT_MAT_DOUBLE_SIDED)) != 0;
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
   rtAlphaSeed = rtHash(rtHash(probe * (uint)giRays + rayIndex) ^ (uint)giFrameIndex * 0x9E3779B9u);

   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = dir;
   ray.TMin = 0.0;
   ray.TMax = giMaxDistance;
   RTTraceHit h;
   RT_TRACE_CLOSEST(RAY_FLAG_NONE, 0xFF, ray, h);

   if (!h.hit)
   {
      outRays[int2(rayIndex, probe)] = float4(min(skyRadiance(dir), 64.0), giMaxDistance);
      return;
   }
   const float hitT = h.t;
   // The back of a one-sided surface: the probe is inside something. The
   // back of a two-sided one is shaded like its front (its normal is
   // turned toward the ray below).
   if (!h.frontFace && !giTwoSidedHit(h))
   {
      outRays[int2(rayIndex, probe)] = float4(0.0, 0.0, 0.0, -hitT);
      return;
   }

   RTHitInput hit;
   hit.instanceIndex = h.instanceIndex;
   hit.geometryIndex = h.geometryIndex;
   hit.primitiveIndex = h.primitiveIndex;
   hit.barycentrics = h.barycentrics;
   hit.worldToObject = h.worldToObject;
   hit.position = origin + dir * hitT;
   hit.frontFace = true;
   // Probe rays are few and far apart; textures are read at a coarse level.
   hit.coneWidth = hitT * 0.25;
   RTSurface surf = rtGetSurface(hit);
   const float3 V = -dir;
   if (dot(surf.Ng, V) < 0.0)
   {
      surf.N = -surf.N;
      surf.Ng = -surf.Ng;
   }

   float3 light = 0;
   if (dot(sunColor, sunColor) > 0.0 && dot(surf.N, sunDir) > rtLitReach(surf))
   {
      const float shadow = sunVisible(surf.P + surf.Ng * 0.02) ? 1.0 : 0.0;
      light += rtDirectLight(surf, V, sunDir, sunColor, 1.0, shadow);
   }

   light += rtLocalLights(surf, V);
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
