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

// Vulkan 1.3 render device, milestone M1: instance, device, swapchain,
// frames in flight, clear and present. Resources are stand-ins from
// gfxVulkanResources.h until later milestones.

#include "platform/platform.h"
#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/Vulkan/gfxVulkanResources.h"

#include "gfx/screenshot.h"
#include "gfx/gfxVertexFormat.h"
#include "windowManager/platformWindow.h"
#include "core/util/safeDelete.h"

#include <SDL.h>
#include <SDL_vulkan.h>
#include <stdlib.h>

GFXAdapter::CreateDeviceInstanceDelegate GFXVulkanDevice::mCreateDeviceInstance(GFXVulkanDevice::createInstance);
U32 GFXVulkanDevice::smValidationErrors = 0;

class GFXVulkanVertexDecl : public GFXVertexDecl {};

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
   if (!f13.dynamicRendering || !f13.synchronization2 || !f12.timelineSemaphore)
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
         Con::printf("Vulkan: skipping %s (needs Vulkan 1.3 with dynamic rendering, synchronization2 and timeline semaphores)",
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
     mInitSurface(VK_NULL_HANDLE),
     mFrameSlot(0),
     mRecording(false),
     mPresentCount(0)
{
   dMemset(&mDeviceProperties, 0, sizeof(mDeviceProperties));
   mClipRect.set(0, 0, 0, 0);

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

   gScreenShot = new ScreenShot();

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

   VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
   f13.dynamicRendering = VK_TRUE;
   f13.synchronization2 = VK_TRUE;
   VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
   f12.timelineSemaphore = VK_TRUE;
   f12.pNext = &f13;
   VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
   features.pNext = &f12;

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
   return true;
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

      VkCommandBufferAllocateInfo allocInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
      allocInfo.commandPool = frame.commandPool;
      allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      allocInfo.commandBufferCount = 1;
      if (!VK_CHECK(vkAllocateCommandBuffers(mDevice, &allocInfo, &frame.commandBuffer)))
         return false;

      // Signalled, so the first wait on each slot returns at once.
      VkFenceCreateInfo fenceInfo = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
      fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
      if (!VK_CHECK(vkCreateFence(mDevice, &fenceInfo, NULL, &frame.fence)))
         return false;

      VkSemaphoreCreateInfo semInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
      if (!VK_CHECK(vkCreateSemaphore(mDevice, &semInfo, NULL, &frame.imageAvailable)))
         return false;
   }
   return true;
}

void GFXVulkanDevice::_destroy()
{
   if (mDevice)
   {
      waitIdle();

      for (U32 i = 0; i < mWindowTargets.size(); i++)
      {
         mWindowTargets[i]->_destroyAll();
         mWindowTargets[i]->mDevice = NULL;
      }
      mWindowTargets.clear();

      for (U32 i = 0; i < FramesInFlight; i++)
      {
         FrameSlot& frame = mFrames[i];
         if (frame.imageAvailable) vkDestroySemaphore(mDevice, frame.imageAvailable, NULL);
         if (frame.fence) vkDestroyFence(mDevice, frame.fence, NULL);
         if (frame.commandPool) vkDestroyCommandPool(mDevice, frame.commandPool, NULL);
         frame = FrameSlot();
      }

      vkDestroyDevice(mDevice, NULL);
      mDevice = VK_NULL_HANDLE;
   }

   for (U32 i = 0; i < mVertexDecls.size(); i++)
      delete mVertexDecls[i];
   mVertexDecls.clear();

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

VkCommandBuffer GFXVulkanDevice::getCommandBuffer()
{
   FrameSlot& frame = mFrames[mFrameSlot];
   if (!mRecording)
   {
      // Wait until the GPU is done with this slot's previous submit, then
      // reuse its command buffer.
      VK_CHECK(vkWaitForFences(mDevice, 1, &frame.fence, VK_TRUE, UINT64_MAX));
      VK_CHECK(vkResetCommandPool(mDevice, frame.commandPool, 0));

      VkCommandBufferBeginInfo beginInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
      beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      VK_CHECK(vkBeginCommandBuffer(frame.commandBuffer, &beginInfo));
      mRecording = true;
   }
   return frame.commandBuffer;
}

void GFXVulkanDevice::submitFrame(VkSemaphore waitSemaphore, VkSemaphore signalSemaphore)
{
   if (!mRecording)
      return;

   FrameSlot& frame = mFrames[mFrameSlot];
   VK_CHECK(vkEndCommandBuffer(frame.commandBuffer));

   VkSemaphoreSubmitInfo waitInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
   waitInfo.semaphore = waitSemaphore;
   waitInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

   VkSemaphoreSubmitInfo signalInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
   signalInfo.semaphore = signalSemaphore;
   signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

   VkCommandBufferSubmitInfo cmdInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO };
   cmdInfo.commandBuffer = frame.commandBuffer;

   VkSubmitInfo2 submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
   submit.waitSemaphoreInfoCount = waitSemaphore ? 1 : 0;
   submit.pWaitSemaphoreInfos = &waitInfo;
   submit.commandBufferInfoCount = 1;
   submit.pCommandBufferInfos = &cmdInfo;
   submit.signalSemaphoreInfoCount = signalSemaphore ? 1 : 0;
   submit.pSignalSemaphoreInfos = &signalInfo;

   VK_CHECK(vkResetFences(mDevice, 1, &frame.fence));
   VK_CHECK(vkQueueSubmit2(mQueue, 1, &submit, frame.fence));

   mRecording = false;
   mFrameSlot = (mFrameSlot + 1) % FramesInFlight;
}

