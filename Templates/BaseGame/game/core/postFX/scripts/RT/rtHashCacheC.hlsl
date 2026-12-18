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

#else

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   for (uint slot = id.x; slot < hcCells; slot += HC_THREADS)
   {
      const uint key = vk::RawBufferLoad<uint>(hcKeyAddress(slot), 4);
      if (key == 0u)
         continue;
      const uint4 acc = vk::RawBufferLoad<uint4>(hcAccumAddress(slot), 16);
      const uint4 old = vk::RawBufferLoad<uint4>(hcResolvedAddress(slot), 16);
      uint n = old.w & 0xFFFFu;
      uint stale = old.w >> 16;
      float3 light = n > 0u ? asfloat(old.xyz) : float3(0.0, 0.0, 0.0);
      if (acc.w > 0u)
      {
         vk::RawBufferStore<uint4>(hcAccumAddress(slot), uint4(0, 0, 0, 0), 16);
         const float added = (float)acc.w;
         light = (light * (float)n + float3(acc.xyz) / HC_FIXED) / ((float)n + added);
         n = min(n + min(acc.w, 0xFFFFu), min(hcMaxSamples, 0xFFFFu));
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
