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
#ifndef _GFXPRIMITIVEBUFFER_H_
#include "gfx/gfxPrimitiveBuffer.h"
#endif

class MaterialParameterHandle;
class SceneData;
struct MeshRenderInst;
struct TerrainRenderInst;
struct ImposterBaseRenderInst;

/// The editor's material complexity view (toggleMatComplexityViz): draws
/// meshes, imposters and terrain cells again, each coloured by the number of
/// shader features its material was built with, green at minComplexity
/// through yellow to red at maxComplexity.
///
/// Each object is drawn with its own material, made again with
/// MFT_ComplexityViz added: the material's vertex work (skinning, imposter
/// billboards, wind) and alpha test cut-outs apply as when it is drawn, and
/// only the colour is replaced.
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
   F32 mMinComplexity;
   F32 mMaxComplexity;

   /// An object's material made again with MFT_ComplexityViz.
   struct VizMat
   {
      BaseMatInstance *mat;
      MaterialParameterHandle *color;
   };
   /// By material, user object and vertex format (the format's
   /// description: an address may be reused).
   typedef HashTable<String, VizMat> VizMatTable;
   VizMatTable mVizMats;

   /// Two triangles for each of a run of single imposters' four corners.
   GFXPrimitiveBufferHandle mImposterIB;
   GFXStateBlockRef mImposterSB;

   VizMat* _getVizMat( BaseMatInstance *original );
   LinearColorF _getColor( F32 complexity ) const;

   void _renderMesh( SceneRenderState *state, SceneData &sgData, MeshRenderInst *ri );
   void _renderTerrain( SceneRenderState *state, SceneData &sgData, TerrainRenderInst *ri );
   void _renderImposter( SceneRenderState *state, SceneData &sgData, ImposterBaseRenderInst *ri );
};

#endif // _RENDERMATCOMPLEXITYVIZMGR_H_
