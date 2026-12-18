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
#include "scene/rtLighting.h"

#include "scene/rtSceneManager.h"
#include "scene/rtMotion.h"
#include "scene/sceneRenderState.h"
#include "renderInstance/renderPassManager.h"
#include "renderInstance/renderBinManager.h"
#include "lighting/lightManager.h"
#include "lighting/lightInfo.h"
#include "core/util/tAlignedArray.h"
#include "materials/shaderData.h"
#include "postFx/postEffectManager.h"
#include "gfx/gfxShader.h"
#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "core/module.h"

bool RTLighting::smShadows = true;
bool RTLighting::smAO = true;
bool RTLighting::smLocalShadows = true;
bool RTLighting::smLocalShadowsHalfRes = true;
S32 RTLighting::smShadowRays = 1;
S32 RTLighting::smAORays = 1;
F32 RTLighting::smSunAngle = 1.0f;
F32 RTLighting::smAORadius = 1.5f;
F32 RTLighting::smAOFoliageOpacity = 0.5f;
bool RTLighting::smDenoise = true;
S32 RTLighting::smHistoryFrames = 16;
S32 RTLighting::smFilterSteps = 3;
bool RTLighting::smHalfRate = true;
bool RTLighting::smQuarterRate = false;
bool RTLighting::smSunShadowMap = false;
S32 RTLighting::smDebugMode = 0;
RTLighting* RTLighting::smInstance = NULL;

