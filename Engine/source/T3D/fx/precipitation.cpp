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

#include "platform/platform.h"
#include "T3D/fx/precipitation.h"

#include "math/mathIO.h"
#include "console/consoleTypes.h"
#include "console/typeValidators.h"
#include "scene/sceneManager.h"
#include "scene/sceneRenderState.h"
#include "lighting/lightInfo.h"
#include "lighting/lightManager.h"
#include "materials/shaderData.h"
#include "T3D/gameBase/gameConnection.h"
#include "T3D/player.h"
#include "core/stream/bitStream.h"
#include "platform/profiler.h"
#include "renderInstance/renderPassManager.h"
#include "sfx/sfxSystem.h"
#include "sfx/sfxTrack.h"
#include "sfx/sfxSource.h"
#include "sfx/sfxTypes.h"
#include "console/engineAPI.h"
#include "particleEmitter.h"
#include "environment/weatherState.h"
#include "gfx/gfxVertexBuffer.h"

static const U32 dropHitMask = 
   TerrainObjectType |
   WaterObjectType |
   StaticShapeObjectType;

IMPLEMENT_CO_NETOBJECT_V1(Precipitation);
IMPLEMENT_CO_DATABLOCK_V1(PrecipitationData);

ConsoleDocClass( Precipitation,
   "@brief Defines a precipitation based storm (rain, snow, etc).\n\n"

   "The Precipitation effect works by creating many 'drops' within a fixed size "
   "box. This box can be configured to move around with the camera (to simulate "
   "level-wide precipitation), or to remain in a fixed position (to simulate "
   "localized precipitation). When #followCam is true, the box containing the "
   "droplets can be thought of as centered on the camera then pushed slightly "
   "forward in the direction the camera is facing so most of the box is in "
   "front of the camera (allowing more drops to be visible on screen at once).\n\n"

   "The effect can also be configured to create a small 'splash' whenever a drop "
   "hits another world object.\n\n"

   "@tsexample\n"
   "// The following is added to a level file (.mis) by the World Editor\n"
   "new Precipitation( TheRain )\n"
   "{\n"
   "   dropSize = \"0.5\";\n"
   "   splashSize = \"0.5\";\n"
   "   splashMS = \"250\";\n"
   "   animateSplashes = \"1\";\n"
   "   dropAnimateMS = \"0\";\n"
   "   fadeDist = \"0\";\n"
   "   fadeDistEnd = \"0\";\n"
   "   useTrueBillboards = \"0\";\n"
   "   useLighting = \"0\";\n"
   "   glowIntensity = \"0 0 0 0\";\n"
   "   reflect = \"0\";\n"
   "   rotateWithCamVel = \"1\";\n"
   "   doCollision = \"1\";\n"
   "   hitPlayers = \"0\";\n"
   "   hitVehicles = \"0\";\n"
   "   followCam = \"1\";\n"
   "   useWind = \"0\";\n"
   "   minSpeed = \"1.5\";\n"
   "   maxSpeed = \"2\";\n"
   "   minMass = \"0.75\";\n"
   "   maxMass = \"0.85\";\n"
   "   useTurbulence = \"0\";\n"
   "   maxTurbulence = \"0.1\";\n"
   "   turbulenceSpeed = \"0.2\";\n"
   "   numDrops = \"1024\";\n"
   "   boxWidth = \"200\";\n"
   "   boxHeight = \"100\";\n"
   "   dataBlock = \"HeavyRain\";\n"
   "};\n"
   "@endtsexample\n"
   "@ingroup FX\n"
   "@ingroup Atmosphere\n"
   "@see PrecipitationData\n"
);

ConsoleDocClass( PrecipitationData,
   "@brief Defines the droplets used in a storm (raindrops, snowflakes, etc).\n\n"
   "@tsexample\n"
   "datablock PrecipitationData( HeavyRain )\n"
   "{\n"
   "   soundProfile = \"HeavyRainSound\";\n"
   "   dropTexture = \"art/environment/precipitation/rain\";\n"
   "   splashTexture = \"art/environment/precipitation/water_splash\";\n"
   "   dropsPerSide = 4;\n"
   "   splashesPerSide = 2;\n"
   "};\n"
   "@endtsexample\n"
   "@ingroup FX\n"
   "@ingroup Atmosphere\n"
   "@see Precipitation\n"
);


//----------------------------------------------------------
// PrecipitationData
//----------------------------------------------------------
PrecipitationData::PrecipitationData()
{
   mDropShaderName   = StringTable->EmptyString();

   mSplashShaderName = StringTable->EmptyString();

   mDropsPerSide     = 4;
   mSplashesPerSide  = 2;
}

void PrecipitationData::initPersistFields()
{
   docsURL;
   ADD_FIELD("SoundAsset", TypeSoundAssetRef, Offset(mSoundAssetRef, PrecipitationData))
      .doc("Looping SFXProfile effect to play while Precipitation is active.");
      
   ADD_FIELD("DropAsset", TypeImageAssetRef, Offset(mDropAssetRef, PrecipitationData))
      .doc("@brief Texture asset for drop particles.\n\n"
      "The drop texture can contain several different drop sub-textures "
      "arranged in a grid. There must be the same number of rows as columns. A "
      "random frame will be chosen for each drop.");

   addField( "dropShader", TypeString, Offset(mDropShaderName, PrecipitationData),
      "The name of the shader used for raindrops." );
      
   ADD_FIELD("SplashAsset", TypeImageAssetRef, Offset(mSplashAssetRef, PrecipitationData))
      .doc("@brief Texture asset for splash particles.\n\n"
      "The splash texture can contain several different splash sub-textures "
      "arranged in a grid. There must be the same number of rows as columns. A "
      "random frame will be chosen for each splash.");

   addField( "splashShader", TypeString, Offset(mSplashShaderName, PrecipitationData),
      "The name of the shader used for splashes." );
   addFieldV( "dropsPerSide", TypeRangedS32, Offset(mDropsPerSide, PrecipitationData), &CommonValidators::PositiveInt,
      "@brief How many rows and columns are in the raindrop texture.\n\n"
      "For example, if the texture has 16 raindrops arranged in a grid, this "
      "field should be set to 4." );
   addFieldV( "splashesPerSide", TypeRangedS32, Offset(mSplashesPerSide, PrecipitationData), &CommonValidators::PositiveInt,
      "@brief How many rows and columns are in the splash texture.\n\n"
      "For example, if the texture has 9 splashes arranged in a grid, this "
      "field should be set to 3." );

   Parent::initPersistFields();
}

bool PrecipitationData::preload( bool server, String &errorStr )
{
   if( Parent::preload( server, errorStr) == false)
      return false;
   if (!server)
   {
      if (mSoundAssetRef.isNull())
      {
         //return false; -TODO: trigger asset download
      }

      if (!mDropAssetRef.isNull())
         mDropAssetRef.assetPtr->load();

      if (!mSplashAssetRef.isNull())
         mSplashAssetRef.assetPtr->load();
   }

   return true;
}

void PrecipitationData::packData(BitStream* stream)
{
   Parent::packData(stream);

   AssetDatabase.packDataAsset(stream, mSoundAssetRef.assetId);

   AssetDatabase.packDataAsset(stream, mDropAssetRef.assetId);

   stream->writeString(mDropShaderName);

   AssetDatabase.packDataAsset(stream, mSplashAssetRef.assetId);

   stream->writeString(mSplashShaderName);
   stream->write(mDropsPerSide);
   stream->write(mSplashesPerSide);
}

void PrecipitationData::unpackData(BitStream* stream)
{
   Parent::unpackData(stream);

   mSoundAssetRef = AssetDatabase.unpackDataAsset(stream);

   mDropAssetRef = AssetDatabase.unpackDataAsset(stream);

   mDropShaderName = stream->readSTString();

   mSplashAssetRef = AssetDatabase.unpackDataAsset(stream);

   mSplashShaderName = stream->readSTString();
   stream->read(&mDropsPerSide);
   stream->read(&mSplashesPerSide);
}

//----------------------------------------------------------
// Precipitation!
//----------------------------------------------------------
Precipitation::Precipitation()
{
   mTypeMask |= ProjectileObjectType;

   mDataBlock = NULL;

   mTexCoords = NULL;
   mSplashCoords = NULL;

   mDropShader = NULL;
   mDropHandle = NULL;

   mSplashShader = NULL;
   mSplashHandle = NULL;

   mDropHead   = NULL;
   mSplashHead = NULL;
   mNumDrops   = 1024;
   mPercentage = 1.0;

   mMinSpeed   = 1.5;
   mMaxSpeed   = 2.0;

   mFollowCam = true;

   mLastRenderFrame = 0;

   mDropHitMask = 0;

   mDropSize          = 0.5;
   mSplashSize        = 0.5;
   mUseTrueBillboards = false;
   mSplashMS          = 250;

   mAnimateSplashes  = true;
   mDropAnimateMS    = 0;

   mUseLighting = false;
   mGlowIntensity = LinearColorF( 0,0,0,0 );

   mReflect = false;

   mUseWind = false;

   mBoxWidth   = 200;
   mBoxHeight  = 100;
   mFadeDistance = 0;
   mFadeDistanceEnd = 0;

   mMinMass    = 0.75f;
   mMaxMass    = 0.85f;

   mMaxTurbulence = 0.1f;
   mTurbulenceSpeed = 0.2f;
   mUseTurbulence = false;

   mRotateWithCamVel = true;

   mDoCollision = true;
   mDropHitPlayers = false;
   mDropHitVehicles = false;

   mStormData.valid = false;
   mStormData.startPct = 0;
   mStormData.endPct = 0;
   mStormData.startTime = 0;
   mStormData.totalTime = 0;

   mTurbulenceData.valid = false;
   mTurbulenceData.startTime = 0;
   mTurbulenceData.totalTime = 0;
   mTurbulenceData.startMax = 0;
   mTurbulenceData.startSpeed = 0;
   mTurbulenceData.endMax = 0;
   mTurbulenceData.endSpeed = 0;

   mAmbientSound = NULL;

   mDropShaderModelViewSC = NULL;
   mDropShaderFadeStartEndSC = NULL;
   mDropShaderCameraPosSC = NULL;
   mDropShaderAmbientSC = NULL;

   mSplashShaderModelViewSC = NULL;
   mSplashShaderFadeStartEndSC = NULL;
   mSplashShaderCameraPosSC = NULL;
   mSplashShaderAmbientSC = NULL;

   mMaxVBDrops = 5000;

   mGpuDrops = false;
   mGpuDensity = 1.0f;
   mGpuSnow = 0.0f;
   mGpuViewProjSC = NULL;
   mGpuEyePosSC = NULL;
   mGpuTimeSC = NULL;
   mGpuWindSC = NULL;
   mGpuLayerSC = NULL;
   mGpuSnowSC = NULL;
   mGpuSkyColorSC = NULL;
   mGpuAmbientSC = NULL;
   mGpuStreakSC = NULL;
   mGpuRoofGridSC = NULL;
   mGpuRoofsSC = NULL;
   mRoofCorner.set( 0.0f, 0.0f );
   mRoofKey.set( 0, 0 );
   mRoofBand = 0;
   mRoofTime = 0;
   mRoofSet = false;
   for ( U32 i = 0; i < RoofCells * RoofCells; i++ )
      mRoofs[i] = -1e9f;
}

