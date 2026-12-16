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


// Render targets: the window's swapchain and depth buffer, and textures as
// attachments for dynamic rendering (design doc, Render targets and
// barriers).

#include "platform/platform.h"
#include "gfx/Vulkan/gfxVulkanTarget.h"
#include "gfx/Vulkan/gfxVulkanFormats.h"
#include "gfx/screenshot.h"
#include "gfx/bitmap/gBitmap.h"
#include "windowManager/platformWindow.h"

//-----------------------------------------------------------------------------
// Window target
//-----------------------------------------------------------------------------

GFXVulkanWindowTarget::GFXVulkanWindowTarget(GFXVulkanDevice* device, PlatformWindow* window, VkSurfaceKHR surface)
   : GFXWindowTarget(window),
     mDevice(device),
     mSurface(surface),
     mSwapchain(VK_NULL_HANDLE),
     mFormat(VK_FORMAT_UNDEFINED),
     mImageIndex(-1),
     mAcquireNext(0),
     mPendingAcquire(VK_NULL_HANDLE),
     mCaptureBuffer(VK_NULL_HANDLE),
     mCaptureAllocation(VK_NULL_HANDLE),
     mCapturePtr(NULL),
     mCaptureFormat(VK_FORMAT_UNDEFINED),
     mCaptureReady(false),
     mCaptureRequested(false),
     mNeedsRecreate(true),
     mVSync(true),
     mImmediateFirst(false)
{
   mExtent.width = 0;
   mExtent.height = 0;
   mCaptureExtent.width = 0;
   mCaptureExtent.height = 0;
}

GFXVulkanWindowTarget::~GFXVulkanWindowTarget()
{
   if (mDevice)
   {
      mDevice->waitIdle();
      _destroyAll();
      mDevice->mWindowTargets.remove(this);
   }
}

const Point2I GFXVulkanWindowTarget::getSize()
{
   // The back buffer's own size, as D3D11 reports it. The window's client
   // extent can lag a mode change by a few frames (the window system applies
   // it asynchronously), and render targets sized from it would then keep
   // the old size while the frame is drawn at the new one.
   if (mSwapchain != VK_NULL_HANDLE && !mNeedsRecreate)
      return Point2I(S32(mExtent.width), S32(mExtent.height));
   return mWindow->getClientExtent();
}

void GFXVulkanWindowTarget::resetMode()
{
   // Fullscreen and resolution changes are done by SDL on the window; the
   // swapchain just has to follow the new size.
   mNeedsRecreate = true;
   GFX->beginReset();
}

void GFXVulkanWindowTarget::activate()
{
   acquireImage();
}

