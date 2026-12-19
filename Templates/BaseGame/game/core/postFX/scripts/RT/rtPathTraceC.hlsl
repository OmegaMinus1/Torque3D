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
#define RT_SHARED_QUERIES
// Hair hits keep their azimuthal roughness in metalness (rtHair.hlsl).
#define RT_HAIR_BSDF
#include "rtScene.hlsl"

// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
RWTexture2D<float4> accumTex : register(u0);
RWTexture2D<float4> guideTex : register(u1);
RWTexture2D<float4> albedoTex : register(u2);
RWTexture2D<float4> countTex : register(u3);  // each pixel's samples in its average (reprojection keeps some), and the raster's linear depth there (-1 sky)
Texture2D deferredTex : register(t15);        // the raster's G-buffer, for that depth
uniform float4 fullViewport;                   // the view's rect at full size
uniform int rasterScale;                       // traced pixels to the view's (1, 2 or 4)

#define RT_LOCAL_SHADOW_ALL
#include "rtLocalLights.hlsl"
#include "rtHair.hlsl"

uniform float3 sunDir;          // toward the sun
uniform float3 sunColor;        // colour times brightness; 0 without a sun
uniform int sunShadows;
uniform float sunRadius;        // radians
uniform float3 ambientColor;
uniform int skylightIdx;        // -1 without a skylight
uniform float pixelSpread;      // radians a pixel covers

uniform int samplesDone;        // in the average already
uniform int samplesNow;         // to add this frame
uniform int rotateScale;        // over 1: one pixel of each block this size a frame (threads run over the blocks)
uniform int rotateFrame;        // frames traced so far, with rotateScale
uniform int sampleBase;         // this frame's first sample index (frames since the average started)
uniform int waterHistory;       // the water moved on this frame: the most samples a pixel on it keeps (0: no cap)
uniform int waterOnly;          // past maxSamples, traced on for the water: only its pixels change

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
uniform float4 waterFFT[PT_MAX_WATER];     // an FFT ocean's cascade sizes, metres (x 0: none); its ripple texture holds their slopes side by side
uniform float4 waterRiver[PT_MAX_WATER];   // a river's first slice and count (0: flat), its lowest and highest z
#define PT_MAX_RIVER_SLICES 128
uniform float4 riverLeft[PT_MAX_RIVER_SLICES];   // its slices' left edges, w the depth
uniform float4 riverRight[PT_MAX_RIVER_SLICES];
Texture2D waterGradient0 : register(t3);
Texture2D waterGradient1 : register(t4);
Texture2D waterGradient2 : register(t5);
Texture2D waterGradient3 : register(t6);
// Each body's ripple normal map (waterOptics.w its overall strength, 0 none),
// its three layers' rotation and (texture scale, strength).
Texture2D waterRipple0 : register(t7);
Texture2D waterRipple1 : register(t8);
Texture2D waterRipple2 : register(t9);
Texture2D waterRipple3 : register(t10);
uniform float4 rippleMat[PT_MAX_WATER * 3];
uniform float4 rippleScale[PT_MAX_WATER * 3];
// How far each ripple layer has scrolled (xy, in its texture's repeats), as the raster's water moves it.
uniform float4 rippleShift[PT_MAX_WATER * 3];
// Each body's foam map (foamParams.x 0: none), its two layers' texture scales,
// and (opacity, max depth, ambient lerp, ripple influence).
Texture2D waterFoam0 : register(t11);
Texture2D waterFoam1 : register(t12);
Texture2D waterFoam2 : register(t13);
Texture2D waterFoam3 : register(t14);
uniform float4 foamScale[PT_MAX_WATER];
uniform float4 foamParams[PT_MAX_WATER];
uniform float4 waterSpec[PT_MAX_WATER];
uniform float waterClock;                  // the water's time, seconds (its waves and foam move by it)    // the sun's glint: colour, power (specularColor, specularPower)
// How far the two foam layers have scrolled (xy, zw), as the raster's water moves them.
uniform float4 foamShift[PT_MAX_WATER];

#define PT_VIEW 0
#define PT_FISHEYE 1
#define PT_SPHERICAL 2
#define PT_ORTHOGRAPHIC 3
#define PT_PERSPECTIVE 4

static const float PT_FAR = 1.0e5;

// A random number in [0, 1) for a pixel, a sample and a dimension: a hash, so
// any dimension in any order.
// The GI volume (RTGI), last frame's: past cacheBounce, a path's diffuse
// light comes from its probes and only the glossy lobe goes on.
#define GI_SAMPLE_VOLUME
#define GI_IRRADIANCE_REGISTER t0
#define GI_DISTANCE_REGISTER t1
#define GI_OFFSETS_REGISTER u4     // the trace's texture stages are all taken
#define GI_OFFSETS_STORAGE
#define GI_SAMPLER_REGISTER s3
#include "rtGIVolume.hlsl"
uniform int giEnabled;
uniform int cacheBounce;   // $RTPathTrace::cacheBounce: 0 off
// The radiance cache ($RTPathTrace::cache "hash", rtHashCache.hlsl): past
// the first hit, a path whose cone has grown cacheFootprint cells wide
// takes its diffuse light from the cell, once that holds cacheMinSamples.
uniform int ptCache;
uniform float cacheFootprint;
uniform int cacheMinSamples;

uniform int ptSampler;   // $RTPathTrace::sampler: 0 hashed, 1 Sobol (Owen scrambled)

// Sobol's first four dimensions' direction numbers (Joe and Kuo's).
static const uint ptSobolDirections[128] = {
   0x80000000u, 0x40000000u, 0x20000000u, 0x10000000u, 0x08000000u, 0x04000000u, 0x02000000u, 0x01000000u, 0x00800000u, 0x00400000u, 0x00200000u, 0x00100000u, 0x00080000u, 0x00040000u, 0x00020000u, 0x00010000u, 0x00008000u, 0x00004000u, 0x00002000u, 0x00001000u, 0x00000800u, 0x00000400u, 0x00000200u, 0x00000100u, 0x00000080u, 0x00000040u, 0x00000020u, 0x00000010u, 0x00000008u, 0x00000004u, 0x00000002u, 0x00000001u,
   0x80000000u, 0xC0000000u, 0xA0000000u, 0xF0000000u, 0x88000000u, 0xCC000000u, 0xAA000000u, 0xFF000000u, 0x80800000u, 0xC0C00000u, 0xA0A00000u, 0xF0F00000u, 0x88880000u, 0xCCCC0000u, 0xAAAA0000u, 0xFFFF0000u, 0x80008000u, 0xC000C000u, 0xA000A000u, 0xF000F000u, 0x88008800u, 0xCC00CC00u, 0xAA00AA00u, 0xFF00FF00u, 0x80808080u, 0xC0C0C0C0u, 0xA0A0A0A0u, 0xF0F0F0F0u, 0x88888888u, 0xCCCCCCCCu, 0xAAAAAAAAu, 0xFFFFFFFFu,
   0x80000000u, 0xC0000000u, 0x60000000u, 0x90000000u, 0xE8000000u, 0x5C000000u, 0x8E000000u, 0xC5000000u, 0x68800000u, 0x9CC00000u, 0xEE600000u, 0x55900000u, 0x80680000u, 0xC09C0000u, 0x60EE0000u, 0x90550000u, 0xE8808000u, 0x5CC0C000u, 0x8E606000u, 0xC5909000u, 0x6868E800u, 0x9C9C5C00u, 0xEEEE8E00u, 0x5555C500u, 0x8000E880u, 0xC0005CC0u, 0x60008E60u, 0x9000C590u, 0xE8006868u, 0x5C009C9Cu, 0x8E00EEEEu, 0xC5005555u,
   0x80000000u, 0xC0000000u, 0x20000000u, 0x50000000u, 0xF8000000u, 0x74000000u, 0xA2000000u, 0x93000000u, 0xD8800000u, 0x25400000u, 0x59E00000u, 0xE6D00000u, 0x78080000u, 0xB40C0000u, 0x82020000u, 0xC3050000u, 0x208F8000u, 0x51474000u, 0xFBEA2000u, 0x75D93000u, 0xA0858800u, 0x914E5400u, 0xDBE79E00u, 0x25DB6D00u, 0x58800080u, 0xE54000C0u, 0x79E00020u, 0xB6D00050u, 0x800800F8u, 0xC00C0074u, 0x200200A2u, 0x50050093u
};

// Burley's hashed nested uniform scramble ("Practical Hash-based Owen
// Scrambling", 2020): the Laine-Karras permutation on the reversed bits.
uint ptOwenScramble(uint x, uint seed)
{
   x = reversebits(x);
   x += seed;
   x ^= x * 0x6C50B47Cu;
   x ^= x * 0xB82F1E52u;
   x ^= x * 0xC7AFE638u;
   x ^= x * 0x8D22F6E6u;
   return reversebits(x);
}

uint ptSobol(uint index, uint dim)
{
   // The first dimension is the index's bits reversed (van der Corput).
   if (dim == 0)
      return reversebits(index);
   uint x = 0;
   for (; index != 0; index &= index - 1u)
      x ^= ptSobolDirections[dim * 32 + firstbitlow(index)];
   return x;
}