void GFXVulkanDevice::waitIdle()
{
   if (mDevice)
      VK_CHECK(vkDeviceWaitIdle(mDevice));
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
// Render targets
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
   }

   // The viewport is applied with the first draw (M4).
   mViewportDirty = false;
}

void GFXVulkanDevice::clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil)
{
   _updateRenderTargets();

   // Only the swapchain is real in M1; texture targets and depth are M3.
   if (flags & GFXClearTarget)
   {
      GFXVulkanWindowTarget* window = dynamic_cast<GFXVulkanWindowTarget*>(mCurrentRT.getPointer());
      if (window)
         window->clearColor(color);
   }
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
// Resource factories (M1 stand-ins)
//-----------------------------------------------------------------------------

GFXFormat GFXVulkanDevice::selectSupportedFormat(GFXTextureProfile* profile, const Vector<GFXFormat>& formats,
                                                 bool texture, bool mustblend, bool mustfilter)
{
   return formats.empty() ? GFXFormatR8G8B8A8 : formats[0];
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
   GFXVulkanTextureArray* texArray = new GFXVulkanTextureArray();
   texArray->registerResourceWithDevice(this);
   return texArray;
}

GFXShader* GFXVulkanDevice::createShader()
{
   GFXVulkanShader* shader = new GFXVulkanShader();
   shader->registerResourceWithDevice(this);
   return shader;
}

GFXStateBlockRef GFXVulkanDevice::createStateBlockInternal(const GFXStateBlockDesc& desc)
{
   return GFXStateBlockRef(new GFXVulkanStateBlock(desc));
}

GFXVertexBuffer* GFXVulkanDevice::allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                                    GFXBufferType bufferType, void* data)
{
   GFXVulkanVertexBuffer* vb = new GFXVulkanVertexBuffer(this, numVerts, vertexFormat, vertSize, bufferType);
   vb->registerResourceWithDevice(this);
   return vb;
}

GFXPrimitiveBuffer* GFXVulkanDevice::allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives, GFXBufferType bufferType,
                                                          void* data)
{
   GFXVulkanPrimitiveBuffer* pb = new GFXVulkanPrimitiveBuffer(this, numIndices, numPrimitives, bufferType);
   pb->registerResourceWithDevice(this);
   return pb;
}

GFXVertexDecl* GFXVulkanDevice::allocVertexDecl(const GFXVertexFormat* vertexFormat)
{
   // GFXVertexFormat keeps the decl it gets; the device owns it.
   GFXVulkanVertexDecl* decl = new GFXVulkanVertexDecl();
   mVertexDecls.push_back(decl);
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
     mImageIndex(-1),
     mNeedsRecreate(true),
     mVSync(true)
{
   mExtent.width = 0;
   mExtent.height = 0;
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

   // Surface format: 8-bit UNORM, as the D3D11 and GL backbuffers are.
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
      if ((formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) &&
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
   createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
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

   static const char* modeNames[] = { "immediate", "mailbox", "fifo", "fifo relaxed" };
   Con::printf("Vulkan: swapchain %ux%u, %u images, %s present",
               extent.width, extent.height, count, presentMode <= 3 ? modeNames[presentMode] : "other");
   return true;
}

void GFXVulkanWindowTarget::_destroySwapchain()
{
   VkDevice device = mDevice->getDevice();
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
   if (mSurface)
      vkDestroySurfaceKHR(mDevice->getInstance(), mSurface, NULL);
   mSurface = VK_NULL_HANDLE;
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

/// Records a layout transition of a swapchain image.
static void transitionImage(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                            VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
   VkImageMemoryBarrier2 barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
   // ALL_COMMANDS chains with the image-available semaphore wait, which the
   // frame's submit does at ALL_COMMANDS too.
   barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
   barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
   barrier.dstStageMask = dstStage;
   barrier.dstAccessMask = dstAccess;
   barrier.oldLayout = from;
   barrier.newLayout = to;
   barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   barrier.image = image;
   barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   barrier.subresourceRange.levelCount = 1;
   barrier.subresourceRange.layerCount = 1;

   VkDependencyInfo dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
   dep.imageMemoryBarrierCount = 1;
   dep.pImageMemoryBarriers = &barrier;
   vkCmdPipelineBarrier2(cmd, &dep);
}

void GFXVulkanWindowTarget::clearColor(const LinearColorF& color)
{
   if (!acquireImage())
      return;

   VkCommandBuffer cmd = mDevice->getCommandBuffer();
   const VkImage image = mImages[mImageIndex];

   // A full clear needs none of the old contents, so start from UNDEFINED
   // unless this frame already cleared the image.
   const VkImageLayout from = mImageLayouts[mImageIndex] == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
                              ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
   transitionImage(cmd, image, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
   mImageLayouts[mImageIndex] = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

   VkClearColorValue clearValue;
   clearValue.float32[0] = color.red;
   clearValue.float32[1] = color.green;
   clearValue.float32[2] = color.blue;
   clearValue.float32[3] = color.alpha;

   VkImageSubresourceRange range = {};
   range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   range.levelCount = 1;
   range.layerCount = 1;
   vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue, 1, &range);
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
   VkCommandBuffer cmd = mDevice->getCommandBuffer();
   transitionImage(cmd, mImages[index], mImageLayouts[index], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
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

   // Contents aren't kept between frames.
   mImageLayouts[index] = VK_IMAGE_LAYOUT_UNDEFINED;
   mImageIndex = -1;
   return true;
}
