//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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

#include "platform/platform.h"
#include "lighting/advanced/hlsl/deferredShadingFeaturesHLSL.h"

#include "lighting/advanced/advancedLightBinManager.h"
#include "shaderGen/langElement.h"
#include "shaderGen/shaderOp.h"
#include "shaderGen/conditionerFeature.h"
#include "renderInstance/renderDeferredMgr.h"
#include "materials/processedMaterial.h"
#include "materials/materialFeatureTypes.h"
#include "shaderGen/shaderGen.h"


//****************************************************************************
// Deferred Shading Features
//****************************************************************************
U32 DeferredOrmMapHLSL::getOutputTargets(const MaterialFeatureData& fd) const
{
   return fd.features[MFT_isDeferred] ? ShaderFeature::RenderTarget2 : ShaderFeature::DefaultTarget;
}

void DeferredOrmMapHLSL::processPix( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd )
{
   // Get the texture coord.
   Var *texCoord = getInTexCoord( "texCoord", "float2", componentList );

   MultiLine* meta = new MultiLine;
   Var* ormConfig;
   if (fd.features[MFT_isDeferred])
   {
      ormConfig = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget2));
      if (!ormConfig)
      {
         // create material var
         ormConfig = new Var;
         ormConfig->setType("fragout");
         ormConfig->setName(getOutputTargetVarName(ShaderFeature::RenderTarget2));
         ormConfig->setStructName("OUT");
      }
   }
   else
   {
      ormConfig = (Var*)LangElement::find("ORMConfig");
      if (!ormConfig)
      {
         ormConfig = new Var("ORMConfig", "float4");
         meta->addStatement(new GenOp("   @;\r\n", new DecOp(ormConfig)));
      }
   }

   // create texture var
   Var * ormMap = new Var;
   ormMap->setType( "SamplerState" );
   ormMap->setName( "ORMConfigMap" );
   ormMap->uniform = true;
   ormMap->sampler = true;
   ormMap->constNum = Var::getTexUnitNum();

   Var* ormMapTex = new Var;
   ormMapTex->setName("ORMConfigMapTex");
   ormMapTex->setType("Texture2D");
   ormMapTex->uniform = true;
   ormMapTex->texture = true;
   ormMapTex->constNum = ormMap->constNum;
   LangElement *texOp = new GenOp("@.Sample(@, @)", ormMapTex, ormMap, texCoord);
   
   Var *metalness = (Var*)LangElement::find("metalness");
   if (!metalness) metalness = new Var("metalness", "float");
   Var *roughness = (Var*)LangElement::find("roughness");
   if (!roughness) roughness = new Var("roughness", "float");
   Var* ao = (Var*)LangElement::find("ao");
   if (!ao) ao = new Var("ao", "float");


   meta->addStatement(new GenOp("   @.gba = @.rgb;\r\n", ormConfig, texOp));
   if (fd.features[MFT_AOStrength])
   {
      Var* aoStrength = new Var("aoStrength", "float");
      aoStrength->uniform = true;
      aoStrength->constSortPos = cspPotentialPrimitive;
      meta->addStatement(new GenOp("   @.g = 1.0 - (1.0 - @.g) * @;\r\n", ormConfig, ormConfig, aoStrength));
   }

   meta->addStatement(new GenOp("   @ = @.g;\r\n", new DecOp(ao), ormConfig));
   meta->addStatement(new GenOp("   @ = @.b;\r\n", new DecOp(roughness), ormConfig));
   if (fd.features[MFT_InvertRoughness])
   {
      meta->addStatement(new GenOp("   @.b = 1.0-@.b;\r\n", ormConfig, ormConfig));
      meta->addStatement(new GenOp("   @ = 1.0-@;\r\n", roughness, roughness));
   }
   meta->addStatement(new GenOp("   @ = @.a;\r\n", new DecOp(metalness), ormConfig));

   output = meta;
}

ShaderFeature::Resources DeferredOrmMapHLSL::getResources( const MaterialFeatureData &fd )
{
   Resources res; 
   res.numTex = 1;
   res.numTexReg = 1;

   return res;
}

void DeferredOrmMapHLSL::setTexData(   Material::StageData &stageDat,
                                       const MaterialFeatureData &fd,
                                       RenderPassData &passData,
                                       U32 &texIndex )
{
   GFXTextureObject *tex = stageDat.getTex(MFT_OrmMap);
   if ( tex )
   {
      passData.mTexType[ texIndex ] = Material::Standard;
      passData.mSamplerNames[ texIndex ] = "ORMConfigMap";
      passData.mTexSlot[ texIndex++ ].texObject = tex;
   }
}

