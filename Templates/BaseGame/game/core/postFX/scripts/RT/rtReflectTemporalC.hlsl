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


// Ray traced reflections, pass 2: blends this frame's rays into the
// history, reprojected with the camera by the reflecting surface and the
// object it is on. As reflections move with the view, the history is
// clamped to this frame's neighbourhood and kept short on smooth surfaces,
// whose single ray is already close to the answer.
//    u0  rgb, a as pass 1 gives them, blended
//    u1  x frames blended (0 where no ray is traced), y linear depth

#include "rtCommon.hlsl"
#include "rtMotion.hlsl"

RaytracingAccelerationStructure rtScene : register(t0, space1);
Texture2D rawTex : register(t0);
Texture2D historyTex : register(t1);
Texture2D historyMetaTex : register(t2);
Texture2D deferredTex : register(t3);
Texture2D matInfoTex : register(t4);
RWTexture2D<float4> outTex : register(u0);
RWTexture2D<float4> outMeta : register(u1);

uniform float4x4 prevWorldToScreen;
uniform float3 prevEyePos;
uniform float3 prevCamForward;
uniform int historyValid;
uniform float maxHistory;
uniform float maxRoughness;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

   const float4 raw = rawTex.Load(int3(tp, 0));
   const float depth = gbufferDepth(deferredTex.Load(int3(tp, 0)));
   const float4 matInfo = matInfoTex.Load(int3(tp, 0));
   if (isSky(depth) || matInfo.a < 0.01 || matInfo.b > maxRoughness)
   {
      outTex[tp] = 0;
      outMeta[tp] = float4(0.0, depth, 0.0, 0.0);
      return;
   }

   // Smooth surfaces keep a frame or two, rough ones the full history.
   const float frameLimit = max(1.0, lerp(2.0, maxHistory, saturate(matInfo.b / max(maxRoughness, 0.01))));

   bool reuse = false;
   float4 history = 0;
   float prevFrames = 0;
   if (historyValid != 0)
   {
      float distance;
      const float3 position = pixelPosition(id.xy, depth, distance);
      // Moved with the object under the pixel.
      const float3 prevPosition = rtPreviousPosition(rtScene, position, distance);
      const float4 clip = mul(prevWorldToScreen, float4(prevPosition, 1.0));
      if (clip.w > 0.0)
      {
         const float2 ndc = clip.xy / clip.w;
         const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
         const int2 pixel = int2(floor(uv * viewport.zw));
         if (all(pixel >= 0) && all(pixel < int2(viewport.zw)))
         {
            const float4 meta = historyMetaTex.Load(int3(texel(pixel), 0));
            const float expected = dot(prevPosition - prevEyePos, prevCamForward) / nearFar.y;
            if (meta.x > 0.0 && abs(meta.y - expected) <= 0.02 * expected + 1e-5)
            {
               history = historyTex.Load(int3(texel(pixel), 0));
               prevFrames = meta.x;
               reuse = true;
            }
         }
      }
   }

   if (!reuse || frameLimit <= 1.0)
   {
      outTex[tp] = raw;
      outMeta[tp] = float4(1.0, depth, 0.0, 0.0);
      return;
   }

   // The traced neighbourhood's range bounds what the history may say.
   float4 lo = raw, hi = raw;
   [unroll] for (int y = -1; y <= 1; y++)
   {
      [unroll] for (int x = -1; x <= 1; x++)
      {
         const int2 p = clamp(int2(id.xy) + int2(x, y), int2(0, 0), int2(viewport.zw) - 1);
         const float4 n = rawTex.Load(int3(texel(p), 0));
         const float4 m = matInfoTex.Load(int3(texel(p), 0));
         if (m.a >= 0.01 && m.b <= maxRoughness)
         {
            lo = min(lo, n);
            hi = max(hi, n);
         }
      }
   }
   const float4 previous = clamp(history, lo, hi);

   const float frames = min(prevFrames + 1.0, frameLimit);
   outTex[tp] = lerp(previous, raw, 1.0 / frames);
   outMeta[tp] = float4(frames, depth, 0.0, 0.0);
}
