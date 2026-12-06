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


// Ray traced reflections, pass 3: a blur as wide as the surface is rough
// (none on mirrors), kept to pixels of like depth, normal and roughness,
// then faded out toward the roughness limit. Writes #rtReflection, which
// the probe pass puts in place of its cubemaps' specular:
//    rgb  reflected light, times a
//    a    how much of the cubemaps' specular it replaces

#include "rtCommon.hlsl"

Texture2D accumTex : register(t0);
Texture2D metaTex : register(t1);
Texture2D deferredTex : register(t2);
Texture2D matInfoTex : register(t3);
RWTexture2D<float4> outTex : register(u0);

uniform int radius;
uniform float maxRoughness;
uniform float maxHistory;
uniform int debugMode;   // 1: frames blended (white = full); 2: no blur

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

   const float4 centre = accumTex.Load(int3(tp, 0));
   const float4 meta = metaTex.Load(int3(tp, 0));
   const float4 matInfo = matInfoTex.Load(int3(tp, 0));
   if (meta.x <= 0.0)
   {
      outTex[tp] = 0;
      return;
   }
   if (debugMode == 1)
   {
      const float h = meta.x / max(maxHistory, 1.0);
      outTex[tp] = float4(h, h, h, 1.0);
      return;
   }

   // Fade out over the last tenth below the limit.
   const float fade = saturate((maxRoughness - matInfo.b) / max(maxRoughness * 0.1, 0.01));
   const float rough = saturate(matInfo.b / max(maxRoughness, 0.01));
   const int r = debugMode == 2 ? 0 : (int)round(radius * rough);
   if (r <= 0)
   {
      outTex[tp] = centre * fade;
      return;
   }

   const float depth = meta.y;
   const float3 normal = gbufferNormal(deferredTex.Load(int3(tp, 0)));
   const float sigma = max(r * 0.6, 0.5);
   float4 sum = 0;
   float weights = 0;
   for (int y = -r; y <= r; y++)
   {
      for (int x = -r; x <= r; x++)
      {
         const int2 lp = int2(id.xy) + int2(x, y);
         if (any(lp < 0) || any(lp >= int2(viewport.zw)))
            continue;
         const int2 p = texel(lp);
         const float4 m = metaTex.Load(int3(p, 0));
         if (m.x <= 0.0)
            continue;
         const float4 mi = matInfoTex.Load(int3(p, 0));
         const float spatial = exp(-(x * x + y * y) / (2.0 * sigma * sigma));
         const float depthW = saturate(1.0 - abs(m.y - depth) / (depth * 0.01 * (1.0 + abs(x) + abs(y))));
         const float3 n = gbufferNormal(deferredTex.Load(int3(p, 0)));
         const float normalW = pow(saturate(dot(n, normal)), 32.0);
         const float roughW = saturate(1.0 - abs(mi.b - matInfo.b) * 10.0);
         const float w = spatial * depthW * normalW * roughW;
         sum += accumTex.Load(int3(p, 0)) * w;
         weights += w;
      }
   }
   const float4 result = weights > 1e-4 ? sum / weights : centre;
   outTex[tp] = result * fade;
}