void DeferredOrmMapHLSL::processVert( Vector<ShaderComponent*> &componentList,
                                       const MaterialFeatureData &fd )
{
   MultiLine *meta = new MultiLine;
   getOutTexCoord(   "texCoord", 
                     "float2", 
                     fd.features[MFT_TexAnim], 
                     meta, 
                     componentList );
   output = meta;
}

U32 MatInfoFlagsHLSL::getOutputTargets(const MaterialFeatureData& fd) const
{
   return fd.features[MFT_isDeferred] ? ShaderFeature::RenderTarget2 : ShaderFeature::DefaultTarget;
}

// Material Info Flags -> Red ( Flags ) of Material Info Buffer.
void MatInfoFlagsHLSL::processPix( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd )
{
   // search for material var
   Var* ormConfig;
   if (fd.features[MFT_isDeferred])
   {
      ormConfig = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget2));
      if (!ormConfig)
      {
         // create material var
         ormConfig = new Var;
         ormConfig->setType("fragout");
         ormConfig->setName(getOutputTargetVarName(ShaderFeature::RenderTarget2));
         ormConfig->setStructName("OUT");
      }
   }
   else
   {
      ormConfig = (Var*)LangElement::find("ORMConfig");
      if (!ormConfig) ormConfig = new Var("ORMConfig", "float4");
   }

   Var *matInfoFlags = new Var;
   matInfoFlags->setType( "float" );
   matInfoFlags->setName( "matInfoFlags" );
   matInfoFlags->uniform = true;
   matInfoFlags->constSortPos = cspPotentialPrimitive;

   output = new GenOp( "   @.r = @;\r\n", ormConfig, matInfoFlags );
}

U32 ORMConfigVarsHLSL::getOutputTargets(const MaterialFeatureData& fd) const
{
   return fd.features[MFT_isDeferred] ? ShaderFeature::RenderTarget2 : ShaderFeature::DefaultTarget;
}

void ORMConfigVarsHLSL::processPix( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd )
{
   MultiLine* meta = new MultiLine;
   Var* ormConfig;
   if (fd.features[MFT_isDeferred])
   {
      ormConfig = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget2));
      if (!ormConfig)
      {
         // create material var
         ormConfig = new Var;
         ormConfig->setType("fragout");
         ormConfig->setName(getOutputTargetVarName(ShaderFeature::RenderTarget2));
         ormConfig->setStructName("OUT");
      }
   }
   else
   {
      ormConfig = (Var*)LangElement::find("ORMConfig");
      if (!ormConfig) ormConfig = new Var("ORMConfig", "float4");
      meta->addStatement(new GenOp("   @;\r\n", new DecOp(ormConfig)));
   }
   Var *metalness = new Var("metalness", "float");
   metalness->uniform = true;
   metalness->constSortPos = cspPotentialPrimitive;

   Var *roughness = new Var("roughness", "float");
   roughness->uniform = true;
   roughness->constSortPos = cspPotentialPrimitive;

   //matinfo.g slot reserved for AO later
   meta->addStatement(new GenOp("   @.g = 1.0;\r\n", ormConfig));
   // No ORM map: invertRoughness doesn't apply to the roughness constant.
   // (It used to write 1-roughness back to the uniform after storing it,
   // which had no effect on D3D11 and doesn't compile under DXC or GLSL.)
   meta->addStatement(new GenOp("   @.b = @;\r\n", ormConfig, roughness));
   meta->addStatement(new GenOp("   @.a = @;\r\n", ormConfig, metalness));
   output = meta;
}

U32 GlowMapHLSL::getOutputTargets(const MaterialFeatureData& fd) const
{
   return fd.features[MFT_isDeferred] ? ShaderFeature::RenderTarget3 : ShaderFeature::DefaultTarget;
}

