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
//    albedoTex  its base colour, averaged over the samples that met something (.a their count)

#include "rtCommon.hlsl"

TextureCubeArray skySpecular : register(t2);
SamplerState materialSampler : register(s0);   // wrapping, linear
SamplerState cubeSampler : register(s2);       // clamped, linear

#define RT_SAMPLER materialSampler
#define RT_TRANSLUCENT_HITS
#include "rtScene.hlsl"

// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
RWTexture2D<float4> accumTex : register(u0);
RWTexture2D<float4> guideTex : register(u1);
RWTexture2D<float4> albedoTex : register(u2);

#define RT_LOCAL_SHADOW_ALL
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

// Water (WaterPlane, WaterBlock): not in the scene's structures, so met here
// as flat surfaces. Per body: its extent across the ground (min x, y, max x,
// y); its surface height, fog density and offset, reflectivity; its colour
// (linear) and whether it has a colour by depth; its Fresnel bias and power,
// and the depth the colour ramp spans.
// The scene's fog: density (0 none), its offset, 1 / atmosphere height; colour.
uniform float4 fogParams;
uniform float3 fogColor;
// God rays: sunlight the air scatters toward the camera, where the sun
// reaches it. Strength (0 off), eccentricity (forward scatter, -1..1),
// density (0: the fog's), the farthest they reach (m).
uniform float4 godRays;
uniform float foliage;          // light leaves and grass let through, of their diffuse
uniform int ptDebug;            // $RTPathTrace::debug: one part of the first hit's shading

#define PT_MAX_WATER 4
uniform int waterCount;
uniform float4 waterBox[PT_MAX_WATER];
uniform float4 waterSurf[PT_MAX_WATER];
uniform float4 waterColor[PT_MAX_WATER];
uniform float4 waterOptics[PT_MAX_WATER];
Texture2D waterGradient0 : register(t3);
Texture2D waterGradient1 : register(t4);
Texture2D waterGradient2 : register(t5);
Texture2D waterGradient3 : register(t6);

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
   RTTraceHit h;
   // Blended surfaces stop the ray; the bounce loop takes them by alpha.
   rtAcceptTranslucent = true;
   RT_TRACE_CLOSEST(RAY_FLAG_NONE, 0xFF, ray, h);
   rtAcceptTranslucent = false;
   hit = (RTHitInput)0;
   hitT = tMax;
   if (!h.hit)
      return false;
   hitT = h.t;
   hit.instanceIndex = h.instanceIndex;
   hit.geometryIndex = h.geometryIndex;
   hit.primitiveIndex = h.primitiveIndex;
   hit.barycentrics = h.barycentrics;
   hit.worldToObject = h.worldToObject;
   hit.position = origin + dir * hitT;
   hit.frontFace = h.frontFace;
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
   RTTraceHit h;
   // Blended surfaces shade by their alpha: a seed from the ray's start,
   // which differs every sample.
   rtTranslucentShadowSeed = (asuint(origin.x) * 73856093u ^ asuint(origin.y) * 19349663u ^
                              asuint(origin.z) * 83492791u ^ asuint(dir.x) * 2654435761u) | 1u;
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, rtTerrainMask(dir), ray, h);
   rtTranslucentShadowSeed = 0;
   return !h.hit;
}

// The light of the scene's surroundings along dir, as reflections see it:
// the skylight's cubemap, or the ambient colour without one.
float3 skyRadiance(float3 dir)
{
   if (skylightIdx < 0)
      return ambientColor;
   return skySpecular.SampleLevel(cubeSampler, float4(dir, skylightIdx), 0).rgb;
}

// Leaves and grass: cut-outs (and blended cards) are thin, and let light through.
bool isFoliage(RTSurface s)
{
   return (s.flags & (RT_MAT_ALPHA_TEST | RT_MAT_TRANSLUCENT)) != 0;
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
      else if (foliage > 0.0 && isFoliage(s) && dot(s.Ng, L) < 0.0)
      {
         // Sun behind a leaf: what comes through it, diffusely.
         const float shadow = sunShadows == 0 || visible(s.P - s.Ng * 0.02, L, PT_FAR) ? 1.0 : 0.0;
         light += foliage * s.baseColor * s.ao * (1.0 - s.metalness) * (RT_PI * 0.5) * sunColor *
                  (saturate(-dot(s.N, L)) * shadow);
      }
   }
   return light + rtLocalLights(s, V, isFoliage(s) ? foliage : 0.0);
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

