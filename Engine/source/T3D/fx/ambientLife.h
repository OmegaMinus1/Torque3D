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

#ifndef _AMBIENTLIFE_H_
#define _AMBIENTLIFE_H_

#ifndef _SCENEOBJECT_H_
#include "scene/sceneObject.h"
#endif
#ifndef _GFXSHADER_H_
#include "gfx/gfxShader.h"
#endif
#ifndef _GFXSTATEBLOCK_H_
#include "gfx/gfxStateBlock.h"
#endif
#ifndef _GFXVERTEXBUFFER_H_
#include "gfx/gfxVertexBuffer.h"
#endif

class ObjectRenderInst;
class BaseMatInstance;

/// Small life round the camera, all drawn from vertex IDs (no models):
///  - birds: flocks circling over the ground by day, each in its own cell of a 3 x 3 round the camera's, so they
///    stay put as the camera moves and there are always some about; each flock over the ground (or the sea) under
///    its own middle; gliding and flapping in bursts; never smaller on screen than a few pixels, so a far flock
///    still shows; fewer as it clouds over, none in rain or at night (WeatherState's weather and the sun's height)
///  - fireflies: on warm nights, each on its own spot of ground in 10 m cells fixed in the world round the camera's
///    (placed again only when the camera goes into another cell), drifting a little, bobbing and blinking
///  - fish: every few seconds one jumps out of deep water near the camera, mostly where it is looking, and falls
///    back, a splash and a ring spreading where it went out and where it went back in
///
/// One per level, render only (nothing on the server but the fields). All of it draws in the translucent bin, after
/// the solid scene's fog (which goes by the G-buffer's depth, where none of this is) and the path-traced picture.
class AmbientLife : public SceneObject
{
   typedef SceneObject Parent;

   enum NetMaskBits
   {
      LifeMask = Parent::NextFreeMask << 0,
      NextFreeMask = Parent::NextFreeMask << 1
   };

public:

   AmbientLife();
   virtual ~AmbientLife();

   DECLARE_CONOBJECT( AmbientLife );
   DECLARE_CATEGORY( "Environment \t Weather" );

   static void initPersistFields();
   void inspectPostApply() override;

   bool onAdd() override;
   void onRemove() override;

   U32 packUpdate( NetConnection *conn, U32 mask, BitStream *stream ) override;
   void unpackUpdate( NetConnection *conn, BitStream *stream ) override;

   void prepRenderImage( SceneRenderState *state ) override;

   /// How much of the birds show now, 0 .. 1 (the day, the weather).
   F32 getBirdsShow() const;
   /// How much of the fireflies show now, 0 .. 1 (the night, the weather, the season).
   F32 getFirefliesShow() const;
   /// How many fish have jumped so far (this client).
   U32 getFishJumps() const { return mFishJumps; }
   /// How many of those jumped in front of the camera (within 40 degrees of where it looked).
   U32 getFishSeen() const { return mFishSeen; }
   /// Where the last fish jumped (on the water), and when (the life clock, s); w 0 if none has.
   Point4F getLastFish() const;

protected:

   void _initShaders();
   void _renderBirds( ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance *overrideMat );
   void _renderFish( ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance *overrideMat );
   void _renderGlow( ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance *overrideMat );
   void _placeFireflies( const Point3F &eye );
   void _pickFish( const Point3F &eye, const Point3F &look );
   void _placeFlocks( const Point3F &eye );
   void _setFishConsts( SceneRenderState *state, U32 i, F32 mode );
   F32 _groundUnder( const Point3F &p );
   bool _zeroVB( U32 verts );
   bool _hitDown( F32 x, F32 y, F32 top, U32 mask, F32 *z );
   static F32 _night();

   // Fields
   bool mBirds;
   F32 mBirdCell;
   S32 mBirdsPerFlock;
   Point2F mBirdHeight;      ///< Over the ground under the camera (m): least, most
   Point2F mBirdRadius;      ///< Each bird's circle (m): least, most
   Point2F mBirdSpeed;       ///< m/s: least, most
   LinearColorF mBirdColor;
   bool mFireflies;
   LinearColorF mFireflyColor;
   bool mFish;

   // Rendering (client)
   GFXShaderRef mBirdShader;
   GFXShaderConstBufferRef mBirdConsts;
   GFXShaderConstHandle *mBirdViewProjSC;
   GFXShaderConstHandle *mBirdEyePosSC;
   GFXShaderConstHandle *mBirdTimeSC;
   GFXShaderConstHandle *mBirdFlockSC;
   GFXShaderConstHandle *mBirdShapeSC;
   GFXShaderConstHandle *mBirdColorSC;
   GFXShaderConstHandle *mBirdAmbientSC;
   GFXShaderConstHandle *mBirdFogDataSC;
   GFXShaderConstHandle *mBirdFogColorSC;
   GFXShaderConstHandle *mBirdFlocksSC;
   GFXShaderConstHandle *mBirdSizeSC;
   Point4F mFlocks[9];            ///< Each cell's flock: its middle, w its number (-1e6: none now)
   F32 mFlockGround[9];           ///< The ground (or the water) under each cell's flock, for the cells round mFlockCX, CY
   S32 mFlockCX, mFlockCY;
   F32 mFlockCell;
   bool mFlockGroundMade;
   GFXStateBlockRef mSolidSB;
   GFXStateBlockRef mAddSB;       ///< Fireflies: added on, no depth written
   GFXStateBlockRef mBlendSB;     ///< The rings: blended, no depth written

   GFXShaderRef mFlyShader;
   GFXShaderConstBufferRef mFlyConsts;
   GFXShaderConstHandle *mFlyViewProjSC;
   GFXShaderConstHandle *mFlyEyePosSC;
   GFXShaderConstHandle *mFlyTimeSC;
   GFXShaderConstHandle *mFlyColorSC;
   GFXVertexBufferHandle<GFXVertexPT> mFlyVB;   ///< Each firefly's spot (its ground) x 6, uv: its number, the corner
   U32 mFlyCount;
   S32 mFlyCX, mFlyCY;
   bool mFlyMade;

   GFXShaderRef mFishShader;
   GFXShaderConstBufferRef mFishConsts;
   GFXShaderConstHandle *mFishViewProjSC;
   GFXShaderConstHandle *mFishEyePosSC;
   GFXShaderConstHandle *mFishTimeSC;
   GFXShaderConstHandle *mFishAtSC;
   GFXShaderConstHandle *mFishWaySC;
   GFXShaderConstHandle *mFishTintSC;
   GFXShaderConstHandle *mFishFogDataSC;
   GFXShaderConstHandle *mFishFogColorSC;
   GFXShaderConstHandle *mFishSizeSC;
   enum { FishMost = 4 };
   Point4F mFishAt[FishMost];     ///< Where (the water's level) and when (lifeClock) each jumped; w 0: none
   Point2F mFishWay[FishMost];
   F32 mFishNext;
   U32 mFishJumps;                ///< How many so far (getFishJumps)
   U32 mFishSeen;                 ///< How many of those in front of the camera (getFishSeen)
   S32 mFishLast;                 ///< The slot of the last (getLastFish); -1 none

   GFXVertexBufferHandle<GFXVertexP> mZeroVB;   ///< Bound for the backends that want a buffer; the shaders read only the vertex ID
   bool mShadersTried;
   bool mBirdsInGlow;        ///< This frame _renderGlow draws the birds, and a fish in the air
   bool mFishInGlow;
   F32 mGround;              ///< Under the camera, this frame
};

#endif // _AMBIENTLIFE_H_
