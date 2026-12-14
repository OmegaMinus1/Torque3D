//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D fork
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

#ifndef _LENSSTARBURST_H_
#define _LENSSTARBURST_H_

#ifndef _POST_EFFECT_H_
#include "postFx/postEffect.h"
#endif
#ifndef _MATTEXTURETARGET_H_
#include "materials/matTextureTarget.h"
#endif

/// A lens's starburst: the diffraction pattern of an aperture of straight
/// blades (|FFT|^2 of the aperture: a spike at right angles to each edge,
/// 2n of them for an odd n), scaled per colour by wavelength, convolved with
/// the bright part of the HDR scene by FFT on the GPU.
///
/// The kernel is made on the CPU when the blades, size or fringes change.
/// Each frame the bright half-resolution scene (sourceTarget, after
/// threshold) goes into a padded grid of gridSize cells, through a forward
/// FFT, times the kernel's transform, and back. The result is the named
/// texture "lensStarburst"; the effect's own pixel pass then adds it to its
/// target (the bloom, which the HDR combine adds to the scene).
///
/// Needs compute shaders; without them, or at intensity 0, it does nothing.
class LensStarburstPostEffect : public PostEffect
{
   typedef PostEffect Parent;

public:
   enum { GridW = 512, GridH = 256, PatternSize = 256 };

   LensStarburstPostEffect();
   virtual ~LensStarburstPostEffect();

   DECLARE_CONOBJECT( LensStarburstPostEffect );
   static void initPersistFields();

   bool onAdd() override;
   void onRemove() override;

   void process( const SceneRenderState *state, GFXTexHandle &inOutTex, const RectI *inTexViewport = NULL ) override;

protected:
   struct Pass
   {
      GFXShaderRef shader;
      GFXShaderConstBufferRef consts;
   };

   bool _initPass( Pass &pass, const char *shaderDataName );
   bool _initShaders();
   bool _initTextures();
   /// The padding (cells) that keeps the glare of the image from wrapping round.
   void _layout( const Point2I &sourceSize );
   void _makeKernel();
   void _setConsts( Pass &pass, S32 vertical, F32 direction );

   // Fields
   S32 mBlades;            ///< 0: round (the Airy disc's rings); 3 and up: a polygon
   F32 mRotation;          ///< Degrees
   F32 mSize;              ///< How far the glare reaches, a fraction of the screen's height
   F32 mIntensity;
   F32 mThreshold;         ///< Brightness (after exposure) below which nothing glares
   bool mChromatic;        ///< Red spreads further than blue: coloured spikes
   bool mShowPattern;      ///< One light in the middle of the screen instead of the scene
   String mSourceName;     ///< The named target the bright scene comes from

   Pass mPack, mLines, mMultiply;
   bool mShadersFailed;
   GFXTexHandle mData;     ///< The scene's grid and its transform: R + iG, B + i0
   GFXTexHandle mOut;      ///< The convolved grid: R, G, B in x, y, z after the inverse
   GFXTexHandle mKernel;   ///< The kernels' transforms, real: Kr, Kg, Kb
   NamedTexTarget mOutTarget;

   Point4F mImageRect;     ///< The image's cells in the grid: x, y, width, height
   Point2F mCellPixels;    ///< Screen pixels a cell, across and down

   // What the kernel was made for
   S32 mKernelBlades;
   F32 mKernelRotation;
   F32 mKernelSize;
   bool mKernelChromatic;
   Point2F mKernelCellPixels;
   F32 mKernelReach;       ///< Screen pixels the glare reaches
};

#endif // _LENSSTARBURST_H_
