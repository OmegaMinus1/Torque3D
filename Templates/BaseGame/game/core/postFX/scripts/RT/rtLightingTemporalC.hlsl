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

// Ray traced lighting, pass 2: blends this frame's rays into the history.
// The history is reprojected with the camera and the object under each
// pixel (rtMotion.hlsl), and dropped where the depth it saw doesn't match
// (disocclusion); it is also clamped to the range of this frame's
// neighbourhood, so moving shadows don't smear for long.
//    u0  x sun visibility   y occlusion   z linear depth   w frames blended
//    u1  the second moments, blended the same way: x of visibility, y of
//        occlusion
//    u2  what the spatial passes filter (rtLightingSpatialC.hlsl): x, y the
//        blended values, z, w their variance; from the moments once a few
//        frames have built up, before that from the 3x3 (5x5 at half rate)
//        neighbourhood of this frame's rays

#include "rtCommon.hlsl"
#include "rtMotion.hlsl"

RaytracingAccelerationStructure rtScene : register(t0, space1);
Texture2D rawTex : register(t0);
Texture2D historyTex : register(t1);
#ifdef RT_HALF_RATE
Texture2D deferredTex : register(t2);
#endif
Texture2D historyMomentsTex : register(t3);
RWTexture2D<float4> outTex : register(u0);
RWTexture2D<float4> outMoments : register(u1);
RWTexture2D<float4> outFilter : register(u2);

uniform float4x4 prevWorldToScreen;
uniform float3 prevEyePos;
uniform float3 prevCamForward;
uniform int historyValid;
uniform float maxHistory;
uniform int frameIndex;

// Whether the trace pass ran on this pixel this frame: all of them, with
// RT_HALF_RATE one colour of a checkerboard that alternates each frame, or
// with RT_QUARTER_RATE too one pixel of each 2x2 block in turn.
bool tracedNow(int2 pixel)
{
#if defined(RT_QUARTER_RATE)
   return all(uint2(pixel & 1) == quarterRateOffset((uint)frameIndex));
#elif defined(RT_HALF_RATE)
   return ((pixel.x + pixel.y + frameIndex) & 1) == 0;
#else
   return true;
#endif
}

// Sums of this frame's rays and their squares over a neighbourhood, for
// its variance.
struct Spread
{
   float2 sum;
   float2 sumSq;
   float count;
};

float2 spreadVariance(Spread s)
{
   if (s.count < 2.0)
      return 0;
   const float2 mean = s.sum / s.count;
   return max(s.sumSq / s.count - mean * mean, 0.0);
}

void addSpread(inout Spread s, float2 v)
{
   s.sum += v;
   s.sumSq += v * v;
   s.count += 1.0;
}

// The 3x3 neighbourhood's range of this frame's rays, which bounds what the
// history may say, and their spread; only pixels traced this frame count.
void neighbourRange(int2 pixel, inout float2 lo, inout float2 hi, inout Spread spread)
{
   [unroll] for (int y = -1; y <= 1; y++)
   {
      [unroll] for (int x = -1; x <= 1; x++)
      {
         const int2 p = clamp(pixel + int2(x, y), int2(0, 0), int2(viewport.zw) - 1);
         if (!tracedNow(p))
            continue;
         const float4 n = rawTex.Load(int3(texel(p), 0));
         if (!isSky(n.z))
         {
            lo = min(lo, n.xy);
            hi = max(hi, n.xy);
            addSpread(spread, n.xy);
         }
      }
   }
}

#ifdef RT_HALF_RATE
// The group's 8x8 pixels and a 2 pixel border of this frame's rays, loaded
// once into shared memory: xyz the raw texel, w 1 if traced this frame.
// Coordinates are clamped to the viewport, as single loads would be.
groupshared float4 gRaw[12][12];

void loadGroupRaw(uint2 group, uint lane)
{
   const int2 base = int2(group) * 8 - 2;
   for (uint i = lane; i < 144; i += 64)
   {
      const int2 o = int2(i % 12, i / 12);
      const int2 p = clamp(base + o, int2(0, 0), int2(viewport.zw) - 1);
      gRaw[o.y][o.x] = float4(rawTex.Load(int3(texel(p), 0)).xyz, tracedNow(p) ? 1.0 : 0.0);
   }
}

// The G-buffer's normal in view space (as rtLightingSpatialC.hlsl reads it).
float3 viewNormal(float4 gbuffer)
{
   const float2 xy = gbuffer.xy;
   const float q = dot(xy, xy);
   const float a = sqrt(max(1.0 - q * 0.25, 0.0));
   return float3(a * xy.x, -1.0 + q * 0.5, a * xy.y);
}

