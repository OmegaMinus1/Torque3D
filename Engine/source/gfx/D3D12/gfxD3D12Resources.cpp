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
#include "gfx/D3D12/gfxD3D12Resources.h"
#include "gfx/D3D12/gfxD3D12Utils.h"
#include "gfx/gfxTextureProfile.h"

//-----------------------------------------------------------------------------
// GFXD3D12CardProfiler
//-----------------------------------------------------------------------------

GFXD3D12CardProfiler::GFXD3D12CardProfiler(const String& adapterName)
   : mRendererString("D3D12"),
     mAdapterName(adapterName)
{
}

void GFXD3D12CardProfiler::init()
{
   mCardDescription = mAdapterName;
   mChipSet = mAdapterName;
   mVersionString = "Direct3D 12 (skeleton)";
   mVideoMemory = 0;

   Parent::init();
}

void GFXD3D12CardProfiler::setupCardCapabilities()
{
   // D3D12 guarantees 16384 for 2D textures at feature level 11_0 and up.
   setCapability("maxTextureWidth", 16384);
   setCapability("maxTextureHeight", 16384);
   setCapability("maxTextureSize", 16384);
   // Mips will come from a compute pass: D3D12 has no GenerateMips.
   setCapability("autoMipMapLevel", 0);
}

bool GFXD3D12CardProfiler::_queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips)
{
   // Accept every format until CheckFeatureSupport answers for real.
   inOutAutogenMips = false;
   return true;
}

//-----------------------------------------------------------------------------
// GFXD3D12StateBlock
//-----------------------------------------------------------------------------

GFXD3D12StateBlock::GFXD3D12StateBlock(const GFXStateBlockDesc& desc)
   : mDesc(desc),
     mHash(desc.getHashValue())
{
}

//-----------------------------------------------------------------------------
// GFXD3D12OcclusionQuery
//-----------------------------------------------------------------------------

GFXD3D12OcclusionQuery::GFXD3D12OcclusionQuery(GFXDevice* device)
   : GFXOcclusionQuery(device)
{
}

bool GFXD3D12OcclusionQuery::begin()
{
   GFXD3D12_NOT_IMPLEMENTED();
   return true;
}

void GFXD3D12OcclusionQuery::end()
{
}

GFXOcclusionQuery::OcclusionQueryStatus GFXD3D12OcclusionQuery::getStatus(bool block, U32* data)
{
   if (data)
      *data = 1;
   return NotOccluded;
}

const String GFXD3D12OcclusionQuery::describeSelf() const
{
   return String("D3D12 occlusion query (skeleton)");
}

//-----------------------------------------------------------------------------
// GFXD3D12Fence
//-----------------------------------------------------------------------------

const String GFXD3D12Fence::describeSelf() const
{
   return String("D3D12 fence (skeleton)");
}
