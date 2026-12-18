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
#include "T3D/fx/ambientLife.h"

#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "console/typeValidators.h"
#include "core/stream/bitStream.h"
#include "math/mathIO.h"
#include "scene/sceneManager.h"
#include "scene/sceneRenderState.h"
#include "scene/sceneContainer.h"
#include "renderInstance/renderPassManager.h"
#include "materials/shaderData.h"
#include "lighting/lightInfo.h"
#include "lighting/lightManager.h"
#include "collision/collision.h"
#include "environment/weatherState.h"
#include "gfx/gfxDevice.h"

IMPLEMENT_CO_NETOBJECT_V1( AmbientLife );

ConsoleDocClass( AmbientLife,
   "@brief Small life round the camera: flocks of birds circling by day (all drawn "
   "procedurally, no models).\n\n"
   "Each flock keeps to its own cell of a 3 x 3 round the camera's, so they stay put in the world as the camera "
   "moves and there are always some about. Fewer as it clouds over, none in rain or at night: with a WeatherState "
   "in the level they follow its weather; the night comes from the sun's height either way.\n\n"
   "@tsexample\n"
   "new AmbientLife(theLife) {};\n"
   "@endtsexample\n\n"
   "@ingroup enviroMisc"
);

namespace
{
   inline F32 lifeSmoothStep( F32 a, F32 b, F32 x )
   {
      F32 t = mClampF( ( x - a ) / ( b - a ), 0.0f, 1.0f );
      return t * t * ( 3.0f - 2.0f * t );
   }

   // The clock the shaders animate from (s), wrapped every 6 hours so it keeps its precision
   inline F32 lifeClock()
   {
      return F32( Platform::getVirtualMilliseconds() % 21600000 ) / 1000.0f;
   }
}

AmbientLife::AmbientLife()
{
   mBirds = true;
   mBirdCell = 140.0f;
   mBirdsPerFlock = 7;
   mBirdHeight.set( 12.0f, 40.0f );
   mBirdRadius.set( 10.0f, 28.0f );
   mBirdSpeed.set( 9.0f, 12.0f );
   mBirdColor.set( 0.08f, 0.08f, 0.09f, 1.0f );

   mBirdViewProjSC = NULL;
   mBirdEyePosSC = NULL;
   mBirdTimeSC = NULL;
   mBirdFlockSC = NULL;
   mBirdShapeSC = NULL;
   mBirdColorSC = NULL;
   mBirdAmbientSC = NULL;
   mBirdFogDataSC = NULL;
   mBirdFogColorSC = NULL;
   mShadersTried = false;
   mGround = 0.0f;

   mNetFlags.set( Ghostable | ScopeAlways );
   mTypeMask |= EnvironmentObjectType;
}

AmbientLife::~AmbientLife()
{
}

void AmbientLife::initPersistFields()
{
   docsURL;
   addGroup( "Birds" );

      addField( "birds", TypeBool, Offset( mBirds, AmbientLife ), "Flocks of birds circling by day." );
      addFieldV( "birdCell", TypeRangedF32, Offset( mBirdCell, AmbientLife ), &CommonValidators::PositiveFloat,
         "Each flock's own square (m): one in each of the 3 x 3 round the camera's, when the weather shows them all." );
      addFieldV( "birdsPerFlock", TypeRangedS32, Offset( mBirdsPerFlock, AmbientLife ), &CommonValidators::PositiveInt,
         "Birds in a flock (1 .. 32)." );
      addField( "birdHeight", TypePoint2F, Offset( mBirdHeight, AmbientLife ),
         "How high a flock flies over the ground under the camera (m): least, most." );
      addField( "birdRadius", TypePoint2F, Offset( mBirdRadius, AmbientLife ),
         "Each bird's circle round its flock's middle (m): least, most." );
      addField( "birdSpeed", TypePoint2F, Offset( mBirdSpeed, AmbientLife ), "How fast they fly (m/s): least, most." );
      addField( "birdColor", TypeColorF, Offset( mBirdColor, AmbientLife ), "Their colour, dark against the sky." );

   endGroup( "Birds" );

   Parent::initPersistFields();
}