bool GFXVulkanWindowTarget::_createSwapchain()
{
   VkPhysicalDevice physicalDevice = mDevice->getPhysicalDevice();
   VkDevice device = mDevice->getDevice();

   // Nothing may still be using the old images or semaphores.
   mDevice->waitIdle();

   VkSurfaceCapabilitiesKHR caps;
   if (!VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, mSurface, &caps)))
      return false;

   VkExtent2D extent = caps.currentExtent;
   if (extent.width == 0xFFFFFFFF)
   {
      // The surface takes its size from the swapchain (Wayland).
      const Point2I size = mWindow->getClientExtent();
      extent.width = mClampU(U32(size.x), caps.minImageExtent.width, caps.maxImageExtent.width);
      extent.height = mClampU(U32(size.y), caps.minImageExtent.height, caps.maxImageExtent.height);
   }
   if (extent.width == 0 || extent.height == 0)
      return false; // minimized

   // Surface format: 8-bit sRGB, as the D3D11 and GL backbuffers are (shaders
   // write linear colour and the hardware encodes it).
   U32 formatCount = 0;
   vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, mSurface, &formatCount, NULL);
   Vector<VkSurfaceFormatKHR> formats;
   formats.setSize(formatCount);
   vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, mSurface, &formatCount, formats.address());
   if (formatCount == 0)
      return false;
   VkSurfaceFormatKHR surfaceFormat = formats[0];
   for (U32 i = 0; i < formatCount; i++)
   {
      if ((formats[i].format == VK_FORMAT_B8G8R8A8_SRGB || formats[i].format == VK_FORMAT_R8G8B8A8_SRGB) &&
          formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
      {
         surfaceFormat = formats[i];
         break;
      }
   }

   // Present mode: FIFO is vsync and always available. Without vsync prefer
   // MAILBOX (no tearing), then IMMEDIATE. Some compositors pace MAILBOX at
   // the display refresh, so $Video::vulkanImmediatePresent puts IMMEDIATE
   // first, for measuring frame times above the refresh rate.
   const bool vsync = GFXDevice::smEnableVSync;
   const bool immediateFirst = _wantImmediatePresent();
   VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
   if (!vsync)
   {
      U32 modeCount = 0;
      vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, mSurface, &modeCount, NULL);
      Vector<VkPresentModeKHR> modes;
      modes.setSize(modeCount);
      vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, mSurface, &modeCount, modes.address());
      const VkPresentModeKHR first = immediateFirst ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
      const VkPresentModeKHR second = immediateFirst ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR;
      for (U32 i = 0; i < modeCount; i++)
      {
         if (modes[i] == first)
         {
            presentMode = first;
            break;
         }
         if (modes[i] == second)
            presentMode = second;
      }
   }

   U32 imageCount = caps.minImageCount + 1;
   if (caps.maxImageCount && imageCount > caps.maxImageCount)
      imageCount = caps.maxImageCount;

   VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
   if (!(caps.supportedCompositeAlpha & compositeAlpha))
   {
      for (U32 bit = 1; bit <= VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR; bit <<= 1)
      {
         if (caps.supportedCompositeAlpha & bit)
         {
            compositeAlpha = (VkCompositeAlphaFlagBitsKHR)bit;
            break;
         }
      }
   }

   VkSwapchainCreateInfoKHR createInfo = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
   createInfo.surface = mSurface;
   createInfo.minImageCount = imageCount;
   createInfo.imageFormat = surfaceFormat.format;
   createInfo.imageColorSpace = surfaceFormat.colorSpace;
   createInfo.imageExtent = extent;
   createInfo.imageArrayLayers = 1;
   createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                            VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
   createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
   createInfo.preTransform = caps.currentTransform;
   createInfo.compositeAlpha = compositeAlpha;
   createInfo.presentMode = presentMode;
   createInfo.clipped = VK_TRUE;
   createInfo.oldSwapchain = mSwapchain;

   VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
   const bool created = VK_CHECK(vkCreateSwapchainKHR(device, &createInfo, NULL, &newSwapchain));

   // The old swapchain is retired either way.
   _destroySwapchain();
   _destroyDepth();
   if (!created)
      return false;
   mSwapchain = newSwapchain;
   mFormat = surfaceFormat.format;
   mExtent = extent;
   mVSync = vsync;
   mImmediateFirst = immediateFirst;
   mNeedsRecreate = false;

   U32 count = 0;
   vkGetSwapchainImagesKHR(device, mSwapchain, &count, NULL);
   mImages.setSize(count);
   vkGetSwapchainImagesKHR(device, mSwapchain, &count, mImages.address());
   mImageLayouts.setSize(count);
   mRenderFinished.setSize(count);
   for (U32 i = 0; i < count; i++)
   {
      mImageLayouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
      VkSemaphoreCreateInfo semInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
      mRenderFinished[i] = VK_NULL_HANDLE;
      VK_CHECK(vkCreateSemaphore(device, &semInfo, NULL, &mRenderFinished[i]));
   }

   mAcquireSemaphores.setSize(count + 1);
   for (U32 i = 0; i < mAcquireSemaphores.size(); i++)
   {
      VkSemaphoreCreateInfo semInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
      mAcquireSemaphores[i] = VK_NULL_HANDLE;
      VK_CHECK(vkCreateSemaphore(device, &semInfo, NULL, &mAcquireSemaphores[i]));
   }
   mAcquireNext = 0;
   mPendingAcquire = VK_NULL_HANDLE;

   mImageViews.setSize(count);
   for (U32 i = 0; i < count; i++)
   {
      VkImageViewCreateInfo viewInfo = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
      viewInfo.image = mImages[i];
      viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
      viewInfo.format = mFormat;
      viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      viewInfo.subresourceRange.levelCount = 1;
      viewInfo.subresourceRange.layerCount = 1;
      mImageViews[i] = VK_NULL_HANDLE;
      if (!VK_CHECK(vkCreateImageView(device, &viewInfo, NULL, &mImageViews[i])))
         return false;
   }

   if (!_createDepth())
      return false;

   static const char* modeNames[] = { "immediate", "mailbox", "fifo", "fifo relaxed" };
   Con::printf("Vulkan: swapchain %ux%u, %u images, %s present",
               extent.width, extent.height, count, presentMode <= 3 ? modeNames[presentMode] : "other");
   return true;
}


void GFXVulkanWindowTarget::_destroySwapchain()
{
   mDevice->onWindowTargetReset(this);

   VkDevice device = mDevice->getDevice();
   for (U32 i = 0; i < mImageViews.size(); i++)
      if (mImageViews[i])
         vkDestroyImageView(device, mImageViews[i], NULL);
   mImageViews.clear();
   for (U32 i = 0; i < mRenderFinished.size(); i++)
      if (mRenderFinished[i])
         vkDestroySemaphore(device, mRenderFinished[i], NULL);
   mRenderFinished.clear();
   for (U32 i = 0; i < mAcquireSemaphores.size(); i++)
      if (mAcquireSemaphores[i])
         vkDestroySemaphore(device, mAcquireSemaphores[i], NULL);
   mAcquireSemaphores.clear();
   mPendingAcquire = VK_NULL_HANDLE;
   mImages.clear();
   mImageLayouts.clear();
   mImageIndex = -1;

   if (mSwapchain)
      vkDestroySwapchainKHR(device, mSwapchain, NULL);
   mSwapchain = VK_NULL_HANDLE;
}

