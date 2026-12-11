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

// The path traced view (RTPathTrace): every pixel of the view traced through
// the ray tracing scene, the samples averaged while nothing changes.
//
// Each bounce is lit by the sun (a small disc, so its shadows soften with
// distance) and the point and spot lights nearest the camera, each with a
// shadow ray, as the deferred light shaders light it; the next direction is
// drawn from the diffuse or the GGX lobe. Rays that leave the scene see the
// skylight's cubemap. Light found after the first bounce is clamped (no fireflies). Bounces
// stop at the limits or by Russian roulette after the third.
//
// The camera and its lens: perspective, through the view's own projection;
// fisheye (stereographic, equidistant, equisolid angle or orthographic
// mapping), spherical (all round), orthographic. A thin lens for depth of
// field, its aperture round or bladed, anamorphic, clipped toward the view's
// edges (cat's eye), its edge bright or soft; motion blur by shutter angle,
// the camera between last frame's place and this one's.
//
// Outputs, per pixel of the view:
//    accumTex   the average so far (rgb), and how many samples it holds (a)
//    guideTex   what the first camera ray met, for the denoiser: the normal
//               and the distance, w -1 for the sky
//    albedoTex  its base colour

#include "rtCommon.hlsl"

TextureCubeArray skySpecular : register(t2);
SamplerState materialSampler : register(s0);   // wrapping, linear
SamplerState cubeSampler : register(s2);       // clamped, linear

#define RT_SAMPLER materialSampler
#include "rtScene.hlsl"

RaytracingAccelerationStructure rtScene : register(t0, space1);
RWTexture2D<float4> accumTex : register(u0);
RWTexture2D<float4> guideTex : register(u1);
RWTexture2D<float4> albedoTex : register(u2);

#include "rtLocalLights.hlsl"

uniform float3 sunDir;          // toward the sun
uniform float3 sunColor;        // colour times brightness; 0 without a sun
uniform int sunShadows;
uniform float sunRadius;        // radians
uniform float3 ambientColor;
uniform int skylightIdx;        // -1 without a skylight
uniform float pixelSpread;      // radians a pixel covers

uniform int samplesDone;        // in the average already
uniform int samplesNow;         // to add this frame

// The camera now and a frame ago (motion blur): eye, forward, right, up.
uniform float3 camEye;
uniform float3 camFwd;
uniform float3 camRight;
uniform float3 camUp;
uniform float3 camEye0;
uniform float3 camFwd0;
uniform float3 camRight0;
uniform float3 camUp0;
uniform float4 lens;      // tan of half the vertical field of view, aspect, aperture radius (m), focus (m; 0 auto)
uniform float4 bokeh;     // blades (under 3: round), their turn (radians), anamorphic squeeze, cat's eye
uniform float4 proj;      // projection (0 the view's own, 1 fisheye, 2 spherical, 3 orthographic, 4 perspective
                          // by lens.x), fisheye mapping, fisheye field of view (radians), orthographic width (m)
uniform float4 shutter;   // opens, closes (0 last frame's camera, 1 this one's), bokeh edge weight, -
uniform float4 tracing;   // bounces in all, diffuse, glossy; the clamp (0 none)

#define PT_VIEW 0
#define PT_FISHEYE 1
#define PT_SPHERICAL 2
#define PT_ORTHOGRAPHIC 3
#define PT_PERSPECTIVE 4

static const float PT_FAR = 1.0e5;

// A random number in [0, 1) for a pixel, a sample and a dimension: a hash, so
// any dimension in any order.
float rnd(uint pix, uint s, uint d)
{
   return (pcgHash(pix * 9781u + pcgHash(s * 6271u + pcgHash(d + 0x9E37u))) >> 8) * (1.0 / 16777216.0);
}

