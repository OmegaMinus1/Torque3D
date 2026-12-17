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

// Skins a mesh for drawing (TSComputeSkin) on devices without buffer device
// addresses (D3D11, cs_5_0): one thread a vertex. The same math and input
// layout as skinC.hlsl, with the buffers bound by slot instead of read by
// address, and only the drawing output (no ray tracing here).
//
// skinInput (t0), the mesh's rest pose, at byte offsets:
//   0                  48 bytes a vertex: position, normal, tangent (w the
//                      bitangent's sign; 0 for none), uv
//   skinLayout.y       per vertex: uint2 (first influence, influence count)
//   skinLayout.z       per influence: uint2 (bone, weight as float bits)
// skinBones (t1): per bone the three rows of its MatrixF (48 bytes); with
//   skinDualQuat, a dual quaternion packed as TSDualQuat::pack does.
// skinRest (t2), with skinHasRest: per vertex the morphed position and
//   normal (24 bytes), which replace the input's.
// skinRaster (u0): the shape instance's vertex buffer. The mesh's first
//   vertex is at byte skinLayout.w, skinRasterStride bytes apart: position
//   at 0, normal at 16, tangent at 28 (the tangent's w, at 12, isn't skinned
//   and is left as it is).

ByteAddressBuffer skinInput : register(t0);
ByteAddressBuffer skinBones : register(t1);
ByteAddressBuffer skinRest : register(t2);
RWByteAddressBuffer skinRaster : register(u0);

uniform int4 skinLayout;   // vertex count, header offset, influence offset, first vertex in skinRaster (bytes)
uniform int skinDualQuat;
uniform int skinHasRest;
uniform int skinRasterStride;

float3 ld3(ByteAddressBuffer b, uint a) { return asfloat(b.Load3(a)); }
float4 ld4(ByteAddressBuffer b, uint a) { return asfloat(b.Load4(a)); }

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint v = id.x;
   if (v >= (uint)skinLayout.x)
      return;

   const uint rec = v * 48;
   float3 pos = ld3(skinInput, rec);
   float3 nrm = ld3(skinInput, rec + 12);
   const float4 tan = ld4(skinInput, rec + 24);
   if (skinHasRest != 0)
   {
      pos = ld3(skinRest, v * 24);
      nrm = ld3(skinRest, v * 24 + 12);
   }

   const uint2 header = skinInput.Load2((uint)skinLayout.y + v * 8);
   const uint first = header.x;
   const uint count = header.y;
   const uint influences = (uint)skinLayout.z;

   float3 outPos = pos, outNrm = nrm, outTan = tan.xyz;
   if (count > 0 && skinDualQuat != 0)
   {
      // dual quaternions, each turned to the first one's side, then normalized (ts/tsDualQuat.h)
      float4 real = 0.0, dual = 0.0, firstReal = 0.0;
      float scale = 0.0;
      for (uint i = 0; i < count; i++)
      {
         const uint2 inf = skinInput.Load2(influences + (first + i) * 8);
         const uint bone = inf.x * 48;
         const float w = asfloat(inf.y);
         const float4 r = ld4(skinBones, bone);
         if (i == 0)
            firstReal = r;
         const float side = dot(r, firstReal) < 0.0 ? -w : w;
         real += r * side;
         dual += ld4(skinBones, bone + 16) * side;
         scale += asfloat(skinBones.Load(bone + 32)) * w;
      }
      const float len = max(length(real), 1e-8);
      real /= len;
      dual /= len;
      const float3 t = 2.0 * (real.w * dual.xyz - dual.w * real.xyz + cross(real.xyz, dual.xyz));
      const float3 p = pos * scale;
      const float flip = scale < 0.0 ? -1.0 : 1.0;
      outPos = p + 2.0 * cross(real.xyz, cross(real.xyz, p) + real.w * p) + t;
      outNrm = (nrm + 2.0 * cross(real.xyz, cross(real.xyz, nrm) + real.w * nrm)) * flip;
      outTan = (tan.xyz + 2.0 * cross(real.xyz, cross(real.xyz, tan.xyz) + real.w * tan.xyz)) * flip;
   }
   else if (count > 0)
   {
      // the bone matrices, blended by the weights
      outPos = 0.0;
      outNrm = 0.0;
      outTan = 0.0;
      for (uint i = 0; i < count; i++)
      {
         const uint2 inf = skinInput.Load2(influences + (first + i) * 8);
         const uint bone = inf.x * 48;
         const float w = asfloat(inf.y);
         const float4 r0 = ld4(skinBones, bone), r1 = ld4(skinBones, bone + 16), r2 = ld4(skinBones, bone + 32);
         const float4 p = float4(pos, 1.0);
         outPos += float3(dot(r0, p), dot(r1, p), dot(r2, p)) * w;
         outNrm += float3(dot(r0.xyz, nrm), dot(r1.xyz, nrm), dot(r2.xyz, nrm)) * w;
         outTan += float3(dot(r0.xyz, tan.xyz), dot(r1.xyz, tan.xyz), dot(r2.xyz, tan.xyz)) * w;
      }
   }

   const float nl = length(outNrm);
   if (nl > 0.0)
      outNrm /= nl;
   const float tl = length(outTan);
   if (tl > 0.0)
      outTan /= tl;

   const uint vert = (uint)skinLayout.w + v * (uint)skinRasterStride;
   skinRaster.Store3(vert, asuint(outPos));
   skinRaster.Store3(vert + 16, asuint(outNrm));
   skinRaster.Store3(vert + 28, asuint(outTan));
}
