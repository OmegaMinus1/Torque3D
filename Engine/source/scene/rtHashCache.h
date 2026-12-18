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

#ifndef _RTHASHCACHE_H_
#define _RTHASHCACHE_H_

#ifndef _GFXDEVICE_H_
#include "gfx/gfxDevice.h"
#endif
#ifndef _GFXACCELSTRUCTURE_H_
#include "gfx/gfxAccelStructure.h"
#endif
#ifndef _GFXSHADER_H_
#include "gfx/gfxShader.h"
#endif

/// A world-space radiance cache in a hash grid, for the path tracer's paths
/// to end in (scene/RADIANCE_CACHE.md). The shader side, and the layout of
/// its buffer, is rtHashCache.hlsl.
///
/// Each frame: paths add samples (hcAdd), resolve() folds them into each
/// cell's average, and paths read it (hcGet). A shader using it gets its
/// constants from setConsts().
class RTHashCache
{
public:
   /// @name Settings ($RTPathTrace::cache*), read by prepare()
   /// @{
   static S32 smSize;         ///< log2 of the slots (12-22).
   static F32 smScale;        ///< The smallest cell's side, metres.
   static F32 smAngle;        ///< A cell's side as a share of its distance from the camera.
   static S32 smSamples;      ///< The most samples a cell's average holds.
   static S32 smStale;        ///< Frames without samples before a cell is emptied.
   /// @}

   /// Threads each pass runs (rtHashCacheC.hlsl's HC_THREADS).
   static const U32 Threads = 65536;

   RTHashCache();
   ~RTHashCache();

   /// Takes the settings, and (re)creates and clears the buffer if its size
   /// changed or it has none. False if the device can't hold it (no
   /// compute, no buffer addresses) or a shader failed.
   bool prepare();
   /// As prepare(), with these values in place of the settings.
   bool prepare(U32 sizeLog2, F32 scale, F32 angle, U32 samples, U32 stale);

   /// Empties every cell.
   void clear();
   /// Folds this frame's samples into each cell's average, and empties
   /// cells that have had none for the stale frames. Between the passes
   /// that add samples and those that read them.
   void resolve();

   /// Sets rtHashCache.hlsl's constants on @a consts: the buffer, the
   /// settings prepare() took, and @a camera (cells grow with distance from
   /// it, so it must be the same for the frame's adds and reads).
   void setConsts(GFXShader* shader, GFXShaderConstBuffer* consts, const Point3F& camera) const;

   /// What the cache holds: @a cells in use, the @a samples in their
   /// averages, and the @a fresh cells that had samples on the last
   /// resolve. Waits for the GPU (a debugging aid). False if it can't.
   bool getStats(U32& cells, U32& samples, U32& fresh);

   bool isReady() const { return mBuffer.isValid(); }
   U32 getCells() const { return mCells; }
   U32 getBytes() const { return mCells * 36; }
   /// Frees the buffer (prepare() makes it again).
   void release();

private:
   struct Pass
   {
      GFXShaderRef shader;
      GFXShaderConstBufferRef consts;
   };
   bool _initShaders();
   bool _initPass(Pass& pass, const char* shaderDataName);
   void _run(Pass& pass);

   Pass mClear;
   Pass mResolve;
   Pass mStats;          ///< getStats(), made when first asked.
   Pass mStatsRead;
   bool mShadersFailed;
   GFXStorageBufferRef mBuffer;
   U32 mCells;
   F32 mScale;
   F32 mAngle;
   U32 mSamples;
   U32 mStale;
};

#endif // _RTHASHCACHE_H_
