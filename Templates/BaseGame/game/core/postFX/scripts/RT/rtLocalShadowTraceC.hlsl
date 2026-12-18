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

// Shadows of point and spot lights, one ray a light from one pixel of each
// 2x2 block (the block's top left): texel h of the masks is pixel 2h of the
// view. Up to 16 lights, a channel each: mask m holds lights 4m to 4m+3. 1 is lit, 0 shadowed; a pixel the light doesn't reach (facing
// away, beyond its range, outside its cone) is 1. The light shaders read
// their channel and upsample it (rtLocalShadow.hlsl). Hair (material info
// flag 2) is traced whichever way it faces, and strands in the way let a
// share through: its channels hold the light that gets through, 0 to 1.

#include "rtCommon.hlsl"
#define RT_NAN_GUARD   // NaN rays are skipped (rtScene.hlsl)
#include "rtScene.hlsl"

#define RT_LOCAL_SLOTS 16

Texture2D deferredTex : register(t0);
Texture2D matInfoTex : register(t1);    // material info: its flag 2 marks hair
// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
RWTexture2D<float4> outMask0 : register(u0);
RWTexture2D<float4> outMask1 : register(u1);
RWTexture2D<float4> outMask2 : register(u2);
RWTexture2D<float4> outMask3 : register(u3);

uniform int lightCount;
uniform float4 lightPos[RT_LOCAL_SLOTS];     // xyz, 1 / range squared
uniform float4 lightSpotDir[RT_LOCAL_SLOTS]; // the spot's direction, w 1 for a spot
uniform float4 lightSpot[RT_LOCAL_SLOTS];    // cos of the outer half angle, inner minus outer

// As the light shaders gate their rays: facing the light, inside its
// falloff (getDistanceAtt) and, for spots, its cone (getSpotAngleAtt).
bool reaches(uint i, float3 position, float3 normal, bool hair, out float3 toLight)
{
   toLight = lightPos[i].xyz - position;
   const float sqrDist = dot(toLight, toLight);
   if (sqrDist * lightPos[i].w >= 1.0 || (!hair && dot(normal, toLight) <= 0.0))
      return false;
   if (lightSpotDir[i].w > 0.0)
   {
      const float cd = max(dot(lightSpotDir[i].xyz, -toLight * rsqrt(max(sqrDist, 1.0e-8))), 0.0);
      if (saturate((cd - lightSpot[i].x / (cd * 1.001)) / lightSpot[i].y) <= 0.0)
         return false;
   }
   return true;
}

// 1 if nothing is between the surface at @a position and the light.
float visibility(float3 position, float3 normal, float distance, float3 lightPosition)
{
   // Off the surface, further for far pixels whose depth is coarser.
   const float3 origin = position + normal * (0.02 + distance * 0.002);
   const float3 toLight = lightPosition - origin;
   const float len = sqrt(dot(toLight, toLight));
   if (len <= 0.01)
      return 1.0;
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = toLight / len;
   ray.TMin = 0.0;
   ray.TMax = len - 0.01;
   // Back faces are skipped: a ray starting just inside a mesh would meet its own.
   RTTraceHit h;
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, rtLocalShadowMask(ray.Direction), ray, h);
   return h.hit ? 0.0 : 1.0;
}

// As visibility, for hair: strands (hair instances) on the way let
// RT_HAIR_SHADOW_TRANSMIT through each, up to RT_HAIR_SHADOW_CROSSINGS of
// them, nearest first; anything else stops the light (as RT mode's sun).
#define RT_HAIR_SHADOW_CROSSINGS 4
#define RT_HAIR_SHADOW_TRANSMIT 0.7
float hairVisibility(float3 position, float3 normal, float distance, float3 lightPosition)
{
   const float3 origin = position + normal * (0.02 + distance * 0.002);
   const float3 toLight = lightPosition - origin;
   const float len = sqrt(dot(toLight, toLight));
   if (len <= 0.01)
      return 1.0;
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = toLight / len;
   ray.TMin = 0.0;
   ray.TMax = len - 0.01;
   float v = 1.0;
   [loop]
   for (int k = 0; k <= RT_HAIR_SHADOW_CROSSINGS; k++)
   {
      RTTraceHit h;
      RT_TRACE_CLOSEST(RAY_FLAG_NONE, rtLocalShadowMask(ray.Direction), ray, h);
      if (!h.hit)
         return v;
      if (rtTablesValid == 0 || h.instanceIndex >= (uint)rtInstanceCount ||
          rtLoadInstance(h.instanceIndex).kind != RT_KIND_CURVE)
         return 0.0;
      if (k == RT_HAIR_SHADOW_CROSSINGS)
         return v;
      v *= RT_HAIR_SHADOW_TRANSMIT;
      ray.TMin = h.t + 1e-4;
   }
   return v;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint2 pixel = id.xy * 2u;
   if (!inViewport(pixel))
      return;

   // One bit per light, set when the light is blocked. A bit mask stays in
   // registers on every GPU; an array indexed by the loop counter may not.
   uint blocked = 0u;
   // Hair's: how much of each light gets through (lit, 1, where none reaches).
   bool hair = false;
   float4 hairVis[4] = { float4(1, 1, 1, 1), float4(1, 1, 1, 1), float4(1, 1, 1, 1), float4(1, 1, 1, 1) };
   const float4 gbuffer = deferredTex.Load(int3(texel(pixel), 0));
   const float depth = gbufferDepth(gbuffer);
   if (!isSky(depth))
   {
      const float3 normal = gbufferNormal(gbuffer);
      float distance;
      const float3 position = pixelPosition(pixel, depth, distance);
      hair = (uint(round(matInfoTex.Load(int3(texel(pixel), 0)).r * 255.0)) & 2u) != 0;
      for (int i = 0; i < lightCount; i++)
      {
         float3 toLight;
         if (!reaches(i, position, normal, hair, toLight))
            continue;
         if (hair)
         {
            const float v = hairVisibility(position, normal, distance, lightPos[i].xyz);
            hairVis[i >> 2][i & 3] = v;
         }
         else if (visibility(position, normal, distance, lightPos[i].xyz) == 0.0)
            blocked |= 1u << uint(i);
      }
   }
   const uint4 shift = uint4(0u, 1u, 2u, 3u);
   const float4 vis0 = hair ? hairVis[0] : float4(((blocked >> shift) & 1u) == 0u);
   const float4 vis1 = hair ? hairVis[1] : float4(((blocked >> (shift + 4u)) & 1u) == 0u);
   const float4 vis2 = hair ? hairVis[2] : float4(((blocked >> (shift + 8u)) & 1u) == 0u);
   const float4 vis3 = hair ? hairVis[3] : float4(((blocked >> (shift + 12u)) & 1u) == 0u);
   const int2 h = int2(id.xy);
   outMask0[h] = vis0;
   outMask1[h] = vis1;
   // Masks past the lights in use are left as they were: nothing reads them.
   if (lightCount > 8)
      outMask2[h] = vis2;
   if (lightCount > 12)
      outMask3[h] = vis3;
}
