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

#ifndef _RENDERMATCOMPLEXITYVIZMGR_H_
#define _RENDERMATCOMPLEXITYVIZMGR_H_

#ifndef _RENDERBINMANAGER_H_
#include "renderInstance/renderBinManager.h"
#endif
#ifndef _TDICTIONARY_H_
#include "core/util/tDictionary.h"
#endif

class MaterialParameterHandle;

/// The editor's material complexity view (toggleMatComplexityViz): draws
/// each mesh again with a material of its own (a CustomMaterial whose
/// shader takes the complexity as $materialComplexity, $minComplexity and
/// $maxComplexity), green for the simplest materials through yellow to red.
/// A material's complexity is the number of shader features it was built
/// with. Skinned meshes are left out (the view's material can't skin).
class MaterialComplexityVisualizerBin : public RenderBinManager
{
   typedef RenderBinManager Parent;
public:
   MaterialComplexityVisualizerBin();
   ~MaterialComplexityVisualizerBin();

   void render( SceneRenderState *state ) override;
   void addElement( RenderInst *inst ) override;

   static void initPersistFields();
   DECLARE_CONOBJECT( MaterialComplexityVisualizerBin );

protected:
   /// The CustomMaterial to draw with.
   String mMaterialName;
   F32 mMinComplexity;
   F32 mMaxComplexity;

   /// The view's material, made for each vertex format met.
   struct VizMat
   {
      BaseMatInstance *mat;
      MaterialParameterHandle *complexity;
      MaterialParameterHandle *minComplexity;
      MaterialParameterHandle *maxComplexity;
   };
   /// By the format's description: a format's address may be reused.
   typedef HashTable<String, VizMat> VizMatTable;
   VizMatTable mVizMats;
   /// The material the instances above were made from.
   String mVizMatsName;

   VizMat* _getVizMat( const GFXVertexFormat *format );
   void _clearVizMats();
};

#endif // _RENDERMATCOMPLEXITYVIZMGR_H_