Precipitation::~Precipitation()
{
   SAFE_DELETE_ARRAY(mTexCoords);
   SAFE_DELETE_ARRAY(mSplashCoords);
}

void Precipitation::inspectPostApply()
{
   if (mFollowCam)
   {
      setGlobalBounds();
   }
   else
   {
      mObjBox.minExtents = -Point3F(mBoxWidth/2, mBoxWidth/2, mBoxHeight/2);
      mObjBox.maxExtents = Point3F(mBoxWidth/2, mBoxWidth/2, mBoxHeight/2);
   }

   resetWorldBox();
   setMaskBits(DataMask);
}

void Precipitation::setTransform(const MatrixF & mat)
{
   Parent::setTransform(mat);

   setMaskBits(TransformMask);
}

//--------------------------------------------------------------------------
// Console stuff...
//--------------------------------------------------------------------------

IRangeValidator ValidNumDropsRange(1, 100000);

void Precipitation::initPersistFields()
{
   docsURL;
   addGroup("Precipitation");

      addFieldV( "numDrops", TypeRangedS32, Offset(mNumDrops, Precipitation), &ValidNumDropsRange,
         "@brief Maximum number of drops allowed to exist in the precipitation "
         "box at any one time.\n\n"
         "The actual number of drops in the effect depends on the current "
         "percentage, which can change over time using modifyStorm()." );

      addFieldV( "boxWidth", TypeRangedF32, Offset(mBoxWidth, Precipitation), &CommonValidators::PositiveFloat,
         "Width and depth (horizontal dimensions) of the precipitation box." );

      addFieldV( "boxHeight", TypeRangedF32, Offset(mBoxHeight, Precipitation), &CommonValidators::PositiveFloat,
         "Height (vertical dimension) of the precipitation box." );

   endGroup("Precipitation");

   addGroup("Rendering");

      addFieldV( "dropSize", TypeRangedF32, Offset(mDropSize, Precipitation), &CommonValidators::PositiveFloat,
         "Size of each drop of precipitation. This will scale the texture." );

      addFieldV( "splashSize", TypeRangedF32, Offset(mSplashSize, Precipitation), &CommonValidators::PositiveFloat,
         "Size of each splash animation when a drop collides with another surface." );

      addFieldV( "splashMS", TypeRangedS32, Offset(mSplashMS, Precipitation), &CommonValidators::PositiveInt,
         "Lifetime of splashes in milliseconds." );

      addField( "animateSplashes", TypeBool, Offset(mAnimateSplashes, Precipitation),
         "Set to true to enable splash animations when drops collide with other surfaces." );

      addFieldV( "dropAnimateMS", TypeRangedS32, Offset(mDropAnimateMS, Precipitation), &CommonValidators::PositiveInt,
         "@brief Length (in milliseconds) to display each drop frame.\n\n"
         "If #dropAnimateMS <= 0, drops select a single random frame at creation "
         "that does not change throughout the drop's lifetime. If #dropAnimateMS "
         "> 0, each drop cycles through the the available frames in the drop "
         "texture at the given rate." );

      addFieldV( "fadeDist", TypeRangedF32, Offset(mFadeDistance, Precipitation), &CommonValidators::PositiveFloat,
         "The distance at which drops begin to fade out." );

      addFieldV( "fadeDistEnd", TypeRangedF32, Offset(mFadeDistanceEnd, Precipitation), &CommonValidators::PositiveFloat,
         "The distance at which drops are completely faded out." );

      addField( "useTrueBillboards", TypeBool, Offset(mUseTrueBillboards, Precipitation),
         "Set to true to make drops true (non axis-aligned) billboards." );

      addField( "useLighting", TypeBool, Offset(mUseLighting, Precipitation),
         "Set to true to enable shading of the drops and splashes by the sun color." );

      addField( "glowIntensity", TypeColorF, Offset(mGlowIntensity, Precipitation),
         "Set to 0 to disable the glow or or use it to control the intensity of each channel." );

      addField( "reflect", TypeBool, Offset(mReflect, Precipitation),
         "@brief This enables precipitation rendering during reflection passes.\n\n"
         "@note This is expensive." );

      addField( "rotateWithCamVel",  TypeBool, Offset(mRotateWithCamVel, Precipitation),
         "Set to true to include the camera velocity when calculating drop "
         "rotation speed." );

   endGroup("Rendering");

   addGroup("Collision");

      addField( "doCollision", TypeBool, Offset(mDoCollision, Precipitation),
         "@brief Allow drops to collide with world objects.\n\n"
         "If #animateSplashes is true, drops that collide with another object "
         "will produce a simple splash animation.\n"
         "@note This can be expensive as each drop will perform a raycast when "
         "it is created to determine where it will hit." );

      addField( "hitPlayers", TypeBool, Offset(mDropHitPlayers, Precipitation),
         "Allow drops to collide with Player objects; only valid if #doCollision is true." );

      addField( "hitVehicles", TypeBool, Offset(mDropHitVehicles, Precipitation),
         "Allow drops to collide with Vehicle objects; only valid if #doCollision is true." );

   endGroup("Collision");

   addGroup("Movement");

      addField( "followCam", TypeBool, Offset(mFollowCam, Precipitation),
         "@brief Controls whether the Precipitation system follows the camera "
         "or remains where it is first placed in the scene.\n\n"
         "Set to true to make it seem like it is raining everywhere in the "
         "level (ie. the Player will always be in the rain). Set to false "
         "to have a single area affected by rain (ie. the Player can move in "
         "and out of the rainy area)." );

      addField( "useWind", TypeBool, Offset(mUseWind, Precipitation),
         "Controls whether drops are affected by wind.\n"
         "@see ForestWindEmitter" );

      addFieldV( "minSpeed", TypeRangedF32, Offset(mMinSpeed, Precipitation), &CommonValidators::PositiveFloat,
         "@brief Minimum speed at which a drop will fall.\n\n"
         "On creation, the drop will be assigned a random speed between #minSpeed "
         "and #maxSpeed." );

      addFieldV( "maxSpeed", TypeRangedF32, Offset(mMaxSpeed, Precipitation), &CommonValidators::PositiveFloat,
         "@brief Maximum speed at which a drop will fall.\n\n"
         "On creation, the drop will be assigned a random speed between #minSpeed "
         "and #maxSpeed." );

      addFieldV( "minMass", TypeRangedF32, Offset(mMinMass, Precipitation), &CommonValidators::PositiveFloat,
         "@brief Minimum mass of a drop.\n\n"
         "Drop mass determines how strongly the drop is affected by wind and "
         "turbulence. On creation, the drop will be assigned a random speed "
         "between #minMass and #minMass." );

      addFieldV( "maxMass", TypeRangedF32, Offset(mMaxMass, Precipitation), &CommonValidators::PositiveFloat,
         "@brief Maximum mass of a drop.\n\n"
         "Drop mass determines how strongly the drop is affected by wind and "
         "turbulence. On creation, the drop will be assigned a random speed "
         "between #minMass and #minMass." );

   endGroup("Movement");

   addGroup("Turbulence");

      addField( "useTurbulence", TypeBool, Offset(mUseTurbulence, Precipitation),
         "Check to enable turbulence. This causes precipitation drops to spiral "
         "while falling." );

      addFieldV( "maxTurbulence", TypeRangedF32, Offset(mMaxTurbulence, Precipitation), &CommonValidators::PositiveFloat,
         "Radius at which precipitation drops spiral when turbulence is enabled." );

      addFieldV( "turbulenceSpeed", TypeRangedF32, Offset(mTurbulenceSpeed, Precipitation), &CommonValidators::PositiveFloat,
         "Speed at which precipitation drops spiral when turbulence is enabled." );

   endGroup("Turbulence");

   addGroup("GPU");

      addField( "gpuDrops", TypeBool, Offset(mGpuDrops, Precipitation),
         "@brief Draw the rain (or snow) on the GPU: streaks in three boxes round "
         "the camera (26, 90 and 300 m), out to about 150 m, slanted by the wind (#useWind), no CPU drops.\n\n"
         "No splashes and no collision in this mode, and the datablock's drop texture and shaders aren't used. "
         "With a WeatherState in the level, how hard it falls and whether it's snow follow its weather." );

      addFieldV( "gpuDensity", TypeRangedF32, Offset(mGpuDensity, Precipitation), &CommonValidators::PositiveFloat,
         "Scales how many streaks #gpuDrops draws: at 1, 14000 near, 5000 mid and 5000 far at the heaviest." );

      addFieldV( "gpuSnow", TypeRangedF32, Offset(mGpuSnow, Precipitation), &CommonValidators::NormalizedFloat,
         "0 rain .. 1 snow (slow, drifting flakes) for #gpuDrops, when the level has no WeatherState." );

   endGroup("GPU");

   Parent::initPersistFields();
}

