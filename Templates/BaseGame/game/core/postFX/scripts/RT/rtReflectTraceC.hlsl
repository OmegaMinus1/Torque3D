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


// Ray traced reflections, pass 1: a ray from each glossy metal G-buffer
// pixel in a direction drawn from its GGX lobe, shaded where it hits.
//    rgb  the light coming back, times a
//    a    1 if the ray hit something, 0 if it missed (the probes' cubemaps
//         stand in for what it would have seen) or no ray was traced
//
// debugMode instead traces a ray from the eye through each pixel and
// shows what it hit: 1 lit, 2 base colour, 3 normal, 4 roughness and
// metalness (r, g), 5 material texture LOD, 6 sun (r N.L, g visible,
// b colour), 7 facing (red front, green back, no culling); or checks the
// G-buffer: 8 its world normal, 9 its position against the traced one
// (black matches, x10 error; blue the ray missed).

#include "rtCommon.hlsl"

Texture2D deferredTex : register(t0);
Texture2D matInfoTex : register(t1);
TextureCubeArray skySpecular : register(t2);
TextureCubeArray skyIrradiance : register(t3);
SamplerState materialSampler : register(s0);   // wrapping, linear
SamplerState cubeSampler : register(s2);       // clamped, linear

#define RT_SAMPLER materialSampler
#define RT_NAN_GUARD   // NaN rays are skipped (rtScene.hlsl)
#include "rtScene.hlsl"

// The ray traced GI volume, when it runs: indirect light at hits in place of
// the skylight, which would light the inside of a closed room.
#define GI_SAMPLE_VOLUME
#define GI_IRRADIANCE_REGISTER t4
#define GI_DISTANCE_REGISTER t5
#define GI_OFFSETS_REGISTER t6
#define GI_SAMPLER_REGISTER s3
#include "rtGIVolume.hlsl"
uniform int giEnabled;

// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
RWTexture2D<float4> outTex : register(u0);

#include "rtLocalLights.hlsl"

uniform float3 sunDir;          // toward the sun
uniform float3 sunColor;        // colour times brightness; 0 without a sun
uniform int sunShadows;
uniform float3 ambientColor;    // the scene's ambient scale, as the probe pass has it
uniform int skylightIdx;        // -1 without a skylight
uniform float cubeMips;
uniform float maxRoughness;     // G-buffer roughness above which no ray is traced
uniform float pixelSpread;      // radians a pixel covers
uniform float maxDistance;
uniform int frameIndex;
uniform int debugMode;

float2 random2(uint2 pixel, uint ray)
{
   uint seed = pcgHash(pixel.x + pcgHash(pixel.y + pcgHash((uint)frameIndex * 16u + ray + 1024u)));
   const float a = (seed & 0xFFFFu) / 65536.0;
   seed = pcgHash(seed);
   const float b = (seed & 0xFFFFu) / 65536.0;
   return float2(a, b);
}

// A GGX visible normal (Heitz 2018, "Sampling the GGX Distribution of
// Visible Normals"), in the frame where the surface normal is +z.
float3 sampleGGXVNDF(float3 Ve, float alpha, float2 u)
{
   const float3 Vh = normalize(float3(alpha * Ve.x, alpha * Ve.y, Ve.z));
   const float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
   const float3 T1 = lensq > 0.0 ? float3(-Vh.y, Vh.x, 0.0) * rsqrt(lensq) : float3(1.0, 0.0, 0.0);
   const float3 T2 = cross(Vh, T1);
   const float r = sqrt(u.x);
   const float phi = 6.2831853 * u.y;
   const float t1 = r * cos(phi);
   float t2 = r * sin(phi);
   const float s = 0.5 * (1.0 + Vh.z);
   t2 = (1.0 - s) * sqrt(max(1.0 - t1 * t1, 0.0)) + s * t2;
   const float3 Nh = t1 * T1 + t2 * T2 + sqrt(max(0.0, 1.0 - t1 * t1 - t2 * t2)) * Vh;
   return normalize(float3(alpha * Nh.x, alpha * Nh.y, max(0.0, Nh.z)));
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
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, 0xFF, ray, h);
   return !h.hit;
}

