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

// Card profiler, state block and render-to-texture target for the Vulkan
// backend. Render-to-texture is milestone M3; until then the texture target
// only remembers its attachments.

#ifndef _GFXVULKANRESOURCES_H_
#define _GFXVULKANRESOURCES_H_

#include "gfx/Vulkan/gfxVulkanUtils.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxCardProfile.h"
#include "gfx/gfxCubemap.h"
#include "gfx/gfxStateBlock.h"
#include "gfx/gfxTarget.h"
#include "gfx/gfxTextureManager.h"

//-----------------------------------------------------------------------------
// Card profiler
//-----------------------------------------------------------------------------

class GFXVulkanCardProfiler : public GFXCardProfiler
{
   typedef GFXCardProfiler Parent;
public:
   GFXVulkanCardProfiler(const String& deviceName, const String& driverVersion, U32 videoMemoryMB);

   const String& getRendererString() const override { return mRendererString; }
   void init() override;

protected:
   void setupCardCapabilities() override;
   bool _queryCardCap(const String& query, U32& foundResult) override { return false; }
   bool _queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips) override;

private:
   String mRendererString;
   String mDeviceName;
   String mDriverVersion;
   U32 mVideoMemoryMB;
};

//-----------------------------------------------------------------------------
// State block
//-----------------------------------------------------------------------------

/// Keeps the description; the device builds pipelines from it. The pipeline
/// hash covers only what a pipeline bakes in (samplers are descriptors).
class GFXVulkanStateBlock : public GFXStateBlock
{
public:
   explicit GFXVulkanStateBlock(const GFXStateBlockDesc& desc);

   U32 getHashValue() const override { return mHash; }
   const GFXStateBlockDesc& getDesc() const override { return mDesc; }
   void zombify() override {}
   void resurrect() override {}

   U64 getPipelineHash() const { return mPipelineHash; }

private:
   GFXStateBlockDesc mDesc;
   U32 mHash;
   U64 mPipelineHash;
};

//-----------------------------------------------------------------------------
// Render-to-texture target (M3)
//-----------------------------------------------------------------------------

/// Remembers its attachments so getSize() and getFormat() answer like a real
/// target; drawing into it is skipped until M3.
class GFXVulkanTextureTarget : public GFXTextureTarget
{
public:
   explicit GFXVulkanTextureTarget(bool genMips);

   const Point2I getSize() override;
   GFXFormat getFormat() override;
   void attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel = 0, U32 zOffset = 0, U32 faceIndex = 0) override;
   void attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel = 0) override;
   void resolve() override {}
   void zombify() override {}
   void resurrect() override {}

private:
   GFXTexHandle mTextures[MaxRenderSlotId];
   GFXCubemapHandle mCubemaps[MaxRenderSlotId];
};

#endif // _GFXVULKANRESOURCES_H_
