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
#include "materials/materialDefinition.h"
#include "materials/materialFeatureTypes.h"
#include "materials/materialManager.h"
#include "materials/materialParameters.h"
#include "materials/sceneData.h"
#include "math/util/matrixSet.h"
#include "renderInstance/renderImposterMgr.h"
#include "renderInstance/renderPassManager.h"
#include "renderInstance/renderTerrainMgr.h"
#include "scene/sceneRenderState.h"
#include "terrain/terrCellMaterial.h"
#include "lighting/lightManager.h"

IMPLEMENT_CONOBJECT( MaterialComplexityVisualizerBin );

ConsoleDocClass( MaterialComplexityVisualizerBin,
   "@brief The editor's material complexity view: draws meshes (translucent ones too), imposters and terrain "
   "again, each coloured by the number of shader features its material was built with.\n\n"
   "@ingroup RenderBin\n" );

MaterialComplexityVisualizerBin::MaterialComplexityVisualizerBin()
   : RenderBinManager( RenderPassManager::RIT_Mesh, 1.55f, 1.55f ),
     mMinComplexity( 0.0f ),
     mMaxComplexity( 10.0f )
{
   // Meshes with translucent materials (palm fronds) come as RIT_Translucent.
   notifyType( RenderPassManager::RIT_Translucent );
   notifyType( RenderPassManager::RIT_Terrain );
   notifyType( RenderImposterMgr::RIT_Imposter );
   notifyType( RenderImposterMgr::RIT_ImposterBatch );
}

MaterialComplexityVisualizerBin::~MaterialComplexityVisualizerBin()
{
   for ( VizMatTable::Iterator iter = mVizMats.begin(); iter != mVizMats.end(); iter++ )
      SAFE_DELETE( iter->value.mat );
   mVizMats.clear();
}

void MaterialComplexityVisualizerBin::initPersistFields()
{
   docsURL;
   addField( "minComplexity", TypeF32, Offset( mMinComplexity, MaterialComplexityVisualizerBin ),
      "The complexity (shader feature count) drawn green." );
   addField( "maxComplexity", TypeF32, Offset( mMaxComplexity, MaterialComplexityVisualizerBin ),
      "The complexity (shader feature count) drawn red." );
   Parent::initPersistFields();
}

MaterialComplexityVisualizerBin::VizMat* MaterialComplexityVisualizerBin::_getVizMat( BaseMatInstance *original )
{
   Material *material = original ? dynamic_cast<Material*>( original->getMaterial() ) : NULL;
   if ( !material )
   {
      return NULL;
   }

   const GFXVertexFormat *format = original->getVertexFormat();
   // The user object too: some features take theirs from it (a
   // GroundCover's foliage).
   SimObject *userObject = original->getUserObject();
   const String key = String::ToString( "%p %p ", (void*)material, (void*)userObject ) + format->getDescription();

   VizMatTable::Iterator iter = mVizMats.find( key );
   if ( iter == mVizMats.end() )
   {
      // The features the object's material was asked for, less instancing
      // (drawn one at a time here), with the colour replaced.
      FeatureSet features = original->getRequestedFeatures();
      features.removeFeature( MFT_UseInstancing );
      features.addFeature( MFT_ComplexityViz );

      VizMat viz;
      viz.mat = material->createMatInstance();
      viz.color = NULL;
      if ( viz.mat )
         viz.mat->setUserObject( userObject );
      if ( viz.mat && viz.mat->init( features, format ) && viz.mat->isValid() )
         viz.color = viz.mat->getMaterialParameterHandle( "$complexityVizColor" );
      else
      {
         SAFE_DELETE( viz.mat );
      }

      // One that can't be made is remembered too, so it isn't tried again
      // each frame.
      iter = mVizMats.insertUnique( key, viz );
   }
   return iter->value.mat ? &iter->value : NULL;
}