// Written by compute, sampled by the lighting shaders; not pooled, as the
// history has to survive from one frame to the next.
GFX_ImplementTextureProfile( RTLightingTargetProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

MODULE_BEGIN( RTLighting )

   MODULE_INIT_AFTER( RTSceneManager )

   MODULE_INIT
   {
      Con::addVariable( "$pref::Video::RT::shadows", TypeBool, &RTLighting::smShadows,
         "Ray traced sun shadows in place of the sun's shadow map, when ray tracing is on.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::ao", TypeBool, &RTLighting::smAO,
         "Ray traced ambient occlusion in place of SSAO, when ray tracing is on.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::localShadows", TypeBool, &RTLighting::smLocalShadows,
         "Ray traced shadows for point and spot lights in place of their shadow maps, when ray tracing "
         "is on. Lights with cookie textures keep their shadow maps.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::localShadowsHalfRes", TypeBool, &RTLighting::smLocalShadowsHalfRes,
         "Trace the shadows of the first 16 shadowed point and spot lights once per 2x2 pixels, which "
         "their light shaders upsample by depth and normal (tracing a pixel where no sample matches it), "
         "rather than per pixel. About a quarter of the rays.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::shadowRays", TypeS32, &RTLighting::smShadowRays,
         "Shadow rays per pixel per frame (1-8).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::aoRays", TypeS32, &RTLighting::smAORays,
         "Ambient occlusion rays per pixel per frame (1-8).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::sunAngle", TypeF32, &RTLighting::smSunAngle,
         "Apparent diameter of the sun in degrees; larger gives softer shadows.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::aoRadius", TypeF32, &RTLighting::smAORadius,
         "Ambient occlusion ray length in metres.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::aoFoliageOpacity", TypeF32, &RTLighting::smAOFoliageOpacity,
         "Ray traced AO rays take alpha-tested geometry (foliage) for solid and count its hits this much (0-1, "
         "default 0.5), in place of testing its cut-outs, which costs several times the rest of the ray for "
         "rays starting in grass and leaves. Below 0, the cut-outs are tested. Sun shadow rays always test "
         "them.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::denoise", TypeBool, &RTLighting::smDenoise,
         "Blend ray traced shadows and AO over frames and blur them.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::halfRate", TypeBool, &RTLighting::smHalfRate,
         "Trace shadow and AO rays for half the pixels each frame, alternating in a checkerboard, and "
         "fill the rest from their neighbours: about half the ray cost, a little softer and slower to "
         "settle in motion.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::quarterRate", TypeBool, &RTLighting::smQuarterRate,
         "Trace shadow and AO rays for a quarter of the pixels each frame, one of each 2x2 block in "
         "turn (over halfRate): about a quarter of the ray cost, softer and slower to settle in motion "
         "than half rate.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::historyFrames", TypeS32, &RTLighting::smHistoryFrames,
         "Most frames the denoiser blends.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::filterSteps", TypeS32, &RTLighting::smFilterSteps,
         "Steps of the denoiser's edge-aware blur (1-4). Each doubles how far it reaches where the rays "
         "are noisy: 1 pixel with one step, 15 with four.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::sunShadowMap", TypeBool, &RTLighting::smSunShadowMap,
         "Keep rendering the sun's shadow map under ray traced shadows (default off). Nothing on screen "
         "reads it then: the sun's light shader reads the ray traced mask, and forward lit (translucent) "
         "materials draw after the light bin, which sets no shadow map for them. Views that aren't ray "
         "traced render it whatever this says.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$RTLighting::debugMode", TypeS32, &RTLighting::smDebugMode,
         "1 shows the denoiser's history length in the ray traced masks.\n"
         "@ingroup Rendering" );
      RTLighting::get();
   }

   MODULE_SHUTDOWN
   {
      RTLighting::shutdown();
   }

MODULE_END;

RTLighting* RTLighting::get()
{
   if (!smInstance)
      smInstance = new RTLighting();
   return smInstance;
}

void RTLighting::shutdown()
{
   SAFE_DELETE(smInstance);
}

RTLighting::RTLighting()
   : mShadersFailed(false),
     mLocalShaderFailed(false),
     mLocalOffset(0, 0),
     mCurrent(0),
     mHistoryValid(false),
     mRenderedFrame(U32_MAX),
     mShadowsDone(false),
     mAODone(false),
     mFrameIndex(0),
     mPrevViewport(0, 0, 0, 0)
{
   mShadowTarget.registerWithName("rtShadowMask");
   mAOTarget.registerWithName("rtAOMask");
   for (U32 i = 0; i < LocalShadowMasks; i++)
      mLocalTarget[i].registerWithName(String::ToString("rtLocalShadowMask%u", i));
   RenderPassManager::getRenderBinSignal().notify(this, &RTLighting::_onBin);
   GFXDevice::getDeviceEventSignal().notify(this, &RTLighting::_onDeviceEvent);
}

RTLighting::~RTLighting()
{
   RenderPassManager::getRenderBinSignal().remove(this, &RTLighting::_onBin);
   GFXDevice::getDeviceEventSignal().remove(this, &RTLighting::_onDeviceEvent);
   _release();
   mShadowTarget.unregister();
   mAOTarget.unregister();
   for (U32 i = 0; i < LocalShadowMasks; i++)
      mLocalTarget[i].unregister();
}

void RTLighting::_release()
{
   mShadowTarget.setTexture(NULL);
   mAOTarget.setTexture(NULL);
   for (U32 i = 0; i < LocalShadowMasks; i++)
   {
      mLocalTarget[i].setTexture(NULL);
      mLocalMask[i] = NULL;
   }
   mLocalTrace = Pass();
   mLocalShaderFailed = false;
   mRaw = NULL;
   mHistory[0] = mHistory[1] = NULL;
   mMoments[0] = mMoments[1] = NULL;
   mFilter[0] = mFilter[1] = NULL;
   mShadowMask = NULL;
   mAOMask = NULL;
   mHistoryValid = false;
   mTrace = mTemporal = mTemporalHalf = mTemporalQuarter = mSpatial = Pass();
   mShadersFailed = false;
}

bool RTLighting::_onDeviceEvent(GFXDevice::GFXDeviceEventType evt)
{
   if (evt == GFXDevice::deDestroy)
      _release();
   return true;
}

static bool canTrace()
{
   return RTSceneManager::isActive() && GFX->supportsCompute() && GFX->getRayTracingCaps().rayQuery;
}

bool RTLighting::wantsShadows(const SceneRenderState* state) const
{
   return smShadows && !mShadersFailed && canTrace() && RTSceneManager::get()->isTracedView(state);
}

bool RTLighting::wantsLocalShadows(const SceneRenderState* state) const
{
   // The light shaders read the hit tables and bindless textures for alpha testing.
   const GFXDevice::RayTracingCaps& caps = GFX->getRayTracingCaps();
   return smLocalShadows && canTrace() && caps.bufferDeviceAddress && caps.int64 && caps.bindless &&
          RTSceneManager::get()->isTracedView(state);
}

bool RTLighting::wantsAO(const SceneRenderState* state) const
{
   return smAO && !mShadersFailed && canTrace() && RTSceneManager::get()->isTracedView(state);
}

bool RTLighting::_isCurrent() const
{
   // This frame's, or the last one's when asked between frames.
   const U32 frame = RTSceneManager::get()->getFrame();
   return mRenderedFrame == frame || mRenderedFrame + 1 == frame;
}

GFXTextureObject* RTLighting::getShadowMask(const SceneRenderState* state) const
{
   const bool current = mShadowsDone && mRenderedFrame == RTSceneManager::get()->getFrame();
   return current && wantsShadows(state) ? mShadowMask.getPointer() : NULL;
}

GFXTextureObject* RTLighting::getAOMask(const SceneRenderState* state) const
{
   const bool current = mAODone && mRenderedFrame == RTSceneManager::get()->getFrame();
   return current && wantsAO(state) ? mAOMask.getPointer() : NULL;
}

void RTLighting::_onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart)
{
   // Once the G-buffer is complete, before anything lights it.
   if (isBinStart || !state->isDiffusePass())
      return;
   const char* name = bin->getName();
   if (!name || dStricmp(name, "AL_DeferredBin") != 0)
      return;
   if (mRenderedFrame == RTSceneManager::get()->getFrame())
      return;
   if (!wantsShadows(state) && !wantsAO(state))
   {
      // Nothing is blended while off; start afresh when back on. Roads and decals reading the
      // mask (MFT_RTSunShadow) get white while there's none.
      mHistoryValid = false;
      mShadowTarget.setTexture(NULL);
      mAOTarget.setTexture(NULL);
      return;
   }
   _render(state);
}

