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
RWTexture2D<float4> outTex : register(u0);

uniform float4x4 prevWorldToScreen;
uniform float3 prevEyePos;
uniform float3 prevCamForward;
uniform int historyValid;
uniform float maxHistory;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

   const float4 raw = rawTex.Load(int3(tp, 0));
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

   // The neighbourhood's range bounds what the history may say.
   float2 lo = raw.xy, hi = raw.xy;
   [unroll] for (int y = -1; y <= 1; y++)
   {
      [unroll] for (int x = -1; x <= 1; x++)
      {
         const int2 p = clamp(int2(id.xy) + int2(x, y), int2(0, 0), int2(viewport.zw) - 1);
         const float4 n = rawTex.Load(int3(texel(p), 0));
         if (!isSky(n.z))
         {
            lo = min(lo, n.xy);
            hi = max(hi, n.xy);
         }
      }
   }
   const float2 previous = clamp(history.xy, lo, hi);

   const float frames = min(history.w + 1.0, maxHistory);
   const float2 blended = lerp(previous, raw.xy, 1.0 / frames);
   outTex[tp] = float4(blended, depth, frames);
}