//deferred emissive
void GlowMapHLSL::processPix(Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd)
{
   Var* texCoord = getInTexCoord("texCoord", "float2", componentList);

   // create texture var
   Var* glowMap = new Var;
   glowMap->setType("SamplerState");
   glowMap->setName("glowMap");
   glowMap->uniform = true;
   glowMap->sampler = true;
   glowMap->constNum = Var::getTexUnitNum();

   Var* glowMapTex = new Var;
   glowMapTex->setName("glowMapTex");
   glowMapTex->setType("Texture2D");
   glowMapTex->uniform = true;
   glowMapTex->texture = true;
   glowMapTex->constNum = glowMap->constNum;
   LangElement* texOp = new GenOp("@.Sample(@, @)", glowMapTex, glowMap, texCoord);

   Var* glowMul = new Var("glowMul", "float");
   glowMul->uniform = true;
   glowMul->constSortPos = cspPotentialPrimitive;

   Var *targ = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::DefaultTarget));
   if (fd.features[MFT_isDeferred])
   {
      targ = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget3));
      if (!targ)
      {
         // create scene color target var
         targ = new Var;
         targ->setType("fragout");
         targ->setName(getOutputTargetVarName(ShaderFeature::RenderTarget3));
         targ->setStructName("OUT");
         output = new GenOp("@ = float4(pow(max(@.rgb*@,0.0),3.54406804435),0);", targ, texOp, glowMul);
      }
      else
      {
         output = new GenOp("@ += float4(pow(max(@.rgb*@,0.0),3.54406804435),0);", targ, texOp, glowMul);
      }
   }
   else
   {
      output = new GenOp("@ += float4(pow(max(@.rgb*@,0.0),3.54406804435),@.a);", targ, texOp, glowMul, targ);
   }

}

ShaderFeature::Resources GlowMapHLSL::getResources(const MaterialFeatureData& fd)
{
   Resources res;
   res.numTex = 1;
   res.numTexReg = 1;

   return res;
}

void GlowMapHLSL::setTexData(Material::StageData& stageDat,
   const MaterialFeatureData& fd,
   RenderPassData& passData,
   U32& texIndex)
{
   GFXTextureObject* tex = stageDat.getTex(MFT_GlowMap);
   if (tex)
   {
      passData.mTexType[texIndex] = Material::Standard;
      passData.mSamplerNames[texIndex] = "glowMap";
      passData.mTexSlot[texIndex++].texObject = tex;
   }
}

U32 EmissiveColorHLSL::getOutputTargets(const MaterialFeatureData& fd) const
{
   return fd.features[MFT_isDeferred] ? ShaderFeature::RenderTarget3 : ShaderFeature::DefaultTarget;
}

void EmissiveColorHLSL::processPix(Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd)
{
   // Already times emissiveStrength, linear.
   Var* emissiveColor = new Var("emissiveColor", "float4");
   emissiveColor->uniform = true;
   emissiveColor->constSortPos = cspPotentialPrimitive;

   Var* targ;
   if (fd.features[MFT_isDeferred])
   {
      targ = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget3));
      if (!targ)
      {
         // create scene color target var
         targ = new Var;
         targ->setType("fragout");
         targ->setName(getOutputTargetVarName(ShaderFeature::RenderTarget3));
         targ->setStructName("OUT");
         output = new GenOp("   @ = float4(@.rgb, 0);\r\n", targ, emissiveColor);
         return;
      }
   }
   else
   {
      targ = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::DefaultTarget));
      if (!targ)
      {
         output = NULL;
         return;
      }
   }
   output = new GenOp("   @.rgb += @.rgb;\r\n", targ, emissiveColor);
}

//****************************************************************************
// Hair tangent
//****************************************************************************

U32 HairTangentHLSL::getOutputTargets(const MaterialFeatureData& fd) const
{
   return fd.features[MFT_isDeferred] ? ShaderFeature::RenderTarget2 : ShaderFeature::DefaultTarget;
}

// A shadow map's pass (ShadowMaterialHook): depth out, not the G-buffer.
static bool hairShadowPass(const MaterialFeatureData& fd)
{
   return !fd.features[MFT_isDeferred] && (fd.features[MFT_EyeSpaceDepthOut] || fd.features[MFT_DepthOut]);
}