void GFXVulkanWindowTarget::_destroyAll()
{
   _destroySwapchain();
   _destroyDepth();
   _destroyCapture();
   if (mSurface)
      vkDestroySurfaceKHR(mDevice->getInstance(), mSurface, NULL);
   mSurface = VK_NULL_HANDLE;
}

bool GFXVulkanWindowTarget::_createDepth()
{
   // A GFXVulkanImage like any depth texture, so texture targets can attach
   // it as GFXTextureTarget::sDefaultDepthStencil.
   return mDepth.create(GFXFormatD24S8, VK_IMAGE_VIEW_TYPE_2D, mExtent.width, mExtent.height, 1, 1, 1,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
}

void GFXVulkanWindowTarget::_destroyDepth()
{
   mDepth.release();
}

bool GFXVulkanWindowTarget::acquireImage()
{
   if (mImageIndex >= 0)
      return true;
   if (!mDevice || !mSurface)
      return false;

   const Point2I size = mWindow->getClientExtent();
   if (size.x <= 0 || size.y <= 0 || mWindow->isMinimized())
      return false;

   if (mVSync != GFXDevice::smEnableVSync || mImmediateFirst != _wantImmediatePresent())
      mNeedsRecreate = true;
   if (!mSwapchain || mNeedsRecreate || U32(size.x) != mExtent.width || U32(size.y) != mExtent.height)
   {
      if (!_createSwapchain())
         return false;
   }

   // Starts the frame's recording; acquire semaphores come from a ring one
   // longer than the image count, so by the time one comes round again the
   // submit that waited on it has finished.
   mDevice->getCommandBuffer();
   if (mStalledFrame == mDevice->getFrameNumber())
      return false;

   // A compositor that isn't showing the window (covered, on another workspace) may give no image back
   // until it is shown again: waiting for one without end would stop the game. So the wait is bounded, and
   // while no image comes the frame isn't drawn (as when minimized) and the game runs on.
   const U64 timeout = mStalledFrames ? 50000000ULL : 500000000ULL;
   for (U32 attempt = 0; attempt < 2; attempt++)
   {
      // Taken again each attempt: rebuilding an out of date swapchain
      // replaces the semaphores, and the retry used one already destroyed
      // (NVIDIA's driver crashes on it, when the window first goes full screen).
      if (mAcquireSemaphores.empty())
         return false;
      const VkSemaphore acquireSemaphore = mAcquireSemaphores[mAcquireNext];
      U32 index = 0;
      const F64 waitStart = GFXVulkanDevice::_cpuNowMs();
      const VkResult result = vkAcquireNextImageKHR(mDevice->getDevice(), mSwapchain, timeout,
                                                    acquireSemaphore, VK_NULL_HANDLE, &index);
      mDevice->addCpuWait(GFXVulkanDevice::_cpuNowMs() - waitStart);
      if (result == VK_TIMEOUT || result == VK_NOT_READY)
      {
         if (mStalledFrames++ == 0)
            Con::warnf("Vulkan: the window gave no image back for %u ms (not shown?); drawing pauses until it does",
                       U32(timeout / 1000000ULL));
         mStalledFrame = mDevice->getFrameNumber();
         return false;
      }
      if (mStalledFrames)
      {
         Con::printf("Vulkan: drawing again after %u frames without an image", mStalledFrames);
         mStalledFrames = 0;
      }
      if (result == VK_ERROR_OUT_OF_DATE_KHR)
      {
         if (!_createSwapchain())
            return false;
         continue;
      }
      if (result == VK_SUBOPTIMAL_KHR)
         mNeedsRecreate = true; // still usable this frame
      else if (!VK_CHECK(result))
         return false;

      mImageIndex = index;
      mPendingAcquire = acquireSemaphore;
      mAcquireNext = (mAcquireNext + 1) % mAcquireSemaphores.size();
      return true;
   }
   return false;
}

static void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                         VkImageLayout from, VkImageLayout to,
                         VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                         VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
   VkImageMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
   barrier.srcStageMask = srcStage;
   barrier.srcAccessMask = srcAccess;
   barrier.dstStageMask = dstStage;
   barrier.dstAccessMask = dstAccess;
   barrier.oldLayout = from;
   barrier.newLayout = to;
   barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.image = image;
   barrier.subresourceRange.aspectMask = aspect;
   barrier.subresourceRange.levelCount = 1;
   barrier.subresourceRange.layerCount = 1;

   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.imageMemoryBarrierCount = 1;
   dep.pImageMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(cmd, &dep);
}

