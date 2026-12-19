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
#include "scene/rtPathTrace.h"
#include "environment/weatherState.h"
#include "materials/materialManager.h"
#include "environment/river.h"

#include "scene/rtSceneManager.h"
#include "scene/rtMotion.h"
#include "scene/rtGI.h"
#include "ts/tsShapeInstance.h"
#include "scene/sceneRenderState.h"
#include "scene/sceneManager.h"
#include "environment/waterObject.h"
#include "environment/waterPlane.h"
#include "environment/waterFFT.h"
#include "T3D/objectTypes.h"
#include "core/util/tAlignedArray.h"
#include "renderInstance/renderPassManager.h"
#include "renderInstance/renderBinManager.h"
#include "renderInstance/renderProbeMgr.h"
#include "lighting/lightManager.h"
#include "lighting/lightInfo.h"
#include "materials/shaderData.h"
#include "postFx/postEffectManager.h"
#include "console/consoleTypes.h"
#include "console/sim.h"
#include "console/engineAPI.h"
#include "core/module.h"
#include "gfx/video/videoCapture.h"

bool RTPathTrace::smEnabled = false;
S32 RTPathTrace::smSamplesPerFrame = 1;
S32 RTPathTrace::smMaxSamples = 1024;
const char* RTPathTrace::smResolution = "full";
bool RTPathTrace::smRotate = true;
const char* RTPathTrace::smSampler = "sobol";
bool RTPathTrace::smReproject = true;
S32 RTPathTrace::smMoveHistory = 32;
S32 RTPathTrace::smObjectHistory = 8;
S32 RTPathTrace::smWaterHistory = 4;
S32 RTPathTrace::smCacheBounce = 0;
const char* RTPathTrace::smCache = "off";
S32 RTPathTrace::smCacheStride = 4;
F32 RTPathTrace::smCacheFootprint = 2.0f;
S32 RTPathTrace::smCacheMinSamples = 8;
S32 RTPathTrace::smCacheStill = 8;
bool RTPathTrace::smSplit = true;
F32 RTPathTrace::smCoverReach = 3.0f;
S32 RTPathTrace::smStillFrames = 8;
S32 RTPathTrace::smStillSamples = 8;
S32 RTPathTrace::smBounces = 6;
S32 RTPathTrace::smDiffuseBounces = 4;
S32 RTPathTrace::smGlossyBounces = 6;
F32 RTPathTrace::smClamp = 10.0f;
bool RTPathTrace::smDenoise = true;
F32 RTPathTrace::smSunRadius = 0.27f;
bool RTPathTrace::smWater = true;
bool RTPathTrace::smFog = true;
F32 RTPathTrace::smGodRays = 1.0f;
F32 RTPathTrace::smGodRaysEccentricity = 0.7f;
F32 RTPathTrace::smGodRaysDensity = 0.0f;
F32 RTPathTrace::smGodRaysReach = 1000.0f;
S32 RTPathTrace::smDebug = 0;
F32 RTPathTrace::smFoliage = 0.5f;
S32 RTPathTrace::smLights = 16;
F32 RTPathTrace::smFov = 60.0f;
F32 RTPathTrace::smFisheyeFov = 180.0f;
F32 RTPathTrace::smOrthoWidth = 50.0f;
F32 RTPathTrace::smAperture = 0.0f;
F32 RTPathTrace::smFocus = 0.0f;
F32 RTPathTrace::smBlades = 0.0f;
F32 RTPathTrace::smBladeTurn = 0.0f;
F32 RTPathTrace::smAnamorphic = 1.0f;
F32 RTPathTrace::smCatsEye = 0.0f;
F32 RTPathTrace::smEdgeWeight = 0.0f;
F32 RTPathTrace::smShutterAngle = 0.0f;
bool RTPathTrace::smResetOnAnimation = false;
S32 RTPathTrace::smCaptureSamples = 0;
RTPathTrace* RTPathTrace::smInstance = NULL;

