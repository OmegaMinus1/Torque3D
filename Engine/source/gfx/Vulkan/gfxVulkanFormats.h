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

#ifndef _GFXVULKANFORMATS_H_
#define _GFXVULKANFORMATS_H_

#include "gfx/Vulkan/gfxVulkanUtils.h"
#include "gfx/gfxEnums.h"

/// How a GFXFormat is stored in Vulkan.
struct GFXVulkanFormatInfo
{
   VkFormat format;              ///< VK_FORMAT_UNDEFINED if unsupported.
   VkComponentMapping swizzle;   ///< View swizzle (A8, X8 alpha).
   U32 texelBytes;               ///< Bytes per texel as uploaded; 0 for block formats.
   U32 blockBytes;               ///< Bytes per 4x4 block for BC formats, else 0.
   bool expandRGB;               ///< 24-bit RGB data is expanded to RGBA8 on upload.
   bool isDepth;
   bool hasStencil;
};

/// Fills the table; call once after the physical device is chosen (the
/// depth format depends on what the device supports).
void GFXVulkanInitFormats(VkPhysicalDevice physicalDevice);

const GFXVulkanFormatInfo& GFXVulkanGetFormat(GFXFormat format);

/// Vertex attribute format for a GFXDeclType.
VkFormat GFXVulkanGetDeclFormat(GFXDeclType type);

/// Bytes needed for one mip level of a 2D image in this format.
U32 GFXVulkanGetLevelSize(GFXFormat format, U32 width, U32 height);

/// Bytes per row of one mip level (block rows for BC formats).
U32 GFXVulkanGetRowPitch(GFXFormat format, U32 width);

/// Rows of one mip level (block rows for BC formats).
U32 GFXVulkanGetRowCount(GFXFormat format, U32 height);

#endif // _GFXVULKANFORMATS_H_
