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

// Ray traced lighting, pass 3: one step of an edge-avoiding a-trous
// wavelet filter, after Schied et al., "Spatiotemporal Variance-Guided
// Filtering" (2017). It runs a few times, with taps 1, 2, 4, ... pixels
// apart; each step blends a 3x3 B-spline of taps that lie on the same
// surface (by normal, and by depth against the centre's plane) and whose
// values are close in light of how noisy the pixel is (its variance, which
// the step filters too). So the
// filter spreads wide where few frames have built up and the rays disagree,
// and keeps edges, contact shadows and detail where the history has
// settled.
//    t0, u0  x sun visibility   y occlusion   z, w their variance
// The last step writes, in place of u0, the masks the lighting reads:
//    u1  #rtShadowMask   r = sun visibility
//    u2  #rtAOMask       r = occlusion (as the SSAO mask)

#include "rtCommon.hlsl"

Texture2D filterTex : register(t0);
Texture2D deferredTex : register(t1);
Texture2D historyTex : register(t2);   // w frames blended, for debugMode 1
RWTexture2D<float4> filterOut : register(u0);
RWTexture2D<float4> shadowOut : register(u1);
RWTexture2D<float4> aoOut : register(u2);

uniform int stepSize;    // pixels between taps; 0 passes the input through
uniform int lastStep;
uniform float maxHistory;
uniform int debugMode;   // 1: history length

static const float kKernel[2] = { 0.5, 0.25 };
static const float kValueSigma = 4.0;
static const float kLog2e = 1.4426950409;

// The G-buffer's normal in view space, which is all comparing two needs.
float3 viewNormal(float4 gbuffer)
{
   const float2 xy = gbuffer.xy;
   const float q = dot(xy, xy);
   const float a = sqrt(max(1.0 - q * 0.25, 0.0));
   return float3(a * xy.x, -1.0 + q * 0.5, a * xy.y);
}

// How alike two normals are: their cosine to the power 16.
float normalWeight(float3 a, float3 b)
{
   float c = saturate(dot(a, b));
   c *= c; c *= c; c *= c; c *= c;
   return c;
}

float depthAt(int2 pixel)
{
   pixel = clamp(pixel, int2(0, 0), int2(viewport.zw) - 1);
   return gbufferDepth(deferredTex.Load(int3(texel(pixel), 0)));
}

// The variance at a pixel, smoothed over its 3x3 neighbourhood, which
// steadies the edge test against the variance's own noise. Only the first
// step needs to: the steps filter the variance as they go.
float2 smoothedVariance(int2 pixel)
{
   float2 sum = 0;
   float weights = 0;
   [unroll] for (int y = -1; y <= 1; y++)
   {
      [unroll] for (int x = -1; x <= 1; x++)
      {
         const int2 p = pixel + int2(x, y);
         if (any(p < 0) || any(p >= int2(viewport.zw)))
            continue;
         const float w = kKernel[abs(x)] * kKernel[abs(y)];
         sum += filterTex.Load(int3(texel(p), 0)).zw * w;
         weights += w;
      }
   }
   return sum / weights;
}

// The next step's input, or from the last step the masks.
void writeOut(int2 tp, float4 value)
{
   if (lastStep != 0)
   {
      shadowOut[tp] = float4(value.x, value.x, value.x, 1.0);
      aoOut[tp] = float4(value.y, value.y, value.y, 1.0);
   }
   else
      filterOut[tp] = value;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 pixel = int2(id.xy);
   const int2 tp = texel(pixel);

   const float4 centre = filterTex.Load(int3(tp, 0));
   const float4 gbuffer = deferredTex.Load(int3(tp, 0));
   const float depth = gbufferDepth(gbuffer);
   if (debugMode == 1 && lastStep != 0)
   {
      const float h = isSky(depth) ? 0.0 : historyTex.Load(int3(tp, 0)).w / maxHistory;
      writeOut(tp, float4(h, h, 0.0, 0.0));
      return;
   }
   if (isSky(depth))
   {
      writeOut(tp, float4(1.0, 0.0, 0.0, 0.0));
      return;
   }
   if (stepSize <= 0)
   {
      writeOut(tp, centre);
      return;
   }

   const float3 normal = viewNormal(gbuffer);
   // How depth changes across the screen here, so a tap can be tested
   // against the plane of the centre's surface: the gentler side of each
   // axis, so a neighbouring edge doesn't tilt it.
   const float2 ahead = float2(depthAt(pixel + int2(1, 0)), depthAt(pixel + int2(0, 1))) - depth;
   const float2 behind = depth - float2(depthAt(pixel - int2(1, 0)), depthAt(pixel - int2(0, 1)));
   const float2 gradient = float2(abs(ahead.x) < abs(behind.x) ? ahead.x : behind.x,
                                  abs(ahead.y) < abs(behind.y) ? ahead.y : behind.y) * stepSize;
   // exp2 scale of how far off the plane a tap is: a little slack for
   // curved surfaces, more the further the plane is extrapolated.
   const float3 depthScale = kLog2e / (0.25 * abs(float3(gradient.x, gradient.y, abs(gradient.x) + abs(gradient.y))) + depth * 2e-3);
   const float2 variance = stepSize == 1 ? smoothedVariance(pixel) : centre.zw;
   const float2 valueScale = kLog2e / (kValueSigma * sqrt(variance) + 1e-3);

   // The centre tap: every weight but the kernel's is 1.
   const float wc = kKernel[0] * kKernel[0];
   float2 sum = centre.xy * wc;
   float2 varianceSum = centre.zw * wc * wc;
   float2 weights = wc;
   [unroll] for (int y = -1; y <= 1; y++)
   {
      [unroll] for (int x = -1; x <= 1; x++)
      {
         if (x == 0 && y == 0)
            continue;
         const int2 lp = pixel + int2(x, y) * stepSize;
         if (any(lp < 0) || any(lp >= int2(viewport.zw)))
            continue;
         const int2 p = texel(lp);
         const float4 g = deferredTex.Load(int3(p, 0));
         const float d = gbufferDepth(g);
         if (isSky(d))
            continue;
         const float4 s = filterTex.Load(int3(p, 0));
         const float scale = x == 0 ? depthScale.y : (y == 0 ? depthScale.x : depthScale.z);
         const float2 w = kKernel[abs(x)] * kKernel[abs(y)] * normalWeight(viewNormal(g), normal) *
                          exp2(-abs(d - depth - dot(gradient, float2(x, y))) * scale - abs(s.xy - centre.xy) * valueScale);
         sum += s.xy * w;
         varianceSum += s.zw * w * w;
         weights += w;
      }
   }
   writeOut(tp, float4(sum / weights, varianceSum / (weights * weights)));
}
