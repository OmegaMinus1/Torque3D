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

// Vulkan 1.3 render device.
//
// One graphics queue; FramesInFlight frame slots, each with an upload and a
// main command buffer, transient memory rings and descriptor pools. Draws
// are recorded with dynamic rendering into the window's swapchain image;
// pipelines are built on first use from the current shader, state block,
// vertex format and attachment formats (design doc, Core systems).

#include "platform/platform.h"
#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/Vulkan/gfxVulkanBuffer.h"
#include "gfx/Vulkan/gfxVulkanFormats.h"
#include "gfx/Vulkan/gfxVulkanResources.h"
#include "gfx/Vulkan/gfxVulkanShader.h"
#include "gfx/Vulkan/gfxVulkanTexture.h"

#include "gfx/screenshot.h"
#include "gfx/gfxOcclusionQuery.h"
#include "gfx/gfxVertexFormat.h"
#include "gfx/bitmap/gBitmap.h"
#include "materials/shaderData.h"
#include "shaderGen/shaderGen.h"
#include "windowManager/platformWindow.h"
#include "core/util/safeDelete.h"
#include "core/crc.h"

#include <SDL.h>
#include <SDL_vulkan.h>
#include <stdlib.h>

GFXAdapter::CreateDeviceInstanceDelegate GFXVulkanDevice::mCreateDeviceInstance(GFXVulkanDevice::createInstance);
U32 GFXVulkanDevice::smValidationErrors = 0;

/// Transient memory: staging, volatile and dynamic buffer data.
static const VkDeviceSize kTransientChunkSize = 16 * 1024 * 1024;
/// Constant blocks.
static const VkDeviceSize kUniformChunkSize = 4 * 1024 * 1024;
/// Staging used by one frame before uploads are flushed during loading.
static const VkDeviceSize kUploadFlushThreshold = 64 * 1024 * 1024;
/// Vertex binding for inputs the vertex format doesn't supply.
static const U32 kDummyVertexBinding = 15;

/// Vertex layout for a GFXVertexFormat. Attribute locations come from the
/// shader, so the pipeline matches elements to shader inputs by semantic.
class GFXVulkanVertexDecl : public GFXVertexDecl
{
public:
   struct Element
   {
      String semantic;
      U32 index;
      U32 stream;
      U32 offset;
      VkFormat format;
   };

   Vector<Element> elements;
   U32 streamMask = 0;
   bool instancing = false;
   U32 id = 0;
};

/// Occlusion queries arrive with the 3D milestones; until then everything is
/// reported visible, which is what callers fall back to anyway.
class GFXVulkanOcclusionQuery : public GFXOcclusionQuery
{
public:
   explicit GFXVulkanOcclusionQuery(GFXDevice* device) : GFXOcclusionQuery(device) {}
   bool begin() override { return true; }
   void end() override {}
   OcclusionQueryStatus getStatus(bool block, U32* data = NULL) override
   {
      if (data)
         *data = 1;
      return NotOccluded;
   }
   void zombify() override {}
   void resurrect() override {}
   const String describeSelf() const override { return String("GFXVulkanOcclusionQuery"); }
};

GFXOcclusionQuery* GFXVulkanDevice::createOcclusionQuery()
{
   GFXVulkanOcclusionQuery* query = new GFXVulkanOcclusionQuery(this);
   query->registerResourceWithDevice(this);
   return query;
}

class GFXVulkanScreenShot : public ScreenShot
{
protected:
   GBitmap* _captureBackBuffer() override
   {
      GFXVulkanWindowTarget* target = dynamic_cast<GFXVulkanWindowTarget*>(GFX->getActiveRenderTarget());
      return target ? target->captureBackBuffer() : NULL;
   }
};

//-----------------------------------------------------------------------------
// Helpers
//-----------------------------------------------------------------------------

const char* vkResultToString(VkResult result)
{
   switch (result)
   {
#define RESULT_CASE(x) case x: return #x;
      RESULT_CASE(VK_SUCCESS)
      RESULT_CASE(VK_NOT_READY)
      RESULT_CASE(VK_TIMEOUT)
      RESULT_CASE(VK_EVENT_SET)
      RESULT_CASE(VK_EVENT_RESET)
      RESULT_CASE(VK_INCOMPLETE)
      RESULT_CASE(VK_ERROR_OUT_OF_HOST_MEMORY)
      RESULT_CASE(VK_ERROR_OUT_OF_DEVICE_MEMORY)
      RESULT_CASE(VK_ERROR_INITIALIZATION_FAILED)
      RESULT_CASE(VK_ERROR_DEVICE_LOST)
      RESULT_CASE(VK_ERROR_MEMORY_MAP_FAILED)
      RESULT_CASE(VK_ERROR_LAYER_NOT_PRESENT)
      RESULT_CASE(VK_ERROR_EXTENSION_NOT_PRESENT)
      RESULT_CASE(VK_ERROR_FEATURE_NOT_PRESENT)
      RESULT_CASE(VK_ERROR_INCOMPATIBLE_DRIVER)
      RESULT_CASE(VK_ERROR_TOO_MANY_OBJECTS)
      RESULT_CASE(VK_ERROR_FORMAT_NOT_SUPPORTED)
      RESULT_CASE(VK_ERROR_SURFACE_LOST_KHR)
      RESULT_CASE(VK_ERROR_NATIVE_WINDOW_IN_USE_KHR)
      RESULT_CASE(VK_SUBOPTIMAL_KHR)
      RESULT_CASE(VK_ERROR_OUT_OF_DATE_KHR)
#undef RESULT_CASE
   default: return "VK_RESULT_UNKNOWN";
   }
}

/// Loads the Vulkan loader once. False when the machine has none.
static bool loadVulkanLoader()
{
   static bool tried = false;
   static bool loaded = false;
   if (!tried)
   {
      tried = true;
      loaded = volkInitialize() == VK_SUCCESS;
   }
   return loaded;
}

/// Validation is on in debug builds, or when TORQUE_VULKAN_VALIDATION=1 or
/// $pref::Video::vulkanValidation is set.
static bool validationRequested()
{
#ifdef TORQUE_DEBUG
   return true;
#else
   const char* env = getenv("TORQUE_VULKAN_VALIDATION");
   if (env && env[0] == '1')
      return true;
   return Con::getBoolVariable("$pref::Video::vulkanValidation", false);
#endif
}

static const char* const kValidationLayer = "VK_LAYER_KHRONOS_validation";

static bool hasInstanceLayer(const char* name)
{
   U32 count = 0;
   vkEnumerateInstanceLayerProperties(&count, NULL);
   Vector<VkLayerProperties> layers;
   layers.setSize(count);
   vkEnumerateInstanceLayerProperties(&count, layers.address());
   for (U32 i = 0; i < count; i++)
      if (!dStrcmp(layers[i].layerName, name))
         return true;
   return false;
}

static bool hasInstanceExtension(const char* name)
{
   U32 count = 0;
   vkEnumerateInstanceExtensionProperties(NULL, &count, NULL);
   Vector<VkExtensionProperties> exts;
   exts.setSize(count);
   vkEnumerateInstanceExtensionProperties(NULL, &count, exts.address());
   for (U32 i = 0; i < count; i++)
      if (!dStrcmp(exts[i].extensionName, name))
         return true;
   return false;
}

static bool hasDeviceExtension(VkPhysicalDevice device, const char* name)
{
   U32 count = 0;
   vkEnumerateDeviceExtensionProperties(device, NULL, &count, NULL);
   Vector<VkExtensionProperties> exts;
   exts.setSize(count);
   vkEnumerateDeviceExtensionProperties(device, NULL, &count, exts.address());
   for (U32 i = 0; i < count; i++)
      if (!dStrcmp(exts[i].extensionName, name))
         return true;
   return false;
}

/// True if the physical device has what the backend needs: Vulkan 1.3,
/// dynamic rendering, synchronization2, timeline semaphores, a graphics
/// queue and swapchain support.
static bool isDeviceSuitable(VkPhysicalDevice device)
{
   VkPhysicalDeviceProperties props;
   vkGetPhysicalDeviceProperties(device, &props);
   if (props.apiVersion < VK_API_VERSION_1_3)
      return false;

   VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
   VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
   f12.pNext = &f13;
   VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
   features.pNext = &f12;
   vkGetPhysicalDeviceFeatures2(device, &features);
   // scalarBlockLayout: constant buffers use the D3D packing (-fvk-use-dx-layout).
   if (!f13.dynamicRendering || !f13.synchronization2 || !f12.timelineSemaphore || !f12.scalarBlockLayout)
      return false;

   if (!hasDeviceExtension(device, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
      return false;

   U32 familyCount = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, NULL);
   Vector<VkQueueFamilyProperties> families;
   families.setSize(familyCount);
   vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families.address());
   for (U32 i = 0; i < familyCount; i++)
      if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
         return true;
   return false;
}

static void enumerateSDLVideoModes(Vector<GFXVideoMode>& outModes)
{
   if (!SDL_WasInit(SDL_INIT_VIDEO))
      return;

   const int count = SDL_GetNumDisplayModes(0);
   for (int i = 0; i < count; ++i)
   {
      SDL_DisplayMode mode;
      if (SDL_GetDisplayMode(0, i, &mode) != 0)
         continue;
      GFXVideoMode outMode;
      outMode.resolution.set(mode.w, mode.h);
      outMode.refreshRate = mode.refresh_rate;
      outMode.bitDepth = 32;
      outMode.wideScreen = (mode.w * 3) > (mode.h * 4);
      outMode.fullScreen = true;
      outModes.push_back(outMode);
   }
}

//-----------------------------------------------------------------------------
// Adapter registration
//-----------------------------------------------------------------------------

void GFXVulkanDevice::enumerateAdapters(Vector<GFXAdapter*>& adapterList)
{
#ifdef TORQUE_TESTS_ENABLED
   return;
#endif

   if (!loadVulkanLoader())
   {
      Con::printf("Vulkan: no Vulkan loader found, Vulkan adapter unavailable");
      return;
   }
   if (volkGetInstanceVersion() < VK_API_VERSION_1_1)
   {
      Con::printf("Vulkan: loader is Vulkan 1.0 only, Vulkan adapter unavailable");
      return;
   }

   // A short-lived instance, just to list physical devices.
   VkApplicationInfo appInfo = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
   appInfo.pApplicationName = "Torque3D";
   appInfo.pEngineName = "Torque3D";
   appInfo.apiVersion = VK_API_VERSION_1_3;
   VkInstanceCreateInfo createInfo = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
   createInfo.pApplicationInfo = &appInfo;

   VkInstance instance = VK_NULL_HANDLE;
   if (vkCreateInstance(&createInfo, NULL, &instance) != VK_SUCCESS)
   {
      Con::printf("Vulkan: could not create an instance, Vulkan adapter unavailable");
      return;
   }
   volkLoadInstanceOnly(instance);

   U32 deviceCount = 0;
   vkEnumeratePhysicalDevices(instance, &deviceCount, NULL);
   Vector<VkPhysicalDevice> devices;
   devices.setSize(deviceCount);
   vkEnumeratePhysicalDevices(instance, &deviceCount, devices.address());

   for (U32 i = 0; i < deviceCount; i++)
   {
      VkPhysicalDeviceProperties props;
      vkGetPhysicalDeviceProperties(devices[i], &props);
      if (!isDeviceSuitable(devices[i]))
      {
         Con::printf("Vulkan: skipping %s (needs Vulkan 1.3 with dynamic rendering, synchronization2, timeline semaphores and scalar block layout)",
                     props.deviceName);
         continue;
      }

      GFXAdapter* toAdd = new GFXAdapter();
      toAdd->mIndex = i; // index into vkEnumeratePhysicalDevices
      toAdd->mType = Vulkan;
      toAdd->mShaderModel = 5.0f;
      toAdd->mCreateDeviceInstanceDelegate = mCreateDeviceInstance;
      dSprintf(toAdd->mName, GFXAdapter::MaxAdapterNameLen, "%s (Vulkan)", props.deviceName);
      enumerateSDLVideoModes(toAdd->mAvailableModes);
      adapterList.push_back(toAdd);
   }

   vkDestroyInstance(instance, NULL);
}