// A point on the aperture (radius 1): a disc (blades under 3) or a polygon of
// that many blades, turned.
float2 aperture(float u1, float u2, float u3, float blades, float turn)
{
   if (blades < 3.0)
   {
      // Shirley's concentric map: even spacing, no clumping.
      const float a = 2.0 * u1 - 1.0, b = 2.0 * u2 - 1.0;
      if (a == 0.0 && b == 0.0)
         return 0;
      float r, phi;
      if (abs(a) > abs(b))
      {
         r = a;
         phi = (RT_PI / 4.0) * (b / a);
      }
      else
      {
         r = b;
         phi = RT_PI / 2.0 - (RT_PI / 4.0) * (a / b);
      }
      return r * float2(cos(phi), sin(phi));
   }
   // One of the polygon's triangles, then a point in it.
   const float k = floor(u3 * blades);
   const float a0 = turn + k * 2.0 * RT_PI / blades, a1 = a0 + 2.0 * RT_PI / blades;
   const float su = sqrt(u1);
   return float2(cos(a0), sin(a0)) * (su * (1.0 - u2)) + float2(cos(a1), sin(a1)) * (su * u2);
}

// The way the camera looks through the view at (sx, sy) (-1..1 across, y
// up) by its projection, no lens; w 0 outside a fisheye's circle.
float4 viewDir(float3 fwd, float3 rgt, float3 upv, float sx, float sy)
{
   float ok = 1.0;
   float3 d;
   if (proj.x == PT_FISHEYE)
   {
      const float rx = sx * lens.y, ry = sy;
      const float r = sqrt(rx * rx + ry * ry);
      const float halfFov = proj.z * 0.5;
      if (r > 1.0)
         ok = 0.0;
      float th;
      if (proj.y == 0)
         th = 2.0 * atan(r * tan(min(halfFov, 3.1) * 0.5));          // stereographic
      else if (proj.y == 1)
         th = r * halfFov;                                             // equidistant
      else if (proj.y == 2)
         th = 2.0 * asin(clamp(r * sin(halfFov * 0.5), -1.0, 1.0));   // equisolid angle
      else
         th = asin(clamp(r * sin(min(halfFov, RT_PI / 2.0)), -1.0, 1.0));   // orthographic
      const float phi = atan2(ry, rx);
      d = fwd * cos(th) + (rgt * cos(phi) + upv * sin(phi)) * sin(th);
   }
   else if (proj.x == PT_SPHERICAL)
   {
      const float lon = sx * RT_PI, lat = sy * RT_PI / 2.0;
      d = fwd * (cos(lat) * cos(lon)) + rgt * (cos(lat) * sin(lon)) + upv * sin(lat);
   }
   else if (proj.x == PT_ORTHOGRAPHIC)
      d = fwd;
   else
      d = normalize(fwd + rgt * (sx * lens.x * lens.y) + upv * (sy * lens.x));
   return float4(d, ok);
}

bool traceClosest(float3 origin, float3 dir, float tMin, float tMax, float coneStart, float spread,
                  out RTHitInput hit, out float hitT)
{
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = dir;
   ray.TMin = tMin;
   ray.TMax = tMax;
   RayQuery<RAY_FLAG_NONE> query;
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, 0xFF, ray);
   RT_RESOLVE_ALPHA_TEST(query);
   hit = (RTHitInput)0;
   hitT = tMax;
   if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      return false;
   hitT = query.CommittedRayT();
   hit.instanceIndex = query.CommittedInstanceIndex();
   hit.geometryIndex = query.CommittedGeometryIndex();
   hit.primitiveIndex = query.CommittedPrimitiveIndex();
   hit.barycentrics = query.CommittedTriangleBarycentrics();
   hit.worldToObject = query.CommittedWorldToObject3x4();
   hit.position = origin + dir * hitT;
   hit.frontFace = query.CommittedTriangleFrontFace();
   hit.coneWidth = coneStart + hitT * spread;
   return true;
}

