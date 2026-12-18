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
#include "scene/rtHashCache.h"

#include "materials/shaderData.h"
#include "gfx/gfxTextureHandle.h"
#include "gfx/gfxTextureProfile.h"
#include "gfx/bitmap/gBitmap.h"
#include "console/consoleTypes.h"
#include "console/sim.h"
#include "console/engineAPI.h"
#include "core/module.h"

GFX_ImplementTextureProfile( RTHashCacheStatsProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

S32 RTHashCache::smSize = 20;
F32 RTHashCache::smScale = 0.25f;
F32 RTHashCache::smAngle = 0.01f;
S32 RTHashCache::smSamples = 1024;
S32 RTHashCache::smStale = 64;

MODULE_BEGIN( RTHashCache )

   MODULE_INIT
   {
      Con::addVariable( "$RTPathTrace::cacheSize", TypeS32, &RTHashCache::smSize,
         "log2 of the cells the path tracer's radiance cache holds (12-22; 20 by default, a million cells, "
         "36 MB).\n@ingroup Rendering" );
      Con::addVariable( "$RTPathTrace::cacheScale", TypeF32, &RTHashCache::smScale,
         "The side of the radiance cache's smallest cells, metres (0.25 by default); cells farther from the "
         "camera are larger (cacheAngle).\n@ingroup Rendering" );
      Con::addVariable( "$RTPathTrace::cacheAngle", TypeF32, &RTHashCache::smAngle,
         "A radiance cache cell's side as a share of its distance from the camera (0.01 by default: 1 m at "
         "100 m), in powers of two from cacheScale.\n@ingroup Rendering" );
      Con::addVariable( "$RTPathTrace::cacheSamples", TypeS32, &RTHashCache::smSamples,
         "The most samples a radiance cache cell's average holds (1-65535; 1024 by default): fewer, its light "
         "follows changes sooner and is noisier.\n@ingroup Rendering" );
      Con::addVariable( "$RTPathTrace::cacheStale", TypeS32, &RTHashCache::smStale,
         "Frames a radiance cache cell keeps its light with no new samples before it is emptied (64 by "
         "default).\n@ingroup Rendering" );
   }

MODULE_END;

RTHashCache::RTHashCache()
   : mShadersFailed(false), mCells(0), mScale(0.25f), mAngle(0.01f), mSamples(1024), mStale(64)
{
}

RTHashCache::~RTHashCache()
{
   release();
}

void RTHashCache::release()
{
   mBuffer = NULL;
   mCells = 0;
}

bool RTHashCache::_initPass(Pass& pass, const char* shaderDataName)
{
   ShaderData* data = NULL;
   if (!Sim::findObject(shaderDataName, data))
   {
      Con::errorf("RTHashCache - shader data '%s' not found", shaderDataName);
      return false;
   }
   pass.shader = data->getShader();
   if (!pass.shader || !pass.shader->isComputeShader())
   {
      Con::errorf("RTHashCache - '%s' didn't compile as a compute shader", shaderDataName);
      pass.shader = NULL;
      return false;
   }
   pass.consts = pass.shader->allocConstBuffer();
   return pass.consts.isValid();
}

bool RTHashCache::_initShaders()
{
   if (mClear.shader && mResolve.shader)
      return true;
   if (mShadersFailed)
      return false;
   if (!_initPass(mClear, "RTHashCacheClearShader") || !_initPass(mResolve, "RTHashCacheResolveShader"))
   {
      mClear = mResolve = Pass();
      mShadersFailed = true;
      return false;
   }
   return true;
}

bool RTHashCache::prepare()
{
   return prepare((U32)mClamp(smSize, 12, 22), smScale, smAngle, (U32)mClamp(smSamples, 1, 65535),
                  (U32)mClamp(smStale, 1, 65535));
}

bool RTHashCache::prepare(U32 sizeLog2, F32 scale, F32 angle, U32 samples, U32 stale)
{
   if (!GFX || !GFX->supportsCompute() || !GFX->getRayTracingCaps().bufferDeviceAddress || !_initShaders())
      return false;
   mScale = getMax(scale, 0.001f);
   mAngle = getMax(angle, 0.0f);
   mSamples = mClampU(samples, 1u, 65535u);
   mStale = mClampU(stale, 1u, 65535u);

   const U32 cells = 1u << mClampU(sizeLog2, 2u, 24u);
   if (mBuffer && cells == mCells)
      return true;
   release();
   mBuffer = GFX->createStorageBuffer(NULL, cells * 36);
   if (!mBuffer)
   {
      Con::errorf("RTHashCache - couldn't create a buffer of %u cells (%u MB)", cells, cells * 36 / (1024 * 1024));
      return false;
   }
   mCells = cells;
   clear();
   return true;
}

void RTHashCache::setConsts(GFXShader* shader, GFXShaderConstBuffer* consts, const Point3F& camera) const
{
   const U64 address = mBuffer ? mBuffer->getAddress() : 0;
   consts->setSafe(shader->getShaderConstHandle("$hcBuffer"), Point2I((S32)(U32)address, (S32)(U32)(address >> 32)));
   consts->setSafe(shader->getShaderConstHandle("$hcCells"), (S32)mCells);
   consts->setSafe(shader->getShaderConstHandle("$hcScale"), mScale);
   consts->setSafe(shader->getShaderConstHandle("$hcAngle"), mAngle);
   consts->setSafe(shader->getShaderConstHandle("$hcCamera"), camera);
   consts->setSafe(shader->getShaderConstHandle("$hcMaxSamples"), (S32)mSamples);
   consts->setSafe(shader->getShaderConstHandle("$hcStaleFrames"), (S32)mStale);
}

void RTHashCache::_run(Pass& pass)
{
   GFX->setShader(pass.shader);
   setConsts(pass.shader, pass.consts, Point3F(0.0f, 0.0f, 0.0f));
   GFX->setShaderConstBuffer(pass.consts);
   GFX->dispatch(Threads / 64, 1, 1);
   GFX->storageBufferBarrier();
}

void RTHashCache::clear()
{
   if (!mBuffer)
      return;
   // Before rewriting a buffer earlier passes may still read.
   GFX->storageBufferWriteBarrier();
   _run(mClear);
}

void RTHashCache::resolve()
{
   if (mBuffer)
      _run(mResolve);
}

bool RTHashCache::getStats(U32& cells, U32& samples, U32& fresh)
{
   cells = samples = fresh = 0;
   if (!mBuffer)
      return false;
   if (!mStats.shader && (!_initPass(mStats, "RTHashCacheStatsShader") ||
                          !_initPass(mStatsRead, "RTHashCacheStatsReadShader")))
   {
      mStats = mStatsRead = Pass();
      return false;
   }
   U8 zeros[16];
   dMemset(zeros, 0, sizeof(zeros));
   GFXStorageBufferRef counters = GFX->createStorageBuffer(zeros, sizeof(zeros));
   GFXTexHandle out;
   if (!counters || !out.set(4, 1, GFXFormatR8G8B8A8, &RTHashCacheStatsProfile, "RTHashCache stats"))
      return false;
   const U64 address = counters->getAddress();
   const Point2I addressParam((S32)(U32)address, (S32)(U32)(address >> 32));

   mStats.consts->setSafe(mStats.shader->getShaderConstHandle("$hcStats"), addressParam);
   _run(mStats);
   GFX->setShader(mStatsRead.shader);
   setConsts(mStatsRead.shader, mStatsRead.consts, Point3F(0.0f, 0.0f, 0.0f));
   mStatsRead.consts->setSafe(mStatsRead.shader->getShaderConstHandle("$hcStats"), addressParam);
   GFX->setShaderConstBuffer(mStatsRead.consts);
   GFX->setStorageTexture(0, out);
   GFX->dispatch(1, 1, 1);
   GFX->setStorageTexture(0, NULL);

   GBitmap bmp(4, 1, false, GFXFormatR8G8B8A8);
   if (!out->copyToBmp(&bmp))
      return false;
   U32 w[3];
   for (U32 i = 0; i < 3; i++)
   {
      const U8* b = bmp.getAddress(i, 0);
      w[i] = U32(b[0]) | (U32(b[1]) << 8) | (U32(b[2]) << 16) | (U32(b[3]) << 24);
   }
   cells = w[0];
   samples = w[1];
   fresh = w[2];
   return true;
}
