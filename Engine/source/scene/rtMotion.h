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

#ifndef _RTMOTION_H_
#define _RTMOTION_H_

#ifndef _GFXDEVICE_H_
#include "gfx/gfxDevice.h"
#endif
#ifndef _GFXTEXTUREHANDLE_H_
#include "gfx/gfxTextureHandle.h"
#endif
#ifndef _GFXSHADER_H_
#include "gfx/gfxShader.h"
#endif
#ifndef _MATTEXTURETARGET_H_
#include "materials/matTextureTarget.h"
#endif

class SceneRenderState;
class RenderBinManager;

/// Where each G-buffer pixel of the traced view was last frame.
///
/// Once a frame, after the G-buffer, a compute pass reprojects every pixel
/// with the camera and with the object under it: a short ray from the eye
/// finds the object, whose motion (RTSceneManager's object motion table)
/// moves the point back (rtMotion.hlsl). Rays are only cast inside the
/// boxes of objects that moved. The result is the #rtVelocity target,
/// RGBA16F, texel for texel with the G-buffer:
///
///   x, y  where the point was last frame minus where it is now, in pixels
///   z     its linear depth then (of the far plane), to tell disocclusion
///   w     1 where x, y and z hold; 0 where the point was behind the camera
///         or there is no last frame (the first, or the viewport changed)
///
/// The denoisers (RTLighting, RTReflections) reproject their history by it,
/// and camera motion blur reads it for moving objects. Skinned meshes move
/// as their object does: their animation isn't in it.
class RTMotion
{
public:
   static RTMotion* get();
   static void shutdown();

   /// This frame's velocity for the traced view, computing it if it isn't
   /// yet; NULL if it can't be (no ray tracing, or its shader failed).
   GFXTextureObject* update(const SceneRenderState* state);

   /// True if the #rtVelocity target holds this frame's.
   bool isCurrent() const;

private:
   RTMotion();
   ~RTMotion();

   void _onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart);
   bool _onDeviceEvent(GFXDevice::GFXDeviceEventType evt);
   bool _initShader();
   void _release();

   GFXShaderRef mShader;
   GFXShaderConstBufferRef mConsts;
   bool mShaderFailed;

   GFXTexHandle mVelocity;
   NamedTexTarget mTarget;
   U32 mRenderedFrame;         ///< RTSceneManager frame mVelocity is for.

   /// @name Last frame's camera
   /// @{
   bool mPrevValid;
   U32 mPrevFrame;
   MatrixF mPrevWorldToScreen;
   Point3F mPrevEye;
   Point3F mPrevForward;
   RectI mPrevViewport;
   /// @}

   static RTMotion* smInstance;
};

#endif // _RTMOTION_H_