bool RTLighting::_initPass(Pass& pass, const char* shaderDataName)
{
   ShaderData* data = NULL;
   if (!Sim::findObject(shaderDataName, data))
   {
      Con::errorf("RTLighting - shader data '%s' not found", shaderDataName);
      return false;
   }
   pass.shader = data->getShader();
   if (!pass.shader || !pass.shader->isComputeShader())
   {
      Con::errorf("RTLighting - '%s' didn't compile as a compute shader", shaderDataName);
      pass.shader = NULL;
      return false;
   }
   pass.consts = pass.shader->allocConstBuffer();
   return pass.consts.isValid();
}

bool RTLighting::_initShaders()
{
   if (mTrace.shader)
      return true;
   if (mShadersFailed)
      return false;
   if (_initPass(mTrace, "RTLightingTraceShader") &&
       _initPass(mTemporal, "RTLightingTemporalShader") &&
       _initPass(mTemporalHalf, "RTLightingTemporalHalfShader") &&
       _initPass(mTemporalQuarter, "RTLightingTemporalQuarterShader") &&
       _initPass(mSpatial, "RTLightingSpatialShader"))
   {
      GFXStateBlockDesc desc;
      desc.samplersDefined = true;
      desc.samplers[0] = GFXSamplerStateDesc::getWrapLinear();
      mSamplers = GFX->createStateBlock(desc);
      return true;
   }
   mTrace = mTemporal = mTemporalHalf = mTemporalQuarter = mSpatial = Pass();
   mShadersFailed = true;
   return false;
}

bool RTLighting::_sizeTextures(const Point2I& size)
{
   if (mRaw && mRaw.getWidthHeight() == size)
      return true;
   mHistoryValid = false;
   const char* desc = "RTLighting";
   bool ok = mRaw.set(size.x, size.y, GFXFormatR16G16B16A16F, &RTLightingTargetProfile, desc);
   ok = ok && mHistory[0].set(size.x, size.y, GFXFormatR16G16B16A16F, &RTLightingTargetProfile, desc);
   ok = ok && mHistory[1].set(size.x, size.y, GFXFormatR16G16B16A16F, &RTLightingTargetProfile, desc);
   for (U32 i = 0; i < 2; i++)
   {
      ok = ok && mMoments[i].set(size.x, size.y, GFXFormatR16G16F, &RTLightingTargetProfile, desc);
      ok = ok && mFilter[i].set(size.x, size.y, GFXFormatR16G16B16A16F, &RTLightingTargetProfile, desc);
   }
   ok = ok && mShadowMask.set(size.x, size.y, GFXFormatR8G8B8A8, &RTLightingTargetProfile, desc);
   ok = ok && mAOMask.set(size.x, size.y, GFXFormatR8G8B8A8, &RTLightingTargetProfile, desc);
   if (!ok)
   {
      Con::errorf("RTLighting - couldn't create its %dx%d targets", size.x, size.y);
      mRaw = NULL;
   }
   return ok;
}

