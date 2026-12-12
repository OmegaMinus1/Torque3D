//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D contributors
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

// Wide view for GuiTSCtrl.
//
// An ordinary perspective view stretches everything toward its edges, more the wider it is, and it
// can't reach 180 degrees at all. Instead the scene is rendered from the camera position in up to
// six directions (the faces of a cube, each a little over 90 degrees so the fuse never samples a
// face's border), each through the whole pipeline including post effects. A full-control pass then
// picks, for every pixel, the direction its projection gives and samples the face that direction
// falls in. Only the faces the picture reaches are rendered.
//
// Directions are in Torque camera space: x right, y forward, z up.

#include "platform/platform.h"
#include "gui/3d/guiTSControl.h"

#include "gfx/gfxDevice.h"
#include "gfx/gfxTarget.h"
#include "gfx/gfxCardProfile.h"
#include "gfx/gfxTransformSaver.h"
#include "gfx/gfxDebugEvent.h"
#include "materials/shaderData.h"
#include "postFx/postEffect.h"
#include "scene/reflectionManager.h"
#include "console/consoleTypes.h"
#include "core/strings/stringUnit.h"
#include "scene/sceneManager.h"
#include "scene/sceneRenderState.h"
#include "renderInstance/renderPassManager.h"
#include "renderInstance/renderMeshMgr.h"
#include "renderInstance/renderTranslucentMgr.h"
#include "lighting/shadowMap/shadowMatHook.h"
#include "T3D/gameBase/gameConnection.h"
#include "T3D/shapeBase.h"

namespace
{
   // The faces' axes in camera space, in the order wideFaceOf() numbers them:
   // front, back, right, left, up, down. Each is { right, forward, up } and right x forward = up.
   const Point3F gFaceAxes[6][3] =
   {
      { Point3F( 1, 0, 0), Point3F( 0, 1, 0), Point3F(0, 0, 1) },
      { Point3F(-1, 0, 0), Point3F( 0,-1, 0), Point3F(0, 0, 1) },
      { Point3F( 0,-1, 0), Point3F( 1, 0, 0), Point3F(0, 0, 1) },
      { Point3F( 0, 1, 0), Point3F(-1, 0, 0), Point3F(0, 0, 1) },
      { Point3F( 1, 0, 0), Point3F( 0, 0, 1), Point3F(0,-1, 0) },
      { Point3F( 1, 0, 0), Point3F( 0, 0,-1), Point3F(0, 1, 0) },
   };

   // Face pixels of margin on each side, so bilinear sampling never reaches a face's border.
   const F32 kFaceMarginPixels = 2.0f;

   // The render pass the view model's silhouette is drawn with: just mesh bins.
   SimObjectPtr<RenderPassManager> gWideViewModelPass;
}

//-----------------------------------------------------------------------------
// The projections. x and y are projection coordinates: 1 unit is 1 radian at the centre of the
// picture for every projection, so the centre always has the same scale.
//-----------------------------------------------------------------------------

Point3F GuiTSCtrl::wideDirection(U32 projection, F32 d, F32 x, F32 y)
{
   switch (projection)
   {
   case WidePanini:
   {
      // A point on the unit cylinder seen from d behind the cylinder's axis onto the plane
      // y = 1 lands at x; walk back along that ray to the cylinder: t solves
      // (x t)^2 + (k t - d)^2 = 1, with k = 1 + d. Then up is y t, since the image scale at
      // that column is k / (d + cos(theta)) = 1 / t.
      const F32 k = 1.0f + d;
      const F32 q = x * x + k * k;
      const F32 disc = mMax(d * d * k * k - q * (d * d - 1.0f), 0.0f);
      const F32 t = (d * k + mSqrt(disc)) / q;
      return Point3F(x * t, k * t - d, y * t);
   }
   case WideCylindrical:
      return Point3F(mSin(x), mCos(x), y);
   case WideStereographic:
   {
      const F32 r = mSqrt(x * x + y * y);
      if (r < 1e-6f)
         return Point3F(0, 1, 0);
      const F32 a = 2.0f * mAtan(r * 0.5f);
      const F32 s = mSin(a) / r;
      return Point3F(x * s, mCos(a), y * s);
   }
   default: // rectilinear
      return Point3F(x, 1.0f, y);
   }
}

