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
#include "environment/waterFFT.h"

#include "gfx/gfxDevice.h"
#include "gfx/gfxDebugEvent.h"
#include "materials/shaderData.h"
#include "console/console.h"
#include "math/mMathFn.h"

GFX_ImplementTextureProfile( WaterFFTProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

WaterFFT::WaterFFT()
   : mShadersFailed( false ),
     mSize( 0 ),
     mLastTime( -1.0f )
{
}

WaterFFT::~WaterFFT()
{
}

bool WaterFFT::isSupported()
{
   return GFX && GFX->supportsCompute();
}

bool WaterFFT::_initPass( Pass& pass, const char* shaderDataName )
{
   ShaderData* data = NULL;
   if ( !Sim::findObject( shaderDataName, data ) )
   {
      Con::errorf( "WaterFFT - shader data '%s' not found", shaderDataName );
      return false;
   }
   pass.shader = data->getShader();
   if ( !pass.shader || !pass.shader->isComputeShader() )
   {
      Con::errorf( "WaterFFT - '%s' didn't compile as a compute shader", shaderDataName );
      pass.shader = NULL;
      return false;
   }
   pass.consts = pass.shader->allocConstBuffer();
   return pass.consts.isValid();
}

bool WaterFFT::_initShaders()
{
   if ( mSpectrum.shader )
      return true;
   if ( mShadersFailed )
      return false;
   if ( _initPass( mSpectrum, "WaterFFTSpectrumShader" ) &&
        _initPass( mLines, "WaterFFTLinesShader" ) &&
        _initPass( mUnpack, "WaterFFTUnpackShader" ) )
      return true;
   mSpectrum = mLines = mUnpack = Pass();
   mShadersFailed = true;
   return false;
}

bool WaterFFT::_sizeTextures( S32 size )
{
   if ( mSize == size && mSpec )
      return true;
   mSize = 0;
   mLastTime = -1.0f;
   const char* desc = "WaterFFT";
   bool ok = mSpec.set( size * Cascades, size, GFXFormatR32G32B32A32F, &WaterFFTProfile, desc );
   ok = ok && mSlopeAtlas.set( size * Cascades, size, GFXFormatR16G16B16A16F, &WaterFFTProfile, desc );
   for ( U32 i = 0; ok && i < Cascades; i++ )
   {
      ok = mDisp[i].set( size, size, GFXFormatR16G16B16A16F, &WaterFFTProfile, desc );
      ok = ok && mSlope[i].set( size, size, GFXFormatR16G16B16A16F, &WaterFFTProfile, desc );
   }
   if ( !ok )
   {
      Con::errorf( "WaterFFT - couldn't create its %d x %d textures", size, size );
      mSpec = NULL;
      return false;
   }
   mSize = size;
   return true;
}

void WaterFFT::_setConsts( Pass& p, const Settings& s, F32 time, S32 cascade, S32 vertical )
{
   GFXShader* sh = p.shader;
   GFXShaderConstBuffer* c = p.consts;
   const F32 angle = mDegToRad( s.windAngle );
   c->setSafe( sh->getShaderConstHandle( "$fftSize" ), mSize );
   c->setSafe( sh->getShaderConstHandle( "$patchSizes" ), s.patchSizes );
   c->setSafe( sh->getShaderConstHandle( "$time" ), time );
   c->setSafe( sh->getShaderConstHandle( "$spectrum" ),
               Point4F( s.windSpeed, s.fetch, s.gamma, s.heightScale ) );
   c->setSafe( sh->getShaderConstHandle( "$windDir" ), Point2F( mCos( angle ), mSin( angle ) ) );
   c->setSafe( sh->getShaderConstHandle( "$seed" ), s.seed );
   c->setSafe( sh->getShaderConstHandle( "$choppiness" ), s.choppiness );
   c->setSafe( sh->getShaderConstHandle( "$vertical" ), vertical );
   c->setSafe( sh->getShaderConstHandle( "$cascade" ), cascade );
   GFX->setShaderConstBuffer( c );
}

bool WaterFFT::update( const Settings& s, F32 time )
{
   if ( !isSupported() || !_initShaders() )
      return false;
   S32 size = mClamp( s.size, (S32)MinSize, (S32)MaxSize );
   size = 1 << getBinLog2( size );
   if ( !_sizeTextures( size ) )
      return false;
   if ( time == mLastTime )
      return true;
   mLastTime = time;

   GFXDEBUGEVENT_SCOPE( WaterFFT_update, ColorI( 0, 0, 255 ) );
   GFX->beginGpuTimer( "WaterFFT" );

   // The spectrum at this time, every cascade.
   GFX->setShader( mSpectrum.shader );
   _setConsts( mSpectrum, s, time, 0, 0 );
   GFX->setStorageTexture( 0, mSpec );
   GFX->dispatch( ( mSize * Cascades + 7 ) / 8, ( mSize + 7 ) / 8, 1 );

   // The inverse FFT in place: rows, then columns.
   GFX->setShader( mLines.shader );
   for ( S32 vertical = 0; vertical < 2; vertical++ )
   {
      _setConsts( mLines, s, time, 0, vertical );
      GFX->dispatch( mSize * Cascades, 1, 1 );
   }
   GFX->setStorageTexture( 0, NULL );

   // Each cascade's displacement, slopes and Jacobian.
   GFX->setShader( mUnpack.shader );
   GFX->setTexture( 0, mSpec );
   for ( S32 i = 0; i < Cascades; i++ )
   {
      _setConsts( mUnpack, s, time, i, 0 );
      GFX->setStorageTexture( 0, mDisp[i] );
      GFX->setStorageTexture( 1, mSlope[i] );
      GFX->setStorageTexture( 2, mSlopeAtlas );
      GFX->dispatch( ( mSize + 7 ) / 8, ( mSize + 7 ) / 8, 1 );
   }
   GFX->setStorageTexture( 0, NULL );
   GFX->setStorageTexture( 1, NULL );
   GFX->setStorageTexture( 2, NULL );
   GFX->setTexture( 0, NULL );

   GFX->endGpuTimer();
   return true;
}
