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
#include "environment/weatherState.h"

#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "console/typeValidators.h"
#include "core/stream/bitStream.h"
#include "T3D/gameBase/processList.h"
#include "scene/sceneManager.h"
#include "scene/sceneContainer.h"
#include "environment/scatterSky.h"
#include "environment/cloudLayer.h"
#include "environment/timeOfDay.h"
#include "terrain/terrData.h"
#include "T3D/assets/SoundAsset.h"
#include "sfx/sfxSystem.h"
#include "sfx/sfxSource.h"
#include "sfx/sfxTrack.h"
#include "sfx/sfxProfile.h"
#include "sfx/sfxBuffer.h"
#include "materials/materialManager.h"
#include "T3D/fx/particleEmitter.h"

WeatherState *WeatherState::smClient = NULL;
WeatherState *WeatherState::smServer = NULL;

IMPLEMENT_CO_NETOBJECT_V1( WeatherState );

ConsoleDocClass( WeatherState,
   "@brief The level's weather as one value: 0 clear, 0.5 overcast, 1 rain (or snow).\n\n"
   "Greys the ScatterSky and CloudLayers as it clouds over, dims the sun, closes in the fog, and wets the "
   "materials (their dampness) while it rains, drying slowly after. Drives the level's own objects, blending "
   "from what each was set to and giving it back when the weather clears.\n\n"
   "@tsexample\n"
   "new WeatherState(theWeather)\n"
   "{\n"
   "   weather = \"0.3\";\n"
   "};\n"
   "theWeather.setWeather(1, 20); // rain in 20 seconds\n"
   "@endtsexample\n\n"
   "@ingroup enviroMisc"
);

namespace
{
   inline F32 wxSmoothStep( F32 a, F32 b, F32 x )
   {
      F32 t = mClampF( ( x - a ) / ( b - a ), 0.0f, 1.0f );
      return t * t * ( 3.0f - 2.0f * t );
   }
}

WeatherState::WeatherState()
{
   mWeather = 0.0f;
   mSnow = 0.0f;
   mWetTime = 6.0f;
   mDryTime = 360.0f;
   mSeason = 1.0f;
   mSnowLying = 0.0f;
   mTerrainSpan.set( 0.0f, 0.0f );
   mDriveSky = true;
   mDriveClouds = true;
   mDriveFog = true;
   mDriveDampness = true;

   mCurrent = 0.0f;
   mBlendLeft = 0.0f;
   mWetNow = 0.0f;
   mWetSet = false;
   mNight = 0.0f;
   mFindTicks = 0;
   mSounds = true;
   mSoundVolume = 1.0f;
   mCoatShapes = true;
   mCoatSnowTime = 60.0f;
   mCoatMeltTime = 480.0f;
   mSoundsMade = false;
   mSoundClock = 0.0f;
   for ( U32 i = 0; i < SoundCount; i++ )
   {
      mLoopLevel[i] = 0.0f;
      mLoopStuck[i] = 0.0f;
      mLoopRetries[i] = 0;
   }

   mFogSeen = false;
   mFogBase = 0.0f;
   mFogLast = 0.0f;
   mDampSeen = false;
   mDampBase = 0.0f;
   mDampLast = 0.0f;

   mNetFlags.set( Ghostable | ScopeAlways );
   mTypeMask |= EnvironmentObjectType;
}

WeatherState::~WeatherState()
{
}

