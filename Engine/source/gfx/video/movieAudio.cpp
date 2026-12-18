//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D fork's contributors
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

#include "gfx/video/movieAudio.h"
#include "core/stream/fileStream.h"
#include "console/console.h"
#include "math/mMathFn.h"

namespace
{
   void putU32( U8* p, U32 v ) { p[0] = (U8)v; p[1] = (U8)(v >> 8); p[2] = (U8)(v >> 16); p[3] = (U8)(v >> 24); }
   void putU16( U8* p, U16 v ) { p[0] = (U8)v; p[1] = (U8)(v >> 8); }
}

namespace
{
   void fillHeader( U8* header, U32 frames, U32 channels, U32 rate, bool asFloat )
   {
      const U32 bytesPerSample = asFloat ? 4 : 2;
      const U32 dataBytes = frames * channels * bytesPerSample;
      // RIFF header, "fmt " (format 1 PCM or 3 IEEE float), then "data". Little-endian.
      dMemcpy( header, "RIFF", 4 );
      putU32( header + 4, 36 + dataBytes );
      dMemcpy( header + 8, "WAVEfmt ", 8 );
      putU32( header + 16, 16 );
      putU16( header + 20, asFloat ? 3 : 1 );
      putU16( header + 22, (U16)channels );
      putU32( header + 24, rate );
      putU32( header + 28, rate * channels * bytesPerSample );
      putU16( header + 32, (U16)( channels * bytesPerSample ) );
      putU16( header + 34, (U16)( bytesPerSample * 8 ) );
      dMemcpy( header + 36, "data", 4 );
      putU32( header + 40, dataBytes );
   }
}

bool MovieAudio::WavWriter::open( const char* path, U32 channels, U32 rate, bool asFloat )
{
   close();
   if ( !path || !path[0] || channels == 0 || rate == 0 )
      return false;
   mStream = FileStream::createAndOpen( path, Torque::FS::File::Write );
   if ( !mStream )
   {
      Con::errorf( "MovieAudio: can't write %s", path );
      return false;
   }
   mChannels = channels; mRate = rate; mFloat = asFloat; mFrames = 0;
   U8 header[ 44 ];
   fillHeader( header, 0, channels, rate, asFloat );   // (sizes filled in by close)
   mOk = mStream->write( sizeof( header ), header );
   return mOk;
}

bool MovieAudio::WavWriter::write( const F32* samples, U32 frames )
{
   if ( !mStream || !mOk )
      return false;
   // Samples in blocks, converted to the file's little-endian form.
   const U32 bytesPerSample = mFloat ? 4 : 2;
   const U32 total = frames * mChannels;
   U8 block[ 4096 * 4 ];
   const U32 perBlock = sizeof( block ) / bytesPerSample;
   for ( U32 i = 0; mOk && i < total; i += perBlock )
   {
      const U32 n = getMin( perBlock, total - i );
      for ( U32 j = 0; j < n; j++ )
      {
         const F32 v = samples[ i + j ];
         if ( mFloat )
         {
            U32 bits;
            dMemcpy( &bits, &v, 4 );
            putU32( block + j * 4, bits );
         }
         else
         {
            const F32 c = mClampF( v, -1.0f, 1.0f );
            putU16( block + j * 2, (U16)(S16)mRound( c * 32767.0f ) );
         }
      }
      mOk = mStream->write( n * bytesPerSample, block );
   }
   if ( mOk )
      mFrames += frames;
   return mOk;
}

bool MovieAudio::WavWriter::close()
{
   if ( !mStream )
      return false;
   U8 header[ 44 ];
   fillHeader( header, mFrames, mChannels, mRate, mFloat );
   bool ok = mOk && mStream->setPosition( 0 ) && mStream->write( sizeof( header ), header );
   delete mStream;
   mStream = NULL;
   if ( !ok )
      Con::errorf( "MovieAudio: writing a WAV failed" );
   return ok;
}

bool MovieAudio::writeWav( const char* path, const F32* samples, U32 frames, U32 channels, U32 rate, bool asFloat )
{
   WavWriter w;
   return w.open( path, channels, rate, asFloat ) && w.write( samples, frames ) && w.close();
}

//-----------------------------------------------------------------------------
// Sound for a video capture
//-----------------------------------------------------------------------------

#include "sfx/sfxSystem.h"
#include "sfx/sfxDevice.h"
#include "sfx/sfxProvider.h"
#include "console/engineAPI.h"

namespace
{
   SFXProvider* sBefore = NULL;    // the device to come back to
   bool sActive = false;
   U32 sRate = 0;
   U64 sMixed = 0;                 // the track's sample frames so far
   S64 sLead = 0;                  // how far the sound runs behind the track (samples; negative: ahead)
   U64 sRendered = 0;              // sample frames the device has mixed since resetTrack
   Vector< F32 > sPending( __FILE__, __LINE__ );   // device frames mixed, not yet in the track
   F32 sPeak = 0.0f;
   Vector< F32 > sScratch( __FILE__, __LINE__ );
}