// The random number for a pixel's sample s, dimension d. Hashed, each is
// independent. Sobol: dimensions go in fours (d / 4), each four a 4D Sobol
// sequence Owen scrambled apart per pixel and per four, so a pixel's
// samples spread evenly over each pair a sample draws together (the
// pixel's area, a bounce's direction, a point on a light) and its noise
// falls off faster than one over the root of the samples.
float rnd(uint pix, uint s, uint d)
{
   if (ptSampler == 0)
      return (pcgHash(pix * 9781u + pcgHash(s * 6271u + pcgHash(d + 0x9E37u))) >> 8) * (1.0 / 16777216.0);
   const uint seed = pcgHash(pix * 9781u + pcgHash((d >> 2) + 0x9E37u));
   const uint i = ptOwenScramble(s, seed);
   const uint x = ptOwenScramble(ptSobol(i, d & 3u), pcgHash(seed + (d & 3u)));
   return (x >> 8) * (1.0 / 16777216.0);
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

// Past the first bounce, rays and the shadow rays from where they land leave
// out ground cover (and decal roads and decals, which share its mask: thin
// layers on the ground, the ground under them taken instead). Indirect light
// that far down a path barely shows the difference, and near the ground those
// rays run sideways through whole fields of cut-out cards, most of a path
// traced frame's time in a grassy level.
static bool ptSkipCover = false;
// A bounce from away from the eye (the water, a window: past RT_VIEW_NEAR): in first person it sees the
// player as others do, the shadow-only body and its weapon's standard shape, not the weapon and arms at the
// eye (RTSceneManager::_addShapeBase gives only those masks of exactly 4 and 8). Camera rays, and bounces
// from the weapon itself, as before.
static bool ptSeeBody = false;
// At the first bounce, diffuse rays see ground cover only this far
// ($RTPathTrace::coverReach), and past it trace on without: the grass
// around a point shades it, but rays from the ground cross whole fields of
// cards, each an alpha test. Glossy rays (reflections) see all of it.
uniform float coverReach;
static float ptCoverReach = 1.0e30;

#include "rtHashCache.hlsl"

// $RTPathTrace::debug 11-13: the radiance cache at a surface. 11 its cell, a
// colour each; 12 the light a path would take from it (the surface's
// diffuse colour lit by the cell; black: no samples yet); 13 the cell's
// samples: dark red under cacheMinSamples, then blue through green to red
// at hcMaxSamples.
float3 ptCacheDebug(RTSurface s, uint mode)
{
   if (mode == 11)
   {
      const uint h = hcMix(hcKey(s.P, s.Ng));
      return rtToLinear(float3(h & 255u, (h >> 8) & 255u, (h >> 16) & 255u) / 255.0 * 0.8 + 0.2);
   }
   float3 e;
   uint n;
   if (!hcGet(s.P, s.Ng, e, n))
      return 0;
   if (mode == 12)
   {
      const float3 f0c = lerp(0.04, max(rtToLinear(s.baseColor), 0.04), s.metalness);
      return s.baseColor * s.ao * (1.0 - s.metalness) * (1.0 - f0c) * e;
   }
   if (n < (uint)max(cacheMinSamples, 1))
      return float3(0.15, 0.0, 0.0);
   const float t = saturate(log2((float)n) / log2((float)max(hcMaxSamples, 2u)));
   return rtToLinear(t < 0.5 ? lerp(float3(0, 0, 1), float3(0, 1, 0), t * 2.0)
                             : lerp(float3(0, 1, 0), float3(1, 0, 0), t * 2.0 - 1.0));
}

#ifdef PT_CACHE_UPDATE
// The radiance cache's update pass (below): the surface a bounce met, and
// whether its light belongs in the cache (not water, hair, or a ray on
// through a leaf: its diffuse lobe, on its own side).
static float3 ptVertexP = 0;
static float3 ptVertexN = 0;
static bool ptVertexCached = false;
#endif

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
   // See-through hair: its segments pass by their opacity, anew each ray.
   rtHairAlphaSeed = (asuint(origin.x) * 73856093u ^ asuint(origin.y) * 19349663u ^
                      asuint(origin.z) * 83492791u ^ asuint(dir.x) * 2654435761u ^ asuint(dir.y) * 40503u) | 1u;
   // All but shadow-only instances (the first person shape, as the raster
   // leaves it out of the view); deep in a path, opaque, shadow casting and
   // terrain only (ptSkipCover); past ptCoverReach, a second stretch without
   // ground cover (one trace site for both).
   const bool reach = !ptSkipCover && ptCoverReach < tMax;
   if (reach)
      ray.TMax = max(ptCoverReach, tMin);
   for (uint seg = 0; seg < 2; seg++)
   {
      RT_TRACE_CLOSEST(RAY_FLAG_NONE, ptSkipCover || seg == 1 ? 0xF5 : (ptSeeBody ? 0xF7 : 0xFB), ray, h);
      if (h.hit || !reach)
         break;
      ray.TMin = ray.TMax;
      ray.TMax = tMax;
   }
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

// Whether nothing blocks the ray from origin along dir for dist, by mask.
// Every shadow ray goes through here: each place a shader traces from is
// inlined whole, traversal and alpha tests, and holds registers.
// Within this of the eye (metres), shadow rays leave the player's own
// shadow-only body out (the first person weapon and arms).
#define PT_SELF_SHADOW_REACH 1.2

bool ptVisible(float3 origin, float3 dir, float dist, uint mask)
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
   rtHairAlphaSeed = rtTranslucentShadowSeed;
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, mask, ray, h);
   rtTranslucentShadowSeed = 0;
   return !h.hit;
}

// The mask toward the sun: deep in a path, without ground cover.
uint ptSunMask(float3 dir)
{
   return ptSkipCover ? rtLocalShadowMask(dir) : rtTerrainMask(dir);
}

// The light of the scene's surroundings along dir, as reflections see it:
// the skylight's cubemap, or the ambient colour without one.
float3 skyRadiance(float3 dir)
{
   if (skylightIdx < 0)
      return ambientColor;
   return skySpecular.SampleLevel(cubeSampler, float4(dir, skylightIdx), 0).rgb;
}

// The sky a bounced ray that met nothing sees. The skylight's cubemap was
// captured in the level, so toward the horizon it holds the land around
// the probe, which the water's reflections showed as dark smudges over
// open sea. Low down, the haze the raster's sky fades into (the fog's
// colour); higher, the cubemap's sky, looked up no lower than where the
// land ends.
float3 bounceSky(float3 dir)
{
   if (skylightIdx < 0)
      return ambientColor;
   const float lo = 0.35;
   const float3 up = dir.z >= lo ? dir : float3(normalize(dir.xy + 1e-5) * sqrt(1.0 - lo * lo), lo);
   return lerp(fogColor, skyRadiance(up), smoothstep(0.02, lo, dir.z));
}

// Leaves and grass: cut-outs (and blended cards) are thin, and let light through.
bool isFoliageFlags(uint flags)
{
   return (flags & (RT_MAT_ALPHA_TEST | RT_MAT_TRANSLUCENT)) != 0;
}

bool isFoliage(RTSurface s)
{
   return isFoliageFlags(s.flags);
}

// Light from a light along L reaching o under water (1 above it): defined
// with the water below.
float3 lightThroughWater(float3 o, float3 L, float dist);

// Hair: rays leave a strand this far along their way (metres), past its
// own round body (strands are a few millimetres across at most).
#define PT_HAIR_OFFSET 0.005
// Direct light on hair, in the scale the sun's and lights' colours have for
// other surfaces' diffuse light (rtDirectLight's Lambert term is
// colour * pi / 2 where the physical one is colour / pi).
#define PT_HAIR_LIGHT (RT_PI * RT_PI * 0.5)