void WeatherState::initPersistFields()
{
   docsURL;
   addGroup( "Weather" );

      addProtectedFieldV( "weather", TypeRangedF32, Offset( mWeather, WeatherState ), &_setWeatherField, &defaultProtectedGetFn,
         &CommonValidators::NormalizedFloat, "0 clear, 0.5 overcast, 1 rain (or snow). Setting it here changes the weather at once; "
         "setWeather(value, seconds) moves it over time." );

      addFieldV( "snow", TypeRangedF32, Offset( mSnow, WeatherState ), &CommonValidators::NormalizedFloat,
         "0: what falls is rain; 1: snow (no wetting). In between, some of each." );

      addFieldV( "wetTime", TypeRangedF32, Offset( mWetTime, WeatherState ), &CommonValidators::PositiveFloat,
         "Seconds: how quickly things get wet in rain (the time constant)." );

      addFieldV( "dryTime", TypeRangedF32, Offset( mDryTime, WeatherState ), &CommonValidators::PositiveFloat,
         "Seconds to dry from soaked under cloud or at night; about a quarter of that in clear sunshine." );

   endGroup( "Weather" );

   addGroup( "Shapes" );

      addField( "coatShapes", TypeBool, Offset( mCoatShapes, WeatherState ),
         "Shapes (players, their weapons, vehicles) get wet in the rain and snowy in the snow, each on its own: "
         "nothing under cover (a roof over it), drying after (wetTime, dryTime), and melting when the snow stops. "
         "They keep out of the level's dampness. A shape's datablock can leave itself out (weatherCoat).\n"
         "Looks only: nothing in play changes." );
      addFieldV( "coatSnowTime", TypeRangedF32, Offset( mCoatSnowTime, WeatherState ), &CommonValidators::PositiveFloat,
         "Seconds of full snowfall for the snow to cover a shape's top." );
      addFieldV( "coatMeltTime", TypeRangedF32, Offset( mCoatMeltTime, WeatherState ), &CommonValidators::PositiveFloat,
         "Seconds for snow on a shape to go once it stops snowing, in winter (a quarter of that when it is warm, "
         "quicker in rain)." );

   endGroup( "Shapes" );

   addGroup( "Season" );

      addProtectedField( "season", TypeF32, Offset( mSeason, WeatherState ), &_setSeasonField, &defaultProtectedGetFn,
         "0 spring, 1 summer, 2 autumn, 3 winter, anything between on the way from one to the next (clamped to "
         "0 .. 3). From late autumn what falls is snow; the sun runs lower (a TimeOfDay's path) outside summer; "
         "fewer birds in winter. Summer is the level as it was." );

      addProtectedFieldV( "snowLying", TypeRangedF32, Offset( mSnowLying, WeatherState ), &_setSnowLyingField, &defaultProtectedGetFn,
         &CommonValidators::NormalizedFloat,
         "Snow lying, 0 none .. 1 everywhere: the snow line comes down the terrain from its top as it rises, and "
         "snow lies only on ground facing up enough." );

   endGroup( "Season" );

   addGroup( "Weather" );

   endGroup( "Weather" );

   addGroup( "Sound" );

      addField( "sounds", TypeBool, Offset( mSounds, WeatherState ),
         "Play the weather's sounds (core/sfx/weather): wind always, louder in the level's "
         "global wind; rain with the rain; birds by day and crickets on warm nights, neither in rain." );
      addFieldV( "soundVolume", TypeRangedF32, Offset( mSoundVolume, WeatherState ), &CommonValidators::PositiveFloat,
         "Scales all the weather's sounds." );

   endGroup( "Sound" );

   addGroup( "Drives" );

      addField( "driveSky", TypeBool, Offset( mDriveSky, WeatherState ), "Grey the ScatterSky and dim its sun as it clouds over." );
      addField( "driveClouds", TypeBool, Offset( mDriveClouds, WeatherState ), "Close and darken the CloudLayers as it clouds over." );
      addField( "driveFog", TypeBool, Offset( mDriveFog, WeatherState ), "Bring the level's fog closer as it clouds over and rains." );
      addField( "driveDampness", TypeBool, Offset( mDriveDampness, WeatherState ), "Wet the materials (dampness) while it rains, drying after." );

   endGroup( "Drives" );

   Parent::initPersistFields();
}