//-----------------------------------
// Console methods...
DefineEngineMethod(Precipitation, setPercentage, void, (F32 percentage), (1.0f),
   "Sets the maximum number of drops in the effect, as a percentage of #numDrops.\n"
   "The change occurs instantly (use modifyStorm() to change the number of drops "
   "over a period of time.\n"
   "@param percentage New maximum number of drops value (as a percentage of "
   "#numDrops). Valid range is 0-1.\n"
   "@tsexample\n"
   "%percentage = 0.5;  // The percentage, from 0 to 1, of the maximum drops to display\n"
   "%precipitation.setPercentage( %percentage );\n"
   "@endtsexample\n"
   "@see modifyStorm\n" )
{
   object->setPercentage(percentage);
}

DefineEngineMethod(Precipitation, modifyStorm, void, (F32 percentage, F32 seconds), (1.0f, 5.0f),
   "Smoothly change the maximum number of drops in the effect (from current "
   "value to #numDrops * @a percentage).\n"
   "This method can be used to simulate a storm building or fading in intensity "
   "as the number of drops in the Precipitation box changes.\n"
   "@param percentage New maximum number of drops value (as a percentage of "
   "#numDrops). Valid range is 0-1.\n"
   "@param seconds Length of time (in seconds) over which to increase the drops "
   "percentage value. Set to 0 to change instantly.\n"
   "@tsexample\n"
   "%percentage = 0.5;  // The percentage, from 0 to 1, of the maximum drops to display\n"
   "%seconds = 5.0;     // The length of time over which to make the change.\n"
   "%precipitation.modifyStorm( %percentage, %seconds );\n"
   "@endtsexample\n" )
{
   object->modifyStorm(percentage, S32(seconds * 1000.0f));
}

DefineEngineMethod(Precipitation, setTurbulence, void, (F32 max, F32 speed, F32 seconds), (1.0f, 5.0f, 5.0f),
   "Smoothly change the turbulence parameters over a period of time.\n"
   "@param max New #maxTurbulence value. Set to 0 to disable turbulence.\n"
   "@param speed New #turbulenceSpeed value.\n"
   "@param seconds Length of time (in seconds) over which to interpolate the "
   "turbulence settings. Set to 0 to change instantly.\n"
   "@tsexample\n"
   "%turbulence = 0.5;     // Set the new turbulence value. Set to 0 to disable turbulence.\n"
   "%speed = 5.0;          // The new speed of the turbulance effect.\n"
   "%seconds = 5.0;        // The length of time over which to make the change.\n"
   "%precipitation.setTurbulence( %turbulence, %speed, %seconds );\n"
   "@endtsexample\n" )
{
   object->setTurbulence( max, speed, S32(seconds * 1000.0f));
}

//--------------------------------------------------------------------------
// Backend
//--------------------------------------------------------------------------
bool Precipitation::onAdd()
{
   if(!Parent::onAdd())
      return false;

   if (mFollowCam)
   {
      setGlobalBounds();
   }
   else
   {
      mObjBox.minExtents = -Point3F(mBoxWidth/2, mBoxWidth/2, mBoxHeight/2);
      mObjBox.maxExtents = Point3F(mBoxWidth/2, mBoxWidth/2, mBoxHeight/2);
   }
   resetWorldBox();

   if (isClientObject())
   {
      fillDropList();
      initRenderObjects();
      initMaterials();
   }

   addToScene();

   return true;
}

void Precipitation::onRemove()
{
   removeFromScene();
   Parent::onRemove();

   SFX_DELETE( mAmbientSound );

   if (isClientObject())
      killDropList();
}

bool Precipitation::onNewDataBlock( GameBaseData *dptr, bool reload )
{
   mDataBlock = dynamic_cast<PrecipitationData*>( dptr );
   if ( !mDataBlock || !Parent::onNewDataBlock( dptr, reload ) )
      return false;

   if (isClientObject())
   {
      SFX_DELETE( mAmbientSound );

      if ( mDataBlock->mSoundAssetRef.notNull() && mDataBlock->mSoundAssetRef.assetPtr->getSFXTrack())
      {
         mAmbientSound = SFX->createSource(mDataBlock->mSoundAssetRef.assetPtr->getSFXTrack(), &getTransform() );
         if ( mAmbientSound )
            mAmbientSound->play();
      }

      initRenderObjects();
      initMaterials();
   }

   scriptOnNewDataBlock(reload);
   return true;
}

void Precipitation::initMaterials()
{
   AssertFatal(isClientObject(), "Precipitation is setting materials on the server - BAD!");

   if(!mDataBlock)
      return;

   PrecipitationData *pd = (PrecipitationData*)mDataBlock;

   mDropHandle = NULL;
   mSplashHandle = NULL;
   mDropShader = NULL;
   mSplashShader = NULL;

   if(pd->getDropAsset().isNull())
      Con::warnf("Precipitation::initMaterials - failed to locate texture '%s'!", pd->getDropAsset().getAssetId());
   else
      mDropHandle = pd->getDrop();

   if ( dStrlen(pd->mDropShaderName) > 0 )
   {
      ShaderData *shaderData;
      if ( Sim::findObject( pd->mDropShaderName, shaderData ) )
         mDropShader = shaderData->getShader();

      if( !mDropShader )
         Con::warnf( "Precipitation::initMaterials - could not find shader '%s'!", pd->mDropShaderName );
      else
      {
         mDropShaderConsts = mDropShader->allocConstBuffer();
         mDropShaderModelViewSC = mDropShader->getShaderConstHandle("$modelView");
         mDropShaderFadeStartEndSC = mDropShader->getShaderConstHandle("$fadeStartEnd");
         mDropShaderCameraPosSC = mDropShader->getShaderConstHandle("$cameraPos");
         mDropShaderAmbientSC = mDropShader->getShaderConstHandle("$ambient");
      }
   }

   if (pd->getSplashAsset().isNull())
      Con::warnf("Precipitation::initMaterials - failed to locate texture '%s'!", pd->getSplashAsset().getAssetId());
   else
      mSplashHandle = pd->getSplash();

   if ( dStrlen(pd->mSplashShaderName) > 0 )
   {
      ShaderData *shaderData;
      if ( Sim::findObject( pd->mSplashShaderName, shaderData ) )
         mSplashShader = shaderData->getShader();

      if( !mSplashShader )
         Con::warnf( "Precipitation::initMaterials - could not find shader '%s'!", pd->mSplashShaderName );
      else
      {
         mSplashShaderConsts = mSplashShader->allocConstBuffer();
         mSplashShaderModelViewSC = mSplashShader->getShaderConstHandle("$modelView");
         mSplashShaderFadeStartEndSC = mSplashShader->getShaderConstHandle("$fadeStartEnd");
         mSplashShaderCameraPosSC = mSplashShader->getShaderConstHandle("$cameraPos");
         mSplashShaderAmbientSC = mSplashShader->getShaderConstHandle("$ambient");
      }
   }
}

U32 Precipitation::packUpdate(NetConnection* con, U32 mask, BitStream* stream)
{
   Parent::packUpdate(con, mask, stream);

   if (stream->writeFlag( !mFollowCam && mask & TransformMask))
      stream->writeAffineTransform(mObjToWorld);

   if (stream->writeFlag(mask & DataMask))
   {
      stream->write(mDropSize);
      stream->write(mSplashSize);
      stream->write(mSplashMS);
      stream->write(mDropAnimateMS);
      stream->write(mNumDrops);
      stream->write(mMinSpeed);
      stream->write(mMaxSpeed);
      stream->write(mBoxWidth);
      stream->write(mBoxHeight);
      stream->write(mMinMass);
      stream->write(mMaxMass);
      stream->write(mMaxTurbulence);
      stream->write(mTurbulenceSpeed);
      stream->write(mFadeDistance);
      stream->write(mFadeDistanceEnd);
      stream->write(mGlowIntensity.red);
      stream->write(mGlowIntensity.green);
      stream->write(mGlowIntensity.blue);
      stream->write(mGlowIntensity.alpha);
      stream->writeFlag(mReflect);
      stream->writeFlag(mRotateWithCamVel);
      stream->writeFlag(mDoCollision);
      stream->writeFlag(mDropHitPlayers);
      stream->writeFlag(mDropHitVehicles);
      stream->writeFlag(mUseTrueBillboards);
      stream->writeFlag(mUseTurbulence);
      stream->writeFlag(mUseLighting);
      stream->writeFlag(mUseWind);
      stream->writeFlag(mFollowCam);
      stream->writeFlag(mAnimateSplashes);
      stream->writeFlag(mGpuDrops);
      stream->write(mGpuDensity);
      stream->write(mGpuSnow);
   }

   if (stream->writeFlag(!(mask & DataMask) && (mask & TurbulenceMask)))
   {
      stream->write(mTurbulenceData.endMax);
      stream->write(mTurbulenceData.endSpeed);
      stream->write(mTurbulenceData.totalTime);
   }

   if (stream->writeFlag(mask & PercentageMask))
   {
      stream->write(mPercentage);
   }

   if (stream->writeFlag(!(mask & ~(DataMask | PercentageMask | StormMask)) && (mask & StormMask)))
   {
      stream->write(mStormData.endPct);
      stream->write(mStormData.totalTime);
   }

   return 0;
}

