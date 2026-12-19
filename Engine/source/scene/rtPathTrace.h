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

#ifndef _RTPATHTRACE_H_
#define _RTPATHTRACE_H_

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
#ifndef _GFXACCELSTRUCTURE_H_
#include "gfx/gfxAccelStructure.h"
#endif
#endif
#ifndef _MATTEXTURETARGET_H_
#include "materials/matTextureTarget.h"
#endif
#ifndef _RTLOCALLIGHTS_H_
#include "scene/rtLocalLights.h"
#endif
#ifndef _RTHASHCACHE_H_
#include "scene/rtHashCache.h"
#endif

class SceneRenderState;
class RenderBinManager;

/// The path traced view.
///
/// While $RTPathTrace::enabled is on (RTPathTracePostFX), each frame of the
/// traced view (RTSceneManager::isTracedView), once the G-buffer is done:
///
///   trace     samplesPerFrame paths per pixel through the ray tracing
///             scene, added to the average so far (rtPathTraceC.hlsl)
///   demod     the average divided by the base colour, fireflies clamped
///   a-trous   up to four edge-aware blur steps, fewer as samples gather
///   resolve   the base colour back in, coverage in alpha
///
/// into the #rtPathTrace target, which RTPathTracePostFX lays over the scene
/// before tonemapping. The average restarts whenever what it saw could have
/// changed: the camera, its projection or lens, the view's size, the sun,
/// the lights, anything moving in the ray tracing scene, or the settings.
/// Skinned meshes animating start it over only with resetOnAnimation: an
/// idle character anywhere in the scene would otherwise keep it from ever
/// gathering, so by default animation blurs into the average instead. Once maxSamples are in, it stops tracing and keeps the
/// picture.
class RTPathTrace
{
public:
   /// @name Settings ($RTPathTrace::*)
   /// @{
   static bool smEnabled;
   static S32 smSamplesPerFrame;
   static S32 smMaxSamples;
   /// "full", "half" or "quarter": the resolution traced, upscaled to the
   /// view by the raster's depth, normals and texture detail.
   static const char* smResolution;
   /// With half or quarter: once the view holds still, trace one pixel of
   /// each 2x2 or 4x4 block a frame in turn at full resolution, so a still
   /// view reaches full detail; the upscaled picture shows (still gathering,
   /// one frame in four) until that one has stillSamples a pixel.
   static bool smRotate;
   /// "sobol" (Owen scrambled, the default) or "hash": the random numbers
   /// paths draw.
   static const char* smSampler;
   /// Keep the picture as the camera moves: reproject it along the raster's
   /// depth, each pixel's samples capped at moveHistory.
   static bool smReproject;
   static S32 smMoveHistory;
   static S32 smObjectHistory;
   /// While the water's waves move with the clock, the most samples a pixel on water keeps; 0: the
   /// water holds still while a still view gathers, moving on only with the camera.
   static S32 smWaterHistory;
   static S32 smCacheBounce;
   /// "off" or "hash": the radiance cache (RTHashCache), its update pass
   /// (sparse paths that add to it each frame) and the traced paths ending
   /// in it (scene/RADIANCE_CACHE.md).
   static const char* smCache;
   static S32 smCacheStride;    ///< The update pass traces one pixel of each block this size a side.
   static F32 smCacheFootprint; ///< Cells a path's cone covers before it ends in the cache.
   static S32 smCacheMinSamples;///< Samples a cell holds before paths end in it.
   static S32 smCacheStill;     ///< Frames still before the average starts over without the cache (0 never).
   /// Trace in passes: the camera rays, each bounce and its lighting, then the averages, the
   /// paths kept in a storage buffer between them (mPaths), instead of one
   /// kernel taking each path to its end.
   static bool smSplit;
   static F32 smCoverReach;     ///< Metres a diffuse first bounce ray meets ground cover (0 all the way).
   static S32 smStillFrames;    ///< Frames unchanged before rotating starts.
   static S32 smStillSamples;   ///< Samples a pixel the rotating picture has before it shows.
   static S32 smBounces;
   static S32 smDiffuseBounces;
   static S32 smGlossyBounces;
   static F32 smClamp;
   static bool smDenoise;
   static F32 smSunRadius;      ///< degrees
   static bool smWater;         ///< Trace water surfaces.
   static bool smFog;           ///< The scene's fog over what camera rays meet.
   static F32 smGodRays;        ///< Strength of the sun's light scattered by the air (0 off).
   static F32 smGodRaysEccentricity;
   static F32 smGodRaysDensity; ///< 0: the fog's.
   static F32 smGodRaysReach;
   static F32 smFoliage;            ///< Light leaves let through.
   static S32 smDebug;              ///< Shows one part of the first hit's shading.
   static S32 smLights;
   static F32 smFov;            ///< "perspective", vertical degrees
   static F32 smFisheyeFov;     ///< degrees
   static F32 smOrthoWidth;     ///< metres
   static F32 smAperture;       ///< lens radius, metres
   static F32 smFocus;          ///< metres, 0 auto
   static F32 smBlades;
   static F32 smBladeTurn;      ///< degrees
   static F32 smAnamorphic;
   static F32 smCatsEye;
   static F32 smEdgeWeight;
   static F32 smShutterAngle;   ///< degrees
   static bool smResetOnAnimation; ///< Skinned meshes animating start the average over.
   static S32 smCaptureSamples;    ///< While a video is captured, samples a pixel each frame waits for (0 none).
   /// @}

   static RTPathTrace* get();
   /// Video capture's listeners (captureSamples): hold a frame for its samples; start the next over.
   static void _onCaptureReady(bool& ready);
   static void _onCaptureAdvance();
   static void shutdown();