bool WeatherState::_setWeatherField( void *object, const char *index, const char *data )
{
   WeatherState *ws = static_cast<WeatherState*>( object );
   ws->setWeather( dAtof( data ), 0.0f );
   return false;
}

// Set from script on the server: the clients get it at once
bool WeatherState::_setSeasonField( void *object, const char *index, const char *data )
{
   WeatherState *ws = static_cast<WeatherState*>( object );
   ws->mSeason = mClampF( dAtof( data ), 0.0f, 3.0f );
   if ( ws->isServerObject() )
      ws->setMaskBits( WeatherMask );
   return false;
}

bool WeatherState::_setSnowLyingField( void *object, const char *index, const char *data )
{
   WeatherState *ws = static_cast<WeatherState*>( object );
   ws->mSnowLying = mClampF( dAtof( data ), 0.0f, 1.0f );
   if ( ws->isServerObject() )
      ws->setMaskBits( WeatherMask );
   return false;
}

void WeatherState::inspectPostApply()
{
   Parent::inspectPostApply();
   setMaskBits( WeatherMask );
}

bool WeatherState::onAdd()
{
   if ( !Parent::onAdd() )
      return false;

   setGlobalBounds();
   resetWorldBox();
   addToScene();

   if ( isServerObject() )
   {
      mCurrent = mWeather;
      mBlendLeft = 0.0f;
      if ( !smServer )
         smServer = this;
   }
   else if ( !smClient )
      smClient = this;

   setProcessTick( true );
   return true;
}

void WeatherState::onRemove()
{
   if ( isClientObject() )
   {
      _giveBack();
      _soundStop();
   }
   for ( U32 i = 0; i < mTimes.size(); i++ )
      if ( !mTimes[i].isNull() )
         mTimes[i]->setSeasonTilt( 0.0f );

   if ( smClient == this )
      smClient = NULL;
   if ( smServer == this )
      smServer = NULL;

   removeFromScene();
   Parent::onRemove();
}

U32 WeatherState::packUpdate( NetConnection *conn, U32 mask, BitStream *stream )
{
   U32 retMask = Parent::packUpdate( conn, mask, stream );

   if ( stream->writeFlag( mask & WeatherMask ) )
   {
      stream->write( mCurrent );
      stream->write( mWeather );
      stream->write( mBlendLeft );
      stream->write( mSnow );
      stream->write( mWetTime );
      stream->write( mDryTime );
      stream->write( mSeason );
      stream->write( mSnowLying );
      stream->writeFlag( mDriveSky );
      stream->writeFlag( mDriveClouds );
      stream->writeFlag( mDriveFog );
      stream->writeFlag( mDriveDampness );
      stream->writeFlag( mSounds );
      stream->write( mSoundVolume );
      stream->writeFlag( mCoatShapes );
      stream->write( mCoatSnowTime );
      stream->write( mCoatMeltTime );
   }

   return retMask;
}

void WeatherState::unpackUpdate( NetConnection *conn, BitStream *stream )
{
   Parent::unpackUpdate( conn, stream );

   if ( stream->readFlag() )   // WeatherMask
   {
      stream->read( &mCurrent );
      stream->read( &mWeather );
      stream->read( &mBlendLeft );
      stream->read( &mSnow );
      stream->read( &mWetTime );
      stream->read( &mDryTime );
      stream->read( &mSeason );
      stream->read( &mSnowLying );

      const bool sky = stream->readFlag();
      const bool clouds = stream->readFlag();
      const bool fog = stream->readFlag();
      const bool damp = stream->readFlag();
      mSounds = stream->readFlag();
      stream->read( &mSoundVolume );
      // Not in a take recorded before the coat (NetConnection::smNetFormatChanges): the defaults stay.
      if ( !conn->demoLacks( "WeatherCoat" ) )
      {
         mCoatShapes = stream->readFlag();
         stream->read( &mCoatSnowTime );
         stream->read( &mCoatMeltTime );
      }

      // A drive turned off gives its object back as the level set it
      if ( ( mDriveSky && !sky ) || ( mDriveClouds && !clouds ) || ( mDriveFog && !fog ) || ( mDriveDampness && !damp ) )
         _giveBack();

      mDriveSky = sky;
      mDriveClouds = clouds;
      mDriveFog = fog;
      mDriveDampness = damp;
   }
}

