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
///    stay put as the camera moves and there are always some about; gliding and flapping in bursts; fewer as it
///    clouds over, none in rain or at night (WeatherState's weather and the sun's height)
///
/// One per level, render only (nothing on the server but the fields). Not in the path-traced view.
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

protected:

   void _initShaders();
   void _renderBirds( ObjectRenderInst *ri, SceneRenderState *state, BaseMatInstance *overrideMat );
   F32 _groundUnder( const Point3F &p );
   static F32 _night();

   // Fields
   bool mBirds;
   F32 mBirdCell;
   S32 mBirdsPerFlock;
   Point2F mBirdHeight;      ///< Over the ground under the camera (m): least, most
   Point2F mBirdRadius;      ///< Each bird's circle (m): least, most
   Point2F mBirdSpeed;       ///< m/s: least, most
   LinearColorF mBirdColor;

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
   GFXStateBlockRef mSolidSB;
   GFXVertexBufferHandle<GFXVertexP> mZeroVB;   ///< Bound for the backends that want a buffer; the shaders read only the vertex ID
   bool mShadersTried;
   F32 mGround;              ///< Under the camera, this frame
};

#endif // _AMBIENTLIFE_H_
