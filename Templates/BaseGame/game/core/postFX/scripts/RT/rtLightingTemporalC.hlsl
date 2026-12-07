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
//    x  sun visibility   y  occlusion   z  linear depth   w  frames blended

#include "rtCommon.hlsl"
#include "rtMotion.hlsl"

RaytracingAccelerationStructure rtScene : register(t0, space1);
Texture2D rawTex : register(t0);
Texture2D historyTex : register(t1);
#ifdef RT_HALF_RATE
Texture2D deferredTex : register(t2);
#endif
RWTexture2D<float4> outTex : register(u0);

uniform float4x4 prevWorldToScreen;
uniform float3 prevEyePos;
uniform float3 prevCamForward;
uniform int historyValid;
uniform float maxHistory;
uniform int frameIndex;

// Whether the trace pass ran on this pixel this frame: all of them, or with
// RT_HALF_RATE one colour of a checkerboard that alternates each frame.
bool tracedNow(int2 pixel)
{
#ifdef RT_HALF_RATE
   return ((pixel.x + pixel.y + frameIndex) & 1) == 0;
#else
   return true;
#endif
}

// The 3x3 neighbourhood's range of this frame's rays, which bounds what the
// history may say; only pixels traced this frame count.
void neighbourRange(int2 pixel, inout float2 lo, inout float2 hi)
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

// This frame's rays for a pixel and its neighbourhood's range in one sweep.
// A pixel the trace left out takes the average of its traced edge
// neighbours at about its depth (with none, its own ray from two frames
// ago). The range spans the traced pixels of a 5x5 window, a dozen or so as
// many as full rate's 3x3 has: a narrower range would hold the history to
// this frame's noise.
float4 halfRateSample(int2 pixel, uint2 local, out float2 lo, out float2 hi)
{
   const int2 tp = texel(pixel);
   const float4 own = gRaw[local.y + 2][local.x + 2];
   const bool traced = own.w > 0.5;
   const float depth = traced ? own.z : gbufferDepth(deferredTex.Load(int3(tp, 0)));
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
         if (abs(x) + abs(y) == 1 && abs(n.z - depth) <= 0.02 * depth + 1e-5)
         {
            sum += n.xy;
            weights += 1.0;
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

#ifdef RT_HALF_RATE
   float2 lo, hi;
   const float4 raw = halfRateSample(int2(id.xy), local.xy, lo, hi);
#else
   const float4 raw = rawTex.Load(int3(tp, 0));
#endif
   const float depth = raw.z;
   if (isSky(depth) || historyValid == 0)
   {
      outTex[tp] = float4(raw.xy, depth, 1.0);
      return;
   }

   float distance;
   const float3 position = pixelPosition(id.xy, depth, distance);

   // Where this point was on screen last frame, moved with its object.
   const float3 prevPosition = rtPreviousPosition(rtScene, position, distance);
   bool reuse = false;
   float4 history = 0;
   const float4 clip = mul(prevWorldToScreen, float4(prevPosition, 1.0));
   if (clip.w > 0.0)
   {
      const float2 ndc = clip.xy / clip.w;
      const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
      const int2 pixel = int2(floor(uv * viewport.zw));
      if (all(pixel >= 0) && all(pixel < int2(viewport.zw)))
      {
         history = historyTex.Load(int3(texel(pixel), 0));
         const float expected = dot(prevPosition - prevEyePos, prevCamForward) / nearFar.y;
         reuse = !isSky(history.z) && abs(history.z - expected) <= 0.02 * expected + 1e-5;
      }
   }

   if (!reuse)
   {
      outTex[tp] = float4(raw.xy, depth, 1.0);
      return;
   }

#ifndef RT_HALF_RATE
   float2 lo = raw.xy, hi = raw.xy;
   neighbourRange(int2(id.xy), lo, hi);
#endif
   const float2 previous = clamp(history.xy, lo, hi);

   const float frames = min(history.w + 1.0, maxHistory);
   const float2 blended = lerp(previous, raw.xy, 1.0 / frames);
   outTex[tp] = float4(blended, depth, frames);
}