void RTLighting::_setCommon(Pass& pass, const Point2I& size, const Point4F& viewport)
{
   GFX->setShader(pass.shader);
   pass.consts->setSafe(pass.shader->getShaderConstHandle("$targetSize"), Point2F(size.x, size.y));
   pass.consts->setSafe(pass.shader->getShaderConstHandle("$viewport"), viewport);
}

void RTLighting::_render(const SceneRenderState* state)
{
   PROFILE_SCOPE(RTLighting_render);

   NamedTexTarget* deferredTarget = NamedTexTarget::find("deferred");
   GFXTextureObject* deferred = deferredTarget ? deferredTarget->getTexture() : NULL;
   if (!deferred || !_initShaders())
      return;
   // Material info, for its hair flag (none: no pixel is hair).
   NamedTexTarget* matInfoTarget = NamedTexTarget::find("matinfo");
   GFXTextureObject* matInfo = matInfoTarget ? matInfoTarget->getTexture() : NULL;
   const Point2I size(deferred->getWidth(), deferred->getHeight());
   if (!_sizeTextures(size))
      return;
   // The view may cover only part of the G-buffer (editor viewports).
   RectI viewport = deferredTarget->getViewport();
   if (!viewport.isValidRect())
      viewport.set(0, 0, size.x, size.y);
   viewport.intersect(RectI(0, 0, size.x, size.y));
   if (viewport != mPrevViewport)
      mHistoryValid = false;
   const Point4F viewportParam(viewport.point.x, viewport.point.y, viewport.extent.x, viewport.extent.y);

   // The camera, as the post effects see it.
   const PFXFrameState& frameState = PFXMGR->getFrameState();
   MatrixF cameraToWorld = frameState.worldToCamera;
   cameraToWorld.inverse();
   MatrixF screenToCamera = frameState.cameraToScreen;
   screenToCamera.fullInverse();
   const Point3F eye = cameraToWorld.getPosition();
   Point3F forward = cameraToWorld.getForwardVector();
   forward.normalizeSafe();
   const Point2F nearFar(state->getNearPlane(), state->getFarPlane());

   // The sun: its direction is the way its light travels.
   LightInfo* sun = LIGHTMGR ? LIGHTMGR->getSpecialLight(LightManager::slSunLightType) : NULL;
   const bool shadows = wantsShadows(state) && sun && sun->getCastShadows();
   const bool ao = wantsAO(state);
   Point3F toSun = sun ? -sun->getDirection() : Point3F(0, 0, 1);
   toSun.normalizeSafe();

   // Where each pixel was last frame, to reproject the history by.
   GFXTextureObject* velocity = RTMotion::get()->update(state);
   if (!velocity)
      mHistoryValid = false;

   const S32 historyFrames = smDenoise ? mClamp(smHistoryFrames, 1, 255) : 1;
   const U32 previous = mCurrent ^ 1;
   const Point3I groups((viewport.extent.x + 7) / 8, (viewport.extent.y + 7) / 8, 1);
   // At half rate each trace thread takes every other pixel of its row, at
   // quarter rate one pixel of a 2x2 block.
   const S32 halfRate = smQuarterRate ? 2 : smHalfRate ? 1 : 0;
   const Point3I traceGroups(halfRate ? ((viewport.extent.x + 1) / 2 + 7) / 8 : groups.x,
                             halfRate == 2 ? ((viewport.extent.y + 1) / 2 + 7) / 8 : groups.y, 1);

   GFX->setStateBlock(mSamplers);

   // Rays.
   {
      GFX->beginGpuTimer("RTLighting/Trace");
      Pass& p = mTrace;
      _setCommon(p, size, viewportParam);
      GFXShaderConstBuffer* c = p.consts;
      c->setSafe(p.shader->getShaderConstHandle("$eyePosWorld"), eye);
      c->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
      c->setSafe(p.shader->getShaderConstHandle("$nearFar"), nearFar);
      GFXShaderConstHandle* h = p.shader->getShaderConstHandle("$cameraToWorld");
      if (h->isValid())
         c->set(h, cameraToWorld, h->getType());
      h = p.shader->getShaderConstHandle("$screenToCamera");
      if (h->isValid())
         c->set(h, screenToCamera, h->getType());
      c->setSafe(p.shader->getShaderConstHandle("$sunDir"), toSun);
      c->setSafe(p.shader->getShaderConstHandle("$sunTanHalfAngle"),
                 mTan(mDegToRad(mClampF(smSunAngle, 0.0f, 20.0f)) * 0.5f));
      c->setSafe(p.shader->getShaderConstHandle("$aoRadius"), getMax(smAORadius, 0.01f));
      c->setSafe(p.shader->getShaderConstHandle("$aoFoliageOpacity"),
                 smAOFoliageOpacity < 0.0f ? -1.0f : mClampF(smAOFoliageOpacity, 0.0f, 1.0f));
      c->setSafe(p.shader->getShaderConstHandle("$shadowRays"), shadows ? mClamp(smShadowRays, 1, 8) : 0);
      c->setSafe(p.shader->getShaderConstHandle("$aoRays"), ao ? mClamp(smAORays, 1, 8) : 0);
      c->setSafe(p.shader->getShaderConstHandle("$frameIndex"), (S32)mFrameIndex);
      c->setSafe(p.shader->getShaderConstHandle("$halfRate"), halfRate);
      // Alpha-tested geometry reads its material.
      RTSceneManager::get()->setHitTableConsts(p.shader, c);
      GFX->setShaderConstBuffer(c);
      GFX->setTexture(0, deferred);
      GFX->setTexture(1, matInfo ? matInfo : GFXTexHandle::ZERO.getPointer());
      GFX->setStorageTexture(0, mRaw);
      GFX->dispatch(traceGroups.x, traceGroups.y, 1);
      GFX->setStorageTexture(0, NULL);
      GFX->endGpuTimer();
   }

   // Blend into the history.
   {
      GFX->beginGpuTimer("RTLighting/Temporal");
      Pass& p = halfRate == 2 ? mTemporalQuarter : halfRate ? mTemporalHalf : mTemporal;
      _setCommon(p, size, viewportParam);
      GFXShaderConstBuffer* c = p.consts;
      c->setSafe(p.shader->getShaderConstHandle("$eyePosWorld"), eye);
      c->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
      c->setSafe(p.shader->getShaderConstHandle("$nearFar"), nearFar);
      c->setSafe(p.shader->getShaderConstHandle("$historyValid"), (S32)(mHistoryValid && historyFrames > 1));
      c->setSafe(p.shader->getShaderConstHandle("$maxHistory"), (F32)historyFrames);
      c->setSafe(p.shader->getShaderConstHandle("$frameIndex"), (S32)mFrameIndex);
      GFX->setShaderConstBuffer(c);
      GFX->setTexture(0, mRaw);
      GFX->setTexture(1, mHistory[previous]);
      if (halfRate)
         GFX->setTexture(2, deferred);
      GFX->setTexture(3, mMoments[previous]);
      GFX->setTexture(4, velocity);
      GFX->setStorageTexture(0, mHistory[mCurrent]);
      GFX->setStorageTexture(1, mMoments[mCurrent]);
      GFX->setStorageTexture(2, mFilter[0]);
      GFX->dispatch(groups.x, groups.y, 1);
      GFX->setStorageTexture(0, NULL);
      GFX->setStorageTexture(1, NULL);
      GFX->setStorageTexture(2, NULL);
      GFX->setTexture(3, NULL);
      GFX->setTexture(4, NULL);
      GFX->endGpuTimer();
   }

   // Blur into the masks, in a-trous steps that ping-pong between the
   // filter textures; the last writes the masks.
   {
      GFX->beginGpuTimer("RTLighting/Spatial");
      Pass& p = mSpatial;
      const S32 steps = smDenoise ? mClamp(smFilterSteps, 1, 4) : 1;
      for (S32 i = 0; i < steps; i++)
      {
         _setCommon(p, size, viewportParam);
         GFXShaderConstBuffer* c = p.consts;
         c->setSafe(p.shader->getShaderConstHandle("$maxHistory"), (F32)historyFrames);
         c->setSafe(p.shader->getShaderConstHandle("$stepSize"), smDenoise ? 1 << i : 0);
         c->setSafe(p.shader->getShaderConstHandle("$lastStep"), (S32)(i == steps - 1));
         c->setSafe(p.shader->getShaderConstHandle("$debugMode"), smDebugMode);
         GFX->setShaderConstBuffer(c);
         GFX->setTexture(0, mFilter[i & 1]);
         GFX->setTexture(1, deferred);
         GFX->setTexture(2, mHistory[mCurrent]);
         // The last step writes only the masks, the others only the next input.
         const bool last = i == steps - 1;
         GFX->setStorageTexture(0, last ? NULL : mFilter[(i + 1) & 1].getPointer());
         GFX->setStorageTexture(1, last ? mShadowMask.getPointer() : NULL);
         GFX->setStorageTexture(2, last ? mAOMask.getPointer() : NULL);
         GFX->dispatch(groups.x, groups.y, 1);
         GFX->setStorageTexture(0, NULL);
         GFX->setStorageTexture(1, NULL);
         GFX->setStorageTexture(2, NULL);
         GFX->setTexture(0, NULL);
      }
      GFX->endGpuTimer();
   }

   GFX->setTexture(0, NULL);
   GFX->setTexture(1, NULL);
   GFX->setTexture(2, NULL);

   // The masks match the G-buffer texel for texel, viewport included.
   mShadowTarget.setTexture(shadows ? mShadowMask.getPointer() : NULL);
   mShadowTarget.setViewport(deferredTarget->getViewport());
   mAOTarget.setTexture(mAOMask);
   mAOTarget.setViewport(deferredTarget->getViewport());
   mShadowsDone = shadows;
   mAODone = ao;
   mRenderedFrame = RTSceneManager::get()->getFrame();
   mHistoryValid = true;
   mCurrent = previous;
   mFrameIndex++;
   mPrevViewport = viewport;
}

