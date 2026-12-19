//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
// Portions Copyright Zefiros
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

#include "./torque.hlsl"
#include "./brdf.hlsl"
#include "./shaderModelAutoGen.hlsl"

//globals
uniform float maxProbeDrawDistance;
uniform int isCapturing;
//How much of a light's diffuse term survives in full shadow while a probe capture renders
uniform float captureLightFloor;
#ifndef TORQUE_SHADERGEN
uniform float3 eyePosWorld;

// These are the uniforms used by most lighting shaders.

uniform float4 inLightPos[4];
uniform float4 inLightConfigData[4];
uniform float4 inLightColor[4];

#ifndef TORQUE_BL_NOSPOTLIGHT
   uniform float4 inLightSpotDir[4];
   uniform float4 inLightSpotAngle;
   uniform float4 inLightSpotFalloff;
#endif

uniform float4 ambient;
uniform float roughness;
uniform float metalness;
uniform float4 albedo;

#endif // !TORQUE_SHADERGEN

#ifndef MAX_PROBES
#define MAX_PROBES 8
#endif

#define MAX_FORWARD_PROBES 4

#define MAX_FORWARD_LIGHT 4

#ifndef DEBUGVIZ_ATTENUATION
#define DEBUGVIZ_ATTENUATION 0
#endif

#ifndef DEBUGVIZ_CONTRIB
#define DEBUGVIZ_CONTRIB 0
#endif


#ifndef TORQUE_GET_DISTANCE_VECTOR_TO_PLANE
#define TORQUE_GET_DISTANCE_VECTOR_TO_PLANE

inline float3 getDistanceVectorToPlane( float3 origin, float3 direction, float4 plane )
{
   float denum = dot( plane.xyz, direction.xyz );
   float num = dot( plane, float4( origin, 1.0 ) );
   float t = -num / denum;

   return direction.xyz * t;
}

inline float3 getDistanceVectorToPlane( float negFarPlaneDotEye, float3 direction, float4 plane )
{
   float denum = dot( plane.xyz, direction.xyz );
   float t = negFarPlaneDotEye / denum;

   return direction.xyz * t;
}

#endif // TORQUE_GET_DISTANCE_VECTOR_TO_PLANE

struct Surface
{
	float3 P;				// world space position
	float3 N;				// world space normal
	float3 V;				// world space view vector
	float4 baseColor;		// base color [0 -> 1] (rgba)
	float metalness;		// metalness [0:dielectric -> 1:metal]
	float roughness;		// material roughness: [0:smooth -> 1:rough] 
	float linearRoughness; // linear roughness (roughness^2)
   float linearRoughnessSq; // (linearRoughness^2)
   float depth;         // depth: [0:near -> 1:far] (linear)
   float ao;            // ambient occlusion [0 -> 1]
   float matFlag;       // material flag - use getFlag to retreive 
   bool hair;           // hair strands (material info flag 2): lit as fibres along T
   float3 T;            // hair: the strand's direction (world space)
   bool skin;           // skin (material info flag 4): light scatters under it
   float sss;           // skin: the scattering amount [0 -> 1] (thin parts high)

	float NdotV;			// cos(angle between normal and view vector)
	float3 f0;				// fresnel value (rgb)
	float3 albedo;			// diffuse light absorbtion value (rgb)
	float3 R;				// reflection vector
	float3 F;				// fresnel term computed from f0, N and V
   float f90;

	inline void Update()
	{
		NdotV = clamp( dot(N, V), 0.0009765625f,0.9990234375f); // avoid artifact
        linearRoughness = roughness * roughness;
        linearRoughnessSq = linearRoughness * linearRoughness;

		albedo = max(toLinear(baseColor.rgb),0.04f);
		f0 = lerp(0.04f, albedo.rgb, metalness);

		R = -reflect(V, N);
		f90 = saturate(50.0f * dot(f0, 0.33f));
		F = F_Schlick(f0, NdotV);
	}
};

/// Material info flag 3, ignore lighting: the lights and probes leave the
/// surface at its base colour. (getFlag(flags, 2) also matched flag 4.)
bool ignoreLightingFlag(float matFlag)
{
   return (uint(round(matFlag * 255.0)) & 8u) != 0;
}

/// Material info flag 4 (16), a weather coat: the shape keeps its own wetness
/// and snow (weatherCoat.hlsl), so the level's dampness leaves it alone.
bool weatherCoatFlag(float matFlag)
{
   return (uint(round(matFlag * 255.0)) & 16u) != 0u;
}

/// How much of a weather coat is a water film, 0 .. 1 (material info bits 5-7), 0 for none.
float weatherCoatWetness(float matFlag)
{
   uint f = uint(round(matFlag * 255.0));
   return (f & 16u) != 0u ? float((f >> 5) & 7u) / 7.0 : 0.0;
}

/// The octahedral strand direction the HairTangent shader feature writes.
float3 hairTangentDecode(float2 e)
{
   e = e * 2.0 - 1.0;
   float3 t = float3(e, 1.0 - abs(e.x) - abs(e.y));
   if (t.z < 0.0)
      t.xy = (1.0 - abs(t.yx)) * float2(t.x >= 0.0 ? 1.0 : -1.0, t.y >= 0.0 ? 1.0 : -1.0);
   return normalize(t);
}

