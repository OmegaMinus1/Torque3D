//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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

#include "tGL.h"

#include "core/strings/stringFunctions.h"
#include "console/console.h"

#if defined(TORQUE_OS_WIN)
#include "tWGL.h"
#elif defined(TORQUE_OS_LINUX)
#include "tXGL.h"
#include <SDL.h>
#endif

namespace GL
{
   void gglPerformBinds()
   {
#if defined(TORQUE_OS_LINUX)
      // Through SDL: its context is GLX on X11 but EGL on Wayland, and
      // gladLoadGL() only knows glXGetProcAddress.
      if (!gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress))
#else
      if (!gladLoadGL())
#endif
      {
	     AssertFatal(false, "Unable to load GLAD. Make sure your OpenGL drivers are up to date!");
      }
   }

   void gglPerformExtensionBinds(void *context)
   {
#if defined(TORQUE_OS_WIN)
      if (!gladLoadWGL((HDC)context))
      {
         AssertFatal(false, "Unable to load WGL in GLAD. Make sure your OpenGL drivers are up to date!");
      }
#elif defined(TORQUE_OS_LINUX)
      // GLX needs an X display. Under Wayland with no X server (no DISPLAY) there is none, and glad would pass a
      // null display to Xlib and crash: the GLX extensions then stay unloaded (the GL context is SDL's EGL one).
      static Display* sDisplay = XOpenDisplay(NULL);
      if (sDisplay == NULL)
      {
         Con::warnf("OpenGL: no X display, so the GLX extensions are not loaded");
         return;
      }
      if (!gladLoadGLX(sDisplay, DefaultScreen(sDisplay)))
      {
         AssertFatal(false, "Unable to load GLX in GLAD. Make sure your OpenGL drivers are up to date!");
      }
#endif
   }
}

