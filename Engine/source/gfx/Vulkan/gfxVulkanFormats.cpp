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
#include "gfx/Vulkan/gfxVulkanFormats.h"

// The device swizzle is RGBA (like OpenGL), so 8-bit colour formats are
// RGBA in memory, where D3D11 uses BGRA.

static GFXVulkanFormatInfo sFormats[GFXFormat_COUNT];

static const VkComponentMapping kIdentity = { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                              VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };

static void setFormat(GFXFormat gfx, VkFormat vk, U32 texelBytes, U32 blockBytes = 0)
{
   GFXVulkanFormatInfo& info = sFormats[gfx];
   info.format = vk;
   info.swizzle = kIdentity;
   info.texelBytes = texelBytes;
   info.blockBytes = blockBytes;
   info.expandRGB = false;
   info.isDepth = false;
   info.hasStencil = false;
}

static bool supportsDepth(VkPhysicalDevice physicalDevice, VkFormat format)
{
   VkFormatProperties props;
   vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &props);
   return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
}

void GFXVulkanInitFormats(VkPhysicalDevice physicalDevice)
{
   for (U32 i = 0; i < GFXFormat_COUNT; i++)
      setFormat((GFXFormat)i, VK_FORMAT_UNDEFINED, 0);

   // 8 bit. D3D11 has A8 and L8 as single-channel formats; A8 reads as
   // (0,0,0,a), which a view swizzle reproduces.
   setFormat(GFXFormatA8, VK_FORMAT_R8_UNORM, 1);
   sFormats[GFXFormatA8].swizzle = { VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO,
                                     VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R };
   setFormat(GFXFormatL8, VK_FORMAT_R8_UNORM, 1);

   // 16 bit
   setFormat(GFXFormatR5G6B5, VK_FORMAT_R5G6B5_UNORM_PACK16, 2);
   setFormat(GFXFormatR5G5B5A1, VK_FORMAT_A1R5G5B5_UNORM_PACK16, 2);
   setFormat(GFXFormatA8L8, VK_FORMAT_R8G8_UNORM, 2);
   setFormat(GFXFormatL16, VK_FORMAT_R16_UNORM, 2);
   setFormat(GFXFormatR16F, VK_FORMAT_R16_SFLOAT, 2);
   setFormat(GFXFormatD16, VK_FORMAT_D16_UNORM, 2);
   sFormats[GFXFormatD16].isDepth = true;

   // 24 bit: most drivers can't sample RGB8, so it is stored as RGBA8.
   // Alpha reads as 1 even after the image is rendered to or copied into,
   // as D3D11's B8G8R8X8 does.
   setFormat(GFXFormatR8G8B8, VK_FORMAT_R8G8B8A8_UNORM, 4);
   sFormats[GFXFormatR8G8B8].expandRGB = true;
   sFormats[GFXFormatR8G8B8].swizzle.a = VK_COMPONENT_SWIZZLE_ONE;
   setFormat(GFXFormatR8G8B8_SRGB, VK_FORMAT_R8G8B8A8_SRGB, 4);
   sFormats[GFXFormatR8G8B8_SRGB].expandRGB = true;
   sFormats[GFXFormatR8G8B8_SRGB].swizzle.a = VK_COMPONENT_SWIZZLE_ONE;

   // 32 bit
   setFormat(GFXFormatR8G8B8A8, VK_FORMAT_R8G8B8A8_UNORM, 4);
   setFormat(GFXFormatR8G8B8X8, VK_FORMAT_R8G8B8A8_UNORM, 4);
   sFormats[GFXFormatR8G8B8X8].swizzle.a = VK_COMPONENT_SWIZZLE_ONE;
   setFormat(GFXFormatB8G8R8A8, VK_FORMAT_B8G8R8A8_UNORM, 4);
   setFormat(GFXFormatR8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB, 4);
   setFormat(GFXFormatR32F, VK_FORMAT_R32_SFLOAT, 4);
   setFormat(GFXFormatR16G16, VK_FORMAT_R16G16_UNORM, 4);
   setFormat(GFXFormatR16G16F, VK_FORMAT_R16G16_SFLOAT, 4);
   setFormat(GFXFormatR10G10B10A2, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4);
   setFormat(GFXFormatR11G11B10, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4);
   setFormat(GFXFormatR8G8B8A8_LINEAR_FORCE, VK_FORMAT_R8G8B8A8_UNORM, 4);

   // Depth. D24S8 isn't available on AMD; fall back to D32 + S8. D32 + S8 isn't available on V3D (the Raspberry
   // Pi 5); fall back to D24S8.
   const VkFormat d24s8 = supportsDepth(physicalDevice, VK_FORMAT_D24_UNORM_S8_UINT)
                          ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
   const VkFormat d32s8 = supportsDepth(physicalDevice, VK_FORMAT_D32_SFLOAT_S8_UINT)
                          ? VK_FORMAT_D32_SFLOAT_S8_UINT : d24s8;
   const GFXFormat stencilFormats[] = { GFXFormatD24X8, GFXFormatD24S8, GFXFormatD24FS8, GFXFormatD32FS8X24 };
   for (U32 i = 0; i < 4; i++)
   {
      setFormat(stencilFormats[i], stencilFormats[i] == GFXFormatD32FS8X24 ? d32s8 : d24s8, 4);
      sFormats[stencilFormats[i]].isDepth = true;
      sFormats[stencilFormats[i]].hasStencil = true;
   }
   setFormat(GFXFormatD32, VK_FORMAT_D32_SFLOAT, 4);
   sFormats[GFXFormatD32].isDepth = true;

   // 64 and 128 bit
   setFormat(GFXFormatR16G16B16A16, VK_FORMAT_R16G16B16A16_UNORM, 8);
   setFormat(GFXFormatR16G16B16A16F, VK_FORMAT_R16G16B16A16_SFLOAT, 8);
   setFormat(GFXFormatR32G32B32A32F, VK_FORMAT_R32G32B32A32_SFLOAT, 16);

   // Block compression
   setFormat(GFXFormatBC1, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 0, 8);
   setFormat(GFXFormatBC2, VK_FORMAT_BC2_UNORM_BLOCK, 0, 16);
   setFormat(GFXFormatBC3, VK_FORMAT_BC3_UNORM_BLOCK, 0, 16);
   setFormat(GFXFormatBC4, VK_FORMAT_BC4_UNORM_BLOCK, 0, 8);
   setFormat(GFXFormatBC5, VK_FORMAT_BC5_UNORM_BLOCK, 0, 16);
   setFormat(GFXFormatBC1_SRGB, VK_FORMAT_BC1_RGBA_SRGB_BLOCK, 0, 8);
   setFormat(GFXFormatBC2_SRGB, VK_FORMAT_BC2_SRGB_BLOCK, 0, 16);
   setFormat(GFXFormatBC3_SRGB, VK_FORMAT_BC3_SRGB_BLOCK, 0, 16);
}