// The light reaching s from the sun and the local lights, leaving toward V:
// the sun first (i -1), then each light, all through one shadow ray site.
// which: 0 all; one part alone, for $RTPathTrace::debug: 1 the sun, 2 the
// sun's shadow alone (white lit), 3 the lights.
float3 directLight(RTSurface s, float3 V, uint pix, uint smp, uint dim, int which = 0)
{
   float3 light = 0;
   const bool leaf = foliage > 0.0 && isFoliage(s);
   // Hair takes light from every side, by its fibre's scattering.
   const bool hair = (s.flags & RT_MAT_HAIR) != 0;
   RTHair H = (RTHair)0;
   if (hair)
      H = rtHairParams(s.baseColor, s.roughness, s.metalness);
   const int first = which == 3 || dot(sunColor, sunColor) <= 0.0 ? 0 : -1;
   const int count = which == 1 || which == 2 ? 0 : rtLightCount;
   for (int i = first; i < count; i++)
   {
      float3 l, origin, L;
      float dist;
      bool shadowed;
      uint mask;
      if (i < 0)
      {
         if (which == 2)
         {
            L = sunDir;
            if (dot(s.Ng, L) <= 0.0)
               continue;
            l = 1.0;
            origin = s.P + s.Ng * 0.02;
         }
         else
         {
            // A direction in the sun's small disc.
            float3 t, b;
            basis(sunDir, t, b);
            const float u1 = rnd(pix, smp, dim), u2 = rnd(pix, smp, dim + 1);
            const float ct = 1.0 - u1 * (1.0 - cos(sunRadius));
            const float st = sqrt(max(1.0 - ct * ct, 0.0));
            const float phi = 2.0 * RT_PI * u2;
            L = normalize(sunDir * ct + t * (st * cos(phi)) + b * (st * sin(phi)));
            const bool front = (s.flags & RT_MAT_SKIN) ? dot(s.N, L) > rtLitReach(s)
                                                       : dot(s.N, L) > 0.0 && dot(s.Ng, L) > 0.0;
            if (hair)
            {
               l = rtHairEval(H, s.N, s.T, V, L) * sunColor * PT_HAIR_LIGHT;
               origin = s.P + L * PT_HAIR_OFFSET;
            }
            else if (front)
            {
               l = rtDirectLight(s, V, L, sunColor, 1.0, 1.0);
               origin = s.P + s.Ng * 0.02;
            }
            else if (leaf && dot(s.Ng, L) < 0.0)
            {
               // Sun behind a leaf: what comes through it, diffusely.
               l = foliage * s.baseColor * s.ao * (1.0 - s.metalness) * (RT_PI * 0.5) * sunColor *
                   saturate(-dot(s.N, L));
               origin = s.P - s.Ng * 0.02;
            }
            else
               continue;
         }
         shadowed = sunShadows != 0;
         dist = PT_FAR;
         mask = ptSunMask(L);
      }
      else if (hair)
      {
         float3 radiance;
         if (!rtLocalLightRadiance(i, s.P, radiance, shadowed, L, dist))
            continue;
         l = radiance * rtHairEval(H, s.N, s.T, V, L) * PT_HAIR_LIGHT;
         origin = s.P + L * PT_HAIR_OFFSET;
         dist = max(dist - PT_HAIR_OFFSET - 0.05, 0.0);
         mask = rtTerrainMask(L);
      }
      else
      {
         if (!rtLocalLight(i, s, V, which == 0 && leaf ? foliage : 0.0, l, shadowed, origin, L, dist))
            continue;
         dist = max(dist - 0.05, 0.0);
         mask = rtTerrainMask(L);
      }
      // From the first person weapon and arms (right at the eye), without
      // the shadow-only instances: the player's own body, left out of the
      // view but kept for its shadow, sits about where they are drawn and
      // would shadow them, in broken pieces across the hands and grip. The
      // ground at the player's feet, farther, still takes its shadow.
      const float3 fromEye = origin - camEye;
      if (dot(fromEye, fromEye) < PT_SELF_SHADOW_REACH * PT_SELF_SHADOW_REACH)
         mask &= ~0x04u;
      if (shadowed && !ptVisible(origin, L, dist, mask))
         continue;
      light += l * lightThroughWater(origin, L, dist);
   }
   return light;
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

// The ray's distance to triangle abc (either side), or -1.
float rayTriangle(float3 o, float3 d, float3 a, float3 b, float3 c)
{
   const float3 e1 = b - a, e2 = c - a;
   const float3 pv = cross(d, e2);
   const float det = dot(e1, pv);
   if (abs(det) < 1e-9)
      return -1.0;
   const float inv = 1.0 / det;
   const float3 tv = o - a;
   const float u = dot(tv, pv) * inv;
   if (u < 0.0 || u > 1.0)
      return -1.0;
   const float3 qv = cross(tv, e1);
   const float v = dot(d, qv) * inv;
   if (v < 0.0 || u + v > 1.0)
      return -1.0;
   return dot(e2, qv) * inv;
}

// Whether the ray meets river i's box between tMin and tMax.
bool rayMeetsRiverBox(int i, float3 o, float3 d, float tMin, float tMax)
{
   const float3 lo = float3(waterBox[i].xy, waterRiver[i].z), hi = float3(waterBox[i].zw, waterRiver[i].w);
   const float3 inv = 1.0 / (abs(d) > 1e-8 ? d : float3(1e-8, 1e-8, 1e-8));
   const float3 t0 = (lo - o) * inv, t1 = (hi - o) * inv;
   const float3 tn = min(t0, t1), tf = max(t0, t1);
   const float enter = max(max(tn.x, tn.y), max(tn.z, tMin));
   const float leave = min(min(tf.x, tf.y), min(tf.z, tMax));
   return enter <= leave;
}

// Whether p lies under a flat body other than river w (the sea a river runs
// down into): there the river is the sea's water, its surface none (Pacific's
// lower river ends metres below the sea, and its slope under the sea read as
// a second surface, pale, with a hard edge where it crosses the sea's).
bool waterLevel(int i, float2 p, out float level, out float depth);

bool riverUnderSea(int w, float3 p)
{
   for (int j = 0; j < waterCount; j++)
   {
      if (j == w || (int)waterRiver[j].y >= 2)
         continue;
      float level, depth;
      if (waterLevel(j, p.xy, level, depth) && p.z < level)
         return true;
   }
   return false;
}

// The nearest water surface along the ray before tMax: its distance, its
// normal (upward), and the body, or -1. Flat bodies are their level within
// their box; rivers the quads between their slices.
int traceWater(float3 o, float3 d, float tMin, float tMax, out float tw, out float3 wn)
{
   int found = -1;
   tw = tMax;
   wn = float3(0, 0, 1);
   for (int i = 0; i < waterCount; i++)
   {
      const int count = (int)waterRiver[i].y;
      if (count >= 2)
      {
         if (!rayMeetsRiverBox(i, o, d, tMin, tw))
            continue;
         const int first = (int)waterRiver[i].x;
         for (int k = first; k < first + count - 1; k++)
         {
            const float3 l0 = riverLeft[k].xyz, r0 = riverRight[k].xyz;
            const float3 l1 = riverLeft[k + 1].xyz, r1 = riverRight[k + 1].xyz;
            float t = rayTriangle(o, d, l0, r0, r1);
            bool hit = t > tMin && t < tw && !riverUnderSea(i, o + d * t);
            if (hit)
               tw = t;
            t = rayTriangle(o, d, l0, r1, l1);
            if (t > tMin && t < tw && !riverUnderSea(i, o + d * t))
            {
               tw = t;
               hit = true;
            }
            if (hit)
            {
               found = i;
               wn = normalize(cross(r0 - l0, l1 - l0) + cross(r1 - l1, l1 - l0) + float3(0, 0, 1e-6));
               if (wn.z < 0.0)
                  wn = -wn;
            }
         }
         continue;
      }
      if (abs(d.z) < 1e-6)
         continue;
      const float t = (waterSurf[i].x - o.z) / d.z;
      if (t <= tMin || t >= tw)
         continue;
      const float2 p = o.xy + d.xy * t;
      if (all(p >= waterBox[i].xy) && all(p <= waterBox[i].zw))
      {
         tw = t;
         found = i;
         wn = float3(0, 0, 1);
      }
   }
   return found;
}

float3 sampleRipple(int w, float2 uv, float lod)
{
   if (w == 0)
      return waterRipple0.SampleLevel(materialSampler, uv, lod).rgb;
   if (w == 1)
      return waterRipple1.SampleLevel(materialSampler, uv, lod).rgb;
   if (w == 2)
      return waterRipple2.SampleLevel(materialSampler, uv, lod).rgb;
   return waterRipple3.SampleLevel(materialSampler, uv, lod).rgb;
}

// Body w's surface normal at p, rippled as the raster's water shader ripples
// it (its normal map's three layers, still); footprint is the ray's width
// there, for the map's level of detail. up is the unrippled normal.
// One FFT cascade's slopes and Jacobian at world xy p, wrapping round its
// tile: bilinear by hand, since the cascades sit side by side in one texture.
float3 fftCascade(int w, int c, float2 p, float size)
{
   uint tw, th, levels;
   if (w == 0)
      waterRipple0.GetDimensions(0, tw, th, levels);
   else if (w == 1)
      waterRipple1.GetDimensions(0, tw, th, levels);
   else if (w == 2)
      waterRipple2.GetDimensions(0, tw, th, levels);
   else
      waterRipple3.GetDimensions(0, tw, th, levels);
   const int n = (int)max(th, 1u);
   const float2 x = frac(p / size) * n - 0.5;
   const int2 i0 = (int2)floor(x);
   const float2 f = x - i0;
   float3 v[4];
   [unroll]
   for (int k = 0; k < 4; k++)
   {
      const int2 t = (i0 + int2(k & 1, k >> 1) + n) % n;
      const int3 at = int3(c * n + t.x, t.y, 0);
      if (w == 0)
         v[k] = waterRipple0.Load(at).xyz;
      else if (w == 1)
         v[k] = waterRipple1.Load(at).xyz;
      else if (w == 2)
         v[k] = waterRipple2.Load(at).xyz;
      else
         v[k] = waterRipple3.Load(at).xyz;
   }
   return lerp(lerp(v[0], v[1], f.x), lerp(v[2], v[3], f.x), f.y);
}

// An FFT ocean's normal (WaterFFT, as the raster's waterP: (slopes, 1)), each
// cascade fading out as its texels shrink below the footprint (there are no
// mips to average them).
float3 fftNormal(int w, float2 p, float footprint)
{
   uint tw, th, levels;
   if (w == 0)
      waterRipple0.GetDimensions(0, tw, th, levels);
   else if (w == 1)
      waterRipple1.GetDimensions(0, tw, th, levels);
   else if (w == 2)
      waterRipple2.GetDimensions(0, tw, th, levels);
   else
      waterRipple3.GetDimensions(0, tw, th, levels);
   const float4 sizes = waterFFT[w];
   const float4 fade = saturate(sizes * 2.0 / (max(footprint, 1e-4) * max((float)th, 1.0)));
   float2 s = 0;
   [unroll]
   for (int c = 0; c < 4; c++)
      if (fade[c] > 0.0)
         s += fftCascade(w, c, p, sizes[c]).xy * fade[c];
   return normalize(float3(s, 1.0));
}

float3 waterNormal(int w, float3 p, float3 up, float footprint)
{
   const float overall = waterOptics[w].w;
   if (overall <= 0.0)
      return up;
   if (waterFFT[w].x > 0.0)
   {
      const float3 n = fftNormal(w, p.xy, footprint);
      float3 t, b;
      basis(up, t, b);
      return normalize(t * n.x + b * n.y + up * n.z);
   }
   float texSize = 256.0;
   {
      uint tw, th, levels;
      if (w == 0)
         waterRipple0.GetDimensions(0, tw, th, levels);
      else if (w == 1)
         waterRipple1.GetDimensions(0, tw, th, levels);
      else if (w == 2)
         waterRipple2.GetDimensions(0, tw, th, levels);
      else
         waterRipple3.GetDimensions(0, tw, th, levels);
      texSize = (float)max(tw, 1u);
   }
   float3 n = 0;
   [unroll]
   for (int l = 0; l < 3; l++)
   {
      const float4 m = rippleMat[w * 3 + l];
      const float4 sc = rippleScale[w * 3 + l];
      float2 uv = p.xy * sc.xy + rippleShift[w * 3 + l].xy;
      uv = float2(m.x * uv.x + m.y * uv.y, m.z * uv.x + m.w * uv.y);
      const float lod = log2(max(footprint * max(sc.x, sc.y) * texSize, 1.0));
      n += (sampleRipple(w, uv, lod) * 2.0 - 1.0) * sc.z;
   }
   n = normalize(n + float3(0, 0, 1e-6));
   n = lerp(n, float3(0, 0, 1), 1.0 - overall);
   // Into the surface's frame (flat water: the world's).
   float3 t, b;
   basis(up, t, b);
   return normalize(t * n.x + b * n.y + up * n.z);
}

float4 sampleFoam(int w, float2 uv, float lod)
{
   if (w == 0)
      return waterFoam0.SampleLevel(materialSampler, uv, lod);
   if (w == 1)
      return waterFoam1.SampleLevel(materialSampler, uv, lod);
   if (w == 2)
      return waterFoam2.SampleLevel(materialSampler, uv, lod);
   return waterFoam3.SampleLevel(materialSampler, uv, lod);
}

// The light foam adds on body w at p over depth (the view's distance
// through the water to what is under it), as the raster's water shader
// adds it to the surface: the foam map lit by the sky and the sun by
// foamAmbientLerp, by opacity * amount, both times. rippled offsets it.
float3 waterFoam(int w, float3 p, float depth, float2 rippled, float footprint)
{
   const float4 fp = foamParams[w];
   if (fp.x <= 0.0 || fp.y <= 0.0)
      return 0;
   const float4 sc = foamScale[w];
   const float lod0 = log2(max(footprint * max(sc.x, sc.y) * 512.0, 1.0));
   const float lod1 = log2(max(footprint * max(sc.z, sc.w) * 512.0, 1.0));
   const float2 offset = rippled * fp.w;
   const float4 shift = foamShift[w];
   float4 foam = saturate(sampleFoam(w, p.xy * sc.xy + shift.xy + offset, lod0) +
                          sampleFoam(w, p.xy * sc.zw + shift.zw + offset, lod1));
   // Lit as a diffuse surface on the water by the sky and the sun, as the
   // raster's water lights it (foamAmbientLerp of it; the rest the map's own colour).
   const float3 foamLight = ambientColor + sunColor * saturate(sunDir.z);
   foam.rgb = lerp(foam.rgb, foam.rgb * foamLight, fp.z);
   // depth is straight down to the bed: the foam is thickest where the
   // water meets the land and gone a twentieth of foamMaxDepth down (a
   // quarter metre for the sea's 5), a band along the shore even where
   // the beach is nearly flat, only its first few centimetres faded in
   // so the line isn't hard.
   const float delta = saturate(depth / (0.05 * fp.y));
   float amount = (1.0 - delta) * (1.0 - delta) * saturate(depth / 0.04);
   // The wash: every few seconds the foam breaks thick at the edge, then
   // is drawn back out into deeper water, spreading thinner as it goes;
   // its moment drifts along the shore so the beach never pulses as one.
   const float SWASH_PERIOD = 7.0;     // seconds between washes
   const float SWASH_REACH = 0.12;     // of foamMaxDepth: how deep it's drawn back to
   const float drift = 0.5 * sin(p.x * 0.043 + p.y * 0.017) + 0.5 * sin(p.y * 0.051 - p.x * 0.011);
   const float phase = frac(waterClock / SWASH_PERIOD + 0.35 * drift);
   const float reachNow = SWASH_REACH * fp.y * phase * (2.0 - phase);       // eases out as it slows
   const float width = 0.06 + 0.25 * reachNow;
   const float band = saturate(1.0 - abs(depth - reachNow) / width);
   amount = max(amount * (0.6 + 0.4 * (1.0 - phase)), band * band * (1.0 - phase) * (1.0 - phase) * 1.2);
   const float k = fp.x * foam.a;
   return foam.rgb * (k * k * amount);
}

// 2D barycentrics of p in triangle abc; false if outside.
bool inTriangle2(float2 p, float2 a, float2 b, float2 c, out float3 w)
{
   const float2 v0 = b - a, v1 = c - a, v2 = p - a;
   const float den = v0.x * v1.y - v1.x * v0.y;
   w = 0;
   if (abs(den) < 1e-9)
      return false;
   const float v = (v2.x * v1.y - v1.x * v2.y) / den;
   const float u = (v0.x * v2.y - v2.x * v0.y) / den;
   w = float3(1.0 - v - u, v, u);
   return all(w >= -1e-4);
}

// Body i's surface height over p.xy, and how deep it runs there; false if
// it isn't over p.
bool waterLevel(int i, float2 p, out float level, out float depth)
{
   level = waterSurf[i].x;
   depth = 1.0e6;
   if (any(p < waterBox[i].xy) || any(p > waterBox[i].zw))
      return false;
   const int count = (int)waterRiver[i].y;
   if (count < 2)
      return true;
   const int first = (int)waterRiver[i].x;
   for (int k = first; k < first + count - 1; k++)
   {
      const float4 l0 = riverLeft[k], r0 = riverRight[k], l1 = riverLeft[k + 1], r1 = riverRight[k + 1];
      float3 w;
      if (inTriangle2(p, l0.xy, r0.xy, r1.xy, w))
      {
         level = dot(w, float3(l0.z, r0.z, r1.z));
         depth = max(lerp(l0.w, l1.w, w.z), 1.0) + 2.0;
         return true;
      }
      if (inTriangle2(p, l0.xy, r1.xy, l1.xy, w))
      {
         level = dot(w, float3(l0.z, r1.z, l1.z));
         depth = max(lerp(l0.w, l1.w, w.y + w.z), 1.0) + 2.0;
         return true;
      }
   }
   return false;
}

// The body p is under, or -1.
int waterAround(float3 p)
{
   for (int i = 0; i < waterCount; i++)
   {
      float level, depth;
      if (waterLevel(i, p.xy, level, depth) && p.z < level && p.z > level - depth &&
          !((int)waterRiver[i].y >= 2 && riverUnderSea(i, p)))
         return i;
   }
   return -1;
}

// Whether p is within a metre of a body's surface, above or below (the
// raster's waves reach about that far from it).
bool ptEyeAtWater(float3 p)
{
   for (int i = 0; i < waterCount; i++)
   {
      float level, depth;
      if (waterLevel(i, p.xy, level, depth) && abs(p.z - level) < 1.0)
         return true;
   }
   return false;
}

// What a stretch of water dist long lets through, and the light it scatters
// toward the ray: its colour, lit by the sky and the sun overhead, thickening
// as the raster's water fog does.
float waterClear(int w, float dist)
{
   return exp(-waterSurf[w].y * max(dist - waterSurf[w].z, 0.0));
}

// The water's colour at a depth, as the raster's: the base colour times its
// ramp, lit by the ambient light.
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
   // Lit by the ambient light only, as the raster's underwater fog: the sun
   // overhead on top made the colour near white, so the water faded what
   // it held toward white rather than toward its colour.
   return c * ambientColor;
}

