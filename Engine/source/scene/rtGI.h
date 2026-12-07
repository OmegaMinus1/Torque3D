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

#ifndef _RTGI_H_
#define _RTGI_H_

#ifndef _GFXDEVICE_H_
#include "gfx/gfxDevice.h"
#endif
#ifndef _GFXTEXTUREHANDLE_H_
#include "gfx/gfxTextureHandle.h"
#endif
#ifndef _GFXSHADER_H_
#include "gfx/gfxShader.h"
#endif
#ifndef _GFXSTATEBLOCK_H_
#include "gfx/gfxStateBlock.h"
#endif
#ifndef _MATTEXTURETARGET_H_
#include "materials/matTextureTarget.h"
#endif
#ifndef _ALIGNEDARRAY_H_
#include "core/util/tAlignedArray.h"
#endif
#ifndef _MRANDOM_H_
#include "math/mRandom.h"
#endif

class SceneRenderState;
class RenderBinManager;

/// Ray traced global illumination: a volume of irradiance probes around
/// the camera, updated by rays every frame.
///
/// The probes sit on world-aligned grids that scroll a whole cell at a
/// time as the camera moves, so they don't swim; a probe that scrolls in
/// starts afresh. The grids are cascades centred on the camera, each with
/// its probes CascadeScale times further apart than the one before: the
/// first covers what's near in detail, the others reach further out more
/// coarsely. Every cascade but the first is updated every other frame. Once a frame, after the G-buffer and before the probes,
/// three compute passes run for the traced view
/// (RTSceneManager::isTracedView):
///
///   trace   rays from every probe, in a pattern turned at random each
///           frame; hits are lit by the sun and the point and spot lights
///           reaching the volume (each with a shadow ray), by their own
///           glow (Material glow and glowMap), and by the
///           volume itself as it was last frame, so light bounces on from
///           frame to frame; misses see the skylight
///   update  each probe blends its rays into small octahedral maps of the
///           irradiance and the ray lengths around it; a probe whose rays
///           mostly hit back faces is inside something and is left out;
///           it is also moved within its cell, out of geometry it's in or
///           away from a surface it's too close to
///   apply   the volume's irradiance at each G-buffer pixel, weighted
///           toward the probes that can see it
///
/// The result is the #rtGI target, which the probe pass uses in place of
/// its cubemaps' diffuse where the volume covers a pixel (rtGIVolume.hlsl).
///
/// Not covered yet: light cookies at hits.
class RTGI
{
public:
   /// @name Preferences ($pref::Video::RT::*)
   /// @{
   static bool smEnabled;       ///< gi
   static F32 smSpacing;        ///< giSpacing, metres in the first cascade
   static S32 smCascades;       ///< giCascades (1-4)
   static S32 smProbes;         ///< giProbes, along each horizontal side
   static S32 smLayers;         ///< giLayers, up
   static S32 smRays;           ///< giRays, per probe each frame
   static F32 smHysteresis;     ///< giHysteresis (0-1)
   static F32 smMaxDistance;    ///< giDistance, metres a ray goes
   static S32 smMaxLights;      ///< giLights, point and spot lights at hits
   static bool smRelocate;      ///< giRelocate, move probes out of geometry
   /// @}

   /// $RTGI::debugMode: 1 writes #rtGI opaque for viewing, 2 the irradiance
   /// atlas, 3 which probes are in use (see rtGIApplyC.hlsl).
   static S32 smDebugMode;

   static RTGI* get();
   static void shutdown();

   /// True if ray traced GI runs for this view.
   bool wantsGI(const SceneRenderState* state) const;

   /// This frame's irradiance for the traced view, or NULL. It matches the
   /// G-buffer texel for texel; getViewport() is the view within it.
   GFXTextureObject* getIrradiance(const SceneRenderState* state) const;
   const RectI& getViewport() const { return mPrevViewport; }

