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
#include "scene/rtGI.h"

#include "scene/rtSceneManager.h"
#include "scene/sceneRenderState.h"
#include "renderInstance/renderPassManager.h"
#include "renderInstance/renderBinManager.h"
#include "renderInstance/renderProbeMgr.h"
#include "lighting/lightManager.h"
#include "lighting/lightInfo.h"
#include "materials/shaderData.h"
#include "postFx/postEffectManager.h"
#include "math/mQuat.h"
#include "T3D/lightBase.h"
#include "T3D/objectTypes.h"
#include "scene/sceneManager.h"
#include "scene/sceneContainer.h"
#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "core/module.h"

bool RTGI::smEnabled = true;
F32 RTGI::smSpacing = 2.0f;
S32 RTGI::smCascades = 2;
S32 RTGI::smProbes = 32;
S32 RTGI::smLayers = 8;
S32 RTGI::smRays = 64;
F32 RTGI::smHysteresis = 0.97f;
F32 RTGI::smMaxDistance = 200.0f;
S32 RTGI::smMaxLights = 16;
bool RTGI::smRelocate = true;
S32 RTGI::smDebugMode = 0;
RTGI* RTGI::smInstance = NULL;

/// The ray texture's height (one probe a row) and the GPU's group counts
/// both limit the volume to this many probes.
static const U32 MaxProbes = 16384;
/// Rays a probe blends at most (rtGIUpdateC.hlsl's MAX_RAYS).
static const U32 MaxRays = 256;
/// Texels a side of a probe's tile, border included (GI_TILE_BORDER).
static const U32 TileBorder = 10;