GFX_ImplementTextureProfile( RTPathTraceTargetProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

MODULE_BEGIN( RTPathTrace )

   MODULE_INIT_AFTER( RTReflections )

   MODULE_INIT
   {
      struct Var { const char* name; S32 type; void* addr; const char* doc; };
      const Var vars[] = {
         { "$RTPathTrace::enabled", TypeBool, &RTPathTrace::smEnabled, "The path traced view (RTPathTracePostFX shows it).\n@ingroup Rendering" },
         { "$RTPathTrace::samplesPerFrame", TypeS32, &RTPathTrace::smSamplesPerFrame, "Paths traced per pixel each frame, added to the picture so far (1-64; 1 by default). More converges sooner but each frame costs more.\n@ingroup Rendering" },
         { "$RTPathTrace::resolution", TypeString, &RTPathTrace::smResolution, "The resolution traced: full, half (a quarter of the rays) or quarter (a sixteenth). Below full the picture is traced small and upscaled to the view along the raster's depth and normals, its texture detail taken from the raster's base colour where the two see the same surface: lighting a little softer, each sample far sooner.\n@ingroup Rendering" },
         { "$RTPathTrace::rotate", TypeBool, &RTPathTrace::smRotate, "With resolution half or quarter: once the view has held still for stillFrames, trace one pixel of each 2x2 or 4x4 block a frame, in turn, at full resolution, so the still view gathers to full detail (each pixel a sample every 4 or 16 frames); the upscaled picture shows (still gathering, one frame in four) until that one has stillSamples a pixel. Frames cost the same (true by default).\n@ingroup Rendering" },
         { "$RTPathTrace::stillFrames", TypeS32, &RTPathTrace::smStillFrames, "With rotate: frames the view holds still before rotating pixels start (8 by default).\n@ingroup Rendering" },
         { "$RTPathTrace::stillSamples", TypeS32, &RTPathTrace::smStillSamples, "With rotate: samples a pixel the full resolution picture gathers before it takes over from the upscaled one (8 by default).\n@ingroup Rendering" },
         { "$RTPathTrace::sampler", TypeString, &RTPathTrace::smSampler, "The random numbers paths draw: sobol (a Sobol sequence, Owen scrambled per pixel: each pixel's samples spread evenly, so noise falls faster as they gather) or hash (each independent). sobol by default.\n@ingroup Rendering" },
         { "$RTPathTrace::reproject", TypeBool, &RTPathTrace::smReproject, "Keep the picture as the camera moves: each pixel takes what last frame's picture had where its surface (the raster's depth) was, where the first hits match it, and gathers on from there; anything else that changes still starts over (true by default).\n@ingroup Rendering" },
         { "$RTPathTrace::moveHistory", TypeS32, &RTPathTrace::smMoveHistory, "With reproject: the most samples a pixel keeps when the camera moves, so new ones count and light doesn't trail behind (32 by default).\n@ingroup Rendering" },
         { "$RTPathTrace::cache", TypeString, &RTPathTrace::smCache, "The path tracer's radiance cache: \"off\" (the default) or \"hash\", a hash grid of the light reaching surfaces, which sparse paths add to each frame (cacheStride) and the traced paths end in past their first hit (cacheFootprint, cacheMinSamples): fewer rays for the same light, a little blur in it. Its cells: cacheSize, cacheScale, cacheAngle, cacheSamples, cacheStale. scene/RADIANCE_CACHE.md.\n@ingroup Rendering" },
         { "$RTPathTrace::cacheFootprint", TypeF32, &RTPathTrace::smCacheFootprint, "With cache \"hash\": a path takes its diffuse light from the cache only where its cone has grown this many cells wide (2 by default). Higher traces more of the light near corners and contact, where a cell would leak; lower ends paths sooner.\n@ingroup Rendering" },
         { "$RTPathTrace::cacheStill", TypeS32, &RTPathTrace::smCacheStill, "With cache \"hash\": once the view has held still this many frames, its average starts over without the cache and gathers to the true picture, the cache's update paths pausing till the view changes again (8 by default). The cache's light is a little blurred and biased, and samples gathered with it never wash that out. 0 keeps the cache on a still view (faster to settle, not exact).\n@ingroup Rendering" },
         { "$RTPathTrace::cacheMinSamples", TypeS32, &RTPathTrace::smCacheMinSamples, "With cache \"hash\": samples a cell's average holds before paths end in it (8 by default); till then they trace on.\n@ingroup Rendering" },
         { "$RTPathTrace::cacheStride", TypeS32, &RTPathTrace::smCacheStride, "The radiance cache's update paths: one from a pixel of each block this many traced pixels a side, a different one each frame (1-16; 4 by default, one pixel in 16).\n@ingroup Rendering" },
         { "$RTPathTrace::cacheBounce", TypeS32, &RTPathTrace::smCacheBounce, "From this bounce on (1: where the first bounce lands), a path's diffuse light comes from the GI volume's probes and only its glossy lobe goes on; 0 traces every bounce.\n@ingroup Rendering" },
         { "$RTPathTrace::coverReach", TypeF32, &RTPathTrace::smCoverReach, "Metres along a diffuse first bounce ray within which it meets ground cover; past them it goes on without (0: all the way; 3 by default). Glossy rays see all of it; later bounces none.\n@ingroup Rendering" },
         { "$RTPathTrace::split", TypeBool, &RTPathTrace::smSplit, "Trace in passes: every pixel's camera ray, then each bounce of every path and its lighting by the sun and the lights, then the averages, the paths kept in a buffer between them. Each pass holds less, so more threads run at once than in the one kernel that takes each path to its end (true by default).\n@ingroup Rendering" },
         { "$RTPathTrace::waterHistory", TypeS32, &RTPathTrace::smWaterHistory, "The waves move with the clock, and a pixel on water keeps at most this many samples, so the water stays in motion while the rest of a still view gathers (4 by default). 0: the water holds still while a still view gathers (sharp, but it moves only when the camera does).\n@ingroup Rendering" },
         { "$RTPathTrace::objectHistory", TypeS32, &RTPathTrace::smObjectHistory, "With reproject: the most samples a pixel keeps near something else that moved, or in its shadow from the sun, so its shadow and light catch up soon (8 by default).\n@ingroup Rendering" },
         { "$RTPathTrace::maxSamples", TypeS32, &RTPathTrace::smMaxSamples, "Paths per pixel at which the path traced view stops.\n@ingroup Rendering" },
         { "$RTPathTrace::bounces", TypeS32, &RTPathTrace::smBounces, "The most bounces a path makes in all, diffuse and glossy together (0-32; 6 by default). 0 shows only direct light.\n@ingroup Rendering" },
         { "$RTPathTrace::diffuseBounces", TypeS32, &RTPathTrace::smDiffuseBounces, "The most diffuse (matte) bounces a path makes, within $RTPathTrace::bounces (0-32; 4 by default).\n@ingroup Rendering" },
         { "$RTPathTrace::glossyBounces", TypeS32, &RTPathTrace::smGlossyBounces, "The most glossy (shiny) bounces a path makes, within $RTPathTrace::bounces (0-32; 6 by default).\n@ingroup Rendering" },
         { "$RTPathTrace::clamp", TypeF32, &RTPathTrace::smClamp, "Brightest light a path finds after its first bounce (0 no limit).\n@ingroup Rendering" },
         { "$RTPathTrace::denoise", TypeBool, &RTPathTrace::smDenoise, "Blur the path traced view while its samples are few.\n@ingroup Rendering" },
         { "$RTPathTrace::sunRadius", TypeF32, &RTPathTrace::smSunRadius, "The sun's radius in degrees, for soft shadows.\n@ingroup Rendering" },
         { "$RTPathTrace::water", TypeBool, &RTPathTrace::smWater, "Trace water surfaces (WaterPlane, WaterBlock): they reflect, refract and colour what is under them by their baseColor and waterFogDensity.\n@ingroup Rendering" },
         { "$RTPathTrace::fog", TypeBool, &RTPathTrace::smFog, "Lay the scene's fog (the level's fogDensity, fogDensityOffset, fogAtmosphereHeight and fogColor) over what the camera's rays meet, as the raster's fog pass does.\n@ingroup Rendering" },
         { "$RTPathTrace::godRays", TypeF32, &RTPathTrace::smGodRays, "God rays: sunlight the air scatters toward the camera where the sun reaches it, traced (shafts through trees, shadows in haze); their strength, 0 off (1 by default). Under water, the water scatters.\n@ingroup Rendering" },
         { "$RTPathTrace::godRaysEccentricity", TypeF32, &RTPathTrace::smGodRaysEccentricity, "How much of the air's scattering goes forward (Henyey-Greenstein g, -1 to 1; 0.7 by default): higher, the shafts brighten looking toward the sun.\n@ingroup Rendering" },
         { "$RTPathTrace::godRaysDensity", TypeF32, &RTPathTrace::smGodRaysDensity, "The air's scattering per metre for god rays; 0 (the default) takes the level's fog density.\n@ingroup Rendering" },
         { "$RTPathTrace::foliage", TypeF32, &RTPathTrace::smFoliage, "Light leaves and grass (alpha-tested and blended surfaces) let through to their other side, as a share of what they reflect diffusely (0-1; 0.5 by default): the glow under a canopy and of backlit leaves. 0 makes them opaque cards.\n@ingroup Rendering" },
         { "$RTPathTrace::debug", TypeS32, &RTPathTrace::smDebug, "Show one part of the first hit's shading instead of the picture: 1 sun light on grey (light and shadow), 2 sun shadow alone, 3 local lights on grey, 4 albedo, 5 shading normal, 6 ambient occlusion; for timing, 9 the camera rays alone (a small kernel, cut-outs tested), 10 the same with every triangle opaque; with cache \"hash\", the radiance cache at the first hit: 11 its cells, a colour each, 12 the light paths would take from it (black: none yet), 13 the samples each cell holds (dark: under cacheMinSamples, then blue to red at cacheSamples). 0 (the default) off.\n@ingroup Rendering" },
         { "$RTPathTrace::godRaysReach", TypeF32, &RTPathTrace::smGodRaysReach, "How far along a camera ray god rays gather, in metres (1000 by default).\n@ingroup Rendering" },
         { "$RTPathTrace::lights", TypeS32, &RTPathTrace::smLights, "Point and spot lights, nearest the camera first (0-32).\n@ingroup Rendering" },
         { "$RTPathTrace::fov", TypeF32, &RTPathTrace::smFov, "Vertical field of view, degrees, for the \"perspective\" projection.\n@ingroup Rendering" },
         { "$RTPathTrace::fisheyeFov", TypeF32, &RTPathTrace::smFisheyeFov, "Degrees across the circle of the \"fisheye\" projection: 180 by default, a hemisphere.\n@ingroup Rendering" },
         { "$RTPathTrace::orthoWidth", TypeF32, &RTPathTrace::smOrthoWidth, "Metres the \"orthographic\" projection shows across the view. 50 by default.\n@ingroup Rendering" },
         { "$RTPathTrace::aperture", TypeF32, &RTPathTrace::smAperture, "Lens radius, metres (0 sharp throughout).\n@ingroup Rendering" },
         { "$RTPathTrace::focus", TypeF32, &RTPathTrace::smFocus, "Focus distance, metres (0 what the view's middle sees).\n@ingroup Rendering" },
         { "$RTPathTrace::blades", TypeF32, &RTPathTrace::smBlades, "How many blades the lens aperture has, which shapes the out-of-focus highlights into that polygon; under 3 (the default, 0) a round aperture.\n@ingroup Rendering" },
         { "$RTPathTrace::bladeTurn", TypeF32, &RTPathTrace::smBladeTurn, "How far the aperture's blade polygon is turned, in degrees. 0 by default.\n@ingroup Rendering" },
         { "$RTPathTrace::anamorphic", TypeF32, &RTPathTrace::smAnamorphic, "Anamorphic squeeze of the aperture: above 1 out-of-focus highlights are narrowed sideways into tall ovals, as through an anamorphic lens (0.1-10; 1 by default, none).\n@ingroup Rendering" },
         { "$RTPathTrace::catsEye", TypeF32, &RTPathTrace::smCatsEye, "0-1: bokeh clipped by the barrel toward the view's edges.\n@ingroup Rendering" },
         { "$RTPathTrace::edgeWeight", TypeF32, &RTPathTrace::smEdgeWeight, "-1 soft edged bokeh, 0 even, 1 bright rimmed.\n@ingroup Rendering" },
         { "$RTPathTrace::shutterAngle", TypeF32, &RTPathTrace::smShutterAngle, "Motion blur, degrees of a frame (0 none).\n@ingroup Rendering" },
         { "$RTPathTrace::resetOnAnimation", TypeBool, &RTPathTrace::smResetOnAnimation, "Start the path traced view over whenever a skinned mesh in the ray tracing scene animates (off: animation blurs into it).\n@ingroup Rendering" },
         { "$RTPathTrace::captureSamples", TypeS32, &RTPathTrace::smCaptureSamples, "While a video is captured (startVideoCapture) with the path traced view on: each frame starts over and holds, game time standing still, until every pixel has this many samples (or maxSamples), then is captured, so a slow trace still makes a smooth video at its frame rate. With shutterAngle, motion blur spans from the frame captured before. 0 (the default): frames are captured as they come.\n@ingroup Rendering" },
      };
      for (U32 i = 0; i < sizeof(vars) / sizeof(vars[0]); i++)
         Con::addVariable(vars[i].name, vars[i].type, vars[i].addr, vars[i].doc);
      RTPathTrace::get();
      VideoCapture::getFrameReadySignal().notify(&RTPathTrace::_onCaptureReady);
      VideoCapture::getFrameAdvanceSignal().notify(&RTPathTrace::_onCaptureAdvance);
   }

   MODULE_SHUTDOWN
   {
      VideoCapture::getFrameReadySignal().remove(&RTPathTrace::_onCaptureReady);
      VideoCapture::getFrameAdvanceSignal().remove(&RTPathTrace::_onCaptureAdvance);
      RTPathTrace::shutdown();
   }

MODULE_END;

String RTPathTrace::getCacheStats()
{
   U32 cells, samples, fresh;
   if (!mCache.isReady() || !mCache.getStats(cells, samples, fresh))
      return String();
   return String::ToString("%u %u %u %u %u", cells, samples, fresh, mCache.getCells(), mCacheFrame);
}

bool RTPathTrace::_cacheOn() const
{
   return mCacheUpdate.shader && dStricmp(smCache, "hash") == 0;
}

RTPathTrace* RTPathTrace::get()
{
   if (!smInstance)
      smInstance = new RTPathTrace();
   return smInstance;
}

void RTPathTrace::shutdown()
{
   SAFE_DELETE(smInstance);
}

RTPathTrace::RTPathTrace()
   : mShadersFailed(false),
     mRenderedFrame(U32_MAX),
     mSamples(0),
     mLastReset(2),
     mPrevCamera(true),
     mPrevCameraValid(false)
{
   mTarget.registerWithName("rtPathTrace");
   RenderPassManager::getRenderBinSignal().notify(this, &RTPathTrace::_onBin);
   GFXDevice::getDeviceEventSignal().notify(this, &RTPathTrace::_onDeviceEvent);
}

RTPathTrace::~RTPathTrace()
{
   RenderPassManager::getRenderBinSignal().remove(this, &RTPathTrace::_onBin);
   GFXDevice::getDeviceEventSignal().remove(this, &RTPathTrace::_onDeviceEvent);
   _release();
   mTarget.unregister();
}

void RTPathTrace::_release()
{
   SAFE_DELETE(mWaterFFT);
   mTarget.setTexture(NULL);
   mAccum = mGuide = mAlbedo = mOut = mCount = NULL;
   mPrevAccum = mPrevGuide = mPrevAlbedo = mPrevCount = NULL;
   mFilter[0] = mFilter[1] = NULL;
   _releaseRotate();
   mTrace = mDemod = mAtrous = mResolve = mUpscale = mFill = mReproject = mBench = Pass();
   mCamera = mBounce = mLight = mFinish = Pass();
   mCacheUpdate = Pass();
   mCache.release();
   mSamplers = NULL;
   mPaths = NULL;
   mPathPixels = 0;
   mShadersFailed = false;
   mSamples = 0;
}

bool RTPathTrace::_onDeviceEvent(GFXDevice::GFXDeviceEventType evt)
{
   if (evt == GFXDevice::deDestroy)
      _release();
   return true;
}

// A captured video's frame waits for captureSamples while the path traced view is up and tracing.
void RTPathTrace::_onCaptureReady(bool& ready)
{
   RTPathTrace* pt = smInstance;
   if (smCaptureSamples <= 0 || !pt || !smEnabled || !pt->mWanted || pt->mShadersFailed ||
       !RTSceneManager::isActive())
      return;
   // Not traced in the last few frames (the effect is off, or the view went away): don't wait on it.
   if (RTSceneManager::get()->getFrame() - pt->mRenderedFrame > 4)
      return;
   // Still the raster while the scene's acceleration structures settle, or structures yet to
   // build (an object come into range): wait, so nothing pops in on the film.
   if (!pt->mShowing || !RTSceneManager::get()->isSettled())
   {
      ready = false;
      return;
   }
   const U32 want = (U32)(smMaxSamples > 0 ? getMin(smCaptureSamples, smMaxSamples) : smCaptureSamples);
   if (pt->getSamples() < want)
      ready = false;
}

// The next frame starts its average over; its shutter opens at the camera of the one just captured.
void RTPathTrace::_onCaptureAdvance()
{
   RTPathTrace* pt = smInstance;
   if (smCaptureSamples <= 0 || !pt)
      return;
   pt->mCaptureCamera = pt->mPrevCamera;
   pt->mCaptureCameraValid = pt->mPrevCameraValid;
   pt->reset();
}

bool RTPathTrace::wantsPathTrace(const SceneRenderState* state) const
{
   if (!smEnabled || mShadersFailed || !RTSceneManager::isActive() || !GFX->supportsCompute())
      return false;
   const GFXDevice::RayTracingCaps& caps = GFX->getRayTracingCaps();
   return caps.rayQuery && caps.bufferDeviceAddress && caps.int64 && caps.bindless &&
          RTSceneManager::get()->isTracedView(state);
}

bool RTPathTrace::coversTranslucentBin(const SceneRenderState* state, bool& viewLens)
{
   viewLens = true;
   if (!smEnabled || !state->isDiffusePass() || !get()->wantsPathTrace(state) || !get()->mShowing)
      return false;
   viewLens = dStricmp(Con::getVariable("$RTPathTrace::projection"), "view") == 0 ||
              !Con::getVariable("$RTPathTrace::projection")[0];
   return true;
}

void RTPathTrace::_onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart)
{
   if (isBinStart || !state->isDiffusePass())
      return;
   const char* name = bin->getName();
   if (!name || dStricmp(name, "AL_DeferredBin") != 0)
      return;
   if (mRenderedFrame == RTSceneManager::get()->getFrame())
      return;
   mWanted = wantsPathTrace(state);
   if (!mWanted)
   {
      mTarget.setTexture(NULL);
      mShowing = false;
      mSamples = 0;
      mPrevCameraValid = false;
      return;
   }
   _render(state);
}