inline Surface createSurface(float4 gbuffer0, TORQUE_SAMPLER2D(gbufferTex1), TORQUE_SAMPLER2D(gbufferTex2), in float2 uv, in float3 wsEyePos, in float3 wsEyeRay, in float4x4 invView)
{
	Surface surface = (Surface)0;

   float4 gbuffer1 = TORQUE_TEX2DLOD(gbufferTex1, float4(uv,0,0));
   float4 gbuffer2 = TORQUE_TEX2DLOD(gbufferTex2, float4(uv,0,0));

   surface.depth = gbuffer0.a;
	surface.P = wsEyePos + wsEyeRay * surface.depth;
	surface.N = mul(invView, float4(gbuffer0.xyz,0)).xyz;
	surface.V = normalize(wsEyePos - surface.P);
	surface.baseColor = gbuffer1;
	surface.roughness = gbuffer2.b*0.92f+0.04f;
	surface.metalness = gbuffer2.a;
   surface.ao = gbuffer2.g;
   surface.matFlag = gbuffer2.r;
   // Hair keeps its strands' direction where others keep AO and metalness.
   if ((uint(round(gbuffer2.r * 255.0)) & 2u) != 0)
   {
      surface.hair = true;
      surface.T = hairTangentDecode(gbuffer2.ga);
      surface.ao = 1.0;
      surface.metalness = 0.0;
   }
   // Skin keeps its scattering amount where others keep metalness.
   else if ((uint(round(gbuffer2.r * 255.0)) & 4u) != 0)
   {
      surface.skin = true;
      surface.sss = gbuffer2.a;
      surface.metalness = 0.0;
   }

	surface.Update();
	return surface;
}

inline Surface createForwardSurface(float4 baseColor, float3 normal, float4 pbrProperties, in float3 wsPosition, in float3 wsEyePos, in float3 wsEyeRay)
{
   Surface surface = (Surface)0;

   surface.depth = 0;
   surface.P = wsPosition;
   surface.N = normal;
   surface.V = normalize(wsEyePos - surface.P);
   surface.baseColor = baseColor;
   surface.roughness = pbrProperties.b*0.92f+0.04f;
   surface.metalness = pbrProperties.a;
   surface.ao = pbrProperties.g;
   surface.matFlag = pbrProperties.r;

   surface.Update();
   return surface;
}

struct SurfaceToLight
{
	float3 L;				// surface to light vector
   float3 Lu;				// un-normalized surface to light vector
	float3 H;				// half-vector between view vector and light vector
	float NdotL;			// cos(angle between N and L)
	float HdotV;			// cos(angle between H and V) = HdotL = cos(angle between H and L)
	float NdotH;			// cos(angle between N and H)
};

inline SurfaceToLight createSurfaceToLight(in Surface surface, in float3 L)
{
	SurfaceToLight surfaceToLight = (SurfaceToLight)0;
    surfaceToLight.Lu = L;
	surfaceToLight.L = normalize(L);
	surfaceToLight.H = normalize(surface.V + surfaceToLight.L);
	surfaceToLight.NdotL = saturate(dot(surface.N, surfaceToLight.L));
	surfaceToLight.HdotV = saturate(dot(surfaceToLight.H, surface.V));
	surfaceToLight.NdotH = saturate(dot(surface.N, surfaceToLight.H));

	return surfaceToLight;
}

float3 BRDF_GetDebugSpecular(in Surface surface, in SurfaceToLight surfaceToLight)
{
   //GGX specular
   float3 F = F_Schlick(surface.f0, surface.NdotV);
   float Vis = V_SmithGGXCorrelated(surface.NdotV, surfaceToLight.NdotL, surface.linearRoughnessSq);
   float D = D_GGX(surfaceToLight.NdotH, surface.linearRoughnessSq);
   float3 Fr = D * F * Vis * M_1OVER_PI_F;
   return Fr;
}

float3 BRDF_GetDebugDiffuse(in Surface surface, in SurfaceToLight surfaceToLight)
{
   return surface.albedo.rgb * M_1OVER_PI_F;
}

//attenuations functions from "moving frostbite to pbr paper"
//https://seblagarde.files.wordpress.com/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf
float smoothDistanceAtt ( float squaredDistance , float invSqrAttRadius )
{
   float factor = squaredDistance * invSqrAttRadius ;
   float smoothFactor = saturate (1.0f - factor * factor );
   return sqr(smoothFactor);
}

float getDistanceAtt( float3 unormalizedLightVector , float invSqrAttRadius )
{
   float sqrDist = dot ( unormalizedLightVector , unormalizedLightVector );
   float attenuation = 1.0 / (max ( sqrDist , 0.01*0.01) );
   attenuation *= smoothDistanceAtt ( sqrDist , invSqrAttRadius );
   return attenuation;
}

 float getSpotAngleAtt( float3 normalizedLightVector , float3 lightDir , float2 lightSpotParams )
 {
   float cd = max(dot ( lightDir , normalizedLightVector ),0.0);
   float attenuation = saturate(((cd - lightSpotParams.x/(cd*1.001))/lightSpotParams.y));
   // smooth the transition
   return sqr(attenuation);
}

