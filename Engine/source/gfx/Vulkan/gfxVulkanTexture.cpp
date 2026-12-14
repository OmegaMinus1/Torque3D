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
#include "gfx/Vulkan/gfxVulkanTexture.h"
#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/Vulkan/gfxVulkanFormats.h"

#include "gfx/bitmap/ddsFile.h"
#include "gfx/bitmap/gBitmap.h"
#include "gfx/bitmap/imageUtils.h"
#include "gfx/gfxCardProfile.h"
#include "core/util/safeDelete.h"

//-----------------------------------------------------------------------------
// GFXVulkanImage
//-----------------------------------------------------------------------------

bool GFXVulkanImage::canBlit(VkFormat fmt)
{
   VkFormatProperties props;
   vkGetPhysicalDeviceFormatProperties(VKDEVICE->getPhysicalDevice(), fmt, &props);
   const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                     VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
   return (props.optimalTilingFeatures & need) == need;
}

bool GFXVulkanImage::create(GFXFormat fmt, VkImageViewType type, U32 w, U32 h, U32 depth3D, U32 mips,
                            U32 numLayers, VkImageUsageFlags extraUsage, VkSampleCountFlagBits sampleCount)
{
   release();

   const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(fmt);
   if (info.format == VK_FORMAT_UNDEFINED)
   {
      Con::errorf("GFXVulkanImage::create - format %d has no Vulkan equivalent", (S32)fmt);
      return false;
   }

   GFXVulkanDevice* device = VKDEVICE;
   gfxFormat = fmt;
   format = info.format;
   linearFilterable = VKDEVICE->canFilterLinear(format);
   viewType = type;
   width = getMax(w, 1U);
   height = getMax(h, 1U);
   depth = getMax(depth3D, 1U);
   mipLevels = getMax(mips, 1U);
   layers = getMax(numLayers, 1U);
   aspect = info.isDepth ? (VK_IMAGE_ASPECT_DEPTH_BIT | (info.hasStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0))
                         : VK_IMAGE_ASPECT_COLOR_BIT;
   layout = VK_IMAGE_LAYOUT_UNDEFINED;
   lastUsedFrame = 0;
   attached = false;
   samples = sampleCount;
   if (samples != VK_SAMPLE_COUNT_1_BIT)
   {
      viewType = type = VK_IMAGE_VIEW_TYPE_2D;
      depth = mipLevels = layers = 1;
   }

   const VkImageUsageFlags fullUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                       VK_IMAGE_USAGE_TRANSFER_SRC_BIT | extraUsage;
   if (samples == VK_SAMPLE_COUNT_1_BIT && _takeFromPool(fullUsage))
      return true;

   VkImageCreateInfo createInfo = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
   createInfo.imageType = type == VK_IMAGE_VIEW_TYPE_3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
   createInfo.format = format;
   createInfo.extent = { width, height, depth };
   createInfo.mipLevels = mipLevels;
   createInfo.arrayLayers = layers;
   createInfo.samples = samples;
   createInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
   createInfo.usage = fullUsage;
   usage = createInfo.usage;
   createInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
   createInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
   if (type == VK_IMAGE_VIEW_TYPE_CUBE || type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY)
      createInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
   // Volume render targets are drawn one slice at a time through 2D views.
   if (type == VK_IMAGE_VIEW_TYPE_3D && (extraUsage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)))
      createInfo.flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;

   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
   // Large render targets get memory of their own; small ones (luminance
   // chains, small light maps) share blocks, as the best-practices layer
   // asks for under 1 MiB. VMA still goes dedicated where the driver says so.
   const U64 approxBytes = U64(width) * height * depth * layers * getMax(info.texelBytes, 1U);
   if ((extraUsage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) &&
       approxBytes >= (1 << 20))
      allocInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;

   if (!VK_CHECK(vmaCreateImage(device->getAllocator(), &createInfo, &allocInfo, &image, &allocation, NULL)))
   {
      image = VK_NULL_HANDLE;
      allocation = VK_NULL_HANDLE;
      return false;
   }

   VkImageViewCreateInfo viewInfo = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
   viewInfo.image = image;
   viewInfo.viewType = type;
   viewInfo.format = format;
   viewInfo.components = info.swizzle;
   // A sampled depth/stencil view reads depth.
   viewInfo.subresourceRange.aspectMask = info.isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
   viewInfo.subresourceRange.levelCount = mipLevels;
   viewInfo.subresourceRange.layerCount = layers;
   if (!VK_CHECK(vkCreateImageView(device->getDevice(), &viewInfo, NULL, &view)))
   {
      release();
      return false;
   }

   if ((type == VK_IMAGE_VIEW_TYPE_2D || type == VK_IMAGE_VIEW_TYPE_CUBE) && !info.isDepth &&
       samples == VK_SAMPLE_COUNT_1_BIT)
      bindlessIndex = device->registerBindless(view, type);

   // Start out zeroed and readable, as D3D11 textures are.
   VkCommandBuffer cmd = beginTransfer();
   if (!info.blockBytes)
      clear(cmd);
   endTransfer(cmd);
   return true;
}

//-----------------------------------------------------------------------------
// Render target pool
//-----------------------------------------------------------------------------

struct GFXVulkanImage::Pooled
{
   VkImage image;
   VmaAllocation allocation;
   VkImageView view;
   Vector<AttachmentView> attachmentViews;
   VkImageLayout layout;
   U32 bindlessIndex;
   VkFormat format;
   VkImageViewType viewType;
   U32 width, height, depth, mipLevels, layers;
   VkImageUsageFlags usage;
   U64 releasedFrame;   ///< Reusable once the GPU has finished this frame.
};

static Vector<GFXVulkanImage::Pooled*>& getImagePool()
{
   static Vector<GFXVulkanImage::Pooled*> sPool;
   return sPool;
}

static const U32 PoolMaxImages = 32;
static bool sPoolClosed = false;
static const U64 PoolMaxIdleFrames = 120;

static void destroyPooled(GFXVulkanDevice* device, GFXVulkanImage::Pooled* p)
{
   for (U32 i = 0; i < p->attachmentViews.size(); i++)
      vkDestroyImageView(device->getDevice(), p->attachmentViews[i].view, NULL);
   if (p->view)
      vkDestroyImageView(device->getDevice(), p->view, NULL);
   if (p->image)
      vmaDestroyImage(device->getAllocator(), p->image, p->allocation);
   delete p;
}

