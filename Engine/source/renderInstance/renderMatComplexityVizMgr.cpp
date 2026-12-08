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
#include "renderInstance/renderMatComplexityVizMgr.h"

#include "console/consoleTypes.h"
#include "gfx/gfxDebugEvent.h"
#include "gfx/gfxTransformSaver.h"
#include "materials/baseMatInstance.h"
#include "materials/materialManager.h"
#include "materials/materialParameters.h"
#include "materials/sceneData.h"
#include "math/util/matrixSet.h"
#include "renderInstance/renderPassManager.h"
#include "scene/sceneRenderState.h"

IMPLEMENT_CONOBJECT( MaterialComplexityVisualizerBin );

ConsoleDocClass( MaterialComplexityVisualizerBin,
   "@brief The editor's material complexity view: draws each mesh again, coloured by "
   "the number of shader features its material was built with.\n\n"
   "@ingroup RenderBin\n" );

MaterialComplexityVisualizerBin::MaterialComplexityVisualizerBin()
   : RenderBinManager( RenderPassManager::RIT_Mesh, 1.55f, 1.55f ),
     mMinComplexity( 0.0f ),
     mMaxComplexity( 10.0f )
{
}

MaterialComplexityVisualizerBin::~MaterialComplexityVisualizerBin()
{
   _clearVizMats();
}

void MaterialComplexityVisualizerBin::initPersistFields()
{
   docsURL;
   addField( "material", TypeRealString, Offset( mMaterialName, MaterialComplexityVisualizerBin ),
      "The CustomMaterial to draw with: its shader takes $materialComplexity, "
      "$minComplexity and $maxComplexity." );
   addField( "minComplexity", TypeF32, Offset( mMinComplexity, MaterialComplexityVisualizerBin ),
      "The complexity drawn green." );
   addField( "maxComplexity", TypeF32, Offset( mMaxComplexity, MaterialComplexityVisualizerBin ),
      "The complexity drawn red." );
   Parent::initPersistFields();
}

void MaterialComplexityVisualizerBin::_clearVizMats()
{
   for ( VizMatTable::Iterator iter = mVizMats.begin(); iter != mVizMats.end(); iter++ )
      SAFE_DELETE( iter->value.mat );
   mVizMats.clear();
}

MaterialComplexityVisualizerBin::VizMat* MaterialComplexityVisualizerBin::_getVizMat( const GFXVertexFormat *format )
{
   // A new material: start again.
   if ( mVizMatsName != mMaterialName )
   {
      _clearVizMats();
      mVizMatsName = mMaterialName;
   }

   VizMatTable::Iterator iter = mVizMats.find( format->getDescription() );
   if ( iter == mVizMats.end() )
   {
      VizMat viz;
      viz.mat = mMaterialName.isEmpty() ? NULL : MATMGR->createMatInstance( mMaterialName, format );
      if ( viz.mat && !viz.mat->isValid() )
         SAFE_DELETE( viz.mat );
      if ( viz.mat )
      {
         viz.complexity = viz.mat->getMaterialParameterHandle( "$materialComplexity" );
         viz.minComplexity = viz.mat->getMaterialParameterHandle( "$minComplexity" );
         viz.maxComplexity = viz.mat->getMaterialParameterHandle( "$maxComplexity" );
      }
      // A format the material can't be made for is remembered too, so
      // it isn't tried again each frame.
      iter = mVizMats.insertUnique( format->getDescription(), viz );
   }
   return iter->value.mat ? &iter->value : NULL;
}

void MaterialComplexityVisualizerBin::addElement( RenderInst *inst )
{
   MeshRenderInst *ri = static_cast<MeshRenderInst*>( inst );
   if ( !ri->matInst || ri->matInst->usesHardwareSkinning() )
      return;
   internalAddElement( inst );
}

void MaterialComplexityVisualizerBin::render( SceneRenderState *state )
{
   PROFILE_SCOPE( MaterialComplexityVisualizerBin_render );

   if ( !mElementList.size() || !state->isDiffusePass() )
      return;

   GFXDEBUGEVENT_SCOPE( MaterialComplexityVisualizerBin_Render, ColorI::GREEN );

   GFXTransformSaver saver;
   MatrixSet &matrixSet = getRenderPass()->getMatrixSet();
   matrixSet.restoreSceneViewProjection();

   SceneData sgData;
   sgData.init( state );

   const F32 range = getMax( mMaxComplexity - mMinComplexity, 0.001f );
   for ( U32 i = 0; i < mElementList.size(); i++ )
   {
      MeshRenderInst *ri = static_cast<MeshRenderInst*>( mElementList[i].inst );

      VizMat *viz = _getVizMat( ri->matInst->getVertexFormat() );
      if ( !viz )
         continue;
      BaseMatInstance *mat = viz->mat;

      setupSGData( ri, sgData );
      while ( mat->setupPass( state, sgData ) )
      {
         MaterialParameters *params = mat->getMaterialParameters();
         params->setSafe( viz->complexity, (F32)ri->matInst->getFeatures().getCount() );
         params->setSafe( viz->minComplexity, mMinComplexity );
         params->setSafe( viz->maxComplexity, mMinComplexity + range );

         matrixSet.setWorld( *ri->objectToWorld );
         matrixSet.setView( *ri->worldToCamera );
         matrixSet.setProjection( *ri->projection );
         mat->setTransforms( matrixSet, state );
         mat->setSceneInfo( state, sgData );
         mat->setBuffers( ri->vertBuff, ri->primBuff );

         if ( ri->prim )
            GFX->drawPrimitive( *ri->prim );
         else
            GFX->drawPrimitive( ri->primBuffIndex );
      }
   }
}
