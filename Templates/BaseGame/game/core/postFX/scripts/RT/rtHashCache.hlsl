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

// The path tracer's world-space radiance cache (RTHashCache,
// scene/rtHashCache.cpp; scene/RADIANCE_CACHE.md): the light leaving
// surfaces, averaged in cells of a hash grid, for paths to end in.
//
// A cell is a cube of the world, the smallest hcScale metres a side near
// the camera, doubling with distance so that it stays about hcAngle of its
// distance from hcCamera (levels 0-15), and one of six faces: which axis,
// and which way along it, the surface's normal leans most. A cell's key is
// a 32-bit hash of its level, face and integer coordinates (never 0, which
// marks an empty slot), and it lives in the first slot of HC_PROBES, from
// another hash of the key, that holds it or was empty when it came.
//
// The buffer (hcBuffer, its address) holds hcCells slots (a power of two)
// in three arrays:
//    keys       uint    the cell's key, 0 empty
//    accum      uint4   this frame's light: r, g, b in fixed point
//                       (HC_FIXED a unit), and the samples
//    resolved   uint4   the average so far: r, g, b as floats; w the
//                       samples in it (low 16 bits) and the frames since a
//                       sample came (high 16)
// Paths add to accum (hcAdd, atomics); once a frame the resolve pass
// (rtHashCacheC.hlsl) folds accum into resolved, at most hcMaxSamples
// deep so the light can change, and empties cells with no samples for
// hcStaleFrames frames; paths then read resolved (hcGet).
//
// Two cells whose 32-bit keys are the same share a slot. With a million
// cells in use that happens to some tens of pairs; their light is mixed.

#ifndef _RTHASHCACHE_HLSL_
#define _RTHASHCACHE_HLSL_

#include "rtAtomics.hlsl"

uniform uint2 hcBuffer;       // the buffer's address
uniform uint hcCells;         // slots, a power of two
uniform float hcScale;        // the smallest cell's side, metres
uniform float hcAngle;        // a cell's side as a share of its distance from hcCamera
uniform float3 hcCamera;
uniform uint hcMaxSamples;    // the most samples an average holds (to 65535)
uniform uint hcStaleFrames;   // frames without samples before a cell is emptied

#define HC_PROBES 8
#define HC_LEVELS 16
/// accum's fixed point: this many to a unit of light. A sample adds at
/// most HC_MAX_LIGHT a channel, so a cell takes 16384 samples a frame
/// before a channel can overflow.
#define HC_FIXED 1024.0
#define HC_MAX_LIGHT 256.0

uint64_t hcBase()
{
   return (uint64_t(hcBuffer.y) << 32) | uint64_t(hcBuffer.x);
}

uint64_t hcKeyAddress(uint slot)
{
   return hcBase() + uint64_t(slot) * 4;
}

uint64_t hcAccumAddress(uint slot)
{
   return hcBase() + uint64_t(hcCells) * 4 + uint64_t(slot) * 16;
}

uint64_t hcResolvedAddress(uint slot)
{
   return hcBase() + uint64_t(hcCells) * 20 + uint64_t(slot) * 16;
}

/// An integer hash with every output bit depending on every input bit.
uint hcMix(uint x)
{
   x ^= x >> 16;
   x *= 0x7FEB352Du;
   x ^= x >> 15;
   x *= 0x846CA68Bu;
   x ^= x >> 16;
   return x;
}

/// The side of the cell holding @a P, metres, and its level.
float hcCellSize(float3 P, out uint level)
{
   const float footprint = max(length(P - hcCamera) * hcAngle, hcScale);
   level = (uint)min(max(ceil(log2(footprint / hcScale) - 1e-4), 0.0), HC_LEVELS - 1.0);
   return hcScale * exp2((float)level);
}

/// 0-5: the axis @a N leans along most (x, y, z), twice, plus 1 if negative.
uint hcFace(float3 N)
{
   const float3 a = abs(N);
   const uint axis = (a.x >= a.y && a.x >= a.z) ? 0u : (a.y >= a.z ? 1u : 2u);
   const float along = axis == 0u ? N.x : (axis == 1u ? N.y : N.z);
   return axis * 2u + (along < 0.0 ? 1u : 0u);
}

