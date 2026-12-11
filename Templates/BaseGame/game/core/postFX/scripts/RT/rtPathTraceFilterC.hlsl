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

// The path traced view's denoiser and resolve (RTPathTrace), one kernel per
// define:
//
//    PT_DEMOD    divides the average by the base colour, so the filter blurs
//                light and not texture, and pulls each pixel down to twice
//                the brightest of its neighbours (fireflies); alpha is its
//                luminance then, which every step keeps
//    PT_ATROUS   one step of an edge-aware a-trous blur (B3 kernel, 5x5,
//                taps stepSize apart), kept from crossing edges in normal,
//                distance, light and base colour. The light compared is the
//                unblurred one in alpha: compared after earlier steps, a
//                pixel they darkened a little preferred darker neighbours
//                the next, and a small real shadow grew into a blotch
//                gridded by the steps.
//    PT_RESOLVE  multiplies the base colour back in (the average comes
//                premultiplied by coverage, god rays over the sky added);
//                alpha is how much of the pixel's samples met something
//                (the raster's sky shows through the rest)
//
// The filter softens as samples gather; the C++ side runs fewer steps, then
// none.

#include "rtCommon.hlsl"

Texture2D<float4> colorTex : register(t0);    // demod/resolve: the average; a-trous: the last step
Texture2D<float4> guideTex : register(t1);    // normal, distance (w -1 for the sky)
Texture2D<float4> albedoTex : register(t2);
Texture2D<float4> accumTex : register(t3);    // resolve: the average, for its coverage
RWTexture2D<float4> outTex : register(u0);

uniform int stepSize;
uniform float sigmaL;
uniform float totalSamples;
uniform int demodulated;       // resolve: the input is divided by the base colour

float3 albedoOf(int2 p)
{
   return max(pow(abs(albedoTex.Load(int3(p, 0)).rgb), 2.2), 0.02);
}

float luma(float3 c)
{
   return dot(c, float3(0.2126, 0.7152, 0.0722));
}

int2 clampToView(int2 p)
{
   return clamp(p, int2(viewport.xy), int2(viewport.xy + viewport.zw) - 1);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

#if defined(PT_DEMOD)
   const float4 c = colorTex.Load(int3(tp, 0));
   const bool sky = guideTex.Load(int3(tp, 0)).w < 0.0;
   float3 d = sky ? c.rgb : c.rgb / albedoOf(tp);
   float brightest = 0.0;
   for (int y = -1; y <= 1; y++)
   {
      for (int x = -1; x <= 1; x++)
      {
         if (x == 0 && y == 0)
            continue;
         const int2 q = clampToView(tp + int2(x, y));
         const float3 n = colorTex.Load(int3(q, 0)).rgb;
         brightest = max(brightest, luma(guideTex.Load(int3(q, 0)).w < 0.0 ? n : n / albedoOf(q)));
      }
   }
   const float l = luma(d);
   if (l > 2.0 * brightest && l > 0.0)
      d *= 2.0 * brightest / l;
   // The filter's targets are half floats: past 65504 a value is infinite,
   // and the weights it meets NaN, a black square the size of the blur.
   d = clamp(d, 0.0, 16384.0);
   outTex[tp] = float4(d, luma(d));

#elif defined(PT_ATROUS)
   static const float kernel[5] = { 1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };
   const float4 c = colorTex.Load(int3(tp, 0));
   const float4 g = guideTex.Load(int3(tp, 0));
   if (g.w < 0.0)
   {
      outTex[tp] = c;      // the sky: nothing to blur
      return;
   }
   const float3 a = albedoTex.Load(int3(tp, 0)).rgb;
   const float lc = c.a;
   float3 sum = 0;
   float wsum = 0;
   for (int y = -2; y <= 2; y++)
   {
      for (int x = -2; x <= 2; x++)
      {
         const int2 q = tp + int2(x, y) * stepSize;
         if (any(q < int2(viewport.xy)) || any(q >= int2(viewport.xy + viewport.zw)))
            continue;
         const float4 gq = guideTex.Load(int3(q, 0));
         if (gq.w < 0.0)
            continue;
         const float4 cq = colorTex.Load(int3(q, 0));
         const float wn = pow(saturate(dot(g.xyz, gq.xyz)), 64.0);
         const float wd = exp(-abs(g.w - gq.w) / (0.02 * g.w * stepSize + 0.001));
         const float wl = exp(-abs(lc - cq.a) / (sigmaL * (lc + cq.a) * 0.5 + 1e-3));
         const float3 da = abs(a - albedoTex.Load(int3(q, 0)).rgb);
         const float wa = exp(-4.0 * (da.x + da.y + da.z));
         const float w = kernel[x + 2] * kernel[y + 2] * wn * wd * wl * wa;
         sum += cq.rgb * w;
         wsum += w;
      }
   }
   outTex[tp] = float4(wsum > 0.0 ? sum / wsum : c.rgb, c.a);

#elif defined(PT_RESOLVE)
   const float4 c = colorTex.Load(int3(tp, 0));
   const bool sky = guideTex.Load(int3(tp, 0)).w < 0.0;
   const float3 rgb = demodulated != 0 && !sky ? c.rgb * albedoOf(tp) : c.rgb;
   const float coverage = demodulated != 0 ? accumTex.Load(int3(tp, 0)).a : c.a;
   outTex[tp] = float4(rgb, saturate(coverage / max(totalSamples, 1.0)));
#endif
}