LinearColorF MaterialComplexityVisualizerBin::_getColor( F32 complexity ) const
{
   const F32 range = getMax( mMaxComplexity - mMinComplexity, 0.001f );
   const F32 t = mClampF( ( complexity - mMinComplexity ) / range, 0.0f, 1.0f );
   // Green to yellow over the first half, yellow to red over the second.
   if ( t < 0.5f )
      return LinearColorF( t * 2.0f, 1.0f, 0.0f, 1.0f );
   return LinearColorF( 1.0f, 2.0f - t * 2.0f, 0.0f, 1.0f );
}

void MaterialComplexityVisualizerBin::addElement( RenderInst *inst )
{
   BaseMatInstance *mat;
   if ( inst->type == RenderPassManager::RIT_Terrain )
      mat = static_cast<TerrainRenderInst*>( inst )->mat;
   else if ( inst->type == RenderImposterMgr::RIT_Imposter || inst->type == RenderImposterMgr::RIT_ImposterBatch )
      mat = static_cast<ImposterBaseRenderInst*>( inst )->mat;
   else
      mat = static_cast<MeshRenderInst*>( inst )->matInst;

   if ( mat )
      internalAddElement( inst );
}

void MaterialComplexityVisualizerBin::render( SceneRenderState *state )
{
   PROFILE_SCOPE( MaterialComplexityVisualizerBin_render );

   if ( !mElementList.size() || !state->isDiffusePass() )
      return;

   GFXDEBUGEVENT_SCOPE( MaterialComplexityVisualizerBin_Render, ColorI::GREEN );

   GFXTransformSaver saver;
   getRenderPass()->getMatrixSet().restoreSceneViewProjection();

   SceneData sgData;
   sgData.init( state );

   for ( U32 i = 0; i < mElementList.size(); i++ )
   {
      RenderInst *inst = mElementList[i].inst;
      if ( inst->type == RenderPassManager::RIT_Terrain )
         _renderTerrain( state, sgData, static_cast<TerrainRenderInst*>( inst ) );
      else if ( inst->type == RenderImposterMgr::RIT_Imposter || inst->type == RenderImposterMgr::RIT_ImposterBatch )
         _renderImposter( state, sgData, static_cast<ImposterBaseRenderInst*>( inst ) );
      else
         _renderMesh( state, sgData, static_cast<MeshRenderInst*>( inst ) );
   }
}

void MaterialComplexityVisualizerBin::_renderMesh( SceneRenderState *state, SceneData &sgData, MeshRenderInst *ri )
{
   VizMat *viz = _getVizMat( ri->matInst );
   if ( !viz )
      return;

   const LinearColorF color = _getColor( (F32)ri->matInst->getFeatures().getCount() );
   MatrixSet &matrixSet = getRenderPass()->getMatrixSet();
   BaseMatInstance *mat = viz->mat;

   setupSGData( ri, sgData );
   // Draw the whole of an object whose LOD is fading: the view is of
   // what draws, not of how much of it shows.
   sgData.visibility = 1.0f;
   while ( mat->setupPass( state, sgData ) )
   {
      mat->getMaterialParameters()->setSafe( viz->color, color );

      matrixSet.setWorld( *ri->objectToWorld );
      matrixSet.setView( *ri->worldToCamera );
      matrixSet.setProjection( *ri->projection );
      mat->setTransforms( matrixSet, state );
      if ( mat->usesHardwareSkinning() && ri->mNodeTransforms )
         mat->setNodeTransforms( ri->mNodeTransforms, ri->mNodeTransformCount );
      if ( ri->mCustomShaderData.size() > 0 )
         mat->setCustomShaderData( ri->mCustomShaderData );
      mat->setSceneInfo( state, sgData );
      mat->setBuffers( ri->vertBuff, ri->primBuff );

      if ( ri->prim )
         GFX->drawPrimitive( *ri->prim );
      else
         GFX->drawPrimitive( ri->primBuffIndex );
   }
}