const GFXVulkanFormatInfo& GFXVulkanGetFormat(GFXFormat format)
{
   AssertFatal(format >= 0 && format < GFXFormat_COUNT, "GFXVulkanGetFormat - bad format");
   return sFormats[format];
}

VkFormat GFXVulkanGetDeclFormat(GFXDeclType type)
{
   switch (type)
   {
   case GFXDeclType_Float:  return VK_FORMAT_R32_SFLOAT;
   case GFXDeclType_Float2: return VK_FORMAT_R32G32_SFLOAT;
   case GFXDeclType_Float3: return VK_FORMAT_R32G32B32_SFLOAT;
   case GFXDeclType_Float4: return VK_FORMAT_R32G32B32A32_SFLOAT;
   case GFXDeclType_Color:  return VK_FORMAT_R8G8B8A8_UNORM;  // RGBA swizzle
   case GFXDeclType_UByte4: return VK_FORMAT_R8G8B8A8_UINT;
   default:                 return VK_FORMAT_UNDEFINED;
   }
}

U32 GFXVulkanGetRowPitch(GFXFormat format, U32 width)
{
   const GFXVulkanFormatInfo& info = sFormats[format];
   if (info.blockBytes)
      return getMax(1U, (width + 3) / 4) * info.blockBytes;
   return width * info.texelBytes;
}

U32 GFXVulkanGetRowCount(GFXFormat format, U32 height)
{
   return sFormats[format].blockBytes ? getMax(1U, (height + 3) / 4) : height;
}

U32 GFXVulkanGetLevelSize(GFXFormat format, U32 width, U32 height)
{
   return GFXVulkanGetRowPitch(format, width) * GFXVulkanGetRowCount(format, height);
}
