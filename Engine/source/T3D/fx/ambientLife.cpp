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
#include "math/mRandom.h"
#include "core/util/tAlignedArray.h"

IMPLEMENT_CO_NETOBJECT_V1( AmbientLife );

ConsoleDocClass( AmbientLife,
   "@brief Small life round the camera: flocks of birds circling by day, fireflies on warm nights, fish jumping "
   "out of deep water (all drawn procedurally, no models).\n\n"
   "Each flock keeps to its own cell of a 3 x 3 round the camera's, so they stay put in the world as the camera "
   "moves and there are always some about, each over the ground (or the sea) under its own middle; never smaller on "
   "screen than a few pixels. Fewer as it clouds over, none in rain or at night: with a WeatherState "
   "in the level they follow its weather; the night comes from the sun's height either way.\n\n"
   "Fireflies blink yellow-green at night within 19 m of the camera, each on its own spot of ground; none in rain, "
   "none in a cold season. Every few seconds a fish jumps where the water is deep (over 1.5 m) 12 to 70 m from the "
   "camera, mostly in front of it, a splash and a ring spreading where each went out and back in.\n\n"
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

   // The shaders' lifeHash, on the CPU
   inline F32 lifeFrac( F32 x ) { return x - mFloor( x ); }
   F32 lifeHash( F32 k, F32 salt )
   {
      Point3F p( lifeFrac( k * 0.1031f + salt * 0.71f ), lifeFrac( k * 0.1030f + salt ), lifeFrac( k * 0.0973f + salt * 0.37f ) );
      const F32 d = p.x * ( p.y + 33.33f ) + p.y * ( p.z + 33.33f ) + p.z * ( p.x + 33.33f );
      p += Point3F( d, d, d );
      return lifeFrac( ( p.x + p.y ) * p.z );
   }

   const F32 FireflyCell = 10.0f;     // (m; 5 x 5 cells round the camera's)
   const U32 FirefliesACell = 20;
   const F32 FishTime = 1.1f;         // (s in the air; FISH_TIME in lifeFishV)
   const F32 FishAfter = 2.7f;        // (s its rings and splash last after it went back in)
   const U32 SplashDrops = 16;
   const F32 BirdSpan = 1.4f;         // (m, a gull's wingspan)
   const F32 BirdLeast = 0.014f;      // (rad: the least a bird looks across, a dozen pixels, so a far flock shows)
   const F32 FishLeast = 0.004f;      // (rad: likewise the fish and its drops)
   const F32 NoFlock = -1.0e6f;
}

