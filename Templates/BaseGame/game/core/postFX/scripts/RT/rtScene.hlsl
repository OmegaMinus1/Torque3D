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


// The ray tracing scene's hit shading tables (RTSceneManager::GPUInstance,
// GPUMaterial), read by device address, and what a ray hit looks like.
//
// Before including, a shader may define
//    RT_SAMPLER   the SamplerState used for material textures (default s0)
// It gets the uniforms below, which RTSceneManager::setHitTableConsts sets.

#include "../../../rendering/shaders/weatherCoat.hlsl"

uniform uint2 rtInstances;
uniform uint2 rtMaterialSlots;
uniform uint2 rtMaterials;
uniform int rtInstanceCount;
uniform int rtSlotCount;
uniform int rtMaterialCount;
uniform int rtTablesValid;
// The weather (WeatherState), as the raster's surfaces get it: x the dampness every surface darkens and smooths
// by (lighting.hlsl's dampen), y how wet the ground is (the terrain's puddles), z how much snow lies on the terrain
// and w its snow line (world z, m).
uniform float4 rtWeather;
// The season's colours (WeatherState getSeasonTint): x spring, y autumn, z winter, w 1 outside summer.
uniform float4 rtSeason;

// The device's bindless table of every texture.
Texture2D rtTextures[] : register(t0, space2);

#ifndef RT_SAMPLER
SamplerState rtMaterialSampler : register(s0);
#define RT_SAMPLER rtMaterialSampler
#endif

#define RT_KIND_MESH 0
#define RT_KIND_PLANE 1
#define RT_KIND_CURVE 2   // strands: a uint4 per segment (first point, its points' colours, slot), a float4 per point (position, radius)

#define RT_MAT_INVERT_ROUGHNESS 1
#define RT_MAT_ALPHA_TEST 2
#define RT_MAT_TERRAIN 64
#define RT_MAT_GROUND_COVER 128   // GroundCover's grass: lit as the ground under it, from either side
#define RT_MAT_DOUBLE_SIDED 256   // the material is drawn from both sides (Material doubleSided)
#define RT_MAT_HAIR 512           // hair strands (RT_KIND_CURVE)
#define RT_MAT_PRECIP 1024        // falling rain and snow: passes by its vertices' fade (rtPrecipPasses)
#define RT_MAT_SKIN 2048          // skin (Material subSurfaceScatter): lit as the deferred evaluateSkinBRDF
#define RT_MAT_SEASONAL 4096      // takes the season's colours on its green (the raster's MFT_SeasonTint)
#define RT_MAT_SNOW 8192          // snow lying settles on what faces up (the raster's MFT_SnowCover)
#define RT_MAT_GLOW 4
#define RT_MAT_TRANSLUCENT 8
#define RT_MAT_NORMAL_BC3 16
#define RT_MAT_NORMAL_BC5 32

// RTSceneManager::packHitVertex: float3 normal, float2 uv, snorm8x4 tangent
// (w's size an opacity the vertex fades its surface by: decal roads' ends).
#define RT_VERTEX_STRIDE 24

/// A packed tangent's fade: its w's size, 1 with no tangent.
float rtPackedFade(uint packed)
{
   return packed == 0 ? 1.0 : abs(float(int(packed) >> 24)) / 127.0;
}

#define RT_NO_TEXTURE 0xFFFFFFFFu

uint64_t rtAddress(uint2 a)
{
   return (uint64_t(a.y) << 32) | uint64_t(a.x);
}

#ifndef RT_INSTANCE_ID
/// An instance's InstanceID and InstanceContributionToHitGroupIndex, of a
/// query's Committed or Candidate hit. Metal's ray queries can't read the
/// second, and give each instance one 32-bit user ID: the Metal device
/// makes that a row of rtMetalInstances, which holds both.
#ifdef TORQUE_METAL
StructuredBuffer<uint2> rtMetalInstances : register(t2, space1);
#define RT_INSTANCE_ID(q, which) rtMetalInstances[q.which##InstanceID()].x
#define RT_HIT_GROUP_INDEX(q, which) rtMetalInstances[q.which##InstanceID()].y
#else
#define RT_INSTANCE_ID(q, which) q.which##InstanceID()
#define RT_HIT_GROUP_INDEX(q, which) q.which##InstanceContributionToHitGroupIndex()
#endif
#endif

struct RTInstance
{
   uint64_t triangles;
   uint64_t vertices;
   uint materialBase;
   uint kind;
   uint split;      // a mesh's second (opaque) geometry's first triangle, 0 for one geometry
   float2 uvScale;
   float4 coat;     // a shape's weather (ShapeBase): x wet, y snow, w 1 if it has a coat (weatherCoat.hlsl)
};

RTInstance rtLoadInstance(uint index)
{
   const uint64_t a = rtAddress(rtInstances) + uint64_t(index) * 32;
   const uint4 r0 = vk::RawBufferLoad<uint4>(a, 16);
   const uint4 r1 = vk::RawBufferLoad<uint4>(a + 16, 16);
   RTInstance inst;
   inst.triangles = rtAddress(r0.xy);
   inst.vertices = rtAddress(r0.zw);
   // RTSceneManager::packCoat: the slot's low 22 bits, then 5 bits wet + 1 (0: no coat) and 5 bits snow
   inst.materialBase = r1.x & 0x3FFFFFu;
   const uint wetCode = (r1.x >> 22) & 31u;
   inst.coat = float4(wetCode > 0u ? float(wetCode - 1u) / 30.0 : 0.0, float((r1.x >> 27) & 31u) / 31.0, 0.0,
                      wetCode > 0u ? 1.0 : 0.0);
   inst.kind = r1.y & 0xFFu;
   inst.split = r1.y >> 8;
   inst.uvScale = asfloat(r1.zw);
   return inst;
}

struct RTMaterial
{
   float4 baseColor;
   float roughness;
   float metalness;
   uint flags;
   uint diffuseTex;
   uint ormTex;
   uint normalTex;
   float alphaRef;
   uint glowTex;     // emission map, as the deferred GlowMap feature reads it
   float glowMul;
   uint64_t maskAddress; // the alpha test's bit mask, 0 for none (RTSceneManager::AlphaMask)
   uint maskSize;        // log2 of its width, and of its height << 8
   float3 emissive;      // light it gives off, linear (emissiveColor * emissiveStrength)
   float normalStrength; // scales the normal map's tangent-space slope
   float aoStrength;     // 0 ignores the ORM map's occlusion, 1 applies it fully
   float skinScatter;    // RT_MAT_SKIN: how far light scatters under it
   uint skinMapTex;      // RT_MAT_SKIN: its subSurfaceMap (r times skinScatter)
};

