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

// rtHashCacheSelfTest() (rtHashCacheTest.cpp): the radiance cache on this
// device, on test points 40 m apart in a block up to about 520 m from
// hcCamera, so cells from 0.25 m to 8 m, each point on one of six faces.
//
// HC_TEST 1   update: testSamples samples at each of testPoints points, of
//             frame testFrame's light (testLight)
// HC_TEST 2   query: each point against what it should hold (testExpect:
//             1 frame 1's light, testSamples samples; 2 the mean of frames
//             1 and 2, twice the samples; 0 nothing), counted in words of
//             the buffer at testCounters:
//                0 found   1 right   2 wrong light or samples   3 missing
//                4 found on the opposite face (should be 0)
// HC_TEST 3   counter words 0-4 into texels 0-4, a byte a channel

#include "rtHashCache.hlsl"

uniform uint2 testCounters;
uniform uint testPoints;
uniform uint testSamples;
uniform uint testFrame;
uniform uint testExpect;

uint64_t testCounter(uint i)
{
   return ((uint64_t(testCounters.y) << 32) | uint64_t(testCounters.x)) + uint64_t(i) * 4;
}

float3 testPoint(uint i)
{
   return float3(float(i % 10u) * 40.0 + 3.3, float((i / 100u) % 3u) * 40.0 + 1.7, float((i / 10u) % 10u) * 40.0 + 2.9);
}

float3 testNormal(uint i)
{
   const uint face = i % 6u;
   float3 n = 0;
   n[face / 2u] = (face & 1u) != 0u ? -1.0 : 1.0;
   return n;
}

float3 testLight(uint i, uint frame)
{
   if (frame == 1u)
      return float3(float(i % 7u + 1u) * 0.125, float(i % 5u) * 0.5, 0.01 * float(i % 11u));
   return float3(0.3 + float(i % 3u), 0.05 * float(i % 13u), 2.0);
}

#if HC_TEST == 1

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (id.x >= testPoints * testSamples)
      return;
   const uint i = id.x % testPoints;
   const float rnd = float(hcMix(id.x * 747796405u + testFrame) >> 8) / 16777216.0;
   hcAdd(testPoint(i), testNormal(i), testLight(i, testFrame), rnd);
}

#elif HC_TEST == 2

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint i = id.x;
   if (i >= testPoints)
      return;
   float3 light;
   uint samples;
   const bool found = hcGet(testPoint(i), testNormal(i), light, samples);
   float3 expected = 0;
   uint expectedSamples = 0u;
   if (testExpect == 1u)
   {
      expected = testLight(i, 1u);
      expectedSamples = min(testSamples, hcMaxSamples);
   }
   else if (testExpect == 2u)
   {
      expected = 0.5 * (testLight(i, 1u) + testLight(i, 2u));
      expectedSamples = min(2u * testSamples, hcMaxSamples);
   }
   if (found)
   {
      rtAtomicAdd(testCounter(0), 1u);
      // The fixed point rounds each sample by up to 1/1024, unbiased.
      const bool right = testExpect != 0u && samples == expectedSamples &&
                         all(abs(light - expected) <= 0.002 + 0.002 * expected);
      rtAtomicAdd(testCounter(right ? 1 : 2), 1u);
   }
   else
      rtAtomicAdd(testCounter(3), 1u);

   float3 other;
   uint otherSamples;
   if (hcGet(testPoint(i), -testNormal(i), other, otherSamples))
      rtAtomicAdd(testCounter(4), 1u);
}

#else

RWTexture2D<float4> testOut : register(u0);

[numthreads(8, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (id.x > 4)
      return;
   const uint w = vk::RawBufferLoad<uint>(testCounter(id.x), 4);
   testOut[int2(id.x, 0)] = float4(uint4(w & 0xFFu, (w >> 8) & 0xFFu, (w >> 16) & 0xFFu, w >> 24)) / 255.0;
}

#endif
