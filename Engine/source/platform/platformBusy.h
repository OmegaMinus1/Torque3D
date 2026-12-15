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

#ifndef _PLATFORMBUSY_H_
#define _PLATFORMBUSY_H_

/// A heartbeat for long work on the main thread: loading scripts, levels and
/// resources blocks the event loop, so a busy pointer (the spinning logo)
/// would stop until the loop runs again. Places that do such work call
/// PlatformBusy::tick() now and then; it costs one test while nothing is
/// listening. The window manager installs smTick and sets smActive while it
/// has something to animate.
namespace PlatformBusy
{
   extern void (*smTick)();
   extern bool smActive;

   inline void tick()
   {
      if (smActive && smTick)
         smTick();
   }
}

#endif // _PLATFORMBUSY_H_