class GFXVulkanRegisterDevice
{
public:
   GFXVulkanRegisterDevice()
   {
      GFXInit::getRegisterDeviceSignal().notify(&GFXVulkanDevice::enumerateAdapters);
   }
};

static GFXVulkanRegisterDevice pVulkanRegisterDevice;


//-----------------------------------------------------------------------------
// Transient memory ring
//-----------------------------------------------------------------------------

void GFXVulkanRing::init(VmaAllocator allocator, VkDeviceSize chunkSize, VkBufferUsageFlags usage)
{
   mAllocator = allocator;
   mChunkSize = chunkSize;
   mUsage = usage;
   mCurrent = 0;
   mOffset = 0;
   mUsed = 0;
}

bool GFXVulkanRing::_addChunk(VkDeviceSize size)
{
   VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
   info.size = size;
   info.usage = mUsage;
   info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
   allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   allocInfo.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

   Chunk chunk;
   chunk.size = size;
   VmaAllocationInfo result;
   if (!VK_CHECK(vmaCreateBuffer(mAllocator, &info, &allocInfo, &chunk.buffer, &chunk.allocation, &result)))
      return false;
   chunk.ptr = (U8*)result.pMappedData;
   mChunks.push_back(chunk);
   return true;
}

GFXVulkanBufferAlloc GFXVulkanRing::alloc(VkDeviceSize size, VkDeviceSize alignment)
{
   GFXVulkanBufferAlloc out;
   if (alignment < 1)
      alignment = 1;
   if (size < 4)
      size = 4;

   for (;;)
   {
      if (mCurrent < (U32)mChunks.size())
      {
         Chunk& chunk = mChunks[mCurrent];
         const VkDeviceSize offset = (mOffset + alignment - 1) / alignment * alignment;
         if (offset + size <= chunk.size)
         {
            out.buffer = chunk.buffer;
            out.offset = offset;
            out.ptr = chunk.ptr + offset;
            mOffset = offset + size;
            mUsed += size;
            return out;
         }
         mCurrent++;
         mOffset = 0;
         continue;
      }

      if (!_addChunk(size > mChunkSize ? size : mChunkSize))
         return out;
   }
}

void GFXVulkanRing::reset()
{
   // Chunks bigger than the normal size were for one large request; give
   // them back rather than hold the memory.
   for (S32 i = mChunks.size() - 1; i >= 0; i--)
   {
      if (mChunks[i].size > mChunkSize)
      {
         vmaDestroyBuffer(mAllocator, mChunks[i].buffer, mChunks[i].allocation);
         mChunks.erase(i);
      }
   }
   mCurrent = 0;
   mOffset = 0;
   mUsed = 0;
}

void GFXVulkanRing::destroy()
{
   for (U32 i = 0; i < mChunks.size(); i++)
      vmaDestroyBuffer(mAllocator, mChunks[i].buffer, mChunks[i].allocation);
   mChunks.clear();
   mCurrent = 0;
   mOffset = 0;
   mUsed = 0;
}

//-----------------------------------------------------------------------------
// Construction and initialization
//-----------------------------------------------------------------------------

GFXDevice* GFXVulkanDevice::createInstance(U32 adapterIndex)
{
   return new GFXVulkanDevice(adapterIndex);
}

GFXVulkanDevice::GFXVulkanDevice(U32 adapterIndex)
   : mAdapterIndex(adapterIndex),
     mPixVersion(5.0f),
     mInstance(VK_NULL_HANDLE),
     mDebugMessenger(VK_NULL_HANDLE),
     mPhysicalDevice(VK_NULL_HANDLE),
     mDevice(VK_NULL_HANDLE),
     mQueueFamily(0),
     mQueue(VK_NULL_HANDLE),
     mAllocator(VK_NULL_HANDLE),
     mPipelineCache(VK_NULL_HANDLE),
     mInitSurface(VK_NULL_HANDLE),
     mFrameSlot(0),
     mRecording(false),
     mUploadUsed(false),
     mFrameNumber(0),
     mCompletedFrame(0),
     mPresentCount(0),
     mCurrentConstBuffer(NULL),
     mCurrentDecl(NULL),
     mCurrentVkState(NULL),
     mDrawInstances(0),
     mRenderingTarget(NULL),
     mBoundPipeline(VK_NULL_HANDLE),
     mViewportBound(false),
     mBoundStencilRef(U32_MAX),
     mDummyVertexBuffer(VK_NULL_HANDLE),
     mDummyVertexAllocation(VK_NULL_HANDLE)
{
   dMemset(&mDeviceProperties, 0, sizeof(mDeviceProperties));
   mClipRect.set(0, 0, 0, 0);
   mBoundViewport.set(0, 0, 0, 0);
   for (U32 i = 0; i < MaxTextureUnits; i++)
      mUnitImages[i] = NULL;
   for (U32 i = 0; i <= VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; i++)
      mDummyImages[i] = NULL;
   for (U32 i = 0; i < GS_COUNT; i++)
      mModelViewProjSC[i] = NULL;

   // The backbuffer and textures are RGBA.
   GFXVertexColor::setSwizzle(&Swizzles::rgba);
   mDeviceSwizzle32 = &Swizzles::rgba;
   mDeviceSwizzle24 = &Swizzles::rgb;

   mTextureManager = new GFXVulkanTextureManager();
}

GFXVulkanDevice::~GFXVulkanDevice()
{
   _destroy();
}

void GFXVulkanDevice::init(const GFXVideoMode& mode, PlatformWindow* window)
{
   AssertFatal(window, "GFXVulkanDevice::init - must specify a window!");

   if (!loadVulkanLoader())
      AssertISV(false, "GFXVulkanDevice::init - no Vulkan loader");
   if (!_createInstance(window))
      AssertISV(false, "GFXVulkanDevice::init - could not create a Vulkan instance");

   mInitSurface = _createSurface(window);
   if (mInitSurface == VK_NULL_HANDLE)
      AssertISV(false, "GFXVulkanDevice::init - could not create a Vulkan surface for the window");

   if (!_createDevice(mInitSurface) || !_createFrameSlots())
      AssertISV(false, "GFXVulkanDevice::init - could not create the Vulkan device");

   GFXVulkanInitFormats(mPhysicalDevice);

   VkPipelineCacheCreateInfo cacheInfo = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
   VK_CHECK(vkCreatePipelineCache(mDevice, &cacheInfo, NULL, &mPipelineCache));

   // Device-local heap size, for the card profiler.
   VkPhysicalDeviceMemoryProperties memProps;
   vkGetPhysicalDeviceMemoryProperties(mPhysicalDevice, &memProps);
   U64 vram = 0;
   for (U32 i = 0; i < memProps.memoryHeapCount; i++)
      if (memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
         vram += memProps.memoryHeaps[i].size;

   const U32 api = mDeviceProperties.apiVersion;
   String version = String::ToString("Vulkan %u.%u.%u", VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api), VK_API_VERSION_PATCH(api));

   mCardProfiler = new GFXVulkanCardProfiler(mDeviceProperties.deviceName, version, U32(vram / (1024 * 1024)));
   mCardProfiler->init();

   gScreenShot = new GFXVulkanScreenShot();

   _createDummyResources();

   Con::printf("Vulkan: %s, %s, %u MB device memory", mDeviceProperties.deviceName, version.c_str(), U32(vram / (1024 * 1024)));

   mInitialized = true;
   deviceInited();
}

