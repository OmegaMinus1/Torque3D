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

#ifndef _WEATHERFEATUREGLSL_H_
#define _WEATHERFEATUREGLSL_H_

#ifndef _SHADERGEN_GLSL_SHADERFEATUREGLSL_H_
#include "shaderGen/GLSL/shaderFeatureGLSL.h"
#endif

/// The weather on materials (WeatherState), deferred only, onto the G-buffer's albedo (gamma, as the material
/// wrote it) and material info (r flags, g ao, b roughness, a metalness). Both read the world position and the
/// geometric normal's world z from one interpolator (weatherPos), which the first of them passes.
class WeatherFeatGLSL : public ShaderFeatureGLSL
{
protected:
   ShaderIncludeDependency mDep;

   /// The vertex side: makes OUT.weatherPos (world xyz, w the normal's world z) if no feature has yet.
   void addOutWeatherPos( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd, MultiLine *meta );
   /// The pixel side's IN.weatherPos.
   Var* getInWeatherPos( Vector<ShaderComponent*> &componentList );
   /// Whether this shader passes weatherPos (the season's tint without it on imposters).
   static bool hasWeatherPos( const MaterialFeatureData &fd );

public:
   WeatherFeatGLSL();
};

/// The season's colours on what is green (MFT_SeasonTint): fresh in spring, as it is in summer, gold and red in
/// autumn, brown and grey in winter, from $seasonColours (spring, autumn, winter, on).
class SeasonTintGLSL : public WeatherFeatGLSL
{
public:
   String getName() override { return "Season Tint"; }
   void processVert( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd ) override;
   void processPix( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd ) override;
   U32 getOutputTargets( const MaterialFeatureData &fd ) const override;
   Resources getResources( const MaterialFeatureData &fd ) override;
};

/// Snow lying on what faces up, over the snow line (MFT_SnowCover), from $snowCover (how much, the snow line):
/// white and rougher, with a ragged edge, smoothing the normal map under it.
class SnowCoverGLSL : public WeatherFeatGLSL
{
public:
   String getName() override { return "Snow Cover"; }
   void processVert( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd ) override;
   void processPix( Vector<ShaderComponent*> &componentList, const MaterialFeatureData &fd ) override;
   U32 getOutputTargets( const MaterialFeatureData &fd ) const override;
   Resources getResources( const MaterialFeatureData &fd ) override;
};

#endif
