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
#include "scene/rtReflections.h"

#include "scene/rtSceneManager.h"
#include "scene/rtGI.h"
#include "scene/sceneRenderState.h"
#include "renderInstance/renderPassManager.h"
#include "renderInstance/renderBinManager.h"
#include "renderInstance/renderProbeMgr.h"
#include "lighting/lightManager.h"
#include "lighting/lightInfo.h"
#include "materials/shaderData.h"
#include "postFx/postEffectManager.h"
#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "core/module.h"

bool RTReflections::smEnabled = true;
F32 RTReflections::smMaxRoughness = 0.6f;
F32 RTReflections::smMaxDistance = 500.0f;
bool RTReflections::smDenoise = true;
S32 RTReflections::smHistoryFrames = 12;
S32 RTReflections::smFilterSteps = 3;
S32 RTReflections::smMaxLights = 8;
S32 RTReflections::smDebugMode = 0;
RTReflections* RTReflections::smInstance = NULL;

GFX_ImplementTextureProfile( RTReflectionTargetProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

MODULE_BEGIN( RTReflections )

   MODULE_INIT_AFTER( RTLighting )

   MODULE_INIT
   {
      Con::addVariable( "$pref::Video::RT::reflections", TypeBool, &RTReflections::smEnabled,
         "Ray traced reflections on glossy metals in place of the probes' specular, when ray tracing is on.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::reflectMaxRoughness", TypeF32, &RTReflections::smMaxRoughness,
         "Surfaces rougher than this (0-1) keep the probes' reflections.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::reflectDistance", TypeF32, &RTReflections::smMaxDistance,
         "How far reflection rays go, in metres; beyond, the probes answer.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::reflectLights", TypeS32, &RTReflections::smMaxLights,
         "Point and spot lights, nearest the camera first, that light what reflections show (0-32).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::reflectDenoise", TypeBool, &RTReflections::smDenoise,
         "Blend ray traced reflections over frames and blur them on rough surfaces.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::reflectHistoryFrames", TypeS32, &RTReflections::smHistoryFrames,
         "Most frames the reflection denoiser blends (on the roughest surfaces).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::reflectFilterSteps", TypeS32, &RTReflections::smFilterSteps,
         "Steps of the reflection denoiser's edge-aware blur on rough surfaces (1-4). Each doubles how "
         "far it reaches where the rays are noisy, up to 15 pixels with four on the roughest.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$RTReflections::debugMode", TypeS32, &RTReflections::smDebugMode,
         "1-7 show what rays from the eye hit in #rtReflection: 1 lit, 2 base colour, 3 normal, "
         "4 roughness and metalness, 5 texture LOD, 6 sun, 7 facing; 8 and 9 check the G-buffer's normal and "
         "position. 11 shows the denoiser's history, 12 turns off its blur.\n"
         "@ingroup Rendering" );
      RTReflections::get();
   }

   MODULE_SHUTDOWN
   {
      RTReflections::shutdown();
   }

MODULE_END;

RTReflections* RTReflections::get()
{
   if (!smInstance)
      smInstance = new RTReflections();
   return smInstance;
}

void RTReflections::shutdown()
{
   SAFE_DELETE(smInstance);
}

RTReflections::RTReflections()
   : mShadersFailed(false),
     mCurrent(0),
     mHistoryValid(false),
     mRenderedFrame(U32_MAX),
     mDone(false),
     mFrameIndex(0),
     mPrevWorldToScreen(true),
     mPrevEye(Point3F::Zero),
     mPrevForward(0.0f, 1.0f, 0.0f),
     mPrevViewport(0, 0, 0, 0)
{
   mTarget.registerWithName("rtReflection");
   RenderPassManager::getRenderBinSignal().notify(this, &RTReflections::_onBin);
   GFXDevice::getDeviceEventSignal().notify(this, &RTReflections::_onDeviceEvent);
}

RTReflections::~RTReflections()
{
   RenderPassManager::getRenderBinSignal().remove(this, &RTReflections::_onBin);
   GFXDevice::getDeviceEventSignal().remove(this, &RTReflections::_onDeviceEvent);
   _release();
   mTarget.unregister();
}

void RTReflections::_release()
{
   mTarget.setTexture(NULL);
   mRaw = NULL;
   mHistory[0] = mHistory[1] = NULL;
   mHistoryMeta[0] = mHistoryMeta[1] = NULL;
   mFilter[0] = mFilter[1] = NULL;
   mVariance[0] = mVariance[1] = NULL;
   mGuide = NULL;
   mReflection = NULL;
   mHistoryValid = false;
   mTrace = mTemporal = mSpatial = Pass();
   mSamplers = NULL;
   mShadersFailed = false;
}

bool RTReflections::_onDeviceEvent(GFXDevice::GFXDeviceEventType evt)
{
   if (evt == GFXDevice::deDestroy)
      _release();
   return true;
}

bool RTReflections::wantsReflections(const SceneRenderState* state) const
{
   if (!smEnabled || mShadersFailed || !RTSceneManager::isActive() || !GFX->supportsCompute())
      return false;
   const GFXDevice::RayTracingCaps& caps = GFX->getRayTracingCaps();
   return caps.rayQuery && caps.bufferDeviceAddress && caps.int64 && caps.bindless &&
          RTSceneManager::get()->isTracedView(state);
}

bool RTReflections::ran() const
{
   const U32 frame = RTSceneManager::get()->getFrame();
   return mDone && (mRenderedFrame == frame || mRenderedFrame + 1 == frame);
}

GFXTextureObject* RTReflections::getReflection(const SceneRenderState* state) const
{
   // The debug views aren't reflections.
   if (smDebugMode != 0 && smDebugMode < 10)
      return NULL;
   const bool current = mDone && mRenderedFrame == RTSceneManager::get()->getFrame();
   return current && wantsReflections(state) ? mReflection.getPointer() : NULL;
}

void RTReflections::_onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart)
{
   // Once the G-buffer is complete, before the probes read it.
   if (isBinStart || !state->isDiffusePass())
      return;
   const char* name = bin->getName();
   if (!name || dStricmp(name, "AL_DeferredBin") != 0)
      return;
   if (mRenderedFrame == RTSceneManager::get()->getFrame())
      return;
   if (!wantsReflections(state))
   {
      mHistoryValid = false;
      mDone = false;
      return;
   }
   _render(state);
}