RTMaterial rtDefaultMaterial()
{
   RTMaterial m;
   m.baseColor = float4(0.5, 0.5, 0.5, 1.0);
   m.roughness = 1.0;
   m.metalness = 0.0;
   m.flags = 0;
   m.diffuseTex = RT_NO_TEXTURE;
   m.ormTex = RT_NO_TEXTURE;
   m.normalTex = RT_NO_TEXTURE;
   m.alphaRef = 0.0;
   m.glowTex = RT_NO_TEXTURE;
   m.glowMul = 1.0;
   m.maskAddress = 0;
   m.maskSize = 0;
   m.emissive = 0;
   m.normalStrength = 1.0;
   m.aoStrength = 1.0;
   m.skinScatter = 0.0;
   m.skinMapTex = RT_NO_TEXTURE;
   return m;
}

RTMaterial rtLoadMaterial(uint index)
{
   if (index >= (uint)rtMaterialCount)
      return rtDefaultMaterial();
   const uint64_t a = rtAddress(rtMaterials) + uint64_t(index) * 96;   // RTSceneManager::GPUMaterial
   const float4 r0 = vk::RawBufferLoad<float4>(a, 16);
   const uint4 r1 = vk::RawBufferLoad<uint4>(a + 16, 16);
   const uint4 r2 = vk::RawBufferLoad<uint4>(a + 32, 16);
   const uint4 r3 = vk::RawBufferLoad<uint4>(a + 48, 16);
   const float4 r4 = vk::RawBufferLoad<float4>(a + 64, 16);
   const uint4 r5 = vk::RawBufferLoad<uint4>(a + 80, 16);
   RTMaterial m;
   m.baseColor = r0;
   m.roughness = asfloat(r1.x);
   m.metalness = asfloat(r1.y);
   m.flags = r1.z;
   m.diffuseTex = r1.w;
   m.ormTex = r2.x;
   m.normalTex = r2.y;
   m.alphaRef = asfloat(r2.z);
   m.glowTex = r2.w;
   m.glowMul = asfloat(r3.x);
   m.maskAddress = rtAddress(r3.yz);
   m.maskSize = r3.w;
   m.emissive = r4.xyz;
   m.normalStrength = r4.w;
   m.aoStrength = asfloat(r5.x);
   m.skinScatter = asfloat(r5.y);
   m.skinMapTex = r5.z;
   return m;
}

/// What a committed triangle hit tells us (fill from the RayQuery).
struct RTHitInput
{
   uint instanceIndex;
   uint geometryIndex;    ///< Committed geometry: a mesh's alpha-tested triangles, then its opaque ones.
   uint primitiveIndex;
   float2 barycentrics;
   float3x4 worldToObject;
   float3 position;       ///< World.
   bool frontFace;
   float coneWidth;       ///< Ray footprint at the hit, world units (texture LOD).
};

/// A shaded surface point, in the G-buffer's terms.
struct RTSurface
{
   float3 P;
   float3 N;              ///< World, normal mapped. Flip it with Ng.
   float3 Ng;             ///< World, the triangle's interpolated normal: which side the ray met.
   float3 baseColor;      ///< As the G-buffer's colour target holds it.
   float alpha;           ///< Its opacity: the base colour's and diffuse texture's .w.
   float roughness;       ///< 0-1, as the G-buffer's matinfo.b holds it.
   float metalness;
   float ao;
   float3 emission;       ///< Light it gives off, as the deferred glow features add it.
   float3 T;              ///< Hair (RT_MAT_HAIR): the fibre's direction, world; 0 for other surfaces.
   float fibreOffset;     ///< Hair: the hit's distance from the fibre's axis over its radius there (rtHairViewNormal).
   float sss;             ///< Skin (RT_MAT_SKIN): its scattering amount, 0-1, as the G-buffer's matinfo.a holds it.
   uint flags;
   bool valid;
};

float4 rtSample(uint tex, float2 uv, float coneWidth, float uvPerMetre)
{
   uint w, h;
   rtTextures[NonUniformResourceIndex(tex)].GetDimensions(w, h);
   // Texels the ray's footprint covers along a side.
   const float footprint = coneWidth * uvPerMetre * (float)max(w, h);
   const float lod = log2(max(footprint, 1.0));
   return rtTextures[NonUniformResourceIndex(tex)].SampleLevel(RT_SAMPLER, uv, lod);
}

/// True if the triangle's material is alpha-tested (foliage).
bool rtIsAlphaTested(uint instanceIndex, uint primitiveIndex)
{
   if (rtTablesValid == 0 || instanceIndex >= (uint)rtInstanceCount)
      return false;
   const RTInstance inst = rtLoadInstance(instanceIndex);
   if (inst.kind != RT_KIND_MESH)
      return false;
   const uint4 tri = vk::RawBufferLoad<uint4>(inst.triangles + uint64_t(primitiveIndex) * 16, 16);
   if (tri.w == 0xFFFFFFFFu || inst.materialBase + tri.w >= (uint)rtSlotCount)
      return false;
   const RTMaterial mat =
      rtLoadMaterial(vk::RawBufferLoad<uint>(rtAddress(rtMaterialSlots) + uint64_t(inst.materialBase + tri.w) * 4, 4));
   return (mat.flags & RT_MAT_ALPHA_TEST) != 0;
}

#ifdef RT_TRANSLUCENT_HITS
/// Shaders that shade blended translucent surfaces themselves (the path
/// tracer, by their alpha) set this for the rays that should stop at them.
static bool rtAcceptTranslucent = false;
/// Nonzero: rays not accepting translucent surfaces (shadow rays) stop at
/// one with the chance of its alpha, a random per triangle from this seed,
/// so many of them average to the light it lets through. 0 passes them.
static uint rtTranslucentShadowSeed = 0;
#endif

/// The fade at barycentrics w of a triangle's vertices.
float rtTriangleFade(uint64_t vertices, uint4 tri, float3 w)
{
   float fade = 0.0;
   [unroll]
   for (uint k = 0; k < 3; k++)
      fade += w[k] * rtPackedFade(vk::RawBufferLoad<uint>(vertices + uint64_t(tri[k]) * RT_VERTEX_STRIDE + 20, 4));
   return fade;
}

uint rtHash(uint x)
{
   x ^= x >> 16;
   x *= 0x7FEB352Du;
   x ^= x >> 15;
   x *= 0x846CA68Bu;
   x ^= x >> 16;
   return x;
}