AmbientLife::AmbientLife()
{
   mBirds = true;
   mBirdCell = 100.0f;
   mBirdsPerFlock = 12;
   mBirdHeight.set( 8.0f, 25.0f );
   mBirdRadius.set( 6.0f, 16.0f );
   mBirdSpeed.set( 9.0f, 12.0f );
   mBirdColor.set( 0.08f, 0.08f, 0.09f, 1.0f );
   mFireflies = true;
   mFireflyColor.set( 0.75f, 1.0f, 0.35f, 1.0f );
   mFish = true;

   mFlyViewProjSC = mFlyEyePosSC = mFlyTimeSC = mFlyColorSC = NULL;
   mFlyCount = 0;
   mFlyCX = mFlyCY = 0;
   mFlyMade = false;
   mFishViewProjSC = mFishEyePosSC = mFishTimeSC = mFishAtSC = mFishWaySC = mFishTintSC = NULL;
   mFishFogDataSC = mFishFogColorSC = NULL;
   for ( U32 i = 0; i < FishMost; i++ )
   {
      mFishAt[i].set( 0, 0, 0, 0 );
      mFishWay[i].set( 1, 0 );
   }
   mFishNext = 0.0f;
   mFishJumps = 0;
   mFishSeen = 0;
   mFishLast = -1;
   mFishSizeSC = NULL;
   mBirdFlocksSC = mBirdSizeSC = NULL;
   for ( U32 i = 0; i < 9; i++ )
   {
      mFlocks[i].set( 0, 0, 0, NoFlock );
      mFlockGround[i] = 0.0f;
   }
   mFlockCX = mFlockCY = 0;
   mFlockCell = 0.0f;
   mFlockGroundMade = false;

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
   mBirdsInGlow = mFishInGlow = false;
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
         "How high a flock flies over the ground (or the water) under its middle (m): least, most." );
      addField( "birdRadius", TypePoint2F, Offset( mBirdRadius, AmbientLife ),
         "Each bird's circle round its flock's middle (m): least, most." );
      addField( "birdSpeed", TypePoint2F, Offset( mBirdSpeed, AmbientLife ), "How fast they fly (m/s): least, most." );
      addField( "birdColor", TypeColorF, Offset( mBirdColor, AmbientLife ), "Their colour, dark against the sky." );

   endGroup( "Birds" );

   addGroup( "Fireflies" );
      addField( "fireflies", TypeBool, Offset( mFireflies, AmbientLife ),
         "Fireflies blinking near the camera on warm nights (WeatherState's season; none in rain)." );
      addField( "fireflyColor", TypeColorF, Offset( mFireflyColor, AmbientLife ), "Their glow." );
   endGroup( "Fireflies" );

   addGroup( "Fish" );
      addField( "fish", TypeBool, Offset( mFish, AmbientLife ),
         "Every few seconds a fish jumps out of deep water near the camera, mostly in front of it (a WaterPlane's or "
         "WaterBlock's, over 1.5 m)." );
   endGroup( "Fish" );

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
      stream->writeFlag( mFireflies );
      stream->write( mFireflyColor );
      stream->writeFlag( mFish );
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
      mFireflies = stream->readFlag();
      stream->read( &mFireflyColor );
      mFish = stream->readFlag();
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

// LifeFireflies
F32 AmbientLife::getFirefliesShow() const
{
   F32 show = _night();
   if ( WeatherState *ws = WeatherState::getClient() )
      show *= ( 1.0f - ws->getPrecip() ) * ( 1.0f - 0.5f * ws->getOvercast() ) * ws->getSeasonWarm();
   return show;
}

// The first of what's in mask straight down at (x, y) from top
bool AmbientLife::_hitDown( F32 x, F32 y, F32 top, U32 mask, F32 *z )
{
   SceneContainer *container = getContainer();
   RayInfo ri;
   if ( !container || !container->castRay( Point3F( x, y, top ), Point3F( x, y, top - 4000.0f ), mask, &ri ) )
      return false;
   *z = ri.point.z;
   return true;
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
      mBirdFlocksSC = mBirdShader->getShaderConstHandle( "$flocks" );
      mBirdSizeSC = mBirdShader->getShaderConstHandle( "$size" );
   }
   else
      Con::warnf( "AmbientLife: no LifeBirdShader (core/rendering/scripts/gfxData/weather)" );

   if ( Sim::findObject( "LifeFireflyShader", sd ) && ( mFlyShader = sd->getShader() ) )
   {
      mFlyConsts = mFlyShader->allocConstBuffer();
      mFlyViewProjSC = mFlyShader->getShaderConstHandle( "$viewProj" );
      mFlyEyePosSC = mFlyShader->getShaderConstHandle( "$eyePos" );
      mFlyTimeSC = mFlyShader->getShaderConstHandle( "$time" );
      mFlyColorSC = mFlyShader->getShaderConstHandle( "$flyColor" );
   }
   else
      Con::warnf( "AmbientLife: no LifeFireflyShader (core/rendering/scripts/gfxData/weather)" );

   if ( Sim::findObject( "LifeFishShader", sd ) && ( mFishShader = sd->getShader() ) )
   {
      mFishConsts = mFishShader->allocConstBuffer();
      mFishViewProjSC = mFishShader->getShaderConstHandle( "$viewProj" );
      mFishEyePosSC = mFishShader->getShaderConstHandle( "$eyePos" );
      mFishTimeSC = mFishShader->getShaderConstHandle( "$time" );
      mFishAtSC = mFishShader->getShaderConstHandle( "$fishAt" );
      mFishWaySC = mFishShader->getShaderConstHandle( "$fishWay" );
      mFishTintSC = mFishShader->getShaderConstHandle( "$tint" );
      mFishFogDataSC = mFishShader->getShaderConstHandle( "$fogData" );
      mFishFogColorSC = mFishShader->getShaderConstHandle( "$fogColor" );
      mFishSizeSC = mFishShader->getShaderConstHandle( "$size" );
   }
   else
      Con::warnf( "AmbientLife: no LifeFishShader (core/rendering/scripts/gfxData/weather)" );

   GFXStateBlockDesc desc;
   desc.setCullMode( GFXCullNone );
   mSolidSB = GFX->createStateBlock( desc );

   GFXStateBlockDesc add;
   add.setCullMode( GFXCullNone );
   add.setZReadWrite( true, false );
   add.setBlend( true, GFXBlendOne, GFXBlendOne );
   mAddSB = GFX->createStateBlock( add );

   GFXStateBlockDesc blend;
   blend.setCullMode( GFXCullNone );
   blend.setZReadWrite( true, false );
   blend.setBlend( true, GFXBlendSrcAlpha, GFXBlendInvSrcAlpha );
   mBlendSB = GFX->createStateBlock( blend );
}

