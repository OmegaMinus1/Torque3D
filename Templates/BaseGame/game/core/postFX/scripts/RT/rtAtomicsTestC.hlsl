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

// rtAtomicsSelfTest() (rtAtomicsTest.cpp): rtAtomics.hlsl on this device.
//
// ATOMICS_STAGE 1, every thread of atomicsThreads, on a zeroed buffer:
//    word 0  rtAtomicAdd 1                      -> the thread count
//    word 1  rtAtomicMax the thread's index     -> the count - 1
//    word 2  rtAtomicCompareExchange 0 -> index + 1, once only
//    word 3  rtAtomicAdd 1 by each thread whose exchange found 0 -> 1
//    word 4  rtAtomicExchange the index + 1     -> some thread's, 1..count
//    word 5  rtAtomicAdd the index              -> count * (count - 1) / 2
//    word 6  rtAtomicAdd 1 at an address 4 bytes past a 16-byte boundary in
//            the buffer's second half, by every thread -> the count
//            (the offset reaches the atomic, not only the base)
// ATOMICS_STAGE 2: words 0-6 into texels 0-6 of the output, a byte a
// channel (r the low byte), as RGBA8 reads back on every device.

#include "rtAtomics.hlsl"

uniform uint2 atomicsBuffer;   // the buffer's address
uniform uint atomicsThreads;
uniform uint atomicsFarWord;   // word 6's index (in the buffer's second half)

uint64_t atomicsWord(uint i)
{
   return ((uint64_t(atomicsBuffer.y) << 32) | uint64_t(atomicsBuffer.x)) + uint64_t(i) * 4;
}

#if ATOMICS_STAGE == 1

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint i = id.x;
   if (i >= atomicsThreads)
      return;
   rtAtomicAdd(atomicsWord(0), 1u);
   rtAtomicMax(atomicsWord(1), i);
   if (rtAtomicCompareExchange(atomicsWord(2), 0u, i + 1u) == 0u)
      rtAtomicAdd(atomicsWord(3), 1u);
   rtAtomicExchange(atomicsWord(4), i + 1u);
   rtAtomicAdd(atomicsWord(5), i);
   rtAtomicAdd(atomicsWord(atomicsFarWord), 1u);
}

#else

RWTexture2D<float4> atomicsOut : register(u0);

[numthreads(8, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (id.x > 6)
      return;
   const uint w = vk::RawBufferLoad<uint>(atomicsWord(id.x < 6 ? id.x : atomicsFarWord), 4);
   const uint4 b = uint4(w & 0xFFu, (w >> 8) & 0xFFu, (w >> 16) & 0xFFu, w >> 24);
   atomicsOut[int2(id.x, 0)] = float4(b) / 255.0;
}

#endif
