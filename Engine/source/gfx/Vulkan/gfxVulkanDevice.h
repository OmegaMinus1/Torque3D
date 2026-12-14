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
#include "core/util/tDictionary.h"

#include <functional>
#include <vector>

class GFXVulkanDevice;
class GFXVulkanWindowTarget;
class GFXVulkanTextureTarget;
class GFXVulkanOcclusionQuery;
class GFXVulkanShader;
class GFXVulkanShaderConstBuffer;
class GFXVulkanTextureObject;
struct GFXVulkanImage;

/// One attachment of a rendering scope.
struct GFXVulkanAttachment
{
   GFXVulkanImage* image = NULL;   ///< NULL for a swapchain image.
   VkImageView view = VK_NULL_HANDLE;
   VkFormat format = VK_FORMAT_UNDEFINED;
   U32 mip = 0;
   U32 layer = 0;
   VkExtent2D extent = { 0, 0 };
   VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
};

//-----------------------------------------------------------------------------
// Linear per-frame allocator
//-----------------------------------------------------------------------------

/// A sub-allocation from a GFXVulkanRing, valid until its frame completes.
struct GFXVulkanBufferAlloc
{
   VkBuffer buffer = VK_NULL_HANDLE;
   VkDeviceSize offset = 0;
   U8* ptr = NULL;
};

/// Host-visible, persistently mapped chunks handed out linearly and recycled
/// when the frame slot comes round again. Requests bigger than a chunk get a
/// chunk of their own, freed at the next reset.
class GFXVulkanRing
{
public:
   void init(VmaAllocator allocator, VkDeviceSize chunkSize, VkBufferUsageFlags usage);
   GFXVulkanBufferAlloc alloc(VkDeviceSize size, VkDeviceSize alignment);
   void reset();
   void destroy();

   /// Bytes handed out since the last reset.
   VkDeviceSize getUsed() const { return mUsed; }

private:
   struct Chunk
   {
      VkBuffer buffer = VK_NULL_HANDLE;
      VmaAllocation allocation = VK_NULL_HANDLE;
      U8* ptr = NULL;
      VkDeviceSize size = 0;
   };
   bool _addChunk(VkDeviceSize size);

   VmaAllocator mAllocator = VK_NULL_HANDLE;
   VkDeviceSize mChunkSize = 0;
   VkBufferUsageFlags mUsage = 0;
   Vector<Chunk> mChunks;
   U32 mCurrent = 0;
   VkDeviceSize mOffset = 0;
   VkDeviceSize mUsed = 0;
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

   /// Binding bases from the design doc's binding model.
   enum
   {
      TextureBindingBase = 0,
      SamplerBindingBase = 16,
      MaxTextureUnits = 16,
      StorageImageBindingBase = 32, ///< u# in set 1
      MaxStorageUnits = 8,
      AccelBindingBase = 40,        ///< RaytracingAccelerationStructure at register(t#, space1)
      MaxAccelUnits = 4,
      MaxColorAttachments = 6,  ///< GFXTextureTarget::Color0..Color5
      BindlessSet = 2,          ///< Set of the bindless texture table (space2 in HLSL)
   };

   explicit GFXVulkanDevice(U32 adapterIndex);
   virtual ~GFXVulkanDevice();

   static GFXDevice* createInstance(U32 adapterIndex);
   static void enumerateAdapters(Vector<GFXAdapter*>& adapterList);

   void init(const GFXVideoMode& mode, PlatformWindow* window = NULL) override;
   void preDestroy() override;
   GFXAdapterType getAdapterType() override { return Vulkan; }
   GFXShaderLanguage getShaderLanguage() override { return GFXShaderLanguage_HLSL; }

   /// @name Debug markers: VK_EXT_debug_utils command buffer labels, which
   /// RenderDoc and Nsight show as the frame's event tree.
   /// @{
   void enterDebugEvent(ColorI color, const char* name) override;
   void leaveDebugEvent() override;
   void setDebugMarker(ColorI color, const char* name) override;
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
   U32 getNumSamplers() const override { return MaxTextureUnits; }
   /// Colour targets a GFXTextureTarget can bind at once (Color0..Color5),
   /// limited by the device.
   U32 getNumRenderTargets() const override { return getMin(U32(MaxColorAttachments), mDeviceProperties.limits.maxColorAttachments); }
   const char* interpretDebugResult(long result) override;