// A buffer of at least verts zeros, bound for the backends that want one (the shaders read only the vertex ID)
bool AmbientLife::_zeroVB( U32 verts )
{
   if ( !mZeroVB.isNull() && mZeroVB->mNumVerts >= verts )
      return true;
   mZeroVB.set( GFX, verts, GFXBufferTypeStatic );
   GFXVertexP *v = mZeroVB.lock();
   if ( !v )
   {
      mZeroVB = NULL;
      return false;
   }
   dMemset( v, 0, sizeof( GFXVertexP ) * verts );
   mZeroVB.unlock();
   return true;
}

// FirefliesPlace: each 10 m cell's fireflies from its own numbers (so a cell always has the same ones),
// each on the ground (or the water) at its own spot, not the camera's; again only when the camera goes into another cell
void AmbientLife::_placeFireflies( const Point3F &eye )
{
   const S32 cx = S32( mFloor( eye.x / FireflyCell ) ), cy = S32( mFloor( eye.y / FireflyCell ) );
   if ( mFlyMade && cx == mFlyCX && cy == mFlyCY )
      return;
   mFlyMade = true;
   mFlyCX = cx;
   mFlyCY = cy;

   const U32 most = 25 * FirefliesACell;
   if ( mFlyVB.isNull() )
      mFlyVB.set( GFX, most * 6, GFXBufferTypeStatic );
   GFXVertexPT *v = mFlyVB.lock();
   if ( !v )
   {
      mFlyMade = false;
      return;
   }
   mFlyCount = 0;
   for ( S32 j = -2; j <= 2; j++ )
      for ( S32 i = -2; i <= 2; i++ )
      {
         const S64 kx = ( ( S64( cx + i ) % 30011 ) + 30011 ) % 30011, ky = ( ( S64( cy + j ) % 30011 ) + 30011 ) % 30011;
         const S32 kc = S32( ( kx * 7919 + ky * 104729 ) % 2039 );
         for ( U32 n = 0; n < FirefliesACell; n++ )
         {
            const F32 k = F32( kc * 32 + n );
            const F32 x = ( F32( cx + i ) + lifeHash( k, 0.13f ) ) * FireflyCell;
            const F32 y = ( F32( cy + j ) + lifeHash( k, 0.47f ) ) * FireflyCell;
            F32 g;
            if ( !_hitDown( x, y, eye.z + 300.0f, TerrainObjectType | WaterObjectType | StaticShapeObjectType, &g ) )
               continue;
            for ( U32 c = 0; c < 6; c++ )
            {
               v[mFlyCount * 6 + c].point.set( x, y, g );
               v[mFlyCount * 6 + c].texCoord.set( k, F32( c ) );
            }
            mFlyCount++;
         }
      }
   mFlyVB.unlock();
}

