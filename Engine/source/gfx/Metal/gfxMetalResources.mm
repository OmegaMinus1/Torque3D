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

// Apple's headers first (gfxMetalNative.h explains).
#include "gfx/Metal/gfxMetalNative.h"

#include "platform/platform.h"
#include "gfx/Metal/gfxMetalResources.h"
#include "gfx/Metal/gfxMetalDevice.h"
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
   // generateMipmapsForTexture on a blit encoder.
   setCapability("autoMipMapLevel", 1);
}

bool GFXMetalCardProfiler::_queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips)
{
   const GFXMetalFormatInfo& info = GFXMetalGetFormat(fmt);
   if (info.format == MTLPixelFormatInvalid)
      return false;
   // Block formats bring their own mips.
   if (info.blockBytes)
      inOutAutogenMips = false;
   return true;
}

//-----------------------------------------------------------------------------
// GFXMetalStateBlock
//-----------------------------------------------------------------------------

static const MTLCompareFunction kCompare[GFXCmp_COUNT] = {
   MTLCompareFunctionNever, MTLCompareFunctionLess, MTLCompareFunctionEqual, MTLCompareFunctionLessEqual,
   MTLCompareFunctionGreater, MTLCompareFunctionNotEqual, MTLCompareFunctionGreaterEqual, MTLCompareFunctionAlways,
};

static const MTLStencilOperation kStencilOps[GFXStencilOp_COUNT] = {
   MTLStencilOperationKeep, MTLStencilOperationZero, MTLStencilOperationReplace, MTLStencilOperationIncrementClamp,
   MTLStencilOperationDecrementClamp, MTLStencilOperationInvert, MTLStencilOperationIncrementWrap,
   MTLStencilOperationDecrementWrap,
};

static MTLSamplerAddressMode addressMode(GFXTextureAddressMode mode)
{
   switch (mode)
   {
   case GFXAddressMirror:     return MTLSamplerAddressModeMirrorRepeat;
   case GFXAddressClamp:      return MTLSamplerAddressModeClampToEdge;
   case GFXAddressBorder:     return MTLSamplerAddressModeClampToBorderColor;
   case GFXAddressMirrorOnce: return MTLSamplerAddressModeMirrorClampToEdge;
   default:                   return MTLSamplerAddressModeRepeat;
   }
}

/// As the Vulkan device makes its samplers (gfxVulkanDevice.cpp).
static id<MTLSamplerState> makeSampler(id<MTLDevice> device, const GFXSamplerStateDesc& desc)
{
   MTLSamplerDescriptor* s = [MTLSamplerDescriptor new];
   auto filter = [](GFXTextureFilterType f) {
      return f == GFXTextureFilterPoint || f == GFXTextureFilterNone ? MTLSamplerMinMagFilterNearest
                                                                       : MTLSamplerMinMagFilterLinear;
   };
   s.magFilter = filter(desc.magFilter);
   s.minFilter = filter(desc.minFilter);
   // A mip filter of None samples only the top level, as GL does.
   s.mipFilter = desc.mipFilter == GFXTextureFilterNone ? MTLSamplerMipFilterNotMipmapped
                 : desc.mipFilter == GFXTextureFilterPoint ? MTLSamplerMipFilterNearest
                                                           : MTLSamplerMipFilterLinear;
   s.sAddressMode = addressMode(desc.addressModeU);
   s.tAddressMode = addressMode(desc.addressModeV);
   s.rAddressMode = addressMode(desc.addressModeW);

   // GL applies maxAnisotropy whatever the filter; materials ask for it that
   // way (linear filter, maxAnisotropy from the preferences).
   const bool anisoFilter = desc.magFilter == GFXTextureFilterAnisotropic || desc.minFilter == GFXTextureFilterAnisotropic ||
                            desc.mipFilter == GFXTextureFilterAnisotropic;
   if (anisoFilter || (desc.maxAnisotropy > 1 && desc.minFilter == GFXTextureFilterLinear))
   {
      s.maxAnisotropy = mClamp(getMax(desc.maxAnisotropy, 1U), 1U, 16U);
      if (anisoFilter)
      {
         s.magFilter = MTLSamplerMinMagFilterLinear;
         s.minFilter = MTLSamplerMinMagFilterLinear;
         s.mipFilter = MTLSamplerMipFilterLinear;
      }
   }
   // Metal samplers have no LOD bias; mipLODBias is dropped.
   if (desc.samplerFunc != GFXCmpNever)
      s.compareFunction = kCompare[desc.samplerFunc];

   // Metal has the same three border colours as core Vulkan.
   const ColorI& c = desc.borderColor;
   if (c.alpha == 0)
      s.borderColor = MTLSamplerBorderColorTransparentBlack;
   else if (c.red > 127 && c.green > 127 && c.blue > 127)
      s.borderColor = MTLSamplerBorderColorOpaqueWhite;
   else
      s.borderColor = MTLSamplerBorderColorOpaqueBlack;
   return [device newSamplerStateWithDescriptor:s];
}