float3 skyRadiance(float3 dir, float lod)
{
   if (skylightIdx < 0)
      return ambientColor;
   return skySpecular.SampleLevel(cubeSampler, float4(dir, skylightIdx), lod).rgb;
}

// The light leaving a hit back along the ray.
float3 shadeHit(RTSurface s, float3 rayDir)
{
   const float3 V = -rayDir;
   // Rays may reach a surface from behind (thin or open meshes).
   if (dot(s.Ng, V) < 0.0)
   {
      s.N = -s.N;
      s.Ng = -s.Ng;
   }

   float3 light = 0;
   if (dot(sunColor, sunColor) > 0.0 && dot(s.N, sunDir) > rtLitReach(s))
   {
      const float shadow = sunVisible(s.P + s.Ng * 0.02) ? 1.0 : 0.0;
      light += rtDirectLight(s, V, sunDir, sunColor, 1.0, shadow);
   }
   light += rtLocalLights(s, V);

   float3 irradiance = ambientColor;
   float3 specular = ambientColor;
   if (skylightIdx >= 0)
   {
      const float roughness = s.roughness * 0.92 + 0.04;
      irradiance = skyIrradiance.SampleLevel(cubeSampler, float4(s.N, skylightIdx), 0).rgb;
      specular = skySpecular.SampleLevel(cubeSampler, float4(reflect(rayDir, s.N), skylightIdx),
                                         roughness * (cubeMips + 1.0)).rgb;
   }
   if (giEnabled != 0)
   {
      // The volume holds linear light; the probe pass's irradiance is sRGB
      // encoded. Its specular dims by as much as the volume's diffuse does
      // against the skylight's, so an enclosed space doesn't reflect sky.
      const float4 vol = giSampleVolume(s.P, s.N, V);
      const float3 gi = giToGamma(vol.rgb);
      const float skyLum = max(dot(irradiance, float3(0.2126, 0.7152, 0.0722)), 1e-4);
      const float occlusion = saturate(dot(gi, float3(0.2126, 0.7152, 0.0722)) / skyLum);
      irradiance = lerp(irradiance, gi, vol.a);
      specular *= lerp(1.0, occlusion, vol.a);
   }
   light += rtAmbientLight(s, V, irradiance, specular, ambientColor);
   light += s.emission;
   return light;
}

// Traces the closest opaque hit; false on a miss.
bool traceClosest(float3 origin, float3 dir, float tMin, float tMax, float spread, float startWidth,
                  out RTHitInput hit, out float hitT)
{
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = dir;
   ray.TMin = tMin;
   ray.TMax = tMax;
   RTTraceHit h;
   // In first person the player's body (and its weapon's standard shape) is in the scene for its shadow only,
   // and the weapon and arms at the eye for the view only (RTSceneManager::_addShapeBase). A reflection away
   // from the eye (the water, a window) shows the player as others see it: shadow-only in, eye-only out.
   // From the weapon itself (within RT_VIEW_NEAR of the eye) all of it, as before.
   const uint mask = dot(origin - eyePosWorld, origin - eyePosWorld) > RT_VIEW_NEAR * RT_VIEW_NEAR ? 0xF7 : 0xFF;
   RT_TRACE_CLOSEST(RAY_FLAG_CULL_BACK_FACING_TRIANGLES, mask, ray, h);
   hit = (RTHitInput)0;
   hitT = tMax;
   if (!h.hit)
      return false;
   hitT = h.t;
   hit.instanceIndex = h.instanceIndex;
   hit.geometryIndex = h.geometryIndex;
   hit.primitiveIndex = h.primitiveIndex;
   hit.barycentrics = h.barycentrics;
   hit.worldToObject = h.worldToObject;
   hit.position = origin + dir * hitT;
   hit.frontFace = h.frontFace;
   hit.coneWidth = startWidth + hitT * spread;
   return true;
}

#ifndef RT_WATER