void AmbientLife::inspectPostApply()
{
   Parent::inspectPostApply();
   setMaskBits( LifeMask );
}

bool AmbientLife::onAdd()
{
   if ( !Parent::onAdd() )
      return false;

   setGlobalBounds();
   resetWorldBox();
   addToScene();
   return true;
}

void AmbientLife::onRemove()
{
   removeFromScene();
   Parent::onRemove();
}

U32 AmbientLife::packUpdate( NetConnection *conn, U32 mask, BitStream *stream )
{
   U32 retMask = Parent::packUpdate( conn, mask, stream );

   if ( stream->writeFlag( mask & LifeMask ) )
   {
      stream->writeFlag( mBirds );
      stream->write( mBirdCell );
      stream->write( mBirdsPerFlock );
      mathWrite( *stream, mBirdHeight );
      mathWrite( *stream, mBirdRadius );
      mathWrite( *stream, mBirdSpeed );
      stream->write( mBirdColor );
   }

   return retMask;
}

void AmbientLife::unpackUpdate( NetConnection *conn, BitStream *stream )
{
   Parent::unpackUpdate( conn, stream );

   if ( stream->readFlag() )   // LifeMask
   {
      mBirds = stream->readFlag();
      stream->read( &mBirdCell );
      stream->read( &mBirdsPerFlock );
      mathRead( *stream, &mBirdHeight );
      mathRead( *stream, &mBirdRadius );
      mathRead( *stream, &mBirdSpeed );
      stream->read( &mBirdColor );
   }
}

// Night from the sun light: day while it's over the horizon, night once it's 6 degrees under (as WeatherState)
F32 AmbientLife::_night()
{
   if ( WeatherState *ws = WeatherState::getClient() )
      return ws->getNight();
   const LightInfo *sun = LIGHTMGR ? LIGHTMGR->getSpecialLight( LightManager::slSunLightType ) : NULL;
   if ( !sun )
      return 0.0f;
   return 1.0f - lifeSmoothStep( -0.1f, 0.05f, -sun->getDirection().z );
}

// LifeBirds
F32 AmbientLife::getBirdsShow() const
{
   F32 show = 1.0f - _night();
   if ( WeatherState *ws = WeatherState::getClient() )
      show *= ( 1.0f - 0.6f * ws->getOvercast() ) * ( 1.0f - ws->getPrecip() ) * getMin( ws->getSeasonBirds(), 1.0f );
   return show;
}

// The ground under p: the terrain, or the water if that's higher
F32 AmbientLife::_groundUnder( const Point3F &p )
{
   SceneContainer *container = getContainer();
   RayInfo ri;
   if ( container && container->castRay( p + Point3F( 0, 0, 2.0f ), p - Point3F( 0, 0, 3000.0f ),
                                         TerrainObjectType | WaterObjectType, &ri ) )
      return ri.point.z;
   return p.z - 2.0f;
}

void AmbientLife::_initShaders()
{
   mShadersTried = true;

   ShaderData *sd;
   if ( Sim::findObject( "LifeBirdShader", sd ) && ( mBirdShader = sd->getShader() ) )
   {
      mBirdConsts = mBirdShader->allocConstBuffer();
      mBirdViewProjSC = mBirdShader->getShaderConstHandle( "$viewProj" );
      mBirdEyePosSC = mBirdShader->getShaderConstHandle( "$eyePos" );
      mBirdTimeSC = mBirdShader->getShaderConstHandle( "$time" );
      mBirdFlockSC = mBirdShader->getShaderConstHandle( "$flock" );
      mBirdShapeSC = mBirdShader->getShaderConstHandle( "$shape" );
      mBirdColorSC = mBirdShader->getShaderConstHandle( "$birdColor" );
      mBirdAmbientSC = mBirdShader->getShaderConstHandle( "$ambient" );
      mBirdFogDataSC = mBirdShader->getShaderConstHandle( "$fogData" );
      mBirdFogColorSC = mBirdShader->getShaderConstHandle( "$fogColor" );
   }
   else
      Con::warnf( "AmbientLife: no LifeBirdShader (core/rendering/scripts/gfxData/weather)" );

   GFXStateBlockDesc desc;
   desc.setCullMode( GFXCullNone );
   mSolidSB = GFX->createStateBlock( desc );
}

