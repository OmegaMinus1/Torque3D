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

// Ray traced lighting, pass 1: rays from each G-buffer pixel.
//    x  sun visibility (1 lit, 0 shadowed)
//    y  occlusion (0 open, 1 fully occluded)
//    z  linear depth, for the passes after

#include "rtCommon.hlsl"
#define RT_NAN_GUARD   // NaN rays are skipped (rtScene.hlsl)
#include "rtScene.hlsl"

Texture2D deferredTex : register(t0);
Texture2D matInfoTex : register(t1);    // material info: its flag 2 marks hair, 4 skin
// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
RWTexture2D<float4> outTex : register(u0);

uniform float3 sunDir;           // toward the sun
uniform float sunTanHalfAngle;   // the sun's disc
uniform float aoRadius;
uniform int shadowRays;          // 0 when off
uniform int aoRays;              // 0 when off
uniform float aoFoliageOpacity;   // below 0, AO rays test foliage's cut-outs
uniform int frameIndex;
uniform int halfRate;            // 1: half the pixels a frame, a checkerboard that alternates;
                                 // 2: a quarter, one pixel of each 2x2 block in turn

// Two numbers in [0, 1) for a pixel, frame and ray.
float2 random2(uint2 pixel, uint ray)
{
   uint seed = pcgHash(pixel.x + pcgHash(pixel.y + pcgHash((uint)frameIndex * 16u + ray)));
   const float a = (seed & 0xFFFFu) / 65536.0;
   seed = pcgHash(seed);
   const float b = (seed & 0xFFFFu) / 65536.0;
   return float2(a, b);
}

// rtTerrainMask, but from right at the eye (the first person weapon and
// arms) without the shadow-only instances: the player's own body, which
// the view leaves out, would shadow them always.
uint viewMask(float3 origin, float3 dir)
{
   const uint mask = rtTerrainMask(dir);
   const float3 v = origin - eyePosWorld;
   return dot(v, v) < 1.5 * 1.5 ? mask & ~0x04u : mask;
}

// Where a sun shadow ray from the first person weapon and arms leaves the
// metre around the eye (0 from anywhere else). The weapon and arms don't
// shadow themselves from the sun: they move with the view, and the traced
// copy of them, a little off the drawn one, made their shadows flicker.
float viewModelExit(float3 origin, float3 dir)
{
   const float3 v = origin - eyePosWorld;
   const float c = dot(v, v) - 1.0;
   if (c >= 0.0)
      return 0.0;
   const float b = dot(v, dir);
   return -b + sqrt(b * b - c);
}

// True if anything is in the way within tMax. Back faces are skipped: a
// ray that starts just inside a mesh (where the raster surface and the
// traced one differ a little) leaves through one and would hit it.
bool occluded(float3 origin, float3 dir, float tMax, out float hitT, float tMin = 0.0)
{
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = dir;
   ray.TMin = tMin;
   ray.TMax = tMax;
   RTTraceHit h;
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, viewMask(origin, dir), ray, h);
   hitT = h.hit ? h.t : tMax;
   return h.hit;
}

// Sun light reaching a hair pixel along dir: strands in the way (hair
// instances) let a share through each, as light scatters on through hair in
// the path tracer, up to RT_HAIR_SHADOW_CROSSINGS of them; anything else
// stops it. Hit after hit from the nearest, so a solid occluder behind or
// before the strands is never skipped.
#define RT_HAIR_SHADOW_CROSSINGS 4
#define RT_HAIR_SHADOW_TRANSMIT 0.7
float hairSunVisibility(float3 origin, float3 dir, float tMin)
{
   float visibility = 1.0;
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = dir;
   ray.TMin = tMin;
   ray.TMax = 1.0e5;
   [loop]
   for (int k = 0; k <= RT_HAIR_SHADOW_CROSSINGS; k++)
   {
      RTTraceHit h;
      RT_TRACE_CLOSEST(RAY_FLAG_NONE, viewMask(origin, dir), ray, h);
      if (!h.hit)
         return visibility;
      if (rtTablesValid == 0 || h.instanceIndex >= (uint)rtInstanceCount ||
          rtLoadInstance(h.instanceIndex).kind != RT_KIND_CURVE || k == RT_HAIR_SHADOW_CROSSINGS)
         return k == RT_HAIR_SHADOW_CROSSINGS ? visibility : 0.0;
      visibility *= RT_HAIR_SHADOW_TRANSMIT;
      ray.TMin = h.t + 1e-4;
   }
   return visibility;
}

