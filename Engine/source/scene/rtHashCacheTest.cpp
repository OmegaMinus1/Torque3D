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

// rtHashCacheSelfTest(): the radiance cache (RTHashCache) on this device.
// See rtHashCacheTestC.hlsl for the test points and what is counted.

#include "platform/platform.h"
#include "scene/rtHashCache.h"

#include "gfx/gfxInit.h"
#include "gfx/gfxTextureHandle.h"
#include "gfx/gfxTextureProfile.h"
#include "gfx/bitmap/gBitmap.h"
#include "materials/shaderData.h"
#include "console/sim.h"
#include "console/engineAPI.h"

GFX_ImplementTextureProfile( RTHashCacheTestProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

namespace
{
   struct TestPass
   {
      GFXShaderRef shader;
      GFXShaderConstBufferRef consts;

      bool init(const char* name)
      {
         ShaderData* data = NULL;
         if (!Sim::findObject(name, data))
         {
            Con::errorf("rtHashCacheSelfTest - shader data '%s' not found", name);
            return false;
         }
         shader = data->getShader();
         if (!shader || !shader->isComputeShader())
         {
            Con::errorf("rtHashCacheSelfTest - '%s' didn't compile as a compute shader", name);
            return false;
         }
         consts = shader->allocConstBuffer();
         return consts.isValid();
      }
   };

   const U32 TestPoints = 300;
   const U32 TestSamples = 64;
   const Point3F TestCamera(0.0f, 0.0f, 0.0f);

   struct Counts
   {
      U32 found, right, wrong, missing, opposite;
   };

   struct Tester
   {
      TestPass update, query, read;
      GFXTexHandle out;

      void setTestConsts(TestPass& p, RTHashCache& cache, U64 counters, U32 frame, U32 expect)
      {
         cache.setConsts(p.shader, p.consts, TestCamera);
         p.consts->setSafe(p.shader->getShaderConstHandle("$testCounters"),
                           Point2I((S32)(U32)counters, (S32)(U32)(counters >> 32)));
         p.consts->setSafe(p.shader->getShaderConstHandle("$testPoints"), (S32)TestPoints);
         p.consts->setSafe(p.shader->getShaderConstHandle("$testSamples"), (S32)TestSamples);
         p.consts->setSafe(p.shader->getShaderConstHandle("$testFrame"), (S32)frame);
         p.consts->setSafe(p.shader->getShaderConstHandle("$testExpect"), (S32)expect);
      }

      /// Adds frame @a frame's samples at every point, then resolves.
      void addFrame(RTHashCache& cache, U32 frame)
      {
         GFX->setShader(update.shader);
         setTestConsts(update, cache, 0, frame, 0);
         GFX->setShaderConstBuffer(update.consts);
         GFX->dispatch((TestPoints * TestSamples + 63) / 64, 1, 1);
         GFX->storageBufferBarrier();
         cache.resolve();
      }

      bool check(RTHashCache& cache, U32 expect, Counts& c)
      {
         U8 zeros[32];
         dMemset(zeros, 0, sizeof(zeros));
         GFXStorageBufferRef counters = GFX->createStorageBuffer(zeros, sizeof(zeros));
         if (!counters)
            return false;
         const U64 address = counters->getAddress();

         GFX->setShader(query.shader);
         setTestConsts(query, cache, address, 0, expect);
         GFX->setShaderConstBuffer(query.consts);
         GFX->dispatch((TestPoints + 63) / 64, 1, 1);
         GFX->storageBufferBarrier();

         GFX->setShader(read.shader);
         setTestConsts(read, cache, address, 0, expect);
         GFX->setShaderConstBuffer(read.consts);
         GFX->setStorageTexture(0, out);
         GFX->dispatch(1, 1, 1);
         GFX->setStorageTexture(0, NULL);

         GBitmap bmp(8, 1, false, GFXFormatR8G8B8A8);
         if (!out->copyToBmp(&bmp))
            return false;
         U32 w[5];
         for (U32 i = 0; i < 5; i++)
         {
            const U8* b = bmp.getAddress(i, 0);
            w[i] = U32(b[0]) | (U32(b[1]) << 8) | (U32(b[2]) << 16) | (U32(b[3]) << 24);
         }
         c.found = w[0];
         c.right = w[1];
         c.wrong = w[2];
         c.missing = w[3];
         c.opposite = w[4];
         return true;
      }
   };

   bool report(const char* step, const Counts& c, U32 found, U32 right, bool foundAtMost = false)
   {
      const bool ok = (foundAtMost ? c.found <= found : c.found == found) && c.right == right && c.wrong == 0 &&
                      c.found + c.missing == TestPoints && c.opposite == 0;
      Con::printf("rtHashCacheSelfTest - %s: found %u, right %u, wrong %u, missing %u, on the opposite face %u "
                  "(%s%u found, %u right expected)%s",
                  step, c.found, c.right, c.wrong, c.missing, c.opposite, foundAtMost ? "at most " : "", found, right,
                  ok ? "" : "  WRONG");
      return ok;
   }
}

DefineEngineFunction( rtHashCacheSelfTest, bool, (), ,
   "Runs the path tracer's radiance cache (RTHashCache) through its steps on this device, on a cache of its "
   "own: samples added at 300 points, averaged, a second frame blended in up to the samples cap, kept while "
   "fresh, emptied once stale, taken again, and a table too small for them. Prints what each step found.\n"
   "@return True if every step is right; false if one is wrong or the device has no buffer addresses or "
   "compute.\n"
   "@ingroup Rendering" )
{
   if (!GFX || !GFX->supportsCompute() || !GFX->getRayTracingCaps().bufferDeviceAddress)
   {
      Con::errorf("rtHashCacheSelfTest - this device has no compute shaders or buffer addresses");
      return false;
   }
   Tester t;
   if (!t.update.init("RTHashCacheTestUpdateShader") || !t.query.init("RTHashCacheTestQueryShader") ||
       !t.read.init("RTHashCacheTestReadShader"))
      return false;
   if (!t.out.set(8, 1, GFXFormatR8G8B8A8, &RTHashCacheTestProfile, "rtHashCacheSelfTest"))
      return false;

   // 4096 slots, 0.25 m cells growing by 1% of the distance, 100 samples
   // at most, emptied after 4 frames without samples.
   const U32 cap = 100, stale = 4;
   RTHashCache cache;
   if (!cache.prepare(12, 0.25f, 0.01f, cap, stale))
   {
      Con::errorf("rtHashCacheSelfTest - the cache couldn't be made");
      return false;
   }

   bool ok = true;
   Counts c;
   // One frame: each point holds its light, from 64 samples.
   t.addFrame(cache, 1);
   ok &= t.check(cache, 1, c) && report("one frame", c, TestPoints, TestPoints);
   // A second: the mean of the two, 128 samples capped at 100.
   t.addFrame(cache, 2);
   ok &= t.check(cache, 2, c) && report("two frames, capped", c, TestPoints, TestPoints);
   // Frames without samples: kept for 4...
   for (U32 i = 0; i < stale; i++)
      cache.resolve();
   ok &= t.check(cache, 2, c) && report("4 frames without samples", c, TestPoints, TestPoints);
   // ...emptied on the 5th.
   cache.resolve();
   ok &= t.check(cache, 0, c) && report("5 frames without samples", c, 0, 0);
   // The emptied slots taken again.
   t.addFrame(cache, 1);
   ok &= t.check(cache, 1, c) && report("again after emptying", c, TestPoints, TestPoints);
   // Cleared.
   cache.clear();
   ok &= t.check(cache, 0, c) && report("cleared", c, 0, 0);

   // 16 slots for 300 cells: each slot is taken by one of them, the rest are
   // dropped, and none is mixed up with another.
   if (!cache.prepare(4, 0.25f, 0.01f, cap, stale))
      return false;
   t.addFrame(cache, 1);
   ok &= t.check(cache, 1, c) && report("16 slots", c, 16, c.found, true);
   ok &= c.found > 0;

   Con::printf("rtHashCacheSelfTest - %s (%s)", ok ? "passed" : "FAILED",
               GFXInit::getAdapterNameFromType(GFX->getAdapterType()));
   return ok;
}