   GFXShader* createShader() override;
   void setShader(GFXShader* shader, bool force = false) override;
   void setupGenericShaders(GenericShaderType type = GSColor) override;

   void copyResource(GFXTextureObject* pDst, GFXCubemap* pSrc, const U32 face) override;
   void clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil) override;
   void clearColorAttachment(const U32 attachment, const LinearColorF& color) override;
   bool beginSceneInternal() override;
   void endSceneInternal() override;

   void drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount) override;

   /// @name Compute
   /// @{
   bool supportsCompute() const override { return mComputeSupported; }
   void setStorageTexture(U32 unit, GFXTextureObject* texture, U32 mip = 0) override;
   void dispatch(U32 groupsX, U32 groupsY, U32 groupsZ) override;
   const RayTracingCaps& getRayTracingCaps() const override { return mRayTracingCaps; }
   U32 getBindlessIndex(GFXTextureObject* texture) const override;
   U32 getBindlessIndex(GFXCubemap* cubemap) const override;
   GFXStorageBuffer* createStorageBuffer(const void* data, U32 size) override;
   void storageBufferBarrier() override;
   void storageBufferWriteBarrier() override;
   U64 allocFrameStorage(const void* data, U32 size) override;
   /// @}

   /// @name Acceleration structures (gfxVulkanAccelStructure.cpp)
   /// @{
   GFXAccelStructure* createBottomAccel(const GFXAccelGeometryDesc* geometries, U32 count,
                                        bool allowCompaction = true, bool allowUpdate = false) override;
   bool updateBottomAccel(GFXAccelStructure* bottom, const GFXAccelGeometryDesc* geometries, U32 count,
                          bool rebuild = false) override;
   GFXAccelStructure* createTopAccel() override;
   void buildTopAccel(GFXAccelStructure* top, const GFXAccelInstance* instances, U32 count) override;
   void setAccelStructure(U32 slot, GFXAccelStructure* top) override;
   const AccelStats& getAccelStats() const override { return mAccelStats; }

   /// @name GPU timers (gfxVulkanGpuTimer.cpp)
   /// @{
   void beginGpuTimer(const char* name) override;
   void endGpuTimer() override;
   F32 getGpuTimerMs(const char* name) const override;
   bool getFrameTiming(F32& cpuFrame, F32& cpuWait, F32& gpuFrame) const override;
   void getGpuTimerNames(Vector<StringTableEntry>& names) const override;
   /// Adds to the time the CPU spent blocked on the GPU this frame.
   void addCpuWait(F64 ms) { mCpuWaitThisFrame += ms; }
   /// @}

   /// The structure bound to t@a unit (an empty one if none is).
   VkAccelerationStructureKHR getBoundAccel(U32 unit) const;
   /// Called by structures as they come and go, for the stats.
   void onAccelMemory(bool bottom, S64 bytesDelta, S32 countDelta);
   /// @}
   void drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                             U32 startIndex, U32 primitiveCount) override;

   void setClipRect(const RectI& rect) override;
   const RectI& getClipRect() const override { return mClipRect; }

   U32 getMaxDynamicVerts() override { return GFX_MAX_DYNAMIC_VERTS; }
   U32 getMaxDynamicIndices() override { return GFX_MAX_DYNAMIC_INDICES; }

   GFXFence* createFence() override;
   GFXOcclusionQuery* createOcclusionQuery() override;

   /// @name Vulkan access for the backend's own classes
   /// @{
   VkInstance getInstance() const { return mInstance; }
   VkPhysicalDevice getPhysicalDevice() const { return mPhysicalDevice; }
   VkDevice getDevice() const { return mDevice; }
   VkQueue getQueue() const { return mQueue; }
   VmaAllocator getAllocator() const { return mAllocator; }
   const VkPhysicalDeviceProperties& getDeviceProperties() const { return mDeviceProperties; }

   /// The current frame's main command buffer, begun on first use.
   VkCommandBuffer getCommandBuffer();

   /// The current frame's upload command buffer. It is submitted before the
   /// main one, so copies recorded here land before this frame's draws.
   VkCommandBuffer getUploadCommandBuffer();

   /// The main command buffer, outside any rendering scope, for a copy that
   /// has to come after draws already recorded this frame.
   VkCommandBuffer getInlineTransferCommandBuffer();

   /// True while a frame's command buffers are being recorded.
   bool isRecording() const { return mRecording; }

   /// Transient host-visible memory valid until the current frame completes:
   /// staging data, volatile vertex and index data.
   GFXVulkanBufferAlloc allocTransient(VkDeviceSize size, VkDeviceSize alignment = 16);

   /// Uniform data for this frame, aligned for dynamic uniform buffers.
   GFXVulkanBufferAlloc allocUniform(VkDeviceSize size);

   /// Allocates a descriptor set from the current frame's pool.
   VkDescriptorSet allocFrameDescriptorSet(VkDescriptorSetLayout layout);

   /// Runs a destruction callback once the GPU can no longer be using the
   /// object (after the current frame completes).
   void deferDestroy(const std::function<void()>& fn);
   void deferDestroyBuffer(VkBuffer buffer, VmaAllocation allocation);

   /// Number of the frame being recorded; frames up to getCompletedFrame()
   /// have finished on the GPU.
   U64 getFrameNumber() const { return mFrameNumber; }
   U64 getCompletedFrame() const { return mCompletedFrame; }

   /// True once frame @p frame has finished on the GPU. Doesn't wait.
   bool isFrameDone(U64 frame) const;

   /// Waits until frame @p frame has finished on the GPU, submitting it
   /// first if it is the frame being recorded. Returns false, without
   /// waiting, when that frame can't be submitted yet (a target is rendering).
   bool waitForFrame(U64 frame);

   /// Ends and submits the current frame's command buffers, if any are being
   /// recorded, then moves to the next frame slot.
   /// The submit waits on every swapchain image acquired since the last one.
   /// @param signalSemaphore Waited on by vkQueuePresentKHR, or null.
   void submitFrame(VkSemaphore signalSemaphore = VK_NULL_HANDLE);

   /// Submits and waits for everything recorded so far (screenshots).
   void flushAndWait();

   /// Submits the frame early when it has used a lot of staging memory and
   /// holds no swapchain image (level loads). Call only between transfers.
   void flushUploadsIfNeeded();


   /// Waits until the GPU is idle (swapchain recreation, shutdown).
   void waitIdle();
   /// After a device loss: what each frame on the GPU recorded, and what the driver says faulted
   void reportDeviceLost();
   void addBreadcrumb(const char* name);

   /// Ends the dynamic-rendering scope, if one is open.
   void endRendering();

   /// Called by a window target whose swapchain is going away.
   void onWindowTargetReset(GFXVulkanWindowTarget* target);

   /// Opens the rendering scope for the current target if it isn't open.
   /// False when there is nothing to render to.
   bool ensureRendering();
   bool isRendering() const { return mRenderingTarget != NULL; }

   /// Occlusion queries begun inside the open scope; they are ended with it.
   void addActiveQuery(GFXVulkanOcclusionQuery* query) { mActiveQueries.push_back(query); }
   void removeActiveQuery(GFXVulkanOcclusionQuery* query) { mActiveQueries.remove(query); }
   void endActiveQueries();

   /// The primary window's depth buffer (GFXTextureTarget::sDefaultDepthStencil).
   GFXVulkanImage* getDefaultDepthImage();

   VkSampler getSampler(const GFXSamplerStateDesc& desc);
   /// getSampler for desc with point filtering in place of linear and anisotropic, for images whose format
   /// can't be filtered (see canFilterLinear).
   VkSampler getPointSampler(const GFXSamplerStateDesc& desc);
   /// Whether images of this format can be sampled with linear filtering (optimal tiling).
   bool canFilterLinear(VkFormat format);
   VkPipelineCache getPipelineCache() const { return mPipelineCache; }
   /// Where built pipelines are kept between runs. Read at start-up and
   /// written at shutdown; a file from another GPU or driver is ignored.
   static const char* smPipelineCacheFile;

   /// Binds an image to a texture unit (cubemaps and arrays call this from
   /// setToTexUnit).
   void setTextureUnit(U32 unit, GFXVulkanImage* image);

   /// Drops the cached pipelines built from a shader that is going away.
   void releaseShaderPipelines(U32 pipelineId);

   /// @name Bindless texture table (descriptor set 2)
   /// Every sampled 2D image gets a slot when created. A freed slot is
   /// reused only once the frames that might read it have completed.
   /// @{
   bool hasBindless() const { return mBindlessLayout != VK_NULL_HANDLE; }
   /// A slot for @a view in the 2D table (binding 0) or, for a cube view,
   /// the cube table (binding 1); a cube slot's index has BindlessCubeBit set.
   U32 registerBindless(VkImageView view, VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D);
   static const U32 BindlessCubeBit = 0x80000000;
   void releaseBindless(U32 index);
   VkDescriptorSetLayout getBindlessLayout() const { return mBindlessLayout; }
   VkDescriptorSet getBindlessSet() const { return mBindlessSet; }
   /// @}

   /// Optional device features that were found and enabled.
   struct Features
   {
      bool fillModeNonSolid = false;
      bool depthClamp = false;
      bool imageCubeArray = false;
      bool samplerAnisotropy = false;
      bool geometryShader = false;
      bool occlusionQueryPrecise = false;
      bool depthBiasFloat = false;   ///< VK_EXT_depth_bias_control, float representation
      bool customBorderColor = false; ///< VK_EXT_custom_border_color: exact sampler border colours
      bool pointSizeOne = false;      ///< VK_KHR_maintenance5: points are 1 px without a shader-written size
   };
   const Features& getFeatures() const { return mFeatures; }

   /// 1x1 black image views used where a shader samples a unit with nothing
   /// bound (D3D11 reads zero there).
   VkImageView getDummyView(VkImageViewType type) const;
   /// 1x1 storage image standing in for an unset u# register.
   VkImageView getDummyStorageView() const;

   /// Validation messages of error severity since start-up.
   static U32 getValidationErrorCount() { return smValidationErrors; }

   /// Names a Vulkan object for validation messages and graphics debuggers;
   /// does nothing without VK_EXT_debug_utils (validation off).
   void setObjectName(VkObjectType type, U64 handle, const char* name);

   /// Swapchain images presented since start-up.
   U32 getPresentCount() const { return mPresentCount; }
   /// @}

