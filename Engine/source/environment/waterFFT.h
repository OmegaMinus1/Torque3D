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

#ifndef _WATERFFT_H_
#define _WATERFFT_H_

#ifndef _GFXTEXTUREHANDLE_H_
#include "gfx/gfxTextureHandle.h"
#endif
#ifndef _GFXSHADER_H_
#include "gfx/gfxShader.h"
#endif
#ifndef _MPOINT4_H_
#include "math/mPoint4.h"
#endif

/// An ocean from its spectrum on the GPU (Tessendorf): the JONSWAP spectrum
/// of a wind, sampled into four cascades that each tile at their own patch
/// size, turned each frame at the waves' deep-water speeds and brought back
/// by an inverse FFT into displacement (sideways and up), slopes and the
/// Jacobian (where the surface folds: foam). Compute shaders only
/// (GFXDevice::supportsCompute()); WaterPlane draws its fftOcean with it.
class WaterFFT
{
public:
   enum { Cascades = 4, MinSize = 16, MaxSize = 512 };

   struct Settings
   {
      S32 size = 256;                    ///< Texels a side, a power of 2.
      F32 windSpeed = 7.5f;              ///< m/s, 10 m up.
      F32 windAngle = 0.0f;              ///< Degrees round from +x towards +y the waves travel.
      F32 fetch = 50000.0f;              ///< How far the wind has blown over open water, m.
      F32 gamma = 3.3f;                  ///< JONSWAP peak enhancement.
      F32 choppiness = 1.5f;             ///< Sideways movement: sharper crests.
      F32 heightScale = 1.0f;
      Point4F patchSizes = Point4F( 512.0f, 128.0f, 32.0f, 8.0f );   ///< Metres, large to small.
      F32 foamBias = 0.38f;              ///< Foam where the Jacobian drops below this...
      F32 foamScale = 4.0f;              ///< ...this fast.
      S32 seed = 1337;
   };

   WaterFFT();
   ~WaterFFT();

   /// True if the device runs compute shaders.
   static bool isSupported();

   /// Brings the cascades to @a time (seconds), once a frame for any time;
   /// false if it can't (no compute, a shader failed).
   bool update( const Settings& settings, F32 time );

   GFXTextureObject* getDisplacement( U32 i ) const { return mDisp[i]; }
   GFXTextureObject* getSlopes( U32 i ) const { return mSlope[i]; }
   /// Every cascade's slopes and Jacobian side by side, cascade i at x from
   /// i * size: one texture for the path tracer, whose slots are full.
   GFXTextureObject* getSlopeAtlas() const { return mSlopeAtlas; }

private:
   struct Pass
   {
      GFXShaderRef shader;
      GFXShaderConstBufferRef consts;
   };

   bool _initPass( Pass& pass, const char* shaderDataName );
   bool _initShaders();
   bool _sizeTextures( S32 size );
   void _setConsts( Pass& pass, const Settings& s, F32 time, S32 cascade, S32 vertical );

   Pass mSpectrum, mLines, mUnpack;
   bool mShadersFailed;
   GFXTexHandle mSpec;                   ///< The cascades side by side: h + i Dx, Dy.
   GFXTexHandle mDisp[Cascades];
   GFXTexHandle mSlope[Cascades];
   GFXTexHandle mSlopeAtlas;
   S32 mSize;
   F32 mLastTime;
};

#endif // _WATERFFT_H_