void HairTangentHLSL::processVert(Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd)
{
   const bool shadow = hairShadowPass(fd);
   if (!fd.features[MFT_isDeferred] && !shadow)
      return;
   MultiLine* meta = new MultiLine;
   output = meta;

   // The shadow pass has no vertex colour feature: the opacity in its alpha,
   // for the dither below.
   if (shadow && !LangElement::find("vertColor"))
   {
      Var* inColor = (Var*)LangElement::find("diffuse");
      if (inColor)
      {
         ShaderConnector* connect = dynamic_cast<ShaderConnector*>(componentList[C_CONNECTOR]);
         Var* outColor = connect->getElement(RT_COLOR);
         outColor->setName("vertColor");
         outColor->setStructName("OUT");
         outColor->setType("float4");
         meta->addStatement(new GenOp("   @ = @;\r\n", outColor, inColor));
      }
   }

   ShaderConnector* connectComp = dynamic_cast<ShaderConnector*>(componentList[C_CONNECTOR]);
   Var* outTangent = connectComp->getElement(RT_TEXCOORD);
   outTangent->setName("hairTangent");
   outTangent->setStructName("OUT");
   outTangent->setType("float3");

   Var* inTangent = (Var*)LangElement::find("T");
   if (!inTangent)
   {
      meta->addStatement(new GenOp("   @ = float3(0, 0, 1);\r\n", outTangent));
      return;
   }
   Var* objTrans = getObjTrans(componentList, fd.features[MFT_UseInstancing], meta);
   if (String::compare((const char*)objTrans->type, "float4x4") == 0)
      meta->addStatement(new GenOp("   @ = mul(@, float4(@.xyz, 0)).xyz;\r\n", outTangent, objTrans, inTangent));
   else
      meta->addStatement(new GenOp("   @ = mul(@, @.xyz);\r\n", outTangent, objTrans, inTangent));

   // A point light's paraboloid map isn't a linear projection: there the
   // strand's axis and the points the LOD measures go through the same
   // mapping as the vertex (ParaboloidVertTransform's, before this), on the
   // vertex's side of the map.
   const bool paraboloid = shadow && fd.features[MFT_ParaboloidVertTransform];
   const bool singlePass = fd.features[MFT_IsSinglePassParaboloid];
   // Strands narrower than a pixel: rasterized as they are, they'd hit a
   // pixel here and there, a strand a dotted run of solid pixels. Each
   // ribbon is widened on screen to half a pixel either side of its axis and keeps the share of its pixels it really covers (the dither in
   // processPix), so a strand stays one line and fades as it thins, as the
   // path tracer's do. In a shadow map the same by its texels, so a thin
   // strand casts a faint, unbroken shadow, not a dotted one.
   Var* outCoverage = connectComp->getElement(RT_TEXCOORD);
   // x the share covered, y the strand's number, z the place along the
   // strand in pixels' steps and w its own number (for a dither that stays
   // on the strand; y is scaled by the LOD below)
   outCoverage->setName("hairCoverage");
   outCoverage->setStructName("OUT");
   outCoverage->setType("float4");
   Var* offset = (Var*)LangElement::find("tcHAIROFFSET");
   Var* outPosition = (Var*)LangElement::find("hpos");
   Var* inPosition = (Var*)LangElement::find("inPosition");
   if (!inPosition)
      inPosition = (Var*)LangElement::find("position");
   if (!offset || !outPosition || !inPosition)
   {
      meta->addStatement(new GenOp("   @ = float4(1.0, -1.0, 0.0, 0.0);\r\n", outCoverage));
      return;
   }
   // The viewport's pixels: a sun's cascade draws into one tile of its map.
   Var* oneOverTargetSize = (Var*)LangElement::find("oneOverViewportSize");
   if (!oneOverTargetSize)
   {
      oneOverTargetSize = new Var("oneOverViewportSize", "float2");
      oneOverTargetSize->uniform = true;
      oneOverTargetSize->constSortPos = cspPass;
   }
   Var* modelview = paraboloid ? getWorldView(componentList, fd.features[MFT_UseInstancing], meta) :
                                 getModelView(componentList, fd.features[MFT_UseInstancing], meta);
   // A point in the hair's space onto the map (paraboloid) or the screen, in
   // its normalized coordinates.
   auto project = [&](const char* name, const char* point)
   {
      if (!paraboloid)
      {
         meta->addStatement(new GenOp(String::ToString("   float4 %s4 = mul(@, float4(%s, 1));\r\n", name, point).c_str(), modelview));
         meta->addStatement(new GenOp(String::ToString("   float2 %s = %s4.xy / %s4.w;\r\n", name, name, name).c_str()));
         return;
      }
      meta->addStatement(new GenOp(String::ToString("   float4 %s4 = mul(@, float4(%s, 1)).xzyw;\r\n", name, point).c_str(), modelview));
      if (singlePass)
         meta->addStatement(new GenOp(String::ToString("   if (isBack) %s4.z = -%s4.z;\r\n", name, name).c_str()));
      meta->addStatement(new GenOp(String::ToString("   %s4.xyz /= length(%s4.xyz);\r\n   %s4.z += 1.0;\r\n", name, name, name).c_str()));
      meta->addStatement(new GenOp(String::ToString("   float2 %s = %s4.xy / %s4.z * atlasScale.xy + %s;\r\n", name, name, name,
         singlePass ? "float2(isBack ? 0.5 : -0.5, 0.0)" : "atlasXOffset").c_str()));
   };
   meta->addStatement(new GenOp("   float3 hairAxisPoint = @.xyz - @.xyz;\r\n", inPosition, offset));
   project("hairAxisNdc", "hairAxisPoint");
   meta->addStatement(new GenOp("   float2 hairSide = @.xy / @.w - hairAxisNdc;\r\n", outPosition, outPosition));
   meta->addStatement(new GenOp("   float hairHalfPixels = length(hairSide * 0.5 / @);\r\n", oneOverTargetSize));
   // Lines (no offset) as they are; a ribbon seen edge on (the other one
   // shows the strand then) up to 8 times, mostly dithered away.
   meta->addStatement(new GenOp("   float hairWiden = hairHalfPixels > 1e-6 ? clamp(0.5 / hairHalfPixels, 1.0, 8.0) : 1.0;\r\n"));
   meta->addStatement(new GenOp("   @.xy = (hairAxisNdc + hairSide * hairWiden) * @.w;\r\n", outPosition, outPosition));
   // Along the strand (the hair's own space, so it moves with it): steps
   // about a pixel long, their length a power of two of the pixel's size
   // there, so panning and turning leave them where they are. The pixel's
   // size from the larger of the strand's width and a step along it on
   // screen (one of them is seen whole, whichever way the strand points).
   meta->addStatement(new GenOp("   float3 hairDir = normalize(@.xyz + 1e-12);\r\n", inTangent));
   meta->addStatement(new GenOp("   float3 hairStepPoint = hairAxisPoint + hairDir * length(@.xyz);\r\n", offset));
   project("hairStepNdc", "hairStepPoint");
   meta->addStatement(new GenOp("   float hairAlongPixels = length((hairStepNdc - hairAxisNdc) * 0.5 / @);\r\n", oneOverTargetSize));
   meta->addStatement(new GenOp("   float hairPixel = length(@.xyz) / max(max(hairHalfPixels, hairAlongPixels), 1e-6);\r\n", offset));
   meta->addStatement(new GenOp("   float hairAlong = dot(@.xyz - @.xyz, hairDir) / exp2(round(log2(max(hairPixel, 1e-6))));\r\n",
                                inPosition, offset));
   // LOD: the strand's number (fraction) and root half width (whole part,
   // 10 um steps; 0 none). Where its root is under a pixel wide, about as
   // many strands as a pixel holds are drawn (those numbered below that
   // share, the rest collapsed to nothing) and each kept covers that much
   // more of its pixels: the same look, far fewer pixels drawn. Decided by
   // the hair's middle, so a strand goes as one: pixels a unit there,
   // whichever way it's turned, from its three axes on screen.
   meta->addStatement(new GenOp("   float hairRand = frac(@.w);\r\n", offset));
   meta->addStatement(new GenOp("   float hairRootHalf = floor(@.w) * 1e-5;\r\n", offset));
   meta->addStatement(new GenOp("   float hairLod = 1.0;\r\n"));
   // The hair's middle on the map or screen (one behind the camera: no LOD).
   if (paraboloid)
      meta->addStatement(new GenOp("   bool hairLodOn = hairRootHalf > 0.0;\r\n"));
   else
   {
      meta->addStatement(new GenOp("   float4 hairO = mul(@, float4(0, 0, 0, 1));\r\n", modelview));
      meta->addStatement(new GenOp("   bool hairLodOn = hairRootHalf > 0.0 && hairO.w > 1e-4;\r\n"));
   }
   meta->addStatement(new GenOp("   if (hairLodOn)\r\n   {\r\n"));
   meta->addStatement(new GenOp("      float2 hairPx = 0.5 / @;\r\n", oneOverTargetSize));
   project("hairO2", "float3(0, 0, 0)");
   project("hairOXn", "float3(0.01, 0, 0)");
   project("hairOYn", "float3(0, 0.01, 0)");
   project("hairOZn", "float3(0, 0, 0.01)");
   meta->addStatement(new GenOp("      float2 hairDX = (hairOXn - hairO2) * hairPx;\r\n"));
   meta->addStatement(new GenOp("      float2 hairDY = (hairOYn - hairO2) * hairPx;\r\n"));
   meta->addStatement(new GenOp("      float2 hairDZ = (hairOZn - hairO2) * hairPx;\r\n"));
   meta->addStatement(new GenOp("      float hairPerUnit = sqrt((dot(hairDX, hairDX) + dot(hairDY, hairDY) + dot(hairDZ, hairDZ)) * 0.5) * 100.0;\r\n"));
   meta->addStatement(new GenOp("      hairLod = clamp(2.0 * hairRootHalf * hairPerUnit, 0.05, 1.0);\r\n   }\r\n"));
   meta->addStatement(new GenOp("   if (hairRand >= hairLod) @ = float4(0, 0, -1, 1);\r\n", outPosition));
   meta->addStatement(new GenOp("   @ = float4(1.0 / (hairWiden * hairLod), hairRand / hairLod, hairAlong, hairRand);\r\n", outCoverage));
}