DefineEngineFunction( getRTLightingStats, const char*, (), ,
   "Ray traced lighting in the last frame, as tab-separated name/value pairs: "
   "shadows and ao (1 if they ran), failed (1 if its shaders didn't compile), "
   "gpuMs (the time of its passes when they last ran), width and height.\n"
   "@ingroup Rendering" )
{
   RTLighting* rt = RTLighting::get();
   const F32 ms = GFX ? GFX->getGpuTimerMs("RTLighting") : -1.0f;
   NamedTexTarget* mask = NamedTexTarget::find("rtShadowMask");
   GFXTextureObject* tex = mask ? mask->getTexture() : NULL;
   char* buf = Con::getReturnBuffer(256);
   dSprintf(buf, 256, "shadows\t%d\tao\t%d\tfailed\t%d\tgpuMs\t%.3f\twidth\t%d\theight\t%d",
            (S32)rt->shadowsRan(), (S32)rt->aoRan(), (S32)rt->shadersFailed(),
            ms, tex ? tex->getWidth() : 0, tex ? tex->getHeight() : 0);
   return buf;
}

bool RTLighting::traceLocalShadows(const SceneRenderState* state, const Vector<LightInfo*>& lights)
{
   PROFILE_SCOPE(RTLighting_traceLocalShadows);

   if (!smLocalShadowsHalfRes || lights.empty() || mLocalShaderFailed || !wantsLocalShadows(state))
      return false;
   NamedTexTarget* deferredTarget = NamedTexTarget::find("deferred");
   GFXTextureObject* deferred = deferredTarget ? deferredTarget->getTexture() : NULL;
   if (!deferred)
      return false;
   if (!mLocalTrace.shader && !_initPass(mLocalTrace, "RTLocalShadowTraceShader"))
   {
      mLocalTrace = Pass();
      mLocalShaderFailed = true;
      return false;
   }
   if (!mSamplers)
   {
      GFXStateBlockDesc desc;
      desc.samplersDefined = true;
      desc.samplers[0] = GFXSamplerStateDesc::getWrapLinear();
      mSamplers = GFX->createStateBlock(desc);
   }

   const Point2I size(deferred->getWidth(), deferred->getHeight());
   RectI viewport = deferredTarget->getViewport();
   if (!viewport.isValidRect())
      viewport.set(0, 0, size.x, size.y);
   viewport.intersect(RectI(0, 0, size.x, size.y));
   // A texel for each 2x2 block of the view.
   const Point2I maskSize((viewport.extent.x + 1) / 2, (viewport.extent.y + 1) / 2);
   for (U32 i = 0; i < LocalShadowMasks; i++)
   {
      if (mLocalMask[i] && mLocalMask[i].getWidthHeight() == maskSize)
         continue;
      if (!mLocalMask[i].set(maskSize.x, maskSize.y, GFXFormatR8G8B8A8, &RTLightingTargetProfile, "RTLocalShadows"))
      {
         Con::errorf("RTLighting - couldn't create its %dx%d local shadow masks", maskSize.x, maskSize.y);
         for (U32 j = 0; j < LocalShadowMasks; j++)
            mLocalMask[j] = NULL;
         return false;
      }
   }

   const PFXFrameState& frameState = PFXMGR->getFrameState();
   MatrixF cameraToWorld = frameState.worldToCamera;
   cameraToWorld.inverse();
   MatrixF screenToCamera = frameState.cameraToScreen;
   screenToCamera.fullInverse();
   Point3F forward = cameraToWorld.getForwardVector();
   forward.normalizeSafe();

   AlignedArray<Point4F> pos(LocalShadowSlots, sizeof(Point4F));
   AlignedArray<Point4F> spotDir(LocalShadowSlots, sizeof(Point4F));
   AlignedArray<Point4F> spot(LocalShadowSlots, sizeof(Point4F));
   const U32 count = getMin((U32)lights.size(), LocalShadowSlots);
   for (U32 i = 0; i < LocalShadowSlots; i++)
   {
      pos[i] = spot[i] = Point4F(0, 0, 0, 0);
      spotDir[i] = Point4F(0, 0, 1, 0);
      if (i >= count)
         continue;
      // As AdvancedLightBinManager::LightMaterialInfo::setLightParameters.
      const LightInfo* light = lights[i];
      const Point3F& p = light->getPosition();
      pos[i].set(p.x, p.y, p.z, 1.0f / mSquared(light->getRange().x));
      if (light->getType() == LightInfo::Spot)
      {
         const F32 outerCone = light->getOuterConeAngle();
         const F32 innerCone = getMin(light->getInnerConeAngle(), outerCone - 0.0001f);
         const F32 outerCos = mCos(mDegToRad(outerCone / 2.0f));
         const F32 innerCos = mCos(mDegToRad(innerCone / 2.0f));
         const Point3F& d = light->getDirection();
         spotDir[i].set(d.x, d.y, d.z, 1.0f);
         spot[i].set(outerCos, mMax(innerCos - outerCos, 0.001f), 0, 0);
      }
   }

   GFX->beginGpuTimer("RTLocalShadows");
   GFX->setStateBlock(mSamplers);
   Pass& p = mLocalTrace;
   _setCommon(p, size, Point4F(viewport.point.x, viewport.point.y, viewport.extent.x, viewport.extent.y));
   GFXShaderConstBuffer* c = p.consts;
   c->setSafe(p.shader->getShaderConstHandle("$eyePosWorld"), cameraToWorld.getPosition());
   c->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
   c->setSafe(p.shader->getShaderConstHandle("$nearFar"), Point2F(state->getNearPlane(), state->getFarPlane()));
   GFXShaderConstHandle* h = p.shader->getShaderConstHandle("$cameraToWorld");
   if (h->isValid())
      c->set(h, cameraToWorld, h->getType());
   h = p.shader->getShaderConstHandle("$screenToCamera");
   if (h->isValid())
      c->set(h, screenToCamera, h->getType());
   c->setSafe(p.shader->getShaderConstHandle("$lightCount"), (S32)count);
   c->setSafe(p.shader->getShaderConstHandle("$lightPos"), pos);
   c->setSafe(p.shader->getShaderConstHandle("$lightSpotDir"), spotDir);
   c->setSafe(p.shader->getShaderConstHandle("$lightSpot"), spot);
   RTSceneManager::get()->setHitTableConsts(p.shader, c);
   GFX->setShaderConstBuffer(c);
   GFX->setTexture(0, deferred);
   // Material info, for its hair flag (none: no pixel is hair).
   NamedTexTarget* matInfoTarget = NamedTexTarget::find("matinfo");
   GFXTextureObject* matInfo = matInfoTarget ? matInfoTarget->getTexture() : NULL;
   GFX->setTexture(1, matInfo ? matInfo : GFXTexHandle::ZERO.getPointer());
   for (U32 i = 0; i < LocalShadowMasks; i++)
      GFX->setStorageTexture(i, mLocalMask[i]);
   GFX->dispatch((maskSize.x + 7) / 8, (maskSize.y + 7) / 8, 1);
   for (U32 i = 0; i < LocalShadowMasks; i++)
      GFX->setStorageTexture(i, NULL);
   GFX->setTexture(0, NULL);
   GFX->setTexture(1, NULL);
   GFX->endGpuTimer();

   for (U32 i = 0; i < LocalShadowMasks; i++)
      mLocalTarget[i].setTexture(mLocalMask[i]);
   mLocalOffset = viewport.point;
   return true;
}
