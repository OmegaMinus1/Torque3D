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

bool MovieAudio::writeWav( const char* path, const F32* samples, U32 frames, U32 channels, U32 rate, bool asFloat )
{
   if ( !path || !path[0] || channels == 0 || rate == 0 )
      return false;

   const U32 bytesPerSample = asFloat ? 4 : 2;
   const U32 dataBytes = frames * channels * bytesPerSample;

   // RIFF header, "fmt " (format 1 PCM or 3 IEEE float), then "data". Little-endian.
   U8 header[ 44 ];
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

   FileStream* stream = FileStream::createAndOpen( path, Torque::FS::File::Write );
   if ( !stream )
   {
      Con::errorf( "MovieAudio: can't write %s", path );
      return false;
   }

   bool ok = stream->write( sizeof( header ), header );

   // Samples in blocks, converted to the file's little-endian form.
   const U32 total = frames * channels;
   U8 block[ 4096 * 4 ];
   const U32 perBlock = sizeof( block ) / bytesPerSample;
   for ( U32 i = 0; ok && i < total; i += perBlock )
   {
      const U32 n = getMin( perBlock, total - i );
      for ( U32 j = 0; j < n; j++ )
      {
         const F32 s = samples[ i + j ];
         if ( asFloat )
         {
            U32 bits;
            dMemcpy( &bits, &s, 4 );
            putU32( block + j * 4, bits );
         }
         else
         {
            const F32 c = mClampF( s, -1.0f, 1.0f );
            putU16( block + j * 2, (U16)(S16)mRound( c * 32767.0f ) );
         }
      }
      ok = stream->write( n * bytesPerSample, block );
   }

   delete stream;
   if ( !ok )
      Con::errorf( "MovieAudio: writing %s failed", path );
   return ok;
}