float3 evaluateStandardBRDF(Surface surface, SurfaceToLight surfaceToLight)
{
   if (surface.depth >= 0.9999f)
      return float3(0.0,0.0,0.0);
      
   // Compute Fresnel term
   float3 F = F_Schlick(surface.f0, surfaceToLight.HdotV);
    
   // GGX Normal Distribution Function
   float D = D_GGX(surfaceToLight.NdotH, surface.linearRoughness);
   
   // Smith GGX Geometry Function
   float G = V_SmithGGXCorrelated(surface.NdotV, surfaceToLight.NdotL, surface.linearRoughness);
   
   // Specular BRDF
   float3 numerator = D * G * F;
   float denominator = 4.0 * max(surface.NdotV, 0.0) * max(surfaceToLight.NdotL, 0.0) + 0.0001;
   float3 specularBRDF = numerator / denominator;

   float3 diffuseBRDF = surface.baseColor.rgb * surface.ao* M_HALFPI_F;
   
   // Final output combining all terms
   float3 kS = F; // Specular reflectance
   float3 kD = (1.0 - kS) * (1.0 - surface.metalness); // Diffuse reflectance
   float3 returnBRDF = kD*diffuseBRDF + specularBRDF;

   if(isCapturing == 1)
      return lerp(returnBRDF ,surface.albedo.rgb,surface.metalness);
   else
      return returnBRDF;
}

/// Hair under one light, for the raster: Kajiya and Kay's fibre (diffuse by
/// the sine between strand and light; a highlight cone round the strand),
/// with Scheuermann's two highlights: a white one shifted toward the root
/// and a tinted, broader one toward the tip (the R and TRT lobes of the
/// path tracer's Chiang model, which the cuticles' tilt shifts so). The
/// G-buffer normal, out of the tuft, shades the tuft as a volume. Times the
/// light's colour and intensity; the caller's NdotL is left out.
float3 evaluateHairBRDF(Surface surface, SurfaceToLight surfaceToLight)
{
   if (surface.depth >= 0.9999f)
      return float3(0.0, 0.0, 0.0);
   const float3 T = surface.T;
   const float3 L = surfaceToLight.L;
   const float3 H = surfaceToLight.H;
   // The tuft's own shadow, wrapped round to its far side: light scatters
   // through hair (the path tracer's multiple scattering).
   const float volume = saturate(dot(surface.N, L) * 0.5 + 0.5);

   // Kajiya-Kay's sine, with a floor for the light scattered on between
   // strands: a strand along the light is not black.
   const float TdotL = dot(T, L);
   const float sinTL = sqrt(saturate(1.0 - TdotL * TdotL));
   const float3 diffuse = surface.baseColor.rgb * M_HALFPI_F * lerp(0.5, 1.0, sinTL);

   // Highlight cones: exponents from the longitudinal roughness.
   const float e1 = clamp(2.0 / max(surface.roughness * surface.roughness, 0.002) - 2.0, 2.0, 2000.0);
   const float e2 = e1 * 0.5;
   const float3 t1 = normalize(T - surface.N * 0.05);
   const float3 t2 = normalize(T + surface.N * 0.1);
   const float th1 = dot(t1, H), th2 = dot(t2, H);
   // Each cone is a lobe in one angle (out of the strand's normal plane),
   // normalised over that angle alone, sqrt((e + 2) / 2 pi), not as a lobe
   // over the sphere, (e + 2) / 2 pi, which made the highlights about six
   // times too bright at roughness 0.35: on dark hair a grey sheen over its
   // colour. Round the strand the light leaves by Marschner's cos(phi / 2)
   // / 4 (phi between the light and the eye across the strand), as the path
   // tracer's lobes do.
   const float3 Lx = L - T * TdotL;
   const float3 Vx = surface.V - T * dot(T, surface.V);
   const float cosPhi = dot(Lx, Vx) * rsqrt(max(dot(Lx, Lx) * dot(Vx, Vx), 1e-8));
   const float azimuth = 0.25 * sqrt(saturate(0.5 + 0.5 * cosPhi));
   const float s1 = smoothstep(-1.0, 0.0, th1) * pow(sqrt(saturate(1.0 - th1 * th1)), e1) * sqrt((e1 + 2.0) * M_1OVER_PI_F * 0.5) * azimuth;
   const float s2 = smoothstep(-1.0, 0.0, th2) * pow(sqrt(saturate(1.0 - th2 * th2)), e2) * sqrt((e2 + 2.0) * M_1OVER_PI_F * 0.5) * azimuth;
   // R: the cuticle's reflectance (index 1.55); TRT: through the fibre and
   // back, coloured by it twice.
   const float3 specular = 0.05 * s1 + surface.baseColor.rgb * surface.baseColor.rgb * 0.5 * s2;
   return (diffuse + specular) * volume;
}

/// Skin under one light, for the raster: the standard BRDF in the light,
/// with the diffuse wrapped past the terminator per colour channel (red
/// travels furthest under skin: a soft, reddened edge, as a diffusion
/// profile blurs the irradiance), wider where the skin scatters more; and
/// light through thin parts (ears, nostrils) lit from behind, which the
/// shadow doesn't stop: the part itself is what the light passes through.
/// Times the light's colour, intensity and attenuation; shadow inside.
float3 evaluateSkinBRDF(Surface surface, SurfaceToLight surfaceToLight, float shadow)
{
   if (surface.depth >= 0.9999f)
      return float3(0.0, 0.0, 0.0);
   const float3 L = surfaceToLight.L;
   const float NdotL = dot(surface.N, L);
   const float3 profile = float3(1.0, 0.45, 0.25);
   const float3 w = profile * (0.15 + 0.35 * surface.sss);
   // Green's wrapped diffuse, energy kept: (N.L + w) / (1 + w)^2.
   const float3 wrapped = saturate((NdotL + w) / ((1.0 + w) * (1.0 + w)));
   const float lambert = saturate(NdotL);

   const float3 standard = evaluateStandardBRDF(surface, surfaceToLight);
   const float3 F = F_Schlick(surface.f0, surfaceToLight.HdotV);
   const float3 diffuseBRDF = (1.0 - F) * surface.baseColor.rgb * surface.ao * M_HALFPI_F;
   // The lit side as usual; the wrap's extra light under a softened shadow
   // (the shadow's own edge is where it lands).
   float3 light = standard * lambert * shadow;
   light += diffuseBRDF * max(wrapped - lambert, 0.0) * sqrt(saturate(shadow));

   // Through thin skin: light leaving toward the eye from a back-lit part,
   // around the light's direction bent toward the normal, reddened. Only
   // where the light grazes the far side (an ear's rim, a nostril's wing):
   // skin facing straight away has the head between it and the light.
   const float3 Lt = normalize(L + surface.N * 0.25);
   const float VdotLt = saturate(dot(surface.V, -Lt));
   const float thin = surface.sss * surface.sss * 0.25;
   const float graze = saturate(1.0 - abs(NdotL + 0.3) / 0.6);
   light += surface.baseColor.rgb * profile * (thin * pow(VdotLt, 6.0) * graze);
   return light;
}