/// Hair (RT_KIND_CURVE) is non-opaque where its strands are see-through (a
/// .hair file's transparency): a candidate on a segment passes with the
/// chance of its opacity (its two points' mean), decided by a hash of this
/// seed and the segment. 0, the default, keeps the same segments for every
/// ray (still, a fixed share of them); the path tracer sets one a ray, so
/// its samples average to the opacity.
static uint rtHairAlphaSeed = 0;

bool rtHairPasses(RTInstance inst, uint instanceIndex, uint primitiveIndex)
{
   const uint4 seg = vk::RawBufferLoad<uint4>(inst.triangles + uint64_t(primitiveIndex) * 16, 16);
   const float transparency = float(((seg.y >> 24) & 0x7Fu) + ((seg.z >> 24) & 0x7Fu)) * (0.5 / 127.0);
   if (transparency <= 0.0)
      return true;
   // The segment, not the triangle: both ribbons agree.
   const uint h = rtHash(rtHairAlphaSeed ^ rtHash(instanceIndex * 0x9E3779B9u + seg.x));
   return float(h >> 8) * (1.0 / 16777216.0) >= transparency;
}

/// Falling rain and snow (RT_MAT_PRECIP): a candidate on a drop passes with the
/// chance of its opacity (the vertices' fade at the hit), decided by a hash of
/// rtHairAlphaSeed and the drop (four triangles each; not the instance, whose
/// index changes from frame to frame). Where no seed is set (RT reflections and
/// shadows) the same drops stop every ray, which the denoisers can follow; the
/// path tracer sets one a ray, so its samples average to the opacity.
bool rtPrecipPasses(RTMaterial mat, RTInstance inst, uint4 tri, uint primitiveIndex, float2 barycentrics)
{
   const float3 w = float3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
   const float a = mat.baseColor.a * rtTriangleFade(inst.vertices, tri, w);
   const uint h = rtHash(rtHairAlphaSeed ^ rtHash((primitiveIndex >> 2) * 0x9E3779B9u + 0x68E31DA4u));
   return float(h >> 8) * (1.0 / 16777216.0) < a;
}

/// For a candidate hit on non-opaque geometry: true if the material's alpha
/// test keeps the surface there (or it has no alpha test). Blended
/// translucent surfaces (glass, decals) are passed through, unless the
/// shader takes them (RT_TRANSLUCENT_HITS, rtAcceptTranslucent). Only a mesh's
/// first geometry is non-opaque, so the primitive is the triangle.
bool rtAlphaTestPasses(uint instanceIndex, uint primitiveIndex, float2 barycentrics)
{
   if (rtTablesValid == 0 || instanceIndex >= (uint)rtInstanceCount)
      return true;
   const RTInstance inst = rtLoadInstance(instanceIndex);
   if (inst.kind == RT_KIND_CURVE)
      return rtHairPasses(inst, instanceIndex, primitiveIndex);
   if (inst.kind != RT_KIND_MESH)
      return true;
   const uint4 tri = vk::RawBufferLoad<uint4>(inst.triangles + uint64_t(primitiveIndex) * 16, 16);
   if (tri.w == 0xFFFFFFFFu || inst.materialBase + tri.w >= (uint)rtSlotCount)
      return true;
   const RTMaterial mat =
      rtLoadMaterial(vk::RawBufferLoad<uint>(rtAddress(rtMaterialSlots) + uint64_t(inst.materialBase + tri.w) * 4, 4));
   if (mat.flags & RT_MAT_PRECIP)
      return rtPrecipPasses(mat, inst, tri, primitiveIndex, barycentrics);
   if (mat.flags & RT_MAT_TRANSLUCENT)
   {
#ifdef RT_TRANSLUCENT_HITS
      if (!rtAcceptTranslucent)
      {
         if (rtTranslucentShadowSeed == 0)
            return false;
         const float3 w = float3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
         float a = mat.baseColor.a * rtTriangleFade(inst.vertices, tri, w);
         if (mat.diffuseTex != RT_NO_TEXTURE)
         {
            float2 uv = 0;
            [unroll]
            for (uint k = 0; k < 3; k++)
               uv += w[k] * vk::RawBufferLoad<float2>(inst.vertices + uint64_t(tri[k]) * RT_VERTEX_STRIDE + 12, 4);
            a *= rtTextures[NonUniformResourceIndex(mat.diffuseTex)].SampleLevel(RT_SAMPLER, uv, 0).a;
         }
         uint x = rtTranslucentShadowSeed ^ (instanceIndex * 0x9E3779B9u + primitiveIndex * 0x85EBCA6Bu);
         x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
         return float(x >> 8) * (1.0 / 16777216.0) < a;
      }
#else
      return false;
#endif
   }
   if ((mat.flags & RT_MAT_ALPHA_TEST) == 0)
      return true;

   float alpha = mat.baseColor.a;
   if (mat.diffuseTex != RT_NO_TEXTURE)
   {
      const float3 w = float3(1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);
      float2 uv = 0;
      [unroll]
      for (uint k = 0; k < 3; k++)
         uv += w[k] * vk::RawBufferLoad<float2>(inst.vertices + uint64_t(tri[k]) * RT_VERTEX_STRIDE + 12, 4);
      // The cut-out's bit mask, with base colour and threshold baked in:
      // a texture sample inside traversal costs far more.
      if (mat.maskAddress != 0)
      {
         const uint2 size = uint2(1u << (mat.maskSize & 0xFFu), 1u << (mat.maskSize >> 8));
         const uint2 t = min(uint2(frac(uv) * float2(size)), size - 1);
         const uint bit = t.y * size.x + t.x;
         return (vk::RawBufferLoad<uint>(mat.maskAddress + uint64_t(bit >> 5) * 4, 4) >> (bit & 31u)) & 1u;
      }
      // The top mip: lower ones blur cut-outs away.
      alpha *= rtTextures[NonUniformResourceIndex(mat.diffuseTex)].SampleLevel(RT_SAMPLER, uv, 0).a;
   }
   return alpha >= mat.alphaRef;
}

#ifdef RT_STOCHASTIC_ALPHA
/// Shaders that average many rays (GI probes) may take alpha-tested
/// geometry for a cover of rtFoliageOpacity in place of testing its
/// cut-outs: each ray stops at each such triangle with that chance, decided
/// by a hash of rtAlphaSeed (set per ray), the instance and the triangle.
/// It needs no loads, which in dense foliage are most of a ray's cost.
uniform float rtFoliageOpacity;   // below 0, the cut-outs are tested
static uint rtAlphaSeed;