void AmbientLife::prepRenderImage( SceneRenderState *state )
{
   if ( !state->isDiffusePass() )
      return;

   if ( mBirds && getBirdsShow() > 0.02f )
   {
      mGround = _groundUnder( state->getCameraPosition() );
      ObjectRenderInst *ri = state->getRenderPass()->allocInst<ObjectRenderInst>();
      ri->renderDelegate.bind( this, &AmbientLife::_renderBirds );
      ri->type = RenderPassManager::RIT_Object;
      ri->defaultKey = 0;
      ri->defaultKey2 = 0;
      state->getRenderPass()->addInst( ri );
   }
}

// Birds: 9 cells x birdsPerFlock, 6 vertices each (two wings)
void AmbientLife::_renderBirds( ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance *overrideMat )
{
   if ( overrideMat )
      return;
   if ( !mShadersTried )
      _initShaders();
   if ( mBirdShader.isNull() )
      return;

   const U32 perFlock = mClamp( mBirdsPerFlock, 1, 32 );
   const U32 verts = 9 * perFlock * 6;
   if ( mZeroVB.isNull() || mZeroVB->mNumVerts < verts )
   {
      mZeroVB.set( GFX, verts, GFXBufferTypeStatic );
      GFXVertexP *v = mZeroVB.lock();
      if ( !v )
         return;
      dMemset( v, 0, sizeof( GFXVertexP ) * verts );
      mZeroVB.unlock();
   }

   MatrixF viewProj( GFX->getProjectionMatrix() );
   viewProj.mul( GFX->getViewMatrix() );
   viewProj.mul( GFX->getWorldMatrix() );

   const FogData &fog = state->getSceneManager()->getFogData();
   const Point3F fogData( fog.density, fog.densityOffset, fog.atmosphereHeight > 0.0f ? 1.0f / fog.atmosphereHeight : 0.0f );
   LinearColorF ambient = state->getAmbientLightColor();
   const LightInfo *sun = LIGHTMGR ? LIGHTMGR->getSpecialLight( LightManager::slSunLightType ) : NULL;
   if ( sun )
      ambient = sun->getAmbient();

   mBirdConsts->setSafe( mBirdViewProjSC, viewProj );
   mBirdConsts->setSafe( mBirdEyePosSC, state->getCameraPosition() );
   mBirdConsts->setSafe( mBirdTimeSC, lifeClock() );
   mBirdConsts->setSafe( mBirdFlockSC, Point4F( getMax( mBirdCell, 1.0f ), F32( perFlock ), getBirdsShow(), mGround ) );
   mBirdConsts->setSafe( mBirdShapeSC, Point4F( mBirdHeight.x, mBirdHeight.y - mBirdHeight.x, mBirdRadius.x, mBirdRadius.y - mBirdRadius.x ) );
   mBirdConsts->setSafe( mBirdColorSC, Point4F( mBirdColor.red, mBirdColor.green, mBirdColor.blue, mBirdSpeed.x ) );
   mBirdConsts->setSafe( mBirdAmbientSC, Point4F( ambient.red, ambient.green, ambient.blue, mBirdSpeed.y - mBirdSpeed.x ) );
   mBirdConsts->setSafe( mBirdFogDataSC, fogData );
   mBirdConsts->setSafe( mBirdFogColorSC, Point3F( fog.color.red, fog.color.green, fog.color.blue ) );

   GFX->setShader( mBirdShader );
   GFX->setShaderConstBuffer( mBirdConsts );
   GFX->setStateBlock( mSolidSB );
   GFX->setVertexBuffer( mZeroVB );
   GFX->setPrimitiveBuffer( NULL );
   GFX->drawPrimitive( GFXTriangleList, 0, verts / 3 );
}

DefineEngineMethod( AmbientLife, getBirdsShow, F32, (), , "How much of the birds show now, 0 .. 1 (the day, the weather).\n" )
{
   return object->getBirdsShow();
}
