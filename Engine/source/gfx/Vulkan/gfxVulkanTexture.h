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

#ifndef _GFXVULKANTEXTURE_H_
#define _GFXVULKANTEXTURE_H_

#include "gfx/Vulkan/gfxVulkanUtils.h"
#include "gfx/gfxCubemap.h"
#include "gfx/gfxTextureArray.h"
#include "gfx/gfxTextureManager.h"
#include "gfx/gfxTextureObject.h"

/// A VkImage with one sampled view. Textures, cubemaps and arrays all keep
/// their pixels in one of these.
///
/// Outside a transfer the image is always in SHADER_READ_ONLY_OPTIMAL, so
/// copies recorded in the frame's upload command buffer (which runs before
/// the frame's draws) and in the main command buffer agree on its layout.
/// The same holds for rendering: the device moves the attached mip and layer
/// to an attachment layout when a rendering scope begins and back when it
/// ends, so no per-subresource layouts need tracking.
struct GFXVulkanImage
{
   VkImage image = VK_NULL_HANDLE;
   VmaAllocation allocation = VK_NULL_HANDLE;
   VkImageView view = VK_NULL_HANDLE;
   VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
   VkFormat format = VK_FORMAT_UNDEFINED;
   GFXFormat gfxFormat = GFXFormatR8G8B8A8;
   VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
   U32 width = 0;
   U32 height = 0;
   U32 depth = 1;
   U32 mipLevels = 1;
   U32 layers = 1;
   VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
   U64 lastUsedFrame = 0;
   VkImageUsageFlags usage = 0;
   /// More than 1 for a multisampled render image (never sampled or pooled).
   VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;

   /// The format can be sampled with linear filtering. V3D (the Raspberry Pi 5)
   /// can't filter 32-bit float formats: a linear sampler meeting such an image
   /// is swapped for a point one when the descriptors are written.
   bool linearFilterable = true;

   /// Part of the image is an attachment of the open rendering scope. Shaders
   /// then read the dummy texture instead (D3D11 unbinds such resources).
   bool attached = false;

   /// Slot in the device's bindless texture table, or InvalidBindless.
   /// Only 2D and cube images that can be sampled get one; a cube's slot is
   /// in the cube table and has GFXVulkanDevice::BindlessCubeBit set.
   U32 bindlessIndex = InvalidBindless;
   static const U32 InvalidBindless = 0xFFFFFFFF;

   /// @param depth3D     >1 for a volume texture.
   /// @param layers      Array layers (6 per cube).
   /// @param extraUsage  Attachment usage for render and depth targets.
   /// @param sampleCount More than 1: a multisampled 2D render image.
   bool create(GFXFormat fmt, VkImageViewType type, U32 w, U32 h, U32 depth3D, U32 mips, U32 numLayers,
               VkImageUsageFlags extraUsage = 0, VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT);

   /// Destroys the image once the GPU is done with it. Render targets go
   /// to a pool instead, for create() to hand back when one of the same
   /// shape is asked for (post effects make and drop them every frame).
   void release();

   /// Destroys pooled images unused for a while (all of them if @p all,
   /// at device teardown, once the GPU is idle).
   static void trimPool(bool all = false);
   /// Lets release() pool again (a new device).
   static void openPool();

   struct Pooled;   ///< A pooled render target (gfxVulkanTexture.cpp).

   bool isValid() const { return image != VK_NULL_HANDLE; }

   /// @name Transfers
   /// A transfer starts with beginTransfer(), which picks the command buffer
   /// and moves the image to TRANSFER_DST_OPTIMAL, and ends with
   /// endTransfer(), which moves it back to SHADER_READ_ONLY_OPTIMAL.
   /// @{
   VkCommandBuffer beginTransfer(bool inlineCopy = false);
   void endTransfer(VkCommandBuffer cmd);

   /// Copies tightly packed or pitched CPU data into a region of one level.
   /// 24-bit RGB data is expanded to RGBA8 for formats stored that way.
   void uploadLevel(VkCommandBuffer cmd, U32 mip, U32 layer, const U8* data, U32 srcRowPitch,
                    U32 x = 0, U32 y = 0, U32 w = 0, U32 h = 0, U32 d = 1);

