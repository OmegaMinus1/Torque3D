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


#ifndef _RTREFLECTIONS_H_
#define _RTREFLECTIONS_H_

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
#endif
#ifndef _MATTEXTURETARGET_H_
#include "materials/matTextureTarget.h"
#endif
#ifndef _RTLOCALLIGHTS_H_
#include "scene/rtLocalLights.h"
#endif

class SceneRenderState;
class RenderBinManager;

/// Ray traced reflections.
///
/// Once a frame, after the G-buffer and before the probes, three compute
/// passes run for the traced view (RTSceneManager::isTracedView):
///
///   trace     a ray from each glossy metal pixel, drawn from its GGX lobe,
///             shaded where it hits from the scene's hit tables (material,
///             sun with a shadow ray, skylight, or the GI volume where
///             RTGI runs)
///   temporal  blends into last frame's results, reprojected with the camera
///   spatial   an edge-aware a-trous blur in a few steps, guided by how
///             noisy each pixel is and reaching no further than the
///             surface is rough
///
/// The result is the #rtReflection target, which the probe pass reads in
/// place of its cubemaps' specular where a ray hit something; where rays
/// miss, the probes' cubemaps still answer. Only metal pixels trace, as
/// the probe pass gives other surfaces no environment specular.
///
/// Hits are shaded with their material's normal map, and lit by the sun,
/// the point and spot lights nearest the camera (reflectLights), the GI
/// volume or skylight, and their own glow.
///
/// The history is reprojected with the camera and with the motion of the
/// object under each pixel (rtMotion.hlsl).
///
/// Not covered yet: local probes at hits.
class RTReflections
{
public:
   /// @name Preferences ($pref::Video::RT::*)
   /// @{
   static bool smEnabled;         ///< reflections
   static F32 smMaxRoughness;     ///< reflectMaxRoughness, G-buffer roughness (0-1)
   static F32 smMaxDistance;      ///< reflectDistance, metres
   static bool smDenoise;         ///< reflectDenoise
   static S32 smHistoryFrames;    ///< reflectHistoryFrames
   static S32 smFilterSteps;      ///< reflectFilterSteps, a-trous steps (1-4)
   static S32 smMaxLights;        ///< reflectLights, point and spot lights at hits
   /// @}

   /// $RTReflections::debugMode: 1-9 debug views of the hit shading and
   /// the G-buffer (see rtReflectTraceC.hlsl); 11 history length; 12 no blur.
   static S32 smDebugMode;

   static RTReflections* get();
   static void shutdown();

   /// True if ray traced reflections run for this view.
   bool wantsReflections(const SceneRenderState* state) const;

   /// This frame's reflections for the traced view, or NULL. They match the
   /// G-buffer texel for texel; getViewport() is the view within them.
   GFXTextureObject* getReflection(const SceneRenderState* state) const;
   const RectI& getViewport() const { return mPrevViewport; }

   bool ran() const;
   bool shadersFailed() const { return mShadersFailed; }

private:
   RTReflections();
   ~RTReflections();

   void _onBin(RenderBinManager* bin, const SceneRenderState* state, bool isBinStart);
   bool _onDeviceEvent(GFXDevice::GFXDeviceEventType evt);
   void _render(const SceneRenderState* state);
   bool _initShaders();
   bool _sizeTextures(const Point2I& size);
   void _release();

   struct Pass
   {
      GFXShaderRef shader;
      GFXShaderConstBufferRef consts;
   };
   bool _initPass(Pass& pass, const char* shaderDataName);

   Pass mTrace;
   Pass mTemporal;
   Pass mSpatial;
   bool mShadersFailed;
   GFXStateBlockRef mSamplers;

   GFXTexHandle mRaw;            ///< This frame's rays.
   GFXTexHandle mHistory[2];     ///< Blended rays.
   GFXTexHandle mHistoryMeta[2]; ///< Frames blended, depth, luminance moments.
   GFXTexHandle mFilter[2];      ///< The a-trous steps' colour.
   GFXTexHandle mVariance[2];    ///< Their luminance variance.
   GFXTexHandle mGuide;          ///< Depth, normal and roughness, for the a-trous steps' edge tests.
   GFXTexHandle mReflection;
   U32 mCurrent;
   bool mHistoryValid;

   NamedTexTarget mTarget;

   U32 mRenderedFrame;
   bool mDone;
   U32 mFrameIndex;

   MatrixF mPrevWorldToScreen;
   Point3F mPrevEye;
   Point3F mPrevForward;
   RectI mPrevViewport;

   RTLocalLights mLights;

   static RTReflections* smInstance;
};

#endif // _RTREFLECTIONS_H_
