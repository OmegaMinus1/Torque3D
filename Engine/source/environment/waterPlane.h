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

#ifndef _WATERPLANE_H_
#define _WATERPLANE_H_

#ifndef _GAMEBASE_H_
#include "T3D/gameBase/gameBase.h"
#endif
#ifndef _GFXDEVICE_H_
#include "gfx/gfxDevice.h"
#endif
#ifndef _SCENEDATA_H_
#include "materials/sceneData.h"
#endif
#ifndef _MATINSTANCE_H_
#include "materials/matInstance.h"
#endif
#ifndef _GFXPRIMITIVEBUFFER_H_
#include "gfx/gfxPrimitiveBuffer.h"
#endif
#ifndef _RENDERPASSMANAGER_H_
#include "renderInstance/renderPassManager.h"
#endif
#ifndef _MATHUTIL_FRUSTUM_H_
#include "math/util/frustum.h"
#endif
#ifndef _WATEROBJECT_H_
#include "environment/waterObject.h"
#endif
#ifndef _WATERFFT_H_
#include "environment/waterFFT.h"
#endif


//*****************************************************************************
// WaterPlane
//*****************************************************************************
class WaterPlane : public WaterObject
{
   typedef WaterObject Parent;

public:

   // LEGACY support
   enum EWaterType
   {
      eWater            = 0,
      eOceanWater       = 1,
      eRiverWater       = 2,
      eStagnantWater    = 3,
      eLava             = 4,
      eHotLava          = 5,
      eCrustyLava       = 6,
      eQuicksand        = 7,
   }; 

private:

   enum MaskBits {
      UpdateMask =   Parent::NextFreeMask,
      FFTMask =      Parent::NextFreeMask << 1,
      NextFreeMask = Parent::NextFreeMask << 2
   };
   
   // vertex / index buffers
   GFXVertexBufferHandle<GFXWaterVertex> mVertBuff;
   GFXPrimitiveBufferHandle mPrimBuff;

   // misc
   U32            mGridSize;
   U32            mGridSizeMinusOne;
   F32            mGridElementSize;
   U32            mVertCount;
   U32            mIndxCount;
   U32            mPrimCount;   
   Frustum        mFrustum;

   // The FFT ocean (WaterFFT): drawn with WaterFFTMat / UnderWaterFFTMat in
   // place of the advanced lighting materials where compute shaders run.
   enum { FFTAbove, FFTBelow, FFTMatCount };
   bool               mFFTOcean;
   WaterFFT::Settings mFFTSettings;
   WaterFFT*          mFFT;
   bool               mFFTReady;          ///< Updated for this frame.
   static bool        smFFTWaves;         ///< $pref::Water::fftWaves: off draws the classic waves.
   BaseMatInstance*   mFFTMat[FFTMatCount];
   WaterMatParams     mFFTMatParams[FFTMatCount];
   MaterialParameterHandle* mFFTDispSC[FFTMatCount][WaterFFT::Cascades];
   MaterialParameterHandle* mFFTSlopeSC[FFTMatCount][WaterFFT::Cascades];
   MaterialParameterHandle* mFFTPatchSizesSC[FFTMatCount];
   MaterialParameterHandle* mFFTParamsSC[FFTMatCount];

   /// The FFT material for @a matIdx (WaterMat or UnderWaterMat), made if
   /// need be; -1 for none.
   S32 _initFFTMaterial( S32 matIdx );
   void cleanupMaterials() override;
   
   SceneData setupSceneGraphInfo( SceneRenderState *state );
   void setShaderParams( SceneRenderState *state, BaseMatInstance* mat, const WaterMatParams& paramHandles ) override;
   void setupVBIB( SceneRenderState *state );
   void prepRenderImage( SceneRenderState *state ) override;
   void innerRender( SceneRenderState *state ) override;
   void setMultiPassProjection();

public:

   /// The FFT ocean's settings, or NULL if it isn't drawing one (off, basic
   /// lighting, no compute): for the path tracer, which runs its own.
   const WaterFFT::Settings* getFFTSettings() const
   {
      return mFFTOcean && !mBasicLighting && WaterFFT::isSupported() ? &mFFTSettings : NULL;
   }

protected:

   //-------------------------------------------------------
   // Standard engine functions
   //-------------------------------------------------------
   bool onAdd() override;
   void onRemove() override;   
   U32  packUpdate  (NetConnection *conn, U32 mask, BitStream *stream) override;
   void unpackUpdate(NetConnection *conn,           BitStream *stream) override;
   bool castRay(const Point3F &start, const Point3F &end, RayInfo* info) override;

public:
   WaterPlane();
   virtual ~WaterPlane();

   DECLARE_CONOBJECT(WaterPlane);   

   static void initPersistFields();
   void onStaticModified( const char* slotName, const char*newValue = NULL ) override;
   void inspectPostApply() override;
   void setTransform( const MatrixF & mat ) override;
   F32 distanceTo( const Point3F& point ) const override;
   bool buildPolyList( PolyListContext context, AbstractPolyList* polyList, const Box3F& box, const SphereF& sphere ) override;

   // WaterObject
   F32 getWaterCoverage( const Box3F &worldBox ) const override;
   F32 getSurfaceHeight( const Point2F &pos ) const override;
   virtual void onReflectionInfoChanged();
   bool isUnderwater( const Point3F &pnt ) const override;

   // WaterBlock   
   bool isPointSubmerged ( const Point3F &pos, bool worldSpace = true ) const{ return true; }

   // WaterPlane
   void setGridSize( U32 inSize );
   void setGridElementSize( F32 inSize );
   
   // Protected Set'ers
   static bool protectedSetGridSize( void *object, const char *index, const char *data );
   static bool protectedSetGridElementSize( void *object, const char *index, const char *data );

protected:

   // WaterObject
   void _getWaterPlane( const Point3F &camPos, PlaneF &outPlane, Point3F &outPos ) override;
};

#endif // _WATERPLANE_H_