bool rtCandidatePasses(uint instanceIndex, uint primitiveIndex, float2 barycentrics)
{
   if (rtFoliageOpacity < 0.0)
      return rtAlphaTestPasses(instanceIndex, primitiveIndex, barycentrics);
   const uint h = rtHash(rtAlphaSeed ^ rtHash(instanceIndex * 0x9E3779B9u + primitiveIndex));
   return (h >> 8) * (1.0 / 16777216.0) < rtFoliageOpacity;
}
#define RT_CANDIDATE_PASSES rtCandidatePasses
#else
#define RT_CANDIDATE_PASSES rtAlphaTestPasses
#endif

/// Runs a RayQuery that may meet non-opaque (alpha-tested) geometry to the
/// end, committing the candidates whose alpha test passes. Use in place of
/// a single q.Proceed() when the query isn't RAY_FLAG_FORCE_OPAQUE.
///
/// An instance's index in the hit tables is its
/// InstanceContributionToHitGroupIndex: the scene is two structures
/// (rtScene, rtDynamicScene), and InstanceIndex() counts within one.
///
/// A candidate that isn't a triangle is a see-through hair strand's swept
/// sphere (RT_KIND_CURVE; the scene has no procedural boxes): Vulkan reports
/// it as a candidate of neither kind, its primitive the segment. It passes
/// by the strand's opacity (rtAlphaTestPasses, not the foliage shortcut).
#define RT_RESOLVE_ALPHA_TEST(q) \
   while (q.Proceed()) \
   { \
      bool rtPasses_; \
      if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) \
         rtPasses_ = RT_CANDIDATE_PASSES(RT_HIT_GROUP_INDEX(q, Candidate), q.CandidatePrimitiveIndex(), \
                                         q.CandidateTriangleBarycentrics()); \
      else \
         rtPasses_ = rtAlphaTestPasses(RT_HIT_GROUP_INDEX(q, Candidate), q.CandidatePrimitiveIndex(), 0.0); \
      if (rtPasses_) \
         q.CommitNonOpaqueTriangleHit(); \
   }

/// A committed hit, from either structure. Hits are tested as anything
/// committed, not COMMITTED_TRIANGLE_HIT alone: Vulkan's linear swept
/// spheres (hair strands, RT_KIND_CURVE) commit as a kind of their own.
struct RTTraceHit
{
   bool hit;
   float t;
   uint instanceIndex;    ///< In the hit tables (rtLoadInstance).
   uint instanceID;       ///< The object's index (CommittedInstanceID).
   uint geometryIndex;
   uint primitiveIndex;
   float2 barycentrics;
   float3x4 worldToObject;
   bool frontFace;
};

#define RT_TAKE_HIT_(q, h) \
   h.hit = true; \
   h.t = q.CommittedRayT(); \
   h.instanceIndex = RT_HIT_GROUP_INDEX(q, Committed); \
   h.instanceID = RT_INSTANCE_ID(q, Committed); \
   h.geometryIndex = q.CommittedGeometryIndex(); \
   h.primitiveIndex = q.CommittedPrimitiveIndex(); \
   h.barycentrics = q.CommittedTriangleBarycentrics(); \
   h.worldToObject = q.CommittedWorldToObject3x4(); \
   h.frontFace = q.CommittedTriangleFrontFace();

/// Each RT_TRACE_* site declares its own query object unless the shader
/// defines RT_SHARED_QUERIES: then all closest hit traces share one, and all
/// occlusion traces another (their flags RAY_FLAG_NONE and
/// RT_SHARED_ANY_FLAGS, whatever the site asks). A query's traversal stack
/// takes shared memory for every thread of the group, so a shader that
/// traces from many places otherwise holds a stack per place, and fewer of
/// its groups fit on the GPU at once.
/// Not on D3D12: DXC declares ray tracing tier 1.1 for static query objects
/// even in a stage that never traces (the path tracer's finish pass), and
/// validation then rejects the shader; each site declares its own there.
#if defined(RT_SHARED_QUERIES) && !defined(TORQUE_D3D12)
#define RT_SHARED_ANY_FLAGS (RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES)
static RayQuery<RAY_FLAG_NONE> rtSharedClosestQ_;
static RayQuery<RT_SHARED_ANY_FLAGS> rtSharedAnyQ_;
#define RT_DECLARE_CLOSEST_(FLAGS)
#define RT_CLOSEST_Q_ rtSharedClosestQ_
#define RT_DECLARE_ANY_(FLAGS)
#define RT_ANY_Q_ rtSharedAnyQ_
#else
#define RT_DECLARE_CLOSEST_(FLAGS) RayQuery<FLAGS> rtQc_;
#define RT_CLOSEST_Q_ rtQc_
#define RT_DECLARE_ANY_(FLAGS) RayQuery<FLAGS> rtQa_;
#define RT_ANY_Q_ rtQa_
#endif