// The nearest water surface along the ray before tMax: its distance and body,
// or -1.
int traceWater(float3 o, float3 d, float tMin, float tMax, out float tw)
{
   int found = -1;
   tw = tMax;
   if (abs(d.z) < 1e-6)
      return -1;
   for (int i = 0; i < waterCount; i++)
   {
      const float t = (waterSurf[i].x - o.z) / d.z;
      if (t <= tMin || t >= tw)
         continue;
      const float2 p = o.xy + d.xy * t;
      if (all(p >= waterBox[i].xy) && all(p <= waterBox[i].zw))
      {
         tw = t;
         found = i;
      }
   }
   return found;
}

// The body p is under, or -1.
int waterAround(float3 p)
{
   for (int i = 0; i < waterCount; i++)
      if (p.z < waterSurf[i].x && all(p.xy >= waterBox[i].xy) && all(p.xy <= waterBox[i].zw))
         return i;
   return -1;
}

// What a stretch of water dist long lets through, and the light it scatters
// toward the ray: its colour, lit by the sky and the sun overhead, thickening
// as the raster's water fog does.
float waterClear(int w, float dist)
{
   return exp(-waterSurf[w].y * max(dist - waterSurf[w].z, 0.0));
}

// The water's colour at a depth, as the raster's: the base colour times its
// ramp, lit by the sky and the sun overhead.
float3 waterGlow(int w, float depth)
{
   float3 c = waterColor[w].rgb;
   if (waterColor[w].w > 0.0)
   {
      const float2 uv = float2(saturate(depth / waterOptics[w].z), 0.5);
      float3 ramp;
      if (w == 0)
         ramp = waterGradient0.SampleLevel(cubeSampler, uv, 0).rgb;
      else if (w == 1)
         ramp = waterGradient1.SampleLevel(cubeSampler, uv, 0).rgb;
      else if (w == 2)
         ramp = waterGradient2.SampleLevel(cubeSampler, uv, 0).rgb;
      else
         ramp = waterGradient3.SampleLevel(cubeSampler, uv, 0).rgb;
      c *= ramp;
   }
   return c * (ambientColor + sunColor * saturate(sunDir.z) / RT_PI);
}

// What the scene's fog lets through from p to the eye, as the raster's fog
// pass (computeSceneFog): thinner with height.
float sceneFog(float3 eye, float3 p)
{
   if (fogParams.x <= 0.0)
      return 1.0;
   const float f = length(p - eye) - fogParams.y;
   const float h = 1.0 - p.z * fogParams.z;
   return saturate(exp(-fogParams.x * f * h));
}

// Henyey-Greenstein: how much light scattering at cos a from its path goes
// on, for eccentricity g (0 even, toward 1 forward).
float phaseHG(float cosa, float g)
{
   const float k = 1.0 + g * g - 2.0 * g * cosa;
   return (1.0 - g * g) / (4.0 * RT_PI * pow(max(k, 1e-4), 1.5));
}

// The sun's light the medium along a camera ray, from o for dist, scatters
// toward the camera: one point drawn along it, and a shadow ray from there
// to the sun. Averaged over the samples, shafts of light where the sun
// gets through and shadow where it doesn't. Under water, the water is the
// medium (its fog density, scattering more evenly).
float3 godRayLight(float3 o, float3 d, float dist, int water, uint pix, uint smp)
{
   if (godRays.x <= 0.0 || dot(sunColor, sunColor) <= 0.0)
      return 0;
   const float reach = min(dist, godRays.w);
   if (reach <= 0.0)
      return 0;
   const float t = reach * rnd(pix, smp, 8000);
   const float3 p = o + d * t;
   float sigma, clear, g;
   if (water >= 0)
   {
      sigma = waterSurf[water].y;
      clear = waterClear(water, t);
      g = 0.5;
      // Sunlight reaching p through the water above it.
      if (p.z < waterSurf[water].x)
         clear *= waterClear(water, (waterSurf[water].x - p.z) / max(sunDir.z, 0.05));
   }
   else
   {
      const float density = godRays.z > 0.0 ? godRays.z : fogParams.x;
      sigma = density * max(1.0 - p.z * fogParams.z, 0.0);
      clear = sceneFog(o, p);
      g = godRays.y;
   }
   if (sigma <= 0.0 || clear <= 0.0)
      return 0;
   if (sunShadows != 0 && !visible(p, sunDir, PT_FAR))
      return 0;
   return sunColor * (godRays.x * phaseHG(dot(d, sunDir), g) * sigma * clear * reach);
}