/// The key of the cell at @a P on a surface facing @a N.
uint hcKey(float3 P, float3 N)
{
   uint level;
   const float cell = hcCellSize(P, level);
   const int3 c = (int3)floor(P / cell);
   uint h = hcMix(level * 8u + hcFace(N) + 0x9E3779B9u);
   h = hcMix(h + asuint(c.x));
   h = hcMix(h + asuint(c.y));
   h = hcMix(h + asuint(c.z));
   return h == 0u ? 1u : h;
}

uint hcFirstSlot(uint key)
{
   return hcMix(key ^ 0x5BD1E995u);
}

/// The slot holding @a key, if one does.
bool hcFind(uint key, out uint slot)
{
   const uint first = hcFirstSlot(key);
   for (uint i = 0; i < HC_PROBES; i++)
   {
      slot = (first + i) & (hcCells - 1u);
      if (vk::RawBufferLoad<uint>(hcKeyAddress(slot), 4) == key)
         return true;
   }
   slot = 0;
   return false;
}

/// The slot holding @a key, taking an empty one for it if none does; false
/// if its HC_PROBES slots are all taken by other keys.
bool hcClaim(uint key, out uint slot)
{
   // Looked for first in all its slots: one before it may have been
   // emptied since it came.
   if (hcFind(key, slot))
      return true;
   const uint first = hcFirstSlot(key);
   for (uint i = 0; i < HC_PROBES; i++)
   {
      slot = (first + i) & (hcCells - 1u);
      const uint old = rtAtomicCompareExchange(hcKeyAddress(slot), 0u, key);
      // Empty, or another thread took it for the same key this frame.
      if (old == 0u || old == key)
         return true;
   }
   slot = 0;
   return false;
}

/// Adds a sample of the light leaving @a P (a surface facing @a N) to its
/// cell. @a rnd: a random number in [0, 1), which rounds the fixed point
/// up or down so that rounding adds nothing on average.
void hcAdd(float3 P, float3 N, float3 light, float rnd)
{
   if (!all(isfinite(light)) || !all(isfinite(P)))
      return;
   uint slot;
   if (!hcClaim(hcKey(P, N), slot))
      return;
   const float3 v = clamp(light, 0.0, HC_MAX_LIGHT) * HC_FIXED;
   const uint3 q = (uint3)floor(v + frac(rnd + float3(0.0, 0.381966, 0.618034)));
   const uint64_t a = hcAccumAddress(slot);
   if (q.r != 0u)
      rtAtomicAdd(a, q.r);
   if (q.g != 0u)
      rtAtomicAdd(a + 4, q.g);
   if (q.b != 0u)
      rtAtomicAdd(a + 8, q.b);
   rtAtomicAdd(a + 12, 1u);
}

/// The average light leaving @a P (a surface facing @a N), and how many
/// samples it is of; false if its cell has none.
bool hcGet(float3 P, float3 N, out float3 light, out uint samples)
{
   light = 0;
   samples = 0;
   uint slot;
   if (!all(isfinite(P)) || !hcFind(hcKey(P, N), slot))
      return false;
   const uint4 r = vk::RawBufferLoad<uint4>(hcResolvedAddress(slot), 16);
   samples = r.w & 0xFFFFu;
   if (samples == 0u)
      return false;
   light = asfloat(r.xyz);
   return true;
}

/// hcGet at @a P moved within the surface's plane by up to half a cell
/// (@a jitter, each component in [-0.5, 0.5)): neighbouring cells' light
/// blends at random across their boundaries instead of in blocks.
bool hcGetJittered(float3 P, float3 N, float3 jitter, out float3 light, out uint samples)
{
   uint level;
   const float cell = hcCellSize(P, level);
   const float3 j = jitter - N * dot(jitter, N);
   return hcGet(P + j * cell, N, light, samples);
}

#endif // _RTHASHCACHE_HLSL_
