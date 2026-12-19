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

// Skins hair strands (HairStrands, skinned on a shape): one thread a point.
// A point moves by its strand's root blend of up to four bones, or with
// bendWithSkin by a blend that goes from the root's to the tip's along the
// strand; its ribbon corners (HairStrands::buildRibbons, built once at rest)
// move with it.
// All buffers are read and written by device address.
//
// hairInput, at byte offsets:
//   0                  64 bytes a point: float4 (rest position, radius),
//                      then its four ribbon corners at rest (float3 each)
//   hairLayout.y       16 bytes a point: its strand (uint), its way along it
//                      (float, 0 at the root, 1 at the tip), its share of
//                      the wind and its strand's flutter phase (floats)
//   hairLayout.z       per strand: uint4 bones, float4 weights (0: unused),
//                      then the tip's (weights all 0: the root's all along)
// hairBones: per bone the three rows of its matrix (48 bytes), rest to pose,
//   the shape's scale in it.
// hairOutput: the ribbon corners (12 bytes each, four a point), then at
//   48 bytes a point the points (float4: position, radius); the ray traced
//   structure is built from the first, hits are shaded from the second.
// hairRaster: 0, or the raster's vertex buffer (GFXVertexHair, 56 bytes a
//   vertex: position, normal facing out of hairCenter, colour, which is left
//   as it is, the strand's direction, square to both its ribbons, and the
//   corner's offset from the point, then the strand's number, also left):
//   hairLayout.w vertices a point, its corners (4) or the point itself (1).

uniform uint2 hairInput;
uniform uint2 hairBones;
uniform uint2 hairOutput;
uniform uint2 hairRaster;
uniform int4 hairLayout;   // points, strand index offset, strand offset (bytes), raster vertices a point
uniform float3 hairCenter;
// The wind (HairStrands::windOffset): toward it (xyz) and the time (w);
// across it (xyz) and 1 when it blows (w). Added after the bones.
uniform float4 hairWindA;
uniform float4 hairWindB;

float3 windOffset(float weight, float phase)
{
   const float time = hairWindA.w;
   const float gust = 1.0 + 0.25 * sin(1.7 * time + phase) + 0.12 * sin(4.3 * time + 2.7 * phase);
   const float flutter = sin(5.1 * time + 1.3 * phase);
   return (hairWindA.xyz * gust + hairWindB.xyz * flutter) * weight;
}

uint64_t addr(uint2 a) { return uint64_t(a.y) << 32 | a.x; }
uint ldu(uint64_t a) { return vk::RawBufferLoad<uint>(a, 4); }
float ld(uint64_t a) { return asfloat(vk::RawBufferLoad<uint>(a, 4)); }
float3 ld3(uint64_t a) { return float3(ld(a), ld(a + 4), ld(a + 8)); }
float4 ld4(uint64_t a) { return float4(ld(a), ld(a + 4), ld(a + 8), ld(a + 12)); }
void st(uint64_t a, float v) { vk::RawBufferStore<uint>(a, asuint(v), 4); }
void st3(uint64_t a, float3 v) { st(a, v.x); st(a + 4, v.y); st(a + 8, v.z); }

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint i = id.x;
   const uint points = (uint)hairLayout.x;
   if (i >= points)
      return;

   const uint64_t input = addr(hairInput);
   const uint64_t at = input + (uint)hairLayout.y + uint64_t(i) * 16;
   const uint strand = ldu(at);
   const float t = ld(at + 4);
   const float3 wind = hairWindB.w > 0.0 ? windOffset(ld(at + 8), ld(at + 12)) : float3(0, 0, 0);
   const uint64_t rec = input + (uint)hairLayout.z + uint64_t(strand) * 64;
   const float4 tipWeight = ld4(rec + 48);
   const bool tip = any(tipWeight > 0.0);

   // The point's blend of bones: the root's, toward the tip's by t.
   const uint64_t bones = addr(hairBones);
   float4 r0 = 0.0, r1 = 0.0, r2 = 0.0;
   [unroll]
   for (uint end = 0; end < 2; end++)
   {
      if (end == 1 && !tip)
         break;
      const uint64_t er = rec + end * 32;
      const uint4 bone = uint4(ldu(er), ldu(er + 4), ldu(er + 8), ldu(er + 12));
      const float share = !tip ? 1.0 : (end == 0 ? 1.0 - t : t);
      const float4 weight = ld4(er + 16) * share;
      [unroll]
      for (uint k = 0; k < 4; k++)
      {
         if (weight[k] <= 0.0)
            continue;
         const uint64_t b = bones + uint64_t(bone[k]) * 48;
         r0 += ld4(b) * weight[k];
         r1 += ld4(b + 16) * weight[k];
         r2 += ld4(b + 32) * weight[k];
      }
   }

   const uint64_t prec = input + uint64_t(i) * 64;
   const float4 rest = ld4(prec);
   const float3 pos = float3(dot(r0, float4(rest.xyz, 1.0)), dot(r1, float4(rest.xyz, 1.0)), dot(r2, float4(rest.xyz, 1.0))) + wind;

   const uint64_t output = addr(hairOutput);
   const uint64_t pointOut = output + uint64_t(points) * 48 + uint64_t(i) * 16;
   st3(pointOut, pos);
   st(pointOut + 12, rest.w);

   const uint perPoint = (uint)hairLayout.w;
   const bool raster = (hairRaster.x != 0 || hairRaster.y != 0) && perPoint > 0;
   const float3 n = normalize(pos - hairCenter + 1e-7);
   float3 corners[4];
   [unroll]
   for (uint c = 0; c < 4; c++)
   {
      const float4 corner = float4(ld3(prec + 16 + c * 12), 1.0);
      corners[c] = float3(dot(r0, corner), dot(r1, corner), dot(r2, corner)) + wind;
      st3(output + (uint64_t(i) * 4 + c) * 12, corners[c]);
   }
   if (!raster)
      return;
   // The strand's direction: square to both ribbons' spans.
   const float3 tc = cross(corners[0] - corners[1], corners[2] - corners[3]);
   const float3 tangent = tc / max(length(tc), 1e-12);
   // Up to 4 (ribbons' corners; 1 for lines): DXIL needs the bound to
   // unroll a loop over a uniform.
   [unroll(4)]
   for (uint k = 0; k < min(perPoint, 4u); k++)
   {
      const uint64_t v = addr(hairRaster) + (uint64_t(i) * perPoint + k) * 56;
      st3(v, perPoint == 1 ? pos : corners[k]);
      st3(v + 12, n);
      st3(v + 28, tangent);
      st3(v + 40, perPoint == 1 ? float3(0, 0, 0) : corners[k] - pos);
   }
}