bool MovieAudio::begin()
{
   if ( sActive )
      return true;
   if ( !Con::getBoolVariable( "$pref::MovieMaker::audio", true ) )
      return false;
   if ( !SFX )
   {
      Con::warnf( "MovieAudio: no sound system; the movie will be silent." );
      return false;
   }

   SFXProvider* loopback = NULL;
   for ( S32 i = 0; i < SFXSystem::getProviderCount() && !loopback; i++ )
   {
      SFXProvider* p = SFXSystem::getProvider( i );
      if ( p && p->mLoopback )
         loopback = p;
   }
   SFXDevice* before = SFX->getDevice();
   sBefore = before ? before->getProvider() : NULL;
   if ( !loopback || !SFX->createDevice( loopback ) || !SFX->getDevice() || !SFX->getDevice()->isLoopback() )
   {
      Con::warnf( "MovieAudio: no loopback sound device (OpenAL Soft's ALC_SOFT_loopback); the movie will be silent." );
      if ( sBefore && SFX->getDevice() != before )
         SFX->createDevice( sBefore );
      sBefore = NULL;
      return false;
   }

   sRate = SFX->getDevice()->getLoopbackRate();
   sActive = true;
   SFXSystem::setMovieClock( true );
   resetTrack();
   Con::printf( "MovieAudio: sound is mixed for the movie, %u Hz stereo", sRate );
   return true;
}

void MovieAudio::end()
{
   if ( !sActive )
      return;
   sActive = false;
   SFXSystem::setMovieClock( false );
   if ( SFX )
   {
      if ( sBefore )
         SFX->createDevice( sBefore );
      else
         SFX->deleteDevice();
   }
   sBefore = NULL;
   sRate = 0;
}

bool MovieAudio::isActive()
{
   return sActive && SFX && SFX->getDevice() && SFX->getDevice()->isLoopback();
}

U32 MovieAudio::getRate()
{
   return isActive() ? sRate : 0;
}

void MovieAudio::resetTrack( F64 delaySeconds )
{
   sMixed = 0;
   sRendered = 0;
   sPeak = 0.0f;
   sPending.clear();
   const F64 lead = delaySeconds + Con::getFloatVariable( "$pref::MovieMaker::audioOffsetMs", 0.0f ) / 1000.0;
   sLead = (S64)mFloor( lead * ( sRate ? sRate : 48000 ) + 0.5 );
}

// A sound starts at whatever sample the device has mixed to when it's played, and the track is the
// device's mix sample for sample: a sound is moved later by mixing the device further ahead of the
// pictures (sLead), what's past them held in sPending; earlier, by mixing it behind. The last call
// mixes the device out to the end, so the track is as long as the pictures.
U32 MovieAudio::mixTo( F64 seconds, Vector< F32 >& out, bool last )
{
   out.clear();
   if ( !isActive() )
      return 0;

   const S64 want = (S64)mFloor( seconds * sRate + 0.5 );
   S64 deviceWant = want + sLead;
   if ( last && deviceWant < want )
      deviceWant = want;
   if ( deviceWant > (S64)sRendered )
   {
      const U32 m = (U32)( deviceWant - (S64)sRendered );
      sScratch.setSize( m * 2 );
      if ( !SFX->getDevice()->renderLoopback( sScratch.address(), m ) )
      {
         Con::errorf( "MovieAudio: the loopback mix failed" );
         return 0;
      }
      sRendered += m;
      const U32 at = sPending.size();
      sPending.setSize( at + m * 2 );
      dMemcpy( sPending.address() + at, sScratch.address(), m * 2 * sizeof( F32 ) );
   }

   if ( want <= (S64)sMixed )
      return 0;
   const U32 asked = (U32)( want - (S64)sMixed ), held = (U32)sPending.size() / 2;
   const U32 n = asked < held ? asked : held;
   if ( !n )
      return 0;
   out.setSize( n * 2 );
   dMemcpy( out.address(), sPending.address(), n * 2 * sizeof( F32 ) );
   sPending.erase( 0, n * 2 );
   for ( U32 i = 0; i < n * 2; i++ )
      sPeak = getMax( sPeak, mFabs( out[ i ] ) );
   sMixed += n;
   return n;
}

F32 MovieAudio::getPeak()
{
   return sPeak;
}

F64 MovieAudio::getSeconds()
{
   return sRate ? (F64)sMixed / (F64)sRate : 0.0;
}

DefineEngineFunction( movieAudioBegin, bool, (), ,
   "Mix sound into video captures (gfx/video/MOVIE_AUDIO.md): the sound system moves to the loopback "
   "device and to the movie's clock, so every capture after this records the sound of each frame's "
   "step, in sync however long a frame takes, as <movie>.wav (or audio.wav beside PNG frames) and "
   "inside an .ogv. Sounds playing carry over. Off with $pref::MovieMaker::audio 0.\n"
   "@return False (and the captures are silent) if there's no loopback device.\n"
   "@see movieAudioEnd\n@ingroup Rendering" )
{
   return MovieAudio::begin();
}

DefineEngineFunction( movieAudioEnd, void, (), ,
   "Back to the sound device there was before movieAudioBegin(), on real time.\n"
   "@ingroup Rendering" )
{
   MovieAudio::end();
}

DefineEngineFunction( getVideoCaptureAudioStats, String, (), ,
   "The sound of the capture under way (or the last one): seconds mixed TAB peak level in dB "
   "(0 is full scale) TAB 1 if sound is being mixed.\n@ingroup Rendering" )
{
   const F32 peak = MovieAudio::getPeak();
   const F32 db = peak > 0.0f ? 20.0f * mLog( peak ) / mLog( 10.0f ) : -144.0f;
   return String::ToString( "%.3f\t%.1f\t%d", MovieAudio::getSeconds(), db, MovieAudio::isActive() ? 1 : 0 );
}
