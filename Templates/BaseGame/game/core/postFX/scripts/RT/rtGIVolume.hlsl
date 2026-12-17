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

// The ray traced GI probe volume (RTGI in the engine): grids of probes
// around the camera, each probe with a small octahedral map of the
// irradiance reaching it from every direction and of how far its rays went
// (the mean and mean square, so a point behind a wall can tell the probe
// can't see it). The grids are cascades, nested and centred on the camera,
// each spacing its probes wider than the one before, so the finest covers
// what's near and the coarser ones what's further off. A grid is fixed in
// the world and scrolls a whole cell at a time: a probe's place in the
// atlases is its world cell modulo the counts, in its cascade's band of
// rows. A probe may be moved within its cell, out of the geometry it would
// be in or close to (rtGIUpdateC.hlsl); the offsets texture holds that,
// a texel a probe.

#ifndef _RTGIVOLUME_HLSL_
#define _RTGIVOLUME_HLSL_

#define GI_TILE 8                  // interior texels per probe tile side
#define GI_TILE_BORDER (GI_TILE + 2)

#define GI_MAX_CASCADES 4

// Each cascade's first world cell (integers) as its atlas tiles hold it,
// and in w the metres between its probes.
uniform float4 giCascades[GI_MAX_CASCADES];
uniform int giCascadeCount;
uniform float3 giCounts;           // probes along x, y, z in every cascade
uniform float2 giAtlasSize;        // texels

