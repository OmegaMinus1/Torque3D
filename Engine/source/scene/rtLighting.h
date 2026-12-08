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

#ifndef _RTLIGHTING_H_
#define _RTLIGHTING_H_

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

class SceneRenderState;
class RenderBinManager;
class ShaderData;
class LightInfo;

/// Ray traced sun shadows and ambient occlusion.
///
/// Once a frame, after the G-buffer and before the lights and probes, three
/// compute passes run for the traced view (RTSceneManager::isTracedView):
///
///   trace     rays toward the sun's disc and over the hemisphere, from
///             each G-buffer pixel, against the RT scene
///   temporal  blends them into last frame's results, reprojected with
///             the camera; rejected where the depth doesn't match
///   spatial   an edge-aware a-trous blur in a few steps (filterSteps),
///             guided by how noisy each pixel is: wide where the history is
///             short and the rays disagree, narrow where it has settled
///
/// The results are the #rtShadowMask target, which the sun light shader
/// reads in place of its PSSM shadow map, and the #rtAOMask target, which
/// the probe pass reads in place of the SSAO mask. Views and devices
/// without RT keep the raster versions.
///
/// Not covered yet: object motion (only the camera is reprojected, so
/// moving shadows trail for a few frames), skinned and alpha-tested
/// geometry (see RTSceneManager).
class RTLighting
{
public:
   /// @name Preferences ($pref::Video::RT::*)
   /// @{
   static bool smShadows;        ///< Sun shadows.
   static bool smAO;             ///< Ambient occlusion.
   static bool smLocalShadows;   ///< Point and spot light shadows, traced in the light shaders.
   /// localShadowsHalfRes: trace the first LocalShadowSlots shadowed lights
   /// once per 2x2 pixels in a pass of their own, which the light shaders
   /// upsample, rather than per pixel in the light shaders.
   static bool smLocalShadowsHalfRes;
   static S32 smShadowRays;      ///< Per pixel per frame.
   static S32 smAORays;
   static F32 smSunAngle;        ///< Apparent diameter of the sun, degrees.
   static F32 smAORadius;        ///< Metres.
   static F32 smAOFoliageOpacity; ///< Cover AO rays take foliage for; below 0, its cut-outs are tested.
   static bool smDenoise;
   static S32 smHistoryFrames;   ///< Most frames blended.
   static S32 smFilterSteps;     ///< filterSteps: a-trous steps after the blend (1-4).
   static bool smHalfRate;       ///< Rays for half the pixels a frame, in an alternating checkerboard.
   static bool smQuarterRate;    ///< Rays for a quarter of them, one of each 2x2 block in turn (over halfRate).
   /// Keep rendering the sun's shadow map while ray traced shadows replace
   /// it (default off: nothing on screen reads it then).
   static bool smSunShadowMap;
   /// 1 writes the frames of history each pixel has into both masks
   /// (white = full), to check the reprojection.
   static S32 smDebugMode;
   /// @}

   static RTLighting* get();
   static void shutdown();

   /// True if ray traced sun shadows replace the shadow map in this view.
   bool wantsShadows(const SceneRenderState* state) const;
   /// True if ray traced AO replaces SSAO in this view.
   bool wantsAO(const SceneRenderState* state) const;

   /// True if point and spot lights that cast shadows trace them in @a state's
   /// view rather than use shadow maps.
   bool wantsLocalShadows(const SceneRenderState* state) const;

   /// The masks made for this frame's traced view, or NULL. They match the
   /// G-buffer texel for texel; getMaskViewport() is the view within them.
   GFXTextureObject* getShadowMask(const SceneRenderState* state) const;
   GFXTextureObject* getAOMask(const SceneRenderState* state) const;
   const RectI& getMaskViewport() const { return mPrevViewport; }

   /// Lights whose shadows traceLocalShadows() can trace: a channel each of LocalShadowMasks masks.
   static const U32 LocalShadowMasks = 4;
   static const U32 LocalShadowSlots = LocalShadowMasks * 4;

   /// Traces the shadows of @a lights (point and spot, at most
   /// LocalShadowSlots) into the named targets rtLocalShadowMask0 to 3 at
   /// half resolution; light i is channel i % 4 of mask i / 4. Returns false
   /// if it couldn't, and the light shaders should trace per pixel.
   bool traceLocalShadows(const SceneRenderState* state, const Vector<LightInfo*>& lights);
   /// The view's offset in the G-buffer, which the masks leave out.
   const Point2I& getLocalShadowOffset() const { return mLocalOffset; }

   /// What the last frame did, for getRTLightingStats().
   bool shadowsRan() const { return mShadowsDone && _isCurrent(); }
   bool aoRan() const { return mAODone && _isCurrent(); }
   bool shadersFailed() const { return mShadersFailed; }

private:
   RTLighting();
   bool _isCurrent() const;
   ~RTLighting();

   void _onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart);
   bool _onDeviceEvent(GFXDevice::GFXDeviceEventType evt);
   void _render(const SceneRenderState* state);
   bool _initShaders();
   bool _sizeTextures(const Point2I& size);
   void _release();

   struct Pass
   {
      GFXShaderRef shader;
      GFXShaderConstBufferRef consts;
   };
   bool _initPass(Pass& pass, const char* shaderDataName);
   void _setCommon(Pass& pass, const Point2I& size, const Point4F& viewport);

   Pass mTrace;
   Pass mTemporal;
   Pass mTemporalHalf;   ///< Built with RT_HALF_RATE: fills the pixels the trace left out.
   Pass mTemporalQuarter;   ///< And with RT_QUARTER_RATE.
   Pass mSpatial;
   Pass mLocalTrace;
   bool mShadersFailed;
   bool mLocalShaderFailed;
   GFXStateBlockRef mSamplers;   ///< s0: material textures, for alpha tests.

   GFXTexHandle mRaw;          ///< This frame's rays: shadow, occlusion, depth.
   GFXTexHandle mHistory[2];   ///< Blended: shadow, occlusion, depth, frames.
   GFXTexHandle mMoments[2];   ///< Blended second moments of shadow and occlusion.
   GFXTexHandle mFilter[2];    ///< The a-trous steps' input and output: shadow, occlusion, their variance.
   GFXTexHandle mShadowMask;
   GFXTexHandle mAOMask;
   U32 mCurrent;               ///< mHistory index written this frame.
   bool mHistoryValid;

   NamedTexTarget mShadowTarget;
   NamedTexTarget mAOTarget;

   GFXTexHandle mLocalMask[LocalShadowMasks];   ///< Local light visibility, a light a channel, half size.
   NamedTexTarget mLocalTarget[LocalShadowMasks];
   Point2I mLocalOffset;

   U32 mRenderedFrame;         ///< RTSceneManager frame the masks are for.
   bool mShadowsDone;
   bool mAODone;
   U32 mFrameIndex;            ///< Seeds the ray directions.

   /// @name Last frame's camera, to reproject the history
   /// @{
   MatrixF mPrevWorldToScreen;
   Point3F mPrevEye;
   Point3F mPrevForward;
   RectI mPrevViewport;
   /// @}

   static RTLighting* smInstance;
};

#endif // _RTLIGHTING_H_