float3 getDirectionalLight(Surface surface, SurfaceToLight surfaceToLight, float3 lightColor, float lightIntensity, float shadow)
{
   float lightfloor = captureLightFloor;
   if(isCapturing != 1)
      lightfloor = 0.0;
        
   if (surface.hair)
      return evaluateHairBRDF(surface, surfaceToLight) * lightColor * max(shadow * lightIntensity, lightfloor);
   if (surface.skin)
      return evaluateSkinBRDF(surface, surfaceToLight, shadow) * lightColor * max(lightIntensity, lightfloor);

   // Calculate both specular and diffuse lighting in one BRDF evaluation
   float3 directLighting = evaluateStandardBRDF(surface, surfaceToLight);

   // Direct Diffuse Light Contribution (using Lambertian diffuse in BRDF)
   float3 diffuseLight = directLighting * (lightColor * max(surfaceToLight.NdotL * shadow * lightIntensity, lightfloor));

   return diffuseLight;
}

float3 getPunctualLight(Surface surface, SurfaceToLight surfaceToLight, float3 lightColor, float lightIntensity, float radius, float shadow)
{
   float lightfloor = captureLightFloor;
   if(isCapturing != 1)
      lightfloor = 0.0;
      
   float attenuation = getDistanceAtt(surfaceToLight.Lu, radius);   

   if (surface.hair)
      return evaluateHairBRDF(surface, surfaceToLight) * lightColor * max(shadow * lightIntensity * attenuation, lightfloor);
   if (surface.skin)
      return evaluateSkinBRDF(surface, surfaceToLight, shadow) * lightColor * max(lightIntensity * attenuation, lightfloor);

   // Calculate both specular and diffuse lighting in one BRDF evaluation
   float3 directLighting = evaluateStandardBRDF(surface, surfaceToLight);
   
   // Direct Diffuse Light Contribution (using Lambertian diffuse in BRDF)
   float3 diffuseLight = directLighting * lightColor * max(surfaceToLight.NdotL* shadow * lightIntensity * attenuation, lightfloor);
   
   return diffuseLight;
}

float3 getSpotlight(Surface surface, SurfaceToLight surfaceToLight, float3 lightColor, float lightIntensity, float radius, float3 lightDir, float2 lightSpotParams, float shadow)
{
   float lightfloor = captureLightFloor;
   if(isCapturing != 1)
      lightfloor = 0.0;
      
   float attenuation = 1.0f;
   attenuation *= getDistanceAtt(surfaceToLight.Lu, radius);
   attenuation *= getSpotAngleAtt(-surfaceToLight.L, lightDir, lightSpotParams.xy);

   if (surface.hair)
      return evaluateHairBRDF(surface, surfaceToLight) * lightColor * max(shadow * lightIntensity * attenuation, lightfloor);
   if (surface.skin)
      return evaluateSkinBRDF(surface, surfaceToLight, shadow) * lightColor * max(lightIntensity * attenuation, lightfloor);

   // Calculate both specular and diffuse lighting in one BRDF evaluation
   float3 directLighting = evaluateStandardBRDF(surface, surfaceToLight);
   
   // Direct Diffuse Light Contribution (using Lambertian diffuse in BRDF)
   float3 diffuseLight = directLighting * lightColor * max(surfaceToLight.NdotL* shadow * lightIntensity * attenuation, lightfloor);
   
   return diffuseLight;
}

float computeSpecOcclusion( float NdotV , float AO , float roughness )
{
   // Compute the geometry term using Smith's GGX for occlusion
    float r = roughness * roughness;  // Roughness squared
    float ggx = (NdotV) / (NdotV * (1.0 - r) + r);  // Smith GGX Geometry Function for occlusion

    // Optionally modify by AO (ambient occlusion) and roughness
    float specOcclusion = pow(ggx + AO, 2.0);

    // Return the final occlusion factor (clamped between 0 and 1)
    return saturate(specOcclusion);
}

float roughnessToMipLevel(float roughness, float numMips)
{	
   return roughness * (numMips+1.0);
}

