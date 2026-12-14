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

// The same choices as the Vulkan device (gfxVulkanFormats.cpp), so both read
// the engine's data alike.
static GFXMetalFormatInfo sFormats[GFXFormat_COUNT];

static void setFormat(GFXFormat gfx, MTLPixelFormat format, U32 texelBytes, U32 blockBytes = 0)
{
   GFXMetalFormatInfo& info = sFormats[gfx];
   info = GFXMetalFormatInfo();
   info.format = format;
   info.texelBytes = texelBytes;
   info.blockBytes = blockBytes;
}

static MTLTextureSwizzleChannels swizzle(MTLTextureSwizzle r, MTLTextureSwizzle g, MTLTextureSwizzle b, MTLTextureSwizzle a)
{
   return MTLTextureSwizzleChannelsMake(r, g, b, a);
}

void GFXMetalInitFormats(id<MTLDevice> device)
{
   for (U32 i = 0; i < GFXFormat_COUNT; i++)
      setFormat((GFXFormat)i, MTLPixelFormatInvalid, 0);

   // 8 bit. D3D11's A8 reads as (0,0,0,a), as Metal's does.
   setFormat(GFXFormatA8, MTLPixelFormatA8Unorm, 1);
   setFormat(GFXFormatL8, MTLPixelFormatR8Unorm, 1);

   // 16 bit
   setFormat(GFXFormatR5G6B5, MTLPixelFormatB5G6R5Unorm, 2);
   setFormat(GFXFormatR5G5B5A1, MTLPixelFormatA1BGR5Unorm, 2);
   setFormat(GFXFormatA8L8, MTLPixelFormatRG8Unorm, 2);
   setFormat(GFXFormatL16, MTLPixelFormatR16Unorm, 2);
   setFormat(GFXFormatR16F, MTLPixelFormatR16Float, 2);
   setFormat(GFXFormatD16, MTLPixelFormatDepth16Unorm, 2);
   sFormats[GFXFormatD16].isDepth = true;

   // 24 bit: Metal has no 3-byte texels.
   setFormat(GFXFormatR8G8B8, MTLPixelFormatRGBA8Unorm, 4);
   sFormats[GFXFormatR8G8B8].expandRGB = true;
   setFormat(GFXFormatR8G8B8_SRGB, MTLPixelFormatRGBA8Unorm_sRGB, 4);
   sFormats[GFXFormatR8G8B8_SRGB].expandRGB = true;

   // 32 bit
   setFormat(GFXFormatR8G8B8A8, MTLPixelFormatRGBA8Unorm, 4);
   setFormat(GFXFormatR8G8B8X8, MTLPixelFormatRGBA8Unorm, 4);
   sFormats[GFXFormatR8G8B8X8].swizzle = swizzle(MTLTextureSwizzleRed, MTLTextureSwizzleGreen,
                                                 MTLTextureSwizzleBlue, MTLTextureSwizzleOne);
   setFormat(GFXFormatB8G8R8A8, MTLPixelFormatBGRA8Unorm, 4);
   setFormat(GFXFormatR8G8B8A8_SRGB, MTLPixelFormatRGBA8Unorm_sRGB, 4);
   setFormat(GFXFormatR32F, MTLPixelFormatR32Float, 4);
   setFormat(GFXFormatR16G16, MTLPixelFormatRG16Unorm, 4);
   setFormat(GFXFormatR16G16F, MTLPixelFormatRG16Float, 4);
   setFormat(GFXFormatR10G10B10A2, MTLPixelFormatRGB10A2Unorm, 4);
   setFormat(GFXFormatR11G11B10, MTLPixelFormatRG11B10Float, 4);
   setFormat(GFXFormatR8G8B8A8_LINEAR_FORCE, MTLPixelFormatRGBA8Unorm, 4);

   // Depth: Apple GPUs have no 24-bit depth, so the D24 formats are 32-bit
   // float depth with 8-bit stencil, as D32FS8X24.
   const GFXFormat stencilFormats[] = { GFXFormatD24X8, GFXFormatD24S8, GFXFormatD24FS8, GFXFormatD32FS8X24 };
   for (U32 i = 0; i < 4; i++)
   {
      setFormat(stencilFormats[i], MTLPixelFormatDepth32Float_Stencil8, 8);
      sFormats[stencilFormats[i]].isDepth = true;
      sFormats[stencilFormats[i]].hasStencil = true;
   }
   setFormat(GFXFormatD32, MTLPixelFormatDepth32Float, 4);
   sFormats[GFXFormatD32].isDepth = true;

   // 64 and 128 bit
   setFormat(GFXFormatR16G16B16A16, MTLPixelFormatRGBA16Unorm, 8);
   setFormat(GFXFormatR16G16B16A16F, MTLPixelFormatRGBA16Float, 8);
   setFormat(GFXFormatR32G32B32A32F, MTLPixelFormatRGBA32Float, 16);

   // Block compressed, where the GPU reads them (Apple silicon Macs do).
   if (device.supportsBCTextureCompression)
   {
      setFormat(GFXFormatBC1, MTLPixelFormatBC1_RGBA, 0, 8);
      setFormat(GFXFormatBC2, MTLPixelFormatBC2_RGBA, 0, 16);
      setFormat(GFXFormatBC3, MTLPixelFormatBC3_RGBA, 0, 16);
      setFormat(GFXFormatBC4, MTLPixelFormatBC4_RUnorm, 0, 8);
      setFormat(GFXFormatBC5, MTLPixelFormatBC5_RGUnorm, 0, 16);
      setFormat(GFXFormatBC1_SRGB, MTLPixelFormatBC1_RGBA_sRGB, 0, 8);
      setFormat(GFXFormatBC2_SRGB, MTLPixelFormatBC2_RGBA_sRGB, 0, 16);
      setFormat(GFXFormatBC3_SRGB, MTLPixelFormatBC3_RGBA_sRGB, 0, 16);
   }
}

const GFXMetalFormatInfo& GFXMetalGetFormat(GFXFormat format)
{
   AssertFatal(format >= 0 && format < GFXFormat_COUNT, "GFXMetalGetFormat - bad format");
   return sFormats[(format >= 0 && format < GFXFormat_COUNT) ? format : 0];
}

MTLVertexFormat GFXMetalGetVertexFormat(GFXDeclType type)
{
   switch (type)
   {
   case GFXDeclType_Float:  return MTLVertexFormatFloat;
   case GFXDeclType_Float2: return MTLVertexFormatFloat2;
   case GFXDeclType_Float3: return MTLVertexFormatFloat3;
   case GFXDeclType_Float4: return MTLVertexFormatFloat4;
   case GFXDeclType_Color:  return MTLVertexFormatUChar4Normalized;  // RGBA, as Vulkan
   case GFXDeclType_UByte4: return MTLVertexFormatUChar4;
   default:                 return MTLVertexFormatInvalid;
   }
}

U32 GFXMetalGetRowPitch(GFXFormat format, U32 width)
{
   const GFXMetalFormatInfo& info = GFXMetalGetFormat(format);
   if (info.blockBytes)
      return getMax(1U, (width + 3) / 4) * info.blockBytes;
   return width * info.texelBytes;
}

U32 GFXMetalGetRowCount(GFXFormat format, U32 height)
{
   return GFXMetalGetFormat(format).blockBytes ? getMax(1U, (height + 3) / 4) : height;
}