bool RTPathTrace::_initPass(Pass& pass, const char* shaderDataName)
{
   ShaderData* data = NULL;
   if (!Sim::findObject(shaderDataName, data))
   {
      Con::errorf("RTPathTrace - shader data '%s' not found", shaderDataName);
      return false;
   }
   pass.shader = data->getShader();
   if (!pass.shader || !pass.shader->isComputeShader())
   {
      Con::errorf("RTPathTrace - '%s' didn't compile as a compute shader", shaderDataName);
      pass.shader = NULL;
      return false;
   }
   pass.consts = pass.shader->allocConstBuffer();
   return pass.consts.isValid();
}

bool RTPathTrace::_initShaders()
{
   if (mTrace.shader)
      return true;
   if (mShadersFailed)
      return false;
   if (_initPass(mTrace, "RTPathTraceShader") &&
       _initPass(mDemod, "RTPathTraceDemodShader") &&
       _initPass(mAtrous, "RTPathTraceAtrousShader") &&
       _initPass(mResolve, "RTPathTraceResolveShader") &&
       _initPass(mUpscale, "RTPathTraceUpscaleShader") &&
       _initPass(mFill, "RTPathTraceFillShader") &&
       _initPass(mReproject, "RTPathTraceReprojectShader"))
   {
      // Optional: the path tracer runs without it.
      if (!_initPass(mBench, "RTPathTraceBenchShader"))
         mBench = Pass();
      // Optional too: without them it traces in one kernel.
      if (!_initPass(mCamera, "RTPathTraceCameraShader") || !_initPass(mBounce, "RTPathTraceBounceShader") ||
          !_initPass(mLight, "RTPathTraceLightShader") || !_initPass(mFinish, "RTPathTraceFinishShader"))
         mCamera = mBounce = mLight = mFinish = Pass();
      // Optional: without it, no radiance cache.
      if (!_initPass(mCacheUpdate, "RTPathTraceCacheUpdateShader"))
         mCacheUpdate = Pass();
      // s0 material textures, s2 the skylight's cubemap.
      GFXStateBlockDesc desc;
      desc.samplersDefined = true;
      desc.samplers[0] = GFXSamplerStateDesc::getWrapLinear();
      desc.samplers[1] = GFXSamplerStateDesc::getClampPoint();
      desc.samplers[2] = GFXSamplerStateDesc::getClampLinear();
      desc.samplers[3] = GFXSamplerStateDesc::getClampLinear();
      mSamplers = GFX->createStateBlock(desc);
      return true;
   }
   mTrace = mDemod = mAtrous = mResolve = mUpscale = mFill = mReproject = mBench = Pass();
   mCamera = mBounce = mLight = mFinish = Pass();
   mCacheUpdate = Pass();
   mShadersFailed = true;
   return false;
}

bool RTPathTrace::_sizePaths(U32 pixels)
{
   if (mPaths && mPathPixels == pixels)
      return true;
   mPaths = NULL;
   mPathPixels = 0;
   // Every path's state and light record, which each sample's camera pass
   // writes before they are read.
   mPaths = GFX->createStorageBuffer(NULL, pixels * 8 * 16);
   if (!mPaths)
      return false;
   mPathPixels = pixels;
   return true;
}

void RTPathTrace::_releaseRotate()
{
   mRotAccum = mRotGuide = mRotAlbedo = mRotFilter[0] = mRotFilter[1] = NULL;
   mRotateFrames = mRotSamples = 0;
   mRotShown = false;
}

bool RTPathTrace::_sizeRotate(const Point2I& size)
{
   if (mRotAccum && mRotAccum.getWidthHeight() == size)
      return true;
   mRotateFrames = mRotSamples = 0;
   mRotShown = false;
   const char* desc = "RTPathTrace";
   const GFXFormat half4 = GFXFormatR16G16B16A16F;
   const GFXFormat float4 = GFXFormatR32G32B32A32F;
   bool ok = mRotAccum.set(size.x, size.y, float4, &RTPathTraceTargetProfile, desc);
   ok = ok && mRotGuide.set(size.x, size.y, float4, &RTPathTraceTargetProfile, desc);
   ok = ok && mRotAlbedo.set(size.x, size.y, half4, &RTPathTraceTargetProfile, desc);
   ok = ok && mRotFilter[0].set(size.x, size.y, half4, &RTPathTraceTargetProfile, desc);
   ok = ok && mRotFilter[1].set(size.x, size.y, half4, &RTPathTraceTargetProfile, desc);
   if (!ok)
   {
      Con::errorf("RTPathTrace - couldn't create its %dx%d rotating targets", size.x, size.y);
      _releaseRotate();
   }
   return ok;
}

bool RTPathTrace::_sizeTextures(const Point2I& size, const Point2I& traced)
{
   if (mAccum && mAccum.getWidthHeight() == traced && mOut && mOut.getWidthHeight() == size)
      return true;
   mSamples = 0;
   const char* desc = "RTPathTrace";
   const GFXFormat half4 = GFXFormatR16G16B16A16F;
   const GFXFormat float4 = GFXFormatR32G32B32A32F;
   bool ok = mAccum.set(traced.x, traced.y, float4, &RTPathTraceTargetProfile, desc);
   ok = ok && mGuide.set(traced.x, traced.y, float4, &RTPathTraceTargetProfile, desc);
   ok = ok && mAlbedo.set(traced.x, traced.y, half4, &RTPathTraceTargetProfile, desc);
   ok = ok && mFilter[0].set(traced.x, traced.y, half4, &RTPathTraceTargetProfile, desc);
   ok = ok && mFilter[1].set(traced.x, traced.y, half4, &RTPathTraceTargetProfile, desc);
   ok = ok && mOut.set(size.x, size.y, half4, &RTPathTraceTargetProfile, desc);
   ok = ok && mCount.set(traced.x, traced.y, float4, &RTPathTraceTargetProfile, desc);
   ok = ok && mPrevAccum.set(traced.x, traced.y, float4, &RTPathTraceTargetProfile, desc);
   ok = ok && mPrevGuide.set(traced.x, traced.y, float4, &RTPathTraceTargetProfile, desc);
   ok = ok && mPrevAlbedo.set(traced.x, traced.y, half4, &RTPathTraceTargetProfile, desc);
   ok = ok && mPrevCount.set(traced.x, traced.y, float4, &RTPathTraceTargetProfile, desc);
   if (!ok)
   {
      Con::errorf("RTPathTrace - couldn't create its %dx%d targets", size.x, size.y);
      mAccum = NULL;
   }
   return ok;
}

static void setMatrix(GFXShader* shader, GFXShaderConstBuffer* c, const char* name, const MatrixF& m)
{
   GFXShaderConstHandle* h = shader->getShaderConstHandle(name);
   if (h->isValid())
      c->set(h, m, h->getType());
}

static S32 lookup(const char* value, const char* const* names, S32 count, S32 fallback)
{
   for (S32 i = 0; i < count; i++)
      if (dStricmp(value, names[i]) == 0)
         return i;
   return fallback;
}

static void setView(GFXShader* shader, GFXShaderConstBuffer* c, const Point2I& size, const Point4F& viewport)
{
   c->setSafe(shader->getShaderConstHandle("$targetSize"), Point2F(size.x, size.y));
   c->setSafe(shader->getShaderConstHandle("$viewport"), viewport);
}