float4 compute4Lights( Surface surface,
                     float4 shadowMask,
                     float4 inLightPos[4],
                     float4 inLightConfigData[4],
                     float4 inLightColor[4],
                     float4 inLightSpotDir[4],
                     float2 inlightSpotParams[4],
                     int hasVectorLight,
                     float4 vectorLightDirection,
                     float4 vectorLightingColor,
                     float  vectorLightBrightness )
{
   if (ignoreLightingFlag(surface.matFlag))
   {
      return surface.baseColor;
   } 
   float3 finalLighting = 0.0.xxx;
   int i;
   for(i = 0; i < MAX_FORWARD_LIGHT; i++)
   {
      float3 L = inLightPos[i].xyz - surface.P;
      float dist = length(L);
      float lightRange = inLightConfigData[i].z;
      SurfaceToLight surfaceToLight = createSurfaceToLight(surface, L);
      float shadowed = 1.0;

      float3 lightCol = inLightColor[i].rgb;

      float lightBrightness = inLightConfigData[i].y;
      float lightInvSqrRange= inLightConfigData[i].a;

      float3 lighting = float3(0.0,0.0,0.0);

      [branch]
      if(dist < lightRange)
      { 
         [branch]
         if(inLightConfigData[i].x == 0) //point
         {
            //get punctual light contribution   
            lighting = getPunctualLight(surface, surfaceToLight, lightCol, lightBrightness, lightInvSqrRange, shadowed);
         }
         else if(inLightConfigData[i].x == 1) //spot
         {
            //get spot light contribution   
            lighting = getSpotlight(surface, surfaceToLight, lightCol, lightBrightness, lightInvSqrRange, inLightSpotDir[i].xyz, inlightSpotParams[i], shadowed);
         }
      }
      finalLighting += lighting;
   }

   //Vector light
   [branch]
   if(hasVectorLight == 1)
   {
      SurfaceToLight surfaceToVecLight = createSurfaceToLight(surface, -vectorLightDirection.xyz);

      float3 vecLighting = getDirectionalLight(surface, surfaceToVecLight, vectorLightingColor.rgb, vectorLightBrightness, 1);
      // The mask's first channel is the sun's shadow (the terrain
      // lightmap under Basic Lighting); the sun is the vector light.
      finalLighting += vecLighting * shadowMask.x;
   }

   return float4(finalLighting,1);
}

//Probe IBL stuff
float defineSphereSpaceInfluence(float3 wsPosition, float3 wsProbePosition, float radius, float atten)
{
   float3 L = (wsProbePosition.xyz - wsPosition);
   float innerRadius = radius-(radius*atten);
   float contribution = 1.0-pow(saturate(length(L)/lerp(radius, innerRadius, atten)), M_2PI_F*(1.0-atten));
   return saturate(contribution);
}

float getDistBoxToPoint(float3 pt, float3 extents)
{
   float3 d = max(max(-extents - pt, 0), pt - extents);
   return max(max(d.x, d.y), d.z);
}

float defineBoxSpaceInfluence(float3 wsPosition, float4x4 worldToObj, float attenuation)
{
   float3 surfPosLS = mul(worldToObj, float4(wsPosition, 1.0)).xyz;
   float baseVal = 0.25;
   float dist = getDistBoxToPoint(surfPosLS, float3(baseVal, baseVal, baseVal));
   return saturate(smoothstep(baseVal, (baseVal-attenuation/2), dist));
}

//A probe's entry in the atlas
struct ProbeInfo
{
   float3 ambientCol;
   float4x4 xform;
   float3 position;
   int shape;
   float radius;
   float atten;
   int flags;
};

//If a worldspace position is inside a probeInfo's bounds
bool probeInfoContains(TORQUE_SAMPLER2D(atlasTex), int row, float3 wsPosition)
{
   float3 boundsMin = TORQUE_TEX2D_PIX(atlasTex, int2(0, row)).xyz;
   float3 boundsMax = TORQUE_TEX2D_PIX(atlasTex, int2(1, row)).xyz;
   return all(wsPosition >= boundsMin) && all(wsPosition <= boundsMax);
}

//Gets the bulk of a probe's info from the atlas
ProbeInfo loadProbeInfoVolume(TORQUE_SAMPLER2D(atlasTex), int row)
{
   ProbeInfo probeInfo = (ProbeInfo)0;

   probeInfo.xform = float4x4(
      TORQUE_TEX2D_PIX(atlasTex, int2(2, row)),
      TORQUE_TEX2D_PIX(atlasTex, int2(3, row)),
      TORQUE_TEX2D_PIX(atlasTex, int2(4, row)),
      float4(0, 0, 0, 1));

   float4 positionShape = TORQUE_TEX2D_PIX(atlasTex, int2(5, row));
   probeInfo.position = positionShape.xyz;
   probeInfo.shape = (int)(positionShape.w + 0.5);

   float4 params = TORQUE_TEX2D_PIX(atlasTex, int2(6, row));
   probeInfo.radius = params.x;
   probeInfo.atten = params.y;

   return probeInfo;
}

void loadProbeInfoColor(TORQUE_SAMPLER2D(atlasTex), int row, inout ProbeInfo probeInfo)
{
   float4 ambientFlags = TORQUE_TEX2D_PIX(atlasTex, int2(7, row));
   probeInfo.ambientCol = ambientFlags.rgb;
   probeInfo.flags = (int)asuint(ambientFlags.a);
}

float defineProbeInfoInfluence(float3 wsPosition, ProbeInfo probeInfo)
{
   if (probeInfo.shape == 0)
      return defineBoxSpaceInfluence(wsPosition, probeInfo.xform, probeInfo.atten);

   return defineSphereSpaceInfluence(wsPosition, probeInfo.position, probeInfo.radius, probeInfo.atten);
}