protected:
   GFXStateBlockRef createStateBlockInternal(const GFXStateBlockDesc& desc) override;
   void setStateBlockInternal(GFXStateBlock* block, bool force) override;
   void setShaderConstBufferInternal(GFXShaderConstBuffer* buffer) override;
   void setTextureInternal(U32 textureUnit, const GFXTextureObject* texture) override;
   void initStates() override {}

   GFXVertexBuffer* allocComputeVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                             const void* data) override;
   GFXVertexBuffer* allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                      GFXBufferType bufferType, void* data = NULL) override;
   GFXPrimitiveBuffer* allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives, GFXBufferType bufferType,
                                            void* data = NULL) override;
   GFXVertexDecl* allocVertexDecl(const GFXVertexFormat* vertexFormat) override;
   void setVertexDecl(const GFXVertexDecl* decl) override;
   void setVertexStream(U32 stream, GFXVertexBuffer* buffer) override;
   void setVertexStreamFrequency(U32 stream, U32 frequency) override;

private:
   struct GpuTimerSection
   {
      StringTableEntry name;
      U32 begin;   ///< Its queries; end U32_MAX until it ends.
      U32 end;
   };
   struct FrameSlot
   {
      VkCommandPool commandPool = VK_NULL_HANDLE;
      VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
      VkCommandBuffer uploadBuffer = VK_NULL_HANDLE;
      VkFence fence = VK_NULL_HANDLE;           ///< Signalled when the slot's submit finishes.
      U64 frameNumber = 0;                      ///< Frame last submitted from this slot.
      GFXVulkanRing transientRing;
      GFXVulkanRing uniformRing;
      Vector<VkDescriptorPool> descriptorPools;
      U32 descriptorPoolIndex = 0;
      std::vector< std::function<void()> > deferred;
      /// The debug events and markers recorded into the slot's frame, for the report on a device loss
      Vector<StringTableEntry> breadcrumbs;

      /// @name Acceleration structure builds
      /// @{
      VkBuffer scratch = VK_NULL_HANDLE;   ///< Build scratch, bump-allocated per frame.
      VmaAllocation scratchAllocation = VK_NULL_HANDLE;
      VkDeviceAddress scratchAddress = 0;
      VkDeviceSize scratchSize = 0;
      VkDeviceSize scratchUsed = 0;
      VkQueryPool timestamps = VK_NULL_HANDLE; ///< Pairs around each build.
      U32 timestampsUsed = 0;
      /// @}

      /// @name GPU timers
      /// @{
      VkQueryPool gpuTimers = VK_NULL_HANDLE; ///< A pair per timed section.
      U32 gpuTimersUsed = 0;
      Vector<GpuTimerSection> gpuTimerSections;
      bool frameTimed = false;                ///< The whole-frame pair was written.
      /// @}
   };

   bool _createInstance(PlatformWindow* window);
   VkSurfaceKHR _createSurface(PlatformWindow* window);
   bool _createDevice(VkSurfaceKHR surface);
   bool _createFrameSlots();
   void _destroy();

   /// Waits for the slot, recycles its memory and begins its command buffers.
   void _beginFrame();
   VkDescriptorPool _createDescriptorPool();
   bool _hasAcquiredImage() const;
   static bool _formatHasStencil(VkFormat format);

   /// @name Draw-time flush (design doc, Core systems)
   /// @{
   bool _prepareDraw(GFXPrimitiveType primType);
   bool _beginRendering();
   VkPipeline _getComputePipeline(GFXVulkanShader* shader);
   bool _createBindless();
   void _destroyBindless();
   VkPipeline _getPipeline(GFXPrimitiveType primType, bool& outUsesDummyStream);
   VkPipeline _createPipeline(GFXPrimitiveType primType, bool& outUsesDummyStream);
   void _createDummyResources();
   void _destroyDummyResources();
   /// @}

   /// @name Acceleration structures
   /// @{
   void _createAccel();
   void _destroyAccel();
   /// Per frame: reads the last build timings of this slot, resets its
   /// scratch and compacts structures whose builds have finished.
   void _beginAccelFrame(FrameSlot& frame);
   void _createGpuTimers();
   void _destroyGpuTimers();
   void _beginGpuTimerFrame(FrameSlot& frame);
   /// Before the slot's submit: closes the whole-frame timer, and adds the
   /// CPU's frame time and waits to getFrameTiming()'s histories.
   void _endGpuTimerFrame(FrameSlot& frame);
   VkDeviceAddress _allocScratch(VkDeviceSize size);
   /// Before the frame's first in-place update: earlier frames' rays are done.
   void _accelUpdateBarrier(VkCommandBuffer cmd);
   U64 mAccelUpdateBarrierFrame = ~U64(0);
   void _accelTimestamp(VkCommandBuffer cmd);
   /// @}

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
   bool mDebugUtils;   // VK_EXT_debug_utils is on (labels, names; the messenger only with validation)
   bool mDeviceFault = false;   ///< VK_EXT_device_fault is on: a device loss reports what faulted
   U32 mDebugLabelDepth; // labels open in the frame's command buffer
   VkPhysicalDevice mPhysicalDevice;
   VkPhysicalDeviceProperties mDeviceProperties;
   VkDevice mDevice;
   U32 mQueueFamily;
   VkQueue mQueue;
   VmaAllocator mAllocator;
   VkPipelineCache mPipelineCache;
   void _createPipelineCache();
   void _savePipelineCache();

   /// The first window's surface, made by init() to pick a queue that can
   /// present to it; allocWindowTarget() hands it to the window target.
   VkSurfaceKHR mInitSurface;

   FrameSlot mFrames[FramesInFlight];
   U32 mFrameSlot;
   bool mRecording;
   bool mUploadUsed;
   U64 mFrameNumber;
   U64 mCompletedFrame;
   U32 mPresentCount;

   Vector<GFXVulkanWindowTarget*> mWindowTargets;

   Features mFeatures;
   bool mSamplerMirrorClamp = false;
   bool mCustomBorderWithoutFormat = false; ///< Custom border colours need no image format.
   U32 mCustomBorderSamplers = 0;           ///< Samplers created with a custom border colour.
   U32 mMaxCustomBorderSamplers = 0;        ///< Device limit on those samplers.
   bool mWarnedBorderColor = false;
   bool mComputeSupported = false;
   RayTracingCaps mRayTracingCaps;

   /// @name Acceleration structures
   /// @{
   GFXAccelStructureRef mAccelUnits[MaxAccelUnits];
   GFXAccelStructureRef mEmptyTop;          ///< Bound where nothing else is.
   VkQueryPool mCompactionQueries = VK_NULL_HANDLE;
   Vector<U32> mCompactionFree;
   struct PendingCompaction
   {
      GFXAccelStructureRef accel;
      U64 frame;  ///< Built in this frame; its size is known once it completes.
      U32 query;
   };
   Vector<PendingCompaction> mPendingCompactions;
   AccelStats mAccelStats;
   AccelStats mAccelFrameStats;             ///< Counters for the frame being recorded.
   /// A section's times over the frames it last ran in a row, newest
   /// GpuTimerWindow of them, for their mean: work that alternates between
   /// frames (RTGI's cascades) reads as what it costs on average.
   enum { GpuTimerWindow = 16 };
   struct GpuTimerHistory
   {
      F32 ms[GpuTimerWindow];
      U32 count;
      U32 next;
      F32 mean;
   };
   Map<StringTableEntry, GpuTimerHistory> mGpuTimerMs;  ///< By section name.
   static void _addTimerSample(GpuTimerHistory& history, F32 ms);
   /// getFrameTiming()'s histories.
   GpuTimerHistory mGpuFrameMs = {};
   GpuTimerHistory mCpuFrameMs = {};
   GpuTimerHistory mCpuWaitMs = {};
   F64 mCpuWaitThisFrame = 0.0;
   F64 mLastSubmitMs = 0.0;                 ///< _cpuNowMs() at the last submit; 0 before.
   static F64 _cpuNowMs();
   Vector<U32> mGpuTimerStack;              ///< Open sections, innermost last; U32_MAX for one not timed.
   /// Sections are timed (the whole frame always is). See $pref::Video::vulkanGpuSectionTimers.
   bool mGpuSectionTimers = true;
   F32 mTimestampPeriod = 0.0f;             ///< Nanoseconds per tick; 0 without timestamps.
   VkDeviceSize mScratchAlignment = 256;    ///< minAccelerationStructureScratchOffsetAlignment
   /// @}

   /// @name Bindless table
   /// @{
   VkDescriptorSetLayout mBindlessLayout = VK_NULL_HANDLE;
   VkDescriptorPool mBindlessPool = VK_NULL_HANDLE;
   VkDescriptorSet mBindlessSet = VK_NULL_HANDLE;
   U32 mBindlessCapacity = 0;
   U32 mBindlessNext = 0;
   Vector<U32> mBindlessFree;
   U32 mBindlessCubeCapacity = 0;
   U32 mBindlessCubeNext = 0;
   Vector<U32> mBindlessCubeFree;
   /// @}

   /// @name State tracker
   /// @{
   GFXShaderRef mCurrentShader;
   GFXVulkanShaderConstBuffer* mCurrentConstBuffer;
   const class GFXVulkanVertexDecl* mCurrentDecl;
   class GFXVulkanStateBlock* mCurrentVkState;
   GFXVulkanImage* mUnitImages[MaxTextureUnits];
   GFXVulkanImage* mStorageImages[MaxStorageUnits];
   U32 mStorageMips[MaxStorageUnits];
   U32 mDrawInstances;

   /// The target the open rendering scope draws into, or NULL.
   GFXTarget* mRenderingTarget;
   GFXVulkanAttachment mScopeColors[MaxColorAttachments];
   U32 mScopeColorCount;
   GFXVulkanAttachment mScopeDepth;
   VkExtent2D mScopeExtent;
   VkSampleCountFlagBits mScopeSamples;
   Vector<GFXVulkanOcclusionQuery*> mActiveQueries;

   /// What is bound in the current command buffer.
   VkPipeline mBoundPipeline;
   RectI mBoundViewport;
   bool mViewportBound;
   U32 mBoundStencilRef;

   struct PipelineEntry
   {
      VkPipeline pipeline;
      U32 shaderId;
      bool usesDummyStream;
   };
   Map<U64, PipelineEntry> mPipelines;
   Map<U32, VkPipeline> mComputePipelines; ///< By shader pipeline id
   Map<U32, VkSampler> mSamplers;
   Map<U32, bool> mLinearFilterable;   ///< canFilterLinear's answers, by VkFormat
   Map<String, class GFXVulkanVertexDecl*> mVertexDeclMap;
   /// @}

   /// Zeroed resources for unbound texture units and vertex inputs a vertex
   /// format doesn't supply (D3D11 reads zero for both).
   GFXVulkanImage* mDummyImages[VK_IMAGE_VIEW_TYPE_CUBE_ARRAY + 1];
   GFXVulkanImage* mDummyStorageImage;
   VkBuffer mDummyVertexBuffer;
   VmaAllocation mDummyVertexAllocation;

   /// @name Generic GUI shaders (same files as the D3D11 device)
   /// @{
   GFXShaderRef mGenericShader[GS_COUNT];
   GFXShaderConstBufferRef mGenericShaderBuffer[GS_COUNT];
   GFXShaderConstHandle* mModelViewProjSC[GS_COUNT];
   /// @}
};

#define VKDEVICE static_cast<GFXVulkanDevice*>(GFX)

#endif // _GFXVULKANDEVICE_H_