bool RTReflections::_initPass(Pass& pass, const char* shaderDataName)
{
   ShaderData* data = NULL;
   if (!Sim::findObject(shaderDataName, data))
   {
      Con::errorf("RTReflections - shader data '%s' not found", shaderDataName);
      return false;
   }
   pass.shader = data->getShader();
   if (!pass.shader || !pass.shader->isComputeShader())
   {
      Con::errorf("RTReflections - '%s' didn't compile as a compute shader", shaderDataName);
      pass.shader = NULL;
      return false;
   }
   pass.consts = pass.shader->allocConstBuffer();
   return pass.consts.isValid();
}

bool RTReflections::_initShaders()
{
   if (mTrace.shader)
      return true;
   if (mShadersFailed)
      return false;
   if (_initPass(mTrace, "RTReflectTraceShader") &&
       _initPass(mTemporal, "RTReflectTemporalShader") &&
       _initPass(mSpatial, "RTReflectSpatialShader"))
   {
      // s0 material textures, s2 the skylight's cubemaps.
      GFXStateBlockDesc desc;
      desc.samplersDefined = true;
      desc.samplers[0] = GFXSamplerStateDesc::getWrapLinear();
      desc.samplers[1] = GFXSamplerStateDesc::getClampPoint();
      desc.samplers[2] = GFXSamplerStateDesc::getClampLinear();
      desc.samplers[3] = GFXSamplerStateDesc::getClampLinear();
      mSamplers = GFX->createStateBlock(desc);
      return true;
   }
   mTrace = mTemporal = mSpatial = Pass();
   mShadersFailed = true;
   return false;
}

bool RTReflections::_sizeTextures(const Point2I& size)
{
   if (mRaw && mRaw.getWidthHeight() == size)
      return true;
   mHistoryValid = false;
   const char* desc = "RTReflections";
   const GFXFormat fmt = GFXFormatR16G16B16A16F;
   bool ok = mRaw.set(size.x, size.y, fmt, &RTReflectionTargetProfile, desc);
   for (U32 i = 0; i < 2; i++)
   {
      ok = ok && mHistory[i].set(size.x, size.y, fmt, &RTReflectionTargetProfile, desc);
      ok = ok && mHistoryMeta[i].set(size.x, size.y, fmt, &RTReflectionTargetProfile, desc);
      ok = ok && mFilter[i].set(size.x, size.y, fmt, &RTReflectionTargetProfile, desc);
      ok = ok && mVariance[i].set(size.x, size.y, GFXFormatR16F, &RTReflectionTargetProfile, desc);
   }
   ok = ok && mReflection.set(size.x, size.y, fmt, &RTReflectionTargetProfile, desc);
   ok = ok && mGuide.set(size.x, size.y, fmt, &RTReflectionTargetProfile, desc);
   if (!ok)
   {
      Con::errorf("RTReflections - couldn't create its %dx%d targets", size.x, size.y);
      mRaw = NULL;
   }
   return ok;
}

static void setMatrix(GFXShader* shader, GFXShaderConstBuffer* c, const char* name, const MatrixF& m)
{
   GFXShaderConstHandle* h = shader->getShaderConstHandle(name);
   if (h->isValid())
      c->set(h, m, h->getType());
}

void RTReflections::_render(const SceneRenderState* state)
{
   PROFILE_SCOPE(RTReflections_render);

   NamedTexTarget* deferredTarget = NamedTexTarget::find("deferred");
   NamedTexTarget* matInfoTarget = NamedTexTarget::find("matinfo");
   GFXTextureObject* deferred = deferredTarget ? deferredTarget->getTexture() : NULL;
   GFXTextureObject* matInfo = matInfoTarget ? matInfoTarget->getTexture() : NULL;
   if (!deferred || !matInfo || !_initShaders())
      return;
   const Point2I size(deferred->getWidth(), deferred->getHeight());
   if (!_sizeTextures(size))
      return;
   RectI viewport = deferredTarget->getViewport();
   if (!viewport.isValidRect())
      viewport.set(0, 0, size.x, size.y);
   viewport.intersect(RectI(0, 0, size.x, size.y));
   if (viewport != mPrevViewport)
      mHistoryValid = false;
   const Point4F viewportParam(viewport.point.x, viewport.point.y, viewport.extent.x, viewport.extent.y);

   const PFXFrameState& frameState = PFXMGR->getFrameState();
   MatrixF cameraToWorld = frameState.worldToCamera;
   cameraToWorld.inverse();
   MatrixF screenToCamera = frameState.cameraToScreen;
   screenToCamera.fullInverse();
   MatrixF worldToScreen = frameState.cameraToScreen;
   worldToScreen.mul(frameState.worldToCamera);
   const Point3F eye = cameraToWorld.getPosition();

   // Lights near enough to light what the reflections are likely to show.
   const F32 lightReach = mClampF(smMaxDistance, 1.0f, 64.0f);
   mLights.gather(state, eye, Box3F(eye - Point3F(lightReach, lightReach, lightReach),
                                    eye + Point3F(lightReach, lightReach, lightReach)), smMaxLights);
   Point3F forward = cameraToWorld.getForwardVector();
   forward.normalizeSafe();
   const Point2F nearFar(state->getNearPlane(), state->getFarPlane());
   // The angle one pixel covers, for texture LOD along the rays.
   const Frustum& frustum = state->getCameraFrustum();
   const F32 pixelSpread = (frustum.getNearTop() - frustum.getNearBottom()) /
                           (getMax(frustum.getNearDist(), 0.0001f) * getMax(viewport.extent.y, 1));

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
   GFXTextureObject* skyIrradiance = probes ? probes->getIrradianceArray() : NULL;
   S32 skylightIdx = probes ? probes->getSkylightCubemapIdx() : -1;
   if (!skySpecular || !skyIrradiance)
      skylightIdx = -1;

   const S32 debugTrace = smDebugMode > 0 && smDebugMode < 10 ? smDebugMode : 0;
   const S32 historyFrames = smDenoise ? mClamp(smHistoryFrames, 1, 255) : 1;
   const F32 maxRoughness = mClampF(smMaxRoughness, 0.0f, 1.0f);
   const U32 previous = mCurrent ^ 1;
   const Point3I groups((viewport.extent.x + 7) / 8, (viewport.extent.y + 7) / 8, 1);

   // Each pass has its own timer; together they count as "RTReflections".
   GFX->setStateBlock(mSamplers);

   // Rays.
   {
      GFX->beginGpuTimer("RTReflections/Trace");
      Pass& p = mTrace;
      GFX->setShader(p.shader);
      GFXShaderConstBuffer* c = p.consts;
      c->setSafe(p.shader->getShaderConstHandle("$targetSize"), Point2F(size.x, size.y));
      c->setSafe(p.shader->getShaderConstHandle("$viewport"), viewportParam);
      c->setSafe(p.shader->getShaderConstHandle("$eyePosWorld"), eye);
      c->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
      c->setSafe(p.shader->getShaderConstHandle("$nearFar"), nearFar);
      setMatrix(p.shader, c, "$cameraToWorld", cameraToWorld);
      setMatrix(p.shader, c, "$screenToCamera", screenToCamera);
      c->setSafe(p.shader->getShaderConstHandle("$sunDir"), toSun);
      c->setSafe(p.shader->getShaderConstHandle("$sunColor"), sunColor);
      c->setSafe(p.shader->getShaderConstHandle("$sunShadows"), (S32)(sun && sun->getCastShadows()));
      c->setSafe(p.shader->getShaderConstHandle("$ambientColor"), Point3F(ambient.red, ambient.green, ambient.blue));
      c->setSafe(p.shader->getShaderConstHandle("$skylightIdx"), skylightIdx);
      c->setSafe(p.shader->getShaderConstHandle("$cubeMips"), skySpecular ? (F32)skySpecular->getMipLevels() : 1.0f);
      c->setSafe(p.shader->getShaderConstHandle("$maxRoughness"), maxRoughness);
      c->setSafe(p.shader->getShaderConstHandle("$pixelSpread"), pixelSpread);
      c->setSafe(p.shader->getShaderConstHandle("$maxDistance"), getMax(smMaxDistance, 1.0f));
      c->setSafe(p.shader->getShaderConstHandle("$frameIndex"), (S32)mFrameIndex);
      c->setSafe(p.shader->getShaderConstHandle("$debugMode"), debugTrace);
      // Last update of the GI volume, if it runs, lights hits indirectly.
      GFXTextureObject* giIrradiance = RTGI::get()->getIrradianceAtlas();
      GFXTextureObject* giDistance = RTGI::get()->getDistanceAtlas();
      GFXTextureObject* giOffsets = RTGI::get()->getOffsets();
      const bool gi = giIrradiance && giDistance && giOffsets;
      c->setSafe(p.shader->getShaderConstHandle("$giEnabled"), (S32)gi);
      if (gi)
         RTGI::get()->setVolumeConsts(p.shader, c);
      mLights.setConsts(p.shader, c);
      RTSceneManager::get()->setHitTableConsts(p.shader, c);
      GFX->setShaderConstBuffer(c);
      GFX->setTexture(0, deferred);
      GFX->setTexture(1, matInfo);
      GFX->setTexture(2, skylightIdx >= 0 ? skySpecular : NULL);
      GFX->setTexture(3, skylightIdx >= 0 ? skyIrradiance : NULL);
      GFX->setTexture(4, gi ? giIrradiance : NULL);
      GFX->setTexture(5, gi ? giDistance : NULL);
      GFX->setTexture(6, gi ? giOffsets : NULL);
      GFX->setStorageTexture(0, debugTrace ? mReflection : mRaw);
      GFX->dispatch(groups.x, groups.y, 1);
      GFX->setStorageTexture(0, NULL);
      for (U32 i = 2; i < 7; i++)
         GFX->setTexture(i, NULL);
      GFX->endGpuTimer();
   }

   if (!debugTrace)
   {
      // Blend into the history.
      {
         GFX->beginGpuTimer("RTReflections/Temporal");
         Pass& p = mTemporal;
         GFX->setShader(p.shader);
         GFXShaderConstBuffer* c = p.consts;
         c->setSafe(p.shader->getShaderConstHandle("$targetSize"), Point2F(size.x, size.y));
         c->setSafe(p.shader->getShaderConstHandle("$viewport"), viewportParam);
         c->setSafe(p.shader->getShaderConstHandle("$eyePosWorld"), eye);
         c->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
         c->setSafe(p.shader->getShaderConstHandle("$nearFar"), nearFar);
         setMatrix(p.shader, c, "$cameraToWorld", cameraToWorld);
         setMatrix(p.shader, c, "$screenToCamera", screenToCamera);
         setMatrix(p.shader, c, "$prevWorldToScreen", mPrevWorldToScreen);
         c->setSafe(p.shader->getShaderConstHandle("$prevEyePos"), mPrevEye);
         c->setSafe(p.shader->getShaderConstHandle("$prevCamForward"), mPrevForward);
         c->setSafe(p.shader->getShaderConstHandle("$historyValid"), (S32)(mHistoryValid && historyFrames > 1));
         c->setSafe(p.shader->getShaderConstHandle("$maxHistory"), (F32)historyFrames);
         c->setSafe(p.shader->getShaderConstHandle("$maxRoughness"), maxRoughness);
         // Object motion, for points on moving objects.
         RTSceneManager::get()->setHitTableConsts(p.shader, c);
         GFX->setShaderConstBuffer(c);
         GFX->setTexture(0, mRaw);
         GFX->setTexture(1, mHistory[previous]);
         GFX->setTexture(2, mHistoryMeta[previous]);
         GFX->setTexture(3, deferred);
         GFX->setTexture(4, matInfo);
         GFX->setStorageTexture(0, mHistory[mCurrent]);
         GFX->setStorageTexture(1, mHistoryMeta[mCurrent]);
         GFX->setStorageTexture(2, mVariance[0]);
         GFX->setStorageTexture(3, mGuide);
         GFX->dispatch(groups.x, groups.y, 1);
         GFX->setStorageTexture(0, NULL);
         GFX->setStorageTexture(1, NULL);
         GFX->setStorageTexture(2, NULL);
         GFX->setStorageTexture(3, NULL);
         GFX->setTexture(4, NULL);
         GFX->endGpuTimer();
      }

      // Blur into the target, in a-trous steps: the first reads the
      // history, the rest ping-pong between the filter textures, and the
      // last writes the target.
      {
         GFX->beginGpuTimer("RTReflections/Spatial");
         Pass& p = mSpatial;
         const S32 steps = smDenoise ? mClamp(smFilterSteps, 1, 4) : 1;
         for (S32 i = 0; i < steps; i++)
         {
            GFX->setShader(p.shader);
            GFXShaderConstBuffer* c = p.consts;
            c->setSafe(p.shader->getShaderConstHandle("$targetSize"), Point2F(size.x, size.y));
            c->setSafe(p.shader->getShaderConstHandle("$viewport"), viewportParam);
            c->setSafe(p.shader->getShaderConstHandle("$stepSize"), smDenoise ? 1 << i : 0);
            c->setSafe(p.shader->getShaderConstHandle("$lastStep"), (S32)(i == steps - 1));
            c->setSafe(p.shader->getShaderConstHandle("$radius"), 16);
            c->setSafe(p.shader->getShaderConstHandle("$maxRoughness"), maxRoughness);
            c->setSafe(p.shader->getShaderConstHandle("$maxHistory"), (F32)historyFrames);
            c->setSafe(p.shader->getShaderConstHandle("$debugMode"), smDebugMode >= 10 ? smDebugMode - 10 : 0);
            GFX->setShaderConstBuffer(c);
            GFX->setTexture(0, i == 0 ? mHistory[mCurrent].getPointer() : mFilter[i & 1].getPointer());
            GFX->setTexture(1, mVariance[i & 1]);
            GFX->setTexture(2, mGuide);
            GFX->setTexture(3, mHistoryMeta[mCurrent]);
            // The last step writes only the target, the others only the next input.
            const bool last = i == steps - 1;
            GFX->setStorageTexture(0, last ? NULL : mFilter[(i + 1) & 1].getPointer());
            GFX->setStorageTexture(1, last ? NULL : mVariance[(i + 1) & 1].getPointer());
            GFX->setStorageTexture(2, last ? mReflection.getPointer() : NULL);
            GFX->dispatch(groups.x, groups.y, 1);
            GFX->setStorageTexture(0, NULL);
            GFX->setStorageTexture(1, NULL);
            GFX->setStorageTexture(2, NULL);
            GFX->setTexture(0, NULL);
            GFX->setTexture(1, NULL);
         }
         GFX->endGpuTimer();
      }
   }

   for (U32 i = 0; i < 4; i++)
      GFX->setTexture(i, NULL);

   mTarget.setTexture(mReflection);
   mTarget.setViewport(deferredTarget->getViewport());
   mDone = true;
   mRenderedFrame = RTSceneManager::get()->getFrame();
   mHistoryValid = !debugTrace;
   if (!debugTrace)
      mCurrent = previous;
   mFrameIndex++;
   mPrevWorldToScreen = worldToScreen;
   mPrevEye = eye;
   mPrevForward = forward;
   mPrevViewport = viewport;
}

DefineEngineFunction( getRTReflectionStats, const char*, (), ,
   "Ray traced reflections in the last frame, as tab-separated name/value pairs: ran (1 if they "
   "ran), failed (1 if the shaders didn't compile), gpuMs, and the hit tables' instances and materials.\n"
   "@ingroup Rendering" )
{
   RTReflections* rt = RTReflections::get();
   const F32 ms = GFX ? GFX->getGpuTimerMs("RTReflections") : -1.0f;
   const RTSceneManager::HitTables& tables = RTSceneManager::get()->getHitTables();
   char* buf = Con::getReturnBuffer(256);
   dSprintf(buf, 256, "ran\t%d\tfailed\t%d\tgpuMs\t%.3f\tinstances\t%u\tslots\t%u\tmaterials\t%u",
            (S32)rt->ran(), (S32)rt->shadersFailed(), ms, tables.instanceCount, tables.slotCount,
            tables.materialCount);
   return buf;
}
