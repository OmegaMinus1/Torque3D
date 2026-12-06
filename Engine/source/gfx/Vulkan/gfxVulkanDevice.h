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

#ifndef _GFXVULKANDEVICE_H_
#define _GFXVULKANDEVICE_H_

#include "gfx/Vulkan/gfxVulkanUtils.h"
#include "gfx/gfxDevice.h"
#include "gfx/gfxInit.h"
#include "gfx/gfxFence.h"
#include "gfx/gfxTarget.h"

class GFXVulkanDevice;

//-----------------------------------------------------------------------------
// Window target: a VkSurfaceKHR and its swapchain.
//-----------------------------------------------------------------------------

class GFXVulkanWindowTarget : public GFXWindowTarget
{
   friend class GFXVulkanDevice;
public:
   GFXVulkanWindowTarget(GFXVulkanDevice* device, PlatformWindow* window, VkSurfaceKHR surface);
   ~GFXVulkanWindowTarget();

   const Point2I getSize() override;
   GFXFormat getFormat() override { return GFXFormatR8G8B8A8; }
   bool present() override;
   void resetMode() override;
   void activate() override;
   void zombify() override {}
   void resurrect() override {}

   /// Makes sure a swapchain image is acquired for this frame. Returns false
   /// when there is nothing to render to (minimized, or the swapchain could
   /// not be created).
   bool acquireImage();

   /// Clears the acquired swapchain image.
   void clearColor(const LinearColorF& color);

private:
   bool _createSwapchain();
   void _destroySwapchain();
   void _destroyAll();

   GFXVulkanDevice* mDevice;
   VkSurfaceKHR mSurface;
   VkSwapchainKHR mSwapchain;
   VkFormat mFormat;
   VkExtent2D mExtent;
   Vector<VkImage> mImages;
   Vector<VkImageLayout> mImageLayouts;

   /// One per swapchain image: signalled by the frame's submit, waited on by
   /// present. Indexing by image (not frame slot) means a semaphore is only
   /// reused once the presentation engine has handed that image back.
   Vector<VkSemaphore> mRenderFinished;

   /// Acquired image for the current frame, or -1.
   S32 mImageIndex;
   bool mNeedsRecreate;
   bool mVSync;
};

//-----------------------------------------------------------------------------
// Device
//-----------------------------------------------------------------------------

class GFXVulkanDevice : public GFXDevice
{
   typedef GFXDevice Parent;
   friend class GFXVulkanWindowTarget;
public:
   /// Frames the CPU may record ahead of the GPU.
   static const U32 FramesInFlight = 2;

   explicit GFXVulkanDevice(U32 adapterIndex);
   virtual ~GFXVulkanDevice();

   static GFXDevice* createInstance(U32 adapterIndex);
   static void enumerateAdapters(Vector<GFXAdapter*>& adapterList);

   void init(const GFXVideoMode& mode, PlatformWindow* window = NULL) override;
   GFXAdapterType getAdapterType() override { return Vulkan; }
   GFXShaderLanguage getShaderLanguage() override { return GFXShaderLanguage_HLSL; }

   /// @name Debug markers (VK_EXT_debug_utils labels arrive with M7)
   /// @{
   void enterDebugEvent(ColorI color, const char* name) override {}
   void leaveDebugEvent() override {}
   void setDebugMarker(ColorI color, const char* name) override {}
   /// @}

   void enumerateVideoModes() override;

   GFXFormat selectSupportedFormat(GFXTextureProfile* profile, const Vector<GFXFormat>& formats,
                                   bool texture, bool mustblend, bool mustfilter) override;

   GFXCubemap* createCubemap() override;
   GFXCubemapArray* createCubemapArray() override;
   GFXTextureArray* createTextureArray() override;

   F32 getFillConventionOffset() const override { return 0.0f; }

   GFXTextureTarget* allocRenderToTextureTarget(bool genMips = true) override;
   GFXWindowTarget* allocWindowTarget(PlatformWindow* window) override;
   void _updateRenderTargets() override;

   F32 getPixelShaderVersion() const override { return mPixVersion; }
   void setPixelShaderVersion(F32 version) override { mPixVersion = version; }
   U32 getNumSamplers() const override { return 16; }
   U32 getNumRenderTargets() const override { return 4; }

   GFXShader* createShader() override;