void WeatherState::setWeather( F32 target, F32 seconds )
{
   mWeather = mClampF( target, 0.0f, 1.0f );
   mBlendLeft = getMax( seconds, 0.0f );
   if ( mBlendLeft <= 0.0f )
      mCurrent = mWeather;
   if ( isServerObject() )
      setMaskBits( WeatherMask );
}

F32 WeatherState::getOvercast() const
{
   return wxSmoothStep( 0.0f, 0.6f, mCurrent );
}

F32 WeatherState::getPrecip() const
{
   return wxSmoothStep( 0.45f, 1.0f, mCurrent );
}

F32 WeatherState::getRainAmount() const
{
   return getPrecip() * ( 1.0f - getSnowFraction() );
}

F32 WeatherState::getSnowfallAmount() const
{
   return getPrecip() * getSnowFraction();
}

// The season runs 0 spring .. 3 winter
F32 WeatherState::getSnowCold() const
{
   return wxSmoothStep( 2.4f, 2.8f, mClampF( mSeason, 0.0f, 3.0f ) );
}

F32 WeatherState::getSnowFraction() const
{
   return getMax( mSnow, getSnowCold() );
}

F32 WeatherState::getSeasonBirds() const
{
   const F32 s = mClampF( mSeason, 0.0f, 3.0f );
   const F32 spring = mClampF( 1.0f - s, 0.0f, 1.0f );
   const F32 winter = mClampF( s - 2.0f, 0.0f, 1.0f );
   return ( 1.0f + 0.3f * spring ) * ( 1.0f - 0.7f * winter );
}

F32 WeatherState::getSeasonWarm() const
{
   const F32 s = mClampF( mSeason, 0.0f, 3.0f );
   return wxSmoothStep( -0.5f, 0.7f, s ) * ( 1.0f - wxSmoothStep( 1.6f, 2.6f, s ) );
}

// None in summer, 11.7 degrees in spring and autumn, 23.4 in winter
F32 WeatherState::getSeasonSunTilt() const
{
   const F32 s = mClampF( mSeason, 0.0f, 3.0f );
   return 23.44f * ( 1.0f - mCos( ( s - 1.0f ) * M_HALFPI_F ) ) * 0.5f;
}

// Summer is the level as it is: spring fresher, autumn gold and red, winter brown and grey, each fading into the next
Point4F WeatherState::getSeasonTint() const
{
   const F32 s = mClampF( mSeason, 0.0f, 3.0f );
   const Point4F w( mClampF( 1.0f - s, 0.0f, 1.0f ), mClampF( 1.0f - mFabs( s - 2.0f ), 0.0f, 1.0f ),
                    mClampF( s - 2.0f, 0.0f, 1.0f ), 0.0f );
   return Point4F( w.x, w.y, w.z, ( w.x + w.y + w.z ) > 0.0f ? 1.0f : 0.0f );
}

// SnowLine: from over the terrain's top (none) down past its bottom (all) as the snow lying rises
Point2F WeatherState::getSnowCover() const
{
   const F32 lo = mTerrainSpan.x, hi = getMax( mTerrainSpan.y, mTerrainSpan.x + 4.0f );
   return Point2F( wxSmoothStep( 0.0f, 0.06f, mSnowLying ),
                   mLerp( lo + ( hi - lo ) * 0.8f, lo - 3.0f, mClampF( mSnowLying, 0.0f, 1.0f ) ) );
}

