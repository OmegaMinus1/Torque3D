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

#ifndef _WEATHERSTATE_H_
#define _WEATHERSTATE_H_

#ifndef _SCENEOBJECT_H_
#include "scene/sceneObject.h"
#endif

class ScatterSky;
class CloudLayer;
class TimeOfDay;
class SFXSource;

/// The level's weather as one value:
/// 0 clear, 0.5 overcast, 1 rain (or snow, with `snow` at 1).
///
/// Everything else is worked out from it:
///  - overcast  smoothstep(0, 0.6, weather): the ScatterSky and CloudLayers grey over, the sun dims to a fifth,
///              the fog closes in
///  - precip    smoothstep(0.45, 1, weather), split into rain and snowfall by `snow`
///  - wetness   up with the rain over a few seconds (wetTime), drying back over dryTime seconds when it stops or
///              eases, about four times as quick in sunshine; drives the materials' dampness (MATMGR)
///  - season    0 spring, 1 summer, 2 autumn, 3 winter: what falls turns to snow late in autumn,
///              the sun runs lower (a TimeOfDay's path), fewer birds in winter, warm nights from spring to autumn
///  - snowLying 0 .. 1: the snow line comes down the terrain from its top as it rises, snow lying on what faces up
///
/// It drives the level's own objects rather than replacing them: each pushed value is blended from what that
/// object was set to, and given back when the weather clears or the WeatherState goes. Run on both sides (so
/// script on the server can read the wetness); only the client pushes into the sky, clouds, fog and materials.
/// Later phases read it too: precipitation, lightning, birds.
class WeatherState : public SceneObject
{
   typedef SceneObject Parent;

   enum NetMaskBits
   {
      WeatherMask = Parent::NextFreeMask << 0,
      NextFreeMask = Parent::NextFreeMask << 1
   };

public:

   WeatherState();
   virtual ~WeatherState();

   DECLARE_CONOBJECT( WeatherState );
   DECLARE_CATEGORY( "Environment \t Weather" );

   static void initPersistFields();
   void inspectPostApply() override;

   bool onAdd() override;
   void onRemove() override;

   U32 packUpdate( NetConnection *conn, U32 mask, BitStream *stream ) override;
   void unpackUpdate( NetConnection *conn, BitStream *stream ) override;

   void processTick( const Move *move ) override;

   /// Move the weather to `target` (0 .. 1) over `seconds` (0: at once).
   void setWeather( F32 target, F32 seconds );

   F32 getWeather() const { return mCurrent; }
   F32 getTarget() const { return mWeather; }
   F32 getOvercast() const;
   F32 getPrecip() const;
   F32 getRainAmount() const;
   F32 getSnowfallAmount() const;
   F32 getWetness() const { return mWetNow; }
   F32 getNight() const { return mNight; }
   F32 getSnow() const { return mSnow; }

   // The season
   F32 getSeason() const { return mSeason; }
   F32 getSnowCold() const;          ///< Cold enough that what falls is snow, 0 .. 1 (late autumn on)
   F32 getSnowFraction() const;      ///< What falls: 0 rain .. 1 snow (the season's cold, or `snow`)
   F32 getSeasonBirds() const;       ///< Birds against summer's (more in spring, few in winter)
   F32 getSeasonWarm() const;        ///< Warm nights, 0 .. 1 (crickets, fireflies)
   F32 getSeasonSunTilt() const;     ///< Degrees the sun's path runs lower than summer's
   F32 getSnowLying() const { return mSnowLying; }
   /// Snow lying: x how much (0 .. 1), y the snow line (world z, m). Client: from the terrains' heights.
   Point2F getSnowCover() const;
   /// The season's colours on what is green (MFT_SeasonTint, the ray tracer's rtSeason): x spring, y autumn,
   /// z winter, each 0 .. 1 (summer is none of them), w 1 outside summer.
   Point4F getSeasonTint() const;