bool GFXVulkanDevice::_createInstance(PlatformWindow* window)
{
   // Surface extensions for this window system, from SDL.
   SDL_Window* sdlWindow = (SDL_Window*)window->getPlatformDrawable();
   unsigned int sdlExtCount = 0;
   if (!SDL_Vulkan_GetInstanceExtensions(sdlWindow, &sdlExtCount, NULL))
   {
      Con::errorf("Vulkan: SDL_Vulkan_GetInstanceExtensions failed: %s", SDL_GetError());
      return false;
   }
   Vector<const char*> extensions;
   extensions.setSize(sdlExtCount);
   SDL_Vulkan_GetInstanceExtensions(sdlWindow, &sdlExtCount, extensions.address());

   Vector<const char*> layers;
   const bool validation = validationRequested();
   bool debugUtils = false;
   if (validation)
   {
      if (hasInstanceLayer(kValidationLayer))
      {
         layers.push_back(kValidationLayer);
         Con::printf("Vulkan: validation layer enabled");
      }
      else
         Con::warnf("Vulkan: validation requested but %s is not installed", kValidationLayer);

      if (hasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
      {
         extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
         debugUtils = true;
      }
   }

   VkDebugUtilsMessengerCreateInfoEXT messengerInfo = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
   messengerInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                   VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
   messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
   messengerInfo.pfnUserCallback = &GFXVulkanDevice::_debugCallback;

   VkApplicationInfo appInfo = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
   appInfo.pApplicationName = "Torque3D";
   appInfo.pEngineName = "Torque3D";
   appInfo.apiVersion = VK_API_VERSION_1_3;

   VkInstanceCreateInfo createInfo = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
   createInfo.pApplicationInfo = &appInfo;
   createInfo.enabledExtensionCount = extensions.size();
   createInfo.ppEnabledExtensionNames = extensions.address();
   createInfo.enabledLayerCount = layers.size();
   createInfo.ppEnabledLayerNames = layers.address();
   // Also report problems in vkCreateInstance / vkDestroyInstance themselves.
   if (debugUtils)
      createInfo.pNext = &messengerInfo;

   if (!VK_CHECK(vkCreateInstance(&createInfo, NULL, &mInstance)))
      return false;
   volkLoadInstanceOnly(mInstance);

   if (debugUtils)
      VK_CHECK(vkCreateDebugUtilsMessengerEXT(mInstance, &messengerInfo, NULL, &mDebugMessenger));

   return true;
}

VkSurfaceKHR GFXVulkanDevice::_createSurface(PlatformWindow* window)
{
   VkSurfaceKHR surface = VK_NULL_HANDLE;
   if (!SDL_Vulkan_CreateSurface((SDL_Window*)window->getPlatformDrawable(), mInstance, &surface))
   {
      Con::errorf("Vulkan: SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
      return VK_NULL_HANDLE;
   }
   return surface;
}


bool GFXVulkanDevice::_createDevice(VkSurfaceKHR surface)
{
   U32 deviceCount = 0;
   vkEnumeratePhysicalDevices(mInstance, &deviceCount, NULL);
   Vector<VkPhysicalDevice> devices;
   devices.setSize(deviceCount);
   vkEnumeratePhysicalDevices(mInstance, &deviceCount, devices.address());
   if (mAdapterIndex >= deviceCount || !isDeviceSuitable(devices[mAdapterIndex]))
   {
      Con::errorf("Vulkan: adapter %u is not available", mAdapterIndex);
      return false;
   }
   mPhysicalDevice = devices[mAdapterIndex];
   vkGetPhysicalDeviceProperties(mPhysicalDevice, &mDeviceProperties);

   // One queue for graphics, transfer and present.
   U32 familyCount = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(mPhysicalDevice, &familyCount, NULL);
   Vector<VkQueueFamilyProperties> families;
   families.setSize(familyCount);
   vkGetPhysicalDeviceQueueFamilyProperties(mPhysicalDevice, &familyCount, families.address());

   bool found = false;
   for (U32 i = 0; i < familyCount && !found; i++)
   {
      VkBool32 canPresent = VK_FALSE;
      vkGetPhysicalDeviceSurfaceSupportKHR(mPhysicalDevice, i, surface, &canPresent);
      if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && canPresent)
      {
         mQueueFamily = i;
         found = true;
      }
   }
   if (!found)
   {
      Con::errorf("Vulkan: %s has no queue that can both draw and present to this window", mDeviceProperties.deviceName);
      return false;
   }

   const F32 priority = 1.0f;
   VkDeviceQueueCreateInfo queueInfo = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
   queueInfo.queueFamilyIndex = mQueueFamily;
   queueInfo.queueCount = 1;
   queueInfo.pQueuePriorities = &priority;

   // Optional features D3D11 has as a matter of course.
   VkPhysicalDeviceVulkan13Features supported13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
   VkPhysicalDeviceVulkan12Features supported12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
   supported12.pNext = &supported13;
   VkPhysicalDeviceFeatures2 supported = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
   supported.pNext = &supported12;
   vkGetPhysicalDeviceFeatures2(mPhysicalDevice, &supported);

   VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
   f13.dynamicRendering = VK_TRUE;
   f13.synchronization2 = VK_TRUE;
   // DXC compiles HLSL discard to OpDemoteToHelperInvocation.
   f13.shaderDemoteToHelperInvocation = supported13.shaderDemoteToHelperInvocation;
   VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
   f12.timelineSemaphore = VK_TRUE;
   f12.samplerMirrorClampToEdge = supported12.samplerMirrorClampToEdge;
   // -fvk-use-dx-layout packs constant buffers the D3D way, which needs
   // scalar block layout for vectors that straddle 16-byte boundaries.
   f12.scalarBlockLayout = VK_TRUE;
   f12.uniformBufferStandardLayout = supported12.uniformBufferStandardLayout;
   f12.pNext = &f13;
   VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
   features.pNext = &f12;
   features.features.fillModeNonSolid = supported.features.fillModeNonSolid;
   features.features.depthClamp = supported.features.depthClamp;
   features.features.imageCubeArray = supported.features.imageCubeArray;
   features.features.samplerAnisotropy = supported.features.samplerAnisotropy;
   features.features.geometryShader = supported.features.geometryShader;
   features.features.independentBlend = supported.features.independentBlend;
   features.features.textureCompressionBC = supported.features.textureCompressionBC;

   mFeatures.fillModeNonSolid = supported.features.fillModeNonSolid;
   mFeatures.depthClamp = supported.features.depthClamp;
   mFeatures.imageCubeArray = supported.features.imageCubeArray;
   mFeatures.samplerAnisotropy = supported.features.samplerAnisotropy;
   mFeatures.geometryShader = supported.features.geometryShader;
   mSamplerMirrorClamp = supported12.samplerMirrorClampToEdge;

   const char* extensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };

   VkDeviceCreateInfo createInfo = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
   createInfo.pNext = &features;
   createInfo.queueCreateInfoCount = 1;
   createInfo.pQueueCreateInfos = &queueInfo;
   createInfo.enabledExtensionCount = 1;
   createInfo.ppEnabledExtensionNames = extensions;

   if (!VK_CHECK(vkCreateDevice(mPhysicalDevice, &createInfo, NULL, &mDevice)))
      return false;
   volkLoadDevice(mDevice);
   vkGetDeviceQueue(mDevice, mQueueFamily, 0, &mQueue);

   VmaVulkanFunctions functions = {};
   VmaAllocatorCreateInfo allocatorInfo = {};
   allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
   allocatorInfo.physicalDevice = mPhysicalDevice;
   allocatorInfo.device = mDevice;
   allocatorInfo.instance = mInstance;
   if (!VK_CHECK(vmaImportVulkanFunctionsFromVolk(&allocatorInfo, &functions)))
      return false;
   allocatorInfo.pVulkanFunctions = &functions;
   return VK_CHECK(vmaCreateAllocator(&allocatorInfo, &mAllocator));
}