void RTPathTrace::_render(const SceneRenderState* state)
{
   PROFILE_SCOPE(RTPathTrace_render);

   NamedTexTarget* deferredTarget = NamedTexTarget::find("deferred");
   GFXTextureObject* deferred = deferredTarget ? deferredTarget->getTexture() : NULL;
   if (!deferred || !_initShaders())
      return;
   const Point2I size(deferred->getWidth(), deferred->getHeight());
   // Traced at full, half or quarter resolution; below full, upscaled, or
   // once still (smRotate) one pixel of each block a frame at full.
   const S32 scale = !dStricmp(smResolution, "quarter") ? 4 : !dStricmp(smResolution, "half") ? 2 : 1;
   const bool autoRotate = smRotate && scale > 1;
   if (!autoRotate && mRotAccum)
      _releaseRotate();
   const Point2I lowTraced((size.x + scale - 1) / scale, (size.y + scale - 1) / scale);
   if (!_sizeTextures(size, lowTraced))
      return;
   RectI viewport = deferredTarget->getViewport();
   if (!viewport.isValidRect())
      viewport.set(0, 0, size.x, size.y);
   viewport.intersect(RectI(0, 0, size.x, size.y));
   const Point4F fullViewportParam(viewport.point.x, viewport.point.y, viewport.extent.x, viewport.extent.y);
   // The upscaled picture's traced view: the view's rect scaled down.
   const Point4F lowViewportParam(F32(viewport.point.x / scale), F32(viewport.point.y / scale),
                                  F32(getMax((viewport.extent.x + scale - 1) / scale, 1)),
                                  F32(getMax((viewport.extent.y + scale - 1) / scale, 1)));

   const PFXFrameState& frameState = PFXMGR->getFrameState();
   MatrixF cameraToWorld = frameState.worldToCamera;
   cameraToWorld.inverse();
   MatrixF screenToCamera = frameState.cameraToScreen;
   screenToCamera.fullInverse();
   const Point3F eye = cameraToWorld.getPosition();
   Point3F forward = cameraToWorld.getForwardVector();
   forward.normalizeSafe();
   const Point2F nearFar(state->getNearPlane(), state->getFarPlane());
   const Frustum& frustum = state->getCameraFrustum();
   const F32 viewSpread = (frustum.getNearTop() - frustum.getNearBottom()) / getMax(frustum.getNearDist(), 0.0001f);

   const F32 lightReach = 64.0f;
   const U32 lightCount = mLights.gather(state, eye, Box3F(eye - Point3F(lightReach, lightReach, lightReach),
                                                         eye + Point3F(lightReach, lightReach, lightReach)),
                                         mClamp(smLights, 0, 32));

   // Water: not in the ray tracing scene (the raster draws it over the top),
   // so the shader meets its flat surface itself. Planes are endless; blocks
   // end at their boxes. The nearest few.
   const U32 MaxWater = 4;
   AlignedArray<Point4F> waterBox(MaxWater, sizeof(Point4F));
   AlignedArray<Point4F> waterSurf(MaxWater, sizeof(Point4F));
   AlignedArray<Point4F> waterColor(MaxWater, sizeof(Point4F));
   AlignedArray<Point4F> waterOptics(MaxWater, sizeof(Point4F));
   // Rivers aren't flat: their slices' left and right edges, down each one
   // (first slice, count, lowest and highest z of its box).
   const U32 MaxRiverSlices = 128;
   AlignedArray<Point4F> waterRiver(MaxWater, sizeof(Point4F));
   AlignedArray<Point4F> riverLeft(MaxRiverSlices, sizeof(Point4F));
   AlignedArray<Point4F> riverRight(MaxRiverSlices, sizeof(Point4F));
   U32 riverSlices = 0;
   GFXTexHandle waterGradient[MaxWater];
   // Ripples, as the raster's water shader lays its normal map (three
   // layers), frozen at time 0: rotation, and texture scale and strength.
   AlignedArray<Point4F> rippleMat(MaxWater * 3, sizeof(Point4F));
   AlignedArray<Point4F> rippleScale(MaxWater * 3, sizeof(Point4F));
   GFXTexHandle rippleTex[MaxWater];
   // Foam near the shore, as it lays it: two layers' texture scales, and
   // (opacity, max depth, ambient lerp, ripple influence).
   AlignedArray<Point4F> foamScale(MaxWater, sizeof(Point4F));
   // How far each ripple layer and foam layer has scrolled, as the raster's
   // water moves them, by render time (which holds still while a captured
   // frame waits for its samples). The time moves on only when the picture
   // does: a new average (each captured frame's), or the camera moving. A
   // view held still averages one moment of the water, so it comes out sharp
   // rather than the ripples smeared flat over the seconds it gathers.
   AlignedArray<Point4F> rippleShift(MaxWater * 3, sizeof(Point4F));
   // An FFT ocean's cascade sizes (x 0: none); its slopes take the ripple slot.
   AlignedArray<Point4F> waterFFT(MaxWater, sizeof(Point4F));
   AlignedArray<Point4F> foamShift(MaxWater, sizeof(Point4F));
   // With waterHistory the water moves on every frame (render time holds
   // still while a captured frame gathers, so a movie's frame still averages
   // one moment), its pixels' history kept short instead.
   const F32 prevWaterTime = mWaterTime;
   if (smWaterHistory > 0 || mSamples == 0 || mWaterTimeFollows || mWaterTime < 0.0f)
      mWaterTime = (F32)Sim::getRenderTime() / 1000.0f;
   mWaterMoved = smWaterHistory > 0 && prevWaterTime >= 0.0f && mWaterTime != prevWaterTime;
   const F32 waterTime = mWaterTime;
   S32 fftSlot = -1;
   AlignedArray<Point4F> foamParams(MaxWater, sizeof(Point4F));
   AlignedArray<Point4F> waterSpec(MaxWater, sizeof(Point4F));
   GFXTexHandle foamTex[MaxWater];
   U32 waterCount = 0;
   if (smWater)
   {
      Vector<SceneObject*> waters;
      state->getSceneManager()->getContainer()->findObjectList(WaterObjectType, &waters);
      Vector<F32> dist;
      for (U32 i = 0; i < waters.size(); i++)
      {
         WaterObject* w = dynamic_cast<WaterObject*>(waters[i]);
         if (!w || w->isHidden() || !w->isClientObject())
            continue;
         const bool endless = dynamic_cast<WaterPlane*>(w) != NULL;
         const Box3F& b = w->getWorldBox();
         const F32 d = endless ? 0.0f : b.getDistanceToPoint(eye);
         // Keep the nearest: replace the farthest held once full.
         U32 slot = waterCount;
         if (waterCount == MaxWater)
         {
            slot = 0;
            for (U32 k = 1; k < MaxWater; k++)
               if (dist[k] > dist[slot])
                  slot = k;
            if (dist[slot] <= d)
               continue;
         }
         else
         {
            waterCount++;
            dist.push_back(0.0f);
         }
         dist[slot] = d;
         const F32 big = 1.0e7f;
         waterBox[slot] = endless ? Point4F(-big, -big, big, big) : Point4F(b.minExtents.x, b.minExtents.y,
                                                                          b.maxExtents.x, b.maxExtents.y);
         const WaterFogData& fog = w->getWaterFogData();
         waterSurf[slot] = Point4F(w->getPosition().z, fog.density, fog.densityOffset, w->getReflectivity());
         const LinearColorF c = LinearColorF(fog.color);
         waterGradient[slot] = w->getDepthGradient();
         waterColor[slot] = Point4F(c.red, c.green, c.blue, waterGradient[slot].isValid() ? 1.0f : 0.0f);
         waterOptics[slot] = Point4F(w->getFresnelBias(), w->getFresnelPower(),
                                     getMax(w->getDepthGradientMax(), 0.01f), 0.0f);
         waterRiver[slot] = Point4F(0, 0, b.minExtents.z, b.maxExtents.z);
         rippleTex[slot] = w->getRippleTex();
         waterOptics[slot].w = rippleTex[slot].isValid() ? w->getOverallRippleMagnitude() : 0.0f;
         foamTex[slot] = w->getFoamTexture();
         foamParams[slot] = w->getFoamParams();
         waterSpec[slot] = w->getSpecularParams();
         if (!foamTex[slot].isValid())
            foamParams[slot].x = 0.0f;
         {
            const Point2F f0 = w->getFoamTexScale(0), f1 = w->getFoamTexScale(1);
            foamScale[slot] = Point4F(f0.x > 0.0f ? 1.0f / f0.x : 0.0f, f0.y > 0.0f ? 1.0f / f0.y : 0.0f,
                                      f1.x > 0.0f ? 1.0f / f1.x : 0.0f, f1.y > 0.0f ? 1.0f / f1.y : 0.0f);
            const Point2F d0 = w->getFoamDir(0) * (w->getFoamSpeed(0) * waterTime);
            const Point2F d1 = w->getFoamDir(1) * (w->getFoamSpeed(1) * waterTime);
            foamShift[slot] = Point4F(d0.x, d0.y, d1.x, d1.y);
         }
         for (U32 l = 0; l < 3; l++)
         {
            const Point2F dir = w->getRippleDir(l);
            // The raster scrolls against the ripple's direction (waterV: -rippleDir).
            const Point2F shift = dir * (-w->getRippleSpeed(l) * waterTime);
            rippleShift[slot * 3 + l] = Point4F(shift.x, shift.y, 0.0f, 0.0f);
            const F32 angle = mAtan2(dir.x, -dir.y);
            rippleMat[slot * 3 + l] = Point4F(mCos(angle), mSin(angle), -mSin(angle), mCos(angle));
            const Point2F size = w->getRippleTexScale(l);
            rippleScale[slot * 3 + l] = Point4F(size.x > 0.0f ? 1.0f / size.x : 0.0f, size.y > 0.0f ? 1.0f / size.y : 0.0f,
                                                w->getRippleMagnitude(l), 0.0f);
         }
         // An FFT ocean (one: the first found) at the water's time.
         if (slot == fftSlot)
            fftSlot = -1;
         waterFFT[slot] = Point4F(0, 0, 0, 0);
         if (WaterPlane* plane = dynamic_cast<WaterPlane*>(w))
            if (const WaterFFT::Settings* fs = plane->getFFTSettings())
               if (fftSlot < 0)
               {
                  if (!mWaterFFT)
                     mWaterFFT = new WaterFFT;
                  if (mWaterFFT->update(*fs, waterTime))
                  {
                     fftSlot = slot;
                     rippleTex[slot] = mWaterFFT->getSlopeAtlas();
                     waterOptics[slot].w = 1.0f;
                     waterFFT[slot] = fs->patchSizes;
                  }
               }
         if (River* river = dynamic_cast<River*>(w))
         {
            // Every slice that fits (every few on a long river, the last kept).
            const RiverSliceVector& slices = river->getSlices();
            const U32 room = MaxRiverSlices - riverSlices;
            if (slices.size() >= 2 && room >= 2)
            {
               const U32 step = (slices.size() + room - 2) / (room - 1);
               const U32 first = riverSlices;
               for (U32 k = 0; k < slices.size(); k += step)
               {
                  riverLeft[riverSlices] = Point4F(slices[k].p0.x, slices[k].p0.y, slices[k].p0.z, slices[k].depth);
                  riverRight[riverSlices++] = Point4F(slices[k].p2.x, slices[k].p2.y, slices[k].p2.z, 0.0f);
               }
               if ((slices.size() - 1) % step != 0)
               {
                  const RiverSlice& last = slices.last();
                  riverLeft[riverSlices] = Point4F(last.p0.x, last.p0.y, last.p0.z, last.depth);
                  riverRight[riverSlices++] = Point4F(last.p2.x, last.p2.y, last.p2.z, 0.0f);
               }
               waterRiver[slot].x = (F32)first;
               waterRiver[slot].y = (F32)(riverSlices - first);
            }
         }
      }
   }

   // The scene's fog, as the raster's fog pass lays it over what the view sees.
   const FogData& fogData = state->getSceneManager()->getFogData();
   const Point4F fog(smFog ? fogData.density : 0.0f, fogData.densityOffset,
                     mIsZero(fogData.atmosphereHeight) ? 0.0f : 1.0f / fogData.atmosphereHeight, 0.0f);
   const Point3F fogColor(fogData.color.red, fogData.color.green, fogData.color.blue);
   const Point4F godRays(getMax(smGodRays, 0.0f), mClampF(smGodRaysEccentricity, -0.99f, 0.99f),
                         getMax(smGodRaysDensity, 0.0f), getMax(smGodRaysReach, 0.0f));

   LightInfo* sun = LIGHTMGR ? LIGHTMGR->getSpecialLight(LightManager::slSunLightType) : NULL;
   Point3F toSun = sun ? -sun->getDirection() : Point3F(0, 0, 1);
   toSun.normalizeSafe();
   Point3F sunColor(0, 0, 0);
   if (sun)
   {
      const LinearColorF& c = sun->getColor();
      sunColor.set(c.red, c.green, c.blue);
      sunColor *= sun->getBrightness();
   }
   const LinearColorF& ambient = state->getAmbientLightColor();

   RenderProbeMgr* probes = PROBEMGR;
   GFXTextureObject* skySpecular = probes ? probes->getPrefilterArray() : NULL;
   S32 skylightIdx = probes ? probes->getSkylightCubemapIdx() : -1;
   if (!skySpecular)
      skylightIdx = -1;

   // The lens.
   static const char* const projections[] = { "view", "fisheye", "spherical", "orthographic", "perspective" };
   static const char* const mappings[] = { "stereographic", "equidistant", "equisolid", "orthographic" };
   const S32 projection = lookup(Con::getVariable("$RTPathTrace::projection"), projections, 5, 0);
   const S32 mapping = lookup(Con::getVariable("$RTPathTrace::fisheyeMapping"), mappings, 4, 2);
   const F32 aspect = F32(viewport.extent.x) / getMax(viewport.extent.y, 1);
   const Point4F lens(mTan(mDegToRad(mClampF(smFov, 1.0f, 179.0f)) * 0.5f), aspect,
                      getMax(smAperture, 0.0f), getMax(smFocus, 0.0f));
   const Point4F bokeh(smBlades, mDegToRad(smBladeTurn), mClampF(smAnamorphic, 0.1f, 10.0f),
                       mClampF(smCatsEye, 0.0f, 1.0f));
   const Point4F proj((F32)projection, (F32)mapping, mDegToRad(mClampF(smFisheyeFov, 1.0f, 360.0f)),
                      getMax(smOrthoWidth, 0.01f));
   const F32 shutterOpen = 1.0f - mClampF(smShutterAngle, 0.0f, 360.0f) / 360.0f;
   // A held video frame (captureSamples) opens its shutter where the frame captured before was.
   const bool captureHold = smCaptureSamples > 0 && VIDCAP->isRecording();
   // A video's first frame has no frame captured before it: the camera
   // then was wherever the view was before it began (the live view before
   // a replay), and its shutter blended that place in. Nor does a cut (the
   // camera put somewhere else) blur across.
   if (captureHold && !mWasCapturing)
      mCaptureCameraValid = false;
   mWasCapturing = captureHold;
   bool shutterValid = captureHold ? mCaptureCameraValid : mPrevCameraValid;
   if (shutterValid && ((captureHold ? mCaptureCamera : mPrevCamera).getPosition() - cameraToWorld.getPosition()).len() > 5.0f)
      shutterValid = false;
   const Point4F shutter(shutterValid ? shutterOpen : 1.0f, 1.0f, mClampF(smEdgeWeight, -1.0f, 1.0f), 0.0f);
   const S32 bounces = mClamp(smBounces, 0, 32);
   const Point4F tracing((F32)bounces, (F32)mClamp(smDiffuseBounces, 0, 32),
                         (F32)mClamp(smGlossyBounces, 0, 32), getMax(smClamp, 0.0f));
   const MatrixF& prevCamera = !shutterValid ? cameraToWorld : captureHold ? mCaptureCamera : mPrevCamera;

   // What the average saw: a change in any of it starts over.
   mWaterMoved = mWaterMoved && waterCount > 0;
   Vector<F32> sig;
   sig.reserve(80);
   const F32* m0 = cameraToWorld;
   const F32* m1 = frameState.cameraToScreen;
   for (U32 i = 0; i < 16; i++)
   {
      sig.push_back(m0[i]);
      sig.push_back(m1[i]);
   }
   const F32 rest[] = { fullViewportParam.x, fullViewportParam.y, fullViewportParam.z, fullViewportParam.w,
                        lens.x, lens.y, lens.z, lens.w, bokeh.x, bokeh.y, bokeh.z, bokeh.w,
                        proj.x, proj.y, proj.z, proj.w, shutter.x, shutter.z, tracing.x, tracing.y, tracing.z, tracing.w,
                        toSun.x, toSun.y, toSun.z, sunColor.x, sunColor.y, sunColor.z, smSunRadius,
                        ambient.red, ambient.green, ambient.blue, (F32)skylightIdx, (F32)lightCount,
                        (F32)(sun && sun->getCastShadows()), (F32)waterCount,
                        fog.x, fog.y, fog.z, fogColor.x, fogColor.y, fogColor.z,
                        godRays.x, godRays.y, godRays.z, godRays.w, (F32)smDebug, smFoliage, (F32)scale, (F32)autoRotate,
                        (F32)(dStricmp(smSampler, "hash") != 0),
                     (F32)smCacheBounce, smCoverReach, (F32)_cacheOn(), smCacheFootprint, (F32)smCacheMinSamples};
   for (U32 i = 0; i < sizeof(rest) / sizeof(rest[0]); i++)
      sig.push_back(rest[i]);
   // The weather the surfaces take (RTSceneManager::setHitTableConsts): in steps of 1/256, so a slow drying
   // starts the picture over now and then rather than every frame
   {
      const WeatherState* ws = WeatherState::getClient();
      const Point2F cover = ws ? ws->getSnowCover() : Point2F::Zero;
      const Point4F season = ws ? ws->getSeasonTint() : Point4F::Zero;
      const F32 weather[] = { MATMGR->getDampnessClamped(), ws ? ws->getWetness() : 0.0f, cover.x, cover.y / 64.0f,
                              season.x, season.y, season.z, season.w };
      for (U32 i = 0; i < sizeof(weather) / sizeof(weather[0]); i++)
         sig.push_back(mFloor(weather[i] * 256.0f));
   }
   for (U32 i = 0; i < waterCount; i++)
      for (U32 k = 0; k < 4; k++)
      {
         sig.push_back(waterBox[i][k]);
         sig.push_back(waterSurf[i][k]);
         sig.push_back(waterColor[i][k]);
         sig.push_back(waterOptics[i][k]);
         sig.push_back(waterRiver[i][k]);
         for (U32 l = 0; l < 3; l++)
            sig.push_back(rippleScale[i * 3 + l][k] + rippleMat[i * 3 + l][k]);
         sig.push_back(foamScale[i][k]);
         sig.push_back(foamParams[i][k]);
         sig.push_back(waterSpec[i][k]);
         sig.push_back(waterFFT[i][k]);
      }
   const RTSceneManager* rt = RTSceneManager::get();
   const RTSceneManager::Stats& stats = rt->getStats();
   const RTSceneManager::HitTables& tables = rt->getHitTables();
   sig.push_back((F32)tables.instanceCount);
   sig.push_back((F32)tables.materialCount);
   for (U32 i = 0; i < 4; i++)
      sig.push_back((F32)stats.terrainLevelTiles[i]);
   // The shape the camera looks out of moves with it: reprojected like the
   // camera (its shadow, the one thing it changes, catches up).
   // Its weapon and arms animating in place (the view still) move as other
   // things do: reprojected, the rest of the picture keeping all it has.
   const bool othersMoved = stats.movingOthers > 0 || stats.posedSelf > 0 || (smResetOnAnimation && stats.skinUpdates > 0);
   // A morph set by script (a face's expression) changes a shape in place: it
   // has no motion to reproject along, so the average starts over, for two
   // frames, as the skinned copy in the ray tracing scene follows a frame on.
   // Morphs a sequence keys are animation, and resetOnAnimation's to decide.
   if (TSShapeInstance::smMorphSetChanges != mMorphSetChangesSeen)
   {
      mMorphSetChangesSeen = TSShapeInstance::smMorphSetChanges;
      mMorphRestartFrames = 2;
   }
   const bool morphSet = mMorphRestartFrames > 0;
   if (mMorphRestartFrames > 0)
      mMorphRestartFrames--;
   const bool sceneMoved = stats.movingSelf > 0 || stats.posedSelf > 0 || stats.movingOthers > 0 ||
                           (smResetOnAnimation && stats.skinUpdates > 0) || stats.pendingBuilds > 0 || morphSet;
   // The last of the signature: what the scene holds (instances,
   // materials, terrain detail), which changes as the camera moves on
   // (ground cover cells, terrain levels coming and going).
   // So is the count of lights near the camera, gathered within reach of it.
   const U32 contentEntries = 6;
   const U32 lightCountEntry = 32 + 33;
   // The camera and projection (the first 32) count as changed only past a
   // hair: a first person camera's transform wobbles in its last bits from
   // frame to frame, which would start the average over every frame. The
   // stored ones stay till then, so a slow drift still adds up to a change.
   bool cameraChanged = false, contentChanged = false, otherChanged = sig.size() != mSignature.size();
   for (U32 i = 0; !otherChanged && i < sig.size(); i++)
   {
      if (i < 32)
         cameraChanged = cameraChanged || mFabs(sig[i] - mSignature[i]) > 1e-5f * getMax(1.0f, mFabs(mSignature[i]));
      else if (i >= sig.size() - contentEntries || i == lightCountEntry)
         contentChanged = contentChanged || sig[i] != mSignature[i];
      else
      {
         otherChanged = sig[i] != mSignature[i];
      }
   }
   const bool viewChanged = cameraChanged || contentChanged || otherChanged;
   // The camera moved, or what the scene holds as it does (new ground cover
   // cells and terrain levels, their structures building), or other things
   // moved, and there is a picture: keep it, reprojected (things that moved
   // carry theirs along, by RTMotion's velocity, where it is). The settings,
   // the sun and the lights still start it over.
   GFXTextureObject* velocity = smReproject ? RTMotion::get()->update(state) : NULL;
   const bool cameraMoved = cameraChanged || stats.movingSelf > 0;
   // The water's time follows the clock next frame while the camera moves.
   mWaterTimeFollows = cameraMoved;
   const bool reproject = smReproject && (cameraMoved || contentChanged || stats.pendingBuilds > 0 || othersMoved) &&
                          !otherChanged && (!othersMoved || velocity) && mSamples > 0 && mPrevCameraValid &&
                          !RTPathTrace::smDebug;
   if (reproject)
   {
      // Pixels keep up to moveHistory samples when the camera moved; when
      // only other things did, all of theirs away from them.
      if (cameraMoved)
         mSamples = getMin(mSamples, (U32)getMax(smMoveHistory, 1));
      mLastReset = 3;
      // The rotating picture starts over once still again.
      mRotateFrames = mRotSamples = 0;
      mStillFrames = 0;
      mRotShown = false;
   }
   else if (viewChanged || sceneMoved)
   {
      if (mSamples > 0)
         mLastReset = viewChanged ? 0 : 1;
      mSamples = 0;
   }
   if (viewChanged || mSignature.size() != sig.size())
      mSignature = sig;

   // The radiance cache serves a moving view; once the view holds still
   // (cacheStill frames), its average starts over without it, so the still
   // picture gathers to the true one. Anything that changes brings it back.
   if (reproject || viewChanged || sceneMoved || !_cacheOn() || smCacheStill <= 0)
      mCacheStill = false;
   else if (!mCacheStill && smCacheStill > 0 && smDebug == 0 && mSamples > 0 &&
            mStillFrames >= (U32)smCacheStill)
   {
      mCacheStill = true;
      mSamples = 0;
      mLastReset = 4;
   }

   // A new average: the rotating one starts over too, after the view holds
   // still again.
   if (mSamples == 0)
   {
      mSampleBase = 0;
      mRotateFrames = mRotSamples = 0;
      mStillFrames = 0;
      mRotShown = false;
   }
   // Till the rotating picture takes over, one frame in four still traces
   // the upscaled one shown, so it keeps gathering while the other catches
   // up.
   const bool rotating = autoRotate && mStillFrames >= (U32)getMax(smStillFrames, 1) &&
                         (mRotShown || (mStillFrames & 3) != 0) && _sizeRotate(size);
   mStillFrames++;
   const S32 rotate = rotating ? scale : 0;
   const S32 shrink = rotating ? 1 : scale;
   const Point2I traced = rotating ? size : lowTraced;
   const Point4F viewportParam = rotating ? fullViewportParam : lowViewportParam;
   const F32 pixelSpread = viewSpread / getMax(viewportParam.w, 1.0f);
   // The set traced this frame.
   GFXTexHandle& accum = rotating ? mRotAccum : mAccum;
   GFXTexHandle& guide = rotating ? mRotGuide : mGuide;
   GFXTexHandle& albedo = rotating ? mRotAlbedo : mAlbedo;
   GFXTexHandle* filter = rotating ? mRotFilter : mFilter;
   U32& samples = rotating ? mRotSamples : mSamples;

   const U32 maxSamples = (U32)mClamp(smMaxSamples, 1, 1 << 20);
   const U32 perFrame = (U32)mClamp(smSamplesPerFrame, 1, 64);
   // Rotating, every turn takes the same samples (a pixel's count follows
   // from its turns).
   // Moving water goes on tracing past maxSamples (its pixels keep few).
   const U32 samplesNow = samples >= maxSamples ? (mWaterMoved && !rotate ? perFrame : 0) :
                          rotate ? perFrame : getMin(perFrame, maxSamples - samples);
   const U32 rotateArea = rotate ? U32(rotate * rotate) : 1;
   // Rotating, the threads run over the blocks.
   const Point3I traceGroups(((S32)viewportParam.z + (rotate ? rotate : 1) * 8 - 1) / ((rotate ? rotate : 1) * 8),
                            ((S32)viewportParam.w + (rotate ? rotate : 1) * 8 - 1) / ((rotate ? rotate : 1) * 8), 1);
   const Point3I groups(((S32)viewportParam.z + 7) / 8, ((S32)viewportParam.w + 7) / 8, 1);

   MatrixF worldToScreen = frameState.cameraToScreen;
   worldToScreen.mul(frameState.worldToCamera);
   if (reproject && !rotating)
   {
      // Last frame's picture to this one's view.
      GFX->beginGpuTimer("RTPathTrace/Reproject");
      GFX->setStateBlock(mSamplers);
      GFXTexHandle t = mAccum; mAccum = mPrevAccum; mPrevAccum = t;
      t = mGuide; mGuide = mPrevGuide; mPrevGuide = t;
      t = mAlbedo; mAlbedo = mPrevAlbedo; mPrevAlbedo = t;
      t = mCount; mCount = mPrevCount; mPrevCount = t;
      Pass& p = mReproject;
      GFX->setShader(p.shader);
      setView(p.shader, p.consts, traced, viewportParam);
      p.consts->setSafe(p.shader->getShaderConstHandle("$fullViewport"), fullViewportParam);
      p.consts->setSafe(p.shader->getShaderConstHandle("$upScale"), shrink);
      p.consts->setSafe(p.shader->getShaderConstHandle("$historyCap"), cameraMoved ? (F32)getMax(smMoveHistory, 1) : 1e9f);
      p.consts->setSafe(p.shader->getShaderConstHandle("$objectCap"), (F32)getMax(smObjectHistory, 1));
      p.consts->setSafe(p.shader->getShaderConstHandle("$toSun"), toSun);
      p.consts->setSafe(p.shader->getShaderConstHandle("$haveVelocity"), (S32)(velocity != NULL));
      // Where other things moved: their boxes (or everywhere, skinned
      // animation counting or too many to list).
      rt->setHitTableConsts(p.shader, p.consts);
      S32 movingCount = 0;
      if (smResetOnAnimation && stats.skinUpdates > 0)
         movingCount = -1;
      else if (stats.movingOthers > 0)
         movingCount = tables.movingBoxes || tables.movingCount < 0 ? tables.movingCount : -1;
      p.consts->setSafe(p.shader->getShaderConstHandle("$rtMovingCount"), movingCount);
      // The first person weapon and arms moved (with the camera, as the player walked, or animating):
      // history they reached into on the surfaces past them is dropped.
      p.consts->setSafe(p.shader->getShaderConstHandle("$viewModelMoved"), (S32)(stats.movingSelf > 0 || stats.posedSelf > 0));
      p.consts->setSafe(p.shader->getShaderConstHandle("$eyePosWorld"), eye);
      p.consts->setSafe(p.shader->getShaderConstHandle("$prevEye"), mPrevCamera.getPosition());
      p.consts->setSafe(p.shader->getShaderConstHandle("$nearFar"), nearFar);
      p.consts->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
      setMatrix(p.shader, p.consts, "$cameraToWorld", cameraToWorld);
      setMatrix(p.shader, p.consts, "$screenToCamera", screenToCamera);
      setMatrix(p.shader, p.consts, "$prevWorldToScreen", mPrevWorldToScreen);
      GFX->setShaderConstBuffer(p.consts);
      GFX->setTexture(0, mPrevAccum);
      GFX->setTexture(1, mPrevGuide);
      GFX->setTexture(2, mPrevAlbedo);
      GFX->setTexture(3, mPrevCount);
      GFX->setTexture(4, deferred);
      GFX->setTexture(5, velocity);
      GFX->setStorageTexture(0, mAccum);
      GFX->setStorageTexture(1, mGuide);
      GFX->setStorageTexture(2, mAlbedo);
      GFX->setStorageTexture(3, mCount);
      GFX->dispatch(groups.x, groups.y, 1);
      for (U32 i = 0; i < 4; i++)
         GFX->setStorageTexture(i, NULL);
      for (U32 i = 0; i < 6; i++)
         GFX->setTexture(i, NULL);
      GFX->endGpuTimer();
   }

   if (samplesNow > 0)
   {
      GFX->setStateBlock(mSamplers);

      // Paths.
      {
         // The GI volume, if it runs, for the path cache.
         GFXTextureObject* giIrradiance = RTGI::get()->getIrradianceAtlas();
         GFXTextureObject* giDistance = RTGI::get()->getDistanceAtlas();
         GFXTextureObject* giOffsets = RTGI::get()->getOffsets();
         const bool gi = smCacheBounce > 0 && giIrradiance && giDistance && giOffsets;
         // The radiance cache: this frame's update paths add to it, then the
         // traced paths end in it.
         // Still (cacheStill), neither: the cache holds, frozen, till the view moves.
         const bool cacheDebug = smDebug >= 11 && smDebug <= 13;
         const bool cacheRun = _cacheOn() && (smDebug == 0 || cacheDebug) && !mCacheStill && mCache.prepare();
         const bool cacheRead = cacheRun;
         // The passes' constants (all the same, but for the split passes'
         // own).
         auto setConsts = [&](Pass& p)
         {
            GFXShaderConstBuffer* c = p.consts;
            setView(p.shader, c, traced, viewportParam);
            c->setSafe(p.shader->getShaderConstHandle("$eyePosWorld"), eye);
            c->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
            c->setSafe(p.shader->getShaderConstHandle("$nearFar"), nearFar);
            setMatrix(p.shader, c, "$cameraToWorld", cameraToWorld);
            setMatrix(p.shader, c, "$screenToCamera", screenToCamera);
            c->setSafe(p.shader->getShaderConstHandle("$sunDir"), toSun);
            c->setSafe(p.shader->getShaderConstHandle("$sunColor"), sunColor);
            c->setSafe(p.shader->getShaderConstHandle("$sunShadows"), (S32)(sun && sun->getCastShadows()));
            c->setSafe(p.shader->getShaderConstHandle("$sunRadius"), mDegToRad(mClampF(smSunRadius, 0.0f, 20.0f)));
            c->setSafe(p.shader->getShaderConstHandle("$ambientColor"), Point3F(ambient.red, ambient.green, ambient.blue));
            c->setSafe(p.shader->getShaderConstHandle("$skylightIdx"), skylightIdx);
            c->setSafe(p.shader->getShaderConstHandle("$pixelSpread"), pixelSpread);
            c->setSafe(p.shader->getShaderConstHandle("$samplesDone"), (S32)samples);
            c->setSafe(p.shader->getShaderConstHandle("$samplesNow"), (S32)samplesNow);
            c->setSafe(p.shader->getShaderConstHandle("$rotateScale"), rotate);
            c->setSafe(p.shader->getShaderConstHandle("$rotateFrame"), (S32)mRotateFrames);
            c->setSafe(p.shader->getShaderConstHandle("$sampleBase"), (S32)mSampleBase);
            c->setSafe(p.shader->getShaderConstHandle("$waterHistory"), mWaterMoved ? getMax(smWaterHistory, 1) : 0);
            c->setSafe(p.shader->getShaderConstHandle("$waterOnly"), (S32)(samples >= maxSamples));
            c->setSafe(p.shader->getShaderConstHandle("$benchOpaque"), (S32)(RTPathTrace::smDebug == 10));
            c->setSafe(p.shader->getShaderConstHandle("$giEnabled"), (S32)gi);
            c->setSafe(p.shader->getShaderConstHandle("$cacheBounce"), gi ? smCacheBounce : 0);
            c->setSafe(p.shader->getShaderConstHandle("$coverReach"), smCoverReach);
            c->setSafe(p.shader->getShaderConstHandle("$ptCache"), (S32)cacheRead);
            c->setSafe(p.shader->getShaderConstHandle("$cacheFootprint"), getMax(smCacheFootprint, 0.0f));
            c->setSafe(p.shader->getShaderConstHandle("$cacheMinSamples"), getMax(smCacheMinSamples, 1));
            if (cacheRun)
               mCache.setConsts(p.shader, c, eye);
            if (gi)
               RTGI::get()->setVolumeConsts(p.shader, c);
            c->setSafe(p.shader->getShaderConstHandle("$fullViewport"), fullViewportParam);
            c->setSafe(p.shader->getShaderConstHandle("$rasterScale"), shrink);
            // The camera's columns: right, forward, up.
            c->setSafe(p.shader->getShaderConstHandle("$camEye"), cameraToWorld.getPosition());
            c->setSafe(p.shader->getShaderConstHandle("$camRight"), cameraToWorld.getRightVector());
            c->setSafe(p.shader->getShaderConstHandle("$camFwd"), cameraToWorld.getForwardVector());
            c->setSafe(p.shader->getShaderConstHandle("$camUp"), cameraToWorld.getUpVector());
            c->setSafe(p.shader->getShaderConstHandle("$camEye0"), prevCamera.getPosition());
            c->setSafe(p.shader->getShaderConstHandle("$camRight0"), prevCamera.getRightVector());
            c->setSafe(p.shader->getShaderConstHandle("$camFwd0"), prevCamera.getForwardVector());
            c->setSafe(p.shader->getShaderConstHandle("$camUp0"), prevCamera.getUpVector());
            c->setSafe(p.shader->getShaderConstHandle("$lens"), lens);
            c->setSafe(p.shader->getShaderConstHandle("$bokeh"), bokeh);
            c->setSafe(p.shader->getShaderConstHandle("$proj"), proj);
            c->setSafe(p.shader->getShaderConstHandle("$shutter"), shutter);
            c->setSafe(p.shader->getShaderConstHandle("$tracing"), tracing);
            mLights.setConsts(p.shader, c);
            c->setSafe(p.shader->getShaderConstHandle("$fogParams"), fog);
            c->setSafe(p.shader->getShaderConstHandle("$fogColor"), fogColor);
            c->setSafe(p.shader->getShaderConstHandle("$godRays"), godRays);
            c->setSafe(p.shader->getShaderConstHandle("$ptDebug"), (S32)smDebug);
            c->setSafe(p.shader->getShaderConstHandle("$ptSampler"), (S32)(dStricmp(smSampler, "hash") != 0));
            c->setSafe(p.shader->getShaderConstHandle("$foliage"), mClampF(smFoliage, 0.0f, 1.0f));
            c->setSafe(p.shader->getShaderConstHandle("$waterCount"), (S32)waterCount);
            if (waterCount > 0)
            {
               c->setSafe(p.shader->getShaderConstHandle("$waterBox"), waterBox);
               c->setSafe(p.shader->getShaderConstHandle("$waterSurf"), waterSurf);
               c->setSafe(p.shader->getShaderConstHandle("$waterColor"), waterColor);
               c->setSafe(p.shader->getShaderConstHandle("$waterOptics"), waterOptics);
               c->setSafe(p.shader->getShaderConstHandle("$waterRiver"), waterRiver);
               c->setSafe(p.shader->getShaderConstHandle("$rippleMat"), rippleMat);
               c->setSafe(p.shader->getShaderConstHandle("$rippleScale"), rippleScale);
               c->setSafe(p.shader->getShaderConstHandle("$foamScale"), foamScale);
               c->setSafe(p.shader->getShaderConstHandle("$rippleShift"), rippleShift);
               c->setSafe(p.shader->getShaderConstHandle("$waterFFT"), waterFFT);
               c->setSafe(p.shader->getShaderConstHandle("$foamShift"), foamShift);
               c->setSafe(p.shader->getShaderConstHandle("$foamParams"), foamParams);
               c->setSafe(p.shader->getShaderConstHandle("$waterSpec"), waterSpec);
               c->setSafe(p.shader->getShaderConstHandle("$waterClock"), waterTime);
               if (riverSlices > 0)
               {
                  c->setSafe(p.shader->getShaderConstHandle("$riverLeft"), riverLeft);
                  c->setSafe(p.shader->getShaderConstHandle("$riverRight"), riverRight);
               }
            }
            rt->setHitTableConsts(p.shader, c);
         };
         const U32 pathPixels = U32(viewportParam.z) * U32(viewportParam.w);
         const bool bench = smDebug == 9 || smDebug == 10;
         const bool split = smSplit && mCamera.shader && !bench && _sizePaths(pathPixels);
         Pass& p = bench && mBench.shader ? mBench : mTrace;
         if (split)
         {
            Pass* passes[4] = { &mCamera, &mBounce, &mLight, &mFinish };
            for (U32 i = 0; i < 4; i++)
            {
               setConsts(*passes[i]);
               const U64 address = mPaths->getAddress();
               passes[i]->consts->setSafe(passes[i]->shader->getShaderConstHandle("$ptState"),
                                          Point2I((S32)(U32)address, (S32)(U32)(address >> 32)));
               passes[i]->consts->setSafe(passes[i]->shader->getShaderConstHandle("$ptPixels"), (S32)pathPixels);
            }
         }
         else
         {
            GFX->setShader(p.shader);
            setConsts(p);
            GFX->setShaderConstBuffer(p.consts);
         }
         GFX->setTexture(2, skylightIdx >= 0 ? skySpecular : NULL);
         for (U32 i = 0; i < MaxWater; i++)
         {
            GFX->setTexture(3 + i, i < waterCount ? waterGradient[i].getPointer() : NULL);
            GFX->setTexture(7 + i, i < waterCount ? rippleTex[i].getPointer() : NULL);
            GFX->setTexture(11 + i, i < waterCount ? foamTex[i].getPointer() : NULL);
         }
         GFX->setStorageTexture(0, accum);
         GFX->setStorageTexture(1, guide);
         GFX->setStorageTexture(2, albedo);
         GFX->setStorageTexture(3, mCount);
         GFX->setTexture(15, deferred);
         GFX->setTexture(0, gi ? giIrradiance : NULL);
         GFX->setTexture(1, gi ? giDistance : NULL);
         GFX->setStorageTexture(4, gi ? giOffsets : NULL);
         // The radiance cache: this frame's update paths, then each cell's
         // average, ahead of the trace that will read it.
         if (cacheRun)
         {
            GFX->beginGpuTimer("RTPathTrace/CacheUpdate");
            Pass& u = mCacheUpdate;
            GFX->setShader(u.shader);
            setConsts(u);
            // Its own paths trace to their end: what the cache learns.
            u.consts->setSafe(u.shader->getShaderConstHandle("$ptCache"), 0);
            u.consts->setSafe(u.shader->getShaderConstHandle("$ptDebug"), 0);
            const S32 stride = mClamp(smCacheStride, 1, 16);
            u.consts->setSafe(u.shader->getShaderConstHandle("$cacheStride"), stride);
            u.consts->setSafe(u.shader->getShaderConstHandle("$cacheFrame"), (S32)mCacheFrame++);
            GFX->setShaderConstBuffer(u.consts);
            GFX->dispatch(((S32)viewportParam.z + stride * 8 - 1) / (stride * 8),
                          ((S32)viewportParam.w + stride * 8 - 1) / (stride * 8), 1);
            GFX->storageBufferBarrier();
            GFX->endGpuTimer();
            GFX->beginGpuTimer("RTPathTrace/CacheResolve");
            mCache.resolve();
            GFX->endGpuTimer();
            if (!split)
            {
               GFX->setShader(p.shader);
               GFX->setShaderConstBuffer(p.consts);
            }
         }
         // The trace alone (the cache's passes are timed apart).
         GFX->beginGpuTimer("RTPathTrace/Trace");
         if (split)
         {
            // Each sample: its camera rays, every bounce and its lighting,
            // its light into the averages.
            // Timed by kind (PTSplit/Camera, Bounce, Light, Finish) and the
            // bounces and their lighting by index (PTBounce/0.., PTLight/0..).
            auto run = [&](Pass& pass, S32 sample, S32 bounce)
            {
               const char* kind = &pass == &mCamera ? "PTSplit/Camera" : &pass == &mBounce ? "PTSplit/Bounce" :
                                  &pass == &mLight ? "PTSplit/Light" : "PTSplit/Finish";
               const bool perBounce = &pass == &mBounce || &pass == &mLight;
               GFX->beginGpuTimer(kind);
               if (perBounce)
                  GFX->beginGpuTimer(avar("%s/%d", &pass == &mBounce ? "PTBounce" : "PTLight", bounce));
               GFX->setShader(pass.shader);
               pass.consts->setSafe(pass.shader->getShaderConstHandle("$ptSample"), sample);
               pass.consts->setSafe(pass.shader->getShaderConstHandle("$ptBounceNow"), bounce);
               GFX->setShaderConstBuffer(pass.consts);
               GFX->dispatch(traceGroups.x, traceGroups.y, 1);
               GFX->storageBufferBarrier();
               if (perBounce)
                  GFX->endGpuTimer();
               GFX->endGpuTimer();
            };
            for (U32 k = 0; k < samplesNow; k++)
            {
               run(mCamera, (S32)k, 0);
               for (S32 b = 0; b <= (S32)tracing.x; b++)
               {
                  run(mBounce, (S32)k, b);
                  run(mLight, (S32)k, b);
               }
               run(mFinish, (S32)k, 0);
            }
         }
         else
            GFX->dispatch(traceGroups.x, traceGroups.y, 1);
         GFX->setTexture(15, NULL);
         GFX->setTexture(0, NULL);
         GFX->setTexture(1, NULL);
         GFX->setStorageTexture(4, NULL);
         for (U32 i = 0; i < 4; i++)
            GFX->setStorageTexture(i, NULL);
         GFX->setTexture(2, NULL);
         for (U32 i = 0; i < MaxWater; i++)
         {
            GFX->setTexture(3 + i, NULL);
            GFX->setTexture(7 + i, NULL);
            GFX->setTexture(11 + i, NULL);
         }
         GFX->endGpuTimer();
      }
      if (rotate)
      {
         // The most any pixel has: the first in turn's.
         mRotateFrames++;
         samples = ((mRotateFrames + rotateArea - 1) / rotateArea) * samplesNow;
         // It takes over once every pixel has stillSamples.
         mRotShown = mRotShown || (mRotateFrames / rotateArea) * samplesNow >= (U32)getMax(smStillSamples, 1);
         if (mRotateFrames < rotateArea)
         {
            // Pixels still waiting for their first turn: from their block's.
            Pass& p = mFill;
            GFX->setShader(p.shader);
            setView(p.shader, p.consts, traced, viewportParam);
            p.consts->setSafe(p.shader->getShaderConstHandle("$rotateScale"), rotate);
            p.consts->setSafe(p.shader->getShaderConstHandle("$rotateFrames"), (S32)mRotateFrames);
            p.consts->setSafe(p.shader->getShaderConstHandle("$samplesPerTurn"), (S32)samplesNow);
            GFX->setShaderConstBuffer(p.consts);
            GFX->setTexture(4, deferred);
            GFX->setStorageTexture(0, accum);
            GFX->setStorageTexture(1, guide);
            GFX->setStorageTexture(2, albedo);
            GFX->dispatch(groups.x, groups.y, 1);
            for (U32 i = 0; i < 3; i++)
               GFX->setStorageTexture(i, NULL);
            GFX->setTexture(4, NULL);
         }
      }
      else
      {
         samples += samplesNow;
         mSampleBase += samplesNow;
      }

      // Rotating but not shown yet: the upscaled picture stays in mOut.
      if (!rotating || mRotShown)
      {
      // The denoiser, fewer steps as samples gather.
      const S32 steps = !smDenoise ? 0 : samples <= 64 ? 4 : samples <= 256 ? 3 : samples <= 512 ? 2 :
                        samples <= 1024 ? 1 : 0;
      const F32 sigmaL = 0.8f / mSqrt(mSqrt((F32)samples));
      GFX->beginGpuTimer("RTPathTrace/Filter");
      if (steps > 0)
      {
         Pass& p = mDemod;
         GFX->setShader(p.shader);
         setView(p.shader, p.consts, traced, viewportParam);
         p.consts->setSafe(p.shader->getShaderConstHandle("$pixelCounts"), (S32)!rotating);
         GFX->setShaderConstBuffer(p.consts);
         GFX->setTexture(6, rotating ? NULL : mCount.getPointer());
         GFX->setTexture(0, accum);
         GFX->setTexture(1, guide);
         GFX->setTexture(2, albedo);
         GFX->setStorageTexture(0, filter[0]);
         GFX->dispatch(groups.x, groups.y, 1);
         GFX->setStorageTexture(0, NULL);
         GFX->setTexture(0, NULL);
      }
      for (S32 i = 0; i < steps; i++)
      {
         Pass& p = mAtrous;
         GFX->setShader(p.shader);
         setView(p.shader, p.consts, traced, viewportParam);
         p.consts->setSafe(p.shader->getShaderConstHandle("$stepSize"), 1 << i);
         p.consts->setSafe(p.shader->getShaderConstHandle("$sigmaL"), sigmaL);
         p.consts->setSafe(p.shader->getShaderConstHandle("$pixelCounts"), (S32)!rotating);

         GFX->setShaderConstBuffer(p.consts);
         GFX->setTexture(0, filter[i & 1]);
         GFX->setTexture(1, guide);
         GFX->setTexture(2, albedo);
         GFX->setStorageTexture(0, filter[(i + 1) & 1]);
         GFX->dispatch(groups.x, groups.y, 1);
         GFX->setStorageTexture(0, NULL);
         GFX->setTexture(0, NULL);
      }
      if (shrink > 1)
      {
         // Up to the view: each pixel weighs the traced ones near it by how
         // well they match the raster's depth and normal there.
         Pass& p = mUpscale;
         GFX->setShader(p.shader);
         setView(p.shader, p.consts, size, fullViewportParam);
         p.consts->setSafe(p.shader->getShaderConstHandle("$lowViewport"), viewportParam);
         p.consts->setSafe(p.shader->getShaderConstHandle("$upScale"), scale);
         p.consts->setSafe(p.shader->getShaderConstHandle("$totalSamples"), (F32)samples);
         p.consts->setSafe(p.shader->getShaderConstHandle("$demodulated"), (S32)(steps > 0));
         p.consts->setSafe(p.shader->getShaderConstHandle("$nearFar"), nearFar);
         p.consts->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
         setMatrix(p.shader, p.consts, "$cameraToWorld", cameraToWorld);
         setMatrix(p.shader, p.consts, "$screenToCamera", screenToCamera);
         GFX->setShaderConstBuffer(p.consts);
         NamedTexTarget* colorTarget = NamedTexTarget::find("color");
         GFX->setTexture(0, steps > 0 ? filter[steps & 1].getPointer() : accum.getPointer());
         GFX->setTexture(1, guide);
         GFX->setTexture(2, albedo);
         GFX->setTexture(3, accum);
         GFX->setTexture(6, mCount);
         GFX->setTexture(4, deferred);
         GFX->setTexture(5, colorTarget ? colorTarget->getTexture() : NULL);
         GFX->setStorageTexture(0, mOut);
         GFX->dispatch((viewport.extent.x + 7) / 8, (viewport.extent.y + 7) / 8, 1);
         GFX->setStorageTexture(0, NULL);
         GFX->setTexture(4, NULL);
         GFX->setTexture(5, NULL);
         GFX->setTexture(6, NULL);
      }
      else
      {
         Pass& p = mResolve;
         GFX->setShader(p.shader);
         setView(p.shader, p.consts, size, viewportParam);
         p.consts->setSafe(p.shader->getShaderConstHandle("$totalSamples"), (F32)samples);
         p.consts->setSafe(p.shader->getShaderConstHandle("$demodulated"), (S32)(steps > 0));
         p.consts->setSafe(p.shader->getShaderConstHandle("$rotateScale"), rotate);
         p.consts->setSafe(p.shader->getShaderConstHandle("$rotateFrames"), (S32)mRotateFrames);
         p.consts->setSafe(p.shader->getShaderConstHandle("$samplesPerTurn"), (S32)perFrame);
         GFX->setShaderConstBuffer(p.consts);
         GFX->setTexture(0, steps > 0 ? filter[steps & 1].getPointer() : accum.getPointer());
         GFX->setTexture(1, guide);
         GFX->setTexture(2, albedo);
         GFX->setTexture(3, accum);
         GFX->setTexture(4, deferred);
         GFX->setTexture(6, mCount);
         GFX->setStorageTexture(0, mOut);
         GFX->dispatch(groups.x, groups.y, 1);
         GFX->setStorageTexture(0, NULL);
         GFX->setTexture(4, NULL);
         GFX->setTexture(6, NULL);
      }
      for (U32 i = 0; i < 4; i++)
         GFX->setTexture(i, NULL);
      GFX->endGpuTimer();
      }
   }

   mShowing = mShowing || RTSceneManager::get()->isSettled();
   mTarget.setTexture(mShowing ? mOut : GFXTexHandle());
   mTarget.setViewport(deferredTarget->getViewport());
   mRenderedFrame = RTSceneManager::get()->getFrame();
   mPrevCamera = cameraToWorld;
   mPrevWorldToScreen = worldToScreen;
   mPrevCameraValid = true;
}