// Fish: a new jump every few seconds where the water is deep, mostly in front of the camera (look, flat) and across
// the view (seen side on); a few tries to find deep water
void AmbientLife::_pickFish( const Point3F &eye, const Point3F &look )
{
   const F32 now = lifeClock();
   if ( now < mFishNext - 60.0f )   // (the clock wrapped)
   {
      mFishNext = 0.0f;
      for ( U32 i = 0; i < FishMost; i++ )
         mFishAt[i].w = 0.0f;
   }
   if ( now < mFishNext )
      return;
   mFishNext = now + 2.5f + gRandGen.randF() * 4.5f;

   U32 slot = FishMost;
   for ( U32 i = 0; i < FishMost && slot == FishMost; i++ )
      if ( mFishAt[i].w == 0.0f || now - mFishAt[i].w > FishTime + FishAfter )
         slot = i;
   if ( slot == FishMost )
      return;

   const F32 ahead = mAtan2( look.y, look.x );
   const bool flat = look.x * look.x + look.y * look.y > 0.01f;
   for ( U32 tries = 0; tries < 8; tries++ )
   {
      const bool front = flat && gRandGen.randF() < 0.8f;
      F32 a = front ? ahead + ( gRandGen.randF() - 0.5f ) * mDegToRad( 70.0f ) : gRandGen.randF() * M_2PI_F;
      const F32 r = front ? 15.0f + gRandGen.randF() * 55.0f : 12.0f + gRandGen.randF() * 48.0f;
      const F32 x = eye.x + mCos( a ) * r, y = eye.y + mSin( a ) * r;
      F32 water, ground;
      // (the ground from above: a water block may reach under a beach, the sand over its surface)
      if ( !_hitDown( x, y, eye.z + 500.0f, WaterObjectType, &water ) ||
           ( _hitDown( x, y, eye.z + 500.0f, TerrainObjectType | StaticShapeObjectType, &ground ) && ground >= water - 1.5f ) )
         continue;
      const F32 off = mAtan2( y - eye.y, x - eye.x ) - ahead;
      if ( flat && mCos( off ) > mCos( mDegToRad( 40.0f ) ) )
         mFishSeen++;
      a += M_HALFPI_F + ( gRandGen.randF() - 0.5f ) * 1.2f + ( gRandGen.randF() < 0.5f ? 0.0f : M_PI_F );
      mFishAt[slot].set( x, y, water, now );
      mFishWay[slot].set( mCos( a ), mSin( a ) );
      mFishLast = S32( slot );
      mFishJumps++;
      return;
   }
}

// Flocks: each cell's flock round the camera's (if the weather shows it), its middle over the ground or the water
// under it; the ground found again only when the camera goes into another cell
void AmbientLife::_placeFlocks( const Point3F &eye )
{
   const F32 cell = getMax( mBirdCell, 1.0f );
   const S32 ccx = S32( mFloor( eye.x / cell ) ), ccy = S32( mFloor( eye.y / cell ) );
   const bool again = !mFlockGroundMade || ccx != mFlockCX || ccy != mFlockCY || cell != mFlockCell;
   mFlockGroundMade = true;
   mFlockCX = ccx;
   mFlockCY = ccy;
   mFlockCell = cell;
   const F32 show = getBirdsShow();
   for ( U32 k = 0; k < 9; k++ )
   {
      const F32 cx = F32( ccx + S32( k % 3 ) - 1 ), cy = F32( ccy + S32( k / 3 ) - 1 );
      const F32 ck = cx * 7.31f + cy * 113.17f;
      const F32 x = ( cx + 0.2f + 0.6f * lifeHash( ck, 1.1f ) ) * cell;
      const F32 y = ( cy + 0.2f + 0.6f * lifeHash( ck, 3.7f ) ) * cell;
      if ( again && !_hitDown( x, y, eye.z + 2000.0f, TerrainObjectType | WaterObjectType, &mFlockGround[k] ) )
         mFlockGround[k] = mGround;
      if ( lifeHash( ck, 0.5f ) > show * 1.15f && ( k != 4 || show < 0.3f ) )   // (none in this cell now; the camera's always has one)
      {
         mFlocks[k].set( 0, 0, 0, NoFlock );
         continue;
      }
      mFlocks[k].set( x, y, mFlockGround[k] + mBirdHeight.x + ( mBirdHeight.y - mBirdHeight.x ) * lifeHash( ck, 2.3f ), ck );
   }
}

