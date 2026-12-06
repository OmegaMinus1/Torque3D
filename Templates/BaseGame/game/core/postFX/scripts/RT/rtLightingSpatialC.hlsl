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

// Ray traced lighting, pass 3: a depth- and normal-aware blur of the
// blended results, wide where little history has built up and narrow where
// much has. Writes the masks the lighting reads:
//    u0  #rtShadowMask   r = sun visibility
//    u1  #rtAOMask       r = occlusion (as the SSAO mask)

#include "rtCommon.hlsl"

Texture2D accumTex : register(t0);
Texture2D deferredTex : register(t1);
RWTexture2D<float4> shadowOut : register(u0);
RWTexture2D<float4> aoOut : register(u1);

uniform float maxHistory;
uniform int radius;
uniform int debugMode;   // 1: history length

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

   const float4 centre = accumTex.Load(int3(tp, 0));
   const float depth = centre.z;
   if (debugMode == 1)
   {
      const float h = isSky(depth) ? 0.0 : centre.w / maxHistory;
      shadowOut[tp] = float4(h, h, h, 1.0);
      aoOut[tp] = float4(h, h, h, 1.0);
      return;
   }
   if (isSky(depth) || radius <= 0)
   {
      const float s = isSky(depth) ? 1.0 : centre.x;
      const float o = isSky(depth) ? 0.0 : centre.y;
      shadowOut[tp] = float4(s, s, s, 1.0);
      aoOut[tp] = float4(o, o, o, 1.0);
      return;
   }

   const float3 normal = gbufferNormal(deferredTex.Load(int3(tp, 0)));
   const float settled = saturate((centre.w - 1.0) / max(maxHistory - 1.0, 1.0));
   const int r = max(1, (int)round(lerp((float)radius, 1.0, settled)));
   const float sigma = max(r * 0.6, 0.5);

   float2 sum = 0;
   float weights = 0;
   for (int y = -r; y <= r; y++)
   {
      for (int x = -r; x <= r; x++)
      {
         const int2 lp = int2(id.xy) + int2(x, y);
         if (any(lp < 0) || any(lp >= int2(viewport.zw)))
            continue;
         const int2 p = texel(lp);
         const float4 s = accumTex.Load(int3(p, 0));
         if (isSky(s.z))
            continue;
         const float spatial = exp(-(x * x + y * y) / (2.0 * sigma * sigma));
         const float depthW = saturate(1.0 - abs(s.z - depth) / (depth * 0.01 * (1.0 + abs(x) + abs(y))));
         const float3 n = gbufferNormal(deferredTex.Load(int3(p, 0)));
         const float normalW = pow(saturate(dot(n, normal)), 16.0);
         const float w = spatial * depthW * normalW;
         sum += s.xy * w;
         weights += w;
      }
   }
   const float2 result = weights > 1e-4 ? sum / weights : centre.xy;
   shadowOut[tp] = float4(result.x, result.x, result.x, 1.0);
   aoOut[tp] = float4(result.y, result.y, result.y, 1.0);
}