bool visible(float3 origin, float3 dir, float dist)
{
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = dir;
   ray.TMin = 0.0;
   ray.TMax = dist;
   RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, rtTerrainMask(dir), ray);
   RT_RESOLVE_ALPHA_TEST(query);
   return query.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

// The light of the scene's surroundings along dir, as reflections see it:
// the skylight's cubemap, or the ambient colour without one.
float3 skyRadiance(float3 dir)
{
   if (skylightIdx < 0)
      return ambientColor;
   return skySpecular.SampleLevel(cubeSampler, float4(dir, skylightIdx), 0).rgb;
}

// The light reaching s from the sun and the local lights, leaving toward V.
float3 directLight(RTSurface s, float3 V, uint pix, uint smp, uint dim)
{
   float3 light = 0;
   if (dot(sunColor, sunColor) > 0.0)
   {
      // A direction in the sun's small disc.
      float3 t, b;
      basis(sunDir, t, b);
      const float u1 = rnd(pix, smp, dim), u2 = rnd(pix, smp, dim + 1);
      const float ct = 1.0 - u1 * (1.0 - cos(sunRadius));
      const float st = sqrt(max(1.0 - ct * ct, 0.0));
      const float phi = 2.0 * RT_PI * u2;
      const float3 L = normalize(sunDir * ct + t * (st * cos(phi)) + b * (st * sin(phi)));
      if (dot(s.N, L) > 0.0 && dot(s.Ng, L) > 0.0)
      {
         const float shadow = sunShadows == 0 || visible(s.P + s.Ng * 0.02, L, PT_FAR) ? 1.0 : 0.0;
         light += rtDirectLight(s, V, L, sunColor, 1.0, shadow);
      }
   }
   return light + rtLocalLights(s, V);
}

