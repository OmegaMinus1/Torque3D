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
//    u1  x frames blended (0 where no ray is traced), y linear depth,
//        z, w the first and second moments of luminance, blended
//    u2  x the luminance's variance, for the spatial passes
//        (rtReflectSpatialC.hlsl): from the moments once a few frames have
//        built up, before that from this frame's 3x3 neighbourhood
//    u3  what the spatial passes compare pixels by, in one load: x linear
//        depth, y, z the G-buffer's encoded normal, w roughness (-1 where no
//        ray is traced)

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
RWTexture2D<float4> outVariance : register(u2);
RWTexture2D<float4> outGuide : register(u3);

uniform float4x4 prevWorldToScreen;
uniform float3 prevEyePos;
uniform float3 prevCamForward;
uniform int historyValid;
uniform float maxHistory;
uniform float maxRoughness;

// Luminance, capped so its square stays within half floats.
float rtLuminance(float3 c)
{
   return min(dot(c, float3(0.2126, 0.7152, 0.0722)), 200.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

   const float4 raw = rawTex.Load(int3(tp, 0));
   const float4 gbuffer = deferredTex.Load(int3(tp, 0));
   const float depth = gbufferDepth(gbuffer);
   const float4 matInfo = matInfoTex.Load(int3(tp, 0));
   if (isSky(depth) || matInfo.a < 0.01 || matInfo.b > maxRoughness)
   {
      outTex[tp] = 0;
      outMeta[tp] = float4(0.0, depth, 0.0, 0.0);
      outVariance[tp] = 0;
      outGuide[tp] = float4(depth, gbuffer.xy, -1.0);
      return;
   }
   outGuide[tp] = float4(depth, gbuffer.xy, matInfo.b);

   // The traced neighbourhood's range bounds what the history may say; its
   // spread is the variance while the history is short.
   float4 lo = raw, hi = raw;
   float lumSum = 0, lumSumSq = 0, count = 0;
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
            const float l = rtLuminance(n.rgb);
            lumSum += l;
            lumSumSq += l * l;
            count += 1.0;
         }
      }
   }
   const float lumMean = lumSum / max(count, 1.0);
   const float spreadVariance = count >= 2.0 ? max(lumSumSq / count - lumMean * lumMean, 0.0) : 0.0;
   const float lum = rtLuminance(raw.rgb);

   // Smooth surfaces keep a frame or two, rough ones the full history.
   const float frameLimit = max(1.0, lerp(2.0, maxHistory, saturate(matInfo.b / max(maxRoughness, 0.01))));

   bool reuse = false;
   float4 history = 0;
   float prevFrames = 0;
   float2 prevMoments = 0;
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
               prevMoments = meta.zw;
               reuse = true;
            }
         }
      }
   }

   if (!reuse || frameLimit <= 1.0)
   {
      outTex[tp] = raw;
      outMeta[tp] = float4(1.0, depth, lum, lum * lum);
      outVariance[tp] = spreadVariance;
      return;
   }

   const float4 previous = clamp(history, lo, hi);

   const float frames = min(prevFrames + 1.0, frameLimit);
   const float4 blended = lerp(previous, raw, 1.0 / frames);
   const float2 moments = lerp(prevMoments, float2(lum, lum * lum), 1.0 / frames);
   outTex[tp] = blended;
   outMeta[tp] = float4(frames, depth, moments);
   const float temporalVariance = max(moments.y - moments.x * moments.x, 0.0);
   outVariance[tp] = lerp(spreadVariance, temporalVariance, saturate((frames - 1.0) / 3.0));
}
