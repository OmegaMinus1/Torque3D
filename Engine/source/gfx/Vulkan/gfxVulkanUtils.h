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

#ifndef _GFXVULKANUTILS_H_
#define _GFXVULKANUTILS_H_

// volk loads every Vulkan entry point at run time, so the engine links no
// Vulkan import library and starts (without the Vulkan adapter) on machines
// that have no Vulkan loader.
#include <volk.h>

// VMA gets its entry points from volk at run time (vmaImportVulkanFunctionsFromVolk).
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include <vk_mem_alloc.h>

#include "platform/platform.h"
#include "console/console.h"

/// Name of a VkResult, for log messages.
const char* vkResultToString(VkResult result);

/// Logs a failed Vulkan call. Evaluates to true when the call succeeded.
#define VK_CHECK(call) _vkCheck((call), #call, __FILE__, __LINE__)

/// Logs a failure. VK_ERROR_DEVICE_LOST is reported once and asks the engine
/// to quit (no assert dialog, so unattended runs end too); the calls that fail after it are not logged.
void _vkReportFailure(VkResult result, const char* expr, const char* file, int line);

inline bool _vkCheck(VkResult result, const char* expr, const char* file, int line)
{
   if (result >= VK_SUCCESS)
      return true;
   _vkReportFailure(result, expr, file, line);
   return false;
}

#endif // _GFXVULKANUTILS_H_
