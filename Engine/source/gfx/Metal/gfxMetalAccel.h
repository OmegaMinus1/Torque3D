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

#ifndef _GFXMETALACCEL_H_
#define _GFXMETALACCEL_H_

#include "gfx/gfxAccelStructure.h"

struct GFXMetalAccelNative;

/// A Metal acceleration structure (gfxMetalAccel.mm). Bottom-level ones keep
/// their geometry's description for refits; top-level ones keep the
/// bottom-level structures their instances name, and their rows of the
/// device's instance table.
class GFXMetalAccelStructure : public GFXAccelStructure
{
public:
   explicit GFXMetalAccelStructure(Level level);
   ~GFXMetalAccelStructure();

   Level getLevel() const override { return mLevel; }
   U64 getMemorySize() const override;
   U32 getPrimitiveCount() const override { return mPrimitiveCount; }
   const String describeSelf() const override;

   GFXMetalAccelNative* getNative() const { return mNative; }
   /// After compaction: top-level structures that name it build again.
   void bumpVersion() { mVersion++; }

   Level mLevel;
   U32 mPrimitiveCount;
   bool mAllowUpdate;

private:
   GFXMetalAccelNative* mNative;
};

#endif // _GFXMETALACCEL_H_