bool GFXVulkanDevice::_createFrameSlots()
{
   for (U32 i = 0; i < FramesInFlight; i++)
   {
      FrameSlot& frame = mFrames[i];

      VkCommandPoolCreateInfo poolInfo = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
      poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
      poolInfo.queueFamilyIndex = mQueueFamily;
      if (!VK_CHECK(vkCreateCommandPool(mDevice, &poolInfo, NULL, &frame.commandPool)))
         return false;

      VkCommandBuffer buffers[2];
      VkCommandBufferAllocateInfo allocInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
      allocInfo.commandPool = frame.commandPool;
      allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      allocInfo.commandBufferCount = 2;
      if (!VK_CHECK(vkAllocateCommandBuffers(mDevice, &allocInfo, buffers)))
         return false;
      frame.uploadBuffer = buffers[0];
      frame.commandBuffer = buffers[1];

      // Signalled, so the first wait on each slot returns at once.
      VkFenceCreateInfo fenceInfo = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
      fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
      if (!VK_CHECK(vkCreateFence(mDevice, &fenceInfo, NULL, &frame.fence)))
         return false;

      VkSemaphoreCreateInfo semInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
      if (!VK_CHECK(vkCreateSemaphore(mDevice, &semInfo, NULL, &frame.imageAvailable)))
         return false;

      frame.transientRing.init(mAllocator, kTransientChunkSize,
                               VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
      frame.uniformRing.init(mAllocator, kUniformChunkSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
   }
   return true;
}

void GFXVulkanDevice::_createDummyResources()
{
   const VkImageViewType types[] = { VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_VIEW_TYPE_3D,
                                     VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY };
   for (U32 i = 0; i < sizeof(types) / sizeof(types[0]); i++)
   {
      const VkImageViewType type = types[i];
      if (type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY && !mFeatures.imageCubeArray)
         continue;
      const bool cube = type == VK_IMAGE_VIEW_TYPE_CUBE || type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
      GFXVulkanImage* image = new GFXVulkanImage();
      image->create(GFXFormatR8G8B8A8, type, 1, 1, 1, 1, cube ? 6 : 1);
      mDummyImages[type] = image;
   }

   VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
   info.size = 64;
   info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
   allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   VmaAllocationInfo result;
   if (VK_CHECK(vmaCreateBuffer(mAllocator, &info, &allocInfo, &mDummyVertexBuffer, &mDummyVertexAllocation, &result)))
   {
      dMemset(result.pMappedData, 0, 64);
      vmaFlushAllocation(mAllocator, mDummyVertexAllocation, 0, VK_WHOLE_SIZE);
   }
}

void GFXVulkanDevice::_destroyDummyResources()
{
   for (U32 i = 0; i <= VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; i++)
   {
      if (mDummyImages[i])
      {
         mDummyImages[i]->release();
         delete mDummyImages[i];
         mDummyImages[i] = NULL;
      }
   }
   if (mDummyVertexBuffer)
      vmaDestroyBuffer(mAllocator, mDummyVertexBuffer, mDummyVertexAllocation);
   mDummyVertexBuffer = VK_NULL_HANDLE;
}

VkImageView GFXVulkanDevice::getDummyView(VkImageViewType type) const
{
   GFXVulkanImage* image = type <= VK_IMAGE_VIEW_TYPE_CUBE_ARRAY ? mDummyImages[type] : NULL;
   if (!image)
      image = mDummyImages[VK_IMAGE_VIEW_TYPE_2D];
   return image ? image->view : VK_NULL_HANDLE;
}

void GFXVulkanDevice::preDestroy()
{
   // Shaders, buffers and textures are released by the base class; make
   // sure nothing the GPU still reads goes first.
   waitIdle();
   for (U32 i = 0; i < GS_COUNT; i++)
   {
      mGenericShaderBuffer[i] = NULL;
      mGenericShader[i] = NULL;
   }
   mCurrentShader = NULL;
   Parent::preDestroy();
}

void GFXVulkanDevice::_destroy()
{
   if (mDevice)
   {
      // Close out any frame being recorded so its callbacks run.
      if (mRecording)
         submitFrame(VK_NULL_HANDLE, VK_NULL_HANDLE);
      waitIdle();

      for (U32 i = 0; i < mWindowTargets.size(); i++)
      {
         mWindowTargets[i]->_destroyAll();
         mWindowTargets[i]->mDevice = NULL;
      }
      mWindowTargets.clear();

      _destroyDummyResources();

      for (Map<U64, PipelineEntry>::Iterator i = mPipelines.begin(); i != mPipelines.end(); ++i)
         vkDestroyPipeline(mDevice, i->value.pipeline, NULL);
      mPipelines.clear();
      for (Map<U32, VkSampler>::Iterator i = mSamplers.begin(); i != mSamplers.end(); ++i)
         vkDestroySampler(mDevice, i->value, NULL);
      mSamplers.clear();

      for (U32 i = 0; i < FramesInFlight; i++)
      {
         FrameSlot& frame = mFrames[i];
         std::vector< std::function<void()> > deferred;
         deferred.swap(frame.deferred);
         for (size_t j = 0; j < deferred.size(); j++)
            deferred[j]();
         frame.transientRing.destroy();
         frame.uniformRing.destroy();
         for (U32 j = 0; j < frame.descriptorPools.size(); j++)
            vkDestroyDescriptorPool(mDevice, frame.descriptorPools[j], NULL);
         if (frame.imageAvailable) vkDestroySemaphore(mDevice, frame.imageAvailable, NULL);
         if (frame.fence) vkDestroyFence(mDevice, frame.fence, NULL);
         if (frame.commandPool) vkDestroyCommandPool(mDevice, frame.commandPool, NULL);
         frame = FrameSlot();
      }

      if (mPipelineCache)
         vkDestroyPipelineCache(mDevice, mPipelineCache, NULL);
      mPipelineCache = VK_NULL_HANDLE;

      if (mAllocator)
         vmaDestroyAllocator(mAllocator);
      mAllocator = VK_NULL_HANDLE;

      vkDestroyDevice(mDevice, NULL);
      mDevice = VK_NULL_HANDLE;
   }

   for (Map<String, GFXVulkanVertexDecl*>::Iterator i = mVertexDeclMap.begin(); i != mVertexDeclMap.end(); ++i)
      delete i->value;
   mVertexDeclMap.clear();

   if (mInstance)
   {
      if (mInitSurface)
         vkDestroySurfaceKHR(mInstance, mInitSurface, NULL);
      mInitSurface = VK_NULL_HANDLE;
      if (mDebugMessenger)
         vkDestroyDebugUtilsMessengerEXT(mInstance, mDebugMessenger, NULL);
      mDebugMessenger = VK_NULL_HANDLE;
      vkDestroyInstance(mInstance, NULL);
      mInstance = VK_NULL_HANDLE;
   }

   Con::printf("Vulkan: %u frames presented, %u validation errors", mPresentCount, smValidationErrors);
}

VKAPI_ATTR VkBool32 VKAPI_CALL GFXVulkanDevice::_debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                               VkDebugUtilsMessageTypeFlagsEXT types,
                                                               const VkDebugUtilsMessengerCallbackDataEXT* data,
                                                               void* userData)
{
   if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
   {
      smValidationErrors++;
      Con::errorf("Vulkan validation: %s", data->pMessage);
   }
   else
      Con::warnf("Vulkan validation: %s", data->pMessage);
   return VK_FALSE;
}

void GFXVulkanDevice::enumerateVideoModes()
{
   mVideoModes.clear();
   enumerateSDLVideoModes(mVideoModes);
}


//-----------------------------------------------------------------------------
// Frames
//-----------------------------------------------------------------------------

void GFXVulkanDevice::_beginFrame()
{
   FrameSlot& frame = mFrames[mFrameSlot];

   // Wait until the GPU is done with this slot's previous submit; frames
   // complete in order, so everything up to it is done too.
   VK_CHECK(vkWaitForFences(mDevice, 1, &frame.fence, VK_TRUE, UINT64_MAX));
   if (frame.frameNumber > mCompletedFrame)
      mCompletedFrame = frame.frameNumber;

   std::vector< std::function<void()> > deferred;
   deferred.swap(frame.deferred);
   for (size_t i = 0; i < deferred.size(); i++)
      deferred[i]();

   frame.transientRing.reset();
   frame.uniformRing.reset();
   for (U32 i = 0; i < frame.descriptorPools.size(); i++)
      vkResetDescriptorPool(mDevice, frame.descriptorPools[i], 0);
   frame.descriptorPoolIndex = 0;

   VK_CHECK(vkResetCommandPool(mDevice, frame.commandPool, 0));

   VkCommandBufferBeginInfo beginInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
   beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
   VK_CHECK(vkBeginCommandBuffer(frame.uploadBuffer, &beginInfo));
   VK_CHECK(vkBeginCommandBuffer(frame.commandBuffer, &beginInfo));

   // Uploads overwrite buffers and images earlier frames may still read.
   VkMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
   barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
   barrier.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
   barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
   barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.memoryBarrierCount = 1;
   dep.pMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(frame.uploadBuffer, &dep);

   mFrameNumber++;
   frame.frameNumber = mFrameNumber;
   mRecording = true;
   mUploadUsed = false;

   mRenderingTarget = NULL;
   mBoundPipeline = VK_NULL_HANDLE;
   mViewportBound = false;
   mBoundStencilRef = U32_MAX;
}

VkCommandBuffer GFXVulkanDevice::getCommandBuffer()
{
   if (!mRecording)
      _beginFrame();
   return mFrames[mFrameSlot].commandBuffer;
}

VkCommandBuffer GFXVulkanDevice::getUploadCommandBuffer()
{
   if (!mRecording)
      _beginFrame();
   mUploadUsed = true;
   return mFrames[mFrameSlot].uploadBuffer;
}

VkCommandBuffer GFXVulkanDevice::getInlineTransferCommandBuffer()
{
   VkCommandBuffer cmd = getCommandBuffer();
   endRendering();
   return cmd;
}

void GFXVulkanDevice::submitFrame(VkSemaphore waitSemaphore, VkSemaphore signalSemaphore)
{
   if (!mRecording)
      return;

   endRendering();

   FrameSlot& frame = mFrames[mFrameSlot];

   // Make the uploads visible to everything in the main command buffer.
   VkMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
   barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
   barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
   barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
   barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.memoryBarrierCount = 1;
   dep.pMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(frame.uploadBuffer, &dep);

   VK_CHECK(vkEndCommandBuffer(frame.uploadBuffer));
   VK_CHECK(vkEndCommandBuffer(frame.commandBuffer));

   VkSemaphoreSubmitInfo waitInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
   waitInfo.semaphore = waitSemaphore;
   waitInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

   VkSemaphoreSubmitInfo signalInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
   signalInfo.semaphore = signalSemaphore;
   signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

   VkCommandBufferSubmitInfo cmdInfo[2] = { { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO },
                                            { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO } };
   cmdInfo[0].commandBuffer = frame.uploadBuffer;
   cmdInfo[1].commandBuffer = frame.commandBuffer;

   VkSubmitInfo2 submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
   submit.waitSemaphoreInfoCount = waitSemaphore ? 1 : 0;
   submit.pWaitSemaphoreInfos = &waitInfo;
   submit.commandBufferInfoCount = 2;
   submit.pCommandBufferInfos = cmdInfo;
   submit.signalSemaphoreInfoCount = signalSemaphore ? 1 : 0;
   submit.pSignalSemaphoreInfos = &signalInfo;

   VK_CHECK(vkResetFences(mDevice, 1, &frame.fence));
   VK_CHECK(vkQueueSubmit2(mQueue, 1, &submit, frame.fence));

   mRecording = false;
   mFrameSlot = (mFrameSlot + 1) % FramesInFlight;
}

bool GFXVulkanDevice::_hasAcquiredImage() const
{
   for (U32 i = 0; i < mWindowTargets.size(); i++)
      if (mWindowTargets[i]->mImageIndex >= 0)
         return true;
   return false;
}

void GFXVulkanDevice::flushAndWait()
{
   // A frame holding a swapchain image has to wait for it in the submit
   // that presents it, so only frames without one are submitted early.
   if (mRecording && !_hasAcquiredImage())
      submitFrame(VK_NULL_HANDLE, VK_NULL_HANDLE);
   waitIdle();
}

void GFXVulkanDevice::flushUploadsIfNeeded()
{
   // Level loads upload far more than a frame's worth of data between
   // presents; submit early so staging memory is recycled.
   if (!mRecording || mRenderingTarget || _hasAcquiredImage())
      return;
   if (mFrames[mFrameSlot].transientRing.getUsed() < kUploadFlushThreshold)
      return;
   submitFrame(VK_NULL_HANDLE, VK_NULL_HANDLE);
}

void GFXVulkanDevice::waitIdle()
{
   if (mDevice)
      VK_CHECK(vkDeviceWaitIdle(mDevice));
}

GFXVulkanBufferAlloc GFXVulkanDevice::allocTransient(VkDeviceSize size, VkDeviceSize alignment)
{
   getCommandBuffer();
   return mFrames[mFrameSlot].transientRing.alloc(size, alignment);
}

GFXVulkanBufferAlloc GFXVulkanDevice::allocUniform(VkDeviceSize size)
{
   getCommandBuffer();
   return mFrames[mFrameSlot].uniformRing.alloc(size, mDeviceProperties.limits.minUniformBufferOffsetAlignment);
}

VkDescriptorPool GFXVulkanDevice::_createDescriptorPool()
{
   const VkDescriptorPoolSize sizes[] = {
      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2048 },
      { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4096 },
      { VK_DESCRIPTOR_TYPE_SAMPLER, 4096 },
   };
   VkDescriptorPoolCreateInfo info = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
   info.maxSets = 1024;
   info.poolSizeCount = sizeof(sizes) / sizeof(sizes[0]);
   info.pPoolSizes = sizes;
   VkDescriptorPool pool = VK_NULL_HANDLE;
   VK_CHECK(vkCreateDescriptorPool(mDevice, &info, NULL, &pool));
   return pool;
}

VkDescriptorSet GFXVulkanDevice::allocFrameDescriptorSet(VkDescriptorSetLayout layout)
{
   getCommandBuffer();
   FrameSlot& frame = mFrames[mFrameSlot];

   for (;;)
   {
      if (frame.descriptorPoolIndex >= (U32)frame.descriptorPools.size())
      {
         VkDescriptorPool pool = _createDescriptorPool();
         if (!pool)
            return VK_NULL_HANDLE;
         frame.descriptorPools.push_back(pool);
      }

      VkDescriptorSetAllocateInfo info = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
      info.descriptorPool = frame.descriptorPools[frame.descriptorPoolIndex];
      info.descriptorSetCount = 1;
      info.pSetLayouts = &layout;
      VkDescriptorSet set = VK_NULL_HANDLE;
      const VkResult result = vkAllocateDescriptorSets(mDevice, &info, &set);
      if (result == VK_SUCCESS)
         return set;
      if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
      {
         VK_CHECK(result);
         return VK_NULL_HANDLE;
      }
      frame.descriptorPoolIndex++;
   }
}

void GFXVulkanDevice::deferDestroy(const std::function<void()>& fn)
{
   if (!mDevice)
      return;
   // Into the frame being recorded, so it runs after everything submitted
   // so far (and this frame) has finished.
   getCommandBuffer();
   mFrames[mFrameSlot].deferred.push_back(fn);
}

void GFXVulkanDevice::deferDestroyBuffer(VkBuffer buffer, VmaAllocation allocation)
{
   if (!buffer)
      return;
   VmaAllocator allocator = mAllocator;
   deferDestroy([allocator, buffer, allocation]() { vmaDestroyBuffer(allocator, buffer, allocation); });
}

bool GFXVulkanDevice::beginSceneInternal()
{
   mCanCurrentlyRender = true;
   return mCanCurrentlyRender;
}

void GFXVulkanDevice::endSceneInternal()
{
   mCanCurrentlyRender = false;
}

//-----------------------------------------------------------------------------
// Render targets and the rendering scope
//-----------------------------------------------------------------------------

GFXWindowTarget* GFXVulkanDevice::allocWindowTarget(PlatformWindow* window)
{
   AssertFatal(window, "GFXVulkanDevice::allocWindowTarget - no window provided!");

   VkSurfaceKHR surface;
   if (!mInitialized)
   {
      init(window->getVideoMode(), window);
      surface = mInitSurface;
      mInitSurface = VK_NULL_HANDLE;
   }
   else
   {
      surface = _createSurface(window);
      VkBool32 canPresent = VK_FALSE;
      if (surface)
         vkGetPhysicalDeviceSurfaceSupportKHR(mPhysicalDevice, mQueueFamily, surface, &canPresent);
      if (!canPresent)
         Con::errorf("Vulkan: the device's queue cannot present to this window");
   }

   GFXVulkanWindowTarget* target = new GFXVulkanWindowTarget(this, window, surface);
   target->registerResourceWithDevice(this);
   mWindowTargets.push_back(target);
   return target;
}

GFXTextureTarget* GFXVulkanDevice::allocRenderToTextureTarget(bool genMips)
{
   GFXVulkanTextureTarget* target = new GFXVulkanTextureTarget(genMips);
   target->registerResourceWithDevice(this);
   return target;
}

