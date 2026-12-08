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
#include "scene/rtMotion.h"

#include "scene/rtSceneManager.h"
#include "scene/sceneRenderState.h"
#include "renderInstance/renderPassManager.h"
#include "renderInstance/renderBinManager.h"
#include "materials/shaderData.h"
#include "postFx/postEffectManager.h"
#include "console/engineAPI.h"
#include "core/module.h"

RTMotion* RTMotion::smInstance = NULL;

// Written by compute, sampled by the denoisers and post effects.
GFX_ImplementTextureProfile( RTMotionTargetProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

MODULE_BEGIN( RTMotion )

   MODULE_INIT_AFTER( RTSceneManager )

   MODULE_INIT
   {
      RTMotion::get();
   }

   MODULE_SHUTDOWN
   {
      RTMotion::shutdown();
   }

MODULE_END;

RTMotion* RTMotion::get()
{
   if (!smInstance)
      smInstance = new RTMotion();
   return smInstance;
}

void RTMotion::shutdown()
{
   SAFE_DELETE(smInstance);
}

RTMotion::RTMotion()
   : mShaderFailed(false),
     mRenderedFrame(U32_MAX),
     mPrevValid(false),
     mPrevFrame(U32_MAX),
     mPrevWorldToScreen(true),
     mPrevEye(Point3F::Zero),
     mPrevForward(0.0f, 1.0f, 0.0f),
     mPrevViewport(0, 0, 0, 0)
{
   mTarget.registerWithName("rtVelocity");
   RenderPassManager::getRenderBinSignal().notify(this, &RTMotion::_onBin);
   GFXDevice::getDeviceEventSignal().notify(this, &RTMotion::_onDeviceEvent);
}

RTMotion::~RTMotion()
{
   RenderPassManager::getRenderBinSignal().remove(this, &RTMotion::_onBin);
   GFXDevice::getDeviceEventSignal().remove(this, &RTMotion::_onDeviceEvent);
   _release();
   mTarget.unregister();
}

void RTMotion::_release()
{
   mTarget.setTexture(NULL);
   mVelocity = NULL;
   mShader = NULL;
   mConsts = NULL;
   mShaderFailed = false;
   mPrevValid = false;
   mRenderedFrame = U32_MAX;
}

bool RTMotion::_onDeviceEvent(GFXDevice::GFXDeviceEventType evt)
{
   if (evt == GFXDevice::deDestroy)
      _release();
   return true;
}

void RTMotion::_onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart)
{
   // Every traced frame, once the G-buffer is complete, so last frame's
   // camera is always the frame before.
   if (isBinStart || !state->isDiffusePass())
      return;
   const char* name = bin->getName();
   if (!name || dStricmp(name, "AL_DeferredBin") != 0)
      return;
   update(state);
}

bool RTMotion::_initShader()
{
   if (mShader)
      return true;
   if (mShaderFailed)
      return false;
   ShaderData* data = NULL;
   if (Sim::findObject("RTMotionShader", data))
      mShader = data->getShader();
   if (!mShader || !mShader->isComputeShader())
   {
      Con::errorf("RTMotion - RTMotionShader didn't compile as a compute shader");
      mShader = NULL;
      mShaderFailed = true;
      return false;
   }
   mConsts = mShader->allocConstBuffer();
   return true;
}