bool GFXVulkanImage::_takeFromPool(VkImageUsageFlags fullUsage)
{
   if (!(fullUsage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)))
      return false;
   GFXVulkanDevice* device = VKDEVICE;
   const U64 completed = device->getCompletedFrame();
   Vector<Pooled*>& pool = getImagePool();
   for (U32 i = 0; i < pool.size(); i++)
   {
      Pooled* p = pool[i];
      if (p->format != format || p->viewType != viewType || p->width != width || p->height != height ||
          p->depth != depth || p->mipLevels != mipLevels || p->layers != layers || p->usage != fullUsage ||
          p->releasedFrame > completed)
         continue;
      pool.erase(i);
      image = p->image;
      allocation = p->allocation;
      view = p->view;
      mAttachmentViews = p->attachmentViews;
      layout = p->layout;
      bindlessIndex = p->bindlessIndex;
      usage = fullUsage;
      delete p;
      // Old contents stay: a target is written before it is read, and
      // post effects clear the ones they need clear.
      return true;
   }
   return false;
}

void GFXVulkanImage::trimPool(bool all)
{
   Vector<Pooled*>& pool = getImagePool();
   if (all)
      sPoolClosed = true;   // the device is going away: release() destroys from now on
   if (pool.empty() || !GFX)
      return;
   GFXVulkanDevice* device = VKDEVICE;
   const U64 frame = device->getFrameNumber();

   // Take the expired entries out first: releasing a bindless slot can begin
   // a frame, which trims the pool again.
   Vector<Pooled*> expired;
   for (S32 i = pool.size() - 1; i >= 0; i--)
   {
      if (!all && pool[i]->releasedFrame + PoolMaxIdleFrames > frame)
         continue;
      expired.push_back(pool[i]);
      pool.erase(i);
   }
   for (U32 i = 0; i < expired.size(); i++)
   {
      if (!all)
         device->releaseBindless(expired[i]->bindlessIndex);
      // Released long enough ago (or the device is idle) for the GPU to be done.
      destroyPooled(device, expired[i]);
   }
}

void GFXVulkanImage::openPool()
{
   sPoolClosed = false;
}

void GFXVulkanImage::release()
{
   if (!image && !view)
      return;

   if (GFX && image && !attached && !sPoolClosed && samples == VK_SAMPLE_COUNT_1_BIT && (usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)))
   {
      GFXVulkanDevice* device = VKDEVICE;
      Vector<Pooled*>& pool = getImagePool();
      if (device->getDevice() && pool.size() >= PoolMaxImages)
      {
         // Oldest first; it may still be in flight, so its destruction waits.
         Pooled* old = pool[0];
         pool.erase(0U);
         device->releaseBindless(old->bindlessIndex);
         device->deferDestroy([device, old]() { destroyPooled(device, old); });
      }
      if (device->getDevice())
      {
         Pooled* p = new Pooled;
         p->image = image;
         p->allocation = allocation;
         p->view = view;
         p->attachmentViews = mAttachmentViews;
         p->layout = layout;
         p->bindlessIndex = bindlessIndex;
         p->format = format;
         p->viewType = viewType;
         p->width = width;
         p->height = height;
         p->depth = depth;
         p->mipLevels = mipLevels;
         p->layers = layers;
         p->usage = usage;
         p->releasedFrame = device->getFrameNumber();
         pool.push_back(p);

         mAttachmentViews.clear();
         image = VK_NULL_HANDLE;
         allocation = VK_NULL_HANDLE;
         view = VK_NULL_HANDLE;
         layout = VK_IMAGE_LAYOUT_UNDEFINED;
         usage = 0;
         bindlessIndex = InvalidBindless;
         return;
      }
   }

   VkImage oldImage = image;
   VmaAllocation oldAllocation = allocation;
   Vector<VkImageView> oldViews;
   if (view)
      oldViews.push_back(view);
   for (U32 i = 0; i < mAttachmentViews.size(); i++)
      oldViews.push_back(mAttachmentViews[i].view);
   mAttachmentViews.clear();

   if (GFX)
   {
      GFXVulkanDevice* device = VKDEVICE;
      // The open rendering scope may still name this image.
      if (attached)
         device->endRendering();
      if (bindlessIndex != InvalidBindless)
         device->releaseBindless(bindlessIndex);
      device->deferDestroy([device, oldImage, oldAllocation, oldViews]()
      {
         for (U32 i = 0; i < oldViews.size(); i++)
            vkDestroyImageView(device->getDevice(), oldViews[i], NULL);
         if (oldImage)
            vmaDestroyImage(device->getAllocator(), oldImage, oldAllocation);
      });
   }
   image = VK_NULL_HANDLE;
   allocation = VK_NULL_HANDLE;
   view = VK_NULL_HANDLE;
   layout = VK_IMAGE_LAYOUT_UNDEFINED;
   usage = 0;
   attached = false;
   bindlessIndex = InvalidBindless;
}

static void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                         VkImageLayout from, VkImageLayout to,
                         VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                         VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                         U32 baseMip = 0, U32 mipCount = VK_REMAINING_MIP_LEVELS)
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
   barrier.subresourceRange.baseMipLevel = baseMip;
   barrier.subresourceRange.levelCount = mipCount;
   barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.imageMemoryBarrierCount = 1;
   dep.pImageMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(cmd, &dep);
}