   bool wantsPathTrace(const SceneRenderState* state) const;
   /// Whether the picture is laid over this view's translucent bin (it is
   /// composited before the foliage bin, ahead of it): the bin then skips
   /// the translucent meshes the picture already has, and draws particles,
   /// ribbons and the like over it; with a lens other than the view's it
   /// draws nothing (none of it would line up).
   static bool coversTranslucentBin(const SceneRenderState* state, bool& viewLens);
   void reset() { mSamples = 0; mLastReset = 2; }

   U32 getSamples() const { return mRotShown ? mRotSamples : mSamples; }
   /// Why the average last started over: 0 the view, lens or settings, 1 the
   /// scene moved or animated, 2 a reset() or new targets.
   S32 getLastReset() const { return mLastReset; }
   bool shadersFailed() const { return mShadersFailed; }
   /// getPathTraceCacheStats(): "cells samples fresh slots updates", empty without the cache.
   String getCacheStats();

private:
   RTPathTrace();
   ~RTPathTrace();

   void _onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart);
   bool _onDeviceEvent(GFXDevice::GFXDeviceEventType evt);
   void _render(const SceneRenderState* state);
   bool _initShaders();
   /// @a size the view's, @a traced what is traced (smaller with
   /// smResolution half or quarter).
   bool _sizeTextures(const Point2I& size, const Point2I& traced);
   void _release();

   struct Pass
   {
      GFXShaderRef shader;
      GFXShaderConstBufferRef consts;
   };
   bool _initPass(Pass& pass, const char* shaderDataName);

   Pass mTrace;
   Pass mDemod;
   Pass mAtrous;
   Pass mResolve;
   Pass mUpscale;
   Pass mFill;
   Pass mReproject;
   Pass mBench;               ///< The camera rays alone, for timing (debug 9, 10).
   Pass mCamera;              ///< smSplit: the camera rays.
   Pass mBounce;              ///< smSplit: one bounce of every path.
   Pass mLight;               ///< smSplit: the sun and the lights at what a bounce met.
   Pass mFinish;              ///< smSplit: a sample's light into the averages.
   Pass mCacheUpdate;         ///< smCache "hash": paths that add to the radiance cache.
   RTHashCache mCache;
   U32 mCacheFrame = 0;       ///< Update passes run (picks each frame's pixels and samples).
   bool mCacheStill = false;  ///< The view held still: the average gathers without the cache.
   bool _cacheOn() const;
   GFXStorageBufferRef mPaths;   ///< smSplit: 8 float4 slots of mPathPixels each.
   U32 mPathPixels = 0;
   bool _sizePaths(U32 pixels);
   bool mShadersFailed;
   GFXStateBlockRef mSamplers;

   GFXTexHandle mAccum;       ///< The average (rgb) and its samples (a).
   GFXTexHandle mGuide;       ///< First hit: normal, distance.
   GFXTexHandle mAlbedo;      ///< First hit: base colour.
   GFXTexHandle mFilter[2];
   GFXTexHandle mOut;
   GFXTexHandle mCount;       ///< Each pixel's samples in the average; the raster's distance there.
   /// Last frame's set, which reprojection reads (swapped with the above).
   GFXTexHandle mPrevAccum, mPrevGuide, mPrevAlbedo, mPrevCount;
   MatrixF mPrevWorldToScreen = MatrixF(true);
   U32 mSampleBase = 0;       ///< Frames' samples traced since the average started (sample indices).

   NamedTexTarget mTarget;

   U32 mRenderedFrame;
   U32 mSamples;              ///< In the average.
   /// Rotating pixels (smRotate): their own full resolution set.
   GFXTexHandle mRotAccum, mRotGuide, mRotAlbedo, mRotFilter[2];
   U32 mRotateFrames = 0;     ///< Frames traced rotating since the average started.
   U32 mRotSamples = 0;       ///< The most any pixel of the rotating set has.
   U32 mStillFrames = 0;      ///< Frames the view has held still.
   F32 mWaterTime = -1.0f;        ///< The render time the water is traced at (s): moves on with the picture.
   bool mWaterTimeFollows = false; ///< The camera moved: the water's time follows the clock next frame.
   bool mWaterMoved = false;      ///< The water's time moved on this frame (waterHistory): its pixels keep few samples.
   /// An FFT ocean's waves at mWaterTime (the plane's own run at the
   /// clock's, which a held view would average flat).
   class WaterFFT* mWaterFFT = NULL;
   bool mRotShown = false;    ///< The rotating set's picture is the one shown.
   bool _sizeRotate(const Point2I& size);
   void _releaseRotate();
   /// The picture is shown once the scene had nothing left to build; till
   /// then the raster's view stays, so nothing near the camera pops in.
   bool mShowing = false;
   bool mWanted = false;      ///< The last frame wanted the path traced view (wantsPathTrace).
   S32 mLastReset;
   Vector<F32> mSignature;    ///< What the average saw; a change restarts it.
   MatrixF mPrevCamera;       ///< Last frame's, for motion blur.
   bool mPrevCameraValid;
   U32 mMorphSetChangesSeen = 0; ///< TSShapeInstance::smMorphSetChanges when last looked at.
   U32 mMorphRestartFrames = 0;  ///< Frames still to start over for: a morph set by script.
   bool mWasCapturing = false; ///< A video was being captured last frame (its first frame opens no shutter).
   /// While a video capture holds each frame for its samples: the camera of the frame captured
   /// before, where the shutter opens (the last frame rendered is this one, held).
   MatrixF mCaptureCamera = MatrixF(true);
   bool mCaptureCameraValid = false;


   RTLocalLights mLights;

   static RTPathTrace* smInstance;
};

#endif // _RTPATHTRACE_H_
