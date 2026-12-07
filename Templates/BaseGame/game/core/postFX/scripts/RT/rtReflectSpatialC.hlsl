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

// Ray traced reflections, pass 3: one step of an edge-avoiding a-trous
// wavelet filter, after Schied et al., "Spatiotemporal Variance-Guided
// Filtering" (2017). It runs a few times, with taps 1, 2, 4, ... pixels
// apart; each step blends a 3x3 B-spline of taps on pixels of like
// normal and roughness, near the centre's plane, whose luminance is close
// in light of how noisy the pixel is (its variance, which the step filters
// too). A pixel takes only
// the steps that stay within a reach as wide as its surface is rough, so
// mirrors aren't blurred at all.
//    t0, u0  rgb, a as the temporal pass gives them
//    t1, u1  x the luminance's variance
// The last step, in place of u0 and u1, fades them out toward the
// roughness limit and writes #rtReflection, which the probe pass puts in
// place of its cubemaps' specular:
//    u2  rgb reflected light, times a; a how much of the cubemaps' specular
//        it replaces

#include "rtCommon.hlsl"

Texture2D colourTex : register(t0);
Texture2D varianceTex : register(t1);
Texture2D guideTex : register(t2);     // depth, encoded normal, roughness (-1: no ray)
Texture2D metaTex : register(t3);      // x frames blended, for debugMode 1
RWTexture2D<float4> colourOut : register(u0);
RWTexture2D<float4> varianceOut : register(u1);
RWTexture2D<float4> reflectionOut : register(u2);

uniform int stepSize;    // pixels between taps; 0 passes the input through
uniform int lastStep;
uniform int radius;      // reach in pixels at the roughness limit
uniform float maxRoughness;
uniform float maxHistory;
uniform int debugMode;   // 1: frames blended (white = full); 2: no blur

static const float kKernel[2] = { 0.5, 0.25 };
static const float kValueSigma = 4.0;
static const float kLog2e = 1.4426950409;

// The G-buffer's encoded normal in view space, which is all comparing two
// needs.
float3 viewNormal(float2 xy)
{
   const float q = dot(xy, xy);
   const float a = sqrt(max(1.0 - q * 0.25, 0.0));
   return float3(a * xy.x, -1.0 + q * 0.5, a * xy.y);
}

// How alike two normals are: their cosine to the power 32.
float normalWeight(float3 a, float3 b)
{
   float c = saturate(dot(a, b));
   c *= c; c *= c; c *= c; c *= c; c *= c;
   return c;
}

float luminance(float3 c)
{
   return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float depthAt(int2 pixel, float fallback)
{
   pixel = clamp(pixel, int2(0, 0), int2(viewport.zw) - 1);
   const float4 g = guideTex.Load(int3(texel(pixel), 0));
   return g.w >= 0.0 ? g.x : fallback;
}

// The variance at a pixel, smoothed over its 3x3 neighbourhood, which
// steadies the edge test against the variance's own noise. Only the first
// step needs to: the steps filter the variance as they go.
float smoothedVariance(int2 pixel)
{
   float sum = 0;
   float weights = 0;
   [unroll] for (int y = -1; y <= 1; y++)
   {
      [unroll] for (int x = -1; x <= 1; x++)
      {
         const int2 p = pixel + int2(x, y);
         if (any(p < 0) || any(p >= int2(viewport.zw)))
            continue;
         const int2 t = texel(p);
         if (guideTex.Load(int3(t, 0)).w < 0.0)
            continue;
         const float w = kKernel[abs(x)] * kKernel[abs(y)];
         sum += varianceTex.Load(int3(t, 0)).x * w;
         weights += w;
      }
   }
   return weights > 0.0 ? sum / weights : 0.0;
}

// The next step's input, or from the last step the target.
void writeOut(int2 tp, float4 colour, float variance, float fade)
{
   if (lastStep != 0)
      reflectionOut[tp] = colour * fade;
   else
   {
      colourOut[tp] = colour;
      varianceOut[tp] = variance;
   }
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 pixel = int2(id.xy);
   const int2 tp = texel(pixel);

   const float4 guide = guideTex.Load(int3(tp, 0));
   if (guide.w < 0.0)
   {
      writeOut(tp, 0, 0, 0);
      return;
   }
   const float4 centre = colourTex.Load(int3(tp, 0));
   const float centreVariance = varianceTex.Load(int3(tp, 0)).x;
   if (debugMode == 1 && lastStep != 0)
   {
      const float h = metaTex.Load(int3(tp, 0)).x / max(maxHistory, 1.0);
      writeOut(tp, float4(h, h, h, 1.0), 0, 1.0);
      return;
   }

   // Fade out over the last tenth below the limit.
   const float roughness = guide.w;
   const float fade = saturate((maxRoughness - roughness) / max(maxRoughness * 0.1, 0.01));
   const float rough = saturate(roughness / max(maxRoughness, 0.01));
   const float reach = debugMode == 2 ? 0.0 : radius * rough;
   // A step reaches as far as its tap spacing.
   if (stepSize <= 0 || stepSize > reach)
   {
      writeOut(tp, centre, centreVariance, fade);
      return;
   }

   const float depth = guide.x;
   const float3 normal = viewNormal(guide.yz);
   // How depth changes across the screen here, so a tap can be tested
   // against the plane of the centre's surface: the gentler side of each
   // axis, so a neighbouring edge doesn't tilt it.
   const float2 ahead = float2(depthAt(pixel + int2(1, 0), depth), depthAt(pixel + int2(0, 1), depth)) - depth;
   const float2 behind = depth - float2(depthAt(pixel - int2(1, 0), depth), depthAt(pixel - int2(0, 1), depth));
   const float2 gradient = float2(abs(ahead.x) < abs(behind.x) ? ahead.x : behind.x,
                                  abs(ahead.y) < abs(behind.y) ? ahead.y : behind.y) * stepSize;
   // exp2 scale of how far off the plane a tap is: a little slack for
   // curved surfaces, more the further the plane is extrapolated.
   const float3 depthScale = kLog2e / (0.25 * abs(float3(gradient.x, gradient.y, abs(gradient.x) + abs(gradient.y))) + depth * 2e-3);
   const float variance = stepSize == 1 ? smoothedVariance(pixel) : centreVariance;
   const float valueScale = kLog2e / (kValueSigma * sqrt(variance) + 1e-3);
   const float centreLum = luminance(centre.rgb);

   const float wc = kKernel[0] * kKernel[0];
   float4 sum = centre * wc;
   float varianceSum = centreVariance * wc * wc;
   float weights = wc;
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
         const float4 g = guideTex.Load(int3(p, 0));
         if (g.w < 0.0)
            continue;
         const float4 s = colourTex.Load(int3(p, 0));
         const float scale = x == 0 ? depthScale.y : (y == 0 ? depthScale.x : depthScale.z);
         const float roughW = saturate(1.0 - abs(g.w - roughness) * 10.0);
         const float w = kKernel[abs(x)] * kKernel[abs(y)] * roughW * normalWeight(viewNormal(g.yz), normal) *
                         exp2(-abs(g.x - depth - dot(gradient, float2(x, y))) * scale - abs(luminance(s.rgb) - centreLum) * valueScale);
         sum += s * w;
         varianceSum += varianceTex.Load(int3(p, 0)).x * w * w;
         weights += w;
      }
   }
   writeOut(tp, sum / weights, varianceSum / (weights * weights), fade);
}