void WeatherState::processTick( const Move *move )
{
   Parent::processTick( move );

   const F32 dt = TickSec;

   // On the way to the target: the same straight line on both sides (the client starts from the server's
   // value each update, so the two never drift apart for long)
   if ( mBlendLeft > 0.0f )
   {
      const F32 step = getMin( dt, mBlendLeft );
      mCurrent += ( mWeather - mCurrent ) * ( step / mBlendLeft );
      mBlendLeft -= step;
      if ( mBlendLeft <= 0.0f )
      {
         mBlendLeft = 0.0f;
         mCurrent = mWeather;
      }
   }
   else
      mCurrent = mWeather;

   if ( mFindTicks == 0 )
      _findObjects();
   mFindTicks = ( mFindTicks + 1 ) % 32;

   _readNight();
   _wetTick( dt );

   // The season's sun, on both sides (each works out its own sun from the TimeOfDay)
   const F32 tilt = getSeasonSunTilt();
   for ( U32 i = 0; i < mTimes.size(); i++ )
      if ( !mTimes[i].isNull() )
         mTimes[i]->setSeasonTilt( tilt );

   if ( isClientObject() )
   {
      _push();
      _soundTick( dt );
   }
}

// SoundUpdate: each loop at the volume the weather asks for, eased toward it (no clicks). What
// the original reads from the land round the camera (the shore, rivers, height) is left to the level's own emitters: the
// surf and stream loops are there for them (core/sfx/weather)
void WeatherState::_soundTick( F32 dt )
{
   if ( !mSounds || !SFX )
   {
      _soundStop();
      return;
   }

   // Each loop's source made once its sound has loaded: one given a voice before that comes up stopped
   static const char *ids[SoundCount] = { "Core_SFX:weatherWind", "Core_SFX:weatherRain", "Core_SFX:weatherBirds", "Core_SFX:weatherCrickets" };
   if ( !mSoundsMade )
   {
      mSoundsMade = true;
      for ( U32 i = 0; i < SoundCount; i++ )
      {
         if ( !AssetDatabase.isDeclaredAsset( ids[i] ) )
            continue;
         AssetPtr<SoundAsset> asset;
         asset = ids[i];
         mLoopTrack[i] = asset.notNull() ? asset->getSFXTrack() : NULL;
      }
   }
   for ( U32 i = 0; i < SoundCount; i++ )
   {
      if ( !mLoop[i].isNull() || mLoopTrack[i].isNull() )
         continue;
      SFXProfile *profile = dynamic_cast<SFXProfile*>( mLoopTrack[i].getObject() );
      SFXBuffer *buffer = profile ? profile->getBuffer() : NULL;
      if ( profile && ( !buffer || !buffer->isReady() ) )
         continue;
      mLoop[i] = SFX->createSource( mLoopTrack[i] );
      if ( !mLoop[i].isNull() )
      {
         mLoop[i]->setVolume( mLoopLevel[i] * mSoundVolume );
         mLoop[i]->play();
      }
   }

   mSoundClock += dt;
   const F32 day = 1.0f - mNight, rain = getRainAmount(), precip = getPrecip();
   const F32 wind = mClampF( ParticleEmitter::mWindVelocity.len() / 18.0f, 0.0f, 1.0f );
   F32 want[SoundCount];
   want[SoundWind] = ( 0.08f + 0.75f * mPow( wind, 0.8f ) ) * ( 0.8f + 0.2f * mSin( mSoundClock * 0.37f ) * mSin( mSoundClock * 0.21f + 1.0f ) );
   want[SoundRain] = 0.75f * mPow( rain, 0.8f );
   want[SoundBirds] = 0.5f * day * ( 1.0f - precip ) * ( 1.0f - 0.6f * getOvercast() ) * getSeasonBirds();
   want[SoundCrickets] = 0.35f * wxSmoothStep( 0.3f, 0.8f, mNight ) * ( 1.0f - precip ) * getSeasonWarm();

   const F32 k = getMin( dt * 1.5f, 1.0f );
   for ( U32 i = 0; i < SoundCount; i++ )
   {
      mLoopLevel[i] += ( mClampF( want[i], 0.0f, 1.0f ) - mLoopLevel[i] ) * k;
      if ( !mLoop[i].isNull() )
      {
         mLoop[i]->setVolume( mLoopLevel[i] * mSoundVolume );
         // A loop given its voice before its sound had loaded comes up stopped for good (heard at once, as the
         // wind is): after half a second like that, a new source for it, a few times at most
         if ( mLoopLevel[i] > 0.001f && !mLoop[i]->isPlaying() )
            mLoopStuck[i] += dt;
         else
            mLoopStuck[i] = 0.0f;
         if ( mLoopStuck[i] > 1.0f + mLoopRetries[i] && mLoopRetries[i] < 6 )
         {
            mLoopStuck[i] = 0.0f;
            mLoopRetries[i]++;
            SFXSource *old = mLoop[i];
            SFXTrack *track = old->getTrack();
            SFX_DELETE( old );
            mLoop[i] = track ? SFX->createSource( track ) : NULL;
            if ( !mLoop[i].isNull() )
            {
               mLoop[i]->setVolume( mLoopLevel[i] * mSoundVolume );
               mLoop[i]->play();
            }
            Con::printf( "weather: the %s loop was stopped, made again (%u)", ids[i] + 16, mLoopRetries[i] );
         }
      }
   }
}