/// A shader that defines RT_NAN_GUARD before including this file skips
/// rays with a NaN or infinite origin or direction, or a NaN extent, as
/// misses. The spec forbids them, and on AMD's drivers a traversal fed a
/// NaN can read outside the structures: a page fault, the device lost.
/// Without the define the traces expand exactly as before.
#ifdef RT_NAN_GUARD
#define RT_GUARD_BEGIN_(ray) \
      if (all(isfinite(ray.Origin)) && all(isfinite(ray.Direction)) && !isnan(ray.TMin) && !isnan(ray.TMax)) \
      {
#define RT_GUARD_END_ }
#else
#define RT_GUARD_BEGIN_(ray)
#define RT_GUARD_END_
#endif

/// The closest hit of @a ray (a RayDesc) in both structures, into @a h (an
/// RTTraceHit): RayQuery<FLAGS>, with alpha tests resolved. The dynamic
/// structure goes first: it holds the terrain, which most rays meet, and
/// its hit then bounds the larger static traversal. One query object traces
/// both: a second would double its traversal state, which costs occupancy.
#define RT_TRACE_CLOSEST_ONCE_(FLAGS, mask, ray, h) \
   { \
      RayDesc rtRay_ = ray; \
      h = (RTTraceHit)0; \
      RT_GUARD_BEGIN_(rtRay_) \
      RT_DECLARE_CLOSEST_(FLAGS) \
      RT_CLOSEST_Q_.TraceRayInline(rtDynamicScene, RAY_FLAG_NONE, mask, rtRay_); \
      RT_RESOLVE_ALPHA_TEST(RT_CLOSEST_Q_); \
      if (RT_CLOSEST_Q_.CommittedStatus() != COMMITTED_NOTHING) \
      { \
         RT_TAKE_HIT_(RT_CLOSEST_Q_, h); \
         rtRay_.TMax = h.t; \
      } \
      RT_CLOSEST_Q_.TraceRayInline(rtScene, RAY_FLAG_NONE, mask, rtRay_); \
      RT_RESOLVE_ALPHA_TEST(RT_CLOSEST_Q_); \
      if (RT_CLOSEST_Q_.CommittedStatus() != COMMITTED_NOTHING) \
      { \
         RT_TAKE_HIT_(RT_CLOSEST_Q_, h); \
      } \
      RT_GUARD_END_ \
   }

/// On Metal (Apple M5, macOS 26) a ray query that doesn't force opacity
/// now and then misses what it should hit: the same ray traced twice in one
/// thread misses at different pixels each time (about 70 of 1.4 million eye
/// rays at 1600x900, never both), mostly along terrain triangle edges. It
/// needs non-opaque instances in the structure; forcing every ray or
/// instance opaque ends it, which alpha tests can't have. So a miss there
/// traces once more. Vulkan and D3D12 trace once.
#ifdef TORQUE_METAL
#define RT_TRACE_CLOSEST(FLAGS, mask, ray, h) \
   { \
      RT_TRACE_CLOSEST_ONCE_(FLAGS, mask, ray, h) \
      if (!h.hit) \
         RT_TRACE_CLOSEST_ONCE_(FLAGS, mask, ray, h) \
   }
#else
#define RT_TRACE_CLOSEST(FLAGS, mask, ray, h) RT_TRACE_CLOSEST_ONCE_(FLAGS, mask, ray, h)
#endif

/// Any hit of @a ray in either structure into @a h (the first one a query
/// commits, for occlusion): the dynamic structure first (terrain ends most
/// blocked rays early), the static one only when it has none.
#define RT_TRACE_ANY(FLAGS, mask, ray, h) \
   { \
      h = (RTTraceHit)0; \
      RT_GUARD_BEGIN_(ray) \
      RT_DECLARE_ANY_(FLAGS) \
      RT_ANY_Q_.TraceRayInline(rtDynamicScene, RAY_FLAG_NONE, mask, ray); \
      RT_RESOLVE_ALPHA_TEST(RT_ANY_Q_); \
      if (RT_ANY_Q_.CommittedStatus() == COMMITTED_NOTHING) \
      { \
         RT_ANY_Q_.TraceRayInline(rtScene, RAY_FLAG_NONE, mask, ray); \
         RT_RESOLVE_ALPHA_TEST(RT_ANY_Q_); \
      } \
      if (RT_ANY_Q_.CommittedStatus() != COMMITTED_NOTHING) \
      { \
         RT_TAKE_HIT_(RT_ANY_Q_, h); \
      } \
      RT_GUARD_END_ \
   }

/// A terrain's detail maps at a hit, as the raster's terrain detail feature
/// adds them to the base colour: (detail * 2 - 1) * strength, blended over
/// the four layer samples around the point and faded out by the layer's
/// distance from the camera. @a detail is RTSceneManager::TerrainEntry's
/// buffer; uv runs over the block, at its vertices' centres.
float3 rtTerrainDetail(uint64_t detail, float2 uv, float3 position, float coneWidth, float uvPerMetre)
{
   const uint size = vk::RawBufferLoad<uint>(detail, 4);
   const uint count = vk::RawBufferLoad<uint>(detail + 4, 4);
   const uint64_t layerBytes = detail + 16 + uint64_t(count) * 16;
   const float2 g = uv * size - 0.5;
   const int2 c0 = int2(floor(g));
   const float2 f = g - c0;
   const float camDist = distance(position, eyePosWorld);
   float3 sum = 0;
   [unroll]
   for (uint k = 0; k < 4; k++)
   {
      const int2 c = clamp(c0 + int2(k & 1, k >> 1), 0, int(size) - 1);
      const float w = ((k & 1) ? f.x : 1.0 - f.x) * ((k >> 1) ? f.y : 1.0 - f.y);
      if (w <= 0.0)
         continue;
      const uint byteIndex = uint(c.y) * size + uint(c.x);
      const uint layer = (vk::RawBufferLoad<uint>(layerBytes + (byteIndex & ~3u), 4) >> ((byteIndex & 3u) * 8)) & 0xFFu;
      if (layer >= count)
         continue;
      const uint4 r = vk::RawBufferLoad<uint4>(detail + 16 + uint64_t(layer) * 16, 4);
      if (r.x == RT_NO_TEXTURE)
         continue;
      const float scale = asfloat(r.y), strength = asfloat(r.z), fadeDist = asfloat(r.w);
      const float fade = saturate((fadeDist - camDist) / fadeDist);
      if (fade <= 0.0)
         continue;
      // The raster's detail coordinate flips v.
      const float3 d = rtSample(r.x, uv * float2(scale, -scale), coneWidth, uvPerMetre * scale).rgb * 2.0 - 1.0;
      sum += d * (strength * fade * w);
   }
   return sum;
}

// The raster's weather on a surface (WeatherState): weatherMaterial.hlsl's season colours (MFT_SeasonTint,
// MFT_TerrainSeason) and snow on what faces up (MFT_SnowCover), lighting.hlsl's dampen on every surface, and on the
// terrain terrain/wetGround.hlsl's puddles (without rain's rings) and terrain/snowCover.hlsl's snow. Same numbers.
#include "core/rendering/shaders/weatherMaterial.hlsl"

float rtWetHash(float k, float salt)
{
   float3 p = frac(float3(k * 0.1031, k * 0.1030 + salt, k * 0.0973 + salt * 0.37));
   p += dot(p, p.yzx + 33.33);
   return frac((p.x + p.y) * p.z);
}

float rtWetNoise1(float2 p)
{
   const float2 i = floor(p);
   float2 f = frac(p);
   f = f * f * (3.0 - 2.0 * f);
   const float k = i.x * 57.0 + i.y * 113.0;
   const float a = rtWetHash(k, 0.17), b = rtWetHash(k + 57.0, 0.17);
   const float c = rtWetHash(k + 113.0, 0.17), d = rtWetHash(k + 170.0, 0.17);
   return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

void rtWeatherSurface(inout RTSurface s, float4 coat, float3 objectPos)
{
   // Rain and snow falling are the weather already
   if (s.flags & RT_MAT_PRECIP)
      return;
   // A shape with its own weather (ShapeBase's coat), as the raster's MFT_WeatherCoat draws it; the drops
   // stand still (no clock: the path tracer's frames add up). The level's dampness leaves it alone.
   if (coat.w > 0.0)
   {
      float4 albedo = float4(s.baseColor, 1.0);
      float4 info = float4(((s.flags & RT_MAT_HAIR) != 0 ? 2.0 : 0.0) / 255.0, s.ao, s.roughness, s.metalness);
      applyWeatherCoat(albedo, info, float4(coat.xy, 0.0, 1.0), float4(objectPos, s.P.z), s.Ng.z);
      s.baseColor = albedo.rgb;
      s.roughness = info.b;
      s.metalness = info.a;
      return;
   }
   // The season's colours on what is green (baseColor is gamma, as the G-buffer's albedo); grass only goes gold
   if (rtSeason.w > 0.0 && (s.flags & (RT_MAT_SEASONAL | RT_MAT_TERRAIN)) != 0)
      s.baseColor = seasonTint(s.baseColor, rtSeason, s.P, (s.flags & (RT_MAT_TERRAIN | RT_MAT_GROUND_COVER)) != 0 ? 0.0 : 1.0);
   // Snow lying on what faces up (the terrain has its own, below)
   if (rtWeather.z > 0.0 && (s.flags & (RT_MAT_SNOW | RT_MAT_TERRAIN)) == RT_MAT_SNOW)
   {
      const float lie = materialSnow(float4(s.P, s.Ng.z), float4(rtWeather.zw, 0.0, 0.0));
      s.baseColor = lerp(s.baseColor, float3(0.86, 0.88, 0.92), lie);
      s.roughness = lerp(s.roughness, 0.55, lie);
      s.metalness = lerp(s.metalness, 0.0, lie);
      s.N = normalize(lerp(s.N, s.Ng, lie * 0.8));
   }
   // Damp: darker, smoother, never rougher
   const float damp = rtWeather.x;
   if (damp > 0.0)
   {
      s.roughness = min(s.roughness, lerp(s.roughness, 0.18, damp * 0.85));
      s.baseColor *= lerp(1.0, 0.62, damp);
   }
   if ((s.flags & RT_MAT_TERRAIN) == 0)
      return;
   const float upness = s.Ng.z;   // (the terrain's own normal, no detail bumps)

   // Puddles on flat ground, more the wetter
   const float wet = rtWeather.y;
   if (wet > 0.0)
   {
      const float flatness = smoothstep(0.95, 0.99, upness);
      const float lvl = lerp(0.72, 0.5, wet);
      const float2 q = s.P.xy / 9.0;
      const float n = rtWetNoise1(q) * 0.65 + rtWetNoise1(q * 2.13 + 7.3) * 0.35;
      const float puddle = smoothstep(lvl, lvl + 0.06, n) * flatness * min(wet * 2.0, 1.0);
      s.roughness = lerp(s.roughness, 0.03, puddle);
      s.baseColor *= lerp(1.0, 0.55, puddle);
      s.N = normalize(lerp(s.N, float3(0, 0, 1), puddle));
   }

   // Snow over a ragged snow line, on ground facing up enough
   const float cover = rtWeather.z;
   if (cover > 0.0)
   {
      const float3 p = s.P;
      const float r = sin(p.x * 0.021 + sin(p.y * 0.013) * 2.0) * sin(p.y * 0.019 - p.x * 0.007) * 6.0
                    + sin(p.x * 0.17 + p.y * 0.11) * 1.2;
      const float high = smoothstep(rtWeather.w - 2.0, rtWeather.w + 2.0, p.z + r);
      const float snow = cover * high * smoothstep(0.38, 0.68, upness);
      s.baseColor = lerp(s.baseColor, float3(0.86, 0.88, 0.92), snow);
      s.roughness = lerp(s.roughness, 0.55, snow);
      s.N = normalize(lerp(s.N, s.Ng, snow * 0.8));
   }
}

RTSurface rtGetSurface(RTHitInput hit)
{
   RTSurface s;
   s.P = hit.position;
   s.valid = false;
   s.N = float3(0, 0, 1);
   s.Ng = s.N;
   s.baseColor = 0.5;
   s.alpha = 1.0;
   s.roughness = 1.0;
   s.metalness = 0.0;
   s.ao = 1.0;
   s.emission = 0;
   s.T = 0;
   s.fibreOffset = 1.0;
   s.sss = 0.0;
   s.flags = 0;
   if (rtTablesValid == 0 || hit.instanceIndex >= (uint)rtInstanceCount)
      return s;

   const RTInstance inst = rtLoadInstance(hit.instanceIndex);
   float3 n = 0;
   float4 t = 0;          // tangent, w the bitangent's sign; 0 for none
   float2 uv = 0;
   uint slot = 0xFFFFFFFFu;
   float4 strandColor = 0;  // a strand's own colour (w 1), in place of its material's
   float uvPerMetre = 1.0;
   float fade = 1.0;
   if (inst.kind == RT_KIND_PLANE)
   {
      uv = hit.position.xy * inst.uvScale;
      uvPerMetre = max(abs(inst.uvScale.x), abs(inst.uvScale.y));
      n = float3(0, 0, 1);
      // u and v run along x and y, each in its scale's direction.
      t = float4(sign(inst.uvScale.x), 0.0, 0.0, -sign(inst.uvScale.x) * sign(inst.uvScale.y));
      slot = 0;
   }
   else if (inst.kind == RT_KIND_CURVE)
   {
      // A round segment between two points, its radius blended along it
      // (a linear swept sphere), hit as that or as two crossed triangle
      // ribbons through its axis (four triangles a segment, each with
      // the segment's record). The hit's place along it, and the normal
      // out of its axis there, leaning by its taper; a ribbon's hit lies
      // inside the strand, as far out as fibreOffset says.
      const uint4 seg = vk::RawBufferLoad<uint4>(inst.triangles + uint64_t(hit.primitiveIndex) * 16, 16);
      const float4 a = vk::RawBufferLoad<float4>(inst.vertices + uint64_t(seg.x) * 16, 16);
      const float4 b = vk::RawBufferLoad<float4>(inst.vertices + uint64_t(seg.x + 1) * 16, 16);
      const float3 p = mul(hit.worldToObject, float4(hit.position, 1.0));
      const float3 axis = b.xyz - a.xyz;
      const float len = max(length(axis), 1e-9);
      const float3 dir = axis / len;
      const float u = saturate(dot(p - a.xyz, dir) / len);
      float3 radial = p - (a.xyz + axis * u);
      radial -= dir * dot(radial, dir);
      const float rl = length(radial);
      s.fibreOffset = rl / max(lerp(a.w, b.w, u), 1e-9);
      // At an end cap, or a hit right on the axis: no side to lean from.
      radial = rl > 1e-9 ? radial / rl : (abs(dir.z) < 0.9 ? normalize(cross(dir, float3(0, 0, 1)))
                                                           : normalize(cross(dir, float3(1, 0, 0))));
      n = radial - dir * ((b.w - a.w) / len);
      t = float4(dir, 1.0);
      uv = float2(u, 0.0);
      slot = seg.w;
      // The strand's own colour where it has one (a .hair file's), blended
      // along the segment: RGB8 of the square roots, the top bit set (the 7
      // under it are the transparency, which rtHairPasses reads).
      if ((seg.y >> 31) != 0)
      {
         const float3 ca = float3(seg.y & 0xFF, (seg.y >> 8) & 0xFF, (seg.y >> 16) & 0xFF) / 255.0;
         const float3 cb = float3(seg.z & 0xFF, (seg.z >> 8) & 0xFF, (seg.z >> 16) & 0xFF) / 255.0;
         const float3 c = lerp(ca, cb, u);
         strandColor = float4(c * c, 1.0);
      }
   }
   else
   {
      const uint triIndex = hit.primitiveIndex + (hit.geometryIndex != 0 ? inst.split : 0);
      const uint4 tri = vk::RawBufferLoad<uint4>(inst.triangles + uint64_t(triIndex) * 16, 16);
      const float3 w = float3(1.0 - hit.barycentrics.x - hit.barycentrics.y, hit.barycentrics.x, hit.barycentrics.y);
      [unroll]
      for (uint k = 0; k < 3; k++)
      {
         const uint64_t v = inst.vertices + uint64_t(tri[k]) * RT_VERTEX_STRIDE;
         n += w[k] * vk::RawBufferLoad<float3>(v, 4);
         uv += w[k] * vk::RawBufferLoad<float2>(v + 12, 4);
         const uint packed = vk::RawBufferLoad<uint>(v + 20, 4);
         const int4 b = int4(packed << 24, packed << 16, packed << 8, packed) >> 24;
         t += w[k] * float4(b) / 127.0;
      }
      fade = rtTriangleFade(inst.vertices, tri, w);
      slot = tri.w;
      // Meshes are taken as a uv a metre; others (terrain) say theirs.
      if (inst.uvScale.x > 0.0)
         uvPerMetre = inst.uvScale.x;
   }

   // Object to world for normals: the inverse transpose. The tangent goes
   // the same way, which keeps its direction for rotation and even scale;
   // it is made square to the normal below.
   n = mul(n, (float3x3)hit.worldToObject);
   s.N = normalize(n);
   s.Ng = s.N;
   t.xyz = mul(t.xyz, (float3x3)hit.worldToObject);
   if (inst.kind == RT_KIND_CURVE && dot(t.xyz, t.xyz) > 1e-12)
      s.T = normalize(t.xyz);

   RTMaterial mat = rtDefaultMaterial();
   if (slot != 0xFFFFFFFFu && inst.materialBase + slot < (uint)rtSlotCount)
      mat = rtLoadMaterial(vk::RawBufferLoad<uint>(rtAddress(rtMaterialSlots) + uint64_t(inst.materialBase + slot) * 4, 4));

   float4 base = mat.baseColor;
   if (strandColor.w > 0.0)
      base.rgb = strandColor.rgb;
   if (mat.diffuseTex != RT_NO_TEXTURE)
      base *= rtSample(mat.diffuseTex, uv, hit.coneWidth, uvPerMetre);
   if ((mat.flags & RT_MAT_TERRAIN) && mat.maskAddress != 0)
      base.rgb += rtTerrainDetail(mat.maskAddress, uv, hit.position, hit.coneWidth, uvPerMetre);
   s.baseColor = base.rgb;
   s.alpha = saturate(base.a) * fade;
   s.roughness = mat.roughness;
   s.metalness = mat.metalness;
   if (mat.ormTex != RT_NO_TEXTURE)
   {
      const float3 orm = rtSample(mat.ormTex, uv, hit.coneWidth, uvPerMetre).rgb;
      // As the deferred AOStrength feature: toward none by aoStrength.
      s.ao = 1.0 - (1.0 - orm.r) * mat.aoStrength;
      s.roughness = (mat.flags & RT_MAT_INVERT_ROUGHNESS) ? 1.0 - orm.g : orm.g;
      s.metalness = orm.b;
   }
   // Skin, as the deferred SkinScatter feature writes it: its amount (times
   // its map's r) in place of metalness.
   if (mat.flags & RT_MAT_SKIN)
   {
      float sss = mat.skinScatter;
      if (mat.skinMapTex != RT_NO_TEXTURE)
         sss *= rtSample(mat.skinMapTex, uv, hit.coneWidth, uvPerMetre).r;
      s.sss = saturate(sss);
      s.metalness = 0.0;
   }
#ifndef RT_HAIR_BSDF
   // Hair keeps its azimuthal roughness where others keep metalness, for
   // the path tracer's hair BSDF (it defines RT_HAIR_BSDF). Shaders without
   // it light hair as a rough dielectric.
   if (mat.flags & RT_MAT_HAIR)
      s.metalness = 0.0;
#endif
   // Emission, as the deferred GlowMask (glow) and GlowMap features add it
   // to the light buffer.
   if (mat.flags & RT_MAT_GLOW)
      s.emission += base.rgb * 10.0;
   if (mat.glowTex != RT_NO_TEXTURE)
      s.emission += pow(max(rtSample(mat.glowTex, uv, hit.coneWidth, uvPerMetre).rgb * mat.glowMul, 0.0), 3.54406804435);
   // The EmissiveColor feature's own colour, added after lighting.
   s.emission += mat.emissive;
   // The normal map, as the deferred NormalMap feature reads it: x along
   // the tangent, y along the bitangent, cross(T, N) * w.
   if (mat.normalTex != RT_NO_TEXTURE && dot(t.xyz, t.xyz) > 1e-4)
   {
      const float4 m = rtSample(mat.normalTex, uv, hit.coneWidth, uvPerMetre);
      float3 tn;
      if (mat.flags & (RT_MAT_NORMAL_BC3 | RT_MAT_NORMAL_BC5))
      {
         tn.xy = ((mat.flags & RT_MAT_NORMAL_BC3) ? m.ag : m.gr) * 2.0 - 1.0;
         tn.z = sqrt(saturate(1.0 - dot(tn.xy, tn.xy)));
      }
      else
         tn = m.xyz * 2.0 - 1.0;
      // As the NormalScale feature: the slope scaled, the length restored below.
      tn.xy *= mat.normalStrength;
      const float3 T = normalize(t.xyz - s.N * dot(t.xyz, s.N));
      const float3 B = cross(T, s.N) * (t.w < 0.0 ? -1.0 : 1.0);
      const float3 mapped = tn.x * T + tn.y * B + tn.z * s.N;
      if (dot(mapped, mapped) > 1e-8)
         s.N = normalize(mapped);
   }
   s.flags = mat.flags;
   rtWeatherSurface(s, inst.coat, mul(hit.worldToObject, float4(hit.position, 1.0)));
   s.valid = true;
   return s;
}

//-----------------------------------------------------------------------------
// Shading, after lighting.hlsl's evaluateStandardBRDF and the probe pass
//-----------------------------------------------------------------------------

static const float RT_PI = 3.14159265;

float rtD_GGX(float NdotH, float a)
{
   const float a2 = a * a;
   const float f = (NdotH * a2 - NdotH) * NdotH + 1.0;
   return a2 / (RT_PI * f * f);
}

float rtV_SmithGGXCorrelated(float NdotV, float NdotL, float a)
{
   const float a2 = a * a;
   const float lambdaV = NdotL * sqrt((-NdotV * a2 + NdotV) * NdotV + a2);
   const float lambdaL = NdotV * sqrt((-NdotL * a2 + NdotL) * NdotL + a2);
   return 0.5 / (lambdaV + lambdaL + 1e-5);
}

float3 rtF_Schlick(float3 f0, float u)
{
   return f0 + (1.0 - f0) * pow(1.0 - u, 5.0);
}

float3 rtToLinear(float3 c)
{
   return pow(abs(c), 2.2);
}

/// How far past its terminator a surface takes direct light (N.L above
/// this): skin's wrapped diffuse and the light through its thin parts reach
/// round the far side; others none.
float rtLitReach(RTSurface s)
{
   return (s.flags & RT_MAT_SKIN) ? -0.9 : 0.0;
}

float3 rtSkinLight(RTSurface s, float3 V, float3 L, float3 lightColor, float brightness, float shadow);

/// Direct light from a directional light toward @a L (unit), with
/// visibility @a shadow, as the deferred sun shader computes it.
float3 rtDirectLight(RTSurface s, float3 V, float3 L, float3 lightColor, float brightness, float shadow)
{
   if (s.flags & RT_MAT_SKIN)
      return rtSkinLight(s, V, L, lightColor, brightness, shadow);
   const float roughness = s.roughness * 0.92 + 0.04;
   const float a = roughness * roughness;
   const float3 albedo = max(rtToLinear(s.baseColor), 0.04);
   const float3 f0 = lerp(0.04, albedo, s.metalness);
   const float3 H = normalize(V + L);
   const float NdotL = saturate(dot(s.N, L));
   const float NdotV = clamp(dot(s.N, V), 0.0009765625, 0.9990234375);
   const float NdotH = saturate(dot(s.N, H));
   const float HdotV = saturate(dot(H, V));

   const float3 F = rtF_Schlick(f0, HdotV);
   const float D = rtD_GGX(NdotH, a);
   // The visibility term already holds the 1 / (4 NdotV NdotL) of Cook-Torrance
   // (the raster's plain Smith G doesn't, so it divides): dividing again
   // made edge-on surfaces (noisy foliage normals) glare white.
   const float Vis = rtV_SmithGGXCorrelated(NdotV, NdotL, a);
   const float3 specular = D * Vis * F;
   const float3 diffuse = s.baseColor * s.ao * (RT_PI * 0.5);
   const float3 kD = (1.0 - F) * (1.0 - s.metalness);
   return (kD * diffuse + specular) * lightColor * (NdotL * shadow * brightness);
}

/// Direct light on skin, as the deferred evaluateSkinBRDF (lighting.hlsl):
/// the lit side as other surfaces, then Green's wrapped diffuse (light that
/// travels furthest under skin, a soft reddened edge, wider where it scatters
/// more) under a softened shadow, and the light through thin parts lit from
/// behind (an ear's rim, a nostril's wing).
float3 rtSkinLight(RTSurface s, float3 V, float3 L, float3 lightColor, float brightness, float shadow)
{
   const float roughness = s.roughness * 0.92 + 0.04;
   const float a = roughness * roughness;
   const float3 f0 = 0.04;
   const float3 H = normalize(V + L);
   const float NdotLraw = dot(s.N, L);
   const float NdotL = saturate(NdotLraw);
   const float NdotV = clamp(dot(s.N, V), 0.0009765625, 0.9990234375);
   const float NdotH = saturate(dot(s.N, H));
   const float HdotV = saturate(dot(H, V));

   const float3 F = rtF_Schlick(f0, HdotV);
   const float3 specular = rtD_GGX(NdotH, a) * rtV_SmithGGXCorrelated(NdotV, NdotL, a) * F;
   const float3 diffuse = (1.0 - F) * s.baseColor * s.ao * (RT_PI * 0.5);
   float3 light = (diffuse + specular) * (NdotL * shadow);

   const float3 profile = float3(1.0, 0.45, 0.25);
   const float3 w = profile * (0.15 + 0.35 * s.sss);
   const float3 wrapped = saturate((NdotLraw + w) / ((1.0 + w) * (1.0 + w)));
   light += diffuse * max(wrapped - NdotL, 0.0) * sqrt(saturate(shadow));

   const float3 Lt = normalize(L + s.N * 0.25);
   const float VdotLt = saturate(dot(V, -Lt));
   const float thin = s.sss * s.sss * 0.25;
   const float graze = saturate(1.0 - abs(NdotLraw + 0.3) / 0.6);
   light += s.baseColor * profile * (thin * pow(VdotLt, 6.0) * graze);
   return light * lightColor * brightness;
}

/// Ambient light, as the probe pass gives it with only the skylight:
/// irradiance toward the normal, and environment specular for metals.
float3 rtAmbientLight(RTSurface s, float3 V, float3 irradiance, float3 specular, float3 ambientScale)
{
   const float3 albedo = max(rtToLinear(s.baseColor), 0.04);
   const float3 f0 = lerp(0.04, albedo, s.metalness);
   const float3 diffuse = irradiance * lerp(s.baseColor, 0.04, s.metalness);
   const float3 spec = specular * f0 * s.metalness;
   return (diffuse + spec) * s.ao * ambientScale;
}