GFX_ImplementTextureProfile( RTGITargetProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

MODULE_BEGIN( RTGI )

   MODULE_INIT_AFTER( RTReflections )

   MODULE_INIT
   {
      Con::addVariable( "$pref::Video::RT::gi", TypeBool, &RTGI::smEnabled,
         "Ray traced global illumination around the camera in place of the probes' diffuse, when ray "
         "tracing is on.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giSpacing", TypeF32, &RTGI::smSpacing,
         "Metres between ray traced GI probes in the cascade nearest the camera.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giCascades", TypeS32, &RTGI::smCascades,
         "Ray traced GI probe grids around the camera (1-4), each spacing its probes four times wider than "
         "the one before, to reach further.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giProbes", TypeS32, &RTGI::smProbes,
         "Ray traced GI probes along each horizontal side of each grid around the camera.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giLayers", TypeS32, &RTGI::smLayers,
         "Ray traced GI probes up each grid around the camera.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giRays", TypeS32, &RTGI::smRays,
         "Rays each ray traced GI probe traces a frame (32-256).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giHysteresis", TypeF32, &RTGI::smHysteresis,
         "Share of its old light a ray traced GI probe keeps each frame (0-1): higher is smoother and "
         "slower to follow changes.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giDistance", TypeF32, &RTGI::smMaxDistance,
         "How far ray traced GI probe rays go, in metres; beyond, they see the sky.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giLights", TypeS32, &RTGI::smMaxLights,
         "Point and spot lights, nearest the camera first, whose light ray traced GI bounces (0-32).\n"
         "@ingroup Rendering" );
      Con::addVariable( "$pref::Video::RT::giRelocate", TypeBool, &RTGI::smRelocate,
         "Move ray traced GI probes within their cells, out of geometry they're in or away from surfaces "
         "they're too close to.\n"
         "@ingroup Rendering" );
      Con::addVariable( "$RTGI::debugMode", TypeS32, &RTGI::smDebugMode,
         "Ray traced GI debug views in #rtGI: 1 the irradiance, 2 the probes' irradiance atlas, 3 which probes "
         "are in use (white) or inside geometry (red).\n"
         "@ingroup Rendering" );
      RTGI::get();
   }

   MODULE_SHUTDOWN
   {
      RTGI::shutdown();
   }

MODULE_END;

RTGI* RTGI::get()
{
   if (!smInstance)
      smInstance = new RTGI();
   return smInstance;
}

void RTGI::shutdown()
{
   SAFE_DELETE(smInstance);
}

RTGI::RTGI()
   : mShadersFailed(false),
     mCounts(0, 0, 0),
     mCascadeCount(0),
     mVolumeSpacing(0.0f),
     mRaysPerProbe(0),
     mCascadeConsts(MaxCascades, sizeof(Point4F)),
     mNewCascadeConsts(MaxCascades, sizeof(Point4F)),
     mVolumeValid(false),
     mFrameIndex(0),
     mRenderedFrame(U32_MAX),
     mDone(false),
     mPrevViewport(0, 0, 0, 0),
     mRandom(1234),
     mLightPos(MaxLights, sizeof(Point4F)),
     mLightColor(MaxLights, sizeof(Point4F)),
     mLightDir(MaxLights, sizeof(Point4F)),
     mLightSpot(MaxLights, sizeof(Point4F))
{
   for (U32 c = 0; c < MaxCascades; c++)
   {
      mCellOrigin[c].set(0, 0, 0);
      mCascadeConsts[c].set(0, 0, 0, 1);
      mNewCascadeConsts[c].set(0, 0, 0, 0);
   }
   mTarget.registerWithName("rtGI");
   RenderPassManager::getRenderBinSignal().notify(this, &RTGI::_onBin);
   GFXDevice::getDeviceEventSignal().notify(this, &RTGI::_onDeviceEvent);
}

RTGI::~RTGI()
{
   RenderPassManager::getRenderBinSignal().remove(this, &RTGI::_onBin);
   GFXDevice::getDeviceEventSignal().remove(this, &RTGI::_onDeviceEvent);
   _release();
   mTarget.unregister();
}

void RTGI::_release()
{
   mTarget.setTexture(NULL);
   mRays = NULL;
   mIrradiance = NULL;
   mDistance = NULL;
   mOffsets = NULL;
   mApplied = NULL;
   mCounts.set(0, 0, 0);
   mCascadeCount = 0;
   mVolumeValid = false;
   mTrace = mUpdate = mApply = Pass();
   mSamplers = NULL;
   mShadersFailed = false;
}

bool RTGI::_onDeviceEvent(GFXDevice::GFXDeviceEventType evt)
{
   if (evt == GFXDevice::deDestroy)
      _release();
   return true;
}

bool RTGI::wantsGI(const SceneRenderState* state) const
{
   if (!smEnabled || mShadersFailed || !RTSceneManager::isActive() || !GFX->supportsCompute())
      return false;
   const GFXDevice::RayTracingCaps& caps = GFX->getRayTracingCaps();
   return caps.rayQuery && caps.bufferDeviceAddress && caps.int64 && caps.bindless &&
          RTSceneManager::get()->isTracedView(state);
}

bool RTGI::ran() const
{
   const U32 frame = RTSceneManager::get()->getFrame();
   return mDone && (mRenderedFrame == frame || mRenderedFrame + 1 == frame);
}

GFXTextureObject* RTGI::getIrradianceAtlas() const
{
   return mVolumeValid && ran() ? mIrradiance.getPointer() : NULL;
}

GFXTextureObject* RTGI::getDistanceAtlas() const
{
   return mVolumeValid && ran() ? mDistance.getPointer() : NULL;
}

GFXTextureObject* RTGI::getOffsets() const
{
   return mVolumeValid && ran() ? mOffsets.getPointer() : NULL;
}

void RTGI::_fillCascadeConsts()
{
   for (U32 c = 0; c < MaxCascades; c++)
      mCascadeConsts[c].set((F32)mCellOrigin[c].x, (F32)mCellOrigin[c].y, (F32)mCellOrigin[c].z,
                            c < mCascadeCount ? _cascadeSpacing(c) : 1.0f);
}

void RTGI::setVolumeConsts(GFXShader* shader, GFXShaderConstBuffer* c) const
{
   c->setSafe(shader->getShaderConstHandle("$giCascades"), mCascadeConsts);
   c->setSafe(shader->getShaderConstHandle("$giCascadeCount"), (S32)mCascadeCount);
   c->setSafe(shader->getShaderConstHandle("$giCounts"), Point3F((F32)mCounts.x, (F32)mCounts.y, (F32)mCounts.z));
   const Point2F atlasSize(mIrradiance ? (F32)mIrradiance.getWidth() : 1.0f, mIrradiance ? (F32)mIrradiance.getHeight() : 1.0f);
   c->setSafe(shader->getShaderConstHandle("$giAtlasSize"), atlasSize);
}

GFXTextureObject* RTGI::getIrradiance(const SceneRenderState* state) const
{
   if (smDebugMode != 0)
      return NULL;
   const bool current = mDone && mRenderedFrame == RTSceneManager::get()->getFrame();
   return current && wantsGI(state) ? mApplied.getPointer() : NULL;
}

void RTGI::_onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart)
{
   // Once the G-buffer is complete, before the probes read it.
   if (isBinStart || !state->isDiffusePass())
      return;
   const char* name = bin->getName();
   if (!name || dStricmp(name, "AL_DeferredBin") != 0)
      return;
   if (mRenderedFrame == RTSceneManager::get()->getFrame())
      return;
   if (!wantsGI(state))
   {
      mDone = false;
      return;
   }
   _render(state);
}