void GFXVulkanDevice::_updateRenderTargets()
{
   if (mRTDirty || (mCurrentRT && mCurrentRT->isPendingState()))
   {
      if (mRTDeactivate)
      {
         mRTDeactivate->deactivate();
         mRTDeactivate = NULL;
      }

      mDeviceStatistics.mRenderTargetChanges++;
      mCurrentRT->activate();
      mRTDirty = false;

      if (mRenderingTarget && mRenderingTarget != mCurrentRT.getPointer())
         endRendering();
   }

   // The viewport is applied with each draw.
   mViewportDirty = false;
}

void GFXVulkanDevice::onWindowTargetReset(GFXVulkanWindowTarget* target)
{
   if (mRenderingTarget == target)
      endRendering();
}

void GFXVulkanDevice::endRendering()
{
   if (!mRenderingTarget)
      return;
   vkCmdEndRendering(mFrames[mFrameSlot].commandBuffer);
   mRenderingTarget = NULL;
}

bool GFXVulkanDevice::_beginRendering()
{
   // Texture targets are M3.
   GFXVulkanWindowTarget* target = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer());
   if (!target)
      return false;
   if (mRenderingTarget == target)
      return true;

   endRendering();
   if (!target->acquireImage())
      return false;

   VkCommandBuffer cmd = getCommandBuffer();
   target->transitionForRendering(cmd);

   VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
   color.imageView = target->getColorView();
   color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
   color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
   color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

   VkRenderingAttachmentInfo depth = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
   depth.imageView = target->getDepthView();
   depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
   depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
   depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

   VkRenderingInfo info = { VK_STRUCTURE_TYPE_RENDERING_INFO };
   info.renderArea.extent = target->getExtent();
   info.layerCount = 1;
   info.colorAttachmentCount = 1;
   info.pColorAttachments = &color;
   if (depth.imageView)
   {
      info.pDepthAttachment = &depth;
      if (_formatHasStencil(target->getDepthFormat()))
         info.pStencilAttachment = &depth;
   }
   vkCmdBeginRendering(cmd, &info);

   mRenderingTarget = target;
   return true;
}

bool GFXVulkanDevice::_formatHasStencil(VkFormat format)
{
   return format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
          format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_S8_UINT;
}

void GFXVulkanDevice::clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil)
{
   _updateRenderTargets();
   if (!_beginRendering())
      return;

   // Like D3D11's Clear*View, the whole target, not just the viewport.
   VkClearAttachment attachments[2];
   U32 count = 0;
   if (flags & GFXClearTarget)
   {
      VkClearAttachment& a = attachments[count++];
      a.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      a.colorAttachment = 0;
      a.clearValue.color.float32[0] = color.red;
      a.clearValue.color.float32[1] = color.green;
      a.clearValue.color.float32[2] = color.blue;
      a.clearValue.color.float32[3] = color.alpha;
   }

   VkImageAspectFlags depthAspect = 0;
   if (mRenderingTarget->getDepthView())
   {
      if (flags & GFXClearZBuffer)
         depthAspect |= VK_IMAGE_ASPECT_DEPTH_BIT;
      if ((flags & GFXClearStencil) && _formatHasStencil(mRenderingTarget->getDepthFormat()))
         depthAspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
   }
   if (depthAspect)
   {
      VkClearAttachment& a = attachments[count++];
      a.aspectMask = depthAspect;
      a.colorAttachment = 0;
      a.clearValue.depthStencil.depth = z;
      a.clearValue.depthStencil.stencil = stencil;
   }
   if (!count)
      return;

   VkClearRect rect = {};
   rect.rect.extent = mRenderingTarget->getExtent();
   rect.layerCount = 1;
   vkCmdClearAttachments(getCommandBuffer(), count, attachments, 1, &rect);
}

void GFXVulkanDevice::clearColorAttachment(const U32 attachment, const LinearColorF& color)
{
   if (attachment == 0)
      clear(GFXClearTarget, color, 1.0f, 0);
}

void GFXVulkanDevice::setClipRect(const RectI& inRect)
{
   // Same as the D3D11 device: transform by the view matrix (tiled
   // screenshots), clip to the target, then set an orthographic projection
   // and the viewport for GUI drawing.
   Point3F pos(inRect.point.x, inRect.point.y, 0.0f);
   Point3F extent(inRect.extent.x, inRect.extent.y, 0.0f);
   getViewMatrix().mulP(pos);
   getViewMatrix().mulV(extent);
   RectI rect(pos.x, pos.y, extent.x, extent.y);

   Point2I size = mCurrentRT->getSize();
   RectI maxRect(Point2I(0, 0), size);
   rect.intersect(maxRect);

   mClipRect = rect;

   F32 l = F32(mClipRect.point.x);
   F32 r = F32(mClipRect.point.x + mClipRect.extent.x);
   F32 b = F32(mClipRect.point.y + mClipRect.extent.y);
   F32 t = F32(mClipRect.point.y);

   MatrixF proj(true);
   Point4F pt;
   pt.set(2.0f / (r - l), 0.0f, 0.0f, 0.0f);
   proj.setColumn(0, pt);
   pt.set(0.0f, 2.0f / (t - b), 0.0f, 0.0f);
   proj.setColumn(1, pt);
   pt.set(0.0f, 0.0f, 1.0f, 0.0f);
   proj.setColumn(2, pt);
   pt.set((l + r) / (l - r), (t + b) / (b - t), 1.0f, 1.0f);
   proj.setColumn(3, pt);
   setProjectionMatrix(proj);

   MatrixF world(true);
   setWorldMatrix(world);

   setViewport(mClipRect);
}


//-----------------------------------------------------------------------------
// State tracker
//-----------------------------------------------------------------------------

void GFXVulkanDevice::setStateBlockInternal(GFXStateBlock* block, bool force)
{
   mCurrentVkState = static_cast<GFXVulkanStateBlock*>(block);
}

void GFXVulkanDevice::setShaderConstBufferInternal(GFXShaderConstBuffer* buffer)
{
   mCurrentConstBuffer = static_cast<GFXVulkanShaderConstBuffer*>(buffer);
}

void GFXVulkanDevice::setTextureInternal(U32 textureUnit, const GFXTextureObject* texture)
{
   if (textureUnit >= MaxTextureUnits)
      return;
   GFXVulkanTextureObject* tex = static_cast<GFXVulkanTextureObject*>(const_cast<GFXTextureObject*>(texture));
   mUnitImages[textureUnit] = tex ? &tex->getImage() : NULL;
}

void GFXVulkanDevice::setTextureUnit(U32 unit, GFXVulkanImage* image)
{
   if (unit < MaxTextureUnits)
      mUnitImages[unit] = image;
}

void GFXVulkanDevice::setVertexDecl(const GFXVertexDecl* decl)
{
   mCurrentDecl = static_cast<const GFXVulkanVertexDecl*>(decl);
}

void GFXVulkanDevice::setVertexStream(U32 stream, GFXVertexBuffer* buffer)
{
   // Read from mCurrentVertexBuffer at draw time.
}

void GFXVulkanDevice::setVertexStreamFrequency(U32 stream, U32 frequency)
{
   if (stream == 0)
      mDrawInstances = frequency;
}

void GFXVulkanDevice::setShader(GFXShader* shader, bool force)
{
   if (shader)
      mCurrentShader = shader;
   else
      setupGenericShaders();
}

GFXShader* GFXVulkanDevice::createShader()
{
   GFXVulkanShader* shader = new GFXVulkanShader();
   shader->registerResourceWithDevice(this);
   return shader;
}

void GFXVulkanDevice::setupGenericShaders(GenericShaderType type)
{
   AssertFatal(type != GSTargetRestore, "");

   // The same fixed-function shaders as the D3D11 device.
   if (mGenericShader[GSColor] == NULL)
   {
      static const char* files[][2] = {
         { "/fixedFunction/colorV.hlsl", "/fixedFunction/colorP.hlsl" },                     // GSColor
         { "/fixedFunction/modColorTextureV.hlsl", "/fixedFunction/modColorTextureP.hlsl" }, // GSModColorTexture
         { "/fixedFunction/addColorTextureV.hlsl", "/fixedFunction/addColorTextureP.hlsl" }, // GSAddColorTexture
         { "/fixedFunction/textureV.hlsl", "/fixedFunction/textureP.hlsl" },                 // GSTexture
      };
      const GenericShaderType types[] = { GSColor, GSModColorTexture, GSAddColorTexture, GSTexture };

      for (U32 i = 0; i < 4; i++)
      {
         ShaderData* shaderData = new ShaderData();
         shaderData->setField("DXVertexShaderFile", ShaderGen::smCommonShaderPath + String(files[i][0]));
         shaderData->setField("DXPixelShaderFile", ShaderGen::smCommonShaderPath + String(files[i][1]));
         shaderData->setField("pixVersion", "5.0");
         shaderData->registerObject();
         mGenericShader[types[i]] = shaderData->getShader();
         if (mGenericShader[types[i]])
         {
            mGenericShaderBuffer[types[i]] = mGenericShader[types[i]]->allocConstBuffer();
            mModelViewProjSC[types[i]] = mGenericShader[types[i]]->getShaderConstHandle("$modelView");
         }
         Sim::getRootGroup()->addObject(shaderData);
      }

      mViewportDirty = true;
      _updateRenderTargets();
   }

   if (!mGenericShader[type])
      return;

   MatrixF tempMatrix = mProjectionMatrix * mViewMatrix * mWorldMatrix[mWorldStackSize];
   mGenericShaderBuffer[type]->setSafe(mModelViewProjSC[type], tempMatrix);

   setShader(mGenericShader[type]);
   setShaderConstBuffer(mGenericShaderBuffer[type]);
}

//-----------------------------------------------------------------------------
// Pipelines
//-----------------------------------------------------------------------------

static U64 fnv1a(U64 hash, const void* data, U32 size)
{
   const U8* bytes = (const U8*)data;
   for (U32 i = 0; i < size; i++)
   {
      hash ^= bytes[i];
      hash *= 1099511628211ULL;
   }
   return hash;
}

static U32 topologyClass(GFXPrimitiveType type)
{
   switch (type)
   {
   case GFXPointList:   return 0;
   case GFXLineList:
   case GFXLineStrip:   return 1;
   default:             return 2;
   }
}

static VkPrimitiveTopology toVkTopology(GFXPrimitiveType type)
{
   switch (type)
   {
   case GFXPointList:     return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
   case GFXLineList:      return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
   case GFXLineStrip:     return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
   case GFXTriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
   default:               return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
   }
}

static const VkBlendFactor kBlendFactors[GFXBlend_COUNT] = {
   VK_BLEND_FACTOR_ZERO,                 // GFXBlendZero
   VK_BLEND_FACTOR_ONE,                  // GFXBlendOne
   VK_BLEND_FACTOR_SRC_COLOR,            // GFXBlendSrcColor
   VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,  // GFXBlendInvSrcColor
   VK_BLEND_FACTOR_SRC_ALPHA,            // GFXBlendSrcAlpha
   VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,  // GFXBlendInvSrcAlpha
   VK_BLEND_FACTOR_DST_ALPHA,            // GFXBlendDestAlpha
   VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,  // GFXBlendInvDestAlpha
   VK_BLEND_FACTOR_DST_COLOR,            // GFXBlendDestColor
   VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,  // GFXBlendInvDestColor
   VK_BLEND_FACTOR_SRC_ALPHA_SATURATE,   // GFXBlendSrcAlphaSat
};