void HairTangentHLSL::processPix(Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd)
{
   const bool shadow = hairShadowPass(fd);
   if (!fd.features[MFT_isDeferred] && !shadow)
      return;
   MultiLine* meta = new MultiLine;
   output = meta;

   ShaderConnector* connectComp = dynamic_cast<ShaderConnector*>(componentList[C_CONNECTOR]);
   Var* tangent = connectComp->getElement(RT_TEXCOORD);
   tangent->setName("hairTangent");
   tangent->setStructName("IN");
   tangent->setType("float3");

   // In a shadow map, only the dither: strands cast the share of their
   // shadow their opacity says, as they hide that share of what's behind.
   if (shadow)
   {
      Var* vertColor = (Var*)LangElement::find("vertColor");
      if (!vertColor && (vertColor = connectComp->getElement(RT_COLOR)) != NULL)
      {
         vertColor->setName("vertColor");
         vertColor->setStructName("IN");
         vertColor->setType("float4");
      }
      Var* coverage = NULL;
      {
         coverage = connectComp->getElement(RT_TEXCOORD);
         coverage->setName("hairCoverage");
         coverage->setStructName("IN");
         coverage->setType("float4");
      }
      _addDither(meta, componentList, tangent, vertColor, coverage);
      return;
   }

   Var* ormConfig = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget2));
   if (!ormConfig)
   {
      ormConfig = new Var;
      ormConfig->setType("fragout");
      ormConfig->setName(getOutputTargetVarName(ShaderFeature::RenderTarget2));
      ormConfig->setStructName("OUT");
   }
   // Octahedral, 0-1 (lighting.hlsl's hairTangentDecode undoes it).
   Var* oct = new Var("hairOct", "float2");
   meta->addStatement(new GenOp("   float3 hairT = @ / max(abs(@.x) + abs(@.y) + abs(@.z), 1e-6);\r\n",
                                tangent, tangent, tangent, tangent));
   meta->addStatement(new GenOp("   @ = hairT.z >= 0.0 ? hairT.xy : (1.0 - abs(hairT.yx)) * float2(hairT.x >= 0.0 ? 1.0 : -1.0, hairT.y >= 0.0 ? 1.0 : -1.0);\r\n",
                                new DecOp(oct)));
   meta->addStatement(new GenOp("   @.g = @.x * 0.5 + 0.5;\r\n", ormConfig, oct));
   meta->addStatement(new GenOp("   @.a = @.y * 0.5 + 0.5;\r\n", ormConfig, oct));

   Var* coverage = connectComp->getElement(RT_TEXCOORD);
   coverage->setName("hairCoverage");
   coverage->setStructName("IN");
   coverage->setType("float4");
   _addDither(meta, componentList, tangent, (Var*)LangElement::find("vertColor"), coverage);
}