bool GuiTSCtrl::wideProjectDirection(U32 projection, F32 d, const Point3F &dir, Point2F *xy)
{
   switch (projection)
   {
   case WidePanini:
   case WideCylindrical:
   {
      const F32 h = mSqrt(dir.x * dir.x + dir.y * dir.y);
      if (h < 1e-6f)
         return false;
      const F32 theta = mAtan2(dir.x, dir.y);
      if (projection == WideCylindrical)
      {
         xy->set(theta, dir.z / h);
         return true;
      }
      const F32 den = d + mCos(theta);
      if (den <= 1e-4f)
         return false;
      const F32 k = 1.0f + d;
      xy->set(k * mSin(theta) / den, k * (dir.z / h) / den);
      return true;
   }
   case WideStereographic:
   {
      const F32 len = dir.len();
      const F32 rho = mSqrt(dir.x * dir.x + dir.z * dir.z);
      if (len < 1e-6f)
         return false;
      if (rho < 1e-6f)
      {
         if (dir.y < 0.0f)
            return false;
         xy->set(0, 0);
         return true;
      }
      const F32 a = mAcos(mClampF(dir.y / len, -1.0f, 1.0f));
      if (a > M_PI_F * 0.995f)
         return false;
      const F32 r = 2.0f * mTan(a * 0.5f);
      xy->set(r * dir.x / rho, r * dir.z / rho);
      return true;
   }
   default:
      if (dir.y <= 1e-6f)
         return false;
      xy->set(dir.x / dir.y, dir.z / dir.y);
      return true;
   }
}

F32 GuiTSCtrl::wideEdgeFor(U32 projection, F32 d, F32 halfFov)
{
   Point2F xy(1, 1);
   wideProjectDirection(projection, d, Point3F(mSin(halfFov), mCos(halfFov), 0), &xy);
   return mMax(xy.x, 1e-4f);
}

F32 GuiTSCtrl::wideMaxFov(U32 projection, F32 d)
{
   switch (projection)
   {
   case WidePanini:
   {
      // The projection reaches theta where d + cos(theta) = 0; keep a margin, since the picture
      // stretches without bound near there.
      const F32 limit = d >= 1.0f ? M_PI_F : mAcos(-d);
      return mMin(limit * 2.0f * 0.92f, mDegToRad(340.0f));
   }
   case WideCylindrical:   return mDegToRad(359.0f);
   case WideStereographic: return mDegToRad(340.0f);
   default:                return mDegToRad(170.0f);
   }
}

U32 GuiTSCtrl::wideFaceOf(const Point3F &dir)
{
   const F32 ax = mFabs(dir.x), ay = mFabs(dir.y), az = mFabs(dir.z);
   if (ay >= ax && ay >= az)
      return dir.y >= 0.0f ? 0 : 1;
   if (ax >= az)
      return dir.x >= 0.0f ? 2 : 3;
   return dir.z >= 0.0f ? 4 : 5;
}

//-----------------------------------------------------------------------------

