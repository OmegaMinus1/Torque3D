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

#include "platform/platform.h"
#include "postFx/lensStarburst.h"

#include "console/consoleTypes.h"
#include "console/engineAPI.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxDebugEvent.h"
#include "materials/shaderData.h"
#include "math/mMathFn.h"

#include <complex>
#include <vector>

GFX_ImplementTextureProfile( LensStarburstGridProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

GFX_ImplementTextureProfile( LensStarburstKernelProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize,
                             GFXTextureProfile::NONE );

IMPLEMENT_CONOBJECT( LensStarburstPostEffect );

ConsoleDocClass( LensStarburstPostEffect,
   "@brief A lens's starburst: an aperture's diffraction pattern convolved with the bright HDR scene by FFT.\n\n"
   "The pattern is |FFT|^2 of an aperture of straight blades: a spike at right angles to each edge (2n of them "
   "for an odd number n), scaled per colour by wavelength. The scene's bright part, from sourceTarget, goes through "
   "a forward FFT, times the pattern's transform, and back, on the GPU each frame; the result is the named texture "
   "\"lensStarburst\", which this effect's own pass then adds to its target.\n\n"
   "It needs compute shaders; without them, or at intensity 0, it does nothing.\n\n"
   "@ingroup Rendering\n" );

namespace
{
   typedef std::complex<F64> Complex;

   /// An in-place radix-2 FFT of n values (a power of 2) stride apart.
   void fft1D( Complex *data, S32 n, S32 stride, bool inverse )
   {
      for ( S32 i = 1, j = 0; i < n; i++ )
      {
         S32 bit = n >> 1;
         for ( ; j & bit; bit >>= 1 )
            j ^= bit;
         j ^= bit;
         if ( i < j )
            std::swap( data[i * stride], data[j * stride] );
      }
      for ( S32 len = 2; len <= n; len <<= 1 )
      {
         const F64 angle = ( inverse ? 2.0 : -2.0 ) * M_PI / len;
         const Complex wLen( mCos( angle ), mSin( angle ) );
         for ( S32 i = 0; i < n; i += len )
         {
            Complex w( 1.0, 0.0 );
            for ( S32 k = 0; k < len / 2; k++ )
            {
               const Complex u = data[( i + k ) * stride];
               const Complex v = data[( i + k + len / 2 ) * stride] * w;
               data[( i + k ) * stride] = u + v;
               data[( i + k + len / 2 ) * stride] = u - v;
               w *= wLen;
            }
         }
      }
   }

   /// A forward FFT of a row-major grid of w x h.
   void fft2D( std::vector<Complex> &grid, S32 w, S32 h )
   {
      for ( S32 y = 0; y < h; y++ )
         fft1D( &grid[y * w], w, 1, false );
      for ( S32 x = 0; x < w; x++ )
         fft1D( &grid[x], h, w, false );
   }
}

LensStarburstPostEffect::LensStarburstPostEffect()
   : mBlades( 6 ),
     mRotation( 17.0f ),
     mSize( 0.12f ),
     mIntensity( 0.0f ),
     mThreshold( 1.0f ),
     mChromatic( true ),
     mShowPattern( false ),
     mSourceName( "hdrInitBloom" ),
     mShadersFailed( false ),
     mImageRect( 0, 0, GridW, GridH ),
     mCellPixels( 1, 1 ),
     mKernelBlades( -1 ),
     mKernelRotation( 0 ),
     mKernelSize( 0 ),
     mKernelChromatic( false ),
     mKernelCellPixels( 0, 0 ),
     mKernelReach( 0 )
{
}

LensStarburstPostEffect::~LensStarburstPostEffect()
{
}

void LensStarburstPostEffect::initPersistFields()
{
   addGroup( "Starburst" );
   addField( "blades", TypeS32, Offset( mBlades, LensStarburstPostEffect ),
      "The aperture's blades: 0 is round (rings, the Airy disc), 3 to 16 a polygon. An even number gives as many "
      "spikes, an odd one twice as many." );
   addField( "rotation", TypeF32, Offset( mRotation, LensStarburstPostEffect ),
      "The aperture's turn, degrees: where the spikes point." );
   addField( "size", TypeF32, Offset( mSize, LensStarburstPostEffect ),
      "How far the glare reaches from a light, a fraction of the screen's height (0.02 to 0.3)." );
   addField( "intensity", TypeF32, Offset( mIntensity, LensStarburstPostEffect ),
      "How much glare is added; 0 turns the effect off." );
   addField( "threshold", TypeF32, Offset( mThreshold, LensStarburstPostEffect ),
      "The brightness, after exposure, above which a pixel glares." );
   addField( "chromatic", TypeBool, Offset( mChromatic, LensStarburstPostEffect ),
      "Red spreads further than blue, as diffraction scales with wavelength: coloured fringes on the spikes." );
   addField( "showPattern", TypeBool, Offset( mShowPattern, LensStarburstPostEffect ),
      "Instead of the scene, one light in the middle of the screen: the pattern on its own, for tuning." );
   addField( "sourceTarget", TypeRealString, Offset( mSourceName, LensStarburstPostEffect ),
      "The named target the HDR scene comes from (without the #)." );
   endGroup( "Starburst" );

   Parent::initPersistFields();
}

bool LensStarburstPostEffect::onAdd()
{
   if ( !Parent::onAdd() )
      return false;
   mOutTarget.registerWithName( "lensStarburst" );
   return true;
}

void LensStarburstPostEffect::onRemove()
{
   mOutTarget.unregister();
   mOutTarget.release();
   mData = NULL;
   mOut = NULL;
   mKernel = NULL;
   Parent::onRemove();
}

bool LensStarburstPostEffect::_initPass( Pass &pass, const char *shaderDataName )
{
   ShaderData *data = NULL;
   if ( !Sim::findObject( shaderDataName, data ) )
   {
      Con::errorf( "LensStarburstPostEffect - shader data '%s' not found", shaderDataName );
      return false;
   }
   pass.shader = data->getShader();
   if ( !pass.shader || !pass.shader->isComputeShader() )
   {
      Con::errorf( "LensStarburstPostEffect - '%s' didn't compile as a compute shader", shaderDataName );
      return false;
   }
   pass.consts = pass.shader->allocConstBuffer();
   return true;
}

bool LensStarburstPostEffect::_initShaders()
{
   if ( mShadersFailed )
      return false;
   if ( mPack.shader && mLines.shader && mMultiply.shader )
      return true;
   if ( _initPass( mPack, "LensStarburstPackShader" ) &&
        _initPass( mLines, "LensStarburstLinesShader" ) &&
        _initPass( mMultiply, "LensStarburstMultiplyShader" ) )
      return true;
   mShadersFailed = true;
   return false;
}

bool LensStarburstPostEffect::_initTextures()
{
   if ( mData && mOut && mKernel )
      return true;
   const char *desc = "LensStarburst";
   bool ok = mData.set( GridW, GridH, GFXFormatR32G32B32A32F, &LensStarburstGridProfile, desc );
   ok = ok && mOut.set( GridW, GridH, GFXFormatR32G32B32A32F, &LensStarburstGridProfile, desc );
   ok = ok && mKernel.set( GridW, GridH, GFXFormatR32G32B32A32F, &LensStarburstKernelProfile, desc, 1 );
   if ( !ok )
   {
      Con::errorf( "LensStarburstPostEffect - couldn't create its %d x %d textures", (S32)GridW, (S32)GridH );
      mData = mOut = mKernel = NULL;
      return false;
   }
   mOutTarget.setTexture( mOut );
   mOutTarget.setViewport( RectI( 0, 0, GridW, GridH ) );
   mKernelBlades = -1;
   return true;
}

void LensStarburstPostEffect::_layout( const Point2I &sourceSize )
{
   // The image keeps reach cells clear on every side, so its glare doesn't
   // wrap round (the FFT's convolution is circular): with r the reach over
   // the height, padding p = r (H - 2p) down and r h / w (W - 2p) across.
   const F32 r = mClampF( mSize, 0.02f, 0.3f );
   const F32 aspect = F32( sourceSize.y ) / F32( getMax( sourceSize.x, 1 ) );
   const F32 padY = mCeil( r * GridH / ( 1.0f + 2.0f * r ) );
   const F32 padX = mCeil( r * aspect * GridW / ( 1.0f + 2.0f * r * aspect ) );
   mImageRect.set( padX, padY, GridW - 2.0f * padX, GridH - 2.0f * padY );
   mCellPixels.set( sourceSize.x / mImageRect.z, sourceSize.y / mImageRect.w );
   mKernelReach = r * sourceSize.y;
}

void LensStarburstPostEffect::_makeKernel()
{
   const S32 n = PatternSize;
   const S32 blades = mBlades <= 0 ? 0 : mClamp( mBlades, 3, 16 );
   // Wide in the pattern's grid: thin spikes, rings close together.
   const F64 radius = 64.0;
   const F64 turn = mDegToRad( (F64)mRotation );

   // The aperture: inside every blade's edge (or the circle), antialiased.
   std::vector<Complex> grid( n * n );
   for ( S32 y = 0; y < n; y++ )
   {
      for ( S32 x = 0; x < n; x++ )
      {
         const F64 px = x - n / 2 + 0.5, py = y - n / 2 + 0.5;
         F64 inside;
         if ( blades == 0 )
            inside = mClampF( F32( radius - mSqrtD( px * px + py * py ) + 0.5 ), 0.0f, 1.0f );
         else
         {
            inside = 1.0;
            for ( S32 k = 0; k < blades; k++ )
            {
               const F64 a = turn + 2.0 * M_PI * k / blades;
               const F64 edge = radius * mCos( M_PI / blades ) - ( px * mCos( a ) + py * mSin( a ) );
               inside = getMin( inside, (F64)mClampF( F32( edge + 0.5 ), 0.0f, 1.0f ) );
            }
         }
         grid[y * n + x] = Complex( inside, 0.0 );
      }
   }

   // Its diffraction pattern, |FFT|^2, centred (shifted by n / 2 both ways).
   fft2D( grid, n, n );
   std::vector<F64> pattern( n * n );
   for ( S32 y = 0; y < n; y++ )
      for ( S32 x = 0; x < n; x++ )
         pattern[( ( y + n / 2 ) % n ) * n + ( x + n / 2 ) % n] = std::norm( grid[y * n + x] );

   auto patternAt = [&]( F64 sx, F64 sy ) -> F64 {
      const S32 ix = (S32)mFloor( sx ), iy = (S32)mFloor( sy );
      if ( ix < 0 || iy < 0 || ix >= n - 1 || iy >= n - 1 )
         return 0.0;
      const F64 fx = sx - ix, fy = sy - iy;
      const F64 *p = &pattern[iy * n + ix];
      return ( p[0] * ( 1 - fx ) + p[1] * fx ) * ( 1 - fy ) + ( p[n] * ( 1 - fx ) + p[n + 1] * fx ) * fy;
   };

   // Per colour: the pattern at its wavelength's scale over the grid's
   // cells (screen pixels mapped to the pattern's 64-texel reach), faded out
   // before the reach, summing to 1, centred on cell (0, 0); then its
   // transform. The pattern is symmetric through its centre, so the
   // transform is real. Its central disc, where nearly all the light falls,
   // is left out: the scene already holds the light itself, and with it in
   // the spikes would be too faint to see at a game's brightness. What's
   // left is the spikes and rings, and they fade as 1 / d rather than the
   // physical 1 / d^2, so they reach the size asked for.
   const F64 scales[3] = { 1.0, 0.82, 0.69 };   // red, green, blue
   const F64 reach = 64.0;
   const F64 toPattern = reach / getMax( (F64)mKernelReach, 1.0 );
   std::vector<F32> texels( GridW * GridH * 4, 0.0f );
   std::vector<Complex> k( GridW * GridH );
   for ( S32 c = 0; c < 3; c++ )
   {
      const F64 s = mChromatic ? scales[c] : 0.82;
      F64 total = 0.0;
      for ( S32 gy = 0; gy < GridH; gy++ )
      {
         const S32 dy = gy < GridH / 2 ? gy : gy - GridH;
         for ( S32 gx = 0; gx < GridW; gx++ )
         {
            const S32 dx = gx < GridW / 2 ? gx : gx - GridW;
            const F64 u = dx * mCellPixels.x * toPattern, v = dy * mCellPixels.y * toPattern;
            const F64 d = mSqrtD( u * u + v * v );
            F64 value = 0.0;
            if ( d < reach )
            {
               // The core: about 1.22 n / (2 radius) = 2.4 pattern texels to the first dark ring.
               const F32 core = mClampF( F32( ( d / s - 2.4 ) / 3.6 ), 0.0f, 1.0f );
               value = patternAt( u / s + n / 2, v / s + n / 2 ) * mClampF( F32( ( reach - d ) / 8.0 ), 0.0f, 1.0f ) *
                       core * core * ( 3.0f - 2.0f * core ) * getMax( d, 1.0 ) / reach;
            }
            k[gy * GridW + gx] = Complex( value, 0.0 );
            total += value;
         }
      }
      if ( total > 0.0 )
         for ( size_t i = 0; i < k.size(); i++ )
            k[i] /= total;
      fft2D( k, GridW, GridH );
      for ( size_t i = 0; i < k.size(); i++ )
         texels[i * 4 + c] = (F32)k[i].real();
   }

   GFXLockedRect *rect = mKernel->lock();
   if ( rect && rect->bits )
   {
      for ( S32 y = 0; y < GridH; y++ )
         dMemcpy( rect->bits + y * rect->pitch, &texels[y * GridW * 4], GridW * 4 * sizeof( F32 ) );
      mKernel->unlock();
   }

   mKernelBlades = mBlades;
   mKernelRotation = mRotation;
   mKernelSize = mSize;
   mKernelChromatic = mChromatic;
   mKernelCellPixels = mCellPixels;
}

void LensStarburstPostEffect::_setConsts( Pass &p, S32 vertical, F32 direction )
{
   GFXShader *sh = p.shader;
   GFXShaderConstBuffer *c = p.consts;
   c->setSafe( sh->getShaderConstHandle( "$gridSize" ), Point2I( GridW, GridH ) );
   c->setSafe( sh->getShaderConstHandle( "$imageRect" ), mImageRect );
   c->setSafe( sh->getShaderConstHandle( "$threshold" ), mThreshold );
   c->setSafe( sh->getShaderConstHandle( "$intensity" ), mIntensity / F32( GridW * GridH ) );
   c->setSafe( sh->getShaderConstHandle( "$vertical" ), vertical );
   c->setSafe( sh->getShaderConstHandle( "$direction" ), direction );
   c->setSafe( sh->getShaderConstHandle( "$showPattern" ), (S32)mShowPattern );
   GFX->setShaderConstBuffer( c );
}

void LensStarburstPostEffect::process( const SceneRenderState *state, GFXTexHandle &inOutTex, const RectI *inTexViewport )
{
   if ( mIntensity <= 0.0f || !GFX->supportsCompute() || !_initShaders() || !_initTextures() )
      return;

   NamedTexTarget *source = NamedTexTarget::find( mSourceName );
   GFXTextureObject *sourceTex = source ? source->getTexture() : NULL;
   if ( !sourceTex )
      return;

   _layout( Point2I( sourceTex->getWidth(), sourceTex->getHeight() ) );
   if ( mKernelBlades != mBlades || mKernelRotation != mRotation || mKernelSize != mSize ||
        mKernelChromatic != mChromatic || mKernelCellPixels != mCellPixels )
      _makeKernel();

   {
      GFXDEBUGEVENT_SCOPE( LensStarburst_FFT, ColorI( 255, 200, 0 ) );
      GFX->beginGpuTimer( "PostFX/LensStarburst" );

      // The bright scene into the padded grid.
      GFX->setShader( mPack.shader );
      _setConsts( mPack, 0, -1.0f );
      GFX->setTexture( 0, sourceTex );
      GFX->setStorageTexture( 0, mData );
      GFX->dispatch( ( GridW + 7 ) / 8, ( GridH + 7 ) / 8, 1 );
      GFX->setTexture( 0, NULL );

      // Its transform: rows, then columns, in place.
      GFX->setShader( mLines.shader );
      _setConsts( mLines, 0, -1.0f );
      GFX->dispatch( GridH, 1, 1 );
      _setConsts( mLines, 1, -1.0f );
      GFX->dispatch( GridW, 1, 1 );
      GFX->setStorageTexture( 0, NULL );

      // Times the kernels', each colour its own.
      GFX->setShader( mMultiply.shader );
      _setConsts( mMultiply, 0, -1.0f );
      GFX->setTexture( 0, mData );
      GFX->setTexture( 1, mKernel );
      GFX->setStorageTexture( 0, mOut );
      GFX->dispatch( ( GridW + 7 ) / 8, ( GridH + 7 ) / 8, 1 );
      GFX->setTexture( 0, NULL );
      GFX->setTexture( 1, NULL );

      // And back.
      GFX->setShader( mLines.shader );
      _setConsts( mLines, 0, 1.0f );
      GFX->dispatch( GridH, 1, 1 );
      _setConsts( mLines, 1, 1.0f );
      GFX->dispatch( GridW, 1, 1 );
      GFX->setStorageTexture( 0, NULL );

      GFX->endGpuTimer();
   }

   // The pixel pass adds the grid's image part to the target.
   setShaderConst( "$imageRect", Point4F( mImageRect.x / GridW, mImageRect.y / GridH,
                                          mImageRect.z / GridW, mImageRect.w / GridH ) );
   Parent::process( state, inOutTex, inTexViewport );
}
