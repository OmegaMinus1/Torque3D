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

#include "platform/platform.h"
#include "shaderGen/HLSL/weatherFeatureHLSL.h"

#include "shaderGen/shaderGen.h"
#include "shaderGen/shaderOp.h"
#include "shaderGen/featureMgr.h"
#include "materials/materialFeatureTypes.h"
#include "materials/materialFeatureData.h"

//-----------------------------------------------------------------------------
// The weather on materials (WeatherState): the season's colours and snow lying, onto the G-buffer.
// core/rendering/shaders/weatherMaterial.hlsl has the looks; RT/rtScene.hlsl rtWeatherSurface traces the same.

WeatherFeatHLSL::WeatherFeatHLSL()
   : mDep( ShaderGen::smCommonShaderPath + String( "/weatherMaterial.hlsl" ) )
{
   addDependency( &mDep );
}

bool WeatherFeatHLSL::hasWeatherPos( const MaterialFeatureData &fd )
{
   return fd.features[MFT_isDeferred] &&
          ( fd.features[MFT_SnowCover] || ( fd.features[MFT_SeasonTint] && !fd.features[MFT_ImposterVert] ) );
}

void WeatherFeatHLSL::addOutWeatherPos( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd,
                                       MultiLine *meta )
{
   if ( LangElement::find( "outWeatherPos" ) )
      return;

   ShaderConnector *connectComp = dynamic_cast<ShaderConnector *>( componentList[C_CONNECTOR] );
   Var *outPos = connectComp->getElement( RT_TEXCOORD );
   outPos->setName( "outWeatherPos" );
   outPos->setStructName( "OUT" );
   outPos->setType( "float4" );

   // The world position, and the vertex normal's world z (snow lies on what faces up)
   meta->addStatement( new GenOp( "   @.w = 1.0;\r\n", outPos ) );
   getWsPosition( componentList, fd.features[MFT_UseInstancing], meta, new GenOp( "@.xyz", outPos ) );
   Var *inNormal = (Var*)LangElement::find( "inNormal" );
   if ( !inNormal )
      inNormal = (Var*)LangElement::find( "normal" );
   if ( inNormal )
   {
      Var *objTrans = getObjTrans( componentList, fd.features[MFT_UseInstancing], meta );
      meta->addStatement( new GenOp( "   @.w = normalize( mul( @, float4( @.xyz, 0.0 ) ).xyz ).z;\r\n", outPos, objTrans, inNormal ) );
   }
}

Var* WeatherFeatHLSL::getInWeatherPos( Vector<ShaderComponent*> &componentList )
{
   Var *inPos = (Var*)LangElement::find( "weatherPos" );
   if ( !inPos )
   {
      ShaderConnector *connectComp = dynamic_cast<ShaderConnector *>( componentList[C_CONNECTOR] );
      inPos = connectComp->getElement( RT_TEXCOORD );
      inPos->setName( "weatherPos" );
      inPos->setStructName( "IN" );
      inPos->setType( "float4" );
   }
   return inPos;
}

static Var* findTarget( const String &name )
{
   Var *target = (Var*)LangElement::find( name );
   if ( !target )
   {
      target = new Var;
      target->setType( "fragout" );
      target->setName( name );
      target->setStructName( "OUT" );
   }
   return target;
}

//-----------------------------------------------------------------------------

U32 SeasonTintHLSL::getOutputTargets( const MaterialFeatureData &fd ) const
{
   return fd.features[MFT_isDeferred] ? ShaderFeature::RenderTarget1 : ShaderFeature::DefaultTarget;
}

void SeasonTintHLSL::processVert( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd )
{
   if ( !hasWeatherPos( fd ) )
      return;
   MultiLine *meta = new MultiLine;
   addOutWeatherPos( componentList, fd, meta );
   output = meta;
}