bool RTGI::_initPass(Pass& pass, const char* shaderDataName)
{
   ShaderData* data = NULL;
   if (!Sim::findObject(shaderDataName, data))
   {
      Con::errorf("RTGI - shader data '%s' not found", shaderDataName);
      return false;
   }
   pass.shader = data->getShader();
   if (!pass.shader || !pass.shader->isComputeShader())
   {
      Con::errorf("RTGI - '%s' didn't compile as a compute shader", shaderDataName);
      pass.shader = NULL;
      return false;
   }
   pass.consts = pass.shader->allocConstBuffer();
   return pass.consts.isValid();
}

bool RTGI::_initShaders()
{
   if (mTrace.shader)
      return true;
   if (mShadersFailed)
      return false;
   if (_initPass(mTrace, "RTGITraceShader") &&
       _initPass(mUpdate, "RTGIUpdateShader") &&
       _initPass(mApply, "RTGIApplyShader"))
   {
      // s0 material textures, s1 the skylight's cubemaps, s2 the volume.
      GFXStateBlockDesc desc;
      desc.samplersDefined = true;
      desc.samplers[0] = GFXSamplerStateDesc::getWrapLinear();
      desc.samplers[1] = GFXSamplerStateDesc::getClampLinear();
      desc.samplers[2] = GFXSamplerStateDesc::getClampLinear();
      mSamplers = GFX->createStateBlock(desc);
      return true;
   }
   mTrace = mUpdate = mApply = Pass();
   mShadersFailed = true;
   return false;
}

bool RTGI::_sizeVolume()
{
   const U32 cascades = (U32)mClamp(smCascades, 1, (S32)MaxCascades);
   const U32 maxPerCascade = MaxProbes / cascades;
   Point3I counts(mClamp(smProbes, 4, 64), mClamp(smProbes, 4, 64), mClamp(smLayers, 2, 32));
   while (counts.z > 2 && (U32)(counts.x * counts.y * counts.z) > maxPerCascade)
      counts.z--;
   while ((U32)(counts.x * counts.y * counts.z) > maxPerCascade)
      counts.x = counts.y = counts.y - 1;
   const U32 rays = (U32)mClamp(smRays, 32, (S32)MaxRays) & ~31u;
   const F32 spacing = getMax(smSpacing, 0.25f);
   if (mIrradiance && counts == mCounts && cascades == mCascadeCount && rays == mRaysPerProbe &&
       spacing == mVolumeSpacing)
      return true;

   mVolumeValid = false;
   mCounts = counts;
   mCascadeCount = cascades;
   mRaysPerProbe = rays;
   mVolumeSpacing = spacing;
   const U32 probes = counts.x * counts.y * counts.z * cascades;
   // Cascades one under another.
   const U32 atlasW = counts.x * counts.z * TileBorder, atlasH = counts.y * TileBorder * cascades;
   const GFXFormat fmt = GFXFormatR16G16B16A16F;
   bool ok = mRays.set(rays, probes, fmt, &RTGITargetProfile, "RTGI rays");
   ok = ok && mIrradiance.set(atlasW, atlasH, fmt, &RTGITargetProfile, "RTGI irradiance");
   ok = ok && mDistance.set(atlasW, atlasH, fmt, &RTGITargetProfile, "RTGI distance");
   ok = ok && mOffsets.set(counts.x * counts.z, counts.y * cascades, fmt, &RTGITargetProfile, "RTGI offsets");
   if (!ok)
   {
      Con::errorf("RTGI - couldn't create the volume's textures (%u probes)", probes);
      mRays = mIrradiance = mDistance = mOffsets = NULL;
      mCounts.set(0, 0, 0);
      mCascadeCount = 0;
   }
   return ok;
}