   /// Fills levels fromLevel..mipLevels-1 by blitting down from the level
   /// above, for every layer. False if the format cannot be blitted.
   bool generateMips(VkCommandBuffer cmd, U32 fromLevel);

   /// Clears every level and layer to zero (not for compressed formats).
   void clear(VkCommandBuffer cmd);

   /// Copies levels of layers from another image (same format and size).
   void copyFrom(VkCommandBuffer cmd, GFXVulkanImage& src, U32 srcLayer, U32 dstLayer, U32 layerCount, U32 mips);

   /// Copies mips [0, mips) of layers [0, layerCount) to host memory and
   /// waits for the GPU. Each subresource is tightly packed, mip-major:
   /// offsets[mip * layerCount + layer]. Uncompressed colour formats only.
   bool readback(U32 mips, U32 layerCount, Vector<U8>& out, Vector<U32>& offsets);
   /// @}

   /// @name Rendering into the image
   /// @{
   bool isDepth() const { return (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0; }
   bool is3D() const { return viewType == VK_IMAGE_VIEW_TYPE_3D; }
   /// Highest layer an attachment can name: the last array layer, or for a
   /// volume texture the last slice of @p mip (GL's zOffset).
   U32 getLastAttachLayer(U32 mip) const { return is3D() ? getLevelDepth(mip) - 1 : layers - 1; }
   bool canAttach() const
   {
      return (usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) != 0;
   }

   /// A single-level, single-layer view for an attachment (cached). For a
   /// volume render target the layer is a slice, seen through a 2D view.
   VkImageView getAttachmentView(U32 mip, U32 layer);

   /// Moves one mip and layer between SHADER_READ_ONLY_OPTIMAL and the
   /// attachment layout.
   void beginAttachment(VkCommandBuffer cmd, U32 mip, U32 layer);
   void endAttachment(VkCommandBuffer cmd, U32 mip, U32 layer);
   /// @}

   /// @name Writing the image from compute
   /// One mip moves to GENERAL for a dispatch and back to
   /// SHADER_READ_ONLY_OPTIMAL after it, with the writes made visible to
   /// every later read.
   /// @{
   bool canStore() const { return (usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0; }
   void beginStorage(VkCommandBuffer cmd, U32 mip);
   void endStorage(VkCommandBuffer cmd, U32 mip);
   /// @}

   U32 getLevelWidth(U32 mip) const { return getMax(1U, width >> mip); }
   U32 getLevelHeight(U32 mip) const { return getMax(1U, height >> mip); }
   U32 getLevelDepth(U32 mip) const { return getMax(1U, depth >> mip); }

   /// True if linear blits work on this format (mip generation).
   static bool canBlit(VkFormat format);

   struct AttachmentView
   {
      U32 key;
      VkImageView view;
   };

private:
   Vector<AttachmentView> mAttachmentViews;

   bool _takeFromPool(VkImageUsageFlags fullUsage);
};

//-----------------------------------------------------------------------------

class GFXVulkanTextureObject : public GFXTextureObject
{
   friend class GFXVulkanTextureManager;
public:
   GFXVulkanTextureObject(GFXDevice* device, GFXTextureProfile* profile);
   ~GFXVulkanTextureObject();

#ifdef TORQUE_DEBUG
   void pureVirtualCrash() override {}
#endif

   GFXLockedRect* lock(U32 mipLevel = 0, RectI* inRect = NULL, U32 faceIndex = 0) override;
   void unlock(U32 mipLevel = 0, U32 faceIndex = 0) override;
   bool copyToBmp(GBitmap* bmp) override;
   void updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face = -1) override;
   void copyTo(GFXTextureObject* dstTex) override;
   void generateMipMaps() override;
   void zombify() override { mImage.release(); mMsaaImage.release(); }   // the device is going away
   void resurrect() override {}

   GFXVulkanImage& getImage() { return mImage; }
   /// What render targets draw into: the multisampled image when the
   /// texture was made with an antialias level (as D3D11's MSAA surface),
   /// else the texture itself. GFXTextureTarget::resolve() copies it back.
   GFXVulkanImage& getRenderImage() { return mMsaaImage.isValid() ? mMsaaImage : mImage; }
   GFXVulkanImage* getMsaaImage() { return mMsaaImage.isValid() ? &mMsaaImage : NULL; }
   void release() { mImage.release(); mMsaaImage.release(); }

private:
   friend class GFXVulkanTextureManager;
   GFXVulkanImage mImage;
   GFXVulkanImage mMsaaImage;

   GFXLockedRect mLockRect;
   U8* mLockBuffer;
   RectI mLockArea;
};

class GFXVulkanTextureManager : public GFXTextureManager
{
public:
   ~GFXVulkanTextureManager();

protected:
   GFXTextureObject* _createTextureObject(U32 height, U32 width, U32 depth, GFXFormat format,
                                          GFXTextureProfile* profile, U32 numMipLevels,
                                          bool forceMips = false, S32 antialiasLevel = 0,
                                          U32 arraySize = 1, GFXTextureObject* inTex = NULL) override;
   bool _loadTexture(GFXTextureObject* texture, DDSFile* dds) override;
   bool _loadTexture(GFXTextureObject* texture, GBitmap* bmp) override;
   bool _loadTexture(GFXTextureObject* texture, void* raw) override;
   bool _refreshTexture(GFXTextureObject* texture) override;
   bool _freeTexture(GFXTextureObject* texture, bool zombify = false) override;

private:
   void _createImage(GFXVulkanTextureObject* tex, U32 height, U32 width, U32 depth, GFXFormat format,
                     U32 numMipLevels, U32 arraySize);
};

//-----------------------------------------------------------------------------

class GFXVulkanCubemap : public GFXCubemap
{
public:
   GFXVulkanCubemap();
   ~GFXVulkanCubemap();