// Based on: http://www.gamedev.net/topic/568829-box-projected-cubemap-environment-mapping/
// and https://seblagarde.wordpress.com/2012/09/29/image-based-lighting-approaches-and-parallax-corrected-cubemap/
float3 boxProject(float3 wsPosition, float3 wsReflectVec, float4x4 worldToObj, float3 refScale, float3 refPosition)
{
   float3 RayLS = mul(worldToObj, float4(wsReflectVec, 0.0)).xyz;
   float3 PositionLS = mul(worldToObj, float4(wsPosition, 1.0)).xyz;

   float3 unit = refScale;
   float3 plane1vec = (unit - PositionLS) / RayLS;
   float3 plane2vec = (-unit - PositionLS) / RayLS;
   float3 furthestPlane = max(plane1vec, plane2vec);
   float dist = min(min(furthestPlane.x, furthestPlane.y), furthestPlane.z);
   float3 posonbox = wsPosition + wsReflectVec * dist;

   return posonbox-refPosition;
}

void dampen(inout Surface surface, TORQUE_SAMPLER2D(WetnessTexture), float accumTime, float degree)
{   
   if (degree<=0.0 || weatherCoatFlag(surface.matFlag)) return;
   float3 n = abs(surface.N);
   float ang = 1.1-(abs(surface.N.z)*sign(surface.N.z));
   
   float speed = accumTime * (1.0 - surface.linearRoughnessSq); 
   float3 wetoffset = (surface.P+float3(speed,speed,speed)) * 0.33;
   
   float3 wetNormal = TORQUE_TEX2D(WetnessTexture, wetoffset.xy).xyz * (1.1-(n.z* n.z));
   wetNormal = lerp(wetNormal, TORQUE_TEX2D(WetnessTexture, wetoffset.zx).rgb, n.y);
   wetNormal = lerp(wetNormal, TORQUE_TEX2D(WetnessTexture, wetoffset.zy).rgb, n.x);
   wetNormal = normalize(wetNormal);
   float wetness = wetNormal.b* degree;

   wetNormal = normalize(wetNormal * 2.0 - 1.0);   
   surface.N = normalize(float3(surface.N.xy + wetNormal.xy * wetness, surface.N.z)); 
   
   // darker and smoother (wet ground darkens; at roughness 0.04 and lightened
   // toward grey, everything wet mirrored the sky and looked paler than dry)
   surface.roughness = min(surface.roughness, lerp(surface.roughness, 0.18f, wetness * 0.85));   // (never rougher: puddles stay glassy)
   surface.baseColor = float4(surface.baseColor.rgb * lerp(1.0, 0.62, wetness), surface.baseColor.a);
   // (metalness left as it is: wet ground is not metal; at 0.96 a wet field looked like chrome)
   surface.Update(); 
}

