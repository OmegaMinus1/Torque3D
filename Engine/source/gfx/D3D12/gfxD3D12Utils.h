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

#ifndef _GFXD3D12UTILS_H_
#define _GFXD3D12UTILS_H_

#include "console/console.h"

// The D3D12 device is a skeleton: every GFX entry point exists and returns a
// safe default, so the class hierarchy is complete and the backend can be
// filled in one milestone at a time (see STATUS.md). Entry points that still
// need a real implementation call this; it warns once per call site, so a
// run on the skeleton lists what it touched without flooding the console.
#define GFXD3D12_NOT_IMPLEMENTED() \
   do { \
      static bool sWarned = false; \
      if (!sWarned) \
      { \
         sWarned = true; \
         Con::warnf("D3D12: %s is not implemented yet", __FUNCTION__); \
      } \
   } while (0)

#endif // _GFXD3D12UTILS_H_