bool RTGI::_sizeTarget(const Point2I& size)
{
   if (mApplied && mApplied.getWidthHeight() == size)
      return true;
   if (!mApplied.set(size.x, size.y, GFXFormatR16G16B16A16F, &RTGITargetProfile, "RTGI"))
   {
      Con::errorf("RTGI - couldn't create its %dx%d target", size.x, size.y);
      return false;
   }
   return true;
}

U32 RTGI::_gatherLights(const SceneRenderState* state, const Point3F& camera, const Box3F& volume)
{
   const U32 limit = (U32)mClamp(smMaxLights, 0, (S32)MaxLights);
   SceneManager* scene = state->getSceneManager();
   if (limit == 0 || !scene)
      return 0;
   Vector<SceneObject*> found;
   scene->getContainer()->findObjectList(volume, LightObjectType, &found);

   struct Candidate { LightInfo* light; F32 dist; };
   Vector<Candidate> lights;
   for (U32 i = 0; i < found.size(); i++)
   {
      LightBase* obj = dynamic_cast<LightBase*>(found[i]);
      if (!obj || !obj->isClientObject() || obj->isHidden() || !obj->getLightEnabled())
         continue;
      LightInfo* light = obj->getLight();
      if (!light || (light->getType() != LightInfo::Point && light->getType() != LightInfo::Spot))
         continue;
      const F32 radius = light->getRange().x;
      if (radius <= 0.0f || light->getBrightness() * light->getFadeAmount() <= 0.0f)
         continue;
      // Reaches the volume?
      if (volume.getSqDistanceToPoint(light->getPosition()) > radius * radius)
         continue;
      Candidate c = { light, (light->getPosition() - camera).len() };
      lights.push_back(c);
   }
   dQsort(lights.address(), lights.size(), sizeof(Candidate), [](const void* a, const void* b) -> S32
   {
      const F32 d = ((const Candidate*)a)->dist - ((const Candidate*)b)->dist;
      return d < 0.0f ? -1 : (d > 0.0f ? 1 : 0);
   });

   const U32 count = getMin(limit, (U32)lights.size());
   for (U32 i = 0; i < count; i++)
   {
      const LightInfo* light = lights[i].light;
      const F32 radius = light->getRange().x;
      // As the deferred light shaders scale brightness (AdvancedLightBinManager).
      F32 intensity = light->getBrightness() * light->getFadeAmount() * radius;
      Point4F spot(-2.0f, 1.0f, 0.0f, 0.0f);
      const bool isSpot = light->getType() == LightInfo::Spot;
      if (isSpot)
      {
         const F32 outerCone = light->getOuterConeAngle();
         const F32 innerCone = getMin(light->getInnerConeAngle(), outerCone - 0.0001f);
         const F32 outerCos = mCos(mDegToRad(outerCone / 2.0f));
         const F32 innerCos = mCos(mDegToRad(innerCone / 2.0f));
         spot.set(outerCos, getMax(innerCos - outerCos, 0.001f), 0.0f, 0.0f);
         intensity *= 360.0f / getMax(outerCone, 0.001f);
      }
      const LinearColorF& c = light->getColor();
      const Point3F pos = light->getPosition();
      const VectorF dir = light->getDirection();
      mLightPos[i].set(pos.x, pos.y, pos.z, radius);
      mLightColor[i].set(c.red * intensity, c.green * intensity, c.blue * intensity, light->getCastShadows() ? 1.0f : 0.0f);
      mLightDir[i].set(dir.x, dir.y, dir.z, isSpot ? 1.0f : 0.0f);
      mLightSpot[i] = spot;
   }
   return count;
}

