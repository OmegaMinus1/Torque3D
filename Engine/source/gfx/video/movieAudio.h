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

#ifndef _MOVIEAUDIO_H_
#define _MOVIEAUDIO_H_

#ifndef _PLATFORM_H_
#include "platform/platform.h"
#endif
#ifndef _TVECTOR_H_
#include "core/util/tVector.h"
#endif

/// The movie maker's sound (see MOVIE_AUDIO.md): the mix comes from the SFX system's
/// loopback device, one video frame's span at a time.
class FileStream;

namespace MovieAudio
{
   /// Write interleaved float samples as a WAV file: 16-bit PCM (clipped at full
   /// scale), or 32-bit float with @a asFloat. Returns false if the file can't be written.
   bool writeWav( const char* path, const F32* samples, U32 frames, U32 channels, U32 rate, bool asFloat );

   /// A WAV written as it goes: open(), write() any number of times, close() (which fills in the sizes).
   class WavWriter
   {
      FileStream* mStream;
      U32 mChannels, mRate, mFrames;
      bool mFloat, mOk;
   public:
      WavWriter() : mStream( NULL ), mChannels( 0 ), mRate( 0 ), mFrames( 0 ), mFloat( false ), mOk( false ) {}
      ~WavWriter() { close(); }
      bool open( const char* path, U32 channels, U32 rate, bool asFloat );
      bool write( const F32* samples, U32 frames );
      bool close();
      bool isOpen() const { return mStream != NULL; }
      U32 getFrames() const { return mFrames; }
   };

   /// @name Sound for a video capture (MOVIE_AUDIO.md)
   /// begin() puts the sound system on the loopback device and on the movie clock; a video capture
   /// under way then has each stepped frame's span of sound mixed (mixTo) and gets it as a WAV
   /// beside the movie, and inside it where the encoder can hold it. end() puts back the device
   /// there was. $pref::MovieMaker::audio 0 makes begin() do nothing.
   /// @{

   /// Switch to the loopback device (false, with a warning, if it can't: the capture goes on silent).
   bool begin();

   /// Back to the device there was before begin().
   void end();

   /// Sound is being mixed for captures.
   bool isActive();

   /// The mix's sample rate (0 when not active).
   U32 getRate();

   /// Mix until the track is @a seconds long (@a last: the capture's end): puts interleaved stereo in
   /// @a out (cleared first) and returns the sample frames. Sounds land later by the track's delay
   /// (resetTrack) plus $pref::MovieMaker::audioOffsetMs (negative: earlier), the device mixed that far
   /// ahead of the pictures.
   U32 mixTo( F64 seconds, Vector< F32 >& out, bool last = false );

   /// A new capture's track starts at 0, its sounds @a delaySeconds late (the frame grabber's lag).
   void resetTrack( F64 delaySeconds = 0.0 );

   /// The peak level of what's been mixed since resetTrack (0 .. 1+), and seconds mixed.
   F32 getPeak();
   F64 getSeconds();
   /// @}
}

#endif // _MOVIEAUDIO_H_
