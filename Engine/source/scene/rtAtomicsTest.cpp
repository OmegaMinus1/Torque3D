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

// rtAtomicsSelfTest(): the buffer atomics of rtAtomics.hlsl, on this device.
// See rtAtomicsTestC.hlsl for what each word should hold.

#include "platform/platform.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxInit.h"
#include "gfx/gfxAccelStructure.h"
#include "gfx/gfxTextureHandle.h"
#include "gfx/gfxTextureProfile.h"
#include "gfx/bitmap/gBitmap.h"
#include "materials/shaderData.h"
#include "console/engineAPI.h"

GFX_ImplementTextureProfile( RTAtomicsTestProfile,
                             GFXTextureProfile::DiffuseMap,
                             GFXTextureProfile::PreserveSize |
                             GFXTextureProfile::RenderTarget |
                             GFXTextureProfile::UnorderedAccess,
                             GFXTextureProfile::NONE );

namespace
{
   bool getComputeShader(const char* name, GFXShaderRef& shader, GFXShaderConstBufferRef& consts)
   {
      ShaderData* data = NULL;
      if (!Sim::findObject(name, data))
      {
         Con::errorf("rtAtomicsSelfTest - shader data '%s' not found", name);
         return false;
      }
      shader = data->getShader();
      if (!shader || !shader->isComputeShader())
      {
         Con::errorf("rtAtomicsSelfTest - '%s' didn't compile as a compute shader", name);
         return false;
      }
      consts = shader->allocConstBuffer();
      return consts.isValid();
   }
}

DefineEngineFunction( rtAtomicsSelfTest, bool, (S32 threads), (4096),
   "Runs the buffer atomics of rtAtomics.hlsl (add, max, compare-exchange, exchange) on this "
   "device, @a threads threads at once on one buffer, reads the results back and checks them. "
   "Prints each word and what it should hold.\n"
   "@return True if every word is right; false if one is wrong or the device has no buffer "
   "addresses or compute.\n"
   "@ingroup Rendering" )
{
   if (!GFX || !GFX->supportsCompute() || !GFX->getRayTracingCaps().bufferDeviceAddress)
   {
      Con::errorf("rtAtomicsSelfTest - this device has no compute shaders or buffer addresses");
      return false;
   }
   // Word 5's sum (threads * (threads - 1) / 2) must fit 32 bits.
   const U32 count = (U32)mClamp(threads, 1, 65536);

   GFXShaderRef test, read;
   GFXShaderConstBufferRef testConsts, readConsts;
   if (!getComputeShader("RTAtomicsTestShader", test, testConsts) ||
       !getComputeShader("RTAtomicsReadShader", read, readConsts))
      return false;

   // 256 bytes, zeroed. Word 6 is 4 bytes past a 16-byte boundary in the
   // second half, so a wrong offset (or one dropped) shows.
   const U32 bufferBytes = 256;
   const U32 farWord = (128 + 16 + 4) / 4;
   U8 zeros[bufferBytes];
   dMemset(zeros, 0, sizeof(zeros));
   GFXStorageBufferRef buffer = GFX->createStorageBuffer(zeros, bufferBytes);
   if (!buffer)
   {
      Con::errorf("rtAtomicsSelfTest - couldn't create the storage buffer");
      return false;
   }
   GFXTexHandle out;
   if (!out.set(8, 1, GFXFormatR8G8B8A8, &RTAtomicsTestProfile, "rtAtomicsSelfTest"))
   {
      Con::errorf("rtAtomicsSelfTest - couldn't create the output texture");
      return false;
   }

   const U64 address = buffer->getAddress();
   const Point2I addressParam((S32)(U32)address, (S32)(U32)(address >> 32));

   GFX->setShader(test);
   testConsts->setSafe(test->getShaderConstHandle("$atomicsBuffer"), addressParam);
   testConsts->setSafe(test->getShaderConstHandle("$atomicsThreads"), (S32)count);
   testConsts->setSafe(test->getShaderConstHandle("$atomicsFarWord"), (S32)farWord);
   GFX->setShaderConstBuffer(testConsts);
   GFX->dispatch((count + 63) / 64, 1, 1);
   GFX->storageBufferBarrier();

   GFX->setShader(read);
   readConsts->setSafe(read->getShaderConstHandle("$atomicsBuffer"), addressParam);
   readConsts->setSafe(read->getShaderConstHandle("$atomicsThreads"), (S32)count);
   readConsts->setSafe(read->getShaderConstHandle("$atomicsFarWord"), (S32)farWord);
   GFX->setShaderConstBuffer(readConsts);
   GFX->setStorageTexture(0, out);
   GFX->dispatch(1, 1, 1);
   GFX->setStorageTexture(0, NULL);

   GBitmap bmp(8, 1, false, GFXFormatR8G8B8A8);
   if (!out->copyToBmp(&bmp))
   {
      Con::errorf("rtAtomicsSelfTest - couldn't read the results back");
      return false;
   }
   U32 words[7];
   for (U32 i = 0; i < 7; i++)
   {
      const U8* b = bmp.getAddress(i, 0);
      words[i] = U32(b[0]) | (U32(b[1]) << 8) | (U32(b[2]) << 16) | (U32(b[3]) << 24);
   }

   const U32 sum = U32((U64(count) * U64(count - 1)) / 2);
   // range: any value 1..count is right (which thread won); else exactly expected.
   struct Check { const char* what; bool ok; U32 expected; bool range; };
   const Check checks[7] = {
      { "add 1 each",                   words[0] == count,                   count,     false },
      { "max of the indices",           words[1] == count - 1,               count - 1, false },
      { "compare-exchange 0 (index+1)", words[2] >= 1 && words[2] <= count,  0,         true },
      { "compare-exchange winners",     words[3] == 1,                       1,         false },
      { "exchange (index+1)",           words[4] >= 1 && words[4] <= count,  0,         true },
      { "add the indices",              words[5] == sum,                     sum,       false },
      { "add 1 each, offset word",      words[6] == count,                   count,     false },
   };
   bool ok = true;
   for (U32 i = 0; i < 7; i++)
   {
      const Check& c = checks[i];
      ok &= c.ok;
      if (!c.range)
         Con::printf("rtAtomicsSelfTest - word %u, %s: %u (%u expected)%s", i, c.what, words[i], c.expected,
                     c.ok ? "" : "  WRONG");
      else
         Con::printf("rtAtomicsSelfTest - word %u, %s: %u (1..%u expected)%s", i, c.what, words[i], count,
                     c.ok ? "" : "  WRONG");
   }
   Con::printf("rtAtomicsSelfTest - %s (%s, %u threads)", ok ? "passed" : "FAILED",
               GFXInit::getAdapterNameFromType(GFX->getAdapterType()), count);
   return ok;
}
