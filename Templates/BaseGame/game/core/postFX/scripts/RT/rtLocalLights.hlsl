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

// Point and spot lights at ray hits (RTLocalLights in the engine): the
// lights nearest the camera that reach the traced area, shaded as the
// deferred light shaders shade them, each with a shadow ray when it casts
// shadows. Include after rtScene.hlsl and the rtScene acceleration
// structure.

#ifndef _RTLOCALLIGHTS_HLSL_
#define _RTLOCALLIGHTS_HLSL_

#define RT_MAX_LIGHTS 32
uniform int rtLightCount;
uniform float4 rtLightPos[RT_MAX_LIGHTS];    // xyz, radius
uniform float4 rtLightColor[RT_MAX_LIGHTS];  // colour times intensity, w casts shadows
uniform float4 rtLightDir[RT_MAX_LIGHTS];    // spot direction, w 1 for a spot
uniform float4 rtLightSpot[RT_MAX_LIGHTS];   // cos of the outer half angle, inner minus outer, cookie's bindless index or -1,
                                             // a point cookie's layout (0 cube, 1 paraboloid atlas, 2 with the back mirrored)
// A spot's world to light projection (rows x, y and w), or a point light's
// world to light rotation (rows x, y and z).
uniform float4 rtLightCookieX[RT_MAX_LIGHTS];
uniform float4 rtLightCookieY[RT_MAX_LIGHTS];
uniform float4 rtLightCookieW[RT_MAX_LIGHTS];

// The device's bindless cube maps (GFXDevice::getBindlessIndex), for point
// lights' cookies.
TextureCube rtCubes[] : register(t1, space2);

bool rtLightVisible(float3 origin, float3 toLight, float dist)
{
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = toLight;
   ray.TMin = 0.0;
   ray.TMax = max(dist - 0.05, 0.0);
   RTTraceHit h;
#if defined(RT_LOCAL_SHADOW_ALL)
   // Everything shadows, as from the sun: grass too, and blended surfaces
   // by their alpha (a seed that differs every sample).
   rtTranslucentShadowSeed = (asuint(origin.x) * 73856093u ^ asuint(origin.y) * 19349663u ^
                              asuint(origin.z) * 83492791u ^ asuint(toLight.x) * 2654435761u) | 1u;
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, rtTerrainMask(toLight), ray, h);
   rtTranslucentShadowSeed = 0;
#else
   RT_TRACE_ANY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, rtLocalShadowMask(toLight), ray, h);
#endif
   return !h.hit;
}

// A spot light's cookie at P, as spotLightP applies it: the light's colour
// times the cookie, times its brightest channel.
float3 rtSpotCookie(int i, float3 P)
{
   const float4 p = float4(P, 1.0);
   const float w = dot(rtLightCookieW[i], p);
   const float2 uv = float2(dot(rtLightCookieX[i], p), dot(rtLightCookieY[i], p)) / max(w, 1e-4) * 0.5 + 0.5;
   const float3 cookie = rtTextures[NonUniformResourceIndex((uint)rtLightSpot[i].z)].SampleLevel(RT_SAMPLER, uv, 0).rgb;
   return cookie * max(cookie.r, max(cookie.g, cookie.b));
}

// A point light's cookie at P, as pointLightP applies it: a cube map, or a
// front and back paraboloid atlas (pointLightP's decodeShadowCoord).
float3 rtPointCookie(int i, float3 P)
{
   const float3 d = P - rtLightPos[i].xyz;
   const float3 dir = float3(dot(rtLightCookieX[i].xyz, d), dot(rtLightCookieY[i].xyz, d), dot(rtLightCookieW[i].xyz, d));
   const uint idx = (uint)rtLightSpot[i].z;
   float3 cookie;
   if (rtLightSpot[i].w < 0.5)
      cookie = rtCubes[NonUniformResourceIndex(idx)].SampleLevel(RT_SAMPLER, dir, 0).rgb;
   else
   {
      float3 v = normalize(dir).xzy;
      const bool back = v.z < 0.0;
      if (back)
      {
         v.z = -v.z;
         if (rtLightSpot[i].w > 1.5)
            v.x = -v.x;
      }
      float2 uv = float2(v.x / (2.0 * (1.0 + v.z)) + 0.5, 1.0 - (v.y / (2.0 * (1.0 + v.z)) + 0.5));
      uv = uv * 0.95 + 0.025;
      uv.x = (uv.x + (back ? 1.0 : 0.0)) * 0.5;
      cookie = rtTextures[NonUniformResourceIndex(idx)].SampleLevel(RT_SAMPLER, uv, 0).rgb;
   }
   return cookie * max(cookie.r, max(cookie.g, cookie.b));
}

