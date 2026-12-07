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
uniform float4 rtLightSpot[RT_MAX_LIGHTS];   // cos of the outer half angle, inner minus outer

bool rtLightVisible(float3 origin, float3 toLight, float dist)
{
   RayDesc ray;
   ray.Origin = origin;
   ray.Direction = toLight;
   ray.TMin = 0.0;
   ray.TMax = max(dist - 0.05, 0.0);
   RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
   query.TraceRayInline(rtScene, RAY_FLAG_NONE, rtTerrainMask(toLight), ray);
   RT_RESOLVE_ALPHA_TEST(query);
   return query.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

// The lights' light leaving surface s toward V, as pointLightP and
// spotLightP compute it (lighting.hlsl's getDistanceAtt and
// getSpotAngleAtt).
float3 rtLocalLights(RTSurface s, float3 V)
{
   float3 light = 0;
   for (int i = 0; i < rtLightCount; i++)
   {
      const float4 pos = rtLightPos[i];
      const float3 L = pos.xyz - s.P;
      const float sqrDist = dot(L, L);
      const float sqrRadius = pos.w * pos.w;
      if (sqrDist >= sqrRadius)
         continue;
      const float dist = sqrt(sqrDist);
      const float3 Ln = L / max(dist, 1e-4);
      if (dot(s.N, Ln) <= 0.0)
         continue;
      const float f = saturate(1.0 - (sqrDist / sqrRadius) * (sqrDist / sqrRadius));
      float attenuation = f * f / max(sqrDist, 1e-4);
      if (rtLightDir[i].w > 0.5)
      {
         const float cd = max(dot(rtLightDir[i].xyz, -Ln), 0.0);
         const float a = saturate((cd - rtLightSpot[i].x / (cd * 1.001)) / rtLightSpot[i].y);
         attenuation *= a * a;
      }
      if (attenuation <= 0.0)
         continue;
      const float4 color = rtLightColor[i];
      const float shadow = color.w > 0.5 && !rtLightVisible(s.P + s.Ng * 0.02, Ln, dist) ? 0.0 : 1.0;
      light += rtDirectLight(s, V, Ln, color.rgb, attenuation, shadow);
   }
   return light;
}

#endif