/// Alpha blend factors: colour factors read their alpha (as D3D11 maps them).
static VkBlendFactor alphaFactor(GFXBlend blend)
{
   switch (blend)
   {
   case GFXBlendSrcColor:     return VK_BLEND_FACTOR_SRC_ALPHA;
   case GFXBlendInvSrcColor:  return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
   case GFXBlendDestColor:    return VK_BLEND_FACTOR_DST_ALPHA;
   case GFXBlendInvDestColor: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
   case GFXBlendSrcAlphaSat:  return VK_BLEND_FACTOR_ONE;
   default:                   return kBlendFactors[blend];
   }
}

static const VkBlendOp kBlendOps[GFXBlendOp_COUNT] = {
   VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX,
};

static const VkCompareOp kCompareOps[GFXCmp_COUNT] = {
   VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL,
   VK_COMPARE_OP_GREATER, VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_ALWAYS,
};

static const VkStencilOp kStencilOps[GFXStencilOp_COUNT] = {
   VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INCREMENT_AND_CLAMP,
   VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_INVERT, VK_STENCIL_OP_INCREMENT_AND_WRAP,
   VK_STENCIL_OP_DECREMENT_AND_WRAP,
};

VkPipeline GFXVulkanDevice::_getPipeline(GFXPrimitiveType primType, bool& outUsesDummyStream)
{
   GFXVulkanShader* shader = static_cast<GFXVulkanShader*>(mCurrentShader.getPointer());

   U64 key = 14695981039346656037ULL;
   const U32 shaderId = shader->getPipelineId();
   const U64 stateHash = mCurrentVkState->getPipelineHash();
   const U32 declId = mCurrentDecl->id;
   const VkFormat colorFormat = mRenderingTarget->getColorFormat();
   const VkFormat depthFormat = mRenderingTarget->getDepthView() ? mRenderingTarget->getDepthFormat() : VK_FORMAT_UNDEFINED;
   const U32 topo = topologyClass(primType);
   key = fnv1a(key, &shaderId, sizeof(shaderId));
   key = fnv1a(key, &stateHash, sizeof(stateHash));
   key = fnv1a(key, &declId, sizeof(declId));
   key = fnv1a(key, &colorFormat, sizeof(colorFormat));
   key = fnv1a(key, &depthFormat, sizeof(depthFormat));
   key = fnv1a(key, &topo, sizeof(topo));

   Map<U64, PipelineEntry>::Iterator it = mPipelines.find(key);
   if (it != mPipelines.end())
   {
      outUsesDummyStream = it->value.usesDummyStream;
      return it->value.pipeline;
   }

   PipelineEntry entry;
   entry.pipeline = _createPipeline(primType, entry.usesDummyStream);
   entry.shaderId = shaderId;
   // Cache failures too, so a broken combination isn't rebuilt every draw.
   mPipelines.insert(key, entry);
   outUsesDummyStream = entry.usesDummyStream;
   return entry.pipeline;
}

VkPipeline GFXVulkanDevice::_createPipeline(GFXPrimitiveType primType, bool& outUsesDummyStream)
{
   GFXVulkanShader* shader = static_cast<GFXVulkanShader*>(mCurrentShader.getPointer());
   const GFXStateBlockDesc& desc = mCurrentVkState->getDesc();
   const GFXVulkanVertexDecl* decl = mCurrentDecl;
   outUsesDummyStream = false;

   // Stages
   VkPipelineShaderStageCreateInfo stages[3];
   U32 stageCount = 0;
   const GFXVulkanShader::Stage stageIds[] = { GFXVulkanShader::StageVertex, GFXVulkanShader::StagePixel,
                                               GFXVulkanShader::StageGeometry };
   const VkShaderStageFlagBits stageBits[] = { VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT,
                                               VK_SHADER_STAGE_GEOMETRY_BIT };
   for (U32 i = 0; i < 3; i++)
   {
      VkShaderModule module = shader->getModule(stageIds[i]);
      if (!module)
         continue;
      VkPipelineShaderStageCreateInfo& s = stages[stageCount++];
      s = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
      s.stage = stageBits[i];
      s.module = module;
      s.pName = "main";
   }

   // Vertex input: shader inputs are matched to the format's elements by
   // semantic, as D3D11's input layouts are.
   VkVertexInputBindingDescription bindings[GFXDevice::VERTEX_STREAM_COUNT + 1];
   U32 bindingCount = 0;
   for (U32 s = 0; s < GFXDevice::VERTEX_STREAM_COUNT; s++)
   {
      if (!(decl->streamMask & (1 << s)))
         continue;
      VkVertexInputBindingDescription& b = bindings[bindingCount++];
      b.binding = s;
      b.stride = 0; // dynamic
      b.inputRate = (decl->instancing && s == 1) ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
   }

   Vector<VkVertexInputAttributeDescription> attributes;
   const Vector<GFXVulkanShader::VertexInput>& inputs = shader->getVertexInputs();
   for (U32 i = 0; i < inputs.size(); i++)
   {
      const GFXVulkanShader::VertexInput& input = inputs[i];
      VkVertexInputAttributeDescription attr;
      attr.location = input.location;

      const GFXVulkanVertexDecl::Element* match = NULL;
      for (U32 e = 0; e < decl->elements.size() && !match; e++)
      {
         const GFXVulkanVertexDecl::Element& el = decl->elements[e];
         if (el.index == input.index && el.semantic.equal(input.semantic, String::NoCase))
            match = &el;
      }

      if (match)
      {
         attr.binding = match->stream;
         attr.format = match->format;
         attr.offset = match->offset;
      }
      else
      {
         // D3D11 reads zero for inputs the layout doesn't supply.
         attr.binding = kDummyVertexBinding;
         attr.format = input.isInteger ? VK_FORMAT_R32G32B32A32_UINT : VK_FORMAT_R32G32B32A32_SFLOAT;
         attr.offset = 0;
         outUsesDummyStream = true;
      }
      attributes.push_back(attr);
   }
   if (outUsesDummyStream)
   {
      VkVertexInputBindingDescription& b = bindings[bindingCount++];
      b.binding = kDummyVertexBinding;
      b.stride = 0;
      b.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
   }

   VkPipelineVertexInputStateCreateInfo vertexInput = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
   vertexInput.vertexBindingDescriptionCount = bindingCount;
   vertexInput.pVertexBindingDescriptions = bindings;
   vertexInput.vertexAttributeDescriptionCount = attributes.size();
   vertexInput.pVertexAttributeDescriptions = attributes.address();

   VkPipelineInputAssemblyStateCreateInfo inputAssembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
   inputAssembly.topology = toVkTopology(primType);

   VkPipelineViewportStateCreateInfo viewport = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
   viewport.viewportCount = 1;
   viewport.scissorCount = 1;

   // Rasterizer. The negative-height viewport keeps D3D's winding, so
   // clockwise is front facing and GFXCullCW culls front faces, as D3D11.
   VkPipelineRasterizationStateCreateInfo raster = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
   raster.polygonMode = VK_POLYGON_MODE_FILL;
   if (mFeatures.fillModeNonSolid)
   {
      if (desc.fillMode == GFXFillWireframe)
         raster.polygonMode = VK_POLYGON_MODE_LINE;
      else if (desc.fillMode == GFXFillPoint)
         raster.polygonMode = VK_POLYGON_MODE_POINT;
   }
   raster.cullMode = desc.cullMode == GFXCullCW ? VK_CULL_MODE_FRONT_BIT :
                     desc.cullMode == GFXCullCCW ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
   raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
   // D3D11 turns depth clipping off when the depth test is off.
   raster.depthClampEnable = (!desc.zEnable && mFeatures.depthClamp) ? VK_TRUE : VK_FALSE;
   if (desc.zBias != 0.0f || desc.zSlopeBias != 0.0f)
   {
      raster.depthBiasEnable = VK_TRUE;
      raster.depthBiasConstantFactor = F32(S32(desc.zBias * F32((1 << 24) - 1)));
      raster.depthBiasSlopeFactor = desc.zSlopeBias;
   }
   raster.lineWidth = 1.0f;

   VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
   multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

   VkPipelineDepthStencilStateCreateInfo depthStencil = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
   const bool hasDepth = mRenderingTarget->getDepthView() != VK_NULL_HANDLE;
   depthStencil.depthTestEnable = (hasDepth && desc.zEnable) ? VK_TRUE : VK_FALSE;
   depthStencil.depthWriteEnable = (hasDepth && desc.zEnable && desc.zWriteEnable) ? VK_TRUE : VK_FALSE;
   depthStencil.depthCompareOp = kCompareOps[desc.zFunc];
   if (hasDepth && desc.stencilEnable && _formatHasStencil(mRenderingTarget->getDepthFormat()))
   {
      depthStencil.stencilTestEnable = VK_TRUE;
      VkStencilOpState& s = depthStencil.front;
      s.failOp = kStencilOps[desc.stencilFailOp];
      s.passOp = kStencilOps[desc.stencilPassOp];
      s.depthFailOp = kStencilOps[desc.stencilZFailOp];
      s.compareOp = kCompareOps[desc.stencilFunc];
      s.compareMask = desc.stencilMask;
      s.writeMask = desc.stencilWriteMask;
      s.reference = desc.stencilRef;
      depthStencil.back = s;
   }

   VkPipelineColorBlendAttachmentState blend = {};
   if (desc.blendEnable)
   {
      blend.blendEnable = VK_TRUE;
      blend.srcColorBlendFactor = kBlendFactors[desc.blendSrc];
      blend.dstColorBlendFactor = kBlendFactors[desc.blendDest];
      blend.colorBlendOp = kBlendOps[desc.blendOp];
      if (desc.separateAlphaBlendEnable)
      {
         blend.srcAlphaBlendFactor = alphaFactor(desc.separateAlphaBlendSrc);
         blend.dstAlphaBlendFactor = alphaFactor(desc.separateAlphaBlendDest);
         blend.alphaBlendOp = kBlendOps[desc.separateAlphaBlendOp];
      }
      else
      {
         blend.srcAlphaBlendFactor = alphaFactor(desc.blendSrc);
         blend.dstAlphaBlendFactor = alphaFactor(desc.blendDest);
         blend.alphaBlendOp = blend.colorBlendOp;
      }
   }
   blend.colorWriteMask = (desc.colorWriteRed ? VK_COLOR_COMPONENT_R_BIT : 0) |
                          (desc.colorWriteGreen ? VK_COLOR_COMPONENT_G_BIT : 0) |
                          (desc.colorWriteBlue ? VK_COLOR_COMPONENT_B_BIT : 0) |
                          (desc.colorWriteAlpha ? VK_COLOR_COMPONENT_A_BIT : 0);

   VkPipelineColorBlendStateCreateInfo colorBlend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
   colorBlend.attachmentCount = 1;
   colorBlend.pAttachments = &blend;

   const VkDynamicState dynamicStates[] = {
      VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
      VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
   };
   VkPipelineDynamicStateCreateInfo dynamic = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
   dynamic.dynamicStateCount = sizeof(dynamicStates) / sizeof(dynamicStates[0]);
   dynamic.pDynamicStates = dynamicStates;

   const VkFormat colorFormat = mRenderingTarget->getColorFormat();
   VkPipelineRenderingCreateInfo rendering = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
   rendering.colorAttachmentCount = 1;
   rendering.pColorAttachmentFormats = &colorFormat;
   if (hasDepth)
   {
      rendering.depthAttachmentFormat = mRenderingTarget->getDepthFormat();
      if (_formatHasStencil(rendering.depthAttachmentFormat))
         rendering.stencilAttachmentFormat = rendering.depthAttachmentFormat;
   }

   VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
   info.pNext = &rendering;
   info.stageCount = stageCount;
   info.pStages = stages;
   info.pVertexInputState = &vertexInput;
   info.pInputAssemblyState = &inputAssembly;
   info.pViewportState = &viewport;
   info.pRasterizationState = &raster;
   info.pMultisampleState = &multisample;
   info.pDepthStencilState = &depthStencil;
   info.pColorBlendState = &colorBlend;
   info.pDynamicState = &dynamic;
   info.layout = shader->getPipelineLayout();

   VkPipeline pipeline = VK_NULL_HANDLE;
   if (!VK_CHECK(vkCreateGraphicsPipelines(mDevice, mPipelineCache, 1, &info, NULL, &pipeline)))
   {
      Con::errorf("Vulkan: could not create a pipeline for %s", shader->getVertexShaderFile().c_str());
      return VK_NULL_HANDLE;
   }
   return pipeline;
}

