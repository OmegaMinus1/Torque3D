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

/// The movie maker's sound (see MOVIE_AUDIO.md): the mix comes from the SFX system's
/// loopback device, one video frame's span at a time.
namespace MovieAudio
{
   /// Write interleaved float samples as a WAV file: 16-bit PCM (clipped at full
   /// scale), or 32-bit float with @a asFloat. Returns false if the file can't be written.
   bool writeWav( const char* path, const F32* samples, U32 frames, U32 channels, U32 rate, bool asFloat );
}

#endif // _MOVIEAUDIO_H_
