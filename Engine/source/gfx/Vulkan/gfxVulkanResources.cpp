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
#include "gfx/Vulkan/gfxVulkanResources.h"
#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/Vulkan/gfxVulkanFormats.h"
#include "gfx/Vulkan/gfxVulkanTexture.h"

#include "gfx/bitmap/imageUtils.h"

//-----------------------------------------------------------------------------
// Card profiler
//-----------------------------------------------------------------------------

GFXVulkanCardProfiler::GFXVulkanCardProfiler(const String& deviceName, const String& driverVersion, U32 videoMemoryMB)
   : mRendererString("Vulkan"),
     mDeviceName(deviceName),
     mDriverVersion(driverVersion),
     mVideoMemoryMB(videoMemoryMB)
{
}

void GFXVulkanCardProfiler::init()
{
   mCardDescription = mDeviceName;
   mChipSet = mDeviceName;
   mVersionString = mDriverVersion;
   mVideoMemory = mVideoMemoryMB;

   Parent::init();
}

void GFXVulkanCardProfiler::setupCardCapabilities()
{
   // Mips are generated with blits, as D3D11 does with GenerateMips.
   setCapability("autoMipMapLevel", 1);
}

bool GFXVulkanCardProfiler::_queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips)
{
   const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(fmt);
   if (info.format == VK_FORMAT_UNDEFINED)
      return false;

   VkFormatProperties props;
   vkGetPhysicalDeviceFormatProperties(VKDEVICE->getPhysicalDevice(), info.format, &props);
   const VkFormatFeatureFlags features = props.optimalTilingFeatures;

   if (profile->isZTarget())
      return (features & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
   if (!(features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
      return false;
   if (profile->isRenderTarget() && !(features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT))
      return false;

   if (inOutAutogenMips)
      inOutAutogenMips = !info.blockBytes && GFXVulkanImage::canBlit(info.format);
   return true;
}

//-----------------------------------------------------------------------------
// State block
//-----------------------------------------------------------------------------

GFXVulkanStateBlock::GFXVulkanStateBlock(const GFXStateBlockDesc& desc)
   : mDesc(desc),
     mHash(desc.getHashValue())
{
   // FNV-1a over the fields a pipeline bakes in.
   U64 h = 1469598103934665603ULL;
   auto mix = [&h](U64 v) { h = (h ^ v) * 1099511628211ULL; };
   mix(desc.blendEnable);
   mix(desc.blendSrc);
   mix(desc.blendDest);
   mix(desc.blendOp);
   mix(desc.separateAlphaBlendEnable);
   mix(desc.separateAlphaBlendSrc);
   mix(desc.separateAlphaBlendDest);
   mix(desc.separateAlphaBlendOp);
   mix(desc.colorWriteRed | (desc.colorWriteGreen << 1) | (desc.colorWriteBlue << 2) | (desc.colorWriteAlpha << 3));
   mix(desc.cullMode);
   mix(desc.fillMode);
   mix(desc.zEnable);
   mix(desc.zWriteEnable);
   mix(desc.zFunc);
   U32 bits;
   dMemcpy(&bits, &desc.zBias, sizeof(bits));
   mix(bits);
   dMemcpy(&bits, &desc.zSlopeBias, sizeof(bits));
   mix(bits);
   mix(desc.stencilEnable);
   mix(desc.stencilFailOp);
   mix(desc.stencilZFailOp);
   mix(desc.stencilPassOp);
   mix(desc.stencilFunc);
   mix(desc.stencilMask);
   mix(desc.stencilWriteMask);
   mPipelineHash = h;
}

//-----------------------------------------------------------------------------
// Texture target (M3)
//-----------------------------------------------------------------------------

GFXVulkanTextureTarget::GFXVulkanTextureTarget(bool genMips)
{
   mGenMips = genMips;
}

const Point2I GFXVulkanTextureTarget::getSize()
{
   for (U32 slot = Color0; slot < MaxRenderSlotId; slot++)
   {
      if (mTextures[slot].isValid())
         return mTextures[slot].getWidthHeight();
      if (mCubemaps[slot].isValid())
         return Point2I(mCubemaps[slot]->getSize(), mCubemaps[slot]->getSize());
   }
   if (mTextures[DepthStencil].isValid())
      return mTextures[DepthStencil].getWidthHeight();
   return Point2I(0, 0);
}

GFXFormat GFXVulkanTextureTarget::getFormat()
{
   if (mTextures[Color0].isValid())
      return mTextures[Color0].getFormat();
   if (mCubemaps[Color0].isValid())
      return mCubemaps[Color0]->getFormat();
   return GFXFormatR8G8B8A8;
}

void GFXVulkanTextureTarget::attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel, U32 zOffset, U32 faceIndex)
{
   // GFXTextureTarget::sDefaultDepthStencil is a marker meaning "the device's
   // own depth buffer", not a real texture.
   if (tex == GFXTextureTarget::sDefaultDepthStencil)
      tex = NULL;
   mTextures[slot] = tex;
   mCubemaps[slot] = NULL;
   invalidateState();
}

void GFXVulkanTextureTarget::attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel)
{
   mTextures[slot] = NULL;
   mCubemaps[slot] = tex;
   invalidateState();
}