float4 debugView(uint2 pixel)
{
   float along;
   const float3 dir = pixelRay(pixel, along);
   if (debugMode == 7)
   {
      RayDesc ray;
      ray.Origin = eyePosWorld;
      ray.Direction = dir;
      ray.TMin = nearFar.x / along;
      ray.TMax = nearFar.y / along;
      RTTraceHit h;
      RT_TRACE_CLOSEST(RAY_FLAG_FORCE_OPAQUE, 0xFF, ray, h);
      if (!h.hit)
         return 0;
      return h.frontFace ? float4(1, 0, 0, 1) : float4(0, 1, 0, 1);
   }
   RTHitInput hit;
   float hitT;
   if (!traceClosest(eyePosWorld, dir, nearFar.x / along, nearFar.y / along, pixelSpread, 0.0, hit, hitT))
      return float4(debugMode == 1 ? skyRadiance(dir, 0) : 0, 1.0);

   const RTSurface s = rtGetSurface(hit);
   if (debugMode == 1)
      return float4(shadeHit(s, dir), 1.0);
   if (debugMode == 2)
      return float4(s.baseColor, 1.0);
   if (debugMode == 3)
      return float4(s.N * 0.5 + 0.5, 1.0);
   if (debugMode == 4)
      return float4(s.roughness, s.metalness, 0.0, 1.0);
   if (debugMode == 6)
      return float4(saturate(dot(s.N, sunDir)), sunVisible(s.P + s.N * 0.02) ? 1.0 : 0.0,
                    saturate(length(sunColor) / 4.0), 1.0);
   // Texture LOD, as rtSample picks it for a 1024 texel texture over a metre.
   const float lod = log2(max(hit.coneWidth * 1024.0, 1.0));
   return float4(saturate(lod / 10.0), saturate(1.0 - lod / 10.0), 0.0, 1.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

   if (debugMode == 8 || debugMode == 9)
   {
      const float4 g = deferredTex.Load(int3(tp, 0));
      const float d = gbufferDepth(g);
      if (isSky(d))
      {
         outTex[tp] = 0;
         return;
      }
      if (debugMode == 8)
      {
         outTex[tp] = float4(gbufferNormal(g) * 0.5 + 0.5, 1.0);
         return;
      }
      float dist;
      const float3 P = pixelPosition(id.xy, d, dist);
      float along;
      const float3 dir = pixelRay(id.xy, along);
      RTHitInput hit;
      float hitT;
      if (!traceClosest(eyePosWorld, dir, nearFar.x / along, nearFar.y / along, pixelSpread, 0.0, hit, hitT))
         outTex[tp] = float4(0.0, 0.0, 1.0, 1.0);
      else
         outTex[tp] = float4(saturate(abs(P - hit.position) * 10.0), 1.0);
      return;
   }
   if (debugMode != 0)
   {
      outTex[tp] = debugView(id.xy);
      return;
   }

   const float4 gbuffer = deferredTex.Load(int3(tp, 0));
   const float depth = gbufferDepth(gbuffer);
   const float4 matInfo = matInfoTex.Load(int3(tp, 0));
   // Only metals and wet weather coats show reflections (the probe pass
   // weights the environment by metalness, and a coat by its wetness), and
   // only below the roughness limit.
   if (isSky(depth) || !gbufferReflects(matInfo) || matInfo.b > maxRoughness)
   {
      outTex[tp] = 0;
      return;
   }

   const float3 N = gbufferNormal(gbuffer);
   float distance;
   const float3 P = pixelPosition(id.xy, depth, distance);
   const float3 V = normalize(eyePosWorld - P);
   const float roughness = matInfo.b * 0.92 + 0.04;
   const float alpha = roughness * roughness;

   // A direction from the lobe: the mirror direction about a sampled
   // microfacet normal.
   float3 T, B;
   basis(N, T, B);
   const float3 Ve = float3(dot(V, T), dot(V, B), dot(V, N));
   float3 L = reflect(-V, N);
   if (alpha > 0.002 && Ve.z > 0.0)
   {
      const float3 He = sampleGGXVNDF(Ve, alpha, random2(id.xy, 0));
      const float3 H = T * He.x + B * He.y + N * He.z;
      const float3 Ls = reflect(-V, H);
      if (dot(Ls, N) > 0.0)
         L = Ls;
   }

   const float3 origin = P + N * (0.02 + distance * 0.002);
   RTHitInput hit;
   float hitT;
   // The cone widens with the pixel's footprint and the lobe.
   const float spread = pixelSpread + alpha;
   if (!traceClosest(origin, L, 0.0, maxDistance, spread, distance * pixelSpread, hit, hitT))
   {
      outTex[tp] = 0;
      return;
   }
   const RTSurface s = rtGetSurface(hit);
   // Fireflies from tiny bright highlights cost the denoiser dearly.
   const float3 radiance = min(shadeHit(s, L), 64.0);
   outTex[tp] = float4(radiance, 1.0);
}

#else // RT_WATER

// Water's reflection (RTWaterReflections), in place of PlaneReflector's
// render of the mirrored scene: each texel holds the light coming along the
// camera ray through it, mirrored in the water plane, from where it leaves
// the plane. The water shader reads it at the screen position of its
// surface, as it reads the rendered reflection.
uniform float4 waterPlane;   // world normal, and w where dot(n, P) + w = 0
// The scene's fog: density (0 none), its offset, 1 / atmosphere height; colour.
uniform float4 fogParams;
uniform float3 fogColor;

// What the scene's fog lets through over dist to p, as the raster's fog pass
// (computeSceneFog): thinner with height.
float waterFogClear(float3 p, float dist)
{
   if (fogParams.x <= 0.0)
      return 1.0;
   return saturate(exp(-fogParams.x * (dist - fogParams.y) * (1.0 - p.z * fogParams.z)));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);
   float along;
   const float3 dir = pixelRay(id.xy, along);

   // The mirrored camera, below the plane, sees the reflection through it.
   const float3 n = waterPlane.xyz;
   const float eyeHeight = dot(n, eyePosWorld) + waterPlane.w;
   const float3 mirrorDir = dir - 2.0 * dot(n, dir) * n;
   const float rise = dot(n, mirrorDir);
   if (eyeHeight <= 0.0 || rise <= 1e-5)
   {
      // Its ray never comes up through the water (the camera's ray misses
      // it): the rendered reflection's clear colour.
      outTex[tp] = float4(ambientColor, 1.0);
      return;
   }
   const float toPlane = eyeHeight / rise;
   const float3 origin = eyePosWorld - 2.0 * eyeHeight * n + mirrorDir * toPlane;

   RTHitInput hit;
   float hitT;
   // As far as the view sees, along the whole path: to the water, then up.
   const float reach = max(maxDistance - toPlane, 0.0);
   if (!traceClosest(origin, mirrorDir, 0.0, reach, pixelSpread, toPlane * pixelSpread, hit, hitT))
   {
      // Open sky. The skylight's cubemap was captured at one place in the
      // level, and its horizon holds the land seen from there; the water
      // mirrors the view just above the horizon, so it showed those hills
      // and trees hanging under an empty horizon. It's read no lower than
      // a little above its horizon, where it holds sky. Below that the
      // sky there fades into the fog colour toward the horizon, as the
      // raster's reflection of its sky does: water meets sky without a seam.
      const float lowest = 0.25 * length(mirrorDir.xy);
      const float3 skyDir = normalize(float3(mirrorDir.xy, max(mirrorDir.z, lowest)));
      const float up = saturate(mirrorDir.z / max(lowest, 1e-4));
      outTex[tp] = float4(lerp(fogColor, skyRadiance(skyDir, 0.0), up * up * (3.0 - 2.0 * up)), 1.0);
      return;
   }
   const RTSurface s = rtGetSurface(hit);
   const float clear = waterFogClear(s.P, toPlane + hitT);
   outTex[tp] = float4(lerp(fogColor, shadeHit(s, mirrorDir), clear), 1.0);
}

#endif // RT_WATER
