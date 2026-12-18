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

// The radiance cache's passes (RTHashCache, rtHashCache.hlsl), each
// HC_THREADS threads striding over the buffer:
//    HC_STAGE 1   clear: every word 0
//    HC_STAGE 2   resolve: each cell's frame of samples into its average
//    HC_STAGE 3   stats, into words at hcStats: 0 cells in use, 1 samples in
//                 their averages, 2 cells that had samples on the last
//                 resolve (RTHashCache::getStats)
//    HC_STAGE 4   stats words 0-2 into texels 0-2, a byte a channel

#include "rtHashCache.hlsl"

/// Threads a pass runs (RTHashCache::Threads): 1024 groups of 64.
#define HC_THREADS 65536u

#if HC_STAGE == 1

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   // keys, accum and resolved: 9 words a slot, slots a power of two (>= 4).
   const uint quads = hcCells / 4u * 9u;
   for (uint i = id.x; i < quads; i += HC_THREADS)
      vk::RawBufferStore<uint4>(hcBase() + uint64_t(i) * 16, uint4(0, 0, 0, 0), 16);
}

#elif HC_STAGE == 3 || HC_STAGE == 4

uniform uint2 hcStats;

uint64_t hcStatsWord(uint i)
{
   return ((uint64_t(hcStats.y) << 32) | uint64_t(hcStats.x)) + uint64_t(i) * 4;
}

#if HC_STAGE == 3

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   uint used = 0, samples = 0, fresh = 0;
   for (uint slot = id.x; slot < hcCells; slot += HC_THREADS)
   {
      if (vk::RawBufferLoad<uint>(hcKeyAddress(slot), 4) == 0u)
         continue;
      const uint w = vk::RawBufferLoad<uint4>(hcResolvedAddress(slot), 16).w;
      used++;
      samples += w & 0xFFFFu;
      fresh += (w >> 16) == 0u && (w & 0xFFFFu) != 0u ? 1u : 0u;
   }
   if (used != 0u)
   {
      rtAtomicAdd(hcStatsWord(0), used);
      rtAtomicAdd(hcStatsWord(1), samples);
      rtAtomicAdd(hcStatsWord(2), fresh);
   }
}

#else

RWTexture2D<float4> hcStatsOut : register(u0);

[numthreads(8, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (id.x > 2)
      return;
   const uint w = vk::RawBufferLoad<uint>(hcStatsWord(id.x), 4);
   hcStatsOut[int2(id.x, 0)] = float4(uint4(w & 0xFFu, (w >> 8) & 0xFFu, (w >> 16) & 0xFFu, w >> 24)) / 255.0;
}

#endif

#else

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   for (uint slot = id.x; slot < hcCells; slot += HC_THREADS)
   {
      const uint key = vk::RawBufferLoad<uint>(hcKeyAddress(slot), 4);
      if (key == 0u)
         continue;
      const uint64_t accAddress = hcAccumAddress(slot);
      const uint4 old = vk::RawBufferLoad<uint4>(hcResolvedAddress(slot), 16);
      uint n = old.w & 0xFFFFu;
      uint stale = old.w >> 16;
      float3 light = n > 0u ? asfloat(old.xyz) : float3(0.0, 0.0, 0.0);
      // The sums are taken and emptied in one step each. A plain load and a
      // store of zero went wrong on Metal: SPIRV-Cross reads a load from a
      // buffer address where it's used, after the store, so every cell's
      // light came out 0.
      const uint added = rtAtomicExchange(accAddress + 12, 0u);
      if (added > 0u)
      {
         const float3 sum = float3(rtAtomicExchange(accAddress, 0u), rtAtomicExchange(accAddress + 4, 0u),
                                   rtAtomicExchange(accAddress + 8, 0u));
         light = (light * (float)n + sum / HC_FIXED) / ((float)n + (float)added);
         n = min(n + min(added, 0xFFFFu), min(hcMaxSamples, 0xFFFFu));
         stale = 0u;
      }
      else if (++stale > hcStaleFrames)
      {
         // Not seen for long enough: the slot is free again.
         vk::RawBufferStore<uint>(hcKeyAddress(slot), 0u, 4);
         vk::RawBufferStore<uint4>(hcResolvedAddress(slot), uint4(0, 0, 0, 0), 16);
         continue;
      }
      vk::RawBufferStore<uint4>(hcResolvedAddress(slot), uint4(asuint(light), (min(stale, 0xFFFFu) << 16) | n), 16);
   }
}

#endif
