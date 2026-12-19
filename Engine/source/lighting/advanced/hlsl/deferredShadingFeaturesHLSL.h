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

#ifndef _DEFERREDSHADINGHLSL_H_
#define _DEFERREDSHADINGHLSL_H_

#include "shaderGen/HLSL/shaderFeatureHLSL.h"
#include "shaderGen/HLSL/bumpHLSL.h"

class DeferredOrmMapHLSL : public ShaderFeatureHLSL
{
public:
   String getName() override { return "Deferred Shading: PBR Config Map"; }

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

   void processPix( Vector<ShaderComponent*> &componentList, 
      const MaterialFeatureData &fd ) override;
   
   Resources getResources( const MaterialFeatureData &fd ) override;

   // Sets textures and texture flags for current pass
   void setTexData( Material::StageData &stageDat,
                            const MaterialFeatureData &fd,
                            RenderPassData &passData,
                            U32 &texIndex ) override;
   
   void processVert( Vector<ShaderComponent*> &componentList,
                             const MaterialFeatureData &fd ) override;
};

class MatInfoFlagsHLSL : public ShaderFeatureHLSL
{
public:
   String getName() override { return "Deferred Shading: Mat Info Flags"; }

   void processPix( Vector<ShaderComponent*> &componentList, 
      const MaterialFeatureData &fd ) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;
};

class ORMConfigVarsHLSL : public ShaderFeatureHLSL
{
public:
   String getName() override { return "Deferred Shading: PBR Config Explicit Numbers"; }

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

   void processPix( Vector<ShaderComponent*> &componentList, 
      const MaterialFeatureData &fd ) override;
};

class GlowMapHLSL : public ShaderFeatureHLSL
{
public:
   String getName() override { return "Glow Map"; }

   void processPix(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

   Resources getResources(const MaterialFeatureData& fd) override;

   // Sets textures and texture flags for current pass
   void setTexData(Material::StageData& stageDat,
      const MaterialFeatureData& fd,
      RenderPassData& passData,
      U32& texIndex) override;
};


/// Material::mHairShading: the vertices' tangent, the strand's direction, in
/// world space, octahedral, into the material info target's g and a (in
/// place of AO and metalness), after the ORM features have written them.
/// Forward shading leaves it out.
class HairTangentHLSL : public ShaderFeatureHLSL
{
public:
   String getName() override { return "Hair Tangent"; }

   void processVert(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   void processPix(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

private:
   /// Clips the pixels a see-through strand lets through (vertColor's alpha).
   void _addDither(MultiLine* meta, Vector<ShaderComponent*>& componentList, Var* tangent, Var* vertColor,
                   Var* coverage);
};

/// Material::mSubSurfaceScatter (skin): the scattering amount, times the
/// subsurface map's red where there is one, into the material info target's
/// a, in place of metalness (material info flag 4 tells the lights). After
/// the ORM features have written it. Forward shading leaves it out.
class SkinScatterHLSL : public ShaderFeatureHLSL
{
public:
   String getName() override { return "Skin Scatter"; }

   void processPix(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

   Resources getResources(const MaterialFeatureData& fd) override;

   void setTexData(Material::StageData& stageDat,
      const MaterialFeatureData& fd,
      RenderPassData& passData,
      U32& texIndex) override;
};

/// The weather on a shape of its own (ShapeBase: players, their weapons,
/// vehicles), from its $weatherCoat: wet (darker, glossier, drops running
/// down the sides and beads on top) and snow on what faces up, onto the
/// deferred albedo and material info, with material info flag 16 so the
/// level's dampness leaves the shape to it. Deferred only; requested by the
/// shape's material list (TSShapeInstance::cloneMaterialList).
class WeatherCoatHLSL : public ShaderFeatureHLSL
{
protected:
   ShaderIncludeDependency mDep;

public:
   WeatherCoatHLSL();

   String getName() override { return "Weather Coat"; }

   void processVert(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   void processPix(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

   Resources getResources(const MaterialFeatureData& fd) override;
};

/// Material::emissiveColor: added to the scene colour target in the deferred
/// pass (lights add on top of it), or to the colour in forward shading.
class EmissiveColorHLSL : public ShaderFeatureHLSL
{
public:
   String getName() override { return "Emissive Color"; }

   void processPix(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;
};

#endif