GFXMetalStateBlock::GFXMetalStateBlock(const GFXStateBlockDesc& desc)
   : mDesc(desc),
     mHash(desc.getHashValue()),
     mNative(new GFXMetalStateBlockNative())
{
   id<MTLDevice> device = static_cast<GFXMetalDevice*>(GFX)->getNative()->device;
   for (U32 i = 0; i < GFX_TEXTURE_STAGE_COUNT; i++)
      mNative->samplers[i] = makeSampler(device, desc.samplers[i]);

   for (U32 kind = 0; kind < 3; kind++)
   {
      MTLDepthStencilDescriptor* ds = [MTLDepthStencilDescriptor new];
      if (kind >= 1 && desc.zEnable)
      {
         ds.depthCompareFunction = kCompare[desc.zFunc];
         ds.depthWriteEnabled = desc.zWriteEnable;
      }
      if (kind == 2 && desc.stencilEnable)
      {
         MTLStencilDescriptor* s = [MTLStencilDescriptor new];
         s.stencilFailureOperation = kStencilOps[desc.stencilFailOp];
         s.depthFailureOperation = kStencilOps[desc.stencilZFailOp];
         s.depthStencilPassOperation = kStencilOps[desc.stencilPassOp];
         s.stencilCompareFunction = kCompare[desc.stencilFunc];
         s.readMask = desc.stencilMask;
         s.writeMask = desc.stencilWriteMask;
         ds.frontFaceStencil = s;
         ds.backFaceStencil = s;
      }
      mNative->depthStencil[kind] = [device newDepthStencilStateWithDescriptor:ds];
   }
}

GFXMetalStateBlock::~GFXMetalStateBlock()
{
   delete mNative;
}

//-----------------------------------------------------------------------------
// GFXMetalVertexDecl
//-----------------------------------------------------------------------------

GFXMetalVertexDecl::GFXMetalVertexDecl(const GFXVertexFormat* format)
   : streamMask(0),
     instancing(format->hasInstancing()),
     id(0)
{
   static U32 sNextId = 1;
   id = sNextId++;

   U32 streamOffsets[32] = {};
   for (U32 i = 0; i < format->getElementCount(); i++)
   {
      const GFXVertexElement& element = format->getElement(i);
      Element el;
      el.stream = getMin(element.getStreamIndex(), 31U);
      el.offset = streamOffsets[el.stream];
      el.type = element.getType();
      streamOffsets[el.stream] += element.getSizeInBytes();
      streamMask |= 1 << el.stream;

      // Semantic names and indices as the D3D11 device gives them.
      el.index = 0;
      if (element.isSemantic(GFXSemantic::POSITION))
         el.semantic = "POSITION";
      else if (element.isSemantic(GFXSemantic::NORMAL))
         el.semantic = "NORMAL";
      else if (element.isSemantic(GFXSemantic::COLOR))
         el.semantic = "COLOR";
      else if (element.isSemantic(GFXSemantic::TANGENT))
         el.semantic = "TANGENT";
      else if (element.isSemantic(GFXSemantic::BINORMAL))
         el.semantic = "BINORMAL";
      else if (element.isSemantic(GFXSemantic::BLENDWEIGHT))
      {
         el.semantic = "BLENDWEIGHT";
         el.index = element.getSemanticIndex();
      }
      else if (element.isSemantic(GFXSemantic::BLENDINDICES))
      {
         el.semantic = "BLENDINDICES";
         el.index = element.getSemanticIndex();
      }
      else
      {
         el.semantic = "TEXCOORD";
         el.index = element.getSemanticIndex();
      }
      elements.push_back(el);
   }
}