// What a stretch of water dist long lets through, colour by colour: red
// goes first, then green, then blue, so the farther things are the more
// blue-green they turn (the ratios Q2RTX's water uses, green the water's
// own density).
float3 waterClear3(int w, float dist)
{
   const float3 k = float3(2.7, 1.0, 0.92);
   return exp(-waterSurf[w].y * k * max(dist - waterSurf[w].z, 0.0));
}

// Light along L reaching o, when o is under water: dimmed colour by colour
// over the water it crosses, and gathered or spread by the ripples it came
// through on the way in (caustics). Each ripple tilts the light it lets in;
// at o's depth that moves where the light lands, and where neighbouring
// light lands closer together it is brighter, farther apart darker: the
// ratio of the patch of surface to the patch of floor it lights. Flat water
// moves nothing, so averages out to no change.
float3 lightThroughWater(float3 o, float3 L, float dist)
{
   const int w = waterAround(o);
   if (w < 0)
      return 1;
   float level, depth;
   waterLevel(w, o.xy, level, depth);
   if (L.z <= 0.02)
      return waterClear3(w, min(dist, 1.0e3));
   const float t = (level - o.z) / L.z;
   if (t >= dist)
      return waterClear3(w, dist);              // a light in the water
   const float3 ps = o + L * t;
   float caustic = 1.0;
   if (waterOptics[w].w > 0.0)
   {
      // The ripples a little blurred (a coarser level of their map): the
      // finest only sparkle, as the light from the sun's disc smears them.
      const float e = 0.08;
      const float3 up = float3(0, 0, 1);
      const float3 n0 = waterNormal(w, ps, up, 0.15);
      const float3 nx = waterNormal(w, ps + float3(e, 0, 0), up, 0.15);
      const float3 ny = waterNormal(w, ps + float3(0, e, 0), up, 0.15);
      const float eta = 1.0 / 1.33;
      const float3 r0 = refract(-L, n0, eta), rx = refract(-L, nx, eta), ry = refract(-L, ny, eta);
      // Where each lands at o's depth, from the light's way in.
      const float h = level - o.z;
      const float2 f0 = r0.xy * (h / min(r0.z, -0.05));
      const float2 fx = rx.xy * (h / min(rx.z, -0.05));
      const float2 fy = ry.xy * (h / min(ry.z, -0.05));
      const float2 dx = float2(e, 0) - (fx - f0), dy = float2(0, e) - (fy - f0);
      const float area = abs(dx.x * dy.y - dx.y * dy.x) / (e * e);
      caustic = clamp(1.0 / max(area, 1e-3), 0.0, 3.0);
   }
   return waterClear3(w, t) * caustic;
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
//
// sky: the ray met nothing, over the raster's sky, whose colour already
// holds the air's light, lit everywhere. Where air along the view is in
// shadow, the sun's part of what it scatters is missing; then .x is how
// much of the sky to dim (one sample along the ray: on average, the share
// in shadow). The fog model gives the near air's share of the sky,
// 1 - exp(-density x reach), and the phase function the sun's share of that
// air's light against the skylight's.
//
// Both in one function: one shadow ray site.
float3 godRayLight(float3 o, float3 d, float dist, int water, bool sky, uint pix, uint smp)
{
   if (godRays.x <= 0.0 || dot(sunColor, sunColor) <= 0.0)
      return 0;
   if (sky && (sunShadows == 0 || water >= 0))
      return 0;
   const float reach = sky ? godRays.w : min(dist, godRays.w);
   if (reach <= 0.0)
      return 0;
   const float t = reach * rnd(pix, smp, 8000);
   const float3 p = o + d * t;
   float sigma, clear = 1.0, g = godRays.y;
   float3 tint = 1.0;
   if (water >= 0)
   {
      // Under water (as Q2RTX's god rays, which go on into it): the water
      // scatters, more evenly than air, and what reaches p comes down through
      // the water above it, fading colour by colour. And through the ripples:
      // where they gather the sun's light at p's depth it is brighter (the
      // caustics on the floor), so along a ray the light comes and goes as
      // it crosses the gathered light, the beams that stream down from the
      // surface and sway with it.
      // Brighter than the air's for the same strength, as Q2RTX boosts its
      // own (by its water's density): the shafts are what one sees under
      // water.
      sigma = waterSurf[water].y;
      g = 0.5;
      tint = 5.0 * waterClear3(water, t) * lightThroughWater(p, sunDir, PT_FAR);
   }
   else
   {
      const float density = godRays.z > 0.0 ? godRays.z : fogParams.x;
      sigma = density * max(1.0 - p.z * fogParams.z, 0.0);
      if (!sky)
         clear = sceneFog(o, p);
   }
   if (sigma <= 0.0 || clear <= 0.0)
      return 0;
   // Without ground cover: it shades only the air within a hand's breadth
   // of the ground, and rays from the air toward the sun cross whole
   // fields of it.
   const bool lit = sunShadows == 0 || ptVisible(p, sunDir, PT_FAR, rtLocalShadowMask(sunDir));
   if (sky)
   {
      if (lit)
         return 0;
      const float airShare = 1.0 - exp(-sigma * godRays.w);
      const float sun = luminance(sunColor) * phaseHG(dot(d, sunDir), godRays.y);
      const float skyLight = luminance(ambientColor) / (4.0 * RT_PI);
      return saturate(godRays.x * airShare * sun / max(sun + skyLight, 1e-6));
   }
   if (!lit)
      return 0;
   return sunColor * tint * (godRays.x * phaseHG(dot(d, sunDir), g) * sigma * clear * reach);
}

#ifdef PT_STAGE
// The passes' storage buffer (see the passes below): slots 0-4 the paths,
// 5-7 each path's light record.
uniform uint2 ptState;      // the buffer's address: 8 slots of ptPixels float4s
uniform int ptPixels;
uniform int ptSample;       // the frame's sample this pass works on
uniform int ptBounceNow;

uint64_t ptSlot(uint pix, uint slot)
{
   return rtAddress(ptState) + (uint64_t(slot) * (uint)ptPixels + pix) * 16;
}

float4 ptLoad(uint pix, uint slot)
{
   return vk::RawBufferLoad<float4>(ptSlot(pix, slot), 16);
}

void ptSave(uint pix, uint slot, float4 v)
{
   vk::RawBufferStore<float4>(ptSlot(pix, slot), v, 16);
}

// A half, rounded to the nearest: the conversion may cut toward zero
// (RADV does), which repacked each pass darkens the picture.
uint ptHalf(float x)
{
   const uint h = f32tof16(x);
   return abs(f16tof32(h + 1u) - x) < abs(x - f16tof32(h)) ? h + 1u : h;
}

// Two halves in a float.
float ptPack2(float a, float b)
{
   return asfloat(ptHalf(a) | (ptHalf(b) << 16));
}

float2 ptUnpack2(float v)
{
   const uint u = asuint(v);
   return float2(f16tof32(u & 0xFFFFu), f16tof32(u >> 16));
}

// A unit vector as a point on the octahedron, unfolded.
float2 ptOct(float3 n)
{
   n /= abs(n.x) + abs(n.y) + abs(n.z);
   float2 e = n.xy;
   if (n.z < 0.0)
      e = (1.0 - abs(n.yx)) * (e >= 0.0 ? 1.0 : -1.0);
   return e;
}

// A unit vector in two halves (octahedral).
float ptPackDir(float3 n)
{
   const float2 e = ptOct(n);
   return ptPack2(e.x, e.y);
}

float3 ptUnOct(float2 e)
{
   float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y));
   const float t = saturate(-n.z);
   n.xy += n.xy >= 0.0 ? -t : t;
   return normalize(n);
}

float3 ptUnpackDir(float v)
{
   return ptUnOct(ptUnpack2(v));
}

// Three halves and a fourth in two floats (light, kept under the halves'
// top).
float2 ptPack4h(float3 c, float w)
{
   c = min(c, 65000.0);
   return float2(ptPack2(c.r, c.g), ptPack2(c.b, w));
}

float4 ptUnpack4h(float2 v)
{
   return float4(ptUnpack2(v.x), ptUnpack2(v.y));
}

// A colour in [0, 1] as three bytes and a fourth.
float ptPack4b(float3 c, float w)
{
   const uint4 b = uint4(saturate(float4(c, w)) * 255.0 + 0.5);
   return asfloat(b.x | (b.y << 8) | (b.z << 16) | (b.w << 24));
}

