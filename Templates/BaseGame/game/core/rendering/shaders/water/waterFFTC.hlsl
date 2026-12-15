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

// The FFT ocean (WaterFFT): Tessendorf's ocean from the JONSWAP spectrum in
// four cascades, each a square of fftSize texels tiling at its own patch
// size, side by side in one RGBA32F texture. One kernel per define:
//
//    FFT_SPECTRUM  h(k, t) from h0(k) (made here from hashed Gaussian noise,
//                  so nothing is uploaded) and the two choppy spectra:
//                  xy = h + i Dx, zw = Dy, two complex values a texel
//    FFT_LINES     an inverse FFT of every row (or column) of every cascade
//                  in place, a line a thread group: Stockham radix 2 (after
//                  Eric Bainville's "OpenCL Fast Fourier Transform") in
//                  group shared memory, both complex values at once
//    FFT_UNPACK    one cascade's displacement (x, y, height) and its slopes
//                  and Jacobian (z: below 1 where the surface folds: foam)
//                  from wrap-round central differences
//
// The spectrum, cascades and foam follow Raphael Basso's JONSWAP FFT ocean
// sample (github.com/arabasso/gamedev, MIT).
//
// Torque is Z up: the spectrum's k is (x, y), its height is z.

#define PI 3.14159265358979
#define GRAVITY 9.81
#define MAX_FFT 512

uniform int fftSize;
uniform float4 patchSizes;      // each cascade's size, metres
uniform float time;
uniform float4 spectrum;        // wind speed (m/s), fetch (m), JONSWAP gamma, height scale
uniform float2 windDir;
uniform int seed;
uniform float choppiness;
uniform int vertical;           // FFT_LINES: the columns
uniform int cascade;            // FFT_UNPACK

#if defined(FFT_SPECTRUM)

RWTexture2D<float4> specOut : register(u0);

uint hash(uint x)
{
   x ^= x >> 16; x *= 0x7feb352du;
   x ^= x >> 15; x *= 0x846ca68bu;
   x ^= x >> 16;
   return x;
}

// Two standard normal numbers for one texel of one cascade (Box-Muller).
float2 gaussian(int c, int2 t)
{
   uint h = hash(uint(seed) * 0x9e3779b9u ^ hash(uint(c) * 0x85ebca6bu ^ hash(uint(t.x) + uint(t.y) * 4099u)));
   const float u = (float(h & 0xffffu) + 1.0) / 65537.0;
   const float v = float(hash(h) & 0xffffu) / 65536.0;
   const float r = sqrt(-2.0 * log(u));
   return r * float2(cos(2.0 * PI * v), sin(2.0 * PI * v));
}

// h0 at texel t: JONSWAP with cos^2 spreading round the wind, each cascade
// holding its own band of wave numbers (wavelengths four texels or more,
// each counted once). The unpaired -Nyquist lines (t.x or t.y 0) stay 0, so
// the spectrum is exactly Hermitian and the transforms come out real.
float2 h0(int c, int2 t, int n)
{
   if (t.x == 0 || t.y == 0)
      return 0;
   const float patch = patchSizes[c];
   const float deltaK = 2.0 * PI / patch;
   const float2 k = float2(t - n / 2) * deltaK;
   const float kLength = length(k);
   const float kMax = PI * n / patch * 0.5;
   const float kMin = c == 0 ? 0.0 : PI * n / patchSizes[c - 1] * 0.5;
   if (kLength <= kMin || kLength > kMax || kLength < 1e-6)
      return 0;
   const float wind = spectrum.x, fetch = spectrum.y, gamma = spectrum.z;
   const float peakOmega = 22.0 * pow(GRAVITY * GRAVITY / (wind * fetch), 1.0 / 3.0);
   const float alpha = 0.076 * pow(wind * wind / (fetch * GRAVITY), 0.22);
   const float omega = sqrt(GRAVITY * kLength);
   const float omegaD = GRAVITY / (2.0 * omega);
   const float sigma = omega <= peakOmega ? 0.07 : 0.09;
   const float peakOffset = (omega - peakOmega) / (sigma * peakOmega);
   const float s = alpha * GRAVITY * GRAVITY / pow(omega, 5.0) * exp(-1.25 * pow(peakOmega / omega, 4.0)) *
                   pow(gamma, exp(-0.5 * peakOffset * peakOffset));
   const float align = dot(k / kLength, windDir);
   const float spreading = align > 0.0 ? 2.0 / PI * align * align : 0.0;
   return gaussian(c, t) * (sqrt(s * spreading * omegaD / kLength) * deltaK * spectrum.w);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const int n = fftSize;
   if (int(id.x) >= 4 * n || int(id.y) >= n)
      return;
   const int c = int(id.x) / n;
   const int2 t = int2(int(id.x) % n, int(id.y));
   const float2 k = float2(t - n / 2) * (2.0 * PI / patchSizes[c]);
   const float kLength = max(length(k), 1e-6);
   const float omega = sqrt(GRAVITY * kLength);          // deep water
   const float2 phase = float2(cos(omega * time), sin(omega * time));
   const float2 a0 = h0(c, t, n);
   const float2 b0 = h0(c, (n - t) % n, n);              // h0(-k), conjugated below
   const float2 a = float2(a0.x * phase.x - a0.y * phase.y, a0.x * phase.y + a0.y * phase.x);
   const float2 b = float2(b0.x * phase.x - b0.y * phase.y, -b0.y * phase.x - b0.x * phase.y);
   const float2 h = a + b;
   const float2 dx = float2(h.y, -h.x) * (k.x / kLength);   // -i (k / |k|) h
   const float2 dy = float2(h.y, -h.x) * (k.y / kLength);
   specOut[id.xy] = float4(h.x - dx.y, h.y + dx.x, dy.x, dy.y);
}

