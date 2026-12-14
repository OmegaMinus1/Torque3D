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
#include "gfx/Metal/gfxMetalResources.h"
#include "gfx/Metal/gfxMetalUtils.h"
#include "gfx/gfxTextureProfile.h"

//-----------------------------------------------------------------------------
// GFXMetalCardProfiler
//-----------------------------------------------------------------------------

GFXMetalCardProfiler::GFXMetalCardProfiler(const String& adapterName, U32 videoMemoryMB)
   : mRendererString("Metal"),
     mAdapterName(adapterName),
     mVideoMemoryMB(videoMemoryMB)
{
}

void GFXMetalCardProfiler::init()
{
   mCardDescription = mAdapterName;
   mChipSet = mAdapterName;
   mVersionString = "Metal";
   // The GPU's recommended working set: on Apple silicon, the share of
   // unified memory it should keep resident.
   mVideoMemory = mVideoMemoryMB;

   Parent::init();
}

void GFXMetalCardProfiler::setupCardCapabilities()
{
   // 16384 for 2D textures on every Apple silicon GPU family.
   setCapability("maxTextureWidth", 16384);
   setCapability("maxTextureHeight", 16384);
   setCapability("maxTextureSize", 16384);
   // Milestone 2: generateMipmapsForTexture on a blit encoder, then 1.
   setCapability("autoMipMapLevel", 0);
}

bool GFXMetalCardProfiler::_queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips)
{
   // Accept every format until the GPU family tables answer for real.
   inOutAutogenMips = false;
   return true;
}

//-----------------------------------------------------------------------------
// GFXMetalStateBlock
//-----------------------------------------------------------------------------

GFXMetalStateBlock::GFXMetalStateBlock(const GFXStateBlockDesc& desc)
   : mDesc(desc),
     mHash(desc.getHashValue())
{
}

//-----------------------------------------------------------------------------
// GFXMetalOcclusionQuery
//-----------------------------------------------------------------------------

GFXMetalOcclusionQuery::GFXMetalOcclusionQuery(GFXDevice* device)
   : GFXOcclusionQuery(device)
{
}

bool GFXMetalOcclusionQuery::begin()
{
   GFXMETAL_NOT_IMPLEMENTED();
   return true;
}

void GFXMetalOcclusionQuery::end()
{
}

GFXOcclusionQuery::OcclusionQueryStatus GFXMetalOcclusionQuery::getStatus(bool block, U32* data)
{
   if (data)
      *data = 1;
   return NotOccluded;
}

const String GFXMetalOcclusionQuery::describeSelf() const
{
   return String("Metal occlusion query (skeleton)");
}

//-----------------------------------------------------------------------------
// GFXMetalFence
//-----------------------------------------------------------------------------

const String GFXMetalFence::describeSelf() const
{
   return String("Metal fence (skeleton)");
}