void WeatherState::_soundStop()
{
   for ( U32 i = 0; i < SoundCount; i++ )
   {
      if ( !mLoop[i].isNull() )
      {
         SFXSource *source = mLoop[i];
         SFX_DELETE( source );
      }
      mLoop[i] = NULL;
      mLoopTrack[i] = NULL;
      mLoopLevel[i] = 0.0f;
      mLoopStuck[i] = 0.0f;
      mLoopRetries[i] = 0;
   }
   mSoundsMade = false;
}

// WetTick: up toward the rain over wetTime (a time constant); when it stops or eases, down
// toward it in a straight line, dryTime from soaked under cloud or at night, four times as quick in full sun
void WeatherState::_wetTick( F32 dt )
{
   const F32 r = getRainAmount();
   if ( !mWetSet )
   {
      mWetNow = r;
      mWetSet = true;
      return;
   }

   if ( r >= mWetNow )
      mWetNow += ( r - mWetNow ) * ( 1.0f - mExp( -dt / getMax( mWetTime, 0.01f ) ) );
   else
      mWetNow = getMax( r, mWetNow - getDryRate() * dt );

   if ( mWetNow < 0.002f )
      mWetNow = 0.0f;
}

F32 WeatherState::getDryRate() const
{
   // The wind (the level's global wind, as ForestWindEmitter sets it; 0 .. 1 at 4.5 m/s) a little more
   const F32 sun = ( 1.0f - mNight ) * ( 1.0f - getOvercast() );
   const F32 wind = ParticleEmitter::mWindVelocity.len() / 4.5f;
   return ( 1.0f + 3.0f * sun + 0.1f * wind ) / getMax( mDryTime, 0.01f );
}

bool WeatherState::isCovered( const Point3F &pos, F32 height, F32 *coverZ )
{
   // What keeps the rain off: buildings, rocks and other static shapes, the terrain (a cliff or overhang above),
   // and vehicles (sitting in one)
   static const U32 coverMask = StaticObjectType | StaticShapeObjectType | InteriorLikeObjectType |
                                TerrainObjectType | TerrainLikeObjectType | VehicleObjectType;
   // A surface met from under it (the terrain over a ray that starts under the ground, a floor below) faces up:
   // the ray goes on from just past it
   const Point3F end = pos + Point3F( 0.0f, 0.0f, height );
   Point3F from = pos;
   for ( U32 i = 0; i < 4; i++ )
   {
      RayInfo ri;
      if ( !gClientContainer.castRay( from, end, coverMask, &ri ) )
         return false;
      if ( ri.normal.z <= 0.1f )
      {
         if ( coverZ )
            *coverZ = ri.point.z;
         return true;
      }
      from.z = ri.point.z + 0.02f;
      if ( from.z >= end.z )
         return false;
   }
   return false;
}