void GFXVulkanDevice::releaseShaderPipelines(U32 pipelineId)
{
   Vector<U64> keys;
   for (Map<U64, PipelineEntry>::Iterator i = mPipelines.begin(); i != mPipelines.end(); ++i)
   {
      if (i->value.shaderId != pipelineId)
         continue;
      keys.push_back(i->key);
      VkPipeline pipeline = i->value.pipeline;
      if (pipeline)
      {
         VkDevice device = mDevice;
         deferDestroy([device, pipeline]() { vkDestroyPipeline(device, pipeline, NULL); });
      }
      if (mBoundPipeline == pipeline)
         mBoundPipeline = VK_NULL_HANDLE;
   }
   for (U32 i = 0; i < keys.size(); i++)
      mPipelines.erase(keys[i]);
}

//-----------------------------------------------------------------------------
// Draws
//-----------------------------------------------------------------------------

static U32 primCountToIndexCount(GFXPrimitiveType primType, U32 primitiveCount)
{
   switch (primType)
   {
   case GFXPointList:     return primitiveCount;
   case GFXLineList:      return primitiveCount * 2;
   case GFXLineStrip:     return primitiveCount + 1;
   case GFXTriangleList:  return primitiveCount * 3;
   case GFXTriangleStrip: return primitiveCount + 2;
   default:               return 0;
   }
}

bool GFXVulkanDevice::_prepareDraw(GFXPrimitiveType primType)
{
   if (mStateDirty)
      updateStates();
   if (mCurrentShaderConstBuffer)
      setShaderConstBufferInternal(mCurrentShaderConstBuffer);

   GFXVulkanShader* shader = static_cast<GFXVulkanShader*>(mCurrentShader.getPointer());
   if (!shader || !shader->isValid() || !mCurrentDecl || !mCurrentVkState)
      return false;

   // Vertex streams first: making dynamic data current may record copies.
   VkBuffer buffers[GFXDevice::VERTEX_STREAM_COUNT + 1];
   VkDeviceSize offsets[GFXDevice::VERTEX_STREAM_COUNT + 1];
   VkDeviceSize strides[GFXDevice::VERTEX_STREAM_COUNT + 1];
   U32 bindingCount = 0;
   for (U32 s = 0; s < GFXDevice::VERTEX_STREAM_COUNT; s++)
   {
      if (!(mCurrentDecl->streamMask & (1 << s)))
         continue;
      GFXVulkanVertexBuffer* vb = static_cast<GFXVulkanVertexBuffer*>(mCurrentVertexBuffer[s].getPointer());
      if (!vb || !vb->getBinding(buffers[bindingCount], offsets[bindingCount]))
         return false;
      strides[bindingCount] = vb->mVertexSize;
      bindingCount++;
   }

   if (!_beginRendering())
      return false;
   VkCommandBuffer cmd = getCommandBuffer();

   bool usesDummy = false;
   VkPipeline pipeline = _getPipeline(primType, usesDummy);
   if (!pipeline)
      return false;
   if (pipeline != mBoundPipeline)
   {
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      mBoundPipeline = pipeline;
   }

   // Bindings are numbered by stream, so bind each one on its own.
   U32 b = 0;
   for (U32 s = 0; s < GFXDevice::VERTEX_STREAM_COUNT; s++)
   {
      if (!(mCurrentDecl->streamMask & (1 << s)))
         continue;
      vkCmdBindVertexBuffers2(cmd, s, 1, &buffers[b], &offsets[b], NULL, &strides[b]);
      b++;
   }
   if (usesDummy)
   {
      const VkDeviceSize zero = 0;
      vkCmdBindVertexBuffers2(cmd, kDummyVertexBinding, 1, &mDummyVertexBuffer, &zero, NULL, &zero);
   }

   // Viewport: flipped so clip space is the same as D3D's.
   if (!mViewportBound || mBoundViewport != mViewport)
   {
      VkViewport vp;
      vp.x = F32(mViewport.point.x);
      vp.y = F32(mViewport.point.y + mViewport.extent.y);
      vp.width = F32(getMax(mViewport.extent.x, 1));
      vp.height = -F32(getMax(mViewport.extent.y, 1));
      vp.minDepth = 0.0f;
      vp.maxDepth = 1.0f;
      vkCmdSetViewport(cmd, 0, 1, &vp);

      // D3D11 runs without a scissor test.
      VkRect2D scissor = {};
      scissor.extent = mRenderingTarget->getExtent();
      vkCmdSetScissor(cmd, 0, 1, &scissor);

      mBoundViewport = mViewport;
      mViewportBound = true;
   }

   vkCmdSetPrimitiveTopology(cmd, toVkTopology(primType));

   const GFXStateBlockDesc& desc = mCurrentVkState->getDesc();
   if (desc.stencilEnable && desc.stencilRef != mBoundStencilRef)
   {
      vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, desc.stencilRef);
      mBoundStencilRef = desc.stencilRef;
   }
   else if (mBoundStencilRef == U32_MAX)
   {
      vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
      mBoundStencilRef = 0;
   }

   shader->bindResources(cmd, mCurrentConstBuffer, mUnitImages, &desc);
   return true;
}

void GFXVulkanDevice::drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount)
{
   if (!_prepareDraw(primType))
      return;

   const U32 instances = mDrawInstances ? mDrawInstances : 1;
   vkCmdDraw(getCommandBuffer(), primCountToIndexCount(primType, primitiveCount), instances, vertexStart, 0);

   mDeviceStatistics.mDrawCalls++;
   if (mVertexBufferFrequency[0] > 1)
      mDeviceStatistics.mPolyCount += primitiveCount * mVertexBufferFrequency[0];
   else
      mDeviceStatistics.mPolyCount += primitiveCount;
}

void GFXVulkanDevice::drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                                           U32 startIndex, U32 primitiveCount)
{
   GFXVulkanPrimitiveBuffer* pb = static_cast<GFXVulkanPrimitiveBuffer*>(mCurrentPrimitiveBuffer.getPointer());
   AssertFatal(pb, "GFXVulkanDevice::drawIndexedPrimitive - no index buffer set");
   if (!pb)
      return;

   VkBuffer indexBuffer;
   VkDeviceSize indexOffset;
   if (!pb->getBinding(indexBuffer, indexOffset))
      return;
   if (!_prepareDraw(primType))
      return;

   VkCommandBuffer cmd = getCommandBuffer();
   vkCmdBindIndexBuffer(cmd, indexBuffer, indexOffset, VK_INDEX_TYPE_UINT16);

   const U32 instances = mDrawInstances ? mDrawInstances : 1;
   vkCmdDrawIndexed(cmd, primCountToIndexCount(primType, primitiveCount), instances, startIndex, startVertex, 0);

   mDeviceStatistics.mDrawCalls++;
   if (mVertexBufferFrequency[0] > 1)
      mDeviceStatistics.mPolyCount += primitiveCount * mVertexBufferFrequency[0];
   else
      mDeviceStatistics.mPolyCount += primitiveCount;
}

//-----------------------------------------------------------------------------
// Samplers
//-----------------------------------------------------------------------------

VkSampler GFXVulkanDevice::getSampler(const GFXSamplerStateDesc& desc)
{
   const U32 key = CRC::calculateCRC(&desc, sizeof(desc));
   Map<U32, VkSampler>::Iterator it = mSamplers.find(key);
   if (it != mSamplers.end())
      return it->value;

   auto filter = [](GFXTextureFilterType f) {
      return (f == GFXTextureFilterPoint || f == GFXTextureFilterNone) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
   };
   auto address = [this](GFXTextureAddressMode m) {
      switch (m)
      {
      case GFXAddressMirror:     return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
      case GFXAddressClamp:      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
      case GFXAddressBorder:     return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
      case GFXAddressMirrorOnce: return mSamplerMirrorClamp ? VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE
                                                            : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
      default:                   return VK_SAMPLER_ADDRESS_MODE_REPEAT;
      }
   };

   VkSamplerCreateInfo info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
   info.magFilter = filter(desc.magFilter);
   info.minFilter = filter(desc.minFilter);
   info.mipmapMode = (desc.mipFilter == GFXTextureFilterPoint || desc.mipFilter == GFXTextureFilterNone)
                     ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
   info.addressModeU = address(desc.addressModeU);
   info.addressModeV = address(desc.addressModeV);
   info.addressModeW = address(desc.addressModeW);
   info.mipLodBias = desc.mipLODBias;
   const bool aniso = desc.magFilter == GFXTextureFilterAnisotropic || desc.minFilter == GFXTextureFilterAnisotropic ||
                      desc.mipFilter == GFXTextureFilterAnisotropic;
   if (aniso && mFeatures.samplerAnisotropy)
   {
      info.anisotropyEnable = VK_TRUE;
      info.maxAnisotropy = mClampF(F32(getMax(desc.maxAnisotropy, 1U)), 1.0f, mDeviceProperties.limits.maxSamplerAnisotropy);
      info.magFilter = VK_FILTER_LINEAR;
      info.minFilter = VK_FILTER_LINEAR;
      info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
   }
   if (desc.samplerFunc != GFXCmpNever)
   {
      info.compareEnable = VK_TRUE;
      info.compareOp = kCompareOps[desc.samplerFunc];
   }
   info.minLod = 0.0f;
   // A mip filter of None samples only the top level, as in D3D11.
   info.maxLod = desc.mipFilter == GFXTextureFilterNone ? 0.25f : VK_LOD_CLAMP_NONE;

   // Vulkan has only fixed border colours; pick the closest.
   const ColorI& c = desc.borderColor;
   if (c.alpha < 128)
      info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
   else if (U32(c.red) + c.green + c.blue >= 384)
      info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
   else
      info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;

   VkSampler sampler = VK_NULL_HANDLE;
   VK_CHECK(vkCreateSampler(mDevice, &info, NULL, &sampler));
   mSamplers.insert(key, sampler);
   return sampler;
}

