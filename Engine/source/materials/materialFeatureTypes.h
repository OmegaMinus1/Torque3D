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

#ifndef _MATERIALFEATURETYPES_H_
#define _MATERIALFEATURETYPES_H_

#ifndef _FEATURETYPE_H_
#include "shaderGen/featureType.h"
#endif


///
enum MaterialFeatureGroup
{
   /// One or more pre-transform features are 
   /// allowed at any one time and are executed
   /// in order to each other.
   MFG_PreTransform,

   /// Only one transform feature is allowed at
   /// any one time.
   MFG_Transform,

   /// 
   MFG_PostTransform,

   /// The features that need to occur before texturing
   /// takes place.  Usually these are features that will
   /// manipulate or generate texture coords.
   MFG_PreTexture,

   /// The different diffuse color features including
   /// textures and colors.
   MFG_Texture,

   /// 
   MFG_PreLighting,

   /// 
   MFG_Lighting,

   /// 
   MFG_PostLighting,

   /// Final features like fogging.
   MFG_PostProcess,

   /// Miscellaneous features that require no specialized 
   /// ShaderFeature object and are just queried as flags.
   MFG_Misc = -1,
};

/// If defined then this shader should use hardware mesh instancing.
DeclareFeatureType( MFT_UseInstancing );

/// Asks for MFT_DiffuseVertColor whatever the material's vertColor says,
/// where the vertex format has a colour (a decal road's faded ends).
DeclareFeatureType( MFT_ForceVertColor );

/// The standard vertex transform.
DeclareFeatureType( MFT_VertTransform );

/// A special transform with paraboloid warp used 
/// in shadow and reflection rendering.
DeclareFeatureType( MFT_ParaboloidVertTransform );

/// This feature is queried from the MFT_ParaboloidVertTransform 
/// feature to detect if it needs to generate a single pass.
DeclareFeatureType( MFT_IsSinglePassParaboloid );

/// This two feature do normal map decompression for DXT5/3dc
DeclareFeatureType( MFT_IsBC3nm );
DeclareFeatureType( MFT_IsBC5nm );

DeclareFeatureType( MFT_TexAnim );
DeclareFeatureType( MFT_Parallax );

DeclareFeatureType( MFT_DiffuseMap );
DeclareFeatureType( MFT_OverlayMap );
DeclareFeatureType( MFT_DetailMap );
DeclareFeatureType( MFT_DiffuseColor );
DeclareFeatureType( MFT_DetailNormalMap );
DeclareFeatureType( MFT_Imposter );

DeclareFeatureType( MFT_AccuMap );
DeclareFeatureType( MFT_AccuScale );
DeclareFeatureType( MFT_AccuDirection );
DeclareFeatureType( MFT_AccuStrength );
DeclareFeatureType( MFT_AccuCoverage );
DeclareFeatureType( MFT_AccuSpecular );

/// This feature enables vertex coloring for the diffuse channel.
DeclareFeatureType( MFT_DiffuseVertColor );

/// This feature is used to do alpha test clipping in
/// the shader which can be faster on SM3 and is needed
/// when the render state alpha test is not available.
DeclareFeatureType( MFT_AlphaTest );

DeclareFeatureType( MFT_NormalMap );
DeclareFeatureType( MFT_RTLighting );

/// A translucent surface lying on what's behind it (a road, a decal) takes the sun's shadow
/// there from the ray traced shadow mask, by its pixel. Asked for by the object; forward only.
DeclareFeatureType( MFT_RTSunShadow );

DeclareFeatureType( MFT_SubSurface );
DeclareFeatureType( MFT_LightMap );
DeclareFeatureType( MFT_ToneMap );
DeclareFeatureType( MFT_VertLit );
DeclareFeatureType( MFT_VertLitTone );

DeclareFeatureType( MFT_StaticCubemap );
DeclareFeatureType( MFT_CubeMap );
DeclareFeatureType( MFT_InvertRoughness );

/// The normal map's tangent-space xy is scaled by Material::normalStrength.
DeclareFeatureType( MFT_NormalScale );

/// The ORM map's occlusion is blended toward none by Material::aoStrength.
DeclareFeatureType( MFT_AOStrength );

/// Adds Material::emissiveColor * emissiveStrength to the lit colour.
DeclareFeatureType( MFT_EmissiveColor );

/// Material::mHairShading: the vertices' tangent (the strand's direction),
/// world space and octahedral, into the G-buffer's material info in place
/// of AO and metalness, for the deferred lights' hair shading.
DeclareFeatureType( MFT_HairTangent );