   /// The volume as of its last update, for other ray traced passes to
   /// light their hits with (rtGIVolume.hlsl's giSampleVolume): NULL
   /// atlases when there's none this frame or last. getOffsets is where
   /// each probe was moved to, for GI_OFFSETS_REGISTER. setVolumeConsts sets
   /// the giCascades, giCascadeCount, giCounts and giAtlasSize it needs.
   GFXTextureObject* getIrradianceAtlas() const;
   GFXTextureObject* getDistanceAtlas() const;
   GFXTextureObject* getOffsets() const;
   void setVolumeConsts(GFXShader* shader, GFXShaderConstBuffer* consts) const;

   bool ran() const;
   bool shadersFailed() const { return mShadersFailed; }
   /// Probes and rays in the last update.
   U32 getProbeCount() const { return mCounts.x * mCounts.y * mCounts.z * mCascadeCount; }
   U32 getCascadeCount() const { return mCascadeCount; }
   U32 getRayCount() const { return mRaysPerProbe; }

private:
   RTGI();
   ~RTGI();

   void _onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart);
   bool _onDeviceEvent(GFXDevice::GFXDeviceEventType evt);
   void _render(const SceneRenderState* state);
   bool _initShaders();
   bool _sizeVolume();
   bool _sizeTarget(const Point2I& size);
   /// The point and spot lights reaching the volume, nearest @a camera first,
   /// into the trace pass's giLight* arrays; returns how many.
   U32 _gatherLights(const SceneRenderState* state, const Point3F& camera, const Box3F& volume);
   void _release();
   F32 _cascadeSpacing(U32 c) const { return mVolumeSpacing * mPow((F32)CascadeScale, (F32)c); }
   void _fillCascadeConsts();

   struct Pass
   {
      GFXShaderRef shader;
      GFXShaderConstBufferRef consts;
   };
   bool _initPass(Pass& pass, const char* shaderDataName);

   Pass mTrace;
   Pass mUpdate;
   Pass mApply;
   bool mShadersFailed;
   GFXStateBlockRef mSamplers;

   GFXTexHandle mRays;          ///< This frame's rays (x ray, y probe).
   GFXTexHandle mIrradiance;    ///< Octahedral irradiance tiles.
   GFXTexHandle mDistance;      ///< Octahedral ray length tiles.
   GFXTexHandle mOffsets;       ///< Each probe's move from its cell's middle (a texel a probe).
   GFXTexHandle mApplied;       ///< Irradiance per G-buffer texel.
   NamedTexTarget mTarget;

   enum
   {
      MaxCascades = 4,          ///< rtGIVolume.hlsl's GI_MAX_CASCADES
      CascadeScale = 4,         ///< Spacing of a cascade over the one before.
   };
   Point3I mCounts;             ///< Probes along x, y, z in each cascade.
   U32 mCascadeCount;
   F32 mVolumeSpacing;          ///< The first cascade's.
   U32 mRaysPerProbe;
   Point3I mCellOrigin[MaxCascades]; ///< Each cascade's first world cell, as its atlas tiles hold it.
   AlignedArray<Point4F> mCascadeConsts; ///< giCascades: mCellOrigin and spacing.
   AlignedArray<Point4F> mNewCascadeConsts; ///< giNewCascades for an update.
   bool mVolumeValid;           ///< The atlases hold a frame for these grids.
   U32 mFrameIndex;

   U32 mRenderedFrame;
   bool mDone;
   RectI mPrevViewport;
   MRandomLCG mRandom;

   enum { MaxLights = 32 };     ///< rtGITraceC.hlsl's GI_MAX_LIGHTS
   AlignedArray<Point4F> mLightPos;    ///< xyz, radius
   AlignedArray<Point4F> mLightColor;  ///< colour times intensity, w casts shadows
   AlignedArray<Point4F> mLightDir;    ///< spot direction, w 1 for a spot
   AlignedArray<Point4F> mLightSpot;   ///< cos of the outer half angle, inner minus outer

   static RTGI* smInstance;
};

#endif // _RTGI_H_