VkCommandBuffer GFXVulkanImage::beginTransfer(bool inlineCopy)
{
   GFXVulkanDevice* device = VKDEVICE;

   // A copy into an image this frame already drew with must come after
   // those draws, so it goes in the frame's own command buffer.
   const bool usedThisFrame = device->isRecording() && lastUsedFrame == device->getFrameNumber();
   VkCommandBuffer cmd = (inlineCopy || usedThisFrame) ? device->getInlineTransferCommandBuffer()
                                                       : device->getUploadCommandBuffer();

   imageBarrier(cmd, image, aspect, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
   layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
   return cmd;
}

void GFXVulkanImage::endTransfer(VkCommandBuffer cmd)
{
   imageBarrier(cmd, image, aspect, layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
   layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void GFXVulkanImage::uploadLevel(VkCommandBuffer cmd, U32 mip, U32 layer, const U8* data, U32 srcRowPitch,
                                 U32 x, U32 y, U32 w, U32 h, U32 d)
{
   if (!data || mip >= mipLevels)
      return;

   const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(gfxFormat);
   if (w == 0) w = getLevelWidth(mip);
   if (h == 0) h = getLevelHeight(mip);
   d = getMax(d, 1U);

   // Pack the rows tightly into transient memory.
   const U32 dstRowPitch = GFXVulkanGetRowPitch(gfxFormat, w);
   const U32 rows = GFXVulkanGetRowCount(gfxFormat, h);
   const U32 srcTexel = info.expandRGB ? 3 : info.texelBytes;
   if (srcRowPitch == 0)
      srcRowPitch = info.blockBytes ? dstRowPitch : w * srcTexel;

   const U32 sliceBytes = dstRowPitch * rows;
   GFXVulkanBufferAlloc staging = VKDEVICE->allocTransient(sliceBytes * d, 16);

   for (U32 slice = 0; slice < d; slice++)
   {
      for (U32 row = 0; row < rows; row++)
      {
         const U8* src = data + (slice * rows + row) * srcRowPitch;
         U8* dst = staging.ptr + slice * sliceBytes + row * dstRowPitch;
         if (info.expandRGB)
         {
            for (U32 i = 0; i < w; i++)
            {
               dst[i * 4 + 0] = src[i * 3 + 0];
               dst[i * 4 + 1] = src[i * 3 + 1];
               dst[i * 4 + 2] = src[i * 3 + 2];
               dst[i * 4 + 3] = 255;
            }
         }
         else
            dMemcpy(dst, src, getMin(srcRowPitch, dstRowPitch));
      }
   }

   VkBufferImageCopy region = {};
   region.bufferOffset = staging.offset;
   region.imageSubresource.aspectMask = info.isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
   region.imageSubresource.mipLevel = mip;
   region.imageSubresource.baseArrayLayer = layer;
   region.imageSubresource.layerCount = 1;
   region.imageOffset = { (S32)x, (S32)y, 0 };
   region.imageExtent = { w, h, d };
   vkCmdCopyBufferToImage(cmd, staging.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

bool GFXVulkanImage::generateMips(VkCommandBuffer cmd, U32 fromLevel)
{
   if (fromLevel == 0 || fromLevel >= mipLevels)
      return true;
   if (!canBlit(format))
      return false;

   for (U32 mip = fromLevel; mip < mipLevels; mip++)
   {
      // Level mip-1 becomes the source.
      imageBarrier(cmd, image, aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, mip - 1, 1);

      VkImageBlit blit = {};
      blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      blit.srcSubresource.mipLevel = mip - 1;
      blit.srcSubresource.layerCount = layers;
      blit.srcOffsets[1] = { (S32)getLevelWidth(mip - 1), (S32)getLevelHeight(mip - 1), (S32)getLevelDepth(mip - 1) };
      blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      blit.dstSubresource.mipLevel = mip;
      blit.dstSubresource.layerCount = layers;
      blit.dstOffsets[1] = { (S32)getLevelWidth(mip), (S32)getLevelHeight(mip), (S32)getLevelDepth(mip) };
      vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     1, &blit, VK_FILTER_LINEAR);
   }

   // Back to one layout for the whole image.
   imageBarrier(cmd, image, aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, fromLevel - 1, mipLevels - fromLevel);
   imageBarrier(cmd, image, aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, mipLevels - 1, 1);
   return true;
}

void GFXVulkanImage::clear(VkCommandBuffer cmd)
{
   VkImageSubresourceRange range = {};
   range.aspectMask = aspect;
   range.levelCount = VK_REMAINING_MIP_LEVELS;
   range.layerCount = VK_REMAINING_ARRAY_LAYERS;

   if (aspect & VK_IMAGE_ASPECT_DEPTH_BIT)
   {
      VkClearDepthStencilValue value = { 1.0f, 0 };
      vkCmdClearDepthStencilImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
   }
   else
   {
      VkClearColorValue value = {};
      vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
   }
}

VkImageView GFXVulkanImage::getAttachmentView(U32 mip, U32 layer)
{
   const U32 key = (layer << 8) | mip;
   for (U32 i = 0; i < mAttachmentViews.size(); i++)
      if (mAttachmentViews[i].key == key)
         return mAttachmentViews[i].view;

   VkImageViewCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
   info.image = image;
   info.viewType = VK_IMAGE_VIEW_TYPE_2D; // of a volume: one slice (2D_ARRAY_COMPATIBLE)
   info.format = format;
   info.subresourceRange.aspectMask = aspect;
   info.subresourceRange.baseMipLevel = mip;
   info.subresourceRange.levelCount = 1;
   info.subresourceRange.baseArrayLayer = layer;
   info.subresourceRange.layerCount = 1;

   AttachmentView entry;
   entry.key = key;
   entry.view = VK_NULL_HANDLE;
   if (!VK_CHECK(vkCreateImageView(VKDEVICE->getDevice(), &info, NULL, &entry.view)))
      return VK_NULL_HANDLE;
   mAttachmentViews.push_back(entry);
   return entry.view;
}

void GFXVulkanImage::beginStorage(VkCommandBuffer cmd, U32 mip)
{
   // Earlier reads of this mip (and writes, from rendering or copies) finish
   // before compute writes it.
   imageBarrier(cmd, image, aspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, mip, 1);
   lastUsedFrame = VKDEVICE->getFrameNumber();
}

void GFXVulkanImage::endStorage(VkCommandBuffer cmd, U32 mip)
{
   imageBarrier(cmd, image, aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, mip, 1);
}

static void attachmentBarrier(VkCommandBuffer cmd, GFXVulkanImage& img, U32 mip, U32 layer, bool toAttachment)
{
   const bool depth = img.isDepth();
   const VkImageLayout attachLayout = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                            : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   const VkPipelineStageFlags2 attachStages = depth ? (VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                                       VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT)
                                                    : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
   const VkAccessFlags2 attachAccess = depth ? (VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)
                                             : (VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                                                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

   VkImageMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
   if (toAttachment)
   {
      // Earlier reads by shaders and earlier writes of any kind.
      barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      barrier.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
      barrier.dstStageMask = attachStages;
      barrier.dstAccessMask = attachAccess;
      barrier.oldLayout = img.layout;
      barrier.newLayout = attachLayout;
   }
   else
   {
      barrier.srcStageMask = attachStages;
      barrier.srcAccessMask = attachAccess;
      barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
      barrier.oldLayout = attachLayout;
      barrier.newLayout = img.layout;
   }
   barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.image = img.image;
   barrier.subresourceRange.aspectMask = img.aspect;
   barrier.subresourceRange.baseMipLevel = mip;
   barrier.subresourceRange.levelCount = 1;
   // A volume texture has one layer; its slices change layout together.
   // (VK_REMAINING_ARRAY_LAYERS: with maintenance9 a count of 1 would mean one slice.)
   barrier.subresourceRange.baseArrayLayer = img.is3D() ? 0 : layer;
   barrier.subresourceRange.layerCount = img.is3D() ? VK_REMAINING_ARRAY_LAYERS : 1;

   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.imageMemoryBarrierCount = 1;
   dep.pImageMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(cmd, &dep);
}

void GFXVulkanImage::beginAttachment(VkCommandBuffer cmd, U32 mip, U32 layer)
{
   attachmentBarrier(cmd, *this, mip, layer, true);
   attached = true;
   // Later copies into the image must follow this frame's rendering.
   lastUsedFrame = VKDEVICE->getFrameNumber();
}

void GFXVulkanImage::endAttachment(VkCommandBuffer cmd, U32 mip, U32 layer)
{
   attachmentBarrier(cmd, *this, mip, layer, false);
   attached = false;
}

void GFXVulkanImage::copyFrom(VkCommandBuffer cmd, GFXVulkanImage& src, U32 srcLayer, U32 dstLayer, U32 layerCount, U32 mips)
{
   mips = getMin(mips, getMin(mipLevels, src.mipLevels));
   if (!src.isValid() || mips == 0)
      return;

   imageBarrier(cmd, src.image, src.aspect, src.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

   Vector<VkImageCopy> regions;
   for (U32 mip = 0; mip < mips; mip++)
   {
      VkImageCopy region = {};
      region.srcSubresource.aspectMask = src.aspect;
      region.srcSubresource.mipLevel = mip;
      region.srcSubresource.baseArrayLayer = srcLayer;
      region.srcSubresource.layerCount = layerCount;
      region.dstSubresource = region.srcSubresource;
      region.dstSubresource.aspectMask = aspect;
      region.dstSubresource.baseArrayLayer = dstLayer;
      region.extent = { getMin(getLevelWidth(mip), src.getLevelWidth(mip)),
                        getMin(getLevelHeight(mip), src.getLevelHeight(mip)),
                        getMin(getLevelDepth(mip), src.getLevelDepth(mip)) };
      regions.push_back(region);
   }
   vkCmdCopyImage(cmd, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  regions.size(), regions.address());

   imageBarrier(cmd, src.image, src.aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, src.layout,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

bool GFXVulkanImage::readback(U32 mips, U32 layerCount, Vector<U8>& out, Vector<U32>& offsets)
{
   const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(gfxFormat);
   if (!isValid() || info.blockBytes || info.isDepth || !info.texelBytes)
      return false;
   mips = getMin(mips, mipLevels);
   layerCount = getMin(layerCount, layers);

   offsets.clear();
   U32 total = 0;
   for (U32 mip = 0; mip < mips; mip++)
      for (U32 layer = 0; layer < layerCount; layer++)
      {
         offsets.push_back(total);
         total += getLevelWidth(mip) * getLevelHeight(mip) * getLevelDepth(mip) * info.texelBytes;
         total = (total + 15) & ~15U;
      }

   GFXVulkanDevice* device = VKDEVICE;
   VkBufferCreateInfo bufInfo = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
   bufInfo.size = getMax(total, 16U);
   bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
   allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   VkBuffer buffer = VK_NULL_HANDLE;
   VmaAllocation allocation = VK_NULL_HANDLE;
   VmaAllocationInfo mapped = {};
   if (!VK_CHECK(vmaCreateBuffer(device->getAllocator(), &bufInfo, &allocInfo, &buffer, &allocation, &mapped)))
      return false;

   // In the frame's own command buffer, after whatever drew into the image.
   VkCommandBuffer cmd = device->getInlineTransferCommandBuffer();
   imageBarrier(cmd, image, aspect, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
   Vector<VkBufferImageCopy> regions;
   for (U32 mip = 0; mip < mips; mip++)
      for (U32 layer = 0; layer < layerCount; layer++)
      {
         VkBufferImageCopy region = {};
         region.bufferOffset = offsets[mip * layerCount + layer];
         region.imageSubresource.aspectMask = aspect;
         region.imageSubresource.mipLevel = mip;
         region.imageSubresource.baseArrayLayer = layer;
         region.imageSubresource.layerCount = 1;
         region.imageExtent = { getLevelWidth(mip), getLevelHeight(mip), getLevelDepth(mip) };
         regions.push_back(region);
      }
   vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, regions.size(), regions.address());
   imageBarrier(cmd, image, aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

   device->flushAndWait();

   vmaInvalidateAllocation(device->getAllocator(), allocation, 0, VK_WHOLE_SIZE);
   out.setSize(total);
   dMemcpy(out.address(), mapped.pMappedData, total);
   vmaDestroyBuffer(device->getAllocator(), buffer, allocation);
   return true;
}

//-----------------------------------------------------------------------------
// Texture object
//-----------------------------------------------------------------------------

GFXVulkanTextureObject::GFXVulkanTextureObject(GFXDevice* device, GFXTextureProfile* profile)
   : GFXTextureObject(device, profile),
     mLockBuffer(NULL)
{
   mLockRect.pitch = 0;
   mLockRect.bits = NULL;
}

GFXVulkanTextureObject::~GFXVulkanTextureObject()
{
   delete[] mLockBuffer;
   mImage.release();
   mMsaaImage.release();
   kill();
}

GFXLockedRect* GFXVulkanTextureObject::lock(U32 mipLevel, RectI* inRect, U32 faceIndex)
{
   const U32 levelW = getMax(1, mTextureSize.x >> mipLevel);
   const U32 levelH = getMax(1, mTextureSize.y >> mipLevel);
   if (inRect)
      mLockArea = *inRect;
   else
      mLockArea.set(0, 0, levelW, levelH);

   // The caller writes in the texture's own format (3 bytes for RGB).
   const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(mFormat);
   const U32 pitch = info.blockBytes ? GFXVulkanGetRowPitch(mFormat, mLockArea.extent.x)
                                     : mLockArea.extent.x * (info.expandRGB ? 3 : getMax(info.texelBytes, 1U));
   const U32 rows = GFXVulkanGetRowCount(mFormat, mLockArea.extent.y);

   delete[] mLockBuffer;
   mLockBuffer = new U8[pitch * rows];
   mLockRect.pitch = pitch;
   mLockRect.bits = mLockBuffer;
   return &mLockRect;
}

void GFXVulkanTextureObject::unlock(U32 mipLevel, U32 faceIndex)
{
   if (mLockBuffer && mImage.isValid())
   {
      VkCommandBuffer cmd = mImage.beginTransfer();
      mImage.uploadLevel(cmd, mipLevel, faceIndex, mLockBuffer, mLockRect.pitch,
                         mLockArea.point.x, mLockArea.point.y, mLockArea.extent.x, mLockArea.extent.y);
      mImage.endTransfer(cmd);
   }
   delete[] mLockBuffer;
   mLockBuffer = NULL;
   mLockRect.bits = NULL;
}

void GFXVulkanTextureObject::updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face)
{
   GFXVulkanTextureObject* src = static_cast<GFXVulkanTextureObject*>(texHandle.getPointer());
   if (!src || !mImage.isValid())
      return;
   // Slices as the D3D11 device picks them: the face indexes cubemaps, the
   // slot indexes arrays; a plain 2D source is always slice 0.
   auto isCube = [](const GFXVulkanImage& img) {
      return img.viewType == VK_IMAGE_VIEW_TYPE_CUBE || img.viewType == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
   };
   const bool srcIsCube = isCube(src->mImage);
   const bool dstIsCube = isCube(mImage);
   const U32 srcArraySize = srcIsCube ? src->mImage.layers / 6 : src->mImage.layers;
   const U32 dstArraySize = dstIsCube ? mImage.layers / 6 : mImage.layers;
   const U32 faceCount = srcIsCube ? 6 : 1;
   const U32 startFace = face >= 0 ? U32(face) : 0;
   const U32 endFace = face >= 0 ? U32(face) + 1 : faceCount;

   VkCommandBuffer cmd = mImage.beginTransfer();
   for (U32 f = startFace; f < endFace; f++)
   {
      const U32 srcSlice = srcIsCube ? (srcArraySize > 1 ? f + slot * 6 : f) : (srcArraySize > 1 ? f + slot : 0);
      const U32 dstSlice = dstIsCube ? (dstArraySize > 1 ? f + slot * 6 : f) : (dstArraySize > 1 ? f + slot : 0);
      if (srcSlice < src->mImage.layers && dstSlice < mImage.layers)
         mImage.copyFrom(cmd, src->mImage, srcSlice, dstSlice, 1, mImage.mipLevels);
   }
   mImage.endTransfer(cmd);
}

bool GFXVulkanTextureObject::copyToBmp(GBitmap* bmp)
{
   if (!bmp || !mImage.isValid())
      return false;
   PROFILE_SCOPE(GFXVulkanTextureObject_copyToBmp);

   // The formats GL and D3D11 read back.
   const bool fp16 = mFormat == GFXFormatR16G16B16A16F;
   if (!fp16 && mFormat != GFXFormatR8G8B8A8 && mFormat != GFXFormatR8G8B8A8_LINEAR_FORCE &&
       mFormat != GFXFormatR8G8B8A8_SRGB && mFormat != GFXFormatR8G8B8 && mFormat != GFXFormatB8G8R8A8)
   {
      Con::errorf("GFXVulkanTextureObject::copyToBmp - unsupported source format %d", (S32)mFormat);
      return false;
   }
   if (bmp->getWidth() != getWidth() || bmp->getHeight() != getHeight())
   {
      Con::errorf("GFXVulkanTextureObject::copyToBmp - size mismatch");
      return false;
   }

   const U32 faces = (mImage.viewType == VK_IMAGE_VIEW_TYPE_CUBE && bmp->getNumFaces() == 6) ? 6 : 1;
   const U32 mips = getMin(mImage.mipLevels, bmp->getNumMipLevels());
   Vector<U8> data;
   Vector<U32> offsets;
   if (!mImage.readback(mips, faces, data, offsets))
      return false;

   const U32 srcBpp = GFXVulkanGetFormat(mFormat).texelBytes;
   const U32 dstBpp = GFXFormat_getByteSize(bmp->getFormat());
   const bool bgra = mImage.format == VK_FORMAT_B8G8R8A8_UNORM || mImage.format == VK_FORMAT_B8G8R8A8_SRGB;
   bmp->setHasTransparency(mHasTransparency);

   for (U32 mip = 0; mip < mips; mip++)
      for (U32 face = 0; face < faces; face++)
      {
         const U8* src = data.address() + offsets[mip * faces + face];
         U8* dst = bmp->getWritableBits(mip, face);
         if (!dst)
            continue;
         const U32 pixels = bmp->getWidth(mip) * bmp->getHeight(mip);
         if (fp16 || srcBpp == dstBpp && !bgra)
         {
            dMemcpy(dst, src, pixels * getMin(srcBpp, dstBpp));
            continue;
         }
         for (U32 i = 0; i < pixels; i++, src += srcBpp, dst += dstBpp)
         {
            dst[0] = src[bgra ? 2 : 0];
            dst[1] = src[1];
            dst[2] = src[bgra ? 0 : 2];
            if (dstBpp >= 4)
               dst[3] = src[3];
         }
      }
   return true;
}

void GFXVulkanTextureObject::copyTo(GFXTextureObject* dstTex)
{
   GFXVulkanTextureObject* dst = static_cast<GFXVulkanTextureObject*>(dstTex);
   if (!dst || !dst->mImage.isValid() || !mImage.isValid())
      return;
   VkCommandBuffer cmd = dst->mImage.beginTransfer();
   dst->mImage.copyFrom(cmd, mImage, 0, 0, getMin(mImage.layers, dst->mImage.layers), dst->mImage.mipLevels);
   dst->mImage.endTransfer(cmd);
}

void GFXVulkanTextureObject::generateMipMaps()
{
   if (!mImage.isValid() || mImage.mipLevels < 2)
      return;
   VkCommandBuffer cmd = mImage.beginTransfer();
   mImage.generateMips(cmd, 1);
   mImage.endTransfer(cmd);
}

//-----------------------------------------------------------------------------
// Texture manager
//-----------------------------------------------------------------------------

GFXVulkanTextureManager::~GFXVulkanTextureManager()
{
   // As the D3D11 manager does: destroy the table now, so texture objects
   // still alive don't call back into a half-destroyed manager.
   SAFE_DELETE_ARRAY(mHashTable);
}

void GFXVulkanTextureManager::_createImage(GFXVulkanTextureObject* tex, U32 height, U32 width, U32 depth,
                                           GFXFormat format, U32 numMipLevels, U32 arraySize)
{
   GFXTextureProfile* profile = tex->mProfile;

   VkImageUsageFlags extraUsage = 0;
   if (profile->isRenderTarget())
   {
      const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(format);
      VkFormatProperties props;
      vkGetPhysicalDeviceFormatProperties(VKDEVICE->getPhysicalDevice(), info.format, &props);
      if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT))
         format = GFXFormatR8G8B8A8; // as D3D11 does
      extraUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
   }
   if (profile->isZTarget())
      extraUsage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
   if (profile->isUnorderedAccess())
   {
      const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(format);
      VkFormatProperties3 props3 = { VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3 };
      VkFormatProperties2 props = { VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2 };
      props.pNext = &props3;
      vkGetPhysicalDeviceFormatProperties2(VKDEVICE->getPhysicalDevice(), info.format, &props);
      if (props.formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)
      {
         extraUsage |= VK_IMAGE_USAGE_STORAGE_BIT;
         // Shaders access storage images without a declared format, which
         // each format must also support.
         const VkFormatFeatureFlags2 withoutFormat = VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT |
                                                     VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT;
         if ((props3.optimalTilingFeatures & withoutFormat) != withoutFormat)
            Con::warnf("GFXVulkanTextureManager - format %d can't be read or written as a storage image without a format ('%s'); compute effects using it may not work",
                       (S32)format, profile->getName().c_str());
      }
      else
         Con::warnf("GFXVulkanTextureManager - format %d can't be a storage image ('%s')", (S32)format,
                    profile->getName().c_str());
   }

   VkImageViewType viewType;
   U32 layers = getMax(arraySize, 1U);
   if (depth > 0)
      viewType = VK_IMAGE_VIEW_TYPE_3D;
   else if (tex->isCubeMap())
   {
      viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
      layers *= 6;
   }
   else
      viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;

   // 0 mips means the full chain.
   if (numMipLevels == 0)
   {
      numMipLevels = 1;
      for (U32 size = getMax(width, height); size > 1; size >>= 1)
         numMipLevels++;
   }

   tex->mImage.create(format, viewType, width, height, depth, numMipLevels, layers, extraUsage);

   // An antialias level on a 2D render target: render into a multisampled
   // image of the nearest supported count, resolved into this one.
   if (tex->mAntialiasLevel > 1 && viewType == VK_IMAGE_VIEW_TYPE_2D &&
       (extraUsage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)))
   {
      const VkPhysicalDeviceLimits& limits = VKDEVICE->getDeviceProperties().limits;
      const VkSampleCountFlags supported = (extraUsage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
                                              ? limits.framebufferDepthSampleCounts
                                              : limits.framebufferColorSampleCounts;
      U32 count = 1;
      while ((count << 1) <= (U32)tex->mAntialiasLevel && (count << 1) <= 64 && (supported & (count << 1)))
         count <<= 1;
      if (count > 1)
         tex->mMsaaImage.create(format, VK_IMAGE_VIEW_TYPE_2D, width, height, 1, 1, 1,
                                extraUsage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT),
                                (VkSampleCountFlagBits)count);
   }

   tex->mTextureSize.set(width, height, depth);
   tex->mMipLevels = numMipLevels;
   tex->mFormat = format;
   tex->mArraySize = getMax(arraySize, 1U);
}

GFXTextureObject* GFXVulkanTextureManager::_createTextureObject(U32 height, U32 width, U32 depth,
                                                                GFXFormat format, GFXTextureProfile* profile,
                                                                U32 numMipLevels, bool forceMips,
                                                                S32 antialiasLevel, U32 arraySize,
                                                                GFXTextureObject* inTex)
{
   GFXVulkanTextureObject* tex;
   if (inTex)
   {
      AssertFatal(dynamic_cast<GFXVulkanTextureObject*>(inTex), "GFXVulkanTextureManager - bad inTex type");
      tex = static_cast<GFXVulkanTextureObject*>(inTex);
      tex->release();
   }
   else
   {
      tex = new GFXVulkanTextureObject(GFX, profile);
      tex->registerResourceWithDevice(GFX);
   }

   tex->mProfile = profile;
   tex->mAntialiasLevel = antialiasLevel;
   tex->mMsaaImage.release();
   _createImage(tex, height, width, depth, format, numMipLevels, arraySize);
   return tex;
}

bool GFXVulkanTextureManager::_loadTexture(GFXTextureObject* aTexture, GBitmap* bmp)
{
   PROFILE_SCOPE(GFXVulkanTextureManager_loadTextureBitmap);
   VKDEVICE->flushUploadsIfNeeded();
   GFXVulkanTextureObject* texture = static_cast<GFXVulkanTextureObject*>(aTexture);
   GFXVulkanImage& image = texture->mImage;
   if (!image.isValid())
      return false;

   const bool isCube = texture->isCubeMap() && bmp->getNumFaces() > 1;
   const U32 numFaces = isCube ? 6 : 1;
   const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(image.gfxFormat);

   // An uncompressed bitmap's levels below the top aren't read: the top is
   // uploaded and the rest built on the GPU, as GL (glGenerateMipmap) and
   // D3D11 (GenerateMips) do. A bitmap may carry a mip chain it never filled
   // (GBitmap allocates levels as 0xFF; loadUncompressedTexture leaves them
   // so), and uploading those drew the detail layers that GFXTextureArray
   // converts white past the first mip.
   U32 levels = getMin(bmp->getNumMipLevels(), image.mipLevels);
   if (levels > 1 && !info.blockBytes && GFXVulkanImage::canBlit(image.format))
      levels = 1;

   VkCommandBuffer cmd = image.beginTransfer();
   for (U32 face = 0; face < numFaces; face++)
   {
      for (U32 mip = 0; mip < levels; mip++)
      {
         const U32 w = bmp->getWidth(mip);
         const U32 h = bmp->getHeight(mip);
         const U32 srcPitch = info.blockBytes ? 0 : w * bmp->getBytesPerPixel();
         image.uploadLevel(cmd, mip, face, bmp->getBits(mip, face), srcPitch, 0, 0, w, h);
      }
   }

   // Fill in mips the bitmap didn't have.
   if (levels < image.mipLevels && !info.blockBytes)
      image.generateMips(cmd, levels);

   image.endTransfer(cmd);
   return true;
}

// Uncompressed 32-bit DDS data in these formats is stored B,G,R,A in memory
// (A8R8G8B8 loads as GFXFormatR8G8B8A8, which is BGRA on D3D), while the
// Vulkan image is R8G8B8A8: swap red and blue as GL does (Swizzles::bgra in
// gfxGLTextureManager). Bitmaps are already RGBA and don't come through here.
static bool ddsNeedsRedBlueSwap(GFXFormat fmt)
{
   return fmt == GFXFormatR8G8B8A8 || fmt == GFXFormatR8G8B8X8 || fmt == GFXFormatR8G8B8A8_SRGB ||
          fmt == GFXFormatR8G8B8A8_LINEAR_FORCE || fmt == GFXFormatB8G8R8A8;
}

static const U8* ddsLevelData(DDSFile* dds, U32 face, U32 mip, Vector<U8>& swapped)
{
   const U8* data = dds->mSurfaces[face]->mMips[mip];
   if (!ddsNeedsRedBlueSwap(dds->getFormat()) || dds->mBytesPerPixel != 4)
      return data;
   const U32 bytes = dds->getSurfaceSize(mip);
   swapped.setSize(bytes);
   for (U32 i = 0; i + 3 < bytes; i += 4)
   {
      swapped[i] = data[i + 2];
      swapped[i + 1] = data[i + 1];
      swapped[i + 2] = data[i];
      swapped[i + 3] = data[i + 3];
   }
   return swapped.address();
}

bool GFXVulkanTextureManager::_loadTexture(GFXTextureObject* aTexture, DDSFile* dds)
{
   PROFILE_SCOPE(GFXVulkanTextureManager_loadTextureDDS);
   VKDEVICE->flushUploadsIfNeeded();
   GFXVulkanTextureObject* texture = static_cast<GFXVulkanTextureObject*>(aTexture);
   GFXVulkanImage& image = texture->mImage;
   if (!image.isValid())
      return false;

   const bool isCube = texture->isCubeMap() && dds->isCubemap();
   const U32 numFaces = isCube ? 6 : 1;
   const U32 levels = getMin(dds->getMipLevels() ? dds->getMipLevels() : 1, image.mipLevels);

   Vector<U8> swapped;
   VkCommandBuffer cmd = image.beginTransfer();
   for (U32 face = 0; face < numFaces && face < (U32)dds->mSurfaces.size(); face++)
   {
      for (U32 mip = 0; mip < levels && mip < (U32)dds->mSurfaces[face]->mMips.size(); mip++)
      {
         image.uploadLevel(cmd, mip, face, ddsLevelData(dds, face, mip, swapped), 0, 0, 0,
                           image.getLevelWidth(mip), image.getLevelHeight(mip));
      }
   }
   if (levels < image.mipLevels && !GFXVulkanGetFormat(image.gfxFormat).blockBytes)
      image.generateMips(cmd, levels);
   image.endTransfer(cmd);
   return true;
}

bool GFXVulkanTextureManager::_loadTexture(GFXTextureObject* aTexture, void* raw)
{
   PROFILE_SCOPE(GFXVulkanTextureManager_loadTextureRaw);
   VKDEVICE->flushUploadsIfNeeded();
   GFXVulkanTextureObject* texture = static_cast<GFXVulkanTextureObject*>(aTexture);
   GFXVulkanImage& image = texture->mImage;

   // Only volume textures come through here, as on D3D11.
   if (!image.isValid() || texture->getDepth() < 1)
      return false;

   VkCommandBuffer cmd = image.beginTransfer();
   image.uploadLevel(cmd, 0, 0, (const U8*)raw, 0, 0, 0, image.width, image.height, image.depth);
   image.endTransfer(cmd);
   return true;
}

bool GFXVulkanTextureManager::_refreshTexture(GFXTextureObject* texture)
{
   GFXVulkanTextureObject* realTex = static_cast<GFXVulkanTextureObject*>(texture);

   if (texture->mProfile->doStoreBitmap())
   {
      if (texture->mBitmap)
         _loadTexture(texture, texture->mBitmap);
      if (texture->mDDS)
         _loadTexture(texture, texture->mDDS);
   }
   if (texture->mProfile->isRenderTarget() || texture->mProfile->isDynamic() || texture->mProfile->isZTarget())
   {
      realTex->release();
      _createImage(realTex, texture->getHeight(), texture->getWidth(), texture->getDepth(), texture->mFormat,
                   texture->mMipLevels, texture->mArraySize);
   }
   return true;
}

bool GFXVulkanTextureManager::_freeTexture(GFXTextureObject* texture, bool zombify)
{
   // Vulkan keeps device memory across a device reset, so there is nothing
   // to give up when zombifying.
   if (zombify)
      return true;
   static_cast<GFXVulkanTextureObject*>(texture)->release();
   return true;
}

//-----------------------------------------------------------------------------
// Cubemap
//-----------------------------------------------------------------------------

static U32 fullMipChain(U32 size)
{
   U32 levels = 1;
   for (; size > 1; size >>= 1)
      levels++;
   return levels;
}

GFXVulkanCubemap::GFXVulkanCubemap()
{
   mMipMapLevels = 0;
}

GFXVulkanCubemap::~GFXVulkanCubemap()
{
   mImage.release();
}

void GFXVulkanCubemap::_create(U32 size, GFXFormat format, U32 mipLevels, bool renderTarget)
{
   mMipMapLevels = mipLevels ? mipLevels : fullMipChain(size);
   mImage.create(format, VK_IMAGE_VIEW_TYPE_CUBE, size, size, 1, mMipMapLevels, 6,
                 renderTarget ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0);
   mInitialized = mImage.isValid();
}

void GFXVulkanCubemap::initStatic(GFXTexHandle* faces)
{
   AssertFatal(faces && faces[0], "GFXVulkanCubemap::initStatic - no faces");
   GFXVulkanTextureObject* first = static_cast<GFXVulkanTextureObject*>(faces[0].getPointer());
   _create(first->getWidth(), first->getFormat(), first->getMipLevels(), false);
   if (!mImage.isValid())
      return;

   VkCommandBuffer cmd = mImage.beginTransfer();
   for (U32 face = 0; face < 6; face++)
   {
      GFXVulkanTextureObject* tex = static_cast<GFXVulkanTextureObject*>(faces[face].getPointer());
      if (tex)
         mImage.copyFrom(cmd, tex->getImage(), 0, face, 1, mMipMapLevels);
   }
   mImage.endTransfer(cmd);
}

void GFXVulkanCubemap::initStatic(DDSFile* dds)
{
   AssertFatal(dds && dds->isCubemap(), "GFXVulkanCubemap::initStatic - not a cubemap DDS");
   _create(dds->getWidth(), dds->getFormat(), getMax(dds->getMipLevels(), 1U), false);
   if (!mImage.isValid())
      return;

   Vector<U8> swapped;
   VkCommandBuffer cmd = mImage.beginTransfer();
   for (U32 i = 0; i < 6 && i < (U32)dds->mSurfaces.size(); i++)
   {
      const U32 face = zUpFaceIndex(i);
      for (U32 mip = 0; mip < mMipMapLevels && mip < (U32)dds->mSurfaces[i]->mMips.size(); mip++)
         mImage.uploadLevel(cmd, mip, face, ddsLevelData(dds, i, mip, swapped), 0);
   }
   mImage.endTransfer(cmd);
}

void GFXVulkanCubemap::initDynamic(U32 texSize, GFXFormat faceFormat, U32 mipLevels)
{
   _create(texSize, faceFormat, mipLevels, true);
}

void GFXVulkanCubemap::generateMipMaps()
{
   if (!mImage.isValid() || mImage.mipLevels < 2)
      return;
   VkCommandBuffer cmd = mImage.beginTransfer();
   mImage.generateMips(cmd, 1);
   mImage.endTransfer(cmd);
}

void GFXVulkanCubemap::setToTexUnit(U32 tuNum)
{
   VKDEVICE->setTextureUnit(tuNum, &mImage);
}

//-----------------------------------------------------------------------------
// Cubemap array
//-----------------------------------------------------------------------------

GFXVulkanCubemapArray::~GFXVulkanCubemapArray()
{
   mImage.release();
}

void GFXVulkanCubemapArray::_create(U32 cubemapCount, U32 size, GFXFormat format)
{
   mNumCubemaps = cubemapCount;
   mSize = size;
   mFormat = format;
   if (mMipMapLevels == 0)
      mMipMapLevels = fullMipChain(size);
   mImage.create(format, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, size, size, 1, mMipMapLevels, 6 * getMax(cubemapCount, 1U));
}

void GFXVulkanCubemapArray::init(GFXCubemapHandle* cubemaps, const U32 cubemapCount)
{
   AssertFatal(cubemaps && cubemaps[0], "GFXVulkanCubemapArray::init - no cubemaps");
   setCubeTexSize(cubemaps);
   _create(cubemapCount, cubemaps[0]->getSize(), cubemaps[0]->getFormat());
   if (!mImage.isValid())
      return;

   VkCommandBuffer cmd = mImage.beginTransfer();
   for (U32 i = 0; i < cubemapCount; i++)
   {
      GFXVulkanCubemap* cube = static_cast<GFXVulkanCubemap*>(cubemaps[i].getPointer());
      if (cube)
         mImage.copyFrom(cmd, cube->getImage(), 0, i * 6, 6, mMipMapLevels);
   }
   mImage.endTransfer(cmd);
}

void GFXVulkanCubemapArray::init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format)
{
   setCubeTexSize(cubemapFaceSize);
   _create(cubemapCount, cubemapFaceSize, format);
}

void GFXVulkanCubemapArray::updateTexture(const GFXCubemapHandle& cubemap, const U32 slot)
{
   GFXVulkanCubemap* cube = static_cast<GFXVulkanCubemap*>(cubemap.getPointer());
   if (!cube || slot >= mNumCubemaps)
      return;
   if (mSize != cube->getSize() || mFormat != cube->getFormat() || mMipMapLevels != cube->getMipMapLevels())
   {
      mMipMapLevels = cube->getMipMapLevels();
      _create(mNumCubemaps, cube->getSize(), cube->getFormat());
   }
   if (!mImage.isValid())
      return;

   VkCommandBuffer cmd = mImage.beginTransfer();
   mImage.copyFrom(cmd, cube->getImage(), 0, slot * 6, 6, mMipMapLevels);
   mImage.endTransfer(cmd);
}

void GFXVulkanCubemapArray::copyTo(GFXCubemapArray* pDstCubemap)
{
   GFXVulkanCubemapArray* dst = static_cast<GFXVulkanCubemapArray*>(pDstCubemap);
   if (!dst || !mImage.isValid())
      return;
   if (dst->getSize() != mSize || dst->getFormat() != mFormat || dst->getMipMapLevels() != mMipMapLevels)
      dst->init(mNumCubemaps, mSize, mFormat);

   VkCommandBuffer cmd = dst->mImage.beginTransfer();
   dst->mImage.copyFrom(cmd, mImage, 0, 0, getMin(mImage.layers, dst->mImage.layers), mMipMapLevels);
   dst->mImage.endTransfer(cmd);
}

void GFXVulkanCubemapArray::setToTexUnit(U32 tuNum)
{
   VKDEVICE->setTextureUnit(tuNum, &mImage);
}

//-----------------------------------------------------------------------------
// Texture array
//-----------------------------------------------------------------------------

GFXVulkanTextureArray::~GFXVulkanTextureArray()
{
   mImage.release();
}

void GFXVulkanTextureArray::init()
{
   mImage.create(mFormat, VK_IMAGE_VIEW_TYPE_2D_ARRAY, mWidth, mHeight, 1, mMipLevels, mArraySize);
   if (!mImage.isValid())
      return;

   // A slot no texture is set into holds undefined memory on Vulkan, where
   // GL and D3D11 drivers give zeros. Terrains leave slots empty (a layer
   // without a normal map): start every layer at zero, as the others do.
   const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(mImage.gfxFormat);
   const U32 bytes = info.blockBytes ? ((mWidth + 3) / 4) * ((mHeight + 3) / 4) * info.blockBytes
                                     : mWidth * mHeight * getMax(info.texelBytes, 4U);
   Vector<U8> zeros;
   zeros.setSize(bytes);
   dMemset(zeros.address(), 0, bytes);
   VkCommandBuffer cmd = mImage.beginTransfer();
   for (U32 layer = 0; layer < mImage.layers; layer++)
      for (U32 mip = 0; mip < mImage.mipLevels; mip++)
         mImage.uploadLevel(cmd, mip, layer, zeros.address(), 0, 0, 0, mImage.getLevelWidth(mip), mImage.getLevelHeight(mip));
   mImage.endTransfer(cmd);
}

void GFXVulkanTextureArray::Release()
{
   mImage.release();
   GFXTextureArray::Release();
}

void GFXVulkanTextureArray::_setTexture(const GFXTexHandle& texture, U32 slot)
{
   GFXVulkanTextureObject* tex = static_cast<GFXVulkanTextureObject*>(texture.getPointer());
   if (!tex || !mImage.isValid() || slot >= mImage.layers)
      return;

   VkCommandBuffer cmd = mImage.beginTransfer();
   mImage.copyFrom(cmd, tex->getImage(), 0, slot, 1, mMipLevels);
   mImage.endTransfer(cmd);
}

void GFXVulkanTextureArray::setToTexUnit(U32 tuNum)
{
   VKDEVICE->setTextureUnit(tuNum, &mImage);
}