// The probe pass holds irradiance as the cubemaps do, sRGB encoded
// (irradianceP.hlsl); the volume holds it linear.
float3 giToGamma(float3 c)
{
   c = max(c, 0.0);
   return c < 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

float3 giToLinear(float3 c)
{
   c = max(c, 0.0);
   return c < 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

// A unit direction to the octahedron's [-1, 1] square, and back.
float2 giOctEncode(float3 n)
{
   n /= abs(n.x) + abs(n.y) + abs(n.z);
   float2 o = n.xy;
   if (n.z < 0.0)
      o = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
   return o;
}

float3 giOctDecode(float2 o)
{
   float3 n = float3(o, 1.0 - abs(o.x) - abs(o.y));
   if (n.z < 0.0)
      n.xy = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
   return normalize(n);
}

// Where probe storage index s (x, y, z) of cascade c keeps its tile: x and
// z along the atlas's width, y down it within the cascade's band.
int2 giTileOrigin(int3 s, uint c)
{
   return int2((s.x + s.z * (int)giCounts.x) * GI_TILE_BORDER, (s.y + (int)c * (int)giCounts.y) * GI_TILE_BORDER);
}

// A probe's texel in the offsets texture.
int2 giProbeTexel(int3 s, uint c)
{
   return int2(s.x + s.z * (int)giCounts.x, s.y + (int)c * (int)giCounts.y);
}

// How far a probe may be moved from its cell's middle, along each axis, as
// a share of the spacing.
#define GI_MAX_OFFSET 0.45

// The cascade and storage index of probe p, counting through every
// cascade's probes in turn (the ray texture's rows, the update's groups).
uint giProbeCascade(uint p, out int3 s)
{
   const int3 n = int3(giCounts);
   const uint perCascade = (uint)(n.x * n.y * n.z);
   const uint c = p / perCascade;
   const uint l = p - c * perCascade;
   s = int3(l % n.x, (l / n.x) % n.y, l / (n.x * n.y));
   return c;
}

int3 giStorageOf(int3 cell)
{
   const int3 n = int3(giCounts);
   return ((cell % n) + n) % n;
}

// The world cell a storage index holds, for a volume starting at origin.
int3 giCellOf(int3 s, float3 origin)
{
   const int3 o = int3(origin);
   const int3 n = int3(giCounts);
   return o + ((((s - o) % n) + n) % n);
}

// Probes sit in the middle of their cells, off the whole-metre planes that
// floors and walls so often lie on: a probe in a surface sees through it.
float3 giProbePosition(int3 cell, float spacing)
{
   return (float3(cell) + 0.5) * spacing;
}

// A probe's irradiance a is how sure it is that it's not inside geometry,
// over the last few frames (rtGIUpdateC.hlsl): each frame keeps this share
// of the old value and takes the rest from this frame's rays (1 outside, 0
// inside). From 1, two frames inside take it under GI_VALID_FULL's ramp to
// half weight; a single noisy frame takes it to 0.7, still full weight.
#define GI_VALID_KEEP 0.7
// Under this it counts for nothing when sampled, at GI_VALID_FULL and above
// fully, smoothly between: a probe fades out and back in, not pops.
#define GI_VALID_NONE 0.3
#define GI_VALID_FULL 0.7
// Under this it is taken for inside and traced only one frame in
// GI_INVALID_RECHECK, to notice when the geometry around it moves.
#define GI_VALID_SKIP 0.25
#define GI_INVALID_RECHECK 8

bool giSkipProbe(float probeValid, uint probe, uint frameIndex)
{
   return probeValid < GI_VALID_SKIP && ((probe + frameIndex) % GI_INVALID_RECHECK) != 0;
}

// How much a probe counts when sampled, from its irradiance a.
float giValidWeight(float probeValid)
{
   return smoothstep(GI_VALID_NONE, GI_VALID_FULL, probeValid);
}

// Atlas uv of direction dir in a probe's tile, for bilinear sampling.
float2 giTileUV(int3 s, uint c, float3 dir)
{
   const float2 o = giOctEncode(dir) * 0.5 + 0.5;
   const float2 texelPos = float2(giTileOrigin(s, c)) + 1.0 + o * GI_TILE;
   return texelPos / giAtlasSize;
}

#ifdef GI_SAMPLE_VOLUME
Texture2D giIrradiance : register(GI_IRRADIANCE_REGISTER);
Texture2D giDistance : register(GI_DISTANCE_REGISTER);
#ifdef GI_OFFSETS_STORAGE
// Through a storage slot, where a pass has no texture stage left (it is
// only ever loaded).
RWTexture2D<float4> giOffsets : register(GI_OFFSETS_REGISTER);
#define GI_LOAD_OFFSET(t) giOffsets[t]
#else
Texture2D giOffsets : register(GI_OFFSETS_REGISTER);
#define GI_LOAD_OFFSET(t) giOffsets.Load(int3(t, 0))
#endif
SamplerState giSampler : register(GI_SAMPLER_REGISTER);

// Irradiance (linear) at P on a surface facing N, seen from V (toward the
// viewer), from the eight probes of cascade c around it; a is how much the
// cascade covers P (0 outside it, fading over its last cell, or 0 if none
// of the eight is usable).
float4 giSampleCascade(float3 P, float3 N, float3 V, uint c)
{
   const float spacing = giCascades[c].w;
   // Off the surface a little, toward the viewer, so the surface's own
   // probes don't see themselves behind it.
   const float3 biased = P + (N * 0.2 + V * 0.8) * (0.3 * spacing);
   const float3 g = biased / spacing - 0.5;
   const int3 base = int3(floor(g));
   const float3 f = g - float3(base);

   const float3 lo = giCascades[c].xyz;
   const float3 hi = lo + giCounts - 1.0;
   if (any(float3(base) < lo) || any(float3(base) + 1.0 > hi))
      return 0;
   // Fades out over the outermost cell on each side.
   const float3 edge = min(float3(base) + f - lo, hi - (float3(base) + f));
   const float coverage = saturate(min(min(edge.x, edge.y), edge.z));

   float3 sum = 0;
   float weightSum = 0;
   [unroll]
   for (uint i = 0; i < 8; i++)
   {
      const int3 offset = int3(i & 1, (i >> 1) & 1, (i >> 2) & 1);
      const int3 cell = base + offset;
      const int3 s = giStorageOf(cell);
      const float3 probe = giProbePosition(cell, spacing) + GI_LOAD_OFFSET(giProbeTexel(s, c)).xyz;

      const float3 trilinear = lerp(1.0 - f, f, float3(offset));
      float weight = trilinear.x * trilinear.y * trilinear.z;

      // Probes behind the surface count for little.
      const float3 toProbe = normalize(probe - P);
      const float facing = (dot(toProbe, N) + 1.0) * 0.5;
      weight *= facing * facing + 0.2;

      // Chebyshev: can the probe see the (biased) point?
      const float3 fromProbe = biased - probe;
      const float r = length(fromProbe);
      const float2 uv = giTileUV(s, c, fromProbe / max(r, 1e-4));
      const float2 moments = giDistance.SampleLevel(giSampler, uv, 0).rg;
      if (r > moments.x)
      {
         const float variance = abs(moments.y - moments.x * moments.x);
         const float d = r - moments.x;
         float chebyshev = variance / (variance + d * d);
         chebyshev = max(chebyshev * chebyshev * chebyshev, 0.0);
         weight *= max(chebyshev, 0.05);
      }

      // Very small weights fall away faster, so they don't smear light.
      weight = max(weight, 1e-6);
      if (weight < 0.2)
         weight = weight * weight * weight * 25.0;

      const float4 irr = giIrradiance.SampleLevel(giSampler, giTileUV(s, c, N), 0);
      // Little or nothing for a probe inside geometry.
      weight *= giValidWeight(irr.a);
      sum += irr.rgb * weight;
      weightSum += weight;
   }
   if (weightSum < 1e-5)
      return 0;
   return float4(sum / weightSum, coverage);
}

// The volume's irradiance (linear) at P: the finest cascade that covers it,
// blending into the next one out over its edge. a is how much the volume
// covers P in all.
float4 giSampleVolume(float3 P, float3 N, float3 V)
{
   float3 sum = 0;
   float covered = 0;
   for (int c = 0; c < giCascadeCount && covered < 0.999; c++)
   {
      const float4 v = giSampleCascade(P, N, V, (uint)c);
      const float w = v.a * (1.0 - covered);
      sum += v.rgb * w;
      covered += w;
   }
   return covered > 0.0 ? float4(sum / covered, covered) : 0;
}
#endif

#endif