// Light i's light leaving surface s toward V, as pointLightP and spotLightP
// compute it (lighting.hlsl's getDistanceAtt and getSpotAngleAtt), with its
// cookie, before its shadow: false if it adds none. through: how much light
// a leaf lets through from behind (0 none). The shadow ray to test, if
// shadowed: from origin along Ln for dist.
bool rtLocalLight(int i, RTSurface s, float3 V, float through, out float3 light, out bool shadowed,
                  out float3 origin, out float3 Ln, out float dist)
{
   light = 0;
   shadowed = false;
   origin = s.P;
   Ln = float3(0, 0, 1);
   dist = 0.0;
   const float4 pos = rtLightPos[i];
   const float3 L = pos.xyz - s.P;
   const float sqrDist = dot(L, L);
   const float sqrRadius = pos.w * pos.w;
   if (sqrDist >= sqrRadius)
      return false;
   dist = sqrt(sqrDist);
   Ln = L / max(dist, 1e-4);
   const bool behind = dot(s.N, Ln) <= rtLitReach(s);
   if (behind && (through <= 0.0 || dot(s.Ng, Ln) >= 0.0))
      return false;
   const float f = saturate(1.0 - (sqrDist / sqrRadius) * (sqrDist / sqrRadius));
   float attenuation = f * f / max(sqrDist, 1e-4);
   if (rtLightDir[i].w > 0.5)
   {
      const float cd = max(dot(rtLightDir[i].xyz, -Ln), 0.0);
      const float a = saturate((cd - rtLightSpot[i].x / (cd * 1.001)) / rtLightSpot[i].y);
      attenuation *= a * a;
   }
   if (attenuation <= 0.0)
      return false;
   float4 color = rtLightColor[i];
   if (rtLightSpot[i].z >= 0.0)
   {
      color.rgb *= rtLightDir[i].w > 0.5 ? rtSpotCookie(i, s.P) : rtPointCookie(i, s.P);
      if (all(color.rgb <= 0.0))
         return false;
   }
   shadowed = color.w > 0.5;
   if (behind)
   {
      // Through a leaf, diffusely, as the path tracer takes the sun's.
      origin = s.P - s.Ng * 0.02;
      light = through * s.baseColor * s.ao * (1.0 - s.metalness) * (RT_PI * 0.5) * color.rgb *
              (attenuation * saturate(-dot(s.N, Ln)));
      return true;
   }
   origin = s.P + s.Ng * 0.02;
   light = rtDirectLight(s, V, Ln, color.rgb, attenuation, 1.0);
   return true;
}

/// Light i's radiance arriving at P (its colour, cookie, falloff and spot
/// cone; no shadow), for surfaces lit from every side (hair), which weigh it
/// by their own scattering. False when none arrives. As rtLocalLight, less
/// the surface: Ln toward the light, dist to it, shadowed when it casts.
bool rtLocalLightRadiance(int i, float3 P, out float3 radiance, out bool shadowed, out float3 Ln, out float dist)
{
   radiance = 0;
   shadowed = false;
   Ln = float3(0, 0, 1);
   dist = 0.0;
   const float4 pos = rtLightPos[i];
   const float3 L = pos.xyz - P;
   const float sqrDist = dot(L, L);
   const float sqrRadius = pos.w * pos.w;
   if (sqrDist >= sqrRadius)
      return false;
   dist = sqrt(sqrDist);
   Ln = L / max(dist, 1e-4);
   const float f = saturate(1.0 - (sqrDist / sqrRadius) * (sqrDist / sqrRadius));
   float attenuation = f * f / max(sqrDist, 1e-4);
   if (rtLightDir[i].w > 0.5)
   {
      const float cd = max(dot(rtLightDir[i].xyz, -Ln), 0.0);
      const float a = saturate((cd - rtLightSpot[i].x / (cd * 1.001)) / rtLightSpot[i].y);
      attenuation *= a * a;
   }
   if (attenuation <= 0.0)
      return false;
   float4 color = rtLightColor[i];
   if (rtLightSpot[i].z >= 0.0)
   {
      color.rgb *= rtLightDir[i].w > 0.5 ? rtSpotCookie(i, P) : rtPointCookie(i, P);
      if (all(color.rgb <= 0.0))
         return false;
   }
   shadowed = color.w > 0.5;
   radiance = color.rgb * attenuation;
   return true;
}

// All the lights' light leaving surface s toward V. One shadow ray site for
// them all: each place a shader traces from is inlined whole.
float3 rtLocalLights(RTSurface s, float3 V, float through = 0.0)
{
   float3 light = 0;
   for (int i = 0; i < rtLightCount; i++)
   {
      float3 l, origin, Ln;
      float dist;
      bool shadowed;
      if (!rtLocalLight(i, s, V, through, l, shadowed, origin, Ln, dist))
         continue;
      if (shadowed && !rtLightVisible(origin, Ln, dist))
         continue;
      light += l;
   }
   return light;
}

#endif
