#include "../../postFX/postFx.hlsl"
#include "../../shaderModel.hlsl"
#include "../../shaderModelAutoGen.hlsl"
#include "../../lighting.hlsl"
#include "../../brdf.hlsl"

TORQUE_UNIFORM_SAMPLER2D(deferredBuffer, 0);
TORQUE_UNIFORM_SAMPLER2D(colorBuffer, 1);
TORQUE_UNIFORM_SAMPLER2D(matInfoBuffer, 2);
TORQUE_UNIFORM_SAMPLER2D(BRDFTexture, 3);
uniform float3 ambientColor;
uniform float4 rtParams0;
uniform float4 vsFarPlane;
uniform float4x4 cameraToWorld;

//cubemap arrays require all the same size. so shared mips# value
uniform float cubeMips;

uniform int numProbes;

TORQUE_UNIFORM_SAMPLERCUBEARRAY(specularCubemapAR, 4);
TORQUE_UNIFORM_SAMPLERCUBEARRAY(irradianceCubemapAR, 5);
TORQUE_UNIFORM_SAMPLER2D(WetnessTexture, 6);

#ifdef USE_SSAO_MASK
TORQUE_UNIFORM_SAMPLER2D(ssaoMask, 7);
uniform float4 rtParams7;
#endif
#ifdef USE_RT_REFLECTION
//Ray traced reflections (Vulkan): rgb is the reflected light times a, a how much of the cubemaps' specular it replaces
TORQUE_UNIFORM_SAMPLER2D(rtReflection, 9);
uniform float4 rtParams9;
#endif
#ifdef USE_RT_GI
//Ray traced GI (Vulkan): rgb is the irradiance, a how much of the probes' and skylight's it replaces
TORQUE_UNIFORM_SAMPLER2D(rtGI, 10);
uniform float4 rtParams10;
#endif
//The interior amount (0-1) is how much of an Interior probe a pixel is in. It drives the skylight suppression, the
//ambient blend and the sun darkening, which goes in the light buffer's alpha (the sun is scaled by 1 - alpha)
#ifndef INTERIOR_SUN_ALPHA
#define INTERIOR_SUN_ALPHA 0
#endif
#if INTERIOR_SUN_ALPHA == 1
uniform float interiorSunResidual;
uniform float4 interiorSunFade; //x = eye distance where the sun darkening starts, y = 1 / the length it fades in over
uniform float4 zNearFar;
#endif
uniform float accumTime;
uniform float dampness;

uniform float4    probePosArray[MAX_PROBES];
uniform float4    refPosArray[MAX_PROBES];
uniform float4x4  worldToObjArray[MAX_PROBES];
uniform float4    refScaleArray[MAX_PROBES];
uniform float4    probeConfigData[MAX_PROBES];   //r,g,b/mode,radius,atten

uniform int numLowLodProbes;

uniform int skylightCubemapIdx;
uniform int SkylightDamp;

TORQUE_UNIFORM_SAMPLER2D(probeAtlas, 8);

//x = its row in probeAtlas, y = distance fade (0-1)
uniform float4    probeLowLodList[MAX_LOWLOD_PROBES];
uniform float4    probeAtlasRow[MAX_PROBES];

