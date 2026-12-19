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

#ifndef _DEFERREDSHADINGGLSL_H_
#define _DEFERREDSHADINGGLSL_H_

#include "shaderGen/GLSL/shaderFeatureGLSL.h"
#include "shaderGen/GLSL/bumpGLSL.h"

// Specular Outputs
class DeferredOrmMapGLSL : public ShaderFeatureGLSL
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

class MatInfoFlagsGLSL : public ShaderFeatureGLSL
{
public:
   String getName() override { return "Deferred Shading: Mat Info Flags"; }

   void processPix( Vector<ShaderComponent*> &componentList, 
      const MaterialFeatureData &fd ) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;
};

class ORMConfigVarsGLSL : public ShaderFeatureGLSL
{
public:
   String getName() override { return "Deferred Shading: PBR Config Explicit Numbers"; }

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

   void processPix( Vector<ShaderComponent*> &componentList, 
      const MaterialFeatureData &fd ) override;
};

class GlowMapGLSL : public ShaderFeatureGLSL
{
public:
   String getName() override { return "Glow Map"; }

   void processPix(Vector<ShaderComponent*>& componentList,
      const MaterialFeatureData& fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

   Resources getResources(const MaterialFeatureData& fd) override;

   // Sets textures and texture flags for current pass
   void setTexData(Material::StageData& stageDat,
      const MaterialFeatureData& fd,
      RenderPassData& passData,
      U32& texIndex) override;
};

/// Material::emissiveColor: added to the scene colour target in the deferred
/// pass (lights add on top of it), or to the colour in forward shading.
class EmissiveColorGLSL : public ShaderFeatureGLSL
{
public:
   String getName() override { return "Emissive Color"; }

   void processPix(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;
};

/// Hair: the strand's direction (octahedral) into the material info
/// target's g and a, the see-through dither, the widening of strands under a
/// pixel and the far strands' LOD, as HairTangentHLSL does (see it).
class HairTangentGLSL : public ShaderFeatureGLSL
{
public:
   String getName() override { return "Hair Tangent"; }

   void processVert(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   void processPix(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

private:
   void _addDither(MultiLine* meta, Vector<ShaderComponent*>& componentList, Var* tangent, Var* vertColor,
                   Var* coverage);
};

/// The weather on a shape of its own, as WeatherCoatHLSL does.
class WeatherCoatGLSL : public ShaderFeatureGLSL
{
protected:
   ShaderIncludeDependency mDep;

public:
   WeatherCoatGLSL();

   String getName() override { return "Weather Coat"; }

   void processVert(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   void processPix(Vector<ShaderComponent*> &componentList,
      const MaterialFeatureData &fd) override;

   U32 getOutputTargets(const MaterialFeatureData& fd) const override;

   Resources getResources(const MaterialFeatureData& fd) override;
};

/// Material::mSubSurfaceScatter (skin): the scattering amount, times the
/// subsurface map's red where there is one, into the material info target's
/// a, in place of metalness (material info flag 4 tells the lights), as
/// SkinScatterHLSL does. Forward shading leaves it out.
class SkinScatterGLSL : public ShaderFeatureGLSL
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

#endif
