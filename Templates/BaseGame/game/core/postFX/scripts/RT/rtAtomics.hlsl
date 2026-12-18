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

// 32-bit atomics on memory read by address (GFXStorageBuffer::getAddress(),
// what vk::RawBufferLoad reads), for every device with ray tracing:
//
//    uint rtAtomicAdd(uint64_t a, uint v)                 adds v, returns the old value
//    uint rtAtomicMax(uint64_t a, uint v)                 keeps the larger, returns the old value
//    uint rtAtomicCompareExchange(uint64_t a, uint cmp, uint v)
//                                                         writes v if it holds cmp; returns the old value
//    uint rtAtomicExchange(uint64_t a, uint v)            writes v, returns the old value
//
// a must be 4-byte aligned, in a storage buffer (createStorageBuffer). Not in
// allocFrameStorage memory: on D3D12 that is upload memory, which has no
// unordered access view to take atomics.
//
// The operations are relaxed (no ordering beyond the one word) and device-wide.
// Passes that read what another pass's atomics wrote go after a
// storageBufferBarrier(), as for any storage write.
//
//    Vulkan, Metal   vk::BufferPointer (DXC 1.10): OpAtomic* on a
//                    PhysicalStorageBuffer pointer; on Metal SPIRV-Cross
//                    makes it atomic_*_explicit on a device pointer. The
//                    pointer is to a one-word struct, not to the uint:
//                    SPIRV-Cross takes the address of a bare pointer
//                    ("&(reinterpret_cast<device uint*>(a))"), which Metal
//                    refuses, but of a member ("&(...)->v") it is valid.
//    D3D12           the address is a raw view's index (high word) and a byte
//                    offset (low word), as for the loads
//                    (gfxVulkanShaderCompiler.cpp, dxilPrelude): the atomic
//                    goes to that view's RWByteAddressBuffer.

#ifndef _RTATOMICS_HLSL_
#define _RTATOMICS_HLSL_

#ifdef TORQUE_D3D12

RWByteAddressBuffer rtAtomicBuffer_(uint64_t a)
{
   // torqueRawView: the DXIL prelude's. The UAV is the descriptor after the view.
   RWByteAddressBuffer rw = ResourceDescriptorHeap[NonUniformResourceIndex(torqueRawView(a) + 1u)];
   return rw;
}

uint rtAtomicAdd(uint64_t a, uint v)
{
   uint old;
   rtAtomicBuffer_(a).InterlockedAdd(uint(a), v, old);
   return old;
}

uint rtAtomicMax(uint64_t a, uint v)
{
   uint old;
   rtAtomicBuffer_(a).InterlockedMax(uint(a), v, old);
   return old;
}

uint rtAtomicCompareExchange(uint64_t a, uint cmp, uint v)
{
   uint old;
   rtAtomicBuffer_(a).InterlockedCompareExchange(uint(a), cmp, v, old);
   return old;
}

uint rtAtomicExchange(uint64_t a, uint v)
{
   uint old;
   rtAtomicBuffer_(a).InterlockedExchange(uint(a), v, old);
   return old;
}

#else // Vulkan, Metal (SPIR-V)

struct RTAtomicWord_
{
   uint v;
};

uint rtAtomicAdd(uint64_t a, uint v)
{
   uint old;
   InterlockedAdd(vk::BufferPointer<RTAtomicWord_>(a).Get().v, v, old);
   return old;
}

uint rtAtomicMax(uint64_t a, uint v)
{
   uint old;
   InterlockedMax(vk::BufferPointer<RTAtomicWord_>(a).Get().v, v, old);
   return old;
}

uint rtAtomicCompareExchange(uint64_t a, uint cmp, uint v)
{
   uint old;
   InterlockedCompareExchange(vk::BufferPointer<RTAtomicWord_>(a).Get().v, cmp, v, old);
   return old;
}

uint rtAtomicExchange(uint64_t a, uint v)
{
   uint old;
   InterlockedExchange(vk::BufferPointer<RTAtomicWord_>(a).Get().v, v, old);
   return old;
}

#endif

#endif // _RTATOMICS_HLSL_