void HairTangentHLSL::_addDither(MultiLine* meta, Vector<ShaderComponent*>& componentList, Var* tangent, Var* vertColor,
                                 Var* coverage)
{
   // See-through strands (the vertices' alpha, their opacity): a dither
   // keeps that share of the pixels. With the strand's number (ribbons),
   // by a hash of it and the pixel-sized step along it, so the pattern
   // stays on the strand as the view moves; else (lines) a pattern over
   // the screen (or the shadow map) offset by the strand's direction, so
   // strands over one another don't line up.
   if (!vertColor && !coverage)
      return;
   Var* vpos = getInVpos(meta, componentList);
   meta->addStatement(new GenOp("   float hairDither = frac(52.9829189 * frac(dot(@.xy, float2(0.06711056, 0.00583715))));\r\n", vpos));
   meta->addStatement(new GenOp("   hairDither = frac(hairDither + frac(sin(dot(@, float3(12.9898, 78.233, 37.719))) * 43758.5453));\r\n", tangent));
   if (coverage)
   {
      meta->addStatement(new GenOp("   if (@.y >= 0.0)\r\n   {\r\n", coverage));
      meta->addStatement(new GenOp("      uint hairH = asuint((int)floor(@.z)) * 0x9E3779B9u ^ (uint)(@.w * 16777216.0) * 0x85EBCA6Bu;\r\n", coverage, coverage));
      meta->addStatement(new GenOp("      hairH ^= hairH >> 16; hairH *= 0x7FEB352Du; hairH ^= hairH >> 15; hairH *= 0x846CA68Bu; hairH ^= hairH >> 16;\r\n"));
      meta->addStatement(new GenOp("      hairDither = (hairH >> 8) * (1.0 / 16777216.0);\r\n   }\r\n"));
   }
   // The share kept: the strand's opacity, times the share of the widened
   // ribbon it covers. With the strand's own number (y, 0-1; below 0 where
   // there is none) whole strands are kept or not, so each stays one line
   // and thins out at its tip, where a dither over the pixels would break
   // every strand into dots (nothing here averages frames).
   if (vertColor && coverage)
      meta->addStatement(new GenOp("   float hairKeep = @.a * @.x;\r\n", vertColor, coverage));
   else if (vertColor)
      meta->addStatement(new GenOp("   float hairKeep = @.a;\r\n", vertColor));
   else
      meta->addStatement(new GenOp("   float hairKeep = @.x;\r\n", coverage));
   // How much each: the more of a strand is kept, the more it's kept whole
   // (a line up close); the less, the more by the pixel (a faint, far or
   // see-through strand as fine fuzz, as the path tracer shows it, not as
   // fewer, coarser strands). The strands' numbers are spread evenly over
   // 0-1, so the threshold is too, whatever the pixel's share of it: the
   // share of pixels kept stays the strand's.
   if (coverage)
      meta->addStatement(new GenOp("   if (@.y >= 0.0) hairDither = frac(@.y + hairDither * (1.0 - hairKeep) * (1.0 - hairKeep));\r\n", coverage, coverage));
   meta->addStatement(new GenOp("   if (hairKeep < 0.999) clip(hairKeep - hairDither - 1e-4);\r\n"));
}