float4 ptUnpack4b(float v)
{
   const uint u = asuint(v);
   return float4(u & 0xFFu, (u >> 8) & 0xFFu, (u >> 16) & 0xFFu, u >> 24) * (1.0 / 255.0);
}

// A bounce's light record, for the light pass (PT_STAGE 4) to light what
// it met by the sun and the lights: the surface seen from V, the path's
// throughput there and the surface's own light. mode: 0 unlit, 1 add, 2
// replace the path's light (debug views); which: directLight's part. The
// record carries its bounce, so one a bounce never wrote (the path ended
// first) is passed over.
void ptSaveLight(uint pix, uint bounce, uint mode, int which, RTSurface s, float3 V, float3 thr, float3 own)
{
   // Hair (bit 64) keeps its fibre's direction where others keep Ng (its own Ng is N).
   const bool hair = (s.flags & RT_MAT_HAIR) != 0;
   // Skin (bit 128) keeps its scattering amount where others keep metalness (its own is 0).
   const bool skin = (s.flags & RT_MAT_SKIN) != 0;
   const uint bits = mode | (uint(which) << 2) | (isFoliageFlags(s.flags) ? 32u : 0u) | (hair ? 64u : 0u) |
                     (skin ? 128u : 0u) | ((bounce + 1u) << 8);
   ptSave(pix, 5, float4(s.P, asfloat(bits)));
   ptSave(pix, 6, float4(ptPackDir(s.N), ptPackDir(hair ? s.T : s.Ng), ptPackDir(V),
                         ptPack2(s.roughness, skin ? s.sss : s.metalness)));
   ptSave(pix, 7, float4(ptPack4h(thr, own.r), ptPack2(own.g, own.b), ptPack4b(s.baseColor, s.ao)));
}
#if PT_STAGE == 2
#define PT_DEFER_LIGHT
#endif
#endif

// A camera ray's path between its bounces: where it goes on from, what it
// carries (thr) and has gathered (rad), and, from its first hit, what the
// denoiser follows.
struct PTPath
{
   float3 o;
   float tMin;
   float3 d;
   float coneStart;
   float3 thr;
   float spread;
   float3 rad;
   float w;               // the camera's weight for it (lens, vignetting)
   float3 scatter;        // god rays: light the air scatters toward the camera
   float fogClear;        // what the fog lets through to the camera
   int inWater;           // the body the ray travels through, or -1
   uint ndiff;
   uint nglos;
   bool alive;
   bool primaryMiss;
   bool diffuseRay;       // the ray left a diffuse lobe
   float skyShade;        // over the raster's sky: how much of it the air's shadow dims
   float3 albedo;         // the first hit's base colour (none: 0)
   float albedoHits;      // 1 if it met something
   float4 guide;          // its normal and distance
   bool firstWater;       // the first hit was a water surface
};

// The camera ray of a pixel's sample.
// The raster's depth (metres along the view) at traced pixel id's centre;
// very far for the sky.
float ptRasterDepth(uint2 id)
{
   const int2 fp = clamp(int2(fullViewport.xy) + int2((float2(id) + 0.5) * float(rasterScale)),
                         int2(fullViewport.xy), int2(fullViewport.xy + fullViewport.zw) - 1);
   const float depth = gbufferDepth(deferredTex.Load(int3(fp, 0)));
   return isSky(depth) ? 1.0e30 : depth * nearFar.y;
}

// Whether anything but the terrain (the first person weapon and arms, a
// wall at arm's length) lies on the ray between tMin and tMax: the ground
// at the player's feet is the world, blurred by the shutter and never
// stepped over.
bool ptNearShape(float3 o, float3 d, float tMin, float tMax)
{
   RayDesc ray;
   ray.Origin = o;
   ray.Direction = d;
   ray.TMin = tMin;
   ray.TMax = tMax;
   RTTraceHit h;
   rtAcceptTranslucent = true;
   RT_TRACE_CLOSEST(RAY_FLAG_NONE, 0x0B, ray, h);
   return h.hit;
}