float4 computeForwardProbes(Surface surface,
    float cubeMips, int numProbes, float4x4 inWorldToObjArray[MAX_FORWARD_PROBES], float4 inProbeConfigData[MAX_FORWARD_PROBES], 
    float4 inProbePosArray[MAX_FORWARD_PROBES], float4 inRefScaleArray[MAX_FORWARD_PROBES], float4 inRefPosArray[MAX_FORWARD_PROBES],
    float3 wsEyePos, float skylightCubemapIdx, int SkylightDamp, TORQUE_SAMPLER2D(BRDFTexture), TORQUE_SAMPLER2D(WetnessTexture), float accumTime, float dampness,
	 TORQUE_SAMPLERCUBEARRAY(irradianceCubemapAR), TORQUE_SAMPLERCUBEARRAY(specularCubemapAR))
{
   if (ignoreLightingFlag(surface.matFlag))
   {
      return float4(0,0,0,surface.baseColor.a);
   }

   int i = 0;
   float alpha = 1;
   float wetAmmout = 0;
   float blendFactor[MAX_FORWARD_PROBES];
   float blendSum = 0;
   float blendFacSum = 0;
   float invBlendSum = 0;
   float probehits = 0;
   //Set up our struct data
   float contribution[MAX_FORWARD_PROBES];
   
   float blendCap = 0;
   //Process prooooobes
  for (i = 0; i < numProbes; i++)
  {
      contribution[i] = 0.0;
      float atten = 1.0-(length(wsEyePos-inProbePosArray[i].xyz)/maxProbeDrawDistance);
      if (inProbeConfigData[i].r == 0) //box
      {
         contribution[i] = defineBoxSpaceInfluence(surface.P, inWorldToObjArray[i], inProbeConfigData[i].b)*atten;
      }
      else if (inProbeConfigData[i].r == 1) //sphere
      {
         contribution[i] = defineSphereSpaceInfluence(surface.P, inProbePosArray[i].xyz, inProbeConfigData[i].g, inProbeConfigData[i].b*atten);
      }

      if (contribution[i]>0.0)
         probehits++;
      else
         contribution[i] = 0.0;

      //refScaleArray.w holds flags: bit 0 = wetness allowed, bit 1 = Interior probe
      if ((((int)(inRefScaleArray[i].w + 0.5)) & 1) != 0)
         wetAmmout += contribution[i];
      else
         wetAmmout -= contribution[i];
         
      blendSum += contribution[i];
      blendCap = max(contribution[i],blendCap);
   }
   if (wetAmmout<0) wetAmmout =0;
   
   if (probehits > 0.0)
   {
      invBlendSum = (probehits - blendSum)/probehits; //grab the remainder 
      for (i = 0; i < numProbes; i++)
      {
         blendFactor[i] = contribution[i]/blendSum; //what % total is this instance
         blendFactor[i] *= blendFactor[i]/invBlendSum;  //what should we add to sum to 1
         blendFacSum += blendFactor[i]; //running tally of results
      }

      for (i = 0; i < numProbes; i++)
      { 
         //normalize, but in the range of the highest value applied
         //to preserve blend vs skylight
         contribution[i] = blendFactor[i]/blendFacSum*blendCap;
      }
   }

#if DEBUGVIZ_ATTENUATION == 1
      float contribAlpha = 1;
      for (i = 0; i < numProbes; i++)
      {
         contribAlpha -= contribution[i];
      }

      return float4(1 - contribAlpha, 1 - contribAlpha, 1 - contribAlpha, 1);
#endif

#if DEBUGVIZ_CONTRIB == 1
   float3 probeContribColors[4];
   probeContribColors[0] = float3(1,0,0);
   probeContribColors[1] = float3(0,1,0);
   probeContribColors[2] = float3(0,0,1);
   probeContribColors[3] = float3(1,1,0);

   float3 finalContribColor = float3(0, 0, 0);
   float contribAlpha = 1;
   for (i = 0; i < numProbes; i++)
   {
      finalContribColor += contribution[i] *probeContribColors[i].rgb;
      contribAlpha -= contribution[i];
   }

   //Skylight coloration for anything not covered by probes above
   if(skylightCubemapIdx != -1)
      finalContribColor += float3(0.3, 0.3, 0.3) * contribAlpha;

   return float4(finalContribColor, 1);
#endif

   float3 irradiance = float3(0, 0, 0);
   float3 specular = float3(0, 0, 0);

   for (i = 0; i < numProbes; i++)
   {
      float contrib = contribution[i];
      if (contrib > 0.0f)
      {
         alpha -= contrib;
      }
   }
   if (SkylightDamp>0)
      wetAmmout += alpha;
   dampen(surface, TORQUE_SAMPLER2D_MAKEARG(WetnessTexture), accumTime, wetAmmout*dampness);
   
   // Radiance (Specular)
   float lod = roughnessToMipLevel(surface.roughness, cubeMips);

   for (i = 0; i < numProbes; i++)
   {
      float contrib = contribution[i];
      if (contrib > 0.0f)
      {
         int cubemapIdx = inProbeConfigData[i].a;
         float3 dir = boxProject(surface.P-inRefPosArray[i].xyz, surface.R, inWorldToObjArray[i], inRefScaleArray[i].xyz, inProbePosArray[i].xyz);

         irradiance += TORQUE_TEXCUBEARRAYLOD(irradianceCubemapAR, dir, cubemapIdx, 0).xyz * contrib;
         specular += TORQUE_TEXCUBEARRAYLOD(specularCubemapAR, dir, cubemapIdx, lod).xyz * contrib;
      }
   }
   

   if(skylightCubemapIdx != -1 && alpha >= 0.001)
   {
      irradiance = lerp(irradiance,TORQUE_TEXCUBEARRAYLOD(irradianceCubemapAR, surface.N, skylightCubemapIdx, 0).xyz,alpha);
      specular = lerp(specular,TORQUE_TEXCUBEARRAYLOD(specularCubemapAR, surface.R, skylightCubemapIdx, lod).xyz,alpha);
   }
   else if (skylightCubemapIdx == -1 && alpha >= 0.001)
   {
      //No skylight: what the probes don't cover falls back to the scene's ambient color so it isn't black.
      //ShaderGen multiplies the result by the ambient uniform afterwards, so white here comes out as ambient
      irradiance = lerp(irradiance, float3(1.0, 1.0, 1.0), alpha);
      specular = lerp(specular, float3(1.0, 1.0, 1.0), alpha);
   }

   float2 envBRDF = TORQUE_TEX2DLOD(BRDFTexture, float4(surface.NdotV, surface.roughness,0,0)).rg;
   float3 diffuse = irradiance * lerp(surface.baseColor.rgb, 0.04f, surface.metalness);
   float3 specularCol = ((specular * surface.f0) * envBRDF.x + envBRDF.y)*surface.metalness; 

   float horizonOcclusion = 1.3;
   float horizon = saturate( 1 + horizonOcclusion * dot(surface.R, surface.N));
   horizon *= horizon;
   
   // Final color output after environment lighting
   float3 finalColor = diffuse + specularCol * horizon;
   finalColor *= surface.ao;
   
   if(isCapturing == 1)
      return float4(lerp((finalColor), surface.baseColor.rgb,surface.metalness),0);
   else
   {
      float reflectionOpacity = min(surface.baseColor.a+surface.baseColor.a*length(finalColor),1.0);
      return float4(finalColor, reflectionOpacity);
   }
}