void SeasonTintHLSL::processPix( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd )
{
   if ( !fd.features[MFT_isDeferred] )
      return;

   // x spring, y autumn, z winter (each 0 .. 1; summer is none of them), w 1 while a WeatherState drives it
   Var *season = (Var*)LangElement::find( "seasonColours" );
   if ( !season )
   {
      season = new Var( "seasonColours", "float4" );
      season->uniform = true;
      season->constSortPos = cspPass;
   }
   Var *albedo = findTarget( getOutputTargetVarName( ShaderFeature::RenderTarget1 ) );

   // Leaves go red in patches in autumn, grass (GroundCover's foliage) only gold. Imposters have no place of their own
   // to pass: theirs are all one patch.
   const char *red = fd.features[MFT_Foliage] ? "0.0" : "1.0";
   if ( hasWeatherPos( fd ) )
      output = new GenOp( avar( "   @.rgb = seasonTint( @.rgb, @, @.xyz, %s );\r\n", red ), albedo, albedo, season, getInWeatherPos( componentList ) );
   else
      output = new GenOp( avar( "   @.rgb = seasonTint( @.rgb, @, float3( 0.0, 0.0, 0.0 ), %s );\r\n", red ), albedo, albedo, season );
}

ShaderFeature::Resources SeasonTintHLSL::getResources( const MaterialFeatureData &fd )
{
   Resources res;
   if ( hasWeatherPos( fd ) )
      res.numTexReg = 1;   // (weatherPos: snow, which comes after, finds it)
   return res;
}

//-----------------------------------------------------------------------------

U32 SnowCoverHLSL::getOutputTargets( const MaterialFeatureData &fd ) const
{
   return fd.features[MFT_isDeferred] ? ( ShaderFeature::RenderTarget1 | ShaderFeature::RenderTarget2 ) : ShaderFeature::DefaultTarget;
}

void SnowCoverHLSL::processVert( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd )
{
   if ( !fd.features[MFT_isDeferred] )
      return;
   MultiLine *meta = new MultiLine;
   addOutWeatherPos( componentList, fd, meta );
   output = meta;
}

void SnowCoverHLSL::processPix( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd )
{
   if ( !fd.features[MFT_isDeferred] )
      return;

   // x how much lies (0 .. 1), y the snow line (world z, m)
   Var *cover = (Var*)LangElement::find( "snowCover" );
   if ( !cover )
   {
      cover = new Var( "snowCover", "float4" );
      cover->uniform = true;
      cover->constSortPos = cspPass;
   }
   Var *pos = getInWeatherPos( componentList );
   Var *albedo = findTarget( getOutputTargetVarName( ShaderFeature::RenderTarget1 ) );
   Var *matInfo = findTarget( getOutputTargetVarName( ShaderFeature::RenderTarget2 ) );

   MultiLine *meta = new MultiLine;
   Var *lie = new Var( "snowLie", "float" );
   meta->addStatement( new GenOp( "   @ = materialSnow( @, @ );\r\n", new DecOp( lie ), pos, cover ) );
   meta->addStatement( new GenOp( "   if ( @ > 0.0 )\r\n   {\r\n", lie ) );
   meta->addStatement( new GenOp( "      applyMaterialSnow( @, @, @ );\r\n", albedo, matInfo, lie ) );

   // The snow smooths the normal map's bumps under it, back toward the surface's own normal
   Var *gbNormal = (Var*)LangElement::find( "gbNormal" );
   Var *viewToTangent = (Var*)LangElement::find( "viewToTangent" );
   if ( fd.features[MFT_NormalMap] && gbNormal && viewToTangent )
      meta->addStatement( new GenOp( "      @ = (half3)lerp( @, mul( float3( 0.0, 0.0, 1.0 ), @ ), @ * 0.8 );\r\n", gbNormal, gbNormal, viewToTangent, lie ) );
   meta->addStatement( new GenOp( "   }\r\n" ) );
   output = meta;
}

ShaderFeature::Resources SnowCoverHLSL::getResources( const MaterialFeatureData &fd )
{
   Resources res;
   // (one weatherPos, passed by the season's tint where that comes first)
   if ( fd.features[MFT_isDeferred] && !( fd.features[MFT_SeasonTint] && !fd.features[MFT_ImposterVert] ) )
      res.numTexReg = 1;
   return res;
}