PTPath ptCamera(uint2 id, uint pix, uint smp)
{
   ptSeeBody = false;   // the camera's rays see the view's own first person shapes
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
   bool showRaster = false;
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
         lp = aperture(rnd(pix, smp, 16 + tries * 4), rnd(pix, smp, 17 + tries * 4), rnd(pix, smp, 18 + tries * 4),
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

   // Each pixel sees what the raster sees at its centre, near or far, never
   // a mix: at the edge of the first person weapon, rays spread over the
   // pixel would meet the weapon in some samples and what lies behind it in
   // others, and as the weapon and the view move apart, history carries
   // that mix off the weapon as lines and trails.
   if (proj.x == PT_VIEW && lens.z <= 0.0)
   {
      const float reach = PT_VIEW_REACH / max(dot(d, fwd), 1e-4);
      const float rasterDepth = ptRasterDepth(id);
      // Within reach only the ground (the terrain at the feet, looking
      // down): a pixel like any other, its ray moving with the shutter.
      const bool groundOnly = rasterDepth <= PT_VIEW_REACH && !ptNearShape(camEye, d, tMin, reach);
      if (groundOnly)
      {
         // The shutter's earlier eye, behind this one as the player walks, can see the
         // weapon where this one sees past it: those samples painted a dark copy of the
         // weapon on the ground beside it. They start from this frame's eye, which sees
         // the ground here.
         if (ptNearShape(o, d, tMin, reach))
            o = camEye;
      }
      else if (rasterDepth > PT_VIEW_REACH)
      {
         // Past reach at the centre: nothing within reach (the weapon's
         // edge), but the ground there is still met.
         if (ptNearShape(o, d, tMin, reach))
            tMin = max(tMin, reach);
      }
      else
      {
         // Within reach (the weapon and arms, a wall at arm's length): seen
         // from the frame's own camera, since the weapon moves with it and
         // the shutter shouldn't smear it, and through the pixel's centre
         // where the spread ray misses what's within reach.
         const float3 fwd1 = normalize(camFwd);
         float3 rgt1 = normalize(camRight);
         const float3 up1 = normalize(cross(rgt1, fwd1));
         rgt1 = normalize(cross(fwd1, up1));
         ptSkipCover = false;
         ptCoverReach = 1.0e30;
         bool found = false;
         for (uint tries = 0; tries < 2 && !found; tries++)
         {
            const float2 s = tries == 0 ? float2(sx, sy)
                                        : float2(((id.x + 0.5) / viewport.z) * 2.0 - 1.0, 1.0 - ((id.y + 0.5) / viewport.w) * 2.0);
            float4 vp = mul(screenToCamera, float4(s, 0.5, 1.0));
            vp.xyz /= vp.w;
            const float3 c = normalize(vp.xyz);
            const float3 d1 = normalize(rgt1 * c.x + fwd1 * c.y + up1 * c.z);
            const float t1 = nearFar.x / max(c.y, 1e-4);
            RTHitInput nh;
            float nt;
            if (traceClosest(camEye, d1, t1, PT_VIEW_REACH / max(c.y, 1e-4), 0.0, 0.0, nh, nt))
            {
               o = camEye;
               d = d1;
               tMin = t1;
               found = true;
            }
         }
         // Neither met it (the traced weapon a little off the raster's
         // as it moves): the raster's own shows here, nothing traced over it.
         // But with the eye at the water's surface what the raster has within
         // reach may be its own waves (its surface rises and falls a metre or
         // so, the traced one stays flat): there the pixel is traced as any
         // ray, from the eye, or the raster's water shows through the traced.
         if (!found && !ptEyeAtWater(eye))
         {
            w = 0.0;
            showRaster = true;
         }
      }
   }

   PTPath p = (PTPath)0;
   p.o = o;
   p.tMin = tMin;
   p.d = d;
   p.thr = w;
   p.spread = pixelSpread;
   p.w = w;
   p.fogClear = 1.0;
   p.inWater = waterAround(o);
   p.alive = true;
   p.primaryMiss = showRaster;   // counts no coverage: the raster shows through
   return p;
}

// One bounce of a path: what the ray meets, lit, and where it goes on to;
// false when the path ends.
bool ptBounceBody(uint bounce, uint pix, uint smp, inout float3 o, inout float3 d, inout float tMin,
                  inout float coneStart, inout float spread, inout float3 thr, inout float3 rad, float w,
                  inout uint ndiff, inout uint nglos, inout int inWater, inout bool primaryMiss, inout bool diffuseRay,
                  inout float fogClear, inout float3 scatter, inout float skyShade,
                  inout float3 firstAlbedo, inout float firstHits, inout float4 firstGuide, inout bool firstWater)
{
   const bool lensView = proj.x != PT_VIEW;
   const uint maxBounces = (uint)tracing.x;
   if (max(thr.x, max(thr.y, thr.z)) <= 0.0)
      return false;
   const uint dim = 32 + bounce * 16;
#ifdef PT_CACHE_UPDATE
   ptVertexCached = false;
#endif
   // Seen from in the water, all of it is lit through the moving waves
   // (caustics, the shafts): kept short like the surface itself, or the
   // still view gathered them like a long exposure.
   if (bounce == 0 && inWater >= 0)
      firstWater = true;
   ptSkipCover = bounce >= 2;
   ptSeeBody = bounce > 0 && dot(o - camEye, o - camEye) > RT_VIEW_NEAR * RT_VIEW_NEAR;
   ptCoverReach = bounce == 1 && diffuseRay && coverReach > 0.0 ? coverReach : 1.0e30;
   const float3 V = -d;
   RTHitInput hit;
   float hitT;
   RTSurface s = (RTSurface)0;
   // Translucent things (glass, blended foliage): their alpha, the
   // material's and its diffuse texture's .w at the hit's uv, is the
   // chance the ray stops there; otherwise it goes on through. Over
   // many samples a surface shows at its opacity, on every bounce.
   // The ray and the ones on through trace from the same place.
   bool found;
   {
      float3 ro = o;
      float rMin = tMin, cone = coneStart, travelled = 0.0;
      for (uint skip = 0; ; skip++)
      {
         found = traceClosest(ro, d, rMin, PT_FAR, cone, spread, hit, hitT);
         if (!found)
            break;
         s = rtGetSurface(hit);
         if (skip == 8 || (s.flags & RT_MAT_TRANSLUCENT) == 0 || rnd(pix, smp, 4096 + bounce * 8 + skip) < s.alpha)
            break;
         travelled += hitT + 0.001;
         ro = hit.position + d * 0.001;
         rMin = 0.0;
         cone = hit.coneWidth;
      }
      hitT += travelled;
   }
   // Hair: the round strand's normal where this ray crossed it (a triangle
   // ribbon's hit lies inside it).
   if (found && (s.flags & RT_MAT_HAIR) != 0)
   {
      s.N = rtHairViewNormal(s.N, s.T, V, s.fibreOffset);
      s.Ng = s.N;
   }

   // Water on the way: its surface, met before what the ray hit. From the
   // eye itself: the near range a camera ray skips is the weapon's, and the
   // water's surface can be right there (a swimmer's, looking up or down).
   float tw;
   float3 wn;
   const int water = traceWater(o, d, bounce == 0 ? 0.0 : tMin, found ? hitT : PT_FAR, tw, wn);
   // The camera ray's own stretch: light scattered toward the camera on
   // it, or over the raster's sky, how much to dim it.
   if (bounce == 0)
   {
      const bool sky = !found && water < 0 && !lensView;
      const float3 g = godRayLight(o, d, water >= 0 ? tw : (found ? hitT : PT_FAR), inWater, sky, pix, smp);
      if (sky)
         skyShade = g.x;
      else
         scatter = w * g;
   }
   // Under water, the stretch travelled dims the light behind it and
   // adds the water's own colour.
   if (inWater >= 0)
   {
      const float seg = water >= 0 ? tw : (found ? hitT : PT_FAR);
      const float clear = waterClear(inWater, seg);
      // The water glows by the light reaching it from above, so less the
      // deeper the stretch goes: lighter toward the surface, darker down.
      // Its colour by that depth too (the body's ramp), not by how far the
      // ray went: far off it fades to the one colour, not to a dark wall.
      float level, depth;
      waterLevel(inWater, o.xy, level, depth);
      const float below = max(level - (o.z + d.z * min(seg, 20.0) * 0.5), 0.0);
      const float3 lit = waterClear3(inWater, below + waterSurf[inWater].z);
      rad += thr * (1.0 - clear) * clampLight(waterGlow(inWater, below) * lit, bounce);
      thr *= waterClear3(inWater, seg);
      if (!found && water < 0)
         return false;                                    // into the deep
   }

   // What the ray met, lit below in one place (each place that lights
   // is inlined whole, shadow rays and all): water, foam on it, or a
   // surface.
   RTSurface sh;                  // the surface lit
   bool lit = true;               // by the sun and the lights
   float3 own = 0;                // its own light
   int which = 0;                 // directLight's part (debug)
   bool entering = false;
   if (water >= 0)
   {
      // A mirror-smooth surface, a little rippled: the sun's glint, then
      // reflect or refract by Fresnel (Schlick, water's 0.02), scaled by
      // the body's reflectivity.
      sh = (RTSurface)0;
      sh.P = o + d * tw;
      // Facing the ray: from above, entering; from below, leaving.
      entering = dot(d, wn) < 0.0;
      sh.Ng = entering ? wn : -wn;
      const float3 rn = waterNormal(water, sh.P, wn, coneStart + tw * spread);
      sh.N = entering ? rn : -rn;
      // Never facing away from the ray.
      if (dot(sh.N, d) > 0.0)
         sh.N = normalize(sh.N - d * (dot(sh.N, d) + 1e-3));
      sh.roughness = 0.08;
      sh.ao = 1.0;
      sh.valid = true;
      lit = entering;
      float3 albedo = waterColor[water].rgb;
      // Foam near the shore, from above: light added to the surface, as
      // the raster's water adds it; the water under it stays clear.
      if (entering)
      {
         // How deep the water is there, straight down to what the ray meets under it.
         const float under = found ? (hitT - tw) * max(-d.z, 0.0) : 1.0e6;
         own += waterFoam(water, sh.P, under, rn.xy - wn.xy, coneStart + tw * spread);
         // The sun's glint as the raster's water draws it: a broad Blinn
         // lobe on the rippled normal, added as it is, bright enough to
         // bloom (the sun's own small disc alone only sparkles here and
         // there), less in the shallowest water, none in shadow.
         const float4 spec = waterSpec[water];
         if (bounce == 0 && spec.w > 0.0 && any(sunColor > 0.0))
         {
            const float3 H = normalize(sunDir - d);
            const float glint = pow(saturate(dot(rn, H)), spec.w) * saturate(under / 0.5);
            if (glint > 1e-3 && (sunShadows == 0 || ptVisible(sh.P + wn * 0.02, sunDir, PT_FAR, rtLocalShadowMask(sunDir))))
               own += spec.rgb * glint;
         }
      }
      if (bounce == 0)
      {
         fogClear = sceneFog(o, sh.P);
         firstAlbedo += albedo;
         firstHits += 1.0;
         firstGuide += float4(sh.N, tw);
         firstWater = true;
      }
   }
   else if (!found)
   {
      if (bounce == 0)
      {
         primaryMiss = true;
         if (lensView)
            rad += thr * skyRadiance(d);
      }
      else
         rad += thr * clampLight(bounceSky(d), bounce);
      return false;
   }
   else
   {
      // Both sides (open meshes, planes from below). Not grass: its normals
      // point up whichever way a card faces, so it lights as the ground; the
      // rays that rise to meet it on a slope above the eye would turn them
      // down, and the grass went dark along the camera's horizon.
      // The terrain by the face the ray met: its smooth normals lean past
      // the triangles' own on a brow (the bank where a beach drops to the
      // water), and a grazing ray from afar meeting such a slope from above
      // was taken for one from below: its normal turned into the ground,
      // shadowed, a black line along the brow that shrank as the camera
      // came closer. There the normal only turns toward the ray.
      const bool terrain = (s.flags & RT_MAT_TERRAIN) != 0;
      if (terrain ? !hit.frontFace : (dot(s.Ng, d) > 0.0 && (s.flags & RT_MAT_GROUND_COVER) == 0))
      {
         s.Ng = -s.Ng;
         s.N = -s.N;
      }
      if (terrain && dot(s.Ng, d) > 0.0)
         s.Ng = normalize(s.Ng - d * (dot(s.Ng, d) + 1e-3));
      if (dot(s.N, d) > 0.0)
         s.N = normalize(s.N - d * (dot(s.N, d) + 1e-3));
      if (bounce == 0)
      {
         fogClear = sceneFog(o, s.P);
         firstAlbedo += s.baseColor;
         firstHits += 1.0;
         firstGuide += float4(s.N, hitT);
      }
#ifdef PT_CACHE_UPDATE
      // The face the ray met (Ng, turned toward it above): the query looks
      // it up by the same.
      ptVertexP = s.P;
      ptVertexN = s.Ng;
      ptVertexCached = (s.flags & RT_MAT_HAIR) == 0;
#endif
      sh = s;
      own = s.emission;
      if (bounce == 0 && ptDebug > 0)
      {
         // One part of the shading alone, unfogged, no bounces: grey,
         // plain, lit by one part; or what the surface is.
         sh.baseColor = 0.5;
         sh.metalness = 0.0;
         sh.ao = 1.0;
         own = 0;
         lit = ptDebug <= 3;
         which = ptDebug;
      }
   }

#ifdef PT_DEFER_LIGHT
   // The light pass lights it.
   const bool debugView = bounce == 0 && ptDebug > 0 && water < 0;
   ptSaveLight(pix, bounce, lit ? (debugView ? 2u : 1u) : 0u, which, sh, V, thr, own);
   const float3 light = 0;
#else
   const float3 light = lit ? directLight(sh, V, pix, smp, dim + 8, which) : 0;
#endif
   if (bounce == 0 && ptDebug > 0 && water < 0)
   {
      if (ptDebug >= 11 && ptDebug <= 13)
         rad = ptCacheDebug(s, (uint)ptDebug);
      else if (ptDebug <= 3)
         rad = light;
      else if (ptDebug == 4)
         rad = rtToLinear(s.baseColor);
      else if (ptDebug == 5)
         rad = rtToLinear(s.N * 0.5 + 0.5);
      else
         rad = s.ao;
      fogClear = 1.0;
      scatter = 0;
      return false;
   }
#ifndef PT_DEFER_LIGHT
   if (lit)
      rad += thr * clampLight(own + light, bounce);
#endif
   if (water >= 0)
   {
      if (bounce == maxBounces)
         return false;
      // Ripples: the normal tipped a little by a GGX half-vector.
      float3 t, b;
      basis(sh.N, t, b);
      const float a = 0.12;
      const float u1 = rnd(pix, smp, dim + 1), u2 = rnd(pix, smp, dim + 2);
      const float ct = sqrt((1.0 - u1) / (1.0 + (a * a - 1.0) * u1));
      const float st = sqrt(max(1.0 - ct * ct, 0.0));
      const float phi = 2.0 * RT_PI * u2;
      const float3 H = normalize(t * (st * cos(phi)) + b * (st * sin(phi)) + sh.N * ct);
      const float cosI = saturate(dot(V, H));
      const float eta = entering ? 1.0 / 1.33 : 1.33;
      const float3 R = refract(d, H, eta);
      const bool total = dot(R, R) < 1e-6;
      // The raster's Fresnel: its bias and power, times reflectivity.
      // And as the raster scales it, by how murky the water is along the
      // ray (its fog over the stretch down to what lies under it): clear
      // shallows reflect little, so the waterline melts into the sand
      // rather than a film of water mirroring the sky in a hard white cut.
      const float murk = entering && found ? 1.0 - waterClear(water, hitT - tw) : 1.0;
      const float F = total ? 1.0 : saturate((waterOptics[water].x + (1.0 - waterOptics[water].x) *
                                              pow(1.0 - cosI, waterOptics[water].y)) * waterSurf[water].w * murk);
      float3 next;
      if (rnd(pix, smp, dim) < F)
      {
         // Off the wave; failing that the ripple, then the flat surface: at
         // a grazing look a steep wave (the FFT ocean's) can turn even the
         // ripple's reflection under the water, where it lit the floor as
         // air: black specks across the sea.
         next = reflect(d, H);
         if (dot(next, sh.Ng) <= 0.0)
            next = reflect(d, sh.N);
         if (dot(next, sh.Ng) <= 0.0)
            next = reflect(d, sh.Ng);
         nglos++;
      }
      else
      {
         next = normalize(R);
         if (dot(next, sh.Ng) >= 0.0)
            next = normalize(refract(d, sh.N, eta));
         bool through = true;
         if (dot(next, sh.Ng) >= 0.0 || any(isnan(next)))
         {
            // Through the flat surface, or off it where it can't pass
            // (from below, past the critical angle).
            const float3 g = refract(d, sh.Ng, eta);
            through = dot(g, g) > 1e-6;
            next = through ? normalize(g) : reflect(d, sh.Ng);
         }
         // Through the surface: into the water, or out of it.
         if (through)
            inWater = entering ? water : -1;
      }
      if (nglos > (uint)tracing.z)
         return false;
      coneStart = 0.0;
      spread = 0.5 * spread + a;
      diffuseRay = false;
      o = sh.P + sh.Ng * (dot(next, sh.Ng) > 0.0 ? 0.002 : -0.002);
      d = next;
      tMin = 0.0;
      return true;
   }

   if (bounce == maxBounces)
      return false;

   // Past cacheBounce, the light this point's diffuse lobe would gather
   // comes from the GI volume's probes, which hold it all (sky and
   // bounces) already averaged; leaves add what they let through from
   // behind. Where the volume covers the point only partly, as often.
   bool cached = false;
   if (giEnabled != 0 && cacheBounce > 0 && bounce >= (uint)cacheBounce && inWater < 0 && (s.flags & RT_MAT_HAIR) == 0)
   {
      const float4 vol = giSampleVolume(s.P, s.N, V);
      if (vol.a > 0.0 && rnd(pix, smp, dim + 5) < vol.a)
      {
         float3 e = vol.rgb;
         if (foliage > 0.0 && isFoliage(s))
            e += foliage * giSampleVolume(s.P, -s.N, V).rgb;
         const float3 f0c = lerp(0.04, max(rtToLinear(s.baseColor), 0.04), s.metalness);
         rad += thr * clampLight(s.baseColor * s.ao * (1.0 - s.metalness) * (1.0 - f0c) * e, bounce);
         cached = true;
      }
   }
   // The radiance cache, the same way: the cell's average is the light
   // reaching the surface (the update pass's samples of it), lit by the
   // surface's own diffuse colour, so texture detail stays. Only where the
   // path's cone covers cacheFootprint cells: nearer hits (corners, the
   // foot of a wall) trace on, where a cell's light would leak. Read at a
   // point jittered within the surface's plane, so neighbouring cells
   // blend instead of showing as blocks.
   if (!cached && ptCache != 0 && bounce >= 1 && inWater < 0 && (s.flags & RT_MAT_HAIR) == 0)
   {
      uint level;
      if (hit.coneWidth >= cacheFootprint * hcCellSize(s.P, level))
      {
         const float3 j = float3(rnd(pix, smp, dim + 5), rnd(pix, smp, dim + 6), rnd(pix, smp, dim + 7)) - 0.5;
         float3 e;
         uint n;
         if (hcGetJittered(s.P, s.Ng, j, e, n) && n >= (uint)max(cacheMinSamples, 1))
         {
            float3 back;
            uint nb;
            if (foliage > 0.0 && isFoliage(s) && hcGetJittered(s.P, -s.Ng, j, back, nb))
               e += foliage * back;
            const float3 f0c = lerp(0.04, max(rtToLinear(s.baseColor), 0.04), s.metalness);
            rad += thr * clampLight(s.baseColor * s.ao * (1.0 - s.metalness) * (1.0 - f0c) * e, bounce);
            cached = true;
         }
      }
   }

   // Hair: the next direction by the fibre's scattering (any side of it).
   // Its bounces count as neither diffuse nor glossy: light finds its way
   // through fur over many of them, which those limits would cut short.
   if (s.flags & RT_MAT_HAIR)
   {
      const RTHair H = rtHairParams(s.baseColor, s.roughness, s.metalness);
      float3 L;
      float pdf;
      const float4 u = float4(rnd(pix, smp, dim), rnd(pix, smp, dim + 1), rnd(pix, smp, dim + 2), rnd(pix, smp, dim + 4));
      const float3 f = rtHairSample(H, s.N, s.T, V, u, L, pdf);
      if (!(pdf > 1e-6) || all(f <= 0.0))
         return false;
      thr *= f / pdf;
      if (bounce >= 2)
      {
         const float q = clamp(max(thr.x, max(thr.y, thr.z)), 0.05, 0.95);
         if (rnd(pix, smp, dim + 3) > q)
            return false;
         thr /= q;
      }
      coneStart = hit.coneWidth;
      spread += 0.3;
      diffuseRay = false;
      o = s.P + L * PT_HAIR_OFFSET;
      d = normalize(L);
      tMin = 0.0;
      return true;
   }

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
   if (cached && !spec)
      return false;     // the diffuse lobe's light is in already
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
         return false;
      const float pdfT = (1.0 - pSpec) * pThrough * cosT / RT_PI;
      thr *= foliage * s.baseColor * s.ao * (1.0 - s.metalness) / RT_PI * (cosT / pdfT);
      ndiff++;
      if (ndiff > (uint)tracing.y)
         return false;
      if (bounce >= 2)
      {
         const float q = clamp(max(thr.x, max(thr.y, thr.z)), 0.05, 0.95);
         if (rnd(pix, smp, dim + 3) > q)
            return false;
         thr /= q;
      }
      coneStart = hit.coneWidth;
      spread = 0.5;
      diffuseRay = true;
#ifdef PT_CACHE_UPDATE
      ptVertexCached = false;   // the light from behind the leaf
#endif
      o = s.P - s.Ng * (0.002 + hitT * 1e-4);
      d = normalize(L);
      tMin = 0.0;
      return true;
   }
   const float NdotL = dot(s.N, L);
   if (NdotL <= 0.0 || dot(s.Ng, L) <= 0.0)
      return false;
   const float3 H = normalize(V + L);
   const float NdotV = clamp(dot(s.N, V), 1e-3, 1.0);
   const float NdotH = saturate(dot(s.N, H));
   const float HdotV = saturate(dot(H, V));
   const float pdf = cached ? pSpec * pdfGGX(NdotH, HdotV, a)
                            : (1.0 - pSpec) * (1.0 - pThrough) * NdotL / RT_PI + pSpec * pdfGGX(NdotH, HdotV, a);
   if (pdf <= 1e-6)
      return false;
   // The surface's reflectance: Lambert (the raster's diffuse colour,
   // its ambient occlusion) and GGX.
   const float3 F = rtF_Schlick(f0, HdotV);
   const float3 f = (cached ? 0.0 : s.baseColor * s.ao * (1.0 - s.metalness) * (1.0 - F) / RT_PI) +
                    F * (rtD_GGX(NdotH, a) * rtV_SmithGGXCorrelated(NdotV, NdotL, a));
   thr *= f * (NdotL / pdf);
   if (spec)
      nglos++;
   else
      ndiff++;
   if (ndiff > (uint)tracing.y || nglos > (uint)tracing.z)
      return false;
   if (bounce >= 2)
   {
      // Russian roulette: dim paths end early, the rest weigh more.
      const float q = clamp(max(thr.x, max(thr.y, thr.z)), 0.05, 0.95);
      if (rnd(pix, smp, dim + 3) > q)
         return false;
      thr /= q;
   }
   // The cone widens with the lobe: texture detail fades on blurry
   // bounces as it would in the raster's mips.
   coneStart = hit.coneWidth;
   spread = spec ? spread + a : 0.5;
   diffuseRay = !spec;
   o = s.P + s.Ng * (0.002 + hitT * 1e-4);
   d = normalize(L);
   tMin = 0.0;
   return true;
}