float4 debugVizForwardProbes(Surface surface,
    float cubeMips, int numProbes, float4x4 inWorldToObjArray[MAX_FORWARD_PROBES], float4 inProbeConfigData[MAX_FORWARD_PROBES], 
    float4 inProbePosArray[MAX_FORWARD_PROBES], float4 inRefScaleArray[MAX_FORWARD_PROBES], float4 inRefPosArray[MAX_FORWARD_PROBES],
    float skylightCubemapIdx, TORQUE_SAMPLER2D(BRDFTexture), 
	 TORQUE_SAMPLERCUBEARRAY(irradianceCubemapAR), TORQUE_SAMPLERCUBEARRAY(specularCubemapAR), int showAtten, int showContrib, int showSpec, int showDiff)
{
   int i = 0;
   float alpha = 1;
   float blendFactor[MAX_FORWARD_PROBES];
   float blendSum = 0;
   float blendFacSum = 0;
   float invBlendSum = 0;
   float probehits = 0;
   //Set up our struct data
   float contribution[MAX_FORWARD_PROBES];
  for (i = 0; i < numProbes; i++)
  {
      contribution[i] = 0;

      if (inProbeConfigData[i].r == 0) //box
      {
         contribution[i] = defineBoxSpaceInfluence(surface.P, inWorldToObjArray[i], inProbeConfigData[i].b);
         if (contribution[i] > 0.0)
            probehits++;
      }
      else if (inProbeConfigData[i].r == 1) //sphere
      {
         contribution[i] = defineSphereSpaceInfluence(surface.P, inProbePosArray[i].xyz, inProbeConfigData[i].g, inProbeConfigData[i].b);
         if (contribution[i] > 0.0)
            probehits++;
      }

      contribution[i] = max(contribution[i], 0);

      blendSum += contribution[i];
      invBlendSum += (1.0f - contribution[i]);
   }

   if (probehits > 1.0)
   {
      for (i = 0; i < numProbes; i++)
      {
         blendFactor[i] = ((contribution[i] / blendSum)) / probehits;
         blendFactor[i] *= ((contribution[i]) / invBlendSum);
         blendFactor[i] = saturate(blendFactor[i]);
         blendFacSum += blendFactor[i];
      }

      // Normalize blendVal
      if (blendFacSum == 0.0f) // Possible with custom weight
      {
         blendFacSum = 1.0f;
      }

      float invBlendSumWeighted = 1.0f / blendFacSum;
      for (i = 0; i < numProbes; i++)
      {
         blendFactor[i] *= invBlendSumWeighted;
         contribution[i] *= blendFactor[i];
      }
   }

   if(showAtten == 1)
   {
      float contribAlpha = 1;
      for (i = 0; i < numProbes; i++)
      {
         contribAlpha -= contribution[i];
      }

      return float4(1 - contribAlpha, 1 - contribAlpha, 1 - contribAlpha, 1);
   }

   if(showContrib == 1)
   {
      float3 probeContribColors[4];
      probeContribColors[0] = float3(1,0,0);
      probeContribColors[1] = float3(0,1,0);
      probeContribColors[2] = float3(0,0,1);
      probeContribColors[3] = float3(1,1,0);

      float3 finalContribColor = float3(0, 0, 0);
      float contribAlpha = 1;
      for (i = 0; i < numProbes; i++)
      {
         finalContribColor += contribution[i] *probeContribColors[i].rgb;
         contribAlpha -= contribution[i];
      }

      //Skylight coloration for anything not covered by probes above
      if(skylightCubemapIdx != -1)
         finalContribColor += float3(0.3, 0.3, 0.3) * contribAlpha;

      return float4(finalContribColor, 1);
   }

   float3 irradiance = float3(0, 0, 0);
   float3 specular = float3(0, 0, 0);

   // Radiance (Specular)
   float lod = roughnessToMipLevel(surface.roughness, cubeMips);

   if(showSpec == 1)
   {
      lod = 0;
   }

   for (i = 0; i < numProbes; i++)
   {
      float contrib = contribution[i];
      if (contrib > 0.0f)
      {
         int cubemapIdx = inProbeConfigData[i].a;
         float3 dir = boxProject(surface.P-inRefPosArray[i].xyz, surface.R, inWorldToObjArray[i], inRefScaleArray[i].xyz, inProbePosArray[i].xyz);

         irradiance += TORQUE_TEXCUBEARRAYLOD(irradianceCubemapAR, dir, cubemapIdx, 0).xyz * contrib;
         specular += TORQUE_TEXCUBEARRAYLOD(specularCubemapAR, dir, cubemapIdx, lod).xyz * contrib;
         alpha -= contrib;
      }
   }

   if(skylightCubemapIdx != -1 && alpha >= 0.001)
   {
      irradiance = lerp(irradiance,TORQUE_TEXCUBEARRAYLOD(irradianceCubemapAR, surface.N, skylightCubemapIdx, 0).xyz,alpha);
      specular = lerp(specular,TORQUE_TEXCUBEARRAYLOD(specularCubemapAR, surface.R, skylightCubemapIdx, lod).xyz,alpha);
   }

   if(showSpec == 1)
   {
      return float4(specular, 0);
   }

   if(showDiff == 1)
   {
      return float4(irradiance, 0);
   }

   float2 envBRDF = TORQUE_TEX2DLOD(BRDFTexture, float4(surface.NdotV, surface.roughness,0,0)).rg;
   float3 diffuse = irradiance * lerp(surface.baseColor.rgb, 0.04f, surface.metalness);
   float3 specularCol = ((specular * surface.baseColor.rgb) * envBRDF.x + envBRDF.y)*surface.metalness; 

   float horizonOcclusion = 1.3;
   float horizon = saturate( 1 + horizonOcclusion * dot(surface.R, surface.N));
   horizon *= horizon;
   
   // Final color output after environment lighting
   float3 finalColor = diffuse + specularCol * horizon;
   finalColor *= surface.ao;
   
   if(isCapturing == 1)
      return float4(lerp((finalColor), surface.baseColor.rgb,surface.metalness),0);
   else
   {
      return float4(finalColor, 0);
   }
}