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
#include "scene/rtWaterReflections.h"

#include "scene/rtSceneManager.h"
#include "scene/rtGI.h"
#include "scene/rtReflections.h"
#include "scene/rtPathTrace.h"
#include "scene/sceneRenderState.h"
#include "scene/sceneManager.h"
#include "renderInstance/renderProbeMgr.h"
#include "lighting/lightManager.h"
#include "lighting/lightInfo.h"
#include "materials/shaderData.h"
#include "math/util/frustum.h"
#include "console/consoleTypes.h"
#include "core/module.h"

bool RTWaterReflections::smEnabled = true;
S32 RTWaterReflections::smMaxSize = 512;
bool RTWaterReflections::smCalm = true;
bool RTWaterReflections::smCalmRaster = true;
RTWaterReflections* RTWaterReflections::smInstance = NULL;

GFX_ImplementTextureProfile( RTWaterReflectionProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

MODULE_BEGIN( RTWaterReflections )

   MODULE_INIT_AFTER( RTReflections )
   MODULE_SHUTDOWN_BEFORE( RTSceneManager )

   MODULE_INIT
   {
      Con::addVariable( "$pref::Video::RT::waterReflections", TypeBool, &RTWaterReflections::smEnabled,
         "Ray trace water's reflections in place of rendering the scene mirrored in it, when ray tracing is on.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::waterReflectSize", TypeS32, &RTWaterReflections::smMaxSize,
         "The largest side, in texels, water's ray traced reflection is traced at; a water object asking for a larger "
         "reflectTexSize is traced at this size, 0 for no limit.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::calmWater", TypeBool, &RTWaterReflections::smCalm,
         "With ray tracing on, water lies as the path tracer traces it: flat, no raster waves, and an FFT ocean "
         "without its displacement, ripple maps or crest foam, its slopes alone bending the light. Default on.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Water::calm", TypeBool, &RTWaterReflections::smCalmRaster,
         "Without ray tracing, water lies calm too, as it does ray traced and path traced: flat, no waves, and an "
         "FFT ocean without its displacement, ripple maps or crest foam. Off brings back the raster's waves. Default on.\n"
         "@ingroup Rendering" );
   }

   MODULE_SHUTDOWN
   {
      RTWaterReflections::shutdown();
   }

MODULE_END;

RTWaterReflections* RTWaterReflections::get()
{
   if (!smInstance)
      smInstance = new RTWaterReflections();
   return smInstance;
}

void RTWaterReflections::shutdown()
{
   SAFE_DELETE(smInstance);
}

RTWaterReflections::RTWaterReflections()
   : mShadersFailed(false)
{
   GFXDevice::getDeviceEventSignal().notify(this, &RTWaterReflections::_onDeviceEvent);
   RTSceneManager::get()->getUpdatedSignal().notify(this, &RTWaterReflections::_onSceneUpdated);
}

RTWaterReflections::~RTWaterReflections()
{
   GFXDevice::getDeviceEventSignal().remove(this, &RTWaterReflections::_onDeviceEvent);
   RTSceneManager::get()->getUpdatedSignal().remove(this, &RTWaterReflections::_onSceneUpdated);
   _release();
}

void RTWaterReflections::_release()
{
   mPending.clear();
   mShader = NULL;
   mConsts = NULL;
   mSamplers = NULL;
   mShadersFailed = false;
}

bool RTWaterReflections::_onDeviceEvent(GFXDevice::GFXDeviceEventType evt)
{
   if (evt == GFXDevice::deDestroy)
      _release();
   // A trace not dispatched last frame (no scene was gathered) is dropped.
   else if (evt == GFXDevice::deStartOfFrame)
      mPending.clear();
   return true;
}

bool RTWaterReflections::isCalm(const SceneRenderState* state)
{
   if (!state || !state->isDiffusePass())
      return false;
   if (!RTSceneManager::isActive())
      return smCalmRaster;
   if (!smCalm)
      return false;
   bool viewLens;
   return !RTPathTrace::coversTranslucentBin(state, viewLens);
}

bool RTWaterReflections::wantsReflections() const
{
   if (!smEnabled || mShadersFailed || !RTSceneManager::isActive() || !GFX->supportsCompute())
      return false;
   const GFXDevice::RayTracingCaps& caps = GFX->getRayTracingCaps();
   return caps.rayQuery && caps.bufferDeviceAddress && caps.int64 && caps.bindless &&
          RTSceneManager::get()->getTop() != NULL;
}

bool RTWaterReflections::_initShader()
{
   if (mShader)
      return true;
   if (mShadersFailed)
      return false;
   ShaderData* data = NULL;
   if (Sim::findObject("RTWaterReflectShader", data))
      mShader = data->getShader();
   if (!mShader || !mShader->isComputeShader())
   {
      Con::errorf("RTWaterReflections - RTWaterReflectShader didn't compile as a compute shader");
      mShader = NULL;
      mShadersFailed = true;
      return false;
   }
   mConsts = mShader->allocConstBuffer();
   // s0 material textures, s2 the skylight's cubemaps, s3 the GI volume.
   GFXStateBlockDesc desc;
   desc.samplersDefined = true;
   desc.samplers[0] = GFXSamplerStateDesc::getWrapLinear();
   desc.samplers[1] = GFXSamplerStateDesc::getClampPoint();
   desc.samplers[2] = GFXSamplerStateDesc::getClampLinear();
   desc.samplers[3] = GFXSamplerStateDesc::getClampLinear();
   mSamplers = GFX->createStateBlock(desc);
   return true;
}

static void setMatrix(GFXShader* shader, GFXShaderConstBuffer* c, const char* name, const MatrixF& m)
{
   GFXShaderConstHandle* h = shader->getShaderConstHandle(name);
   if (h->isValid())
      c->set(h, m, h->getType());
}

bool RTWaterReflections::trace(const PlaneF& plane, const MatrixF& cameraToWorld, const Frustum& frustum,
                               const Point2I& requestedSize, GFXTexHandle& target)
{
   PROFILE_SCOPE(RTWaterReflections_trace);
   if (!wantsReflections() || !_initShader())
      return false;
   // The water shader reads the texture at screen positions, so any size
   // fits it.
   Point2I size = requestedSize;
   const S32 largest = getMax(size.x, size.y);
   if (smMaxSize > 0 && largest > smMaxSize)
   {
      size.x = getMax(1, size.x * smMaxSize / largest);
      size.y = getMax(1, size.y * smMaxSize / largest);
   }
   if (target.isNull() || target.getWidthHeight() != size)
   {
      if (!target.set(size.x, size.y, GFXFormatR16G16B16A16F, &RTWaterReflectionProfile, "RTWaterReflections"))
      {
         Con::errorf("RTWaterReflections - couldn't create a %dx%d target", size.x, size.y);
         return false;
      }
   }

   Trace t;
   t.target = target;
   t.size = size;
   t.cameraToWorld = cameraToWorld;
   frustum.getProjectionMatrix(&t.screenToCamera);
   t.screenToCamera.fullInverse();
   t.eye = cameraToWorld.getPosition();
   t.forward = cameraToWorld.getForwardVector();
   t.forward.normalizeSafe();
   t.nearFar.set(frustum.getNearDist(), frustum.getFarDist());
   t.pixelSpread = (frustum.getNearTop() - frustum.getNearBottom()) /
                   (getMax(frustum.getNearDist(), 0.0001f) * getMax(size.y, 1));

   // The world's normal and offset (PlaneF keeps d with dot(n, p) + d = 0).
   Point3F n(plane.x, plane.y, plane.z);
   const F32 len = n.len();
   if (len < 1e-6f)
      return false;
   t.waterPlane.set(plane.x / len, plane.y / len, plane.z / len, plane.d / len);

   // The sun, while the reflection has the lights registered.
   LightInfo* sun = LIGHTMGR ? LIGHTMGR->getSpecialLight(LightManager::slSunLightType) : NULL;
   t.toSun = sun ? -sun->getDirection() : Point3F(0, 0, 1);
   t.toSun.normalizeSafe();
   t.sunColor.set(0, 0, 0);
   if (sun)
   {
      const LinearColorF& c = sun->getColor();
      t.sunColor.set(c.red, c.green, c.blue);
      t.sunColor *= sun->getBrightness();
   }
   t.sunShadows = sun && sun->getCastShadows();

   if (RTSceneManager::get()->isBuiltThisFrame())
      _dispatch(t);
   else
      mPending.push_back(t);
   return true;
}

void RTWaterReflections::_onSceneUpdated()
{
   for (U32 i = 0; i < mPending.size(); i++)
      _dispatch(mPending[i]);
   mPending.clear();
}

void RTWaterReflections::_dispatch(const Trace& t)
{
   if (!wantsReflections() || !_initShader() || t.target.isNull())
      return;
   PROFILE_SCOPE(RTWaterReflections_dispatch);

   // Lights near the eye, as RTReflections gathers them.
   const F32 reach = 64.0f;
   const Point3F& eye = t.eye;
   mLights.gather(gClientSceneGraph, eye, Box3F(eye - Point3F(reach, reach, reach), eye + Point3F(reach, reach, reach)),
                  RTReflections::smMaxLights);
   const LinearColorF& ambient = gClientSceneGraph->getAmbientLightColor();

   RenderProbeMgr* probes = PROBEMGR;
   GFXTextureObject* skySpecular = probes ? probes->getPrefilterArray() : NULL;
   GFXTextureObject* skyIrradiance = probes ? probes->getIrradianceArray() : NULL;
   S32 skylightIdx = probes ? probes->getSkylightCubemapIdx() : -1;
   if (!skySpecular || !skyIrradiance)
      skylightIdx = -1;

   GFXTextureObject* giIrradiance = RTGI::get()->getIrradianceAtlas();
   GFXTextureObject* giDistance = RTGI::get()->getDistanceAtlas();
   GFXTextureObject* giOffsets = RTGI::get()->getOffsets();
   const bool gi = giIrradiance && giDistance && giOffsets;

   const Point2I& size = t.size;
   GFX->beginGpuTimer("RTWaterReflections");
   GFX->setStateBlock(mSamplers);
   GFX->setShader(mShader);
   GFXShader* sh = mShader;
   GFXShaderConstBuffer* c = mConsts;
   c->setSafe(sh->getShaderConstHandle("$targetSize"), Point2F(size.x, size.y));
   c->setSafe(sh->getShaderConstHandle("$viewport"), Point4F(0, 0, size.x, size.y));
   c->setSafe(sh->getShaderConstHandle("$eyePosWorld"), eye);
   c->setSafe(sh->getShaderConstHandle("$camForward"), t.forward);
   c->setSafe(sh->getShaderConstHandle("$nearFar"), t.nearFar);
   setMatrix(sh, c, "$cameraToWorld", t.cameraToWorld);
   setMatrix(sh, c, "$screenToCamera", t.screenToCamera);
   c->setSafe(sh->getShaderConstHandle("$waterPlane"), t.waterPlane);
   c->setSafe(sh->getShaderConstHandle("$sunDir"), t.toSun);
   c->setSafe(sh->getShaderConstHandle("$sunColor"), t.sunColor);
   c->setSafe(sh->getShaderConstHandle("$sunShadows"), (S32)t.sunShadows);
   c->setSafe(sh->getShaderConstHandle("$ambientColor"), Point3F(ambient.red, ambient.green, ambient.blue));
   c->setSafe(sh->getShaderConstHandle("$skylightIdx"), skylightIdx);
   c->setSafe(sh->getShaderConstHandle("$cubeMips"), skySpecular ? (F32)skySpecular->getMipLevels() : 1.0f);
   c->setSafe(sh->getShaderConstHandle("$pixelSpread"), t.pixelSpread);
   c->setSafe(sh->getShaderConstHandle("$maxDistance"), t.nearFar.y);
   // The scene's fog, as the raster's mirrored render has it: far land fades into it, as above the
   // water, rather than showing through in the reflection where the view shows only haze.
   const FogData& fogData = gClientSceneGraph->getFogData();
   c->setSafe(sh->getShaderConstHandle("$fogParams"),
              Point4F(fogData.density, fogData.densityOffset,
                      mIsZero(fogData.atmosphereHeight) ? 0.0f : 1.0f / fogData.atmosphereHeight, 0.0f));
   c->setSafe(sh->getShaderConstHandle("$fogColor"), Point3F(fogData.color.red, fogData.color.green, fogData.color.blue));
   c->setSafe(sh->getShaderConstHandle("$giEnabled"), (S32)gi);
   if (gi)
      RTGI::get()->setVolumeConsts(sh, c);
   mLights.setConsts(sh, c);
   RTSceneManager::get()->setHitTableConsts(sh, c);
   GFX->setShaderConstBuffer(c);
   RTSceneManager::get()->bindScene();
   GFX->setTexture(2, skylightIdx >= 0 ? skySpecular : NULL);
   GFX->setTexture(3, skylightIdx >= 0 ? skyIrradiance : NULL);
   GFX->setTexture(4, gi ? giIrradiance : NULL);
   GFX->setTexture(5, gi ? giDistance : NULL);
   GFX->setTexture(6, gi ? giOffsets : NULL);
   GFX->setStorageTexture(0, t.target);
   GFX->dispatch((size.x + 7) / 8, (size.y + 7) / 8, 1);
   GFX->setStorageTexture(0, NULL);
   for (U32 i = 2; i < 7; i++)
      GFX->setTexture(i, NULL);
   GFX->endGpuTimer();
}
