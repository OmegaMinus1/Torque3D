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

#ifndef _RTWATERREFLECTIONS_H_
#define _RTWATERREFLECTIONS_H_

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
#ifndef _MPLANE_H_
#include "math/mPlane.h"
#endif
#ifndef _RTLOCALLIGHTS_H_
#include "scene/rtLocalLights.h"
#endif

class Frustum;
class SceneRenderState;

/// Ray traced water reflections.
///
/// PlaneReflector (water) asks for its reflection texture here in place of
/// rendering the scene mirrored in its plane, when ray tracing is on: one
/// compute pass (rtReflectTraceC.hlsl built with RT_WATER) traces, from
/// each texel, the camera ray mirrored in the plane, and shades what it
/// hits as RTReflections shades its hits (material, sun with a shadow ray,
/// the nearest point and spot lights, the GI volume or skylight, glow).
/// Misses see the skylight. Each texel is the reflection at the screen
/// position it covers, so the water shader reads it as it reads the
/// rendered one.
///
/// Reflections render before the frame's scene is gathered, when the TLAS
/// and hit tables are still last frame's and may name memory that is gone,
/// so a trace asked for then is dispatched once RTSceneManager has built
/// this frame's, before the water draws. Mirror reflections need no
/// denoising.
class RTWaterReflections
{
public:
   /// $pref::Video::RT::waterReflections
   static bool smEnabled;
   /// $pref::Video::RT::waterReflectSize: the largest side traced, 0 for none.
   static S32 smMaxSize;
   /// $pref::Video::RT::calmWater
   static bool smCalm;
   /// $pref::Water::calm: the same calm water without ray tracing.
   static bool smCalmRaster;

   /// True if water drawn in @a state lies calm as the path tracer traces it: a diffuse view, with ray tracing on
   /// ($pref::Video::RT::calmWater) or off ($pref::Water::calm), not one the path tracer draws (which keeps its own way). The raster's waves, an FFT ocean's displacement,
   /// ripples and crest foam are left off then: a flat surface with the ocean's slopes for its normals.
   static bool isCalm(const SceneRenderState* state);

   static RTWaterReflections* get();
   static void shutdown();

   /// True if water reflections are traced on this device and frame.
   bool wantsReflections() const;

   /// Traces the scene mirrored in @a plane (world space), as seen from the
   /// camera at @a cameraToWorld through @a frustum, into @a target (made or
   /// resized to @a size), now if this frame's TLAS is built, otherwise as
   /// soon as it is. False if it couldn't.
   bool trace(const PlaneF& plane, const MatrixF& cameraToWorld, const Frustum& frustum,
              const Point2I& size, GFXTexHandle& target);

   bool shadersFailed() const { return mShadersFailed; }

private:
   /// A trace's view, captured when the reflection asks for it.
   struct Trace
   {
      GFXTexHandle target;
      Point2I size;
      MatrixF cameraToWorld;
      MatrixF screenToCamera;
      Point3F eye;
      Point3F forward;
      Point2F nearFar;
      F32 pixelSpread;
      Point4F waterPlane;
      Point3F toSun;
      Point3F sunColor;
      bool sunShadows;
   };

   RTWaterReflections();
   ~RTWaterReflections();

   bool _onDeviceEvent(GFXDevice::GFXDeviceEventType evt);
   void _onSceneUpdated();
   void _dispatch(const Trace& t);
   bool _initShader();
   void _release();

   GFXShaderRef mShader;
   GFXShaderConstBufferRef mConsts;
   GFXStateBlockRef mSamplers;
   bool mShadersFailed;
   RTLocalLights mLights;
   Vector<Trace> mPending;   ///< Waiting for this frame's TLAS.

   static RTWaterReflections* smInstance;
};

#endif // _RTWATERREFLECTIONS_H_