bool GuiTSCtrl::_renderWide(const RectI &controlRect, const RectI &updateRect)
{
   if (controlRect.extent.x <= 0 || controlRect.extent.y <= 0)
      return false;

   if (mWideShader.isNull())
   {
      ShaderData *shaderData;
      if (!Sim::findObject("WideViewShader", shaderData) || !(mWideShader = shaderData->getShader()))
      {
         Con::errorf("GuiTSCtrl: the wide view needs the WideViewShader ShaderData (core/rendering/scripts/gfxData/shaders.tscript); rendering normally.");
         mWideProjection = WideOff;
         return false;
      }
      mWideConsts = mWideShader->allocConstBuffer();

      GFXStateBlockDesc desc;
      desc.setCullMode(GFXCullNone);
      desc.setZReadWrite(false, false);
      desc.setBlend(false);
      desc.samplersDefined = true;
      for (U32 i = 0; i < WideFaceCount; i++)
         desc.samplers[i] = GFXSamplerStateDesc::getClampLinear();
      // The view model's colour and silhouette, read pixel for pixel.
      desc.samplers[WideFaceCount] = GFXSamplerStateDesc::getClampPoint();
      desc.samplers[WideFaceCount + 1] = GFXSamplerStateDesc::getClampPoint();
      mWideSB = GFX->createStateBlock(desc);
   }

   GFXDEBUGEVENT_SCOPE(GuiTSCtrl_RenderWide, ColorI::WHITE);

   const U32 proj = mWideProjection;
   const F32 d = mMax(mPaniniDistance, 0.0f);
   const F32 aspect = F32(controlRect.extent.x) / F32(controlRect.extent.y);

   // The horizontal field of view: the field, or the camera's (its fov is vertical).
   F32 hfov = mWideFov > 0.0f ? mDegToRad(mWideFov) : 2.0f * mAtan(aspect * mTan(mLastCameraQuery.fov * 0.5f));
   hfov = mClampF(hfov, mDegToRad(1.0f), wideMaxFov(proj, d));
   const F32 edgeX = wideEdgeFor(proj, d, hfov * 0.5f);
   const Point2F edge(edgeX, edgeX / aspect);

   // Which faces the picture reaches: sample a grid over it, densely enough that a face can't
   // hide between samples at any size that would show.
   U32 faceMask = 0;
   const S32 kGrid = 48;
   for (S32 j = 0; j <= kGrid; j++)
      for (S32 i = 0; i <= kGrid; i++)
      {
         const F32 x = (F32(i) / kGrid * 2.0f - 1.0f) * edge.x;
         const F32 y = (F32(j) / kGrid * 2.0f - 1.0f) * edge.y;
         faceMask |= 1 << wideFaceOf(wideDirection(proj, d, x, y));
      }

   // Face resolution: match the picture's pixels per radian at its centre (where every
   // projection has 1 unit per radian), scaled by wideQuality.
   const F32 pixelsPerRadian = controlRect.extent.x * 0.5f / edge.x;
   const S32 maxSize = mMin(S32(GFX->getCardProfiler()->queryProfile("maxTextureSize", 4096)), 4096);
   const U32 faceSize = mClamp(S32(mCeil(2.0f * pixelsPerRadian * mMax(mWideQuality, 0.05f) / 16.0f)) * 16, 64, maxSize);
   const F32 tanHalf = 1.0f / (1.0f - 2.0f * kFaceMarginPixels / faceSize);

   if (faceSize != mWideFaceSize)
   {
      for (U32 i = 0; i < WideFaceCount; i++)
      {
         mWideFaceTex[i] = NULL;
         mWideFaceTarget[i] = NULL;
      }
      mWideDepth.set(faceSize, faceSize, GFXFormatD24S8, &GFXRenderTargetProfile, avar("%s() - wide view depth", __FUNCTION__), 1, 0);
      mWideFaceSize = faceSize;
   }
   for (U32 i = 0; i < WideFaceCount; i++)
   {
      if (!(faceMask & (1 << i)) || mWideFaceTex[i].isValid())
         continue;
      mWideFaceTex[i].set(faceSize, faceSize, GFXFormatR8G8B8A8, &GFXRenderTargetSRGBProfile, avar("%s() - wide view face %d", __FUNCTION__, i), 1, 0);
      mWideFaceTarget[i] = GFX->allocRenderToTextureTarget();
      mWideFaceTarget[i]->attachTexture(GFXTextureTarget::DepthStencil, mWideDepth);
      mWideFaceTarget[i]->attachTexture(GFXTextureTarget::Color0, mWideFaceTex[i]);
   }

   // The camera, with cameraZRot applied once here: _internalRender applies it to the camera
   // matrix on every call.
   MatrixF base = mLastCameraQuery.cameraMatrix;
   if (mCameraZRot)
      base.mul(MatrixF(EulerF(0, 0, mDegToRad(mCameraZRot))));
   const F32 savedZRot = mCameraZRot;
   mCameraZRot = 0;

   // The first-person view model (weapon, arms) is drawn at the camera's own field of view, as
   // with the wide view off, so the views leave it out.
   GameConnection *con = GameConnection::getConnectionToServer();
   ShapeBase *viewModelObj = con ? dynamic_cast<ShapeBase*>(con->getControlObject()) : NULL;
   if (viewModelObj && !viewModelObj->hasViewModel())
      viewModelObj = NULL;

   // Lens effects would darken or smear each face's edges, which would show as seams.
   Vector<PostEffect*> skipped;
   for (U32 i = 0, n = StringUnit::getUnitCount(mWideSkipEffects, " \t\n"); i < n; i++)
   {
      PostEffect *effect;
      if (Sim::findObject(StringUnit::getUnit(mWideSkipEffects, i, " \t\n"), effect) && !effect->isSkipped())
      {
         effect->setSkip(true);
         skipped.push_back(effect);
      }
   }

   GFXTarget *origTarget = GFX->getActiveRenderTarget();
   const F32 n = mLastCameraQuery.nearPlane, f = mLastCameraQuery.farPlane;

   // Planar reflections (water) are rendered for the camera's frustum and sampled at screen
   // positions, so each face needs its own, made with the face's field of view: the query's fov
   // is what the reflection manager and the reflectors build their frustums from.
   const F32 savedFov = mLastCameraQuery.fov;
   mLastCameraQuery.fov = 2.0f * mAtan(tanHalf);
   REFLECTMGR->setForceViewUpdates(true);
   if (viewModelObj)
      ShapeBase::smViewModelRender = ShapeBase::ViewModelHidden;
   const RectI faceRect(0, 0, faceSize, faceSize);

   // The front face goes last, so what callers read from getLastProjectionMatrix() and the like
   // is the view at the centre of the picture.
   static const U32 order[WideFaceCount] = { 5, 4, 3, 2, 1, 0 };
   for (U32 o = 0; o < WideFaceCount; o++)
   {
      const U32 face = order[o];
      if (!(faceMask & (1 << face)))
         continue;
      MatrixF rot(true);
      rot.setColumn(0, gFaceAxes[face][0]);
      rot.setColumn(1, gFaceAxes[face][1]);
      rot.setColumn(2, gFaceAxes[face][2]);
      mLastCameraQuery.cameraMatrix = base;
      mLastCameraQuery.cameraMatrix.mul(rot);

      Frustum frustum;
      frustum.set(false, -n * tanHalf, n * tanHalf, n * tanHalf, -n * tanHalf, n, f);

      // Each face is its own field, as each eye is in stereo: water copies the rendered scene
      // once per field for refraction, and must copy this face's, not the first face's.
      GFX->setActiveRenderTarget(mWideFaceTarget[face]);
      GFX->beginField();
      _internalRender(faceRect, faceRect, frustum);
      GFX->endField();
   }

   ShapeBase::smViewModelRender = ShapeBase::ViewModelWithScene;
   mLastCameraQuery.cameraMatrix = base;
   mLastCameraQuery.fov = savedFov;
   REFLECTMGR->setForceViewUpdates(false);
   for (U32 i = 0; i < skipped.size(); i++)
      skipped[i]->setSkip(false);

   // After the faces: post effects that compare with the previous frame (camera motion blur)
   // then see this view's camera from one frame to the next, as with the wide view off. What
   // callers read from getLastProjectionMatrix() and the like stays the front face's.
   const bool viewModel = viewModelObj && _renderWideViewModel(viewModelObj, controlRect.extent, base);
   mCameraZRot = savedZRot;

   // Fuse into the control.
   GFX->setActiveRenderTarget(origTarget);
   {
      GFXTransformSaver saver;
      GFX->setClipRect(updateRect);

      GFXVertexBufferHandle<GFXVertexPCT> verts(GFX, 4, GFXBufferTypeVolatile);
      verts.lock();
      const F32 l = controlRect.point.x, r = controlRect.point.x + controlRect.extent.x;
      const F32 t = controlRect.point.y, b = controlRect.point.y + controlRect.extent.y;
      verts[0].point.set(l, t, 0); verts[0].texCoord.set(-1,  1);
      verts[1].point.set(r, t, 0); verts[1].texCoord.set( 1,  1);
      verts[2].point.set(l, b, 0); verts[2].texCoord.set(-1, -1);
      verts[3].point.set(r, b, 0); verts[3].texCoord.set( 1, -1);
      for (U32 i = 0; i < 4; i++)
         verts[i].color = ColorI::WHITE;
      verts.unlock();

      GFX->setVertexBuffer(verts);
      GFX->setStateBlock(mWideSB);
      GFX->setShader(mWideShader);
      GFX->setShaderConstBuffer(mWideConsts);
      const MatrixF modelview = GFX->getProjectionMatrix() * GFX->getViewMatrix() * GFX->getWorldMatrix();
      mWideConsts->setSafe(mWideShader->getShaderConstHandle("$modelview"), modelview);
      mWideConsts->setSafe(mWideShader->getShaderConstHandle("$wideParams"),
         Point4F(edge.x, edge.y, d, 1.0f / tanHalf));
      mWideConsts->setSafe(mWideShader->getShaderConstHandle("$wideProjection"), F32(proj));
      mWideConsts->setSafe(mWideShader->getShaderConstHandle("$wideViewModel"), viewModel ? 1.0f : 0.0f);
      mWideConsts->setSafe(mWideShader->getShaderConstHandle("$wideViewModelUV"), mWideViewModelUV);

      // Every slot gets a texture: a face the picture doesn't reach is never sampled.
      U32 any = 0;
      while (!(faceMask & (1 << any)))
         any++;
      for (U32 i = 0; i < WideFaceCount; i++)
         GFX->setTexture(i, (faceMask & (1 << i)) ? mWideFaceTex[i] : mWideFaceTex[any]);
      GFX->setTexture(WideFaceCount, viewModel ? mWideViewModelTex : mWideFaceTex[any]);
      GFX->setTexture(WideFaceCount + 1, viewModel ? mWideViewModelMask : mWideFaceTex[any]);

      GFX->drawPrimitive(GFXTriangleStrip, 0, 2);
      for (U32 i = 0; i < WideFaceCount + 2; i++)
         GFX->setTexture(i, NULL);
   }

   mWideActive = true;
   mWideCamToWorld = base;
   mWideRect = controlRect;
   mWideEdge = edge;
   mSaveViewport = controlRect;
   return true;
}