//****************************************************************************
// Skin scatter
//****************************************************************************

U32 SkinScatterHLSL::getOutputTargets(const MaterialFeatureData& fd) const
{
   return fd.features[MFT_isDeferred] ? ShaderFeature::RenderTarget2 : ShaderFeature::DefaultTarget;
}

void SkinScatterHLSL::processPix(Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd)
{
   if (!fd.features[MFT_isDeferred])
      return;
   MultiLine* meta = new MultiLine;
   output = meta;

   Var* ormConfig = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget2));
   if (!ormConfig)
   {
      ormConfig = new Var;
      ormConfig->setType("fragout");
      ormConfig->setName(getOutputTargetVarName(ShaderFeature::RenderTarget2));
      ormConfig->setStructName("OUT");
   }

   Var* scatter = new Var("subSurfaceScatter", "float");
   scatter->uniform = true;
   scatter->constSortPos = cspPotentialPrimitive;

   if (fd.features[MFT_SkinScatterMap])
   {
      Var* texCoord = getInTexCoord("texCoord", "float2", componentList);
      Var* ssMap = new Var;
      ssMap->setType("SamplerState");
      ssMap->setName("subSurfaceMap");
      ssMap->uniform = true;
      ssMap->sampler = true;
      ssMap->constNum = Var::getTexUnitNum();

      Var* ssMapTex = new Var;
      ssMapTex->setName("subSurfaceMapTex");
      ssMapTex->setType("Texture2D");
      ssMapTex->uniform = true;
      ssMapTex->texture = true;
      ssMapTex->constNum = ssMap->constNum;
      meta->addStatement(new GenOp("   @.a = saturate(@.Sample(@, @).r * @);\r\n", ormConfig, ssMapTex, ssMap, texCoord, scatter));
   }
   else
      meta->addStatement(new GenOp("   @.a = saturate(@);\r\n", ormConfig, scatter));
}

ShaderFeature::Resources SkinScatterHLSL::getResources(const MaterialFeatureData& fd)
{
   Resources res;
   if (fd.features[MFT_SkinScatterMap])
   {
      res.numTex = 1;
      res.numTexReg = 1;
   }
   return res;
}