void Precipitation::unpackUpdate(NetConnection* con, BitStream* stream)
{
   Parent::unpackUpdate(con, stream);

   if (stream->readFlag())
   {
      MatrixF mat;
      stream->readAffineTransform(&mat);
      Parent::setTransform(mat);
   }

   U32 oldDrops = U32(mNumDrops * mPercentage);
   if (stream->readFlag())
   {
      stream->read(&mDropSize);
      stream->read(&mSplashSize);
      stream->read(&mSplashMS);
      stream->read(&mDropAnimateMS);
      stream->read(&mNumDrops);
      stream->read(&mMinSpeed);
      stream->read(&mMaxSpeed);
      stream->read(&mBoxWidth);
      stream->read(&mBoxHeight);
      stream->read(&mMinMass);
      stream->read(&mMaxMass);
      stream->read(&mMaxTurbulence);
      stream->read(&mTurbulenceSpeed);
      stream->read(&mFadeDistance);
      stream->read(&mFadeDistanceEnd);
      stream->read(&mGlowIntensity.red);
      stream->read(&mGlowIntensity.green);
      stream->read(&mGlowIntensity.blue);
      stream->read(&mGlowIntensity.alpha);
      mReflect = stream->readFlag();
      mRotateWithCamVel = stream->readFlag();
      mDoCollision = stream->readFlag();
      mDropHitPlayers = stream->readFlag();
      mDropHitVehicles = stream->readFlag();
      mUseTrueBillboards = stream->readFlag();
      mUseTurbulence = stream->readFlag();
      mUseLighting = stream->readFlag();
      mUseWind = stream->readFlag();
      mFollowCam = stream->readFlag();
      mAnimateSplashes = stream->readFlag();
      const bool wasGpu = mGpuDrops;
      mGpuDrops = stream->readFlag();
      stream->read(&mGpuDensity);
      stream->read(&mGpuSnow);
      if (wasGpu != mGpuDrops)
         fillDropList();
      mDropHitMask = dropHitMask | 
         ( mDropHitPlayers ? PlayerObjectType : 0 ) | 
         ( mDropHitVehicles ? VehicleObjectType : 0 );

      mTurbulenceData.valid = false;
   }

   if (stream->readFlag())
   {
      F32 max, speed;
      U32 ms;
      stream->read(&max);
      stream->read(&speed);
      stream->read(&ms);
      setTurbulence( max, speed, ms );
   }

   if (stream->readFlag())
   {
      F32 pct;
      stream->read(&pct);
      setPercentage(pct);
   }

   if (stream->readFlag())
   {
      F32 pct;
      U32 time;
      stream->read(&pct);
      stream->read(&time);
      modifyStorm(pct, time);
   }

   AssertFatal(isClientObject(), "Precipitation::unpackUpdate() should only be called on the client!");

   U32 newDrops = U32(mNumDrops * mPercentage);
   if (oldDrops != newDrops)
   {
      fillDropList();
      initRenderObjects();
   }

   if (mFollowCam)
   {
      setGlobalBounds();
   }
   else
   {
      mObjBox.minExtents = -Point3F(mBoxWidth/2, mBoxWidth/2, mBoxHeight/2);
      mObjBox.maxExtents = Point3F(mBoxWidth/2, mBoxWidth/2, mBoxHeight/2);
   }

   resetWorldBox();
}

//--------------------------------------------------------------------------
// Support functions
//--------------------------------------------------------------------------
VectorF Precipitation::getWindVelocity()
{
   // The WindManager happens to set global-wind velocity here, it is not just for particles.
   return mUseWind ? ParticleEmitter::mWindVelocity : Point3F::Zero;
}

void Precipitation::fillDropList()
{
   AssertFatal(isClientObject(), "Precipitation is doing stuff on the server - BAD!");

   F32 density = Con::getFloatVariable("$pref::precipitationDensity", 1.0f);
   U32 newDropCount = mGpuDrops ? 0 : (U32)(mNumDrops * mPercentage * density);   // (gpuDrops: none on the CPU)
   U32 dropCount = 0;

   if (newDropCount == 0)
      killDropList();

   if (mDropHead)
   {
      Raindrop* curr = mDropHead;
      while (curr)
      {
         dropCount++;
         curr = curr->next;
         if (dropCount == newDropCount && curr)
         {
            //delete the remaining drops
            Raindrop* next = curr->next;
            curr->next = NULL;
            while (next)
            {
               Raindrop* last = next;
               next = next->next;
               last->next = NULL;
               destroySplash(last);
               delete last;
            }
            break;
         }
      }
   }

   if (dropCount < newDropCount)
   {
      //move to the end
      Raindrop* curr = mDropHead;
      if (curr)
      {
         while (curr->next)
            curr = curr->next;
      }
      else
      {
         mDropHead = curr = new Raindrop;
         spawnNewDrop(curr);
         dropCount++;
      }

      //and add onto it
      while (dropCount < newDropCount)
      {
         curr->next = new Raindrop;
         curr = curr->next;
         spawnNewDrop(curr);
         dropCount++;
      }
   }
}

void Precipitation::initRenderObjects()
{
   AssertFatal(isClientObject(), "Precipitation is doing stuff on the server - BAD!");

   SAFE_DELETE_ARRAY(mTexCoords);
   SAFE_DELETE_ARRAY(mSplashCoords);

   if (!mDataBlock)
      return;

   mTexCoords = new Point2F[4*mDataBlock->mDropsPerSide*mDataBlock->mDropsPerSide];

   // Setup the texcoords for the drop texture.
   // The order of the coords when animating is...
   //
   //   +---+---+---+
   //   | 1 | 2 | 3 |
   //   |---|---|---+
   //   | 4 | 5 | 6 |
   //   +---+---+---+
   //   | 7 | etc...
   //   +---+
   //
   U32 count = 0;
   for (U32 v = 0; v < mDataBlock->mDropsPerSide; v++)
   {
      F32 y1 = (F32) v / mDataBlock->mDropsPerSide;
      F32 y2 = (F32)(v+1) / mDataBlock->mDropsPerSide;
      for (U32 u = 0; u < mDataBlock->mDropsPerSide; u++)
      {
         F32 x1 = (F32) u / mDataBlock->mDropsPerSide;
         F32 x2 = (F32)(u+1) / mDataBlock->mDropsPerSide;

         mTexCoords[4*count+0].x = x1;
         mTexCoords[4*count+0].y = y1;

         mTexCoords[4*count+1].x = x2;
         mTexCoords[4*count+1].y = y1;

         mTexCoords[4*count+2].x = x2;
         mTexCoords[4*count+2].y = y2;

         mTexCoords[4*count+3].x = x1;
         mTexCoords[4*count+3].y = y2;
         count++;
      }
   }

   count = 0;
   mSplashCoords = new Point2F[4*mDataBlock->mSplashesPerSide*mDataBlock->mSplashesPerSide];
   for (U32 v = 0; v < mDataBlock->mSplashesPerSide; v++)
   {
      F32 y1 = (F32) v / mDataBlock->mSplashesPerSide;
      F32 y2 = (F32)(v+1) / mDataBlock->mSplashesPerSide;
      for (U32 u = 0; u < mDataBlock->mSplashesPerSide; u++)
      {
         F32 x1 = (F32) u / mDataBlock->mSplashesPerSide;
         F32 x2 = (F32)(u+1) / mDataBlock->mSplashesPerSide;

         mSplashCoords[4*count+0].x = x1;
         mSplashCoords[4*count+0].y = y1;

         mSplashCoords[4*count+1].x = x2;
         mSplashCoords[4*count+1].y = y1;

         mSplashCoords[4*count+2].x = x2;
         mSplashCoords[4*count+2].y = y2;

         mSplashCoords[4*count+3].x = x1;
         mSplashCoords[4*count+3].y = y2;
         count++;
      }
   }

   // Cap the number of precipitation drops so that we don't blow out the max verts
   mMaxVBDrops = getMin( (U32)mNumDrops, ( GFX->getMaxDynamicVerts() / 4 ) - 1 );

   // If we have no drops then skip allocating anything!
   if ( mMaxVBDrops == 0 )
      return;

   // Create a volitile vertex buffer which
   // we'll lock and fill every frame.
   mRainVB.set(GFX, mMaxVBDrops * 4, GFXBufferTypeDynamic);

   // Init the index buffer for rendering the
   // entire or a partially filled vb.
   mRainIB.set(GFX, mMaxVBDrops * 6, 0, GFXBufferTypeStatic);
   U16 *idxBuff;
   mRainIB.lock(&idxBuff, NULL, 0, 0);
   for( U32 i=0; i < mMaxVBDrops; i++ )
   {
      //
      // The vertex pattern in the VB for each 
      // particle is as follows...
      //
      //     0----1
      //     |\   |
      //     | \  |
      //     |  \ |
      //     |   \|
      //     3----2
      //
      // We setup the index order below to ensure
      // sequential, cache friendly, access.
      //
      U32 offset = i * 4;
      idxBuff[i*6+0] = 0 + offset;
      idxBuff[i*6+1] = 1 + offset;
      idxBuff[i*6+2] = 2 + offset;
      idxBuff[i*6+3] = 2 + offset;
      idxBuff[i*6+4] = 3 + offset;
      idxBuff[i*6+5] = 0 + offset;
   }
   mRainIB.unlock();
}

void Precipitation::killDropList()
{
   AssertFatal(isClientObject(), "Precipitation is doing stuff on the server - BAD!");

   Raindrop* curr = mDropHead;
   while (curr)
   {
      Raindrop* next = curr->next;
      delete curr;
      curr = next;
   }
   mDropHead = NULL;
   mSplashHead = NULL;
}

void Precipitation::spawnDrop(Raindrop *drop)
{
   PROFILE_START(PrecipSpawnDrop);
   AssertFatal(isClientObject(), "Precipitation is doing stuff on the server - BAD!");

   drop->velocity = Platform::getRandom() * (mMaxSpeed - mMinSpeed) + mMinSpeed;

   drop->position.x = Platform::getRandom() * mBoxWidth;
   drop->position.y = Platform::getRandom() * mBoxWidth;

   // The start time should be randomized so that 
   // all the drops are not animating at the same time.
   drop->animStartTime = (SimTime)(Platform::getVirtualMilliseconds() * Platform::getRandom());

   if (mDropAnimateMS <= 0 && mDataBlock)
      drop->texCoordIndex = (U32)(Platform::getRandom() * ((F32)mDataBlock->mDropsPerSide*mDataBlock->mDropsPerSide - 0.5));

   drop->valid = true;
   drop->time = Platform::getRandom() * M_2PI;
   drop->mass = Platform::getRandom() * (mMaxMass - mMinMass) + mMinMass;
   PROFILE_END();
}

void Precipitation::spawnNewDrop(Raindrop *drop)
{
   AssertFatal(isClientObject(), "Precipitation is doing stuff on the server - BAD!");

   spawnDrop(drop);
   drop->position.z = Platform::getRandom() * mBoxHeight - (mBoxHeight / 2);
}