// Over the raster's sky: its colour already holds the air's light, lit
// everywhere. Where air along the view is in shadow, the sun's part of
// what it scatters is missing; this is how much of the sky to dim (one
// sample along the ray: on average, the share in shadow). The fog model
// gives the near air's share of the sky, 1 - exp(-density x reach), and
// the phase function the sun's share of that air's light against the
// skylight's.
float godRaySkyShade(float3 o, float3 d, uint pix, uint smp)
{
   if (godRays.x <= 0.0 || dot(sunColor, sunColor) <= 0.0 || sunShadows == 0 || godRays.w <= 0.0)
      return 0;
   const float t = godRays.w * rnd(pix, smp, 8000);
   const float3 p = o + d * t;
   const float density = godRays.z > 0.0 ? godRays.z : fogParams.x;
   const float sigma = density * max(1.0 - p.z * fogParams.z, 0.0);
   if (sigma <= 0.0 || visible(p, sunDir, PT_FAR))
      return 0;
   const float airShare = 1.0 - exp(-sigma * godRays.w);
   const float sun = luminance(sunColor) * phaseHG(dot(d, sunDir), godRays.y);
   const float sky = luminance(ambientColor) / (4.0 * RT_PI);
   return saturate(godRays.x * airShare * sun / max(sun + sky, 1e-6));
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
   // The base colour the first hits meet, averaged like the light: the
   // filter divides the average light by it and multiplies it back, so one
   // sample's (a grass blade's, over ground) would leave its pixel off by
   // their ratio, and the blur spreads that into blotches.
   float3 albedoSum = 0;
   float albedoHits = 0;
   // So are the normal and distance the filter's edges follow: one sample's
   // would match none of its neighbours where thin things (grass) cross.
   float4 guideSum = 0;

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
      float fogClear = 1.0;            // what the fog lets through to the camera
      float3 scatter = 0;              // god rays: light the air scatters toward it
      int inWater = waterAround(o);   // the body the ray travels through, or -1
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
         // Translucent things (glass, blended foliage): their alpha, the
         // material's and its diffuse texture's .w at the hit's uv, is the
         // chance the ray stops there; otherwise it goes on through. Over
         // many samples a surface shows at its opacity, on every bounce.
         for (uint skip = 0; found && skip < 8; skip++)
         {
            s = rtGetSurface(hit);
            if ((s.flags & RT_MAT_TRANSLUCENT) == 0 || rnd(pix, smp, 4096 + bounce * 8 + skip) < s.alpha)
               break;
            const float travelled = hitT;
            found = traceClosest(hit.position + d * 0.001, d, 0.0, PT_FAR, hit.coneWidth, spread, hit, hitT);
            hitT += travelled + 0.001;
         }

         // Water on the way: its surface, met before what the ray hit.
         float tw;
         const int water = traceWater(o, d, tMin, found ? hitT : PT_FAR, tw);
         // The camera ray's own stretch: light scattered toward the camera on it.
         if (bounce == 0)
            scatter = w * godRayLight(o, d, water >= 0 ? tw : (found ? hitT : PT_FAR), inWater, pix, smp);
         // Under water, the stretch travelled dims the light behind it and
         // adds the water's own colour.
         if (inWater >= 0)
         {
            const float seg = water >= 0 ? tw : (found ? hitT : PT_FAR);
            const float clear = waterClear(inWater, seg);
            rad += thr * (1.0 - clear) * clampLight(waterGlow(inWater, seg), bounce);
            thr *= clear;
            if (!found && water < 0)
               break;                                    // into the deep
         }
         if (water >= 0)
         {
            // A mirror-smooth surface, a little rippled: the sun's glint, then
            // reflect or refract by Fresnel (Schlick, water's 0.02), scaled by
            // the body's reflectivity.
            RTSurface ws = (RTSurface)0;
            ws.P = o + d * tw;
            ws.Ng = float3(0, 0, d.z < 0.0 ? 1.0 : -1.0);
            ws.N = ws.Ng;
            ws.roughness = 0.08;
            ws.ao = 1.0;
            ws.valid = true;
            const float3 V = -d;
            if (bounce == 0)
               fogClear = sceneFog(o, ws.P);
            if (bounce == 0 && k == 0)
            {
               guide = float4(ws.N, tw);
               guideAlbedo = waterColor[water].rgb;
            }
            if (bounce == 0)
            {
               albedoSum += waterColor[water].rgb;
               albedoHits += 1.0;
               guideSum += float4(ws.N, tw);
            }
            if (d.z < 0.0)
               rad += thr * clampLight(directLight(ws, V, pix, smp, dim + 8), bounce);
            if (bounce == maxBounces)
               break;
            // Ripples: the normal tipped a little by a GGX half-vector.
            float3 t, b;
            basis(ws.N, t, b);
            const float a = 0.12;
            const float u1 = rnd(pix, smp, dim + 1), u2 = rnd(pix, smp, dim + 2);
            const float ct = sqrt((1.0 - u1) / (1.0 + (a * a - 1.0) * u1));
            const float st = sqrt(max(1.0 - ct * ct, 0.0));
            const float phi = 2.0 * RT_PI * u2;
            const float3 H = normalize(t * (st * cos(phi)) + b * (st * sin(phi)) + ws.N * ct);
            const float cosI = saturate(dot(V, H));
            const float eta = d.z < 0.0 ? 1.0 / 1.33 : 1.33;
            const float3 R = refract(d, H, eta);
            const bool total = dot(R, R) < 1e-6;
            // The raster's Fresnel: its bias and power, times reflectivity.
            const float F = total ? 1.0 : saturate((waterOptics[water].x + (1.0 - waterOptics[water].x) *
                                                    pow(1.0 - cosI, waterOptics[water].y)) * waterSurf[water].w);
            float3 next;
            if (rnd(pix, smp, dim) < F)
            {
               next = reflect(d, H);
               if (next.z * ws.Ng.z <= 0.0)
                  next = reflect(d, ws.N);
               nglos++;
            }
            else
            {
               next = normalize(R);
               if (next.z * ws.Ng.z >= 0.0)
                  next = normalize(refract(d, ws.N, eta));
               // Through the surface: into the water, or out of it.
               inWater = d.z < 0.0 ? water : -1;
            }
            if (nglos > (uint)tracing.z)
               break;
            coneStart = 0.0;
            spread = 0.5 * spread + a;
            o = ws.P + ws.Ng * (next.z * ws.Ng.z > 0.0 ? 0.002 : -0.002);
            d = next;
            tMin = 0.0;
            continue;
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
         if (bounce == 0)
            fogClear = sceneFog(o, s.P);
         if (bounce == 0 && k == 0)
         {
            guide = float4(s.N, hitT);
            guideAlbedo = s.baseColor;
         }
         if (bounce == 0)
         {
            albedoSum += s.baseColor;
            albedoHits += 1.0;
            guideSum += float4(s.N, hitT);
         }

         if (bounce == 0 && ptDebug > 0)
         {
            // One part of the shading alone, unfogged, no bounces.
            RTSurface g = s;
            g.baseColor = 0.5;
            g.metalness = 0.0;
            g.ao = 1.0;
            const float3 local = rtLocalLights(g, V);
            if (ptDebug == 1)
               rad = directLight(g, V, pix, smp, dim + 8) - local;
            else if (ptDebug == 2)
            {
               const float sh = dot(s.Ng, sunDir) > 0.0 && (sunShadows == 0 || visible(s.P + s.Ng * 0.02, sunDir, PT_FAR)) ? 1.0 : 0.0;
               rad = sh;
            }
            else if (ptDebug == 3)
               rad = local;
            else if (ptDebug == 4)
               rad = rtToLinear(s.baseColor);
            else if (ptDebug == 5)
               rad = rtToLinear(s.N * 0.5 + 0.5);
            else
               rad = s.ao;
            fogClear = 1.0;
            scatter = 0;
            break;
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
         // Leaves: part of the diffuse lobe goes through, to the other side.
         const float pThrough = foliage > 0.0 && isFoliage(s) ? 0.5 : 0.0;
         const bool through = !spec && rnd(pix, smp, dim + 4) < pThrough;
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
            L = t * (st * cos(phi)) + b * (st * sin(phi)) + s.N * (through ? -ct : ct);
         }
         if (through)
         {
            const float cosT = -dot(s.N, L);
            if (cosT <= 0.0 || dot(s.Ng, L) >= 0.0)
               break;
            const float pdfT = (1.0 - pSpec) * pThrough * cosT / RT_PI;
            thr *= foliage * s.baseColor * s.ao * (1.0 - s.metalness) / RT_PI * (cosT / pdfT);
            ndiff++;
            if (ndiff > (uint)tracing.y)
               break;
            if (bounce >= 2)
            {
               const float q = clamp(max(thr.x, max(thr.y, thr.z)), 0.05, 0.95);
               if (rnd(pix, smp, dim + 3) > q)
                  break;
               thr /= q;
            }
            coneStart = hit.coneWidth;
            spread = 0.5;
            o = s.P - s.Ng * (0.002 + hitT * 1e-4);
            d = normalize(L);
            tMin = 0.0;
            continue;
         }
         const float NdotL = dot(s.N, L);
         if (NdotL <= 0.0 || dot(s.Ng, L) <= 0.0)
            break;
         const float3 H = normalize(V + L);
         const float NdotV = clamp(dot(s.N, V), 1e-3, 1.0);
         const float NdotH = saturate(dot(s.N, H));
         const float HdotV = saturate(dot(H, V));
         const float pdf = (1.0 - pSpec) * (1.0 - pThrough) * NdotL / RT_PI + pSpec * pdfGGX(NdotH, HdotV, a);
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
      {
         // The raster's sky shows there, dimmed where the air on the way
         // is in shadow (coverage, no colour).
         // (A miss ends the loop at the camera ray: o and d are still it.)
         if (inWater < 0)
            weightSum += godRaySkyShade(o, d, pix, smp);
         continue;
      }
      rad = lerp(fogColor * w, rad, fogClear) + scatter;
      sum += rad;
      weightSum += 1.0;
   }

   // The average over all samples (those that met nothing add only what the
   // air scattered, over the raster's sky), so premultiplied by how many met
   // something, which .a counts: the resolve's alpha.
   const float4 prev = samplesDone > 0 ? accumTex[tp] : float4(0, 0, 0, 0);
   const float n = prev.a + weightSum;
   accumTex[tp] = float4((prev.rgb * (float)samplesDone + sum) / (float)max(samplesDone + samplesNow, 1), n);
   // .a counts the hits averaged; the guide's average shares it (its
   // normal renormalised), distance -1 where none has met anything yet.
   const float4 prevAlbedo = samplesDone > 0 ? albedoTex[tp] : float4(0, 0, 0, 0);
   const float hits = prevAlbedo.a + albedoHits;
   if (hits > 0.0)
   {
      const float4 prevGuide = prevAlbedo.a > 0.0 ? guideTex[tp] : float4(0, 0, 0, 0);
      const float4 g = (prevGuide * prevAlbedo.a + guideSum) / hits;
      guideTex[tp] = float4(normalize(g.xyz + float3(0, 0, 1e-6)), g.w);
   }
   else
      guideTex[tp] = guide;
   albedoTex[tp] = hits > 0.0 ? float4((prevAlbedo.rgb * prevAlbedo.a + albedoSum) / hits, hits)
                              : float4(guideAlbedo, 0.0);
}