void SkinScatterHLSL::setTexData(Material::StageData& stageDat,
   const MaterialFeatureData& fd,
   RenderPassData& passData,
   U32& texIndex)
{
   if (!fd.features[MFT_SkinScatterMap])
      return;
   GFXTextureObject* tex = stageDat.getTex(MFT_SkinScatterMap);
   if (tex)
   {
      passData.mTexType[texIndex] = Material::Standard;
      passData.mSamplerNames[texIndex] = "subSurfaceMap";
      passData.mTexSlot[texIndex++].texObject = tex;
   }
}

//****************************************************************************
// Weather coat
//****************************************************************************

WeatherCoatHLSL::WeatherCoatHLSL()
   : mDep(ShaderGen::smCommonShaderPath + String("/weatherCoat.hlsl"))
{
   addDependency(&mDep);
}

U32 WeatherCoatHLSL::getOutputTargets(const MaterialFeatureData& fd) const
{
   return fd.features[MFT_isDeferred] ? (ShaderFeature::RenderTarget1 | ShaderFeature::RenderTarget2) : ShaderFeature::DefaultTarget;
}

void WeatherCoatHLSL::processVert(Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd)
{
   if (!fd.features[MFT_isDeferred])
      return;
   MultiLine* meta = new MultiLine;
   output = meta;

   Var* inPosition = (Var*)LangElement::find("inPosition");
   if (!inPosition)
      inPosition = (Var*)LangElement::find("position");
   Var* inNormal = (Var*)LangElement::find("inNormal");
   if (!inNormal)
      inNormal = (Var*)LangElement::find("normal");
   Var* objTrans = getObjTrans(componentList, fd.features[MFT_UseInstancing], meta);

   // The object space position, and how high it is in the world over the
   // object's origin (the drops run down that)
   ShaderConnector* connectComp = dynamic_cast<ShaderConnector*>(componentList[C_CONNECTOR]);
   Var* outCoord = connectComp->getElement(RT_TEXCOORD);
   outCoord->setName("outWeatherCoord");
   outCoord->setStructName("OUT");
   outCoord->setType("float4");
   meta->addStatement(new GenOp("   @ = float4(@.xyz, mul(@, float4(@.xyz, 0)).z);\r\n", outCoord, inPosition, objTrans, inPosition));

   // The vertex normal's world z (snow lies on what faces up)
   Var* outUp = connectComp->getElement(RT_TEXCOORD);
   outUp->setName("outWeatherUp");
   outUp->setStructName("OUT");
   outUp->setType("float");
   if (inNormal)
      meta->addStatement(new GenOp("   @ = normalize(mul(@, float4(@.xyz, 0)).xyz).z;\r\n", outUp, objTrans, inNormal));
   else
      meta->addStatement(new GenOp("   @ = 1.0;\r\n", outUp));
}

void WeatherCoatHLSL::processPix(Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd)
{
   if (!fd.features[MFT_isDeferred])
      return;
   MultiLine* meta = new MultiLine;
   output = meta;

   ShaderConnector* connectComp = dynamic_cast<ShaderConnector*>(componentList[C_CONNECTOR]);
   Var* inCoord = connectComp->getElement(RT_TEXCOORD);
   inCoord->setName("weatherCoord");
   inCoord->setStructName("IN");
   inCoord->setType("float4");
   Var* inUp = connectComp->getElement(RT_TEXCOORD);
   inUp->setName("weatherUp");
   inUp->setStructName("IN");
   inUp->setType("float");

   Var* albedo = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget1));
   if (!albedo)
   {
      albedo = new Var;
      albedo->setType("fragout");
      albedo->setName(getOutputTargetVarName(ShaderFeature::RenderTarget1));
      albedo->setStructName("OUT");
   }
   Var* matInfo = (Var*)LangElement::find(getOutputTargetVarName(ShaderFeature::RenderTarget2));
   if (!matInfo)
   {
      matInfo = new Var;
      matInfo->setType("fragout");
      matInfo->setName(getOutputTargetVarName(ShaderFeature::RenderTarget2));
      matInfo->setStructName("OUT");
   }

   Var* coat = new Var("weatherCoat", "float4");
   coat->uniform = true;
   coat->constSortPos = cspPotentialPrimitive;

   meta->addStatement(new GenOp("   applyWeatherCoat(@, @, @, @, @);\r\n", albedo, matInfo, coat, inCoord, inUp));
}

ShaderFeature::Resources WeatherCoatHLSL::getResources(const MaterialFeatureData& fd)
{
   Resources res;
   if (fd.features[MFT_isDeferred])
      res.numTexReg = 2;
   return res;
}