//-----------------------------------------------------------------------------
// Resource factories
//-----------------------------------------------------------------------------

GFXFormat GFXVulkanDevice::selectSupportedFormat(GFXTextureProfile* profile, const Vector<GFXFormat>& formats,
                                                 bool texture, bool mustblend, bool mustfilter)
{
   for (U32 i = 0; i < formats.size(); i++)
   {
      const GFXVulkanFormatInfo& info = GFXVulkanGetFormat(formats[i]);
      if (info.format == VK_FORMAT_UNDEFINED)
         continue;
      VkFormatProperties props;
      vkGetPhysicalDeviceFormatProperties(mPhysicalDevice, info.format, &props);
      const VkFormatFeatureFlags f = props.optimalTilingFeatures;
      if (texture && !(f & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
         continue;
      if (mustfilter && !(f & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
         continue;
      if (mustblend && !(f & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT))
         continue;
      return formats[i];
   }
   return GFXFormatR8G8B8A8;
}

GFXCubemap* GFXVulkanDevice::createCubemap()
{
   GFXVulkanCubemap* cube = new GFXVulkanCubemap();
   cube->registerResourceWithDevice(this);
   return cube;
}

GFXCubemapArray* GFXVulkanDevice::createCubemapArray()
{
   GFXVulkanCubemapArray* cubeArray = new GFXVulkanCubemapArray();
   cubeArray->registerResourceWithDevice(this);
   return cubeArray;
}

GFXTextureArray* GFXVulkanDevice::createTextureArray()
{
   GFXVulkanTextureArray* textureArray = new GFXVulkanTextureArray();
   textureArray->registerResourceWithDevice(this);
   return textureArray;
}

GFXStateBlockRef GFXVulkanDevice::createStateBlockInternal(const GFXStateBlockDesc& desc)
{
   return GFXStateBlockRef(new GFXVulkanStateBlock(desc));
}

GFXVertexBuffer* GFXVulkanDevice::allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                                    GFXBufferType bufferType, void* data)
{
   GFXVulkanVertexBuffer* buffer = new GFXVulkanVertexBuffer(this, numVerts, vertexFormat, vertSize, bufferType);
   buffer->registerResourceWithDevice(this);
   if (data)
   {
      void* dest;
      buffer->lock(0, numVerts, &dest);
      dMemcpy(dest, data, vertSize * numVerts);
      buffer->unlock();
   }
   return buffer;
}

GFXPrimitiveBuffer* GFXVulkanDevice::allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives, GFXBufferType bufferType,
                                                          void* data)
{
   GFXVulkanPrimitiveBuffer* buffer = new GFXVulkanPrimitiveBuffer(this, numIndices, numPrimitives, bufferType);
   buffer->registerResourceWithDevice(this);
   if (data)
   {
      void* dest;
      buffer->lock(0, numIndices, &dest);
      dMemcpy(dest, data, sizeof(U16) * numIndices);
      buffer->unlock();
   }
   return buffer;
}

GFXVertexDecl* GFXVulkanDevice::allocVertexDecl(const GFXVertexFormat* vertexFormat)
{
   const String& description = vertexFormat->getDescription();
   Map<String, GFXVulkanVertexDecl*>::Iterator it = mVertexDeclMap.find(description);
   if (it != mVertexDeclMap.end())
      return it->value;

   static U32 sNextDeclId = 1;
   GFXVulkanVertexDecl* decl = new GFXVulkanVertexDecl();
   decl->id = sNextDeclId++;
   decl->instancing = vertexFormat->hasInstancing();

   U32 streamOffsets[GFXDevice::VERTEX_STREAM_COUNT] = {};
   for (U32 i = 0; i < vertexFormat->getElementCount(); i++)
   {
      const GFXVertexElement& element = vertexFormat->getElement(i);
      GFXVulkanVertexDecl::Element el;
      el.stream = element.getStreamIndex();
      el.offset = streamOffsets[el.stream];
      el.format = GFXVulkanGetDeclFormat(element.getType());
      streamOffsets[el.stream] += element.getSizeInBytes();
      decl->streamMask |= 1 << el.stream;

      // Semantic names and indices as the D3D11 device gives them.
      el.index = 0;
      if (element.isSemantic(GFXSemantic::POSITION))
         el.semantic = "POSITION";
      else if (element.isSemantic(GFXSemantic::NORMAL))
         el.semantic = "NORMAL";
      else if (element.isSemantic(GFXSemantic::COLOR))
         el.semantic = "COLOR";
      else if (element.isSemantic(GFXSemantic::TANGENT))
         el.semantic = "TANGENT";
      else if (element.isSemantic(GFXSemantic::BINORMAL))
         el.semantic = "BINORMAL";
      else if (element.isSemantic(GFXSemantic::BLENDWEIGHT))
      {
         el.semantic = "BLENDWEIGHT";
         el.index = element.getSemanticIndex();
      }
      else if (element.isSemantic(GFXSemantic::BLENDINDICES))
      {
         el.semantic = "BLENDINDICES";
         el.index = element.getSemanticIndex();
      }
      else
      {
         el.semantic = "TEXCOORD";
         el.index = element.getSemanticIndex();
      }
      decl->elements.push_back(el);
   }

   mVertexDeclMap.insert(description, decl);
   return decl;
}


//-----------------------------------------------------------------------------
// Window target
//-----------------------------------------------------------------------------

GFXVulkanWindowTarget::GFXVulkanWindowTarget(GFXVulkanDevice* device, PlatformWindow* window, VkSurfaceKHR surface)
   : GFXWindowTarget(window),
     mDevice(device),
     mSurface(surface),
     mSwapchain(VK_NULL_HANDLE),
     mFormat(VK_FORMAT_UNDEFINED),
     mDepthImage(VK_NULL_HANDLE),
     mDepthAllocation(VK_NULL_HANDLE),
     mDepthView(VK_NULL_HANDLE),
     mDepthFormat(VK_FORMAT_UNDEFINED),
     mDepthLayout(VK_IMAGE_LAYOUT_UNDEFINED),
     mImageIndex(-1),
     mCaptureBuffer(VK_NULL_HANDLE),
     mCaptureAllocation(VK_NULL_HANDLE),
     mCapturePtr(NULL),
     mCaptureFormat(VK_FORMAT_UNDEFINED),
     mCaptureReady(false),
     mNeedsRecreate(true),
     mVSync(true)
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
   // MAILBOX (no tearing), then IMMEDIATE.
   const bool vsync = GFXDevice::smEnableVSync;
   VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
   if (!vsync)
   {
      U32 modeCount = 0;
      vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, mSurface, &modeCount, NULL);
      Vector<VkPresentModeKHR> modes;
      modes.setSize(modeCount);
      vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, mSurface, &modeCount, modes.address());
      for (U32 i = 0; i < modeCount; i++)
      {
         if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
         {
            presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
            break;
         }
         if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
            presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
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
   mDepthFormat = GFXVulkanGetFormat(GFXFormatD24S8).format;

   VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
   info.imageType = VK_IMAGE_TYPE_2D;
   info.format = mDepthFormat;
   info.extent = { mExtent.width, mExtent.height, 1 };
   info.mipLevels = 1;
   info.arrayLayers = 1;
   info.samples = VK_SAMPLE_COUNT_1_BIT;
   info.tiling = VK_IMAGE_TILING_OPTIMAL;
   info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
   info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
   allocInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
   if (!VK_CHECK(vmaCreateImage(mDevice->getAllocator(), &info, &allocInfo, &mDepthImage, &mDepthAllocation, NULL)))
      return false;

   VkImageViewCreateInfo viewInfo = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
   viewInfo.image = mDepthImage;
   viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
   viewInfo.format = mDepthFormat;
   viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
   viewInfo.subresourceRange.levelCount = 1;
   viewInfo.subresourceRange.layerCount = 1;
   mDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
   return VK_CHECK(vkCreateImageView(mDevice->getDevice(), &viewInfo, NULL, &mDepthView));
}

void GFXVulkanWindowTarget::_destroyDepth()
{
   // Only called with the device idle.
   if (mDepthView)
      vkDestroyImageView(mDevice->getDevice(), mDepthView, NULL);
   if (mDepthImage)
      vmaDestroyImage(mDevice->getAllocator(), mDepthImage, mDepthAllocation);
   mDepthView = VK_NULL_HANDLE;
   mDepthImage = VK_NULL_HANDLE;
   mDepthAllocation = VK_NULL_HANDLE;
   mDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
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

   if (mVSync != GFXDevice::smEnableVSync)
      mNeedsRecreate = true;
   if (!mSwapchain || mNeedsRecreate || U32(size.x) != mExtent.width || U32(size.y) != mExtent.height)
   {
      if (!_createSwapchain())
         return false;
   }

   // Waits for this frame slot's previous submit, which also frees its
   // image-available semaphore for reuse.
   mDevice->getCommandBuffer();

   for (U32 attempt = 0; attempt < 2; attempt++)
   {
      U32 index = 0;
      const VkResult result = vkAcquireNextImageKHR(mDevice->getDevice(), mSwapchain, UINT64_MAX,
                                                    mDevice->getImageAvailableSemaphore(), VK_NULL_HANDLE, &index);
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

   if (mDepthImage)
   {
      imageBarrier(cmd, mDepthImage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
                   mDepthLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
      mDepthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
   }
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

   GBitmap* bitmap = new GBitmap(width, height, false, GFXFormatR8G8B8A8);
   U8* dest = bitmap->getWritableBits();
   const U8* src = mCapturePtr;
   for (U32 i = 0; i < width * height; i++, src += 4, dest += 4)
   {
      dest[0] = bgra ? src[2] : src[0];
      dest[1] = src[1];
      dest[2] = bgra ? src[0] : src[2];
      dest[3] = 255;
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
      mDevice->submitFrame(VK_NULL_HANDLE, VK_NULL_HANDLE);
      return true;
   }

   const U32 index = mImageIndex;
   VkCommandBuffer cmd = mDevice->getInlineTransferCommandBuffer();

   if (gScreenShot && gScreenShot->isPending())
      _recordCapture(cmd);

   imageBarrier(cmd, mImages[index], VK_IMAGE_ASPECT_COLOR_BIT,
                mImageLayouts[index], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);

   mDevice->submitFrame(mDevice->getImageAvailableSemaphore(), mRenderFinished[index]);

   VkPresentInfoKHR presentInfo = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
   presentInfo.waitSemaphoreCount = 1;
   presentInfo.pWaitSemaphores = &mRenderFinished[index];
   presentInfo.swapchainCount = 1;
   presentInfo.pSwapchains = &mSwapchain;
   presentInfo.pImageIndices = &index;

   const VkResult result = vkQueuePresentKHR(mDevice->getQueue(), &presentInfo);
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