//-----------------------------------------------------------------------------
// GFXMetalOcclusionQuery
//-----------------------------------------------------------------------------

GFXMetalOcclusionQuery::GFXMetalOcclusionQuery(GFXDevice* device)
   : GFXOcclusionQuery(device),
     mSlot(-1),
     mSerial(0),
     mBegun(false)
{
}

GFXMetalOcclusionQuery::~GFXMetalOcclusionQuery()
{
   if (GFX && mSlot >= 0)
      static_cast<GFXMetalDevice*>(GFX)->freeQuerySlot(mSlot);
}

bool GFXMetalOcclusionQuery::begin()
{
   GFXMetalDevice* device = static_cast<GFXMetalDevice*>(GFX);
   if (mSlot < 0)
      mSlot = device->allocQuerySlot();
   if (mSlot < 0)
      return false;
   // A slot no draw counts into in this pass keeps its old value: clear it,
   // once the GPU is done with the last result.
   if (device->getCompletedSerial() >= mSerial)
      device->getQueryResults()[mSlot] = 0;
   device->beginQuery(mSlot);
   mBegun = true;
   return true;
}

void GFXMetalOcclusionQuery::end()
{
   if (!mBegun)
      return;
   GFXMetalDevice* device = static_cast<GFXMetalDevice*>(GFX);
   device->endQuery();
   mSerial = device->getRecordingSerial();
   mBegun = false;
}

GFXOcclusionQuery::OcclusionQueryStatus GFXMetalOcclusionQuery::getStatus(bool block, U32* data)
{
   if (mSlot < 0 || mSerial == 0)
      return Unset;
   GFXMetalDevice* device = static_cast<GFXMetalDevice*>(GFX);
   if (device->getCompletedSerial() < mSerial)
   {
      if (!block)
         return Waiting;
      device->waitForSerial(mSerial);
   }
   const U64 samples = device->getQueryResults()[mSlot];
   if (data)
      *data = (U32)std::min<U64>(samples, U32_MAX);
   return samples ? NotOccluded : Occluded;
}

const String GFXMetalOcclusionQuery::describeSelf() const
{
   return String::ToString("Metal occlusion query (slot %d)", mSlot);
}

//-----------------------------------------------------------------------------
// GFXMetalFence
//-----------------------------------------------------------------------------

void GFXMetalFence::issue()
{
   GFXMetalDevice* device = static_cast<GFXMetalDevice*>(GFX);
   device->ensureCommandBuffer();
   mSerial = device->getRecordingSerial();
}

GFXFence::FenceStatus GFXMetalFence::getStatus() const
{
   if (mSerial == 0)
      return Unset;
   return static_cast<GFXMetalDevice*>(GFX)->getCompletedSerial() >= mSerial ? Processed : Pending;
}

void GFXMetalFence::block()
{
   if (mSerial)
      static_cast<GFXMetalDevice*>(GFX)->waitForSerial(mSerial);
}

const String GFXMetalFence::describeSelf() const
{
   return String::ToString("Metal fence (submission %llu)", (unsigned long long)mSerial);
}