static void setMatrix(GFXShader* shader, GFXShaderConstBuffer* c, const char* name, const MatrixF& m)
{
   GFXShaderConstHandle* h = shader->getShaderConstHandle(name);
   if (h->isValid())
      c->set(h, m, h->getType());
}

void RTGI::_render(const SceneRenderState* state)
{
   PROFILE_SCOPE(RTGI_render);

   NamedTexTarget* deferredTarget = NamedTexTarget::find("deferred");
   GFXTextureObject* deferred = deferredTarget ? deferredTarget->getTexture() : NULL;
   if (!deferred || !_initShaders() || !_sizeVolume())
      return;
   const Point2I size(deferred->getWidth(), deferred->getHeight());
   if (!_sizeTarget(size))
      return;
   RectI viewport = deferredTarget->getViewport();
   if (!viewport.isValidRect())
      viewport.set(0, 0, size.x, size.y);
   viewport.intersect(RectI(0, 0, size.x, size.y));
   const Point4F viewportParam(viewport.point.x, viewport.point.y, viewport.extent.x, viewport.extent.y);

   const PFXFrameState& frameState = PFXMGR->getFrameState();
   MatrixF cameraToWorld = frameState.worldToCamera;
   cameraToWorld.inverse();
   MatrixF screenToCamera = frameState.cameraToScreen;
   screenToCamera.fullInverse();
   const Point3F eye = cameraToWorld.getPosition();
   Point3F forward = cameraToWorld.getForwardVector();
   forward.normalizeSafe();
   const Point2F nearFar(state->getNearPlane(), state->getFarPlane());

   // Each cascade around the camera, on whole cells. The first is updated
   // every frame, the others every other frame, by turns; a cascade moves
   // only when it's updated, as its atlas tiles must match its cells.
   Point3I newOrigin[MaxCascades];
   Box3F reachBox = Box3F::Invalid; // grows to each updated cascade (intersect is a union)
   for (U32 i = 0; i < mCascadeCount; i++)
   {
      const F32 spacing = _cascadeSpacing(i);
      const bool update = !mVolumeValid || i == 0 || ((mFrameIndex + i) & 1) == 0;
      newOrigin[i] = mCellOrigin[i];
      if (update)
         newOrigin[i].set((S32)mFloor(eye.x / spacing) - mCounts.x / 2, (S32)mFloor(eye.y / spacing) - mCounts.y / 2,
                          (S32)mFloor(eye.z / spacing) - mCounts.z / 2);
      mNewCascadeConsts[i].set((F32)newOrigin[i].x, (F32)newOrigin[i].y, (F32)newOrigin[i].z, update ? 1.0f : 0.0f);
      if (update)
      {
         // Lights that can reach a probe or the surfaces its rays hit nearby.
         const F32 reach = spacing * 2.0f;
         reachBox.intersect(Box3F(Point3F(newOrigin[i].x, newOrigin[i].y, newOrigin[i].z) * spacing - Point3F(reach, reach, reach),
                                  Point3F(newOrigin[i].x + mCounts.x, newOrigin[i].y + mCounts.y, newOrigin[i].z + mCounts.z) *
                                     spacing + Point3F(reach, reach, reach)));
      }
   }
   for (U32 i = mCascadeCount; i < MaxCascades; i++)
      mNewCascadeConsts[i].set(0, 0, 0, 0);
   _fillCascadeConsts();
   const U32 probes = mCounts.x * mCounts.y * mCounts.z * mCascadeCount;

   // A uniformly random rotation of the ray pattern (Shoemake).
   const F32 u1 = mRandom.randF(), u2 = mRandom.randF() * M_2PI_F, u3 = mRandom.randF() * M_2PI_F;
   const QuatF turn(mSqrt(1.0f - u1) * mSin(u2), mSqrt(1.0f - u1) * mCos(u2), mSqrt(u1) * mSin(u3),
                    mSqrt(u1) * mCos(u3));
   MatrixF rotation(true);
   turn.setMatrix(&rotation);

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

   RenderProbeMgr* probeMgr = PROBEMGR;
   GFXTextureObject* skySpecular = probeMgr ? probeMgr->getPrefilterArray() : NULL;
   GFXTextureObject* skyIrradiance = probeMgr ? probeMgr->getIrradianceArray() : NULL;
   S32 skylightIdx = probeMgr ? probeMgr->getSkylightCubemapIdx() : -1;
   if (!skySpecular || !skyIrradiance)
      skylightIdx = -1;

   const U32 lightCount = _gatherLights(state, eye, reachBox);

   GFX->setStateBlock(mSamplers);

   // Probe rays.
   {
      Pass& p = mTrace;
      GFX->beginGpuTimer("RTGI/Trace");
      GFX->setShader(p.shader);
      GFXShaderConstBuffer* c = p.consts;
      setVolumeConsts(p.shader, c);
      c->setSafe(p.shader->getShaderConstHandle("$giNewCascades"), mNewCascadeConsts);
      setMatrix(p.shader, c, "$giRotation", rotation);
      c->setSafe(p.shader->getShaderConstHandle("$giRays"), (S32)mRaysPerProbe);
      c->setSafe(p.shader->getShaderConstHandle("$giVolumeValid"), (S32)mVolumeValid);
      c->setSafe(p.shader->getShaderConstHandle("$giFrameIndex"), (S32)mFrameIndex);
      c->setSafe(p.shader->getShaderConstHandle("$giMaxDistance"), getMax(smMaxDistance, 1.0f));
      c->setSafe(p.shader->getShaderConstHandle("$sunDir"), toSun);
      c->setSafe(p.shader->getShaderConstHandle("$sunColor"), sunColor);
      c->setSafe(p.shader->getShaderConstHandle("$sunShadows"), (S32)(sun && sun->getCastShadows()));
      c->setSafe(p.shader->getShaderConstHandle("$ambientColor"), Point3F(ambient.red, ambient.green, ambient.blue));
      c->setSafe(p.shader->getShaderConstHandle("$skylightIdx"), skylightIdx);
      c->setSafe(p.shader->getShaderConstHandle("$giLightCount"), (S32)lightCount);
      if (lightCount)
      {
         c->setSafe(p.shader->getShaderConstHandle("$giLightPos"), mLightPos);
         c->setSafe(p.shader->getShaderConstHandle("$giLightColor"), mLightColor);
         c->setSafe(p.shader->getShaderConstHandle("$giLightDir"), mLightDir);
         c->setSafe(p.shader->getShaderConstHandle("$giLightSpot"), mLightSpot);
      }
      RTSceneManager::get()->setHitTableConsts(p.shader, c);
      GFX->setShaderConstBuffer(c);
      GFX->setTexture(0, skylightIdx >= 0 ? skySpecular : NULL);
      GFX->setTexture(1, skylightIdx >= 0 ? skyIrradiance : NULL);
      GFX->setTexture(2, mIrradiance);
      GFX->setTexture(3, mDistance);
      GFX->setTexture(4, mOffsets);
      GFX->setStorageTexture(0, mRays);
      GFX->dispatch(mRaysPerProbe / 32, probes, 1);
      GFX->setStorageTexture(0, NULL);
      for (U32 i = 0; i < 5; i++)
         GFX->setTexture(i, NULL);
      GFX->endGpuTimer();
   }

   // Blend into the probes.
   {
      Pass& p = mUpdate;
      GFX->beginGpuTimer("RTGI/Update");
      GFX->setShader(p.shader);
      GFXShaderConstBuffer* c = p.consts;
      setVolumeConsts(p.shader, c);
      c->setSafe(p.shader->getShaderConstHandle("$giNewCascades"), mNewCascadeConsts);
      setMatrix(p.shader, c, "$giRotation", rotation);
      c->setSafe(p.shader->getShaderConstHandle("$giRays"), (S32)mRaysPerProbe);
      c->setSafe(p.shader->getShaderConstHandle("$giReset"), (S32)!mVolumeValid);
      c->setSafe(p.shader->getShaderConstHandle("$giRelocate"), (S32)smRelocate);
      c->setSafe(p.shader->getShaderConstHandle("$giFrameIndex"), (S32)mFrameIndex);
      c->setSafe(p.shader->getShaderConstHandle("$giHysteresis"), mClampF(smHysteresis, 0.0f, 0.995f));
      c->setSafe(p.shader->getShaderConstHandle("$giMaxDistance"), getMax(smMaxDistance, 1.0f));
      GFX->setShaderConstBuffer(c);
      GFX->setTexture(0, mRays);
      GFX->setStorageTexture(0, mIrradiance);
      GFX->setStorageTexture(1, mDistance);
      GFX->setStorageTexture(2, mOffsets);
      GFX->dispatch(probes, 1, 1);
      GFX->setStorageTexture(0, NULL);
      GFX->setStorageTexture(1, NULL);
      GFX->setStorageTexture(2, NULL);
      GFX->setTexture(0, NULL);
      GFX->endGpuTimer();
   }
   mVolumeValid = true;
   for (U32 i = 0; i < mCascadeCount; i++)
      mCellOrigin[i] = newOrigin[i];
   _fillCascadeConsts();
   mFrameIndex++;

   // At each pixel.
   {
      Pass& p = mApply;
      GFX->beginGpuTimer("RTGI/Apply");
      GFX->setShader(p.shader);
      GFXShaderConstBuffer* c = p.consts;
      c->setSafe(p.shader->getShaderConstHandle("$targetSize"), Point2F(size.x, size.y));
      c->setSafe(p.shader->getShaderConstHandle("$viewport"), viewportParam);
      c->setSafe(p.shader->getShaderConstHandle("$eyePosWorld"), eye);
      c->setSafe(p.shader->getShaderConstHandle("$camForward"), forward);
      c->setSafe(p.shader->getShaderConstHandle("$nearFar"), nearFar);
      setMatrix(p.shader, c, "$cameraToWorld", cameraToWorld);
      setMatrix(p.shader, c, "$screenToCamera", screenToCamera);
      setVolumeConsts(p.shader, c);
      c->setSafe(p.shader->getShaderConstHandle("$debugMode"), smDebugMode);
      GFX->setShaderConstBuffer(c);
      GFX->setTexture(0, deferred);
      GFX->setTexture(1, mIrradiance);
      GFX->setTexture(2, mDistance);
      GFX->setTexture(3, mOffsets);
      GFX->setStorageTexture(0, mApplied);
      GFX->dispatch((viewport.extent.x + 7) / 8, (viewport.extent.y + 7) / 8, 1);
      GFX->setStorageTexture(0, NULL);
      for (U32 i = 0; i < 4; i++)
         GFX->setTexture(i, NULL);
      GFX->endGpuTimer();
   }

   mTarget.setTexture(mApplied);
   mTarget.setViewport(deferredTarget->getViewport());
   mDone = true;
   mRenderedFrame = RTSceneManager::get()->getFrame();
   mPrevViewport = viewport;
}

DefineEngineFunction( getRTGIStats, const char*, (), ,
   "Ray traced GI in the last frame, as tab-separated name/value pairs: ran (1 if it ran), failed (1 if "
   "the shaders didn't compile), gpuMs and its passes' (traceMs, updateMs, applyMs), probes (in all "
   "cascades), rays per probe and cascades.\n"
   "@ingroup Rendering" )
{
   RTGI* gi = RTGI::get();
   char* buf = Con::getReturnBuffer(256);
   dSprintf(buf, 256, "ran\t%d\tfailed\t%d\tgpuMs\t%.3f\ttraceMs\t%.3f\tupdateMs\t%.3f\tapplyMs\t%.3f\tprobes\t%u\trays\t%u\tcascades\t%u",
            (S32)gi->ran(), (S32)gi->shadersFailed(), GFX ? GFX->getGpuTimerMs("RTGI") : -1.0f,
            GFX ? GFX->getGpuTimerMs("RTGI/Trace") : -1.0f, GFX ? GFX->getGpuTimerMs("RTGI/Update") : -1.0f,
            GFX ? GFX->getGpuTimerMs("RTGI/Apply") : -1.0f, gi->getProbeCount(), gi->getRayCount(), gi->getCascadeCount());
   return buf;
}