void Precipitation::wrapDrop(Raindrop *drop, const Box3F &box, const U32 currTime, const VectorF &windVel)
{
   //could probably be slightly optimized to get rid of the while loops
   if (drop->position.z < box.minExtents.z)
   {
      spawnDrop(drop);
      drop->position.x += box.minExtents.x;
      drop->position.y += box.minExtents.y;
      while (drop->position.z < box.minExtents.z)
         drop->position.z += mBoxHeight;
      findDropCutoff(drop, box, windVel);
   }
   else if (drop->position.z > box.maxExtents.z)
   {
      while (drop->position.z > box.maxExtents.z)
         drop->position.z -= mBoxHeight;
      findDropCutoff(drop, box, windVel);
   }
   else if (drop->position.x < box.minExtents.x)
   {
      while (drop->position.x < box.minExtents.x)
         drop->position.x += mBoxWidth;
      findDropCutoff(drop, box, windVel);
   }
   else if (drop->position.x > box.maxExtents.x)
   {
      while (drop->position.x > box.maxExtents.x)
         drop->position.x -= mBoxWidth;
      findDropCutoff(drop, box, windVel);
   }
   else if (drop->position.y < box.minExtents.y)
   {
      while (drop->position.y < box.minExtents.y)
         drop->position.y += mBoxWidth;
      findDropCutoff(drop, box, windVel);
   }
   else if (drop->position.y > box.maxExtents.y)
   {
      while (drop->position.y > box.maxExtents.y)
         drop->position.y -= mBoxWidth;
      findDropCutoff(drop, box, windVel);
   }
}

void Precipitation::findDropCutoff(Raindrop *drop, const Box3F &box, const VectorF &windVel)
{
   PROFILE_START(PrecipFindDropCutoff);
   AssertFatal(isClientObject(), "Precipitation is doing stuff on the server - BAD!");

   if (mDoCollision)
   {
      VectorF velocity = windVel / drop->mass - VectorF(0, 0, drop->velocity);
      velocity.normalize();

      Point3F end   = drop->position + 100 * velocity;
      Point3F start = drop->position - (mFollowCam ? 500.0f : 0.0f) * velocity;

      if (!mFollowCam)
      {
         mObjToWorld.mulP(start);
         mObjToWorld.mulP(end);
      }

      // Look for a collision... make sure we don't 
      // collide with backfaces.
      RayInfo rInfo;
      if (getContainer()->castRay(start, end, mDropHitMask, &rInfo))
      {
         // TODO: Add check to filter out hits on backfaces.

         if (!mFollowCam)
            mWorldToObj.mulP(rInfo.point);

         drop->hitPos = rInfo.point;
         drop->hitType = rInfo.object->getTypeMask();
      }
      else
         drop->hitPos = Point3F(0,0,-1000);

      drop->valid = drop->position.z > drop->hitPos.z;
   }
   else
   {
      drop->hitPos = Point3F(0,0,-1000);
      drop->valid = true;
   }
   PROFILE_END();
}

void Precipitation::createSplash(Raindrop *drop)
{
   if (!mDataBlock)
      return;

   PROFILE_START(PrecipCreateSplash);
   if (drop != mSplashHead && !(drop->nextSplashDrop || drop->prevSplashDrop))
   {
      if (!mSplashHead)
      {
         mSplashHead = drop;
         drop->prevSplashDrop = NULL;
         drop->nextSplashDrop = NULL;
      }
      else
      {
         mSplashHead->prevSplashDrop = drop;
         drop->nextSplashDrop = mSplashHead;
         drop->prevSplashDrop = NULL;
         mSplashHead = drop;
      }
   }

   drop->animStartTime = Platform::getVirtualMilliseconds();

   if (!mAnimateSplashes)
      drop->texCoordIndex = (U32)(Platform::getRandom() * ((F32)mDataBlock->mSplashesPerSide*mDataBlock->mSplashesPerSide - 0.5));

   PROFILE_END();
}

void Precipitation::destroySplash(Raindrop *drop)
{
   PROFILE_START(PrecipDestroySplash);
   if (drop == mSplashHead)
   {
      mSplashHead = mSplashHead->nextSplashDrop;
   }

   if (drop->nextSplashDrop)
      drop->nextSplashDrop->prevSplashDrop = drop->prevSplashDrop;
   if (drop->prevSplashDrop)
      drop->prevSplashDrop->nextSplashDrop = drop->nextSplashDrop;

   drop->nextSplashDrop = NULL;
   drop->prevSplashDrop = NULL;

   PROFILE_END();
}

//--------------------------------------------------------------------------
// Processing
//--------------------------------------------------------------------------
void Precipitation::setPercentage(F32 pct)
{
   mPercentage = mClampF(pct, 0, 1);
   mStormData.valid = false;

   if (isServerObject()) 
   {
      setMaskBits(PercentageMask);
   }
}

void Precipitation::modifyStorm(F32 pct, U32 ms)
{
   if ( ms == 0 ) 
   {
      setPercentage( pct );
      return;
   }

   pct = mClampF(pct, 0, 1);
   mStormData.endPct = pct;
   mStormData.totalTime = ms;

   if (isServerObject())
   {
      setMaskBits(StormMask);
      return;
   }

   mStormData.startTime = Platform::getVirtualMilliseconds();
   mStormData.startPct = mPercentage;
   mStormData.valid = true;
}

void Precipitation::setTurbulence(F32 max, F32 speed, U32 ms)
{
   if ( ms == 0 && !isServerObject() ) 
   {
      mUseTurbulence = max > 0;
      mMaxTurbulence = max;
      mTurbulenceSpeed = speed;
      return;
   }

   mTurbulenceData.endMax = max;
   mTurbulenceData.endSpeed = speed;
   mTurbulenceData.totalTime = ms;

   if (isServerObject())
   {
      setMaskBits(TurbulenceMask);
      return;
   }

   mTurbulenceData.startTime = Platform::getVirtualMilliseconds();
   mTurbulenceData.startMax = mMaxTurbulence;
   mTurbulenceData.startSpeed = mTurbulenceSpeed;
   mTurbulenceData.valid = true;
}

void Precipitation::interpolateTick(F32 delta)
{
   AssertFatal(isClientObject(), "Precipitation is doing stuff on the server - BAD!");

   // If we're not being seen then the simulation
   // is paused and we don't need any interpolation.
   if (mLastRenderFrame != ShapeBase::sLastRenderFrame)
      return;

   PROFILE_START(PrecipInterpolate);

   const F32 dt = 1-delta;
   const VectorF windVel = dt * getWindVelocity();
   const F32 turbSpeed = dt * mTurbulenceSpeed;

   Raindrop* curr = mDropHead;
   VectorF turbulence;
   F32 renderTime;

   while (curr)
   {
      if (!curr->valid || !curr->toRender)
      {
         curr = curr->next;
         continue;
      }

      if (mUseTurbulence)
      {
         renderTime = curr->time + turbSpeed;
         turbulence.x = windVel.x + ( mSin(renderTime) * mMaxTurbulence );
         turbulence.y = windVel.y + ( mCos(renderTime) * mMaxTurbulence );
         turbulence.z = windVel.z;
         curr->renderPosition = curr->position + turbulence / curr->mass;
      }
      else
         curr->renderPosition = curr->position + windVel / curr->mass;

      curr->renderPosition.z -= dt * curr->velocity;

      curr = curr->next;
   }
   PROFILE_END();
}

