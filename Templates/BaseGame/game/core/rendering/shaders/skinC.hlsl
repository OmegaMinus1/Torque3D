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

// Skins a mesh (TSComputeSkin): one thread a vertex. It writes either or both
// of two outputs:
// - for drawing (compute skinning, $pref::TS::computeSkinning): the skinned
//   position, normal and tangent into the shape instance's own vertex buffer,
//   in the shape's vertex layout (__TSMeshVertexBase);
// - for ray tracing (RTSceneManager's skinned meshes): the skinned positions,
//   which the mesh's bottom-level structure is built from, and the vertex
//   attributes ray hits are shaded from (RTSceneManager::packHitVertex's
//   layout).
// All buffers are read and written by device address.
//
// skinInput, the mesh's rest pose, at byte offsets:
//   0                  48 bytes a vertex: position, normal, tangent (w the
//                      bitangent's sign; 0 for none), uv
//   skinLayout.y       per vertex: uint2 (first influence, influence count)
//   skinLayout.z       per influence: uint2 (bone, weight as float bits)
// skinRest: 0, or per vertex the morphed position and normal (24 bytes),
//   which replace the input's.
// skinBones: per bone the three rows of its MatrixF (48 bytes); with
//   skinDualQuat, a dual quaternion packed as TSDualQuat::pack does.
// skinOutput: 0, or positions (12 bytes a vertex), then at skinLayout.w the
//   hit vertices (24 bytes: normal, uv, tangent as snorm8).
// skinRaster: 0, or the mesh's first vertex in a vertex buffer, skinRasterStride
//   bytes apart: position at 0, normal at 16, tangent at 28 (the tangent's w,
//   at 12, isn't skinned and is left as it is).

uniform uint2 skinInput;
uniform uint2 skinRest;
uniform uint2 skinBones;
uniform uint2 skinOutput;
uniform int4 skinLayout;   // vertex count, header offset, influence offset, hit vertex offset (bytes)
uniform int skinDualQuat;
uniform uint2 skinRaster;
uniform int skinRasterStride;

uint64_t addr(uint2 a) { return uint64_t(a.y) << 32 | a.x; }
float ld(uint64_t a) { return asfloat(vk::RawBufferLoad<uint>(a, 4)); }
float3 ld3(uint64_t a) { return float3(ld(a), ld(a + 4), ld(a + 8)); }
float4 ld4(uint64_t a) { return float4(ld(a), ld(a + 4), ld(a + 8), ld(a + 12)); }
void st(uint64_t a, float v) { vk::RawBufferStore<uint>(a, asuint(v), 4); }

uint snorm8(float v) { return uint(int(round(clamp(v, -1.0, 1.0) * 127.0))) & 0xFF; }

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint v = id.x;
   if (v >= (uint)skinLayout.x)
      return;

   const uint64_t input = addr(skinInput);
   const uint64_t rec = input + uint64_t(v) * 48;
   float3 pos = ld3(rec);
   float3 nrm = ld3(rec + 12);
   const float4 tan = ld4(rec + 24);
   const float2 uv = float2(ld(rec + 40), ld(rec + 44));
   if (skinRest.x != 0 || skinRest.y != 0)
   {
      const uint64_t rest = addr(skinRest) + uint64_t(v) * 24;
      pos = ld3(rest);
      nrm = ld3(rest + 12);
   }

   const uint64_t header = input + (uint)skinLayout.y + uint64_t(v) * 8;
   const uint first = vk::RawBufferLoad<uint>(header, 4);
   const uint count = vk::RawBufferLoad<uint>(header + 4, 4);
   const uint64_t influences = input + (uint)skinLayout.z;
   const uint64_t bones = addr(skinBones);

   float3 outPos = pos, outNrm = nrm, outTan = tan.xyz;
   if (count > 0 && skinDualQuat != 0)
   {
      // dual quaternions, each turned to the first one's side, then normalized (ts/tsDualQuat.h)
      float4 real = 0.0, dual = 0.0, firstReal = 0.0;
      float scale = 0.0;
      for (uint i = 0; i < count; i++)
      {
         const uint64_t inf = influences + uint64_t(first + i) * 8;
         const uint64_t bone = bones + uint64_t(vk::RawBufferLoad<uint>(inf, 4)) * 48;
         const float w = asfloat(vk::RawBufferLoad<uint>(inf + 4, 4));
         const float4 r = ld4(bone);
         if (i == 0)
            firstReal = r;
         const float side = dot(r, firstReal) < 0.0 ? -w : w;
         real += r * side;
         dual += ld4(bone + 16) * side;
         scale += ld(bone + 32) * w;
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
         const uint64_t inf = influences + uint64_t(first + i) * 8;
         const uint64_t bone = bones + uint64_t(vk::RawBufferLoad<uint>(inf, 4)) * 48;
         const float w = asfloat(vk::RawBufferLoad<uint>(inf + 4, 4));
         const float4 r0 = ld4(bone), r1 = ld4(bone + 16), r2 = ld4(bone + 32);
         const float4 p = float4(pos, 1.0);
         outPos += float3(dot(r0, p), dot(r1, p), dot(r2, p)) * w;
         outNrm += float3(dot(r0.xyz, nrm), dot(r1.xyz, nrm), dot(r2.xyz, nrm)) * w;
         outTan += float3(dot(r0.xyz, tan.xyz), dot(r1.xyz, tan.xyz), dot(r2.xyz, tan.xyz)) * w;
      }
   }

   const float nl = length(outNrm);
   if (nl > 0.0)
      outNrm /= nl;

   if (skinRaster.x != 0 || skinRaster.y != 0)
   {
      const uint64_t vert = addr(skinRaster) + uint64_t(v) * (uint)skinRasterStride;
      st(vert, outPos.x);
      st(vert + 4, outPos.y);
      st(vert + 8, outPos.z);
      st(vert + 16, outNrm.x);
      st(vert + 20, outNrm.y);
      st(vert + 24, outNrm.z);
      const float tl = length(outTan);
      const float3 t = tl > 0.0 ? outTan / tl : outTan;
      st(vert + 28, t.x);
      st(vert + 32, t.y);
      st(vert + 36, t.z);
   }

   if (skinOutput.x == 0 && skinOutput.y == 0)
      return;
   const uint64_t output = addr(skinOutput);
   const uint64_t outP = output + uint64_t(v) * 12;
   st(outP, outPos.x);
   st(outP + 4, outPos.y);
   st(outP + 8, outPos.z);

   const uint64_t hit = output + (uint)skinLayout.w + uint64_t(v) * 24;
   st(hit, outNrm.x);
   st(hit + 4, outNrm.y);
   st(hit + 8, outNrm.z);
   st(hit + 12, uv.x);
   st(hit + 16, uv.y);
   uint packed = 0;
   const float tl = length(outTan);
   if (tl > 0.0 && any(tan.xyz != 0.0))
   {
      outTan /= tl;
      packed = snorm8(outTan.x) | snorm8(outTan.y) << 8 | snorm8(outTan.z) << 16 | snorm8(tan.w < 0.0 ? -1.0 : 1.0) << 24;
   }
   vk::RawBufferStore<uint>(hit + 20, packed, 4);
}