bool ptBounce(inout PTPath p, uint bounce, uint pix, uint smp)
{
   return ptBounceBody(bounce, pix, smp, p.o, p.d, p.tMin, p.coneStart, p.spread, p.thr, p.rad, p.w,
                       p.ndiff, p.nglos, p.inWater, p.primaryMiss, p.diffuseRay, p.fogClear, p.scatter, p.skyShade,
                       p.albedo, p.albedoHits, p.guide, p.firstWater);
}

// A finished path's light into the sums of the pixel's samples.
void ptFinish(PTPath p, inout float3 sum, inout float weightSum)
{
   float3 rad = p.rad;
   if (any(isnan(rad)) || any(isinf(rad)))
      rad = 0;                                        // a NaN would never wash out
   if (p.primaryMiss && proj.x == PT_VIEW)
   {
      // The raster's sky shows there, dimmed where the air on the way
      // is in shadow (coverage, no colour).
      weightSum += p.skyShade;
      return;
   }
   // God rays too: a NaN there reached the screen, and the bloom spread it
   // into blocks.
   float3 scatter = p.scatter;
   if (any(isnan(scatter)) || any(isinf(scatter)))
      scatter = 0;
   sum += lerp(fogColor * p.w, rad, p.fogClear) + scatter;
   weightSum += 1.0;
}

// The pixel a thread traces, and its samples so far and the first sample
// index this frame. Rotating pixels: this frame's pixel of the thread's
// block, and the samples it has (a pixel's own: it has had a turn every
// scale^2 frames). Otherwise its own count (kept by reprojection as the
// camera moves; the caller reads it), and sample indices from the frame's,
// so they move on even where a moved pixel's history stays capped.
bool ptPixel(inout uint2 id, out int2 tp, out uint pix, out float done, out uint smpBase)
{
   done = 0.0;
   smpBase = (uint)sampleBase;
   tp = 0;
   pix = 0;
   if (rotateScale > 1)
   {
      const uint area = (uint)(rotateScale * rotateScale);
      id = id * (uint)rotateScale + rotateOffset((uint)rotateFrame % area, (uint)rotateScale);
      done = float(((uint)rotateFrame / area) * samplesNow);
      smpBase = (uint)done;
   }
   if (!inViewport(id))
      return false;
   tp = texel(id);
   pix = id.y * (uint)viewport.z + id.x;
   return true;
}

// count more samples into a pixel's averages, which held done: their light
// (sum) and coverage (weightSum), and their first hits' base colour, normal
// and distance (albedoHits of them met something).
void ptStore(uint2 id, int2 tp, float done, float count, float3 sum, float weightSum,
             float3 albedoSum, float albedoHits, float4 guideSum, float nearHits, float waterHits)
{
   // On water, while its waves move: only the last few samples, so the
   // picture moves with them rather than averaging them flat (the rest of
   // the view gathers on).
   float keep = 1.0;
   const bool onWater = rotateScale <= 1 && countTex[tp].w >= 0.5;
   // The rest has all its samples: it stays as it is.
   if (waterOnly != 0 && done > 0 && !onWater)
      return;
   if (waterHistory > 0 && onWater && done > float(waterHistory))
   {
      keep = float(waterHistory) / done;
      done = float(waterHistory);
   }
   // The average over all samples (those that met nothing add only what the
   // air scattered, over the raster's sky), so premultiplied by how many met
   // something, which .a counts: the resolve's alpha.
   float4 prev = done > 0 ? accumTex[tp] : float4(0, 0, 0, 0);
   prev.a *= keep;
   const float n = prev.a + weightSum;
   accumTex[tp] = float4((prev.rgb * done + sum) / max(done + count, 1.0), n);
   if (rotateScale <= 1)
   {
      // The raster's linear depth (of the far plane) at this traced pixel's
      // centre: what the next reprojection checks its history by.
      const int2 fp = clamp(int2(fullViewport.xy) + int2((float2(id) + 0.5) * float(rasterScale)),
                            int2(fullViewport.xy), int2(fullViewport.xy + fullViewport.zw) - 1);
      const float depth = gbufferDepth(deferredTex.Load(int3(fp, 0)));
      // z: the share of the samples whose first hit was within reach of the
      // eye (PT_VIEW_REACH: the weapon and arms), for the reprojection.
      // w: the share whose first hit was water (its history is kept short
      // while the waves move).
      const float2 prevShares = done > 0 ? countTex[tp].zw : float2(0, 0);
      countTex[tp] = float4(done + count, isSky(depth) ? -1.0 : depth,
                            (prevShares * done + float2(nearHits, waterHits)) / max(done + count, 1.0));
   }
   // The base colour the first hits meet is averaged like the light: the
   // filter divides the average light by it and multiplies it back, so one
   // sample's (a grass blade's, over ground) would leave its pixel off by
   // their ratio, and the blur spreads that into blotches. So are the
   // normal and distance the filter's edges follow: one sample's would match
   // none of its neighbours where thin things (grass) cross. .a counts the
   // hits averaged; the guide's average shares it (its normal renormalised),
   // distance -1 where none has met anything yet.
   float4 prevAlbedo = done > 0 ? albedoTex[tp] : float4(0, 0, 0, 0);
   prevAlbedo.a *= keep;
   const float hits = prevAlbedo.a + albedoHits;
   if (hits > 0.0)
   {
      const float4 prevGuide = prevAlbedo.a > 0.0 ? guideTex[tp] : float4(0, 0, 0, 0);
      const float4 g = (prevGuide * prevAlbedo.a + guideSum) / hits;
      guideTex[tp] = float4(normalize(g.xyz + float3(0, 0, 1e-6)), g.w);
      albedoTex[tp] = float4((prevAlbedo.rgb * prevAlbedo.a + albedoSum) / hits, hits);
   }
   else
   {
      guideTex[tp] = float4(0, 0, 0, -1);
      albedoTex[tp] = float4(1, 1, 1, 0);
   }
}