   void initStatic(GFXTexHandle* faces) override;
   void initStatic(DDSFile* dds) override;
   void initDynamic(U32 texSize, GFXFormat faceFormat = GFXFormatR8G8B8A8, U32 mipLevels = 0) override;
   void generateMipMaps() override;
   U32 getSize() const override { return mImage.width; }
   GFXFormat getFormat() const override { return mImage.gfxFormat; }
   bool isInitialized() override { return mImage.isValid(); }
   void zombify() override { mImage.release(); }   // the device is going away
   void resurrect() override {}

   GFXVulkanImage& getImage() { return mImage; }

protected:
   void setToTexUnit(U32 tuNum) override;

private:
   void _create(U32 size, GFXFormat format, U32 mipLevels, bool renderTarget);

   GFXVulkanImage mImage;
};

class GFXVulkanCubemapArray : public GFXCubemapArray
{
public:
   ~GFXVulkanCubemapArray();

   void init(GFXCubemapHandle* cubemaps, const U32 cubemapCount) override;
   void init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format) override;
   void updateTexture(const GFXCubemapHandle& cubemap, const U32 slot) override;
   void copyTo(GFXCubemapArray* pDstCubemap) override;
   void zombify() override { mImage.release(); }   // the device is going away
   void resurrect() override {}

   GFXVulkanImage& getImage() { return mImage; }

protected:
   void setToTexUnit(U32 tuNum) override;

private:
   void _create(U32 cubemapCount, U32 size, GFXFormat format);

   GFXVulkanImage mImage;
};

class GFXVulkanTextureArray : public GFXTextureArray
{
public:
   ~GFXVulkanTextureArray();

   void init() override;
   void setToTexUnit(U32 tuNum) override;
   void zombify() override { mImage.release(); }   // the device is going away
   void resurrect() override {}
   void Release() override;

protected:
   void _setTexture(const GFXTexHandle& texture, U32 slot) override;

private:
   GFXVulkanImage mImage;
};

#endif // _GFXVULKANTEXTURE_H_
