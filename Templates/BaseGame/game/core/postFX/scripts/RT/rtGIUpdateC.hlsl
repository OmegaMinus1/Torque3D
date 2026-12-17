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

// Ray traced GI, pass 2: one group a probe blends this frame's rays into
// its tiles of the irradiance and distance atlases, then copies the edge
// texels around the tile's border so bilinear sampling wraps the
// octahedron correctly.
//    irradiance  rgb the cosine-weighted light from each direction,
//                a 1, or 0 when many rays hit back faces (inside geometry)
//    distance    r mean ray length near each direction, g its square
// It also moves the probe within its cell (the offsets texture): out
// through the nearest back face when it's inside something, or away from a
// surface it's too close to, which it would otherwise see through or leak
// light past. The trace pass uses the new place from the next frame.

#include "rtGIVolume.hlsl"

Texture2D<float4> rays : register(t0);
RWTexture2D<float4> irradianceAtlas : register(u0);
RWTexture2D<float4> distanceAtlas : register(u1);
RWTexture2D<float4> offsets : register(u2);

uniform float4x4 giRotation;    // must match the trace pass
uniform int giRays;
// Each cascade's first cell this frame (giCascades holds the atlases'),
// and in w 1 if it's updated this frame.
uniform float4 giNewCascades[GI_MAX_CASCADES];
uniform int giReset;            // 1 to start every probe afresh
uniform float giHysteresis;     // share of the old value kept each frame
uniform float giMaxDistance;
uniform int giFrameIndex;
uniform int giRelocate;         // 0 keeps every probe in its cell's middle

#define MAX_RAYS 256

groupshared float4 gRay[MAX_RAYS];
groupshared float3 gDir[MAX_RAYS];
groupshared float4 gIrr[GI_TILE][GI_TILE];
groupshared float2 gDist[GI_TILE][GI_TILE];
// For moving the probe: the nearest back and front face hits, each as a
// key that orders like the distance with the ray's index in its low byte,
// and how many rays hit back faces.
groupshared uint gClosestBack;
groupshared uint gClosestFront;
groupshared uint gBackFaces;
// Each interior texel's luminance this frame and before, and whether the
// probe as a whole changed enough to take this frame's light in faster.
groupshared float2 gLum[GI_TILE][GI_TILE];
groupshared uint gFast;

// How much a probe's mean luminance must change in one frame, as a ratio,
// to count as a real change in the light (a light switched, the sun moved)
// and not noise; and the luminance under which changes count as no
// brighter than that, so noise in the dark doesn't pass for a change.
#define GI_FAST_RATIO 1.8
#define GI_FAST_FLOOR 0.05

float giLuminance(float3 c)
{
   return dot(c, float3(0.2126, 0.7152, 0.0722));
}

uint giHitKey(float d, uint r)
{
   return (asuint(d) & ~0xFFu) | r;
}

float3 giRayDirection(uint i, uint n)
{
   const float golden = 2.39996323;
   const float z = 1.0 - (2.0 * i + 1.0) / n;
   const float r = sqrt(saturate(1.0 - z * z));
   const float phi = i * golden;
   return mul((float3x3)giRotation, float3(cos(phi) * r, sin(phi) * r, z));
}

// The interior texel (0-based) a border texel copies.
int2 giBorderSource(int2 t)
{
   const int n = GI_TILE;
   const bool left = t.x == 0, right = t.x == n + 1;
   const bool top = t.y == 0, bottom = t.y == n + 1;
   int2 src = t;
   if ((left || right) && (top || bottom))
      src = int2(left ? n : 1, top ? n : 1);
   else if (left || right)
      src = int2(left ? 1 : n, n + 1 - t.y);
   else if (top || bottom)
      src = int2(n + 1 - t.x, top ? 1 : n);
   return src - 1;
}

