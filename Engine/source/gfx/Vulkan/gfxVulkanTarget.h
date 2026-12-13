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


#ifndef _GFXVULKANTARGET_H_
#define _GFXVULKANTARGET_H_

#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/Vulkan/gfxVulkanTexture.h"
#include "gfx/gfxTarget.h"

//-----------------------------------------------------------------------------
// Window target: a VkSurfaceKHR, its swapchain and a depth buffer.
//-----------------------------------------------------------------------------

class GFXVulkanWindowTarget : public GFXWindowTarget
{
   friend class GFXVulkanDevice;
public:
   GFXVulkanWindowTarget(GFXVulkanDevice* device, PlatformWindow* window, VkSurfaceKHR surface);
   ~GFXVulkanWindowTarget();

   const Point2I getSize() override;
   GFXFormat getFormat() override { return GFXFormatR8G8B8A8_SRGB; }
   bool present() override;
   void resetMode() override;
   void activate() override;
   void resolveTo(GFXTextureObject* tex) override;
   void zombify() override {}
   void resurrect() override {}

   /// Makes sure a swapchain image is acquired for this frame. Returns false
   /// when there is nothing to render to (minimized, or the swapchain could
   /// not be created).
   bool acquireImage();

   /// The acquire semaphore the next submit must wait on, once.
   VkSemaphore takePendingAcquire() { VkSemaphore s = mPendingAcquire; mPendingAcquire = VK_NULL_HANDLE; return s; }

   /// The current swapchain image and the depth buffer, for a rendering
   /// scope. The colour attachment has no GFXVulkanImage.
   void getAttachments(GFXVulkanAttachment* colors, U32& colorCount, GFXVulkanAttachment& depth);

   /// Moves the current swapchain image to COLOR_ATTACHMENT_OPTIMAL.
   void transitionForRendering(VkCommandBuffer cmd);

   /// The depth buffer GFXTextureTarget::sDefaultDepthStencil stands for.
   GFXVulkanImage* getDepthImage() { return mDepth.isValid() ? &mDepth : NULL; }

   /// The image copied out at the last present while a screenshot was
   /// pending or a capture was requested, as a bitmap (NULL if there is none).
   class GBitmap* captureBackBuffer();
   /// Copy the back buffer out at the next present. A presented image
   /// belongs to the display, so unlike D3D11 and GL a capture can't be
   /// taken on demand; it is ready one frame later.
   void requestCapture() { mCaptureRequested = true; }

private:
   bool _createSwapchain();
   void _destroySwapchain();
   void _destroyAll();
   bool _createDepth();
   void _destroyDepth();
   void _recordCapture(VkCommandBuffer cmd);
   void _destroyCapture();

   GFXVulkanDevice* mDevice;
   VkSurfaceKHR mSurface;
   VkSwapchainKHR mSwapchain;
   VkFormat mFormat;
   VkExtent2D mExtent;
   Vector<VkImage> mImages;
   Vector<VkImageView> mImageViews;
   Vector<VkImageLayout> mImageLayouts;

   GFXVulkanImage mDepth;

   /// One per swapchain image: signalled by the frame's submit, waited on by
   /// present. Indexing by image (not frame slot) means a semaphore is only
   /// reused once the presentation engine has handed that image back.
   Vector<VkSemaphore> mRenderFinished;

   /// Acquired image for the current frame, or -1.
   S32 mImageIndex;

   /// Signalled by image acquires, used round-robin.
   Vector<VkSemaphore> mAcquireSemaphores;
   U32 mAcquireNext;
   /// Acquire semaphore no submit has waited on yet.
   VkSemaphore mPendingAcquire;
   /// While the compositor gives no image back (a window it isn't showing): frames skipped so far, and the
   /// frame whose acquire last timed out, which isn't tried again
   U32 mStalledFrames = 0;
   U64 mStalledFrame = ~0ULL;
   /// Host copy of the last image presented while a screenshot was pending.
   VkBuffer mCaptureBuffer;
   VmaAllocation mCaptureAllocation;
   U8* mCapturePtr;
   VkExtent2D mCaptureExtent;
   VkFormat mCaptureFormat;
   bool mCaptureReady;
   bool mCaptureRequested;

   bool mNeedsRecreate;
   bool mVSync;
   bool mImmediateFirst;   ///< Swapchain made with $Video::vulkanImmediatePresent on.

   static bool _wantImmediatePresent() { return Con::getBoolVariable("$Video::vulkanImmediatePresent", false); }
};

//-----------------------------------------------------------------------------
// Render-to-texture target
//-----------------------------------------------------------------------------

/// Up to six colour attachments and a depth attachment, each a mip and layer
/// (cube face) of a texture or cubemap. The device begins a rendering scope
/// with them at the next draw or clear.
class GFXVulkanTextureTarget : public GFXTextureTarget
{
public:
   explicit GFXVulkanTextureTarget(bool genMips);
   ~GFXVulkanTextureTarget();

   const Point2I getSize() override;
   GFXFormat getFormat() override;
   void attachTexture(RenderSlot slot, GFXTextureObject* tex, U32 mipLevel = 0, U32 zOffset = 0, U32 faceIndex = 0) override;
   void attachTexture(RenderSlot slot, GFXCubemap* tex, U32 face, U32 mipLevel = 0) override;
   void activate() override { stateApplied(); }
   void deactivate() override;
   /// Resolves multisampled attachments into their textures (D3D11 copies
   /// its MSAA surfaces the same way). Nothing to do for the others.
   void resolve() override;
   void resolveTo(GFXTextureObject* tex) override;
   void zombify() override {}
   void resurrect() override {}

   /// The attachments for a rendering scope. False if there are none.
   bool getAttachments(GFXVulkanAttachment* colors, U32& colorCount, GFXVulkanAttachment& depth);

private:
   struct Slot
   {
      GFXTexHandle texture;
      GFXCubemapHandle cubemap;
      bool defaultDepth = false;
      U32 mip = 0;
      U32 layer = 0;
   };

   GFXVulkanImage* _getImage(U32 slot);
   bool _fillAttachment(U32 slot, GFXVulkanAttachment& out);

   Slot mSlots[MaxRenderSlotId];
};

/// Copies (or, between different formats, blits) one level of src into
/// level 0 of dst, as D3D11's CopySubresourceRegion does for resolveTo.
void GFXVulkanCopyToTexture(VkCommandBuffer cmd, VkImage src, VkImageLayout srcLayout, VkFormat srcFormat,
                            VkImageAspectFlags srcAspect, U32 srcMip, U32 srcLayer, VkExtent2D srcExtent,
                            GFXVulkanImage& dst);

#endif // _GFXVULKANTARGET_H_