//-----------------------------------------------------------------------------
// The view model.
//-----------------------------------------------------------------------------

BaseMatInstance* GuiTSCtrl::_wideViewModelMaterial(BaseMatInstance *mat)
{
   // Only coverage is wanted. The shadow material gives it for any mesh the view model has
   // (skinned, alpha tested, instanced), and writes alpha 1.
   ShadowMaterialHook *hook = static_cast<ShadowMaterialHook*>(mat->getHook(ShadowMaterialHook::Type));
   if (!hook)
   {
      hook = new ShadowMaterialHook;
      hook->init(mat);
      mat->addHook(hook);
   }
   return hook->getShadowMat(ShadowType_Spot);
}

bool GuiTSCtrl::_renderWideViewModel(ShapeBase *obj, const Point2I &size, const MatrixF &camToWorld)
{
   GFXDEBUGEVENT_SCOPE(GuiTSCtrl_RenderWideViewModel, ColorI::WHITE);

   // Only the part of the ordinary view the view model covers is rendered: its bounds, clipped
   // to the near plane (arms reach behind the eye) and projected, with a margin for animation.
   const F32 n = mLastCameraQuery.nearPlane, f = mLastCameraQuery.farPlane;
   const F32 top = n * mTan(mLastCameraQuery.fov * 0.5f);
   const F32 right = top * F32(size.x) / F32(size.y);
   Vector<Point3F> segments;
   Vector<F32> radii;
   if (!obj->getViewModelSegments(segments, radii))
      return false;
   MatrixF worldToCam = camToWorld;
   worldToCam.inverse();
   // Each segment with its radius is a capsule; its box in camera space, cut at the near plane,
   // contains it, and the box's corners bound its projection (x/y and z/y are monotonic in each
   // coordinate while y > 0).
   F32 x0 = F32_MAX, y0 = F32_MAX, x1 = -F32_MAX, y1 = -F32_MAX;
   F32 farthest = n;
   // Room around the guessed bounds, in pixels, in proportion to the view.
   const F32 margin = mMax(8.0f, 0.04f * F32(size.y));
   for (U32 i = 0; i < radii.size(); i++)
   {
      Point3F a, b;
      worldToCam.mulP(segments[2 * i], &a);
      worldToCam.mulP(segments[2 * i + 1], &b);
      // Padded: the mesh around a bone (a sleeve, a stock) reaches past the capsule guessed for
      // it, and a clipped edge shows.
      const F32 r = radii[i] * 1.5f + 0.02f;
      // In pieces about as long as the radius, so a long bone's boxes hug it.
      const U32 pieces = mClamp(S32(mCeil((b - a).len() / mMax(r, 0.001f))), 1, 8);
      for (U32 k = 0; k < pieces; k++)
      {
      const Point3F pa = a + (b - a) * (F32(k) / pieces), pb = a + (b - a) * (F32(k + 1) / pieces);
      Point3F lo(mMin(pa.x, pb.x) - r, mMin(pa.y, pb.y) - r, mMin(pa.z, pb.z) - r);
      Point3F hi(mMax(pa.x, pb.x) + r, mMax(pa.y, pb.y) + r, mMax(pa.z, pb.z) + r);
      if (hi.y <= n)
         continue;
      lo.y = mMax(lo.y, n);
      F32 bx0 = F32_MAX, by0 = F32_MAX, bx1 = -F32_MAX, by1 = -F32_MAX;
      for (U32 c = 0; c < 8; c++)
      {
         const Point3F p((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z);
         const F32 sx = (p.x / p.y * n / right * 0.5f + 0.5f) * size.x;
         const F32 sy = (0.5f - p.z / p.y * n / top * 0.5f) * size.y;
         bx0 = mMin(bx0, sx); bx1 = mMax(bx1, sx);
         by0 = mMin(by0, sy); by1 = mMax(by1, sy);
      }
      // Well off the screen on either axis (an upper arm below it, beside the eye), it isn't
      // seen. Just off it, its mesh can still reach in: as arms lower out of view their bones
      // leave first, and dropping them blinked the arms out for the last frames.
      if (bx1 < -margin || bx0 > size.x + margin || by1 < -margin || by0 > size.y + margin)
         continue;
      farthest = mMax(farthest, hi.y);
      x0 = mMin(x0, bx0); x1 = mMax(x1, bx1);
      y0 = mMin(y0, by0); y1 = mMax(y1, by1);
      }
   }
   const S32 rx0 = mClamp(S32(mFloor(x0 - margin)), 0, size.x), rx1 = mClamp(S32(mCeil(x1 + margin)), 0, size.x);
   const S32 ry0 = mClamp(S32(mFloor(y0 - margin)), 0, size.y), ry1 = mClamp(S32(mCeil(y1 + margin)), 0, size.y);
   if (x0 > x1 || rx1 - rx0 < 2 || ry1 - ry0 < 2)
      return false;

   // The textures only grow (in 64-pixel steps), or shrink when they're over twice what's
   // needed, so a bobbing weapon doesn't reallocate them; the rendered area is the needed one
   // widened to the textures' size.
   Point2I need(rx1 - rx0, ry1 - ry0);
   Point2I alloc = mWideViewModelTex.isNull() ? Point2I::Zero : Point2I(mWideViewModelTex.getWidth(), mWideViewModelTex.getHeight());
   if (need.x > alloc.x || need.y > alloc.y || alloc.x > size.x || alloc.y > size.y || alloc.x * alloc.y > 2 * need.x * need.y)
   {
      alloc.x = mMin(S32(mCeil(need.x * 1.1f / 64.0f)) * 64, size.x);
      alloc.y = mMin(S32(mCeil(need.y * 1.1f / 64.0f)) * 64, size.y);
      mWideViewModelTex = NULL;
   }
   const S32 ox = mClamp(rx0 - (alloc.x - need.x) / 2, 0, size.x - alloc.x);
   const S32 oy = mClamp(ry0 - (alloc.y - need.y) / 2, 0, size.y - alloc.y);
   mWideViewModelUV.set(F32(ox) / size.x, F32(oy) / size.y, F32(size.x) / alloc.x, F32(size.y) / alloc.y);

   if (mWideViewModelTex.isNull())
   {
      const Point2I &size = alloc;
      mWideViewModelTex.set(size.x, size.y, GFXFormatR8G8B8A8, &GFXRenderTargetSRGBProfile, avar("%s() - wide view model", __FUNCTION__), 1, 0);
      mWideViewModelMask.set(size.x, size.y, GFXFormatR8G8B8A8, &GFXRenderTargetProfile, avar("%s() - wide view model mask", __FUNCTION__), 1, 0);
      mWideViewModelDepth.set(size.x, size.y, GFXFormatD24S8, &GFXRenderTargetProfile, avar("%s() - wide view model depth", __FUNCTION__), 1, 0);
      mWideViewModelTarget = GFX->allocRenderToTextureTarget();
      mWideViewModelTarget->attachTexture(GFXTextureTarget::DepthStencil, mWideViewModelDepth);
      mWideViewModelTarget->attachTexture(GFXTextureTarget::Color0, mWideViewModelTex);
      mWideViewModelMaskTarget = GFX->allocRenderToTextureTarget();
      mWideViewModelMaskTarget->attachTexture(GFXTextureTarget::DepthStencil, mWideViewModelDepth);
      mWideViewModelMaskTarget->attachTexture(GFXTextureTarget::Color0, mWideViewModelMask);
   }
   if (gWideViewModelPass.isNull())
   {
      RenderPassManager *pass = new RenderPassManager();
      pass->registerObject();
      Sim::getRootGroup()->addObject(pass);
      pass->addManager(new RenderMeshMgr(RenderPassManager::RIT_Mesh, 0.5f, 0.5f));
      pass->addManager(new RenderTranslucentMgr());
      gWideViewModelPass = pass;
   }

   // The ordinary view, as with the wide view off, over that area alone and only as deep as the
   // view model, which culls nearly all the scene: the fuse uses only its view model pixels. Its
   // water is never shown, so it doesn't update reflections.
   Frustum frustum;
   frustum.set(false,
      -right + 2.0f * right * ox / size.x, -right + 2.0f * right * (ox + alloc.x) / size.x,
      top - 2.0f * top * oy / size.y, top - 2.0f * top * (oy + alloc.y) / size.y, n, mMin(f, farthest + 1.5f));
   const RectI rect(Point2I::Zero, alloc);

   const MatrixF savedModelview = mSaveModelview;
   const MatrixF savedProjection = mSaveProjection;
   const Point2F savedScale = mSaveWorldToScreenScale;
   const Frustum savedFrustum = mSaveFrustum;
   const F32 savedPriority = mReflectPriority;
   mReflectPriority = 0;
   mLastCameraQuery.cameraMatrix = camToWorld;

   GFXTarget *origTarget = GFX->getActiveRenderTarget();
   GFX->setActiveRenderTarget(mWideViewModelTarget);
   // HDR eye adaptation moves toward each render's brightness, and this one is mostly the view
   // model: it's tone mapped with the faces' exposure and leaves it be.
   PostEffect *adapt = NULL;
   if (SimGroup *hdr = dynamic_cast<SimGroup*>(Sim::findObject("HDRPostFX")))
      adapt = dynamic_cast<PostEffect*>(hdr->findObjectByInternalName(StringTable->insert("finalLum"), true));
   if (adapt && adapt->isSkipped())
      adapt = NULL;
   if (adapt)
      adapt->setSkip(true);
   GFX->beginField();
   _internalRender(rect, rect, frustum);
   GFX->endField();
   if (adapt)
      adapt->setSkip(false);

   mReflectPriority = savedPriority;
   mSaveModelview = savedModelview;
   mSaveProjection = savedProjection;
   mSaveWorldToScreenScale = savedScale;
   mSaveFrustum = savedFrustum;

   // The silhouette: the view model alone, with the same camera.
   {
      GFXTransformSaver saver;
      GFX->setActiveRenderTarget(mWideViewModelMaskTarget);
      GFX->setViewport(rect);
      GFX->clear(GFXClearTarget | GFXClearZBuffer | GFXClearStencil, ColorI(0, 0, 0, 0), 0.0f, 0);
      GFX->setFrustum(frustum);
      GFX->setWorldMatrix(worldToCam);

      SceneRenderState state(gClientSceneGraph, SPT_Diffuse, SceneCameraState::fromGFX(), gWideViewModelPass, false);
      state.getMaterialDelegate().bind(this, &GuiTSCtrl::_wideViewModelMaterial);
      ShapeBase::smViewModelRender = ShapeBase::ViewModelOnly;
      obj->prepRenderImage(&state);
      ShapeBase::smViewModelRender = ShapeBase::ViewModelWithScene;
      gWideViewModelPass->renderPass(&state);
   }

   GFX->setActiveRenderTarget(origTarget);
   return true;
}