DefineEngineFunction( getPathTraceCacheStats, String, (), ,
   "What the path tracer's radiance cache ($RTPathTrace::cache \"hash\") holds: \"cells samples fresh slots "
   "updates\": cells in use, the samples in their averages, the cells that had samples on the last frame, "
   "the slots it has, and the update passes run. Waits for the GPU. Empty if the cache isn't running.\n"
   "@ingroup Rendering" )
{
   return RTPathTrace::get()->getCacheStats();
}

DefineEngineFunction( resetPathTrace, void, (), ,
   "Start the path traced view's average over.\n"
   "@ingroup Rendering" )
{
   RTPathTrace::get()->reset();
}

DefineEngineFunction( getPathTraceStats, const char*, (), ,
   "The path traced view as tab-separated name/value pairs: samples (per pixel so far), maxSamples, "
   "failed (1 if the shaders didn't compile), traceMs and filterMs (GPU, last frame), lastReset (why it last started over: 0 the view, lens or settings, 1 the scene moved, 2 asked or resized, 3 the camera moved and it was reprojected, 4 the view held still and it started over without the radiance cache).\n"
   "@ingroup Rendering" )
{
   RTPathTrace* pt = RTPathTrace::get();
   const F32 traceMs = GFX ? GFX->getGpuTimerMs("RTPathTrace/Trace") : -1.0f;
   const F32 filterMs = GFX ? GFX->getGpuTimerMs("RTPathTrace/Filter") : -1.0f;
   char* buf = Con::getReturnBuffer(256);
   dSprintf(buf, 256, "samples\t%u\tmaxSamples\t%d\tfailed\t%d\ttraceMs\t%.3f\tfilterMs\t%.3f\tlastReset\t%d",
            pt->getSamples(), RTPathTrace::smMaxSamples, (S32)pt->shadersFailed(), traceMs, filterMs, pt->getLastReset());
   return buf;
}