   // Shapes' own weather (ShapeBase's coat: players, their weapons, vehicles)
   bool getCoatShapes() const { return mCoatShapes; }
   F32 getWetTime() const { return mWetTime; }
   F32 getCoatSnowTime() const { return mCoatSnowTime; }
   F32 getCoatMeltTime() const { return mCoatMeltTime; }
   /// How quickly wet things dry (per second, of soaked): quicker in sunshine and a little in wind.
   F32 getDryRate() const;
   /// Whether anything is over `pos` within `height` m that keeps the rain and snow off (client).
   /// @a coverZ, if given, gets the cover's underside (world z).
   static bool isCovered( const Point3F &pos, F32 height = 60.0f, F32 *coverZ = NULL );

   /// The client's WeatherState, if the level has one (for the other weather objects to read).
   static WeatherState* getClient() { return smClient; }
   /// The server's.
   static WeatherState* getServer() { return smServer; }

protected:

   static bool _setWeatherField( void *object, const char *index, const char *data );
   static bool _setSeasonField( void *object, const char *index, const char *data );
   static bool _setSnowLyingField( void *object, const char *index, const char *data );

   void _wetTick( F32 dt );
   void _findObjects();
   void _readNight();
   void _push();
   void _giveBack();
   void _soundTick( F32 dt );
   void _soundStop();

   // Fields
   F32 mWeather;          ///< Where the weather is going (saved)
   F32 mSnow;             ///< 0 rain, 1 snow (until the seasons come)
   F32 mWetTime;          ///< Seconds: wetting's time constant
   F32 mDryTime;          ///< Seconds to dry from soaked under cloud or at night
   F32 mSeason;           ///< 0 spring, 1 summer, 2 autumn, 3 winter
   F32 mSnowLying;        ///< 0 none .. 1 everywhere
   bool mDriveSky;
   bool mDriveClouds;
   bool mDriveFog;
   bool mDriveDampness;
   bool mSounds;          ///< Play the weather's sounds (wind, rain, birds, crickets)
   bool mCoatShapes;      ///< Shapes get wet and snowy (ShapeBase's coat) under the open sky
   F32 mCoatSnowTime;     ///< Seconds of full snowfall for snow to cover a shape's top
   F32 mCoatMeltTime;     ///< Seconds for it to go in winter once the snow stops (a quarter of that when it's warm)
   F32 mSoundVolume;

   // Runtime
   F32 mCurrent;          ///< The weather now
   F32 mBlendLeft;        ///< Seconds left on the way to mWeather
   F32 mWetNow;
   bool mWetSet;
   F32 mNight;            ///< 0 day .. 1 night, from the sky's sun
   U32 mFindTicks;

   // The weather's sound loops (client): wind, rain, birds, crickets, each at the level the weather asks for
   enum { SoundWind, SoundRain, SoundBirds, SoundCrickets, SoundCount };
   SimObjectPtr<SFXSource> mLoop[SoundCount];
   SimObjectPtr<SFXTrack> mLoopTrack[SoundCount];
   F32 mLoopLevel[SoundCount];
   F32 mLoopStuck[SoundCount];   ///< How long each has been wanted but not playing (s)
   U32 mLoopRetries[SoundCount];
   bool mSoundsMade;
   F32 mSoundClock;

   Vector< SimObjectPtr<ScatterSky> > mSkies;
   Vector< SimObjectPtr<CloudLayer> > mClouds;
   Vector< SimObjectPtr<TimeOfDay> > mTimes;
   Point2F mTerrainSpan;  ///< The terrains' lowest and highest z (from their boxes)

   // What the level set, to blend from and give back (client)
   bool mFogSeen;
   F32 mFogBase;
   F32 mFogLast;
   bool mDampSeen;
   F32 mDampBase;
   F32 mDampLast;

   static WeatherState *smClient;
   static WeatherState *smServer;
};

#endif // _WEATHERSTATE_H_