void GFXVulkanWindowTarget::transitionForRendering(VkCommandBuffer cmd)
{
   // ALL_COMMANDS as the source chains with the image-available semaphore
   // wait (done at ALL_COMMANDS) and with any earlier rendering scope.
   const U32 index = mImageIndex;
   imageBarrier(cmd, mImages[index], VK_IMAGE_ASPECT_COLOR_BIT,
                mImageLayouts[index], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
   mImageLayouts[index] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}

void GFXVulkanWindowTarget::getAttachments(GFXVulkanAttachment* colors, U32& colorCount, GFXVulkanAttachment& depth)
{
   colors[0] = GFXVulkanAttachment();
   colors[0].view = mImageViews[mImageIndex];
   colors[0].format = mFormat;
   colors[0].extent = mExtent;
   colorCount = 1;

   depth = GFXVulkanAttachment();
   if (mDepth.isValid())
   {
      depth.image = &mDepth;
      depth.view = mDepth.getAttachmentView(0, 0);
      depth.format = mDepth.format;
      depth.extent = { mDepth.width, mDepth.height };
   }
}

void GFXVulkanWindowTarget::resolveTo(GFXTextureObject* tex)
{
   // D3D11 copies the back buffer as drawn so far this frame.
   if (!tex || mImageIndex < 0)
      return;
   GFXVulkanImage& dst = static_cast<GFXVulkanTextureObject*>(tex)->getImage();
   if (!dst.isValid())
      return;

   const U32 index = mImageIndex;
   VkCommandBuffer cmd = mDevice->getInlineTransferCommandBuffer();
   imageBarrier(cmd, mImages[index], VK_IMAGE_ASPECT_COLOR_BIT,
                mImageLayouts[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
   mImageLayouts[index] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

   VkCommandBuffer dstCmd = dst.beginTransfer(true);
   GFXVulkanCopyToTexture(dstCmd, mImages[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mFormat,
                          VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, mExtent, dst);
   dst.endTransfer(dstCmd);
   // The next rendering scope moves the image back to an attachment layout.
}

void GFXVulkanWindowTarget::_recordCapture(VkCommandBuffer cmd)
{
   const U32 index = mImageIndex;
   const VkDeviceSize size = VkDeviceSize(mExtent.width) * mExtent.height * 4;

   if (!mCaptureBuffer || mCaptureExtent.width != mExtent.width || mCaptureExtent.height != mExtent.height)
   {
      _destroyCapture();
      VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
      info.size = size;
      info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      VmaAllocationCreateInfo allocInfo = {};
      allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
      allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
      VmaAllocationInfo result;
      if (!VK_CHECK(vmaCreateBuffer(mDevice->getAllocator(), &info, &allocInfo, &mCaptureBuffer,
                                    &mCaptureAllocation, &result)))
         return;
      mCapturePtr = (U8*)result.pMappedData;
      mCaptureExtent = mExtent;
   }

   imageBarrier(cmd, mImages[index], VK_IMAGE_ASPECT_COLOR_BIT,
                mImageLayouts[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
   mImageLayouts[index] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

   VkBufferImageCopy region = {};
   region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   region.imageSubresource.layerCount = 1;
   region.imageExtent = { mExtent.width, mExtent.height, 1 };
   vkCmdCopyImageToBuffer(cmd, mImages[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mCaptureBuffer, 1, &region);

   VkBufferMemoryBarrier2 hostBarrier = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2 };
   hostBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
   hostBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
   hostBarrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
   hostBarrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
   hostBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   hostBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   hostBarrier.buffer = mCaptureBuffer;
   hostBarrier.size = VK_WHOLE_SIZE;
   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.bufferMemoryBarrierCount = 1;
   dep.pBufferMemoryBarriers = &hostBarrier;
   vkCmdPipelineBarrier2(cmd, &dep);

   mCaptureFormat = mFormat;
   mCaptureReady = true;
}

void GFXVulkanWindowTarget::_destroyCapture()
{
   if (mCaptureBuffer)
      vmaDestroyBuffer(mDevice->getAllocator(), mCaptureBuffer, mCaptureAllocation);
   mCaptureBuffer = VK_NULL_HANDLE;
   mCaptureAllocation = VK_NULL_HANDLE;
   mCapturePtr = NULL;
   mCaptureExtent.width = 0;
   mCaptureExtent.height = 0;
   mCaptureReady = false;
}

GBitmap* GFXVulkanWindowTarget::captureBackBuffer()
{
   if (!mCaptureReady || !mCapturePtr)
      return NULL;

   // The copy was submitted with the last present.
   mDevice->waitIdle();
   vmaInvalidateAllocation(mDevice->getAllocator(), mCaptureAllocation, 0, VK_WHOLE_SIZE);

   const U32 width = mCaptureExtent.width;
   const U32 height = mCaptureExtent.height;
   const bool bgra = mCaptureFormat == VK_FORMAT_B8G8R8A8_UNORM || mCaptureFormat == VK_FORMAT_B8G8R8A8_SRGB;

   // RGB like the GL and D3D11 captures: tiled screenshots copy rows assuming
   // three bytes a pixel.
   GBitmap* bitmap = new GBitmap(width, height, false, GFXFormatR8G8B8);
   U8* dest = bitmap->getWritableBits();
   const U8* src = mCapturePtr;
   for (U32 i = 0; i < width * height; i++, src += 4, dest += 3)
   {
      dest[0] = bgra ? src[2] : src[0];
      dest[1] = src[1];
      dest[2] = bgra ? src[0] : src[2];
   }
   mCaptureReady = false;
   return bitmap;
}

bool GFXVulkanWindowTarget::present()
{
   if (!mDevice)
      return false;

   if (mImageIndex < 0)
   {
      // Nothing was rendered to the window this frame (e.g. minimized);
      // still submit whatever was recorded so frame slots keep moving.
      mDevice->submitFrame();
      return true;
   }

   const U32 index = mImageIndex;
   VkCommandBuffer cmd = mDevice->getInlineTransferCommandBuffer();

   if ((gScreenShot && gScreenShot->isPending()) || mCaptureRequested)
   {
      _recordCapture(cmd);
      mCaptureRequested = false;
   }

   imageBarrier(cmd, mImages[index], VK_IMAGE_ASPECT_COLOR_BIT,
                mImageLayouts[index], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);

   mDevice->submitFrame(mRenderFinished[index]);

   VkPresentInfoKHR presentInfo = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
   presentInfo.waitSemaphoreCount = 1;
   presentInfo.pWaitSemaphores = &mRenderFinished[index];
   presentInfo.swapchainCount = 1;
   presentInfo.pSwapchains = &mSwapchain;
   presentInfo.pImageIndices = &index;

   const F64 presentStart = GFXVulkanDevice::_cpuNowMs();
   const VkResult result = vkQueuePresentKHR(mDevice->getQueue(), &presentInfo);
   mDevice->addCpuWait(GFXVulkanDevice::_cpuNowMs() - presentStart);
   if (result >= VK_SUCCESS)
      mDevice->mPresentCount++;
   if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
      mNeedsRecreate = true;
   else
      VK_CHECK(result);

   // Like a flip-discard swapchain, contents aren't kept between frames.
   mImageLayouts[index] = VK_IMAGE_LAYOUT_UNDEFINED;
   mImageIndex = -1;
   return true;
}

//-----------------------------------------------------------------------------
// Copies into textures
//-----------------------------------------------------------------------------

/// The format with sRGB encoding dropped: D3D11 copies between the UNORM and
/// SRGB variants as raw bits.
static VkFormat copyClass(VkFormat format)
{
   switch (format)
   {
   case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
   case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
   case VK_FORMAT_BC1_RGBA_SRGB_BLOCK: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
   case VK_FORMAT_BC2_SRGB_BLOCK: return VK_FORMAT_BC2_UNORM_BLOCK;
   case VK_FORMAT_BC3_SRGB_BLOCK: return VK_FORMAT_BC3_UNORM_BLOCK;
   default: return format;
   }
}

static bool isSrgb(VkFormat format)
{
   return copyClass(format) != format;
}

/// The scratch format for a byte-preserving copy between 8-bit formats that
/// differ in channel order and sRGB encoding, or GFXFormat_COUNT if none is
/// needed (or there is no GFX format for it).
static GFXFormat scratchForCopy(VkFormat src, VkFormat dst)
{
   if (isSrgb(src) == isSrgb(dst))
      return GFXFormat_COUNT;
   const VkFormat srcClass = copyClass(src);
   if (srcClass != VK_FORMAT_R8G8B8A8_UNORM && srcClass != VK_FORMAT_B8G8R8A8_UNORM)
      return GFXFormat_COUNT;
   switch (copyClass(dst))
   {
   case VK_FORMAT_R8G8B8A8_UNORM: return isSrgb(src) ? GFXFormatR8G8B8A8_SRGB : GFXFormatR8G8B8A8;
   case VK_FORMAT_B8G8R8A8_UNORM: return isSrgb(src) ? GFXFormat_COUNT : GFXFormatB8G8R8A8;
   default:                       return GFXFormat_COUNT;
   }
}

void GFXVulkanCopyToTexture(VkCommandBuffer cmd, VkImage src, VkImageLayout srcLayout, VkFormat srcFormat,
                            VkImageAspectFlags srcAspect, U32 srcMip, U32 srcLayer, VkExtent2D srcExtent,
                            GFXVulkanImage& dst)
{
   // dst is inside beginTransfer()/endTransfer(), so TRANSFER_DST_OPTIMAL.
   const U32 width = getMin(srcExtent.width, dst.width);
   const U32 height = getMin(srcExtent.height, dst.height);

   if (copyClass(srcFormat) == copyClass(dst.format))
   {
      VkImageCopy region = {};
      region.srcSubresource.aspectMask = srcAspect;
      region.srcSubresource.mipLevel = srcMip;
      region.srcSubresource.baseArrayLayer = srcLayer;
      region.srcSubresource.layerCount = 1;
      region.dstSubresource.aspectMask = dst.aspect;
      region.dstSubresource.layerCount = 1;
      region.extent = { width, height, 1 };
      vkCmdCopyImage(cmd, src, srcLayout, dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      return;
   }

   // Different formats (a BGRA swapchain into an RGBA texture): a blit
   // converts, at the same size so nothing is filtered.
   if (!GFXVulkanImage::canBlit(srcFormat) || !GFXVulkanImage::canBlit(dst.format) ||
       (srcAspect & VK_IMAGE_ASPECT_DEPTH_BIT))
   {
      static bool warned = false;
      if (!warned)
         Con::warnf("Vulkan: cannot copy format %d into format %d", (S32)srcFormat, (S32)dst.format);
      warned = true;
      return;
   }

   VkImageBlit blit = {};
   blit.srcSubresource.aspectMask = srcAspect;
   blit.srcSubresource.mipLevel = srcMip;
   blit.srcSubresource.baseArrayLayer = srcLayer;
   blit.srcSubresource.layerCount = 1;
   blit.srcOffsets[1] = { S32(width), S32(height), 1 };
   blit.dstSubresource.aspectMask = dst.aspect;
   blit.dstSubresource.layerCount = 1;
   blit.dstOffsets[1] = { S32(width), S32(height), 1 };

   // A blit decodes an sRGB source and encodes an sRGB destination, so
   // between sRGB and UNORM it would change the bytes; D3D11's copy keeps
   // them. Blit into a scratch image in the destination's channel order
   // with the source's encoding (only the order changes), then copy that.
   const GFXFormat scratchFormat = scratchForCopy(srcFormat, dst.format);
   if (scratchFormat != GFXFormat_COUNT)
   {
      GFXVulkanImage scratch;
      // Attachment usage, so release() pools it for the next copy.
      if (scratch.create(scratchFormat, VK_IMAGE_VIEW_TYPE_2D, width, height, 1, 1, 1,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
      {
         imageBarrier(cmd, scratch.image, VK_IMAGE_ASPECT_COLOR_BIT, scratch.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
         vkCmdBlitImage(cmd, src, srcLayout, scratch.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                        VK_FILTER_NEAREST);
         imageBarrier(cmd, scratch.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

         VkImageCopy region = {};
         region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
         region.srcSubresource.layerCount = 1;
         region.dstSubresource.aspectMask = dst.aspect;
         region.dstSubresource.layerCount = 1;
         region.extent = { width, height, 1 };
         vkCmdCopyImage(cmd, scratch.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

         // Pooled images are kept shader-readable.
         imageBarrier(cmd, scratch.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE);
         scratch.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
         scratch.lastUsedFrame = VKDEVICE->getFrameNumber();
         scratch.release();
         return;
      }
   }

   vkCmdBlitImage(cmd, src, srcLayout, dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                  VK_FILTER_NEAREST);
}

static void subresourceBarrier(VkCommandBuffer cmd, GFXVulkanImage& img, U32 mip, U32 layer,
                               VkImageLayout from, VkImageLayout to,
                               VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                               VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
   VkImageMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
   barrier.srcStageMask = srcStage;
   barrier.srcAccessMask = srcAccess;
   barrier.dstStageMask = dstStage;
   barrier.dstAccessMask = dstAccess;
   barrier.oldLayout = from;
   barrier.newLayout = to;
   barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.image = img.image;
   barrier.subresourceRange.aspectMask = img.aspect;
   barrier.subresourceRange.baseMipLevel = mip;
   barrier.subresourceRange.levelCount = 1;
   barrier.subresourceRange.baseArrayLayer = layer;
   barrier.subresourceRange.layerCount = 1;

   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.imageMemoryBarrierCount = 1;
   dep.pImageMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(cmd, &dep);
}

//-----------------------------------------------------------------------------
// Texture target
//-----------------------------------------------------------------------------

GFXVulkanTextureTarget::GFXVulkanTextureTarget(bool genMips)
{
   mGenMips = genMips;
}

GFXVulkanTextureTarget::~GFXVulkanTextureTarget()
{
}

const Point2I GFXVulkanTextureTarget::getSize()
{
   // Like D3D11: the size of Color0 (at the attached mip).
   const Slot& color = mSlots[Color0];
   if (color.texture.isValid())
      return Point2I(getMax(1U, color.texture->getWidth() >> color.mip), getMax(1U, color.texture->getHeight() >> color.mip));
   if (color.cubemap.isValid())
   {
      const S32 size = getMax(1, S32(color.cubemap->getSize()) >> color.mip);
      return Point2I(size, size);
   }

   const Slot& depth = mSlots[DepthStencil];
   if (depth.texture.isValid())
      return Point2I(getMax(1U, depth.texture->getWidth() >> depth.mip), getMax(1U, depth.texture->getHeight() >> depth.mip));
   if (depth.defaultDepth)
   {
      GFXVulkanImage* image = VKDEVICE->getDefaultDepthImage();
      if (image)
         return Point2I(image->width, image->height);
   }
   return Point2I(0, 0);
}

GFXFormat GFXVulkanTextureTarget::getFormat()
{
   const Slot& color = mSlots[Color0];
   if (color.texture.isValid())
      return color.texture->getFormat();
   if (color.cubemap.isValid())
      return color.cubemap->getFormat();
   return GFXFormatR8G8B8A8;
}

void GFXVulkanTextureTarget::attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel, U32 zOffset, U32 faceIndex)
{
   AssertFatal(slot < MaxRenderSlotId, "GFXVulkanTextureTarget::attachTexture - out of range slot.");
   invalidateState();

   Slot& s = mSlots[slot];
   s = Slot();
   if (!tex)
      return;

   // A marker for the device's own depth buffer, not a real texture.
   if (tex == GFXTextureTarget::sDefaultDepthStencil)
   {
      s.defaultDepth = true;
      return;
   }

   s.texture = tex;
   s.mip = mipLevel;
   // Cube textures render one face, volume textures one slice (zOffset,
   // as GL does; D3D11 ignores it).
   GFXVulkanImage& image = static_cast<GFXVulkanTextureObject*>(tex)->getImage();
   if (image.is3D())
      s.layer = zOffset;
   else
      s.layer = image.layers > 1 ? getMin(faceIndex, image.layers - 1) : 0;
}

void GFXVulkanTextureTarget::attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel)
{
   AssertFatal(slot < MaxRenderSlotId, "GFXVulkanTextureTarget::attachTexture - out of range slot.");
   invalidateState();

   Slot& s = mSlots[slot];
   s = Slot();
   if (!tex)
      return;
   s.cubemap = tex;
   s.layer = getMin(face, 5U);
   s.mip = mipLevel;
}

GFXVulkanImage* GFXVulkanTextureTarget::_getImage(U32 slot)
{
   Slot& s = mSlots[slot];
   GFXVulkanImage* image = NULL;
   if (s.defaultDepth)
      image = VKDEVICE->getDefaultDepthImage();
   else if (s.texture.isValid())
      image = &static_cast<GFXVulkanTextureObject*>(s.texture.getPointer())->getRenderImage();
   else if (s.cubemap.isValid())
      image = &static_cast<GFXVulkanCubemap*>(s.cubemap.getPointer())->getImage();
   return (image && image->isValid()) ? image : NULL;
}

bool GFXVulkanTextureTarget::_fillAttachment(U32 slot, GFXVulkanAttachment& out)
{
   out = GFXVulkanAttachment();
   GFXVulkanImage* image = _getImage(slot);
   if (!image)
      return false;
   if (!image->canAttach() || image->isDepth() != (slot == DepthStencil))
   {
      static bool warned = false;
      if (!warned)
         Con::warnf("Vulkan: a texture without the right render-target profile was attached to slot %u", slot);
      warned = true;
      return false;
   }

   const Slot& s = mSlots[slot];
   out.image = image;
   out.mip = getMin(s.mip, image->mipLevels - 1);
   out.layer = getMin(s.layer, image->getLastAttachLayer(out.mip));
   out.view = image->getAttachmentView(out.mip, out.layer);
   out.format = image->format;
   out.extent = { image->getLevelWidth(out.mip), image->getLevelHeight(out.mip) };
   out.samples = image->samples;
   return out.view != VK_NULL_HANDLE;
}

bool GFXVulkanTextureTarget::getAttachments(GFXVulkanAttachment* colors, U32& colorCount, GFXVulkanAttachment& depth)
{
   colorCount = 0;
   for (U32 i = 0; i < GFXVulkanDevice::MaxColorAttachments; i++)
   {
      if (_fillAttachment(Color0 + i, colors[i]))
         colorCount = i + 1;
   }
   _fillAttachment(DepthStencil, depth);

   // The default depth buffer is the window's. A target larger than the
   // window (render targets keep their size when the window shrinks, and
   // draw into a sub-viewport) would be cut down to it, as the render area
   // covers only what every attachment covers; it renders without depth
   // instead.
   if (mSlots[DepthStencil].defaultDepth && depth.view != VK_NULL_HANDLE)
   {
      for (U32 i = 0; i < colorCount; i++)
      {
         if (colors[i].view != VK_NULL_HANDLE &&
             (colors[i].extent.width > depth.extent.width || colors[i].extent.height > depth.extent.height))
         {
            depth = GFXVulkanAttachment();
            break;
         }
      }
   }
   return colorCount > 0 || depth.view != VK_NULL_HANDLE;
}

void GFXVulkanTextureTarget::deactivate()
{
   // Like D3D11's GenerateMips after rendering into a texture with mips.
   if (!mGenMips)
      return;
   for (U32 slot = Color0; slot < MaxRenderSlotId; slot++)
   {
      Slot& s = mSlots[slot];
      if (!s.texture.isValid() || s.mip != 0)
         continue;
      GFXVulkanTextureObject* tex = static_cast<GFXVulkanTextureObject*>(s.texture.getPointer());
      if (tex->getImage().isValid() && tex->getImage().mipLevels > 1)
         tex->generateMipMaps();
   }
}

void GFXVulkanTextureTarget::resolveTo(GFXTextureObject* tex)
{
   GFXVulkanImage* src = _getImage(Color0);
   if (!src || !tex)
      return;
   // A multisampled target: resolve it, then copy from its texture.
   if (src->samples != VK_SAMPLE_COUNT_1_BIT)
   {
      resolve();
      src = &static_cast<GFXVulkanTextureObject*>(mSlots[Color0].texture.getPointer())->getImage();
   }
   GFXVulkanImage& dst = static_cast<GFXVulkanTextureObject*>(tex)->getImage();
   if (!dst.isValid() || &dst == src)
      return;

   const Slot& s = mSlots[Color0];
   const U32 mip = getMin(s.mip, src->mipLevels - 1);
   const U32 layer = getMin(s.layer, src->layers - 1);
   if (src->is3D())
   {
      static bool warned = false;
      if (!warned)
         Con::warnf("GFXVulkanTextureTarget::resolveTo - resolving a volume texture slice isn't supported");
      warned = true;
      return;
   }

   // Ends the rendering scope, which returns src to its resting layout.
   VkCommandBuffer cmd = VKDEVICE->getInlineTransferCommandBuffer();
   subresourceBarrier(cmd, *src, mip, layer, src->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

   VkCommandBuffer dstCmd = dst.beginTransfer(true);
   VkExtent2D extent = { src->getLevelWidth(mip), src->getLevelHeight(mip) };
   GFXVulkanCopyToTexture(dstCmd, src->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, src->format, src->aspect,
                          mip, layer, extent, dst);
   dst.endTransfer(dstCmd);

   subresourceBarrier(cmd, *src, mip, layer, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, src->layout,
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_NONE,
                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
}

void GFXVulkanTextureTarget::resolve()
{
   for (U32 slot = 0; slot < MaxRenderSlotId; slot++)
   {
      Slot& s = mSlots[slot];
      if (!s.texture.isValid())
         continue;
      GFXVulkanTextureObject* tex = static_cast<GFXVulkanTextureObject*>(s.texture.getPointer());
      GFXVulkanImage* msaa = tex->getMsaaImage();
      GFXVulkanImage& dst = tex->getImage();
      if (!msaa || !dst.isValid())
         continue;
      if (msaa->isDepth())
      {
         // vkCmdResolveImage is colour only; D3D11 can't resolve depth either.
         static bool warned = false;
         if (!warned)
            Con::warnf("GFXVulkanTextureTarget::resolve - multisampled depth isn't resolved");
         warned = true;
         continue;
      }

      // Ends the rendering scope, which returns msaa to its resting layout.
      VkCommandBuffer cmd = VKDEVICE->getInlineTransferCommandBuffer();
      subresourceBarrier(cmd, *msaa, 0, 0, msaa->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_RESOLVE_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
      VkCommandBuffer dstCmd = dst.beginTransfer(true);
      VkImageResolve region = {};
      region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      region.srcSubresource.layerCount = 1;
      region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      region.dstSubresource.layerCount = 1;
      region.extent = { getMin(msaa->width, dst.width), getMin(msaa->height, dst.height), 1 };
      vkCmdResolveImage(dstCmd, msaa->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      dst.endTransfer(dstCmd);
      subresourceBarrier(cmd, *msaa, 0, 0, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, msaa->layout,
                         VK_PIPELINE_STAGE_2_RESOLVE_BIT, VK_ACCESS_2_NONE,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
   }
}
