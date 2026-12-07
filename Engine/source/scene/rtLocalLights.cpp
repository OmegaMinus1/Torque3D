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
#include "scene/rtLocalLights.h"

#include "scene/sceneRenderState.h"
#include "scene/sceneManager.h"
#include "scene/sceneContainer.h"
#include "lighting/lightInfo.h"
#include "lighting/shadowMap/lightShadowMap.h"
#include "gfx/gfxDevice.h"
#include "T3D/lightBase.h"
#include "T3D/objectTypes.h"

RTLocalLights::RTLocalLights()
   : mCount(0),
     mPos(MaxLights, sizeof(Point4F)),
     mColor(MaxLights, sizeof(Point4F)),
     mDir(MaxLights, sizeof(Point4F)),
     mSpot(MaxLights, sizeof(Point4F)),
     mCookieX(MaxLights, sizeof(Point4F)),
     mCookieY(MaxLights, sizeof(Point4F)),
     mCookieW(MaxLights, sizeof(Point4F))
{
}

U32 RTLocalLights::gather(const SceneRenderState* state, const Point3F& camera, const Box3F& volume, S32 maxLights)
{
   return gather(state->getSceneManager(), camera, volume, maxLights);
}

U32 RTLocalLights::gather(SceneManager* scene, const Point3F& camera, const Box3F& volume, S32 maxLights)
{
   mCount = 0;
   const U32 limit = (U32)mClamp(maxLights, 0, (S32)MaxLights);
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
      // Reaches the area?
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
      LightInfo* light = lights[i].light;
      const F32 radius = light->getRange().x;
      // As the deferred light shaders scale brightness (AdvancedLightBinManager).
      F32 intensity = light->getBrightness() * light->getFadeAmount() * radius;
      Point4F spot(-2.0f, 1.0f, -1.0f, 0.0f);
      const bool isSpot = light->getType() == LightInfo::Spot;
      if (isSpot)
      {
         const F32 outerCone = light->getOuterConeAngle();
         const F32 innerCone = getMin(light->getInnerConeAngle(), outerCone - 0.0001f);
         const F32 outerCos = mCos(mDegToRad(outerCone / 2.0f));
         const F32 innerCos = mCos(mDegToRad(innerCone / 2.0f));
         spot.set(outerCos, getMax(innerCos - outerCos, 0.001f), -1.0f, 0.0f);
         intensity *= 360.0f / getMax(outerCone, 0.001f);

         // The cookie, projected as spotLightP projects it.
         ShadowMapParams* params = light->getExtended<ShadowMapParams>();
         const U32 cookie = params && params->hasCookieTex() ? GFX->getBindlessIndex(params->getCookieTex()) : U32_MAX;
         if (cookie != U32_MAX)
         {
            MatrixF proj;
            light->getWorldToLightProj(&proj);
            const F32* m = proj;
            mCookieX[i].set(m[0], m[1], m[2], m[3]);
            mCookieY[i].set(m[4], m[5], m[6], m[7]);
            mCookieW[i].set(m[12], m[13], m[14], m[15]);
            spot.z = (F32)cookie;
         }
      }
      else
      {
         // The cookie, looked up as pointLightP looks it up: the direction
         // from the light, turned into the light's space, into a cube map,
         // or into a front and back paraboloid atlas for the other shadow
         // types (spot.w: 0 cube, 1 atlas, 2 atlas with the back mirrored,
         // as SHADOW_DUALPARABOLOID mirrors it).
         ShadowMapParams* params = light->getExtended<ShadowMapParams>();
         U32 cookie = U32_MAX;
         F32 layout = 0.0f;
         if (params && params->hasCookieTex())
         {
            if (params->shadowType == ShadowType_CubeMap)
               cookie = GFX->getBindlessIndex(params->getCookieCubeTex());
            else
            {
               cookie = GFX->getBindlessIndex(params->getCookieTex());
               layout = params->shadowType == ShadowType_DualParaboloid ? 2.0f : 1.0f;
            }
         }
         if (cookie != U32_MAX)
         {
            MatrixF toLight;
            light->getWorldToLightProj(&toLight);
            const F32* m = toLight;
            mCookieX[i].set(m[0], m[1], m[2], 0.0f);
            mCookieY[i].set(m[4], m[5], m[6], 0.0f);
            mCookieW[i].set(m[8], m[9], m[10], 0.0f);
            spot.z = (F32)cookie;
            spot.w = layout;
         }
      }
      const LinearColorF& c = light->getColor();
      const Point3F pos = light->getPosition();
      const VectorF dir = light->getDirection();
      mPos[i].set(pos.x, pos.y, pos.z, radius);
      mColor[i].set(c.red * intensity, c.green * intensity, c.blue * intensity, light->getCastShadows() ? 1.0f : 0.0f);
      mDir[i].set(dir.x, dir.y, dir.z, isSpot ? 1.0f : 0.0f);
      mSpot[i] = spot;
   }
   mCount = count;
   return count;
}

void RTLocalLights::setConsts(GFXShader* shader, GFXShaderConstBuffer* c) const
{
   c->setSafe(shader->getShaderConstHandle("$rtLightCount"), (S32)mCount);
   if (mCount == 0)
      return;
   c->setSafe(shader->getShaderConstHandle("$rtLightPos"), mPos);
   c->setSafe(shader->getShaderConstHandle("$rtLightColor"), mColor);
   c->setSafe(shader->getShaderConstHandle("$rtLightDir"), mDir);
   c->setSafe(shader->getShaderConstHandle("$rtLightSpot"), mSpot);
   c->setSafe(shader->getShaderConstHandle("$rtLightCookieX"), mCookieX);
   c->setSafe(shader->getShaderConstHandle("$rtLightCookieY"), mCookieY);
   c->setSafe(shader->getShaderConstHandle("$rtLightCookieW"), mCookieW);
}