void MaterialComplexityVisualizerBin::_renderTerrain( SceneRenderState *state, SceneData &sgData, TerrainRenderInst *ri )
{
   // Cells are drawn with the shadow pass's material (one for every
   // cell, of the terrain's vertex format); the complexity is that of the
   // cell's own shader, the deferred one where that is what draws it.
   VizMat *viz = _getVizMat( ri->mat );
   if ( !viz )
      return;

   TerrainCellMaterial *cellMat = ri->cellMat;
   if ( cellMat && MATMGR->getDeferredEnabled() && cellMat->getDeferredMat() )
      cellMat = cellMat->getDeferredMat();
   const LinearColorF color = _getColor( cellMat ? (F32)cellMat->getFeatureCount() : 0.0f );

   MatrixSet &matrixSet = getRenderPass()->getMatrixSet();
   matrixSet.restoreSceneViewProjection();
   BaseMatInstance *mat = viz->mat;

   sgData.objTrans = ri->objectToWorldXfm;
   while ( mat->setupPass( state, sgData ) )
   {
      mat->getMaterialParameters()->setSafe( viz->color, color );

      matrixSet.setWorld( *ri->objectToWorldXfm );
      mat->setTransforms( matrixSet, state );
      mat->setSceneInfo( state, sgData );

      GFX->setPrimitiveBuffer( ri->primBuff );
      GFX->setVertexBuffer( ri->vertBuff );
      GFX->drawPrimitive( ri->prim );
   }
}

void MaterialComplexityVisualizerBin::_renderImposter( SceneRenderState *state, SceneData &sgData, ImposterBaseRenderInst *ri )
{
   VizMat *viz = _getVizMat( ri->mat );
   if ( !viz )
      return;

   const LinearColorF color = _getColor( (F32)ri->mat->getFeatures().getCount() );
   MatrixSet &matrixSet = getRenderPass()->getMatrixSet();
   matrixSet.restoreSceneViewProjection();
   matrixSet.setWorld( MatrixF::Identity );
   BaseMatInstance *mat = viz->mat;

   // A single imposter is the four corners of its state, as the imposter
   // bin draws them.
   GFXVertexBufferHandle<ImposterState> vb;
   if ( ri->type == RenderImposterMgr::RIT_Imposter )
   {
      if ( mImposterIB.isNull() )
      {
         mImposterIB.set( GFX, 6, 0, GFXBufferTypeStatic );
         U16 *idx;
         mImposterIB.lock( &idx );
         idx[0] = 0; idx[1] = 1; idx[2] = 2; idx[3] = 2; idx[4] = 3; idx[5] = 0;
         mImposterIB.unlock();
      }
      vb.set( GFX, 4, GFXBufferTypeVolatile );
      ImposterState *corners = vb.lock();
      if ( !corners )
         return;
      for ( U32 c = 0; c < 4; c++ )
      {
         corners[c] = static_cast<ImposterRenderInst*>( ri )->state;
         corners[c].corner = (F32)c;
      }
      vb.unlock();
   }

   sgData.lights[0] = LIGHTMGR->getDefaultLight();
   while ( mat->setupPass( state, sgData ) )
   {
      mat->getMaterialParameters()->setSafe( viz->color, color );
      mat->setSceneInfo( state, sgData );
      mat->setTransforms( matrixSet, state );

      // The deferred pass drew these same quads into the depth buffer
      // with another shader: test against that depth with a small bias.
      if ( mImposterSB.isNull() )
      {
         GFXStateBlockDesc desc;
         desc.setZReadWrite( true, false );
         desc.zFunc = GFXCmpLessEqual;
         desc.zBias = -0.0001f;
         desc.setCullMode( GFXCullNone );
         mImposterSB = GFX->createStateBlock( desc );
      }
      GFX->setStateBlock( mImposterSB );

      if ( ri->type == RenderImposterMgr::RIT_ImposterBatch )
      {
         GFXVertexBuffer *batchVB = static_cast<ImposterBatchRenderInst*>( ri )->vertBuff->getPointer();
         GFX->setVertexBuffer( batchVB );
         GFX->drawPrimitive( GFXTriangleList, 0, batchVB->mNumVerts / 3 );
      }
      else
      {
         GFX->setPrimitiveBuffer( mImposterIB );
         GFX->setVertexBuffer( vb );
         GFX->drawIndexedPrimitive( GFXTriangleList, 0, 0, 4, 0, 2 );
      }
   }
   sgData.lights[0] = NULL;
}