GFXTextureObject* RTMotion::update(const SceneRenderState* state)
{
   RTSceneManager* scene = RTSceneManager::get();
   const U32 frame = scene->getFrame();
   if (mRenderedFrame == frame)
      return mVelocity;
   if (!RTSceneManager::isActive() || !GFX->supportsCompute() || !GFX->getRayTracingCaps().rayQuery ||
       !scene->isTracedView(state))
   {
      mPrevValid = false;
      return NULL;
   }
   PROFILE_SCOPE(RTMotion_update);

   NamedTexTarget* deferredTarget = NamedTexTarget::find("deferred");
   GFXTextureObject* deferred = deferredTarget ? deferredTarget->getTexture() : NULL;
   if (!deferred || !_initShader())
      return NULL;
   const Point2I size(deferred->getWidth(), deferred->getHeight());
   if (!mVelocity || mVelocity.getWidthHeight() != size)
   {
      mPrevValid = false;
      if (!mVelocity.set(size.x, size.y, GFXFormatR16G16B16A16F, &RTMotionTargetProfile, "RTMotion"))
      {
         Con::errorf("RTMotion - couldn't create its %dx%d target", size.x, size.y);
         mVelocity = NULL;
         return NULL;
      }
   }
   // The view may cover only part of the G-buffer (editor viewports).
   RectI viewport = deferredTarget->getViewport();
   if (!viewport.isValidRect())
      viewport.set(0, 0, size.x, size.y);
   viewport.intersect(RectI(0, 0, size.x, size.y));
   // Last frame's camera only counts if it was the frame before this one.
   const bool prevValid = mPrevValid && mPrevFrame + 1 == frame && viewport == mPrevViewport;

   // The camera, as the post effects see it.
   const PFXFrameState& frameState = PFXMGR->getFrameState();
   MatrixF cameraToWorld = frameState.worldToCamera;
   cameraToWorld.inverse();
   MatrixF screenToCamera = frameState.cameraToScreen;
   screenToCamera.fullInverse();
   MatrixF worldToScreen = frameState.cameraToScreen;
   worldToScreen.mul(frameState.worldToCamera);
   const Point3F eye = cameraToWorld.getPosition();
   Point3F forward = cameraToWorld.getForwardVector();
   forward.normalizeSafe();

   GFX->beginGpuTimer("RTMotion");
   GFX->setShader(mShader);
   GFXShaderConstBuffer* c = mConsts;
   c->setSafe(mShader->getShaderConstHandle("$targetSize"), Point2F(size.x, size.y));
   c->setSafe(mShader->getShaderConstHandle("$viewport"),
              Point4F(viewport.point.x, viewport.point.y, viewport.extent.x, viewport.extent.y));
   c->setSafe(mShader->getShaderConstHandle("$eyePosWorld"), eye);
   c->setSafe(mShader->getShaderConstHandle("$camForward"), forward);
   c->setSafe(mShader->getShaderConstHandle("$nearFar"), Point2F(state->getNearPlane(), state->getFarPlane()));
   GFXShaderConstHandle* h = mShader->getShaderConstHandle("$cameraToWorld");
   if (h->isValid())
      c->set(h, cameraToWorld, h->getType());
   h = mShader->getShaderConstHandle("$screenToCamera");
   if (h->isValid())
      c->set(h, screenToCamera, h->getType());
   h = mShader->getShaderConstHandle("$prevWorldToScreen");
   if (h->isValid())
      c->set(h, mPrevWorldToScreen, h->getType());
   c->setSafe(mShader->getShaderConstHandle("$prevEyePos"), mPrevEye);
   c->setSafe(mShader->getShaderConstHandle("$prevCamForward"), mPrevForward);
   c->setSafe(mShader->getShaderConstHandle("$historyValid"), (S32)prevValid);
   // Object motion, for points on moving objects.
   scene->setHitTableConsts(mShader, c);
   GFX->setShaderConstBuffer(c);
   GFX->setTexture(0, deferred);
   GFX->setStorageTexture(0, mVelocity);
   GFX->dispatch((viewport.extent.x + 7) / 8, (viewport.extent.y + 7) / 8, 1);
   GFX->setStorageTexture(0, NULL);
   GFX->setTexture(0, NULL);
   GFX->endGpuTimer();

   mTarget.setTexture(mVelocity);
   mTarget.setViewport(deferredTarget->getViewport());
   mRenderedFrame = frame;
   mPrevValid = true;
   mPrevFrame = frame;
   mPrevWorldToScreen = worldToScreen;
   mPrevEye = eye;
   mPrevForward = forward;
   mPrevViewport = viewport;
   return mVelocity;
}

bool RTMotion::isCurrent() const
{
   return mVelocity && mRenderedFrame == RTSceneManager::get()->getFrame();
}

DefineEngineFunction( isRTVelocityCurrent, bool, (), ,
   "True if the #rtVelocity target (each pixel's motion since last frame, from ray tracing) is "
   "this frame's, for post effects that read it.\n"
   "@ingroup Rendering" )
{
   return RTMotion::get()->isCurrent();
}