   void copyResource(GFXTextureObject* pDst, GFXCubemap* pSrc, const U32 face) override {}
   void clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil) override;
   void clearColorAttachment(const U32 attachment, const LinearColorF& color) override;
   bool beginSceneInternal() override;
   void endSceneInternal() override;

   void drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount) override {}
   void drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                             U32 startIndex, U32 primitiveCount) override {}

   void setClipRect(const RectI& rect) override;
   const RectI& getClipRect() const override { return mClipRect; }

   U32 getMaxDynamicVerts() override { return GFX_MAX_DYNAMIC_VERTS; }
   U32 getMaxDynamicIndices() override { return GFX_MAX_DYNAMIC_INDICES; }

   GFXFence* createFence() override { return new GFXGeneralFence(this); }

   /// @name Vulkan access for the backend's own classes
   /// @{
   VkInstance getInstance() const { return mInstance; }
   VkPhysicalDevice getPhysicalDevice() const { return mPhysicalDevice; }
   VkDevice getDevice() const { return mDevice; }
   VkQueue getQueue() const { return mQueue; }

   /// The current frame's command buffer, begun on first use.
   VkCommandBuffer getCommandBuffer();

   /// Ends and submits the current frame's command buffer, if one is being
   /// recorded, then moves to the next frame slot.
   /// @param waitSemaphore   Signalled by vkAcquireNextImageKHR, or null.
   /// @param signalSemaphore Waited on by vkQueuePresentKHR, or null.
   void submitFrame(VkSemaphore waitSemaphore, VkSemaphore signalSemaphore);

   /// Semaphore the current frame slot's image acquire signals.
   VkSemaphore getImageAvailableSemaphore() const { return mFrames[mFrameSlot].imageAvailable; }

   /// Waits until the GPU is idle (swapchain recreation, shutdown).
   void waitIdle();

   /// Validation messages of error severity since start-up.
   static U32 getValidationErrorCount() { return smValidationErrors; }

   /// Swapchain images presented since start-up.
   U32 getPresentCount() const { return mPresentCount; }
   /// @}

protected:
   GFXStateBlockRef createStateBlockInternal(const GFXStateBlockDesc& desc) override;
   void setStateBlockInternal(GFXStateBlock* block, bool force) override {}
   void setShaderConstBufferInternal(GFXShaderConstBuffer* buffer) override {}
   void setTextureInternal(U32 textureUnit, const GFXTextureObject* texture) override {}
   void initStates() override {}

   GFXVertexBuffer* allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                      GFXBufferType bufferType, void* data = NULL) override;
   GFXPrimitiveBuffer* allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives, GFXBufferType bufferType,
                                            void* data = NULL) override;
   GFXVertexDecl* allocVertexDecl(const GFXVertexFormat* vertexFormat) override;
   void setVertexDecl(const GFXVertexDecl* decl) override {}
   void setVertexStream(U32 stream, GFXVertexBuffer* buffer) override {}
   void setVertexStreamFrequency(U32 stream, U32 frequency) override {}

private:
   struct FrameSlot
   {
      VkCommandPool commandPool = VK_NULL_HANDLE;
      VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
      VkFence fence = VK_NULL_HANDLE;           ///< Signalled when the slot's submit finishes.
      VkSemaphore imageAvailable = VK_NULL_HANDLE;
   };

   bool _createInstance(PlatformWindow* window);
   VkSurfaceKHR _createSurface(PlatformWindow* window);
   bool _createDevice(VkSurfaceKHR surface);
   bool _createFrameSlots();
   void _destroy();

   static GFXAdapter::CreateDeviceInstanceDelegate mCreateDeviceInstance;
   static U32 smValidationErrors;
   static VKAPI_ATTR VkBool32 VKAPI_CALL _debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                        VkDebugUtilsMessageTypeFlagsEXT types,
                                                        const VkDebugUtilsMessengerCallbackDataEXT* data,
                                                        void* userData);

   U32 mAdapterIndex;
   F32 mPixVersion;
   RectI mClipRect;

   VkInstance mInstance;
   VkDebugUtilsMessengerEXT mDebugMessenger;
   VkPhysicalDevice mPhysicalDevice;
   VkPhysicalDeviceProperties mDeviceProperties;
   VkDevice mDevice;
   U32 mQueueFamily;
   VkQueue mQueue;

   /// The first window's surface, made by init() to pick a queue that can
   /// present to it; allocWindowTarget() hands it to the window target.
   VkSurfaceKHR mInitSurface;

   FrameSlot mFrames[FramesInFlight];
   U32 mFrameSlot;
   bool mRecording;
   U32 mPresentCount;

   Vector<GFXVulkanWindowTarget*> mWindowTargets;
   Vector<GFXVertexDecl*> mVertexDecls;
};

#define VKDEVICE static_cast<GFXVulkanDevice*>(GFX)

#endif // _GFXVULKANDEVICE_H_
