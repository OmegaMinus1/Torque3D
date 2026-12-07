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

#ifndef _RTLOCALLIGHTS_H_
#define _RTLOCALLIGHTS_H_

#ifndef _GFXSHADER_H_
#include "gfx/gfxShader.h"
#endif
#ifndef _ALIGNEDARRAY_H_
#include "core/util/tAlignedArray.h"
#endif
#ifndef _MBOX_H_
#include "math/mBox.h"
#endif

class SceneRenderState;
class SceneManager;

/// The point and spot lights a ray traced pass lights its hits with
/// (rtLocalLights.hlsl): those reaching an area, nearest the camera first,
/// with their brightness scaled as the deferred light shaders scale it.
///
/// Cookies are applied: spot lights' 2D ones, and point lights' cube maps
/// or paraboloid atlases, as their shadow type lays them out.
class RTLocalLights
{
public:
   enum { MaxLights = 32 };    ///< rtLocalLights.hlsl's RT_MAX_LIGHTS

   RTLocalLights();

   /// Gathers up to @a maxLights lights whose range reaches @a area; returns
   /// how many.
   U32 gather(const SceneRenderState* state, const Point3F& camera, const Box3F& area, S32 maxLights);
   U32 gather(SceneManager* scene, const Point3F& camera, const Box3F& area, S32 maxLights);

   /// Sets rtLightCount and the rtLight* arrays.
   void setConsts(GFXShader* shader, GFXShaderConstBuffer* consts) const;

   U32 getCount() const { return mCount; }

private:
   U32 mCount;
   AlignedArray<Point4F> mPos;      ///< xyz, radius
   AlignedArray<Point4F> mColor;    ///< colour times intensity, w casts shadows
   AlignedArray<Point4F> mDir;      ///< spot direction, w 1 for a spot
   AlignedArray<Point4F> mSpot;     ///< cos of the outer half angle, inner minus outer, cookie's bindless index or -1, a point cookie's layout
   /// @name The cookie's lookup: a spot's world to light projection (rows x,
   /// y and w), or a point light's world to light rotation (rows x, y, z)
   /// @{
   AlignedArray<Point4F> mCookieX;
   AlignedArray<Point4F> mCookieY;
   AlignedArray<Point4F> mCookieW;
   /// @}
};

#endif // _RTLOCALLIGHTS_H_