[numthreads(GI_TILE_BORDER, GI_TILE_BORDER, 1)]
void main(uint3 local : SV_GroupThreadID, uint3 group : SV_GroupID)
{
   const uint probe = group.x;
   int3 s;
   const uint c = giProbeCascade(probe, s);
   // The whole group takes the same branches.
   if (c >= (uint)giCascadeCount || giNewCascades[c].w < 0.5)
      return;
   const int3 cell = giCellOf(s, giNewCascades[c].xyz);
   const bool fresh = giReset != 0 || any(cell != giCellOf(s, giCascades[c].xyz));
   // Skipped by the trace pass this frame: keep what it has.
   if (!fresh && giSkipProbe(irradianceAtlas[giTileOrigin(s, c) + 1].a, probe, (uint)giFrameIndex))
      return;
   const uint rayCount = min((uint)giRays, (uint)MAX_RAYS);
   const uint lane = local.y * GI_TILE_BORDER + local.x;
   if (lane == 0)
   {
      gClosestBack = 0xFFFFFFFFu;
      gClosestFront = 0xFFFFFFFFu;
      gBackFaces = 0;
   }
   GroupMemoryBarrierWithGroupSync();
   for (uint i = lane; i < rayCount; i += GI_TILE_BORDER * GI_TILE_BORDER)
   {
      const float4 ray = rays.Load(int3(i, probe, 0));
      gRay[i] = ray;
      gDir[i] = giRayDirection(i, (uint)giRays);
      if (ray.a < 0.0)
      {
         InterlockedAdd(gBackFaces, 1u);
         InterlockedMin(gClosestBack, giHitKey(-ray.a, i));
      }
      else
         InterlockedMin(gClosestFront, giHitKey(ray.a, i));
   }
   GroupMemoryBarrierWithGroupSync();

   if (lane == 0)
   {
      // The rays came from the probe's old place.
      const float spacing = giCascades[c].w;
      const int2 at = giProbeTexel(s, c);
      const float3 old = fresh ? 0 : offsets[at].xyz;
      const float minFront = 0.25 * spacing;
      float3 offset = old;
      if (giRelocate == 0)
         offset = 0;
      else if (gBackFaces * 4 > rayCount)
      {
         // Through the nearest back face.
         const uint r = gClosestBack & 0xFFu;
         offset += gDir[r] * (-gRay[r].a + minFront * 0.5);
      }
      else if (gClosestFront != 0xFFFFFFFFu)
      {
         // Off the nearest surface.
         const uint r = gClosestFront & 0xFFu;
         if (gRay[r].a < minFront)
            offset -= gDir[r] * (minFront - gRay[r].a);
      }
      // Kept within its cell; a move that would leave it isn't taken.
      if (any(abs(offset) > GI_MAX_OFFSET * spacing))
         offset = old;
      offsets[at] = float4(offset, 0.0);
   }

   const int2 tileOrigin = giTileOrigin(s, c);
   const bool interior = local.x >= 1 && local.y >= 1 && local.x <= GI_TILE && local.y <= GI_TILE;
   const int2 t = int2(local.xy) - 1;
   const int2 at = tileOrigin + int2(local.xy);
   float3 irr = 0;
   float2 dist = 0;
   float valid = 0;
   float4 oldIrr = 0;
   float2 oldDist = 0;
   if (interior)
   {
      const float3 texelDir = giOctDecode((float2(t) + 0.5) / GI_TILE * 2.0 - 1.0);
      const float maxDistance = giCascades[c].w * 1.5;

      float irrWeight = 0;
      float distWeight = 0;
      uint backFaces = 0;
      for (uint r = 0; r < rayCount; r++)
      {
         const float4 ray = gRay[r];
         const float c = dot(texelDir, gDir[r]);
         if (ray.a < 0.0)
            backFaces++;
         else if (c > 0.0)
         {
            irr += ray.rgb * c;
            irrWeight += c;
         }
         const float wd = pow(saturate(c), 50.0);
         const float d = min(abs(ray.a), maxDistance);
         dist += float2(d, d * d) * wd;
         distWeight += wd;
      }
      irr = irrWeight > 0.0 ? irr / irrWeight : 0;
      dist = distWeight > 0.0 ? dist / distWeight : float2(maxDistance, maxDistance * maxDistance);
      // Inside geometry: too many rays saw the back of something.
      valid = backFaces * 4 > rayCount ? 0.0 : 1.0;
      if (!fresh)
      {
         oldIrr = irradianceAtlas[at];
         oldDist = distanceAtlas[at].rg;
      }
      gLum[t.y][t.x] = float2(giLuminance(irr), giLuminance(oldIrr.rgb));
   }
   GroupMemoryBarrierWithGroupSync();

   // Big changes (a light switched, the sun moved) are let in faster. That's
   // judged on the whole probe's mean: a texel's light from 32 rays is too
   // noisy to tell a change from noise, above all in shade, where its light
   // is faint and comes from a few rays that found something lit.
   if (lane == 0)
   {
      float2 sum = 0;
      for (uint y = 0; y < GI_TILE; y++)
         for (uint x = 0; x < GI_TILE; x++)
            sum += gLum[y][x];
      const float2 mean = sum / (GI_TILE * GI_TILE) + GI_FAST_FLOOR;
      gFast = max(mean.x / mean.y, mean.y / mean.x) > GI_FAST_RATIO ? 1u : 0u;
   }
   GroupMemoryBarrierWithGroupSync();

   if (interior)
   {
      // A probe that just scrolled into the volume starts afresh.
      if (!fresh)
      {
         const float h = saturate(giHysteresis);
         float hIrr = gFast != 0 ? h * 0.8 : h;
         // Back from being inside (skipped): what it holds is from before it
         // went in, so it takes this frame's light whole. It counts for
         // nothing yet (giValidWeight), and its usual hysteresis takes over
         // from the next frame. A probe hovering near the line keeps its
         // usual hysteresis throughout, so it isn't noisier for hovering.
         if (oldIrr.a < GI_VALID_SKIP)
            hIrr = 0.0;
         // Inside this frame: the rays saw back faces, not light; keep the old.
         irr = valid > 0.5 ? lerp(irr, oldIrr.rgb, hIrr) : oldIrr.rgb;
         dist = lerp(dist, oldDist, h);
         // Whether it's inside, over the last few frames: one frame of
         // noise either side of the line doesn't drop the probe or bring
         // it back at full weight.
         valid = lerp(valid, oldIrr.a, GI_VALID_KEEP);
      }
      gIrr[t.y][t.x] = float4(irr, valid);
      gDist[t.y][t.x] = dist;
   }
   GroupMemoryBarrierWithGroupSync();

   const int2 src = interior ? t : giBorderSource(int2(local.xy));
   irradianceAtlas[at] = gIrr[src.y][src.x];
   distanceAtlas[at] = float4(gDist[src.y][src.x], 0.0, 0.0);
}