#ifdef PT_CACHE_UPDATE

// The radiance cache's update pass ($RTPathTrace::cache "hash", RTHashCache):
// one path from one pixel of each cacheStride square block, a different
// pixel each frame, traced to its end as the trace's paths are. Where it
// left a surface on its diffuse lobe, the light that came back along that
// ray is a sample of the light reaching the surface, weighted by the cosine
// as the lobe draws its rays. That light is what the path gathered by its
// end, less what it had before the ray, over the path's throughput along
// the ray (every light after it is scaled by that). It goes into the
// surface's cell, which the query reads as what the diffuse lobe there
// would gather.
uniform int cacheStride;
uniform int cacheFrame;

/// The most surfaces a path adds to the cache.
#define PT_CACHE_VERTICES 8

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint stride = (uint)max(cacheStride, 1);
   const uint pick = hcMix((id.y * 65521u + id.x) ^ ((uint)cacheFrame * 0x9E3779B9u)) % (stride * stride);
   const uint2 px = id.xy * stride + uint2(pick % stride, pick / stride);
   if (!inViewport(px))
      return;
   const uint pix = px.y * (uint)viewport.z + px.x;
   // Sample indices of their own, apart from the trace's.
   const uint smp = 0x10000000u + (uint)cacheFrame;
   PTPath p = ptCamera(px, pix, smp);

   float3 vertexP[PT_CACHE_VERTICES];
   float3 vertexN[PT_CACHE_VERTICES];
   float3 radBefore[PT_CACHE_VERTICES];
   float3 thrAlong[PT_CACHE_VERTICES];
   uint n = 0;
   for (uint bounce = 0; bounce <= (uint)tracing.x; bounce++)
   {
      if (!ptBounce(p, bounce, pix, smp))
         break;
      if (n < PT_CACHE_VERTICES && ptVertexCached && p.diffuseRay)
      {
         vertexP[n] = ptVertexP;
         vertexN[n] = ptVertexN;
         radBefore[n] = p.rad;
         thrAlong[n] = p.thr;
         n++;
      }
   }
   const float3 radEnd = p.rad;
   if (!all(isfinite(radEnd)))
      return;
   for (uint i = 0; i < n; i++)
   {
      // A channel the surface barely passes on can't be divided back out.
      if (any(thrAlong[i] < 1e-4))
         continue;
      hcAdd(vertexP[i], vertexN[i], (radEnd - radBefore[i]) / thrAlong[i], rnd(pix, smp, 4000 + i));
   }
}

#elif !defined(PT_STAGE)

// The whole path tracer in one kernel: each thread its pixel's samples, each
// path to its end.
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   int2 tp;
   uint pix, smpBase;
   float done;
   if (!ptPixel(id.xy, tp, pix, done, smpBase))
      return;
   if (rotateScale <= 1 && samplesDone > 0)
      done = countTex[tp].x;

   float3 sum = 0;
   float weightSum = 0;
   float3 albedoSum = 0;
   float albedoHits = 0;
   float4 guideSum = 0;
   float nearHits = 0, waterHits = 0;
   for (int k = 0; k < samplesNow; k++)
   {
      const uint smp = smpBase + (uint)k;
      PTPath p = ptCamera(id.xy, pix, smp);
      for (uint bounce = 0; bounce <= (uint)tracing.x; bounce++)
      {
         if (!ptBounce(p, bounce, pix, smp))
            break;
      }
      ptFinish(p, sum, weightSum);
      albedoSum += p.albedo;
      albedoHits += p.albedoHits;
      guideSum += p.guide;
      nearHits += (p.albedoHits > 0.0 && p.guide.w < PT_VIEW_REACH) ? 1.0 : 0.0;
      waterHits += p.firstWater ? 1.0 : 0.0;
   }
   ptStore(id.xy, tp, done, (float)samplesNow, sum, weightSum, albedoSum, albedoHits, guideSum, nearHits, waterHits);
}

#else

// The path tracer in passes ($RTPathTrace::split): for each sample, the
// camera rays (PT_STAGE 1), each bounce (2, ptBounceNow) and its lighting
// by the sun and the lights (4), then the light into the averages (3).
// One kernel holding a whole path, its state live across every trace,
// needs so many registers that few threads run at once, and ray tracing
// waits on memory most of the time; these each hold one step, the paths
// kept between them in a storage buffer.
PTPath ptLoadPath(uint pix, bool firstHit)
{
   PTPath p = (PTPath)0;
   const float4 v3 = ptLoad(pix, 3);
   const uint flags = asuint(v3.z);
   p.alive = (flags & 1u) != 0;
   if (!p.alive && !firstHit)
      return p;
   p.primaryMiss = (flags & 2u) != 0;
   p.diffuseRay = (flags & 4u) != 0;
   p.ndiff = (flags >> 8) & 0xFFu;
   p.nglos = (flags >> 16) & 0xFFu;
   p.inWater = int(flags >> 24) - 1;
   p.firstWater = (flags & 8u) != 0;
   const float4 scatter = ptUnpack4h(v3.xy);
   p.scatter = scatter.rgb;
   p.skyShade = scatter.w;
   float4 v = ptLoad(pix, 0);
   p.o = v.xyz;
   p.tMin = v.w;
   v = ptLoad(pix, 1);
   p.d = ptUnOct(v.xy);
   p.coneStart = v.z;
   p.spread = v.w;
   v = ptLoad(pix, 2);
   const float4 thr = ptUnpack4h(v.xy), rad = ptUnpack4h(v.zw);
   p.thr = thr.rgb;
   p.w = thr.w;
   p.rad = rad.rgb;
   p.fogClear = rad.w;
   if (firstHit)
   {
      v = ptLoad(pix, 4);
      const float4 albedo = ptUnpack4h(v.xy);
      p.albedo = albedo.rgb;
      p.albedoHits = albedo.w;
      // (The normals' sum, kept as its direction: about that times the hits.)
      p.guide = float4(ptUnpackDir(v.z) * p.albedoHits, v.w);
   }
   return p;
}

// Its state, in five of the buffer's eight slots per pixel (the light
// record has the other three): halves for colours, the direction in two
// full floats.
void ptSavePath(uint pix, PTPath p, bool firstHit)
{
   ptSave(pix, 0, float4(p.o, p.tMin));
   ptSave(pix, 1, float4(ptOct(p.d), p.coneStart, p.spread));
   ptSave(pix, 2, float4(ptPack4h(p.thr, p.w), ptPack4h(p.rad, p.fogClear)));
   const uint flags = (p.alive ? 1u : 0u) | (p.primaryMiss ? 2u : 0u) | (p.diffuseRay ? 4u : 0u) | (p.firstWater ? 8u : 0u) | (min(p.ndiff, 255u) << 8) |
                      (min(p.nglos, 255u) << 16) | (uint(p.inWater + 1) << 24);
   ptSave(pix, 3, float4(ptPack4h(p.scatter, p.skyShade), asfloat(flags), 0));
   if (firstHit)
      ptSave(pix, 4, float4(ptPack4h(p.albedo, p.albedoHits), ptPackDir(p.guide.xyz), p.guide.w));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   int2 tp;
   uint pix, smpBase;
   float done;
   if (!ptPixel(id.xy, tp, pix, done, smpBase))
      return;
   const uint smp = smpBase + (uint)ptSample;
#if PT_STAGE == 1
   ptSavePath(pix, ptCamera(id.xy, pix, smp), true);
   ptSave(pix, 5, 0);                                   // no light record yet
#elif PT_STAGE == 2
   PTPath p = ptLoadPath(pix, false);
   if (!p.alive)
      return;
   p.alive = ptBounce(p, (uint)ptBounceNow, pix, smp);
   ptSavePath(pix, p, ptBounceNow == 0);
#elif PT_STAGE == 4
   // The sun and the lights at what this bounce met, if it met something
   // to light.
   const float4 r0 = ptLoad(pix, 5);
   const uint bits = asuint(r0.w);
   const uint mode = bits & 3u;
   if (mode == 0 || (bits >> 8) != (uint)ptBounceNow + 1u)
      return;
   const float4 r1 = ptLoad(pix, 6), r2 = ptLoad(pix, 7);
   RTSurface s = (RTSurface)0;
   s.P = r0.xyz;
   s.N = ptUnpackDir(r1.x);
   s.Ng = ptUnpackDir(r1.y);
   const float2 rm = ptUnpack2(r1.w);
   s.roughness = rm.x;
   s.metalness = rm.y;
   const float4 base = ptUnpack4b(r2.w);
   s.baseColor = base.rgb;
   s.ao = base.w;
   s.flags = (bits & 32u) != 0 ? RT_MAT_ALPHA_TEST : 0u;
   if (bits & 64u)
   {
      s.flags = RT_MAT_HAIR;
      s.T = s.Ng;
      s.Ng = s.N;
   }
   if (bits & 128u)
   {
      s.flags = RT_MAT_SKIN;
      s.sss = s.metalness;
      s.metalness = 0.0;
   }
   s.alpha = 1.0;
   s.valid = true;
   const float4 thrOwn = ptUnpack4h(r2.xy);
   const float3 own = float3(thrOwn.w, ptUnpack2(r2.z));
   const uint bounce = (uint)ptBounceNow;
   ptSkipCover = bounce >= 2;
   const float3 light = directLight(s, ptUnpackDir(r1.z), pix, smp, 32 + bounce * 16 + 8, int((bits >> 2) & 7u));
   float4 v = ptLoad(pix, 2);
   float4 rad = ptUnpack4h(v.zw);
   rad.rgb = mode == 2 ? light : rad.rgb + thrOwn.rgb * clampLight(own + light, bounce);
   v.zw = ptPack4h(rad.rgb, rad.w);
   ptSave(pix, 2, v);
#else
   // The samples the pixel holds: the frame's earlier ones are in already.
   if (rotateScale > 1)
      done += (float)ptSample;
   else if (ptSample > 0 || samplesDone > 0)
      done = countTex[tp].x;
   const PTPath p = ptLoadPath(pix, true);
   float3 sum = 0;
   float weightSum = 0;
   ptFinish(p, sum, weightSum);
   ptStore(id.xy, tp, done, 1.0, sum, weightSum, p.albedo, p.albedoHits, p.guide,
           (p.albedoHits > 0.0 && p.guide.w < PT_VIEW_REACH) ? 1.0 : 0.0, p.firstWater ? 1.0 : 0.0);
#endif
}

#endif
