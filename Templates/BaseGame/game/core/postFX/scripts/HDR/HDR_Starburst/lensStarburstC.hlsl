//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D fork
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


// The lens starburst's FFT (LensStarburstPostEffect): the bright scene in a
// padded grid of gridSize cells, its transform, times the kernels', and
// back. The grid holds two complex values a cell: R + iG and B + i0. One
// kernel per define:
//
//    SB_PACK       the source (the exposed half-resolution scene) averaged
//                  over each cell of imageRect, past the threshold as the
//                  bloom's (nothing outside imageRect: the padding); with
//                  showPattern, one light in the middle instead
//    SB_LINES      an FFT of every row (or column) in place, a line a thread
//                  group: Stockham radix 2 (after Eric Bainville's "OpenCL
//                  Fast Fourier Transform") in group shared memory, both
//                  complex values at once; direction -1 forward, +1 inverse
//    SB_MULTIPLY   the transform times the kernels' (real: Kr, Kg, Kb),
//                  red and green parted by symmetry: with X = F(R + iG),
//                  F(R) = (X(f) + X*(-f)) / 2 and F(G) = (X(f) - X*(-f)) / 2i,
//                  so F(R) Kr + i F(G) Kg = X (Kr + Kg) / 2 + X*(-f) (Kr - Kg) / 2;
//                  the inverse's 1 / (W H) and the intensity folded in

#define PI 3.14159265358979
#define MAX_FFT 512

uniform int2 gridSize;
uniform float4 imageRect;       // cells: x, y, width, height
uniform float threshold;
uniform float intensity;        // over W H
uniform int vertical;
uniform float direction;
uniform int showPattern;        // SB_PACK: one light in the middle instead of the source

#if defined(SB_PACK)

Texture2D<float4> sourceTex : register(t0);
RWTexture2D<float4> gridOut : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const int2 cell = int2(id.xy);
   if (cell.x >= gridSize.x || cell.y >= gridSize.y)
      return;
   const float2 local = float2(cell) - imageRect.xy;
   float3 col = 0;
   if (all(local >= 0) && all(local < imageRect.zw))
   {
      // 3 x 3 texels spread over the cell: a light a texel wide isn't missed.
      uint w, h;
      sourceTex.GetDimensions(w, h);
      const float2 size = float2(w, h);
      const float2 cellTexels = size / imageRect.zw;
      for (int j = 0; j < 3; j++)
         for (int i = 0; i < 3; i++)
         {
            const float2 p = (local + (float2(i, j) + 0.5) / 3.0) * cellTexels;
            const int2 t = clamp(int2(p), int2(0, 0), int2(size) - 1);
            col += max(sourceTex.Load(int3(t, 0)).rgb, 0.0);
         }
      col /= 9.0;
      const float brightness = max(col.r, max(col.g, col.b));
      col *= saturate(brightness - threshold) / max(brightness, 0.0001);
   }
   if (showPattern)
      col = all(cell == int2(imageRect.xy + imageRect.zw * 0.5)) ? 100.0 : 0.0;
   gridOut[cell] = float4(col.r, col.g, col.b, 0.0);
}

#elif defined(SB_LINES)

RWTexture2D<float4> data : register(u0);
groupshared float4 buf[2 * MAX_FFT];

int2 texelOf(int ln, int x)
{
   return vertical ? int2(ln, x) : int2(x, ln);
}

float2 cmul(float2 a, float2 b)
{
   return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

[numthreads(256, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
   const int n = vertical ? gridSize.y : gridSize.x;
   const int ln = int(gid.x);
   const int lid = int(tid.x);
   const int halfN = n / 2;
   for (int x = lid; x < n; x += 256)
      buf[x] = data[texelOf(ln, x)];
   GroupMemoryBarrierWithGroupSync();
   int src = 0, dst = n;
   for (int p = 1; p < n; p *= 2)
   {
      for (int i = lid; i < halfN; i += 256)
      {
         const int k = i & (p - 1);
         const float4 u0 = buf[src + i];
         float4 u1 = buf[src + i + halfN];
         const float angle = direction * PI * k / p;
         const float2 w = float2(cos(angle), sin(angle));
         u1 = float4(cmul(u1.xy, w), cmul(u1.zw, w));
         const int j = i * 2 - k;
         buf[dst + j] = u0 + u1;
         buf[dst + j + p] = u0 - u1;
      }
      GroupMemoryBarrierWithGroupSync();
      const int s = src; src = dst; dst = s;
   }
   for (int x2 = lid; x2 < n; x2 += 256)
      data[texelOf(ln, x2)] = buf[src + x2];
}

#elif defined(SB_MULTIPLY)

Texture2D<float4> gridIn : register(t0);
Texture2D<float4> kernelTex : register(t1);
RWTexture2D<float4> gridOut : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const int2 f = int2(id.xy);
   if (f.x >= gridSize.x || f.y >= gridSize.y)
      return;
   const int2 fm = (gridSize - f) % gridSize;
   const float4 a = gridIn.Load(int3(f, 0));
   const float2 xm = gridIn.Load(int3(fm, 0)).xy;
   const float3 k = kernelTex.Load(int3(f, 0)).rgb;
   const float2 rg = a.xy * ((k.r + k.g) * 0.5) + float2(xm.x, -xm.y) * ((k.r - k.g) * 0.5);
   gridOut[f] = float4(rg, a.zw * k.b) * intensity;
}

#endif