//A probe's weight at P before the blend (its influence times its attenuation, 0 where it
//doesn't reach), its influence and its packed flags: bit 0 = wetness, bit 1 = Interior probe.
float probeWeight(int i, float3 P, out float influence, out int probeFlags)
{
   float atten = 0.0;
   influence = 0.0;
   probeFlags = 0;

   if (i >= numProbes)
   {
      //Early out on the bounds if we can so we can skip texture samples we don't need to do
      float4 lowEntry = probeLowLodList[i - numProbes];
      int lowRow = (int)(lowEntry.x);
      atten = lowEntry.y;

      if (probeInfoContains(TORQUE_SAMPLER2D_MAKEARG(probeAtlas), lowRow, P))
      {
         ProbeInfo lowProbe = loadProbeInfoVolume(TORQUE_SAMPLER2D_MAKEARG(probeAtlas), lowRow);
         influence = defineProbeInfoInfluence(P, lowProbe);

         if (influence * atten > 0.0)
         {
            loadProbeInfoColor(TORQUE_SAMPLER2D_MAKEARG(probeAtlas), lowRow, lowProbe);
            probeFlags = lowProbe.flags;
         }
      }
   }
   else
   {
      if (probePosArray[i].w < 0.0)
         atten = 1.0-(length(eyePosWorld-probePosArray[i].xyz)/maxProbeDrawDistance); //no atlas row to hand over to, so do a plain falloff
      else
         atten = probePosArray[i].w;
      if (probeConfigData[i].r == 0) //box
      {
         influence = defineBoxSpaceInfluence(P, worldToObjArray[i], probeConfigData[i].b);
      }
      else if (probeConfigData[i].r == 1) //sphere
      {
         influence = defineSphereSpaceInfluence(P, probePosArray[i].xyz, probeConfigData[i].g, probeConfigData[i].b);
      }

      probeFlags = (int)(refScaleArray[i].w + 0.5);
   }
   return max(influence * atten, 0.0);
}