void Precipitation::processTick(const Move *)
{
   //nothing to do on the server
   if (isServerObject() || mDataBlock == NULL || isHidden())
      return;

   // With a WeatherState the datablock's sound follows its rain (none when clear, none for snow)
   if ( mAmbientSound )
      if ( WeatherState *ws = WeatherState::getClient() )
         mAmbientSound->setVolume( ws->getRainAmount() );

   const U32 currTime = Platform::getVirtualMilliseconds();

   // Update the storm if necessary
   if (mStormData.valid)
   {
      F32 t = (currTime - mStormData.startTime) / (F32)mStormData.totalTime;
      if (t >= 1)
      {
         mPercentage = mStormData.endPct;
         mStormData.valid = false;
      }
      else
         mPercentage = mStormData.startPct * (1-t) + mStormData.endPct * t;

      fillDropList();
   }

   // Do we need to update the turbulence?
   if ( mTurbulenceData.valid )
   {
      F32 t = (currTime - mTurbulenceData.startTime) / (F32)mTurbulenceData.totalTime;
      if (t >= 1)
      {
         mMaxTurbulence = mTurbulenceData.endMax;
         mTurbulenceSpeed = mTurbulenceData.endSpeed;
         mTurbulenceData.valid = false;
      }
      else
      {
         mMaxTurbulence = mTurbulenceData.startMax * (1-t) + mTurbulenceData.endMax * t;
         mTurbulenceSpeed = mTurbulenceData.startSpeed * (1-t) + mTurbulenceData.endSpeed * t;
      }

      mUseTurbulence = mMaxTurbulence > 0;
   }

   // If we're not being seen then pause the 
   // simulation.  Precip is generally noisy 
   // enough that no one should notice.
   if (mLastRenderFrame != ShapeBase::sLastRenderFrame)
      return;

   //we need to update positions and do some collision here
   GameConnection* conn = GameConnection::getConnectionToServer();
   if (!conn)
      return; //need connection to server

   ShapeBase* camObj = dynamic_cast<ShapeBase*>(conn->getCameraObject());
   if (!camObj)
      return;

   PROFILE_START(PrecipProcess);

   MatrixF camMat;
   camObj->getEyeTransform(&camMat);

   const F32 camFov = camObj->getCameraFov();

   Point3F camPos, camDir;
   Box3F box;

   if (mFollowCam)
   {
      camMat.getColumn(3, &camPos);

      box = Box3F(camPos.x - mBoxWidth / 2, camPos.y - mBoxWidth / 2, camPos.z - mBoxHeight / 2,
         camPos.x + mBoxWidth / 2, camPos.y + mBoxWidth / 2, camPos.z + mBoxHeight / 2);

      camMat.getColumn(1, &camDir);
      camDir.normalize();
   }
   else
   {
      box = mObjBox;

      camMat.getColumn(3, &camPos);
      mWorldToObj.mulP(camPos);

      camMat.getColumn(1, &camDir);
      camDir.normalize();
      mWorldToObj.mulV(camDir);
   }

   const VectorF windVel = getWindVelocity();
   const F32 fovDot = camFov / 180;

   Raindrop* curr = mDropHead;

   //offset the renderbox in the direction of the camera direction
   //in order to have more of the drops actually rendered
   if (mFollowCam) 
   {
      box.minExtents.x += camDir.x * mBoxWidth / 4;
      box.maxExtents.x += camDir.x * mBoxWidth / 4;
      box.minExtents.y += camDir.y * mBoxWidth / 4;
      box.maxExtents.y += camDir.y * mBoxWidth / 4;
      box.minExtents.z += camDir.z * mBoxHeight / 4;
      box.maxExtents.z += camDir.z * mBoxHeight / 4;
   }

   VectorF lookVec;
   F32 pct;
   const S32 dropCount = mDataBlock->mDropsPerSide*mDataBlock->mDropsPerSide;
   while (curr)
   {
      // Update the position.  This happens even if this
      // is a splash so that the drop respawns when it wraps
      // around to the top again.
      if (mUseTurbulence)
         curr->time += mTurbulenceSpeed;
      curr->position += windVel / curr->mass;
      curr->position.z -= curr->velocity;

      // Wrap the drop if it reaches an edge of the box.
      wrapDrop(curr, box, currTime, windVel);

      // Did the drop pass below the hit position?
      if (curr->valid && curr->position.z < curr->hitPos.z)
      {
         // If this drop was to hit a player or vehicle double
         // check to see if the object has moved out of the way.
         // This keeps us from leaving phantom trails of splashes
         // behind a moving player/vehicle.
         if (curr->hitType & (PlayerObjectType | VehicleObjectType))
         {
            findDropCutoff(curr, box, windVel);

            if (curr->position.z > curr->hitPos.z)
               goto NO_SPLASH; // Ugly, yet simple.
         }

         // The drop is dead.
         curr->valid = false;

         // Convert the drop into a splash or let it 
         // wrap around and respawn in wrapDrop().
         if (mSplashMS > 0)
            createSplash(curr);

         // So ugly... yet simple.
NO_SPLASH:;
      }

      // We do not do cull individual drops when we're not
      // following as it is usually a tight box and all of 
      // the particles are in view.
      if (!mFollowCam)
         curr->toRender = true;
      else
      {
         lookVec = curr->position - camPos;
         curr->toRender = mDot(lookVec, camDir) > fovDot;
      }

      // Do we need to animate the drop?
      if (curr->valid && mDropAnimateMS > 0 && curr->toRender)
      {
         pct = (F32)(currTime - curr->animStartTime) / mDropAnimateMS;
         pct = mFmod(pct, 1);
         curr->texCoordIndex = (U32)(dropCount * pct);
      }

      curr = curr->next;
   }

   //update splashes
   curr = mSplashHead;
   Raindrop *next;
   const S32 splashCount = mDataBlock->mSplashesPerSide * mDataBlock->mSplashesPerSide;
   while (curr)
   {
      pct = (F32)(currTime - curr->animStartTime) / mSplashMS;
      if (pct >= 1.0f)
      {
         next = curr->nextSplashDrop;
         destroySplash(curr);
         curr = next;
         continue;
      }

      if (mAnimateSplashes)
         curr->texCoordIndex = (U32)(splashCount * pct);

      curr = curr->nextSplashDrop;
   }

   PROFILE_END_NAMED(PrecipProcess);
}

//--------------------------------------------------------------------------
// Rendering
//--------------------------------------------------------------------------
void Precipitation::prepRenderImage(SceneRenderState* state)
{
   PROFILE_SCOPE(Precipitation_prepRenderImage);

   if (mGpuDrops)
   {
      if (state->isReflectPass() && !mReflect)
         return;
      ObjectRenderInst *ri = state->getRenderPass()->allocInst<ObjectRenderInst>();
      ri->renderDelegate.bind(this, &Precipitation::renderGpu);
      ri->type = RenderPassManager::RIT_Foliage;
      state->getRenderPass()->addInst( ri );
      return;
   }

   // We we have no drops then skip rendering
   // and don't bother with the sound.
   if (mMaxVBDrops == 0)
      return;

   // We do nothing if we're not supposed to be reflected.
   if ( state->isReflectPass() && !mReflect )
      return;

   // This should be sufficient for most objects that don't manage zones, and
   // don't need to return a specialized RenderImage...
   ObjectRenderInst *ri = state->getRenderPass()->allocInst<ObjectRenderInst>();
   ri->renderDelegate.bind(this, &Precipitation::renderObject);
   ri->type = RenderPassManager::RIT_Foliage;
   state->getRenderPass()->addInst( ri );
}

void Precipitation::initGpuShader()
{
   mGpuShader = NULL;
   ShaderData *shaderData;
   if ( !Sim::findObject( "PrecipGpuShader", shaderData ) || !( mGpuShader = shaderData->getShader() ) )
   {
      Con::warnf( "Precipitation: gpuDrops needs the PrecipGpuShader ShaderData (core/rendering/scripts/gfxData/weather)" );
      return;
   }
   mGpuConsts = mGpuShader->allocConstBuffer();
   mGpuViewProjSC = mGpuShader->getShaderConstHandle( "$viewProj" );
   mGpuEyePosSC = mGpuShader->getShaderConstHandle( "$eyePos" );
   mGpuTimeSC = mGpuShader->getShaderConstHandle( "$time" );
   mGpuWindSC = mGpuShader->getShaderConstHandle( "$wind" );
   mGpuLayerSC = mGpuShader->getShaderConstHandle( "$layer" );
   mGpuSnowSC = mGpuShader->getShaderConstHandle( "$snow" );
   mGpuSkyColorSC = mGpuShader->getShaderConstHandle( "$skyColor" );
   mGpuAmbientSC = mGpuShader->getShaderConstHandle( "$ambient" );
   mGpuStreakSC = mGpuShader->getShaderConstHandle( "$streak" );
   mGpuRoofGridSC = mGpuShader->getShaderConstHandle( "$roofGrid" );
   mGpuRoofsSC = mGpuShader->getShaderConstHandle( "$roofs" );

   GFXStateBlockDesc desc;
   desc.zWriteEnable = false;
   desc.setCullMode( GFXCullNone );
   desc.setBlend( true, GFXBlendSrcAlpha, GFXBlendInvSrcAlpha );
   mGpuSB = GFX->createStateBlock( desc );
}

// RainDraw: the near box's streaks, then the same again in two bigger boxes, fewer and longer,
// each fading in where the one inside it fades out
void Precipitation::renderGpu(ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance* overrideMat)
{
   if ( overrideMat )
      return;

   F32 amount, snow;
   getGpuAmount( amount, snow );
   const U32 nearN = U32( amount * 14000.0f );
   if ( nearN < 50 )
      return;

   if ( mGpuShader.isNull() )
   {
      initGpuShader();
      if ( mGpuShader.isNull() )
         return;
   }

   // Something bound as the vertex buffer: D3D12 won't draw without one, and Vulkan builds its pipeline's
   // inputs from the vertex format. The shader reads only the vertex ID.
   const U32 most = getMax( nearN, U32( amount * 5000.0f ) ) * 6;
   if ( mGpuVB.isNull() || mGpuVB->mNumVerts < most )
   {
      mGpuVB.set( GFX, most + most / 4, GFXBufferTypeStatic );
      GFXVertexP *v = mGpuVB.lock();
      if ( !v )
         return;
      dMemset( v, 0, sizeof( GFXVertexP ) * mGpuVB->mNumVerts );
      mGpuVB.unlock();
   }

   MatrixF viewProj( GFX->getProjectionMatrix() );
   viewProj.mul( GFX->getViewMatrix() );
   viewProj.mul( GFX->getWorldMatrix() );

   // The streaks' colour: the sky at the horizon (what the fog takes), lit by the ambient
   const FogData &fog = state->getSceneManager()->getFogData();
   LinearColorF ambient = state->getAmbientLightColor();
   const LightInfo *sun = LIGHTMGR ? LIGHTMGR->getSpecialLight( LightManager::slSunLightType ) : NULL;
   if ( sun )
      ambient = sun->getAmbient();

   // The clock, wrapped every 20 minutes so the streaks' places keep their precision (they rearrange then, once)
   const F32 time = F32( Platform::getVirtualMilliseconds() % 1200000 ) / 1000.0f;

   mGpuConsts->setSafe( mGpuViewProjSC, viewProj );
   mGpuConsts->setSafe( mGpuEyePosSC, state->getCameraPosition() );
   mGpuConsts->setSafe( mGpuTimeSC, time );
   mGpuConsts->setSafe( mGpuWindSC, Point3F( getWindVelocity() ) );
   mGpuConsts->setSafe( mGpuSnowSC, snow );
   mGpuConsts->setSafe( mGpuSkyColorSC, Point3F( fog.color.red, fog.color.green, fog.color.blue ) );
   mGpuConsts->setSafe( mGpuAmbientSC, Point3F( ambient.red, ambient.green, ambient.blue ) );

   // The streaks' exposure, and the angle a pixel spans (for the narrowest and shortest they're drawn)
   const Frustum &frustum = state->getCameraFrustum();
   const F32 vpHeight = getMax( F32( state->getViewport().extent.y ), 1.0f );
   const F32 pixelAngle = mFabs( frustum.getNearTop() - frustum.getNearBottom() ) / getMax( frustum.getNearDist(), 1e-4f ) / vpHeight;
   mGpuConsts->setSafe( mGpuStreakSC, Point4F( getStreakExposure(), pixelAngle, 0.0f, 0.0f ) );
   // Under cover: the roof grid (made from the camera of the scene's own view)
   if ( state->isDiffusePass() )
      _updateRoofs( state->getCameraPosition() );
   const bool roofs = smGpuCover && mRoofSet && mGpuRoofsSC && mGpuRoofsSC->isValid();
   mGpuConsts->setSafe( mGpuRoofGridSC, Point4F( mRoofCorner.x, mRoofCorner.y, smRoofCell, roofs ? F32( RoofCells ) : 0.0f ) );
   if ( roofs )
   {
      AlignedArray<Point4F> cells( RoofCells * RoofCells / 4, sizeof( Point4F ), (U8*)mRoofs, false );
      mGpuConsts->set( mGpuRoofsSC, cells );
   }

   GFX->setShader( mGpuShader );
   GFX->setStateBlock( mGpuSB );
   GFX->setVertexBuffer( mGpuVB );
   GFX->setPrimitiveBuffer( NULL );

   // x the box (m), y and z where it fades in (m from the eye), w the first streak's number (each layer its own)
   const Point4F layers[3] = { Point4F( 26.0f, 0.8f, 2.5f, 0.0f ),
                               Point4F( 90.0f, 26.0f * 0.3f, 26.0f * 0.5f, 20000.0f ),
                               Point4F( 300.0f, 90.0f * 0.3f, 90.0f * 0.5f, 40000.0f ) };
   const U32 counts[3] = { nearN, U32( amount * 5000.0f ), U32( amount * 5000.0f ) };
   for ( U32 i = 0; i < 3; i++ )
   {
      if ( counts[i] < 1 )
         continue;
      mGpuConsts->setSafe( mGpuLayerSC, layers[i] );
      GFX->setShaderConstBuffer( mGpuConsts );
      GFX->drawPrimitive( GFXTriangleList, 0, counts[i] * 2 );
   }
}