// This frame's rays for a pixel and its neighbourhood's range in one sweep.
// A pixel the trace left out takes the average of its traced edge
// neighbours at about its depth and facing about its way (with none, its
// own ray from two frames ago): where a wall meets the floor, both are at
// the same depth, and a lit wall must not fill a shadowed floor. The range spans the traced pixels of a 5x5 window, a dozen or so as
// many as full rate's 3x3 has: a narrower range would hold the history to
// this frame's noise.
float4 halfRateSample(int2 pixel, uint2 local, out float2 lo, out float2 hi, inout Spread spread)
{
   const int2 tp = texel(pixel);
   const float4 own = gRaw[local.y + 2][local.x + 2];
   const bool traced = own.w > 0.5;
   const float4 gbuffer = traced ? 0 : deferredTex.Load(int3(tp, 0));
   const float depth = traced ? own.z : gbufferDepth(gbuffer);
   const float3 normal = viewNormal(gbuffer);
   lo = 1.0e9;
   hi = -1.0e9;
   float2 sum = 0;
   float weights = 0;
   [unroll] for (int y = -2; y <= 2; y++)
   {
      [unroll] for (int x = -2; x <= 2; x++)
      {
         const float4 n = gRaw[local.y + 2 + y][local.x + 2 + x];
         if (n.w < 0.5 || isSky(n.z))
            continue;
         lo = min(lo, n.xy);
         hi = max(hi, n.xy);
         addSpread(spread, n.xy);
#ifdef RT_QUARTER_RATE
         // A quarter rate pixel's traced neighbours may be diagonal.
         const bool adjacent = abs(x) <= 1 && abs(y) <= 1;
#else
         const bool adjacent = abs(x) + abs(y) == 1;
#endif
         if (!traced && adjacent && abs(n.z - depth) <= 0.02 * depth + 1e-5)
         {
            const int2 p = clamp(pixel + int2(x, y), int2(0, 0), int2(viewport.zw) - 1);
            if (dot(viewNormal(deferredTex.Load(int3(texel(p), 0))), normal) >= 0.9)
            {
               sum += n.xy;
               weights += 1.0;
            }
         }
      }
   }
   float2 xy = own.xy;
   if (!traced && weights > 0.0)
      xy = sum / weights;
   if (isSky(depth))
      xy = float2(1.0, 0.0);
   lo = min(lo, xy);
   hi = max(hi, xy);
   return float4(xy, depth, 1.0);
}
#endif

// A pixel with no history: this frame's rays, with the neighbourhood's
// spread for their variance.
void writeFresh(int2 tp, float2 value, float depth, Spread spread)
{
   outTex[tp] = float4(value, depth, 1.0);
   outMoments[tp] = float4(value * value, 0.0, 0.0);
   outFilter[tp] = float4(value, spreadVariance(spread));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 local : SV_GroupThreadID, uint3 group : SV_GroupID)
{
#ifdef RT_HALF_RATE
   // Every lane loads its share before any leaves.
   loadGroupRaw(group.xy, local.y * 8 + local.x);
   GroupMemoryBarrierWithGroupSync();
#endif
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

   Spread spread;
   spread.sum = 0;
   spread.sumSq = 0;
   spread.count = 0;
#ifdef RT_HALF_RATE
   float2 lo, hi;
   const float4 raw = halfRateSample(int2(id.xy), local.xy, lo, hi, spread);
#else
   const float4 raw = rawTex.Load(int3(tp, 0));
   float2 lo = raw.xy, hi = raw.xy;
   if (!isSky(raw.z))
      neighbourRange(int2(id.xy), lo, hi, spread);
#endif
   const float depth = raw.z;
   if (isSky(depth))
   {
      outTex[tp] = float4(raw.xy, depth, 1.0);
      outMoments[tp] = float4(raw.xy * raw.xy, 0.0, 0.0);
      outFilter[tp] = float4(raw.xy, 0.0, 0.0);
      return;
   }
   if (historyValid == 0)
   {
      writeFresh(tp, raw.xy, depth, spread);
      return;
   }

   float distance;
   const float3 position = pixelPosition(id.xy, depth, distance);

   // Where this point was on screen last frame, moved with its object.
   const float3 prevPosition = rtPreviousPosition(rtScene, position, distance);
   bool reuse = false;
   float4 history = 0;
   float2 historyMoments = 0;
   const float4 clip = mul(prevWorldToScreen, float4(prevPosition, 1.0));
   if (clip.w > 0.0)
   {
      const float2 ndc = clip.xy / clip.w;
      const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
      const int2 pixel = int2(floor(uv * viewport.zw));
      if (all(pixel >= 0) && all(pixel < int2(viewport.zw)))
      {
         history = historyTex.Load(int3(texel(pixel), 0));
         historyMoments = historyMomentsTex.Load(int3(texel(pixel), 0)).xy;
         const float expected = dot(prevPosition - prevEyePos, prevCamForward) / nearFar.y;
         reuse = !isSky(history.z) && abs(history.z - expected) <= 0.02 * expected + 1e-5;
      }
   }

   if (!reuse)
   {
      writeFresh(tp, raw.xy, depth, spread);
      return;
   }

   const float2 previous = clamp(history.xy, lo, hi);

   const float frames = min(history.w + 1.0, maxHistory);
   const float2 blended = lerp(previous, raw.xy, 1.0 / frames);
   const float2 moments = lerp(historyMoments, raw.xy * raw.xy, 1.0 / frames);
   outTex[tp] = float4(blended, depth, frames);
   outMoments[tp] = float4(moments, 0.0, 0.0);
   // The neighbourhood's spread until the moments have enough frames.
   const float2 temporalVariance = max(moments - blended * blended, 0.0);
   const float2 variance = lerp(spreadVariance(spread), temporalVariance, saturate((frames - 1.0) / 3.0));
   outFilter[tp] = float4(blended, variance);
}