/// Material::mSubSurfaceScatter: the skin scattering amount (times the
/// subsurface map's red when MFT_SkinScatterMap is there too) into the
/// G-buffer's material info in place of metalness, for the deferred lights.
DeclareFeatureType( MFT_SkinScatter );
/// The stage has a subsurface map (MFT_SkinScatter samples it).
DeclareFeatureType( MFT_SkinScatterMap );
/// The season's colours (WeatherState season) on what is green: fresh in spring, gold and red in autumn, brown and
/// grey in winter. Deferred only; vegetation asks for it (MFT_Seasonal) and so does a Material with seasonal set.
DeclareFeatureType( MFT_SeasonTint );
/// Snow lying (WeatherState snowLying) on what faces up, over the snow line: white and rougher, a ragged edge.
/// Deferred only; not on translucent, glowing or emissive materials, hair or skin, or a Material with snowCover off.
DeclareFeatureType( MFT_SnowCover );
/// Asked for by vegetation (GroundCover, forest items, imposters): the material takes MFT_SeasonTint.
DeclareFeatureType( MFT_Seasonal );
/// The weather on a shape of its own (wet, snow), from its $weatherCoat, over
/// the deferred albedo and material info (weatherCoat.hlsl). Requested by
/// ShapeBase's material lists; deferred only.
DeclareFeatureType( MFT_WeatherCoat );
DeclareFeatureType( MFT_OrmMap );
DeclareFeatureType( MFT_ORMConfigVars );

DeclareFeatureType( MFT_GlowMap );

DeclareFeatureType( MFT_ReflectionProbes );

/// This feature is only used to detect alpha transparency
/// and does not have any code associtated with it. 
DeclareFeatureType( MFT_IsTranslucent );

///
DeclareFeatureType( MFT_IsTranslucentZWrite );

/// This feature causes MFT_NormalMap to set the world
/// space normal vector to the output color rgb.
DeclareFeatureType( MFT_NormalsOut );

DeclareFeatureType( MFT_MinnaertShading );
DeclareFeatureType( MFT_GlowMask );
DeclareFeatureType( MFT_Visibility );
DeclareFeatureType( MFT_EyeSpaceDepthOut );
DeclareFeatureType( MFT_DepthOut );
DeclareFeatureType( MFT_Fog );

/// This should be the last feature of any material that
/// renders to a HDR render target.  It converts the high
/// dynamic range color into the correct HDR encoded format.
DeclareFeatureType( MFT_HDROut );

/// Translucent with the PreMul blend: the output's colour times the surface's alpha, and that
/// alpha as the output's, after fog. Under the PreMul blend that is an
/// exact lerp by coverage: nothing where the surface is transparent. Asked
/// for by objects (decal roads), not set by materials.
DeclareFeatureType( MFT_CoverageAlpha );

DeclareFeatureType( MFT_DebugViz );

/// The editor's material complexity view (MaterialComplexityVisualizerBin):
/// replaces the output colour with $complexityVizColor, after everything
/// else, so the material's own vertex work and cut-outs still apply.
DeclareFeatureType( MFT_ComplexityViz );

///
DeclareFeatureType( MFT_DeferredConditioner );
DeclareFeatureType( MFT_InterlacedDeferred );

/// This feature causes MFT_ToneMap and MFT_LightMap to output their light color
/// to the second render-target
DeclareFeatureType( MFT_LightbufferMRT );

/// This feature outputs black to RenderTarget3
DeclareFeatureType( MFT_RenderTarget1_Zero );
DeclareFeatureType( MFT_RenderTarget2_Zero );
DeclareFeatureType( MFT_RenderTarget3_Zero );

DeclareFeatureType( MFT_Foliage );

// Texture atlasing features
DeclareFeatureType( MFT_DiffuseMapAtlas );
DeclareFeatureType( MFT_NormalMapAtlas );

// Particle features
DeclareFeatureType( MFT_ParticleNormal );

/// This feature is used to indicate that the material should use forward shading
/// instead of deferred shading (if applicable)
DeclareFeatureType( MFT_ForwardShading );

/// A special vertex feature which unpacks the imposter vertex
/// so that the rest of the material features can work on it.
DeclareFeatureType( MFT_ImposterVert );

DeclareFeatureType( MFT_HardwareSkinning );


// Deferred Shading
DeclareFeatureType( MFT_isDeferred );
DeclareFeatureType( MFT_isBackground );
DeclareFeatureType( MFT_SkyBox );
DeclareFeatureType( MFT_MatInfoFlags );
#endif // _MATERIALFEATURETYPES_H_