float4 main(PFXVertToPix IN) : SV_TARGET
{
   //unpack normal and linear depth 
   float4 normDepth = TORQUE_DEFERRED_UNCONDITION(deferredBuffer, IN.uv0.xy);

   //create surface
   Surface surface = createSurface(normDepth, TORQUE_SAMPLER2D_MAKEARG(colorBuffer),TORQUE_SAMPLER2D_MAKEARG(matInfoBuffer),
      IN.uv0.xy, eyePosWorld, IN.wsEyeRay, cameraToWorld);
      
   if (ignoreLightingFlag(surface.matFlag))
   {
      return float4(0,0,0,0);
   }
   #ifdef USE_SSAO_MASK
      float ssao =  1.0 - TORQUE_TEX2D( ssaoMask, viewportCoordToRenderTarget( IN.uv0.xy, rtParams7 ) ).r;
      surface.ao = min(surface.ao, ssao);  
   #endif

   //How much of an interior this pixel is in (0-1), worked out from the Interior probes below
   float interiorAmt = 0.0;

   float alpha = 1;
   float wetAmmout = 0;
#if SKYLIGHT_ONLY == 0
   int i = 0;
   int totalProbes = numProbes + numLowLodProbes;

   //The blend gives probe i the weight c*c*weightScale (c from probeWeight): its share of the
   //probes' total, normalized in the range of the highest weight to preserve the blend against
   //the skylight. Weights are worked out again where they're needed rather than kept in
   //per-probe arrays, which some compilers keep in registers at a large cost.
   float probehits = 0;
   float blendCap = 0;
   float weightSqSum = 0;
   for (i = 0; i < totalProbes; i++)
   {
      float influence;
      int probeFlags;
      float c = probeWeight(i, surface.P, influence, probeFlags);
      if ((probeFlags & 2) != 0)
         interiorAmt = max(interiorAmt, influence);

      if (c > 0.0)
         probehits++;

      if ((probeFlags & 1) != 0)
         wetAmmout += c;
      else
         wetAmmout -= c;

      weightSqSum += c * c;
      blendCap = max(c, blendCap);
   }
   if (wetAmmout<0) wetAmmout =0;

   float probeShare = 0;
   float weightScale = 0;
   if (probehits > 0.0)
   {
      probeShare = lerp(blendCap, 1.0, interiorAmt);
      weightScale = probeShare / max(weightSqSum, 1e-30);
   }

#if DEBUGVIZ_ATTENUATION == 1
   return float4(probeShare,probeShare,probeShare, 1);
#endif

#if DEBUGVIZ_LOD == 1
   //Red = high LOD, green = high LOD blended into it's ambient, blue = low LOD/ambient color
   float3 lodVizColor = float3(0, 0, 0);
   for (i = 0; i < totalProbes; i++)
   {
      float influence;
      int probeFlags;
      float c = probeWeight(i, surface.P, influence, probeFlags);
      float3 lodColor = float3(1, 0, 0);
      if (i < numProbes)
         lodColor = lerp(float3(0, 1, 0), float3(1, 0, 0), (probePosArray[i].w < 0.0) ? 1.0 : refPosArray[i].w);
      else
         lodColor = float3(0, 0, 1); //the atlas tier is always the flat ambient color

      lodVizColor += c * c * weightScale * lodColor;
   }
   return float4(lodVizColor, 1);
#endif

#if DEBUGVIZ_CONTRIB == 1
   float3 finalContribColor = float3(0, 0, 0);
   for (i = 0; i < totalProbes; i++)
   {
      float influence;
      int probeFlags;
      float c = probeWeight(i, surface.P, influence, probeFlags);
      finalContribColor += c * c * weightScale * (0.5 + 0.5 * sin(float3(0.0, 2.0944, 4.1888) + (float)(i + 1) * 2.39996));
   }
   return float4(finalContribColor, 1);
#endif

   //The probes' weights add up to probeShare.
   alpha -= probeShare;

#endif

   float3 irradiance = float3(0, 0, 0);
   float3 specular = float3(0, 0, 0);

   if (SkylightDamp>0)
      wetAmmout += alpha;

   dampen(surface, TORQUE_SAMPLER2D_MAKEARG(WetnessTexture), accumTime, wetAmmout*dampness);
   
   // Radiance (Specular)
   float lod = 0;
#if DEBUGVIZ_SPECCUBEMAP == 0
   lod = roughnessToMipLevel(surface.roughness, cubeMips);
#elif DEBUGVIZ_SPECCUBEMAP == 1  
   lod = 0;
#endif  

#if SKYLIGHT_ONLY == 0 
   for (i = 0; i < totalProbes; i++)
   {
      float influence;
      int probeFlags;
      float c = probeWeight(i, surface.P, influence, probeFlags);
      float contrib = c * c * weightScale;
      if (contrib > 0.0f)
      {
         if (i < numProbes)
         {
            //High LOD: full cubemaps
            int cubemapIdx = probeConfigData[i].a;
            float3 dir = boxProject(surface.P-refPosArray[i].xyz, surface.R, worldToObjArray[i], refScaleArray[i].xyz, probePosArray[i].xyz);

            float3 probeIrradiance = TORQUE_TEXCUBEARRAYLOD(irradianceCubemapAR, dir, cubemapIdx, 0).xyz;
            float3 probeSpecular = TORQUE_TEXCUBEARRAYLOD(specularCubemapAR, dir, cubemapIdx, lod).xyz;

            //Ease to this probe's low LOD ambient color at-distance
            if (probePosArray[i].w >= 0.0 && refPosArray[i].w < 1.0)
            {
               float cubemapShare = refPosArray[i].w;
               int atlasRow = (int)probeAtlasRow[i].x;
               if (atlasRow >= 0)
               {
                  ProbeInfo highProbe = (ProbeInfo)0;
                  loadProbeInfoColor(TORQUE_SAMPLER2D_MAKEARG(probeAtlas), atlasRow, highProbe);
                  probeIrradiance = lerp(toGamma(highProbe.ambientCol), probeIrradiance, cubemapShare);
                  probeSpecular = lerp(highProbe.ambientCol, probeSpecular, cubemapShare);
               }
            }

            irradiance += probeIrradiance * contrib;
            specular += probeSpecular * contrib;
         }
         else
         {
            //Low LOD. Take the baked ambient color for both irrad and specular
            ProbeInfo lowProbe = (ProbeInfo)0;
            loadProbeInfoColor(TORQUE_SAMPLER2D_MAKEARG(probeAtlas), (int)probeLowLodList[i - numProbes].x, lowProbe);

            irradiance += toGamma(lowProbe.ambientCol) * contrib;
            specular += lowProbe.ambientCol * contrib;
         }
      }
   }
#endif 
   if(skylightCubemapIdx != -1 && alpha >= 0.001)
   { 
      irradiance = lerp(irradiance,TORQUE_TEXCUBEARRAYLOD(irradianceCubemapAR, surface.N, skylightCubemapIdx, 0).xyz,alpha);
      specular = lerp(specular,TORQUE_TEXCUBEARRAYLOD(specularCubemapAR, surface.R, skylightCubemapIdx, lod).xyz,alpha);
   }
   else if (skylightCubemapIdx == -1 && alpha >= 0.001)
   {
      //No skylight: what the probes don't cover falls back to the scene's ambient color (the sun's) so it isn't
      //black. Outside a capture the result is scaled by ambientScale below, so that's divided back out here
      float3 fallbackScale = float3(1.0, 1.0, 1.0);
      if (isCapturing != 1)
         fallbackScale = max(lerp(ambientColor, float3(1.0, 1.0, 1.0), interiorAmt), float3(0.0001, 0.0001, 0.0001));
      float3 fallbackLight = ambientColor / fallbackScale;
      irradiance = lerp(irradiance, fallbackLight, alpha);
      specular = lerp(specular, fallbackLight, alpha);
   }

#ifdef USE_RT_GI
   float4 rtGIValue = TORQUE_TEX2DLOD(rtGI, float4(viewportCoordToRenderTarget(IN.uv0.xy, rtParams10), 0, 0));
   irradiance = lerp(irradiance, rtGIValue.rgb, rtGIValue.a);
#endif

#ifdef USE_RT_REFLECTION
   float4 rtRefl = TORQUE_TEX2DLOD(rtReflection, float4(viewportCoordToRenderTarget(IN.uv0.xy, rtParams9), 0, 0));
   specular = specular * (1.0 - rtRefl.a) + rtRefl.rgb;
#endif

#if DEBUGVIZ_SPECCUBEMAP == 1 && DEBUGVIZ_DIFFCUBEMAP == 0
   return float4(specular, 1);  
#elif DEBUGVIZ_DIFFCUBEMAP == 1
   return float4(irradiance, 1);
#endif   

   float2 envBRDF = TORQUE_TEX2DLOD(BRDFTexture, float4(surface.NdotV, surface.roughness,0,0)).rg;
   float3 diffuse = irradiance * lerp(surface.baseColor.rgb, float3(0.04f,0.04f,0.04f), surface.metalness); 
   float3 specularCol = (specular * surface.f0 * envBRDF.x + envBRDF.y)*surface.metalness; 
   // A shape's wet coat: its water film reflects as water does, on non-metal too (the RT reflection in
   // specular when it is traced)
   specularCol += specular * (0.04 * envBRDF.x + envBRDF.y) * (1.0 - surface.metalness) * weatherCoatWetness(surface.matFlag);

   float horizonOcclusion = 1.3;
   float horizon = saturate( 1 + horizonOcclusion * dot(surface.R, surface.N));
   horizon *= horizon;
   
   // Final color output after environment lighting
   float3 finalColor = diffuse + specularCol*horizon;
   finalColor *= surface.ao;
   
   if(isCapturing == 1) 
      return float4(lerp(finalColor, surface.baseColor.rgb,surface.metalness),0);
   else
   {
      float3 ambientScale = lerp(ambientColor, float3(1.0, 1.0, 1.0), interiorAmt);

      //How much of the sun to reduce, written to alpha.
      float sunDarken = 0.0;
#if INTERIOR_SUN_ALPHA == 1 && SKYLIGHT_ONLY == 0
      if (getFlag(surface.matFlag, 0) && surface.depth < 0.9999)
      {
         float zDist = zNearFar.x + zNearFar.y * surface.depth;
         float gate = saturate((zDist - interiorSunFade.x) * interiorSunFade.y);
         sunDarken = saturate(interiorAmt) * gate * (1.0 - interiorSunResidual);
      }
#endif
      return float4((finalColor*ambientScale), sunDarken);
   }
}