void Precipitation::getGpuAmount(F32& amount, F32& snow) const
{
   amount = mPercentage * mGpuDensity * Con::getFloatVariable( "$pref::precipitationDensity", 1.0f );
   snow = mGpuSnow;
   if ( WeatherState *ws = WeatherState::getClient() )
   {
      amount *= ws->getPrecip();
      const F32 r = ws->getRainAmount(), sf = ws->getSnowfallAmount();
      snow = ( r + sf ) > 0.0001f ? sf / ( r + sf ) : ws->getSnow();
   }
}

F32 Precipitation::getStreakExposure()
{
   return mClampF( Con::getFloatVariable( "$pref::Precipitation::streakExposure", 0.025f ), 0.002f, 0.2f );
}

// precipGpu.hlsl's precipHash, on the CPU
static F32 precipHash( F32 k, F32 salt )
{
   Point3F p( k * 0.1031f, k * 0.1030f + salt, k * 0.0973f + salt * 0.37f );
   p.set( p.x - mFloor( p.x ), p.y - mFloor( p.y ), p.z - mFloor( p.z ) );
   const F32 d = p.x * ( p.y + 33.33f ) + p.y * ( p.z + 33.33f ) + p.z * ( p.x + 33.33f );
   p += Point3F( d, d, d );
   const F32 h = ( p.x + p.y ) * p.z;
   return h - mFloor( h );
}

static F32 precipSmoothstep( F32 a, F32 b, F32 x )
{
   const F32 t = mClampF( ( x - a ) / ( b - a ), 0.0f, 1.0f );
   return t * t * ( 3.0f - 2.0f * t );
}

// RainRT: the near box's streaks as precipGpuV.hlsl places them, the first maxDrops of them
const F32 Precipitation::smRoofCell = 1.5f;
bool Precipitation::smGpuCover = true;

void Precipitation::consoleInit()
{
   Con::addVariable( "$pref::Precipitation::cover", TypeBool, &smGpuCover,
      "gpuDrops: no rain or snow falls under cover (a roof over the spot), near the eye.\n"
      "@ingroup FX" );
}

void Precipitation::_updateRoofs( const Point3F &eye )
{
   if ( !smGpuCover )
      return;
   const Point2I key( (S32)mFloor( eye.x / smRoofCell ), (S32)mFloor( eye.y / smRoofCell ) );
   const S32 band = (S32)mFloor( eye.z );
   const U32 now = Platform::getVirtualMilliseconds();
   if ( mRoofSet && key == mRoofKey && band == mRoofBand && now - mRoofTime < 1000 )
      return;
   PROFILE_SCOPE( Precipitation_updateRoofs );
   mRoofKey = key;
   mRoofBand = band;
   mRoofTime = now;
   mRoofSet = true;
   mRoofCorner.set( ( key.x - RoofCells / 2 ) * smRoofCell, ( key.y - RoofCells / 2 ) * smRoofCell );
   // From a little under the eye: the floor under a roof one stands on, not the ground under the floor
   for ( U32 j = 0; j < RoofCells; j++ )
      for ( U32 i = 0; i < RoofCells; i++ )
      {
         const Point3F from( mRoofCorner.x + ( i + 0.5f ) * smRoofCell, mRoofCorner.y + ( j + 0.5f ) * smRoofCell, eye.z - 2.5f );
         F32 z;
         mRoofs[j * RoofCells + i] = WeatherState::isCovered( from, 60.0f, &z ) ? z : -1e9f;
      }
}

bool Precipitation::_roofHides( const Point3F &p ) const
{
   if ( !smGpuCover || !mRoofSet )
      return false;
   const S32 i = (S32)mFloor( ( p.x - mRoofCorner.x ) / smRoofCell );
   const S32 j = (S32)mFloor( ( p.y - mRoofCorner.y ) / smRoofCell );
   if ( i < 0 || j < 0 || i >= RoofCells || j >= RoofCells )
      return false;
   return p.z < mRoofs[j * RoofCells + i];
}

bool Precipitation::getRTDrops(const Point3F& eye, U32 maxDrops, F32 widthScale, Vector<Point3F>& corners,
                               Vector<F32>& opacity, F32& outSnow)
{
   corners.clear();
   opacity.clear();
   if ( !mGpuDrops || !isClientObject() || maxDrops == 0 )
      return false;
   F32 amount, sn;
   getGpuAmount( amount, sn );
   outSnow = sn;
   const U32 nearN = U32( amount * 14000.0f );
   if ( nearN < 50 )
      return false;
   const U32 count = getMin( nearN, maxDrops );
   // Fewer drops than the raster's: each stands for more of them
   const F32 share = F32( nearN ) / F32( count );

   const F32 time = F32( Platform::getVirtualMilliseconds() % 1200000 ) / 1000.0f;
   const Point3F wind( getWindVelocity() );
   const F32 box = 26.0f, fadeIn0 = 0.8f, fadeIn1 = 2.5f;   // (the near layer's)
   const F32 exposure = getStreakExposure();

   corners.setSize( count * 8 );
   opacity.setSize( count * 8 );
   for ( U32 id = 0; id < count; id++ )
   {
      const F32 k = F32( id );
      Point3F vel( wind.x, wind.y, -( 7.5f + 2.5f * precipHash( k, 0.71f ) ) );
      if ( sn > 0.0f )
      {
         const Point3F flake( vel.x * 0.35f, vel.y * 0.35f, -( 0.8f + 0.6f * precipHash( k, 0.71f ) ) );
         vel += ( flake - vel ) * sn;
      }
      Point3F q = Point3F( precipHash( k, 0.13f ), precipHash( k, 0.29f ), precipHash( k, 0.47f ) ) * box + vel * time;
      if ( sn > 0.0f )
         q += Point3F( mSin( time * 0.9f + k ), mCos( time * 0.7f + k * 1.3f ), 0.0f ) * ( 0.35f * sn );

      Point3F p = ( q - eye ) / box + Point3F( 0.5f, 0.5f, 0.5f );
      p.set( p.x - mFloor( p.x ), p.y - mFloor( p.y ), p.z - mFloor( p.z ) );
      p = ( p - Point3F( 0.5f, 0.5f, 0.5f ) ) * box + eye;
      const F32 d = ( p - eye ).len();

      // The raster's streak length (the shutter's fall; the near layer's never pixel-short enough to lengthen),
      // as wide as before: a pixel's floor for the rays, their stand-in for its many streaks
      Point3F along = vel * exposure;
      F32 wd = 0.006f + d * 0.0012f + getMax( d - 13.0f, 0.0f ) * 0.0005f;
      if ( sn > 0.0f )
      {
         along += ( Point3F( 0.0f, 0.0f, -( 0.012f + d * 0.0016f ) ) - along ) * sn;
         wd += ( 0.012f + d * 0.0016f - wd ) * sn;
      }
      wd *= widthScale;
      Point3F dir = along;
      if ( dir.lenSquared() < 1e-12f )
         dir.set( 0.0f, 0.0f, -1.0f );
      dir.normalize();
      Point3F toDrop = p - eye + Point3F( 0.0f, 0.0f, 1e-4f );
      toDrop.normalizeSafe();
      Point3F side = mCross( dir, toDrop );
      if ( side.len() < 0.001f )
         side.set( 1.0f, 0.0f, 0.0f );
      side.normalize();
      Point3F side2 = mCross( dir, side );   // (square to both)
      side2.normalizeSafe();
      side *= wd;
      side2 *= wd;

      F32 a = ( 1.0f - precipSmoothstep( box * 0.3f, box * 0.5f, d ) ) * precipSmoothstep( fadeIn0, fadeIn1, d );
      a *= 1.0f + getMax( d - 13.0f, 0.0f ) * 0.05f;
      if ( _roofHides( p ) )   // (under cover, as the raster leaves it out)
         a = 0.0f;

      Point3F *c = corners.address() + id * 8;
      F32 *o = opacity.address() + id * 8;
      for ( U32 v = 0; v < 4; v++ )
      {
         const F32 s = F32( v & 1 ), t = F32( v >> 1 );
         // The raster's quad: along the streak (t), across it facing the eye (s)
         c[v] = p - along * t + side * ( s - 0.5f );
         // The other: a streak's crossed through its axis; a flake's lying flat through its middle
         const Point3F crossed = p - along * t + side2 * ( s - 0.5f );
         const Point3F flat = p - along * 0.5f + side * ( s - 0.5f ) + side2 * ( t - 0.5f );
         c[4 + v] = sn < 0.5f ? crossed : flat;
         // Strongest at the drop, gone at the tail (the raster's soft end)
         const F32 av = a * ( ( 1.0f - t ) + ( 2.4f - ( 1.0f - t ) ) * sn );
         o[v] = o[4 + v] = mClampF( getMin( av * 0.32f, 0.85f ) * share, 0.0f, 1.0f );
      }
      if ( sn >= 0.5f )
         for ( U32 v = 4; v < 8; v++ )
            o[v] = mClampF( getMin( a * 2.4f * 0.32f, 0.85f ) * share, 0.0f, 1.0f );
   }
   return true;
}