DefineEngineFunction( weatherIsCovered, bool, ( Point3F pos, F32 height ), ( 60.0f ),
   "Whether something over this point keeps the rain and snow off it (an upward ray, the client's scene).\n" )
{
   return WeatherState::isCovered( pos, height );
}

void WeatherState::_findObjects()
{
   mSkies.clear();
   mClouds.clear();
   mTimes.clear();

   SceneContainer *container = getContainer();
   if ( !container )
      return;

   Vector<SceneObject*> found;
   container->findObjectList( EnvironmentObjectType, &found );
   for ( U32 i = 0; i < found.size(); i++ )
   {
      if ( ScatterSky *sky = dynamic_cast<ScatterSky*>( found[i] ) )
         mSkies.push_back( sky );
      else if ( CloudLayer *cl = dynamic_cast<CloudLayer*>( found[i] ) )
         mClouds.push_back( cl );
      else if ( TimeOfDay *tod = dynamic_cast<TimeOfDay*>( found[i] ) )
         mTimes.push_back( tod );
   }

   // The terrains' span, for the snow line
   found.clear();
   container->findObjectList( TerrainObjectType, &found );
   bool any = false;
   for ( U32 i = 0; i < found.size(); i++ )
   {
      const Box3F &box = found[i]->getWorldBox();
      if ( !any )
         mTerrainSpan.set( box.minExtents.z, box.maxExtents.z );
      else
         mTerrainSpan.set( getMin( mTerrainSpan.x, box.minExtents.z ), getMax( mTerrainSpan.y, box.maxExtents.z ) );
      any = true;
   }
}

// Night from the first sky's sun: day while it's over the horizon, night once it's 6 degrees under
void WeatherState::_readNight()
{
   for ( U32 i = 0; i < mSkies.size(); i++ )
   {
      if ( mSkies[i].isNull() )
         continue;
      const F32 h = mSin( mDegToRad( mSkies[i]->getElevation() ) );
      mNight = 1.0f - wxSmoothStep( -0.1f, 0.05f, h );
      return;
   }
   mNight = 0.0f;
}

void WeatherState::_push()
{
   const F32 oc = getOvercast();
   const F32 rain = getRainAmount();
   const F32 snow = getSnowfallAmount();

   if ( mDriveSky )
      for ( U32 i = 0; i < mSkies.size(); i++ )
         if ( !mSkies[i].isNull() )
            mSkies[i]->setWeather( oc, rain, snow );

   if ( mDriveClouds )
      for ( U32 i = 0; i < mClouds.size(); i++ )
         if ( !mClouds[i].isNull() )
            mClouds[i]->setWeather( oc, rain );

   // The fog: the haze is mix(1, 0.4, overcast) x mix(1, 0.5, precip) as far, so the density over that.
   // Whatever else sets the density (the LevelInfo) becomes the new base the next time it's seen changed.
   SceneManager *sm = getSceneManager();
   if ( mDriveFog && sm )
   {
      FogData fog = sm->getFogData();
      if ( !mFogSeen || mFabs( fog.density - mFogLast ) > 1e-7f )
      {
         mFogBase = fog.density;
         mFogSeen = true;
      }
      const F32 nearer = mLerp( 1.0f, 0.4f, oc ) * mLerp( 1.0f, 0.5f, getPrecip() );
      fog.density = mFogBase / nearer;
      mFogLast = fog.density;
      sm->setFogData( fog );
   }

   // The materials' dampness: the level's as the least, the wetness over it
   if ( mDriveDampness && MATMGR )
   {
      const F32 cur = MATMGR->getDampness();
      if ( !mDampSeen || mFabs( cur - mDampLast ) > 1e-6f )
      {
         mDampBase = cur;
         mDampSeen = true;
      }
      const F32 out = getMax( mDampBase, mWetNow );
      MATMGR->setDampness( out );
      mDampLast = out;
   }
}