void AmbientLife::prepRenderImage( SceneRenderState *state )
{
   if ( !state->isDiffusePass() )
      return;

   const Point3F eye = state->getCameraPosition();
   const F32 now = lifeClock();
   bool rings = false, fishUp = false;
   if ( mFish )
   {
      _pickFish( eye, state->getCameraTransform().getForwardVector() );
      for ( U32 i = 0; i < FishMost; i++ )
      {
         if ( mFishAt[i].w <= 0.0f )
            continue;
         const F32 age = now - mFishAt[i].w;
         fishUp |= age < FishTime;
         rings |= age < FishTime + FishAfter;
      }
   }
   const bool flies = mFireflies && getFirefliesShow() > 0.02f;
   if ( flies )
      _placeFireflies( eye );
   const bool birds = mBirds && getBirdsShow() > 0.02f;
   if ( birds )
   {
      mGround = _groundUnder( state->getCameraPosition() );
      _placeFlocks( eye );
   }

   // All of it draws after the solid scene, in the translucent bin: the fog post effect fogs the solid scene from the
   // G-buffer's depth, which has none of this (under a bird it reads the sky), so drawn with the solid scene the fog
   // painted the birds and the fish over; and the path-traced picture is put over the solid scene just before that
   // bin. They fog themselves (lifeFog).
   mBirdsInGlow = birds;
   mFishInGlow = fishUp;
   if ( rings || ( flies && mFlyCount ) || birds || fishUp )
   {
      ObjectRenderInst *ri = state->getRenderPass()->allocInst<ObjectRenderInst>();
      ri->renderDelegate.bind( this, &AmbientLife::_renderGlow );
      ri->type = RenderPassManager::RIT_ObjectTranslucent;
      ri->translucentSort = true;
      ri->sortDistSq = 0.0f;
      ri->defaultKey = 1;   // (the translucent bin wants one)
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
   if ( !_zeroVB( verts ) )
      return;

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
   static AlignedArray<Point4F> flocks( 9, sizeof( Point4F ) );
   for ( U32 k = 0; k < 9; k++ )
      flocks[k] = mFlocks[k];
   mBirdConsts->setSafe( mBirdFlockSC, Point4F( getMax( mBirdCell, 1.0f ), F32( perFlock ), getBirdsShow(), mGround ) );
   mBirdConsts->setSafe( mBirdFlocksSC, flocks );
   mBirdConsts->setSafe( mBirdSizeSC, Point4F( BirdSpan, BirdLeast, 0.0f, 0.0f ) );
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

// The fish's, its rings' and its splashes' constants: where and when it jumped, its way, mode (0 the fish, 1 the ring
// where it went out, 2 where it went back in, 3 and 4 the splashes there); lit by the ambient and the sun (FishFrag, RingVert)
void AmbientLife::_setFishConsts( SceneRenderState *state, U32 i, F32 mode )
{
   mFishConsts->setSafe( mFishAtSC, mFishAt[i] );
   mFishConsts->setSafe( mFishWaySC, Point4F( mFishWay[i].x, mFishWay[i].y, mode, 0.0f ) );
}

namespace
{
   void lifeLights( SceneRenderState *state, LinearColorF &ambient, LinearColorF &sunColor, F32 &sunUp )
   {
      ambient = state->getAmbientLightColor();
      sunColor = LinearColorF::BLACK;
      sunUp = 0.0f;
      if ( const LightInfo *sun = LIGHTMGR ? LIGHTMGR->getSpecialLight( LightManager::slSunLightType ) : NULL )
      {
         ambient = sun->getAmbient();
         sunColor = sun->getColor();
         sunUp = getMax( -sun->getDirection().z, 0.0f );
      }
   }
}

void AmbientLife::_renderFish( ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance *overrideMat )
{
   if ( overrideMat )
      return;
   if ( !mShadersTried )
      _initShaders();
   if ( mFishShader.isNull() || !_zeroVB( 6 ) )
      return;

   MatrixF viewProj( GFX->getProjectionMatrix() );
   viewProj.mul( GFX->getViewMatrix() );
   viewProj.mul( GFX->getWorldMatrix() );
   const FogData &fog = state->getSceneManager()->getFogData();
   LinearColorF ambient, sunColor;
   F32 sunUp;
   lifeLights( state, ambient, sunColor, sunUp );
   Point3F c( 0.26f * ( ambient.red * 1.4f + sunColor.red * sunUp * 0.35f ),
              0.31f * ( ambient.green * 1.4f + sunColor.green * sunUp * 0.35f ),
              0.38f * ( ambient.blue * 1.4f + sunColor.blue * sunUp * 0.35f ) );
   c.set( 1.0f - mExp( -c.x ), 1.0f - mExp( -c.y ), 1.0f - mExp( -c.z ) );   // (a dark steel blue back, never past white: it shows against the glitter)

   mFishConsts->setSafe( mFishViewProjSC, viewProj );
   mFishConsts->setSafe( mFishEyePosSC, state->getCameraPosition() );
   mFishConsts->setSafe( mFishTimeSC, lifeClock() );
   mFishConsts->setSafe( mFishTintSC, Point4F( c.x, c.y, c.z, 1.0f ) );
   mFishConsts->setSafe( mFishSizeSC, Point4F( FishLeast, 0.0f, 0.0f, 0.0f ) );
   mFishConsts->setSafe( mFishFogDataSC, Point3F( fog.density, fog.densityOffset, fog.atmosphereHeight > 0.0f ? 1.0f / fog.atmosphereHeight : 0.0f ) );
   mFishConsts->setSafe( mFishFogColorSC, Point3F( fog.color.red, fog.color.green, fog.color.blue ) );

   GFX->setShader( mFishShader );
   GFX->setStateBlock( mSolidSB );
   GFX->setVertexBuffer( mZeroVB );
   GFX->setPrimitiveBuffer( NULL );
   const F32 now = lifeClock();
   for ( U32 i = 0; i < FishMost; i++ )
   {
      if ( mFishAt[i].w <= 0.0f || now - mFishAt[i].w >= FishTime )
         continue;
      _setFishConsts( state, i, 0.0f );
      GFX->setShaderConstBuffer( mFishConsts );
      GFX->drawPrimitive( GFXTriangleList, 0, 2 );
   }
}

// All of it, after the solid scene (and its fog, and the path-traced picture): first the birds and the fish, solid;
// then the fish's rings and splashes, blended; the fireflies, added on
void AmbientLife::_renderGlow( ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance *overrideMat )
{
   if ( overrideMat )
      return;
   if ( !mShadersTried )
      _initShaders();
   if ( mBirdsInGlow )
      _renderBirds( ri, state, NULL );
   if ( mFishInGlow )
      _renderFish( ri, state, NULL );

   MatrixF viewProj( GFX->getProjectionMatrix() );
   viewProj.mul( GFX->getViewMatrix() );
   viewProj.mul( GFX->getWorldMatrix() );
   const F32 now = lifeClock();

   if ( mFish && !mFishShader.isNull() && _zeroVB( SplashDrops * 6 ) )
   {
      LinearColorF ambient, sunColor;
      F32 sunUp;
      lifeLights( state, ambient, sunColor, sunUp );
      const Point4F tint( getMin( ambient.red * 1.6f + sunColor.red * 0.3f, 1.0f ), getMin( ambient.green * 1.6f + sunColor.green * 0.3f, 1.0f ),
                          getMin( ambient.blue * 1.6f + sunColor.blue * 0.3f, 1.0f ), 0.8f );
      const FogData &fog = state->getSceneManager()->getFogData();
      mFishConsts->setSafe( mFishViewProjSC, viewProj );
      mFishConsts->setSafe( mFishEyePosSC, state->getCameraPosition() );
      mFishConsts->setSafe( mFishTimeSC, now );
      mFishConsts->setSafe( mFishTintSC, tint );
      mFishConsts->setSafe( mFishFogDataSC, Point3F( fog.density, fog.densityOffset, fog.atmosphereHeight > 0.0f ? 1.0f / fog.atmosphereHeight : 0.0f ) );
      mFishConsts->setSafe( mFishFogColorSC, Point3F( fog.color.red, fog.color.green, fog.color.blue ) );
      mFishConsts->setSafe( mFishSizeSC, Point4F( FishLeast, 0.0f, 0.0f, 0.0f ) );
      GFX->setShader( mFishShader );
      GFX->setStateBlock( mBlendSB );
      GFX->setVertexBuffer( mZeroVB );
      GFX->setPrimitiveBuffer( NULL );
      for ( U32 i = 0; i < FishMost; i++ )
      {
         if ( mFishAt[i].w <= 0.0f || now - mFishAt[i].w >= FishTime + FishAfter )
            continue;
         for ( U32 k = 1; k <= 4; k++ )   // (the rings, then the splashes)
         {
            _setFishConsts( state, i, F32( k ) );
            GFX->setShaderConstBuffer( mFishConsts );
            GFX->drawPrimitive( GFXTriangleList, 0, k <= 2 ? 2 : SplashDrops * 2 );
         }
      }
   }

   const F32 show = mFireflies ? getFirefliesShow() : 0.0f;
   if ( show > 0.02f && mFlyCount && !mFlyShader.isNull() && !mFlyVB.isNull() )
   {
      mFlyConsts->setSafe( mFlyViewProjSC, viewProj );
      mFlyConsts->setSafe( mFlyEyePosSC, state->getCameraPosition() );
      mFlyConsts->setSafe( mFlyTimeSC, now );
      mFlyConsts->setSafe( mFlyColorSC, Point4F( mFireflyColor.red, mFireflyColor.green, mFireflyColor.blue, show ) );
      GFX->setShader( mFlyShader );
      GFX->setShaderConstBuffer( mFlyConsts );
      GFX->setStateBlock( mAddSB );
      GFX->setVertexBuffer( mFlyVB );
      GFX->setPrimitiveBuffer( NULL );
      GFX->drawPrimitive( GFXTriangleList, 0, mFlyCount * 2 );
   }
}

DefineEngineMethod( AmbientLife, getFirefliesShow, F32, (), , "How much of the fireflies show now, 0 .. 1 (the night, the weather, the season).\n" )
{
   return object->getFirefliesShow();
}

DefineEngineMethod( AmbientLife, getFishJumps, S32, (), , "How many fish have jumped so far (this client's).\n" )
{
   return S32( object->getFishJumps() );
}

DefineEngineMethod( AmbientLife, getFishSeen, S32, (), , "How many fish have jumped in front of the camera so far (this client's: within 40 degrees of where it looked).\n" )
{
   return S32( object->getFishSeen() );
}

Point4F AmbientLife::getLastFish() const
{
   return mFishLast < 0 ? Point4F( 0, 0, 0, 0 ) : mFishAt[mFishLast];
}

DefineEngineMethod( AmbientLife, getLastFish, Point4F, (), , "Where the last fish jumped (x y z, on the water) and when (w, s); all 0 if none has (this client's).\n" )
{
   return object->getLastFish();
}

DefineEngineMethod( AmbientLife, getBirdsShow, F32, (), , "How much of the birds show now, 0 .. 1 (the day, the weather).\n" )
{
   return object->getBirdsShow();
}