float luminance(float3 c)
{
   return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 clampLight(float3 c, uint bounce)
{
   if (bounce == 0 || tracing.w <= 0.0)
      return c;
   const float l = luminance(c);
   return l > tracing.w ? c * (tracing.w / l) : c;
}

// GGX, as rtScene.hlsl's direct light uses it.
float pdfGGX(float NdotH, float HdotV, float a)
{
   return rtD_GGX(NdotH, a) * NdotH / (4.0 * max(HdotV, 1e-4));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);
   const uint pix = id.y * (uint)viewport.z + id.x;
   const bool lensView = proj.x != PT_VIEW;

   float3 sum = 0;
   float weightSum = 0;
   float4 guide = float4(0, 0, 0, -1);
   float3 guideAlbedo = 1;

   for (int k = 0; k < samplesNow; k++)
   {
      const uint smp = (uint)(samplesDone + k);

      // The moment in the shutter, then the camera at that moment, its basis
      // made square again.
      const float tm = lerp(shutter.x, shutter.y, rnd(pix, smp, 2));
      const float3 eye = lerp(camEye0, camEye, tm);
      const float3 fwd = normalize(lerp(camFwd0, camFwd, tm));
      float3 rgt = normalize(lerp(camRight0, camRight, tm));
      const float3 upv = normalize(cross(rgt, fwd));
      rgt = normalize(cross(fwd, upv));

      // Where in the pixel (anti-aliasing), -1..1 across the view, y up.
      const float sx = ((id.x + rnd(pix, smp, 0)) / viewport.z) * 2.0 - 1.0;
      const float sy = 1.0 - ((id.y + rnd(pix, smp, 1)) / viewport.w) * 2.0;

      float3 o = eye;
      float3 d;
      float w = 1.0;
      float tMin = 0.0;
      if (proj.x == PT_VIEW)
      {
         // The view's own projection (it may be off centre), turned with the
         // camera.
         float4 viewPos = mul(screenToCamera, float4(sx, sy, 0.5, 1.0));
         viewPos.xyz /= viewPos.w;
         const float3 c = normalize(viewPos.xyz);
         d = normalize(rgt * c.x + fwd * c.y + upv * c.z);
         tMin = nearFar.x / max(c.y, 1e-4);
      }
      else
      {
         const float4 vd = viewDir(fwd, rgt, upv, sx, sy);
         d = vd.xyz;
         if (vd.w == 0.0)
            w = 0.0;                                     // outside the fisheye's circle: black
      }
      if (proj.x == PT_ORTHOGRAPHIC)
         o = eye + rgt * (sx * proj.w * 0.5) + upv * (sy * proj.w * 0.5 / lens.y);
      else if ((proj.x == PT_VIEW || proj.x == PT_PERSPECTIVE) && lens.z > 0.0)
      {
         // A thin lens: start on the aperture, meet at the focus.
         float focus = lens.w;
         if (focus <= 0.0)
         {
            // Autofocus, on what the middle of the view sees.
            RTHitInput fh;
            float ft;
            focus = traceClosest(eye, fwd, 0.0, PT_FAR, 0.0, 0.0, fh, ft) ? ft : 1000.0;
         }
         const float3 fp = eye + d * (focus / max(dot(d, fwd), 1e-4));
         const float2 centre = float2(-sx, -sy) * bokeh.w;   // cat's eye: the barrel's opening slides with the view
         float2 lp = 0;
         for (uint tries = 0; tries < 4; tries++)
         {
            lp = aperture(rnd(pix, smp, 3 + tries * 3), rnd(pix, smp, 4 + tries * 3), rnd(pix, smp, 5 + tries * 3),
                          bokeh.x, bokeh.y);
            if (length(lp - centre) <= 1.0)
               break;
         }
         if (length(lp - centre) > 1.0)
            w = 0.0;                                     // clipped by the barrel: vignetting
         w *= 1.0 + shutter.z * (2.0 * dot(lp, lp) - 1.0);  // the edge weight (averages to 1 over the disc)
         o = eye + rgt * (lp.x * lens.z / bokeh.z) + upv * (lp.y * lens.z);
         d = normalize(fp - o);
      }

      float3 thr = w;
      float3 rad = 0;
      uint ndiff = 0, nglos = 0;
      float coneStart = 0.0, spread = pixelSpread;
      bool primaryMiss = false;
      const uint maxBounces = (uint)tracing.x;
      for (uint bounce = 0; bounce <= maxBounces; bounce++)
      {
         if (max(thr.x, max(thr.y, thr.z)) <= 0.0)
            break;
         const uint dim = 32 + bounce * 16;
         RTHitInput hit;
         float hitT;
         bool found = traceClosest(o, d, tMin, PT_FAR, coneStart, spread, hit, hitT);
         RTSurface s = (RTSurface)0;
         // Translucent things (glass, water drawn by the raster view): through.
         for (uint skip = 0; found && skip < 8; skip++)
         {
            s = rtGetSurface(hit);
            if ((s.flags & RT_MAT_TRANSLUCENT) == 0)
               break;
            found = traceClosest(hit.position + d * 0.001, d, 0.0, PT_FAR, hit.coneWidth, spread, hit, hitT);
         }
         if (!found)
         {
            if (bounce == 0)
            {
               primaryMiss = true;
               if (lensView)
                  rad += thr * skyRadiance(d);
            }
            else
               rad += thr * clampLight(skyRadiance(d), bounce);
            break;
         }

         // Both sides (open meshes, planes from below).
         if (dot(s.Ng, d) > 0.0)
         {
            s.Ng = -s.Ng;
            s.N = -s.N;
         }
         if (dot(s.N, d) > 0.0)
            s.N = normalize(s.N - d * (dot(s.N, d) + 1e-3));
         const float3 V = -d;
         if (bounce == 0 && k == 0)
         {
            guide = float4(s.N, hitT);
            guideAlbedo = s.baseColor;
         }

         rad += thr * clampLight(s.emission + directLight(s, V, pix, smp, dim + 8), bounce);
         if (bounce == maxBounces)
            break;

         // The next direction: the specular lobe (GGX, its half-vector) or the
         // diffuse (cosine).
         const float roughness = s.roughness * 0.92 + 0.04;
         const float a = roughness * roughness;
         const float3 albedo = max(rtToLinear(s.baseColor), 0.04);
         const float3 f0 = lerp(0.04, albedo, s.metalness);
         const float pSpec = clamp(lerp(0.15, 0.9, s.metalness) + (1.0 - roughness) * 0.3, 0.1, 0.95);
         float3 t, b;
         basis(s.N, t, b);
         const float u1 = rnd(pix, smp, dim + 1), u2 = rnd(pix, smp, dim + 2);
         const float phi = 2.0 * RT_PI * u2;
         float3 L;
         const bool spec = rnd(pix, smp, dim) < pSpec;
         if (spec)
         {
            const float ct = sqrt((1.0 - u1) / (1.0 + (a * a - 1.0) * u1));
            const float st = sqrt(max(1.0 - ct * ct, 0.0));
            const float3 H = t * (st * cos(phi)) + b * (st * sin(phi)) + s.N * ct;
            L = reflect(d, H);
         }
         else
         {
            const float st = sqrt(u1), ct = sqrt(max(1.0 - u1, 0.0));
            L = t * (st * cos(phi)) + b * (st * sin(phi)) + s.N * ct;
         }
         const float NdotL = dot(s.N, L);
         if (NdotL <= 0.0 || dot(s.Ng, L) <= 0.0)
            break;
         const float3 H = normalize(V + L);
         const float NdotV = clamp(dot(s.N, V), 1e-3, 1.0);
         const float NdotH = saturate(dot(s.N, H));
         const float HdotV = saturate(dot(H, V));
         const float pdf = (1.0 - pSpec) * NdotL / RT_PI + pSpec * pdfGGX(NdotH, HdotV, a);
         if (pdf <= 1e-6)
            break;
         // The surface's reflectance: Lambert (the raster's diffuse colour,
         // its ambient occlusion) and GGX.
         const float3 F = rtF_Schlick(f0, HdotV);
         const float3 f = s.baseColor * s.ao * (1.0 - s.metalness) * (1.0 - F) / RT_PI +
                          F * (rtD_GGX(NdotH, a) * rtV_SmithGGXCorrelated(NdotV, NdotL, a));
         thr *= f * (NdotL / pdf);
         if (spec)
            nglos++;
         else
            ndiff++;
         if (ndiff > (uint)tracing.y || nglos > (uint)tracing.z)
            break;
         if (bounce >= 2)
         {
            // Russian roulette: dim paths end early, the rest weigh more.
            const float q = clamp(max(thr.x, max(thr.y, thr.z)), 0.05, 0.95);
            if (rnd(pix, smp, dim + 3) > q)
               break;
            thr /= q;
         }
         // The cone widens with the lobe: texture detail fades on blurry
         // bounces as it would in the raster's mips.
         coneStart = hit.coneWidth;
         spread = spec ? spread + a : 0.5;
         o = s.P + s.Ng * (0.002 + hitT * 1e-4);
         d = normalize(L);
         tMin = 0.0;
      }
      if (any(isnan(rad)) || any(isinf(rad)))
         rad = 0;                                        // a NaN would never wash out
      if (primaryMiss && !lensView)
         continue;                                       // the raster's sky shows there
      sum += rad;
      weightSum += 1.0;
   }

   // The average, weighted by how many samples met something; the raster
   // view's sky shows where none did (alpha 0 in the resolve).
   const float4 prev = samplesDone > 0 ? accumTex[tp] : float4(0, 0, 0, 0);
   const float n = prev.a + weightSum;
   accumTex[tp] = float4(n > 0.0 ? (prev.rgb * prev.a + sum) / n : 0.0, n);
   if (samplesDone == 0)
   {
      guideTex[tp] = guide;
      albedoTex[tp] = float4(guideAlbedo, 1.0);
   }
}