// How much what lies within tMax occludes an AO ray, by the hit's distance,
// at hitT. With aoFoliageOpacity at 0 or more, alpha-tested geometry
// (foliage) is taken for solid and its hits count that much: rays starting
// in grass and leaves meet so many of its triangles that testing their
// cut-outs costs several times the rest of the ray.
float aoOcclusion(float3 origin, float3 dir, float tMax)
{
   float hitT;
   if (aoFoliageOpacity < 0.0)
      return occluded(origin, dir, tMax, hitT) ? 1.0 - (hitT / tMax) * (hitT / tMax) : 0.0;
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = dir;
   ray.TMin = 0.0;
   ray.TMax = tMax;
   RTTraceHit h;
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES | RAY_FLAG_FORCE_OPAQUE,
                viewMask(origin, dir), ray, h);
   if (!h.hit)
      return 0.0;
   // Near hits count fully, ones at the edge of the radius fade out.
   const float f = h.t / tMax;
   const float weight = rtIsAlphaTested(h.instanceIndex, h.primitiveIndex) ? aoFoliageOpacity : 1.0;
   return (1.0 - f * f) * weight;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   // At half rate the dispatch is half as wide, each thread taking every
   // other pixel of its row, so no lanes idle on the pixels left out; the
   // temporal pass fills those from their neighbours.
   uint2 pixel = id.xy;
   if (halfRate == 1)
      pixel.x = id.x * 2u + ((id.y + (uint)frameIndex) & 1u);
   else if (halfRate == 2)
      pixel = id.xy * 2u + quarterRateOffset((uint)frameIndex);
   if (!inViewport(pixel))
      return;
   const int2 tp = texel(pixel);

   const float4 gbuffer = deferredTex.Load(int3(tp, 0));
   const float depth = gbufferDepth(gbuffer);
   if (isSky(depth))
   {
      outTex[tp] = float4(1.0, 0.0, depth, 1.0);
      return;
   }

   const float3 normal = gbufferNormal(gbuffer);
   float distance;
   const float3 position = pixelPosition(pixel, depth, distance);
   // Off the surface, further for far pixels whose depth is coarser.
   const float3 origin = position + normal * (0.02 + distance * 0.002);

   // Hair: its normal points out of the tuft, so its far side faces away
   // from the sun but is lit through the strands (lighting.hlsl wraps the
   // light round it): traced whichever way it faces.
   const uint matFlags = uint(round(matInfoTex.Load(int3(tp, 0)).r * 255.0));
   const bool hair = (matFlags & 2u) != 0;
   // Skin (flag 4): lighting.hlsl wraps the light past its terminator, under
   // a softened shadow, so it is traced there too.
   const float litReach = (matFlags & 4u) != 0 ? -0.9 : 0.0;

   float visibility = 1.0;
   if (shadowRays > 0)
   {
      visibility = 0.0;
      if (hair)
      {
         float3 t, b;
         basis(sunDir, t, b);
         for (int i = 0; i < shadowRays; i++)
         {
            const float2 u = random2(pixel, i);
            const float r = sqrt(u.x) * sunTanHalfAngle;
            const float phi = u.y * 6.2831853;
            const float3 dir = normalize(sunDir + (t * cos(phi) + b * sin(phi)) * r);
            visibility += hairSunVisibility(origin, dir, viewModelExit(origin, dir));
         }
         visibility /= shadowRays;
      }
      else if (dot(normal, sunDir) > litReach)
      {
         float3 t, b;
         basis(sunDir, t, b);
         for (int i = 0; i < shadowRays; i++)
         {
            // A point on the sun's disc.
            const float2 u = random2(pixel, i);
            const float r = sqrt(u.x) * sunTanHalfAngle;
            const float phi = u.y * 6.2831853;
            const float3 dir = normalize(sunDir + (t * cos(phi) + b * sin(phi)) * r);
            float hitT;
            if (!occluded(origin, dir, 1.0e5, hitT, viewModelExit(origin, dir)))
               visibility += 1.0;
         }
         visibility /= shadowRays;
      }
   }

   float occlusion = 0.0;
   if (aoRays > 0)
   {
      float3 t, b;
      basis(normal, t, b);
      for (int i = 0; i < aoRays; i++)
      {
         // Cosine-weighted over the hemisphere.
         const float2 u = random2(pixel, 8 + i);
         const float r = sqrt(u.x);
         const float phi = u.y * 6.2831853;
         const float3 dir = t * (r * cos(phi)) + b * (r * sin(phi)) + normal * sqrt(max(1.0 - u.x, 0.0));
         occlusion += aoOcclusion(origin, dir, aoRadius);
      }
      occlusion /= aoRays;
   }

   outTex[tp] = float4(visibility, occlusion, depth, 1.0);
}