void WeatherState::_giveBack()
{
   for ( U32 i = 0; i < mSkies.size(); i++ )
      if ( !mSkies[i].isNull() )
         mSkies[i]->setWeather( 0.0f, 0.0f, 0.0f );
   for ( U32 i = 0; i < mClouds.size(); i++ )
      if ( !mClouds[i].isNull() )
         mClouds[i]->setWeather( 0.0f, 0.0f );

   SceneManager *sm = getSceneManager();
   if ( mFogSeen && sm )
   {
      FogData fog = sm->getFogData();
      if ( mFabs( fog.density - mFogLast ) <= 1e-7f )
         fog.density = mFogBase;
      sm->setFogData( fog );
      mFogSeen = false;
   }

   if ( mDampSeen && MATMGR )
   {
      if ( mFabs( MATMGR->getDampness() - mDampLast ) <= 1e-6f )
         MATMGR->setDampness( mDampBase );
      mDampSeen = false;
   }
}

//-----------------------------------------------------------------------------

DefineEngineMethod( WeatherState, setWeather, void, ( F32 value, F32 seconds ), ( 0.0f ),
   "Move the weather to value (0 clear, 0.5 overcast, 1 rain or snow) over seconds (0: at once).\n" )
{
   object->setWeather( value, seconds );
}

DefineEngineMethod( WeatherState, getWeather, F32, (), , "The weather now (0 .. 1), on its way to the target.\n" )
{
   return object->getWeather();
}

DefineEngineMethod( WeatherState, getOvercast, F32, (), , "How overcast, 0 .. 1.\n" )
{
   return object->getOvercast();
}

DefineEngineMethod( WeatherState, getPrecip, F32, (), , "How hard it rains or snows, 0 .. 1.\n" )
{
   return object->getPrecip();
}

DefineEngineMethod( WeatherState, getRainAmount, F32, (), , "How hard it rains, 0 .. 1.\n" )
{
   return object->getRainAmount();
}

DefineEngineMethod( WeatherState, getSnowfallAmount, F32, (), , "How hard it snows, 0 .. 1.\n" )
{
   return object->getSnowfallAmount();
}

DefineEngineMethod( WeatherState, getWetness, F32, (), , "How wet things are, 0 .. 1: up with the rain, drying slowly after.\n" )
{
   return object->getWetness();
}

DefineEngineMethod( WeatherState, report, void, (), , "Print the weather's numbers to the console.\n" )
{
   Con::printf( "weather: %s now %.3f (to %.3f), overcast %.3f, precip %.3f, rain %.3f, snow %.3f, wet %.3f, night %.2f",
      object->isServerObject() ? "server" : "client", object->getWeather(), object->getTarget(), object->getOvercast(),
      object->getPrecip(), object->getRainAmount(), object->getSnowfallAmount(), object->getWetness(), object->getNight() );
   const Point2F cover = object->getSnowCover();
   Con::printf( "weather: season %.2f (snow cold %.2f, birds %.2f, warm %.2f, sun %.1f deg lower), snow lying %.2f (%.2f, line %.1f m)",
      object->getSeason(), object->getSnowCold(), object->getSeasonBirds(), object->getSeasonWarm(), object->getSeasonSunTilt(),
      object->getSnowLying(), cover.x, cover.y );
}

DefineEngineFunction( getClientWeatherState, S32, (), , "The client's WeatherState's id, or 0 if the level has none.\n" )
{
   WeatherState *ws = WeatherState::getClient();
   return ws ? ws->getId() : 0;
}