#elif defined(FFT_LINES)

RWTexture2D<float4> data : register(u0);
groupshared float4 buf[2 * MAX_FFT];

int2 texelOf(int ln, int x, int n)
{
   const int c = ln / n, l = ln % n;
   return vertical ? int2(c * n + l, x) : int2(c * n + x, l);
}

float2 cmul(float2 a, float2 b)
{
   return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

[numthreads(256, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID)
{
   const int n = fftSize;
   const int ln = int(gid.x);
   const int lid = int(tid.x);
   const int halfN = n / 2;
   for (int x = lid; x < n; x += 256)
      buf[x] = data[texelOf(ln, x, n)];
   GroupMemoryBarrierWithGroupSync();
   int src = 0, dst = n;
   for (int p = 1; p < n; p *= 2)
   {
      for (int i = lid; i < halfN; i += 256)
      {
         const int k = i & (p - 1);
         const float4 u0 = buf[src + i];
         float4 u1 = buf[src + i + halfN];
         const float angle = PI * k / p;                 // the inverse: e^(+i pi k / p)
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
      data[texelOf(ln, x2, n)] = buf[src + x2];
}

#elif defined(FFT_UNPACK)

Texture2D<float4> specIn : register(t0);
RWTexture2D<float4> dispOut : register(u0);
RWTexture2D<float4> slopeOut : register(u1);
RWTexture2D<float4> slopeAtlas : register(u2);   // the cascades side by side (the path tracer's)

// The displacement at texel t of this cascade: the centred spectrum's sign
// ((-1)^(x + y)) undone; x and y the choppy sideways moves, z the height.
float3 displacement(int2 t, int n)
{
   t = (t + n) % n;
   const float s = ((t.x + t.y) & 1) == 0 ? 1.0 : -1.0;
   const float4 v = specIn.Load(int3(cascade * n + t.x, t.y, 0)) * s;
   return float3(-choppiness * v.y, -choppiness * v.z, v.x);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const int n = fftSize;
   if (int(id.x) >= n || int(id.y) >= n)
      return;
   const int2 t = int2(id.xy);
   const float texel = patchSizes[cascade] / n;
   const float3 gx = (displacement(t + int2(1, 0), n) - displacement(t - int2(1, 0), n)) / (2.0 * texel);
   const float3 gy = (displacement(t + int2(0, 1), n) - displacement(t - int2(0, 1), n)) / (2.0 * texel);
   const float3 nrm = cross(float3(1.0 + gx.x, gx.y, gx.z), float3(gy.x, 1.0 + gy.y, gy.z));
   const float jacobian = (1.0 + gx.x) * (1.0 + gy.y) - gx.y * gy.x;
   dispOut[id.xy] = float4(displacement(t, n), 0.0);
   slopeOut[id.xy] = float4(nrm.xy / nrm.z, jacobian, 0.0);
   slopeAtlas[uint2(cascade * n + id.x, id.y)] = float4(nrm.xy / nrm.z, jacobian, 0.0);
}

#endif