void Precipitation::renderObject(ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance* overrideMat)
{
   if (overrideMat)
      return;

   GameConnection* conn = GameConnection::getConnectionToServer();
   if (!conn)
      return; //need connection to server

   ShapeBase* camObj = dynamic_cast<ShapeBase*>(conn->getCameraObject());
   if (!camObj)
      return; // need camera object

   PROFILE_START(PrecipRender);

   GFX->pushWorldMatrix();

   MatrixF world = GFX->getWorldMatrix();
   MatrixF proj = GFX->getProjectionMatrix();
   if (!mFollowCam)
   {
      world.mul( getRenderTransform() );
      world.scale( getScale() );
      GFX->setWorldMatrix( world );
   }    
   proj.mul(world);

   //GFX2 doesn't require transpose?
   //proj.transpose();

   Point3F camPos  = state->getCameraPosition();
   VectorF camVel  = camObj->getVelocity();
   if (!mFollowCam)
   {
      getRenderWorldTransform().mulP(camPos);
      getRenderWorldTransform().mulV(camVel);
   }
   const VectorF windVel = getWindVelocity();
   const bool useBillboards = mUseTrueBillboards;
   const F32 dropSize = mDropSize;

   Point3F pos;
   VectorF orthoDir, velocity, right, up, rightUp(0.0f, 0.0f, 0.0f), leftUp(0.0f, 0.0f, 0.0f);
   F32 distance = 0;
   GFXVertexPCT* vertPtr = NULL;
   const Point2F *tc;

   // Do this here and we won't have to in the loop!
   if (useBillboards)
   {
      MatrixF camMat = state->getCameraTransform();
      camMat.inverse();
      camMat.getRow(0,&right);
      camMat.getRow(2,&up);
      if (!mFollowCam)
      {
         mWorldToObj.mulV(right);
         mWorldToObj.mulV(up);
      }
      right.normalize();
      up.normalize();
      right *= mDropSize;
      up    *= mDropSize;
      rightUp = right + up;
      leftUp = -right + up;
   }

   // We pass the sunlight as a constant to the 
   // shader.  Once the lighting and shadow systems
   // are added into TSE we can expand this to include
   // the N nearest lights to the camera + the ambient.
   LinearColorF ambient( 1, 1, 1 );
   if ( mUseLighting )
   {
      const LightInfo *sunlight = LIGHTMGR->getSpecialLight(LightManager::slSunLightType);
      ambient = sunlight->getColor();
   }

   if ( mGlowIntensity.red > 0 ||
      mGlowIntensity.green > 0 ||
      mGlowIntensity.blue > 0 )
   {
      ambient *= mGlowIntensity;
   }

   // Setup render state

   if (mDefaultSB.isNull())
   {
      GFXStateBlockDesc desc;

      desc.zWriteEnable = false;
      desc.setAlphaTest(true, GFXCmpGreaterEqual, 1);
      desc.setBlend(true, GFXBlendSrcAlpha, GFXBlendInvSrcAlpha);

      mDefaultSB = GFX->createStateBlock(desc);

      desc.samplersDefined = true;

      mDistantSB = GFX->createStateBlock(desc);
   }

   GFX->setStateBlock(mDefaultSB);

   // Everything is rendered from these buffers.
   GFX->setPrimitiveBuffer(mRainIB);
   GFX->setVertexBuffer(mRainVB);

   // Set the constants used by the shaders.
   if (mDropShader) 
   {
      Point2F fadeStartEnd( mFadeDistance, mFadeDistanceEnd );

      mDropShaderConsts->setSafe(mDropShaderModelViewSC, proj);
      mDropShaderConsts->setSafe(mDropShaderFadeStartEndSC, fadeStartEnd);
      mDropShaderConsts->setSafe(mDropShaderCameraPosSC, camPos);
      mDropShaderConsts->setSafe(mDropShaderAmbientSC, Point3F(ambient.red, ambient.green, ambient.blue));
   }


   if (mSplashShader) 
   {
      Point2F fadeStartEnd( mFadeDistance, mFadeDistanceEnd );

      mSplashShaderConsts->setSafe(mSplashShaderModelViewSC, proj);
      mSplashShaderConsts->setSafe(mSplashShaderFadeStartEndSC, fadeStartEnd);
      mSplashShaderConsts->setSafe(mSplashShaderCameraPosSC, camPos);
      mSplashShaderConsts->setSafe(mSplashShaderAmbientSC, Point3F(ambient.red, ambient.green, ambient.blue));
   }

   // Time to render the drops...
   const Raindrop *curr = mDropHead;
   U32 vertCount = 0;

   GFX->setTexture(0, mDropHandle);

   // Use the shader or setup the pipeline 
   // for fixed function rendering.
   if (mDropShader)
   {
      GFX->setShader( mDropShader );
      GFX->setShaderConstBuffer( mDropShaderConsts );
   }
   else
   {
      GFX->setupGenericShaders(GFXDevice::GSTexture);

      // We don't support distance fade or lighting without shaders.
      GFX->setStateBlock(mDistantSB);
   }

   while (curr)
   {
      // Skip ones that are not drops (hit something and 
      // may have been converted into a splash) or they 
      // are behind the camera.
      if (!curr->valid || !curr->toRender)
      {
         curr = curr->next;
         continue;
      }

      pos = curr->renderPosition;

      // two forms of billboards - true billboards (which we set 
      // above outside this loop) or axis-aligned with velocity
      // (this codeblock) the axis-aligned billboards are aligned
      // with the velocity of the raindrop, and tilted slightly 
      // towards the camera
      if (!useBillboards)
      {
         orthoDir = camPos - pos;
         distance = orthoDir.len();

         // Inline the normalize so we don't 
         // calculate the ortho len twice.
         if (distance > 0.0)
            orthoDir *= 1.0f / distance;
         else
            orthoDir.set( 0, 0, 1 );

         velocity = windVel / curr->mass;

         // We do not optimize this for the "still" case
         // because its not a typical scenario.
         if (mRotateWithCamVel)
            velocity -= camVel / (distance > 2.0f ? distance : 2.0f) * 0.3f;

         velocity.z -= curr->velocity;
         velocity.normalize();

         right = mCross(-velocity, orthoDir);
         right.normalize();
         up    = mCross(orthoDir, right) * 0.5 - velocity * 0.5;
         up.normalize();
         right *= dropSize;
         up    *= dropSize;
         rightUp = right + up;
         leftUp = -right + up;
      }

      // Do we need to relock the buffer?
      if ( !vertPtr )
         vertPtr = mRainVB.lock();
      if(!vertPtr) return;

      // Set the proper texture coords... (it's fun!)
      tc = &mTexCoords[4*curr->texCoordIndex];
      vertPtr->point = pos + leftUp;
      vertPtr->texCoord = *tc;
      tc++;
      vertPtr++;

      vertPtr->point = pos + rightUp;
      vertPtr->texCoord = *tc;
      tc++;
      vertPtr++;

      vertPtr->point = pos - leftUp;
      vertPtr->texCoord = *tc;
      tc++;
      vertPtr++;

      vertPtr->point = pos - rightUp;
      vertPtr->texCoord = *tc;
      tc++;
      vertPtr++;

      // Do we need to render to clear the buffer?
      vertCount += 4;
      if ( (vertCount + 4) >= mRainVB->mNumVerts ) {

         mRainVB.unlock();
         GFX->drawIndexedPrimitive(GFXTriangleList, 0, 0, vertCount, 0, vertCount / 2);
         vertPtr = NULL;
         vertCount = 0;
      }

      curr = curr->next;
   }

   // Do we have stuff left to render?
   if ( vertCount > 0 ) {

      mRainVB.unlock();
      GFX->drawIndexedPrimitive(GFXTriangleList, 0, 0, vertCount, 0, vertCount / 2);
      vertCount = 0;
      vertPtr = NULL;
   }

   // Setup the billboard for the splashes.
   MatrixF camMat = state->getCameraTransform();
   camMat.inverse();
   camMat.getRow(0, &right);
   camMat.getRow(2, &up);
   if (!mFollowCam)
   {
      mWorldToObj.mulV(right);
      mWorldToObj.mulV(up);
   }
   right.normalize();
   up.normalize();
   right *= mSplashSize;
   up *= mSplashSize;
   rightUp = right + up;
   leftUp = -right + up;

   // Render the visible splashes.
   curr = mSplashHead;

   GFX->setTexture(0, mSplashHandle);

   if (mSplashShader)
   {
      GFX->setShader( mSplashShader );
      GFX->setShaderConstBuffer(mSplashShaderConsts);
   }
   else
      GFX->setupGenericShaders(GFXDevice::GSTexture);

   while (curr)
   {
      if (!curr->toRender)
      {
         curr = curr->nextSplashDrop;
         continue;
      }

      pos = curr->hitPos;

      tc = &mSplashCoords[4*curr->texCoordIndex];

      // Do we need to relock the buffer?
      if ( !vertPtr )
         vertPtr = mRainVB.lock();
      if(!vertPtr) return;

      vertPtr->point = pos + leftUp;
      vertPtr->texCoord = *tc;
      tc++;
      vertPtr++;

      vertPtr->point = pos + rightUp;
      vertPtr->texCoord = *tc;
      tc++;
      vertPtr++;

      vertPtr->point = pos - leftUp;
      vertPtr->texCoord = *tc;
      tc++;
      vertPtr++;

      vertPtr->point = pos - rightUp;
      vertPtr->texCoord = *tc;
      tc++;
      vertPtr++;

      // Do we need to flush the buffer by rendering?
      vertCount += 4;
      if ( (vertCount + 4) >= mRainVB->mNumVerts ) {

         mRainVB.unlock();
         GFX->drawIndexedPrimitive(GFXTriangleList, 0, 0, vertCount, 0, vertCount / 2);
         vertPtr = NULL;
         vertCount = 0;
      }

      curr = curr->nextSplashDrop;
   }

   // Do we have stuff left to render?
   if ( vertCount > 0 ) {

      mRainVB.unlock();
      GFX->drawIndexedPrimitive(GFXTriangleList, 0, 0, vertCount, 0, vertCount / 2);
   }

   mLastRenderFrame = ShapeBase::sLastRenderFrame;

   GFX->popWorldMatrix();

   PROFILE_END();
}
