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
#include <algorithm>
#include "gfx/Vulkan/gfxVulkanDevice.h"
#include "gfx/Vulkan/gfxVulkanBuffer.h"
#include "gfx/Vulkan/gfxVulkanFormats.h"
#include "gfx/Vulkan/gfxVulkanResources.h"
#include "gfx/Vulkan/gfxVulkanShader.h"
#include "gfx/Vulkan/gfxVulkanTexture.h"
#include "gfx/Vulkan/gfxVulkanTarget.h"
#include "gfx/Vulkan/gfxVulkanQueryFence.h"
#include "gfx/Vulkan/gfxVulkanAccelStructure.h"

#include "gfx/screenshot.h"
#include "gfx/video/videoCapture.h"
#include "gfx/gfxOcclusionQuery.h"
#include "gfx/gfxVertexFormat.h"
#include "gfx/bitmap/gBitmap.h"
#include "materials/shaderData.h"
#include "shaderGen/shaderGen.h"
#include "windowManager/platformWindow.h"
#include "windowManager/platformWindowMgr.h"
#include "core/util/safeDelete.h"
#include "core/crc.h"

#include "core/stream/fileStream.h"
#include "core/volume.h"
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
// Zeros read with stride 0; large enough for any attribute offset of a
// vertex format, since a stream without a buffer reads from it too.
static const U32 kDummyVertexBytes = 256;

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

class GFXVulkanScreenShot : public ScreenShot
{
protected:
   GBitmap* _captureBackBuffer() override
   {
      GFXVulkanWindowTarget* target = dynamic_cast<GFXVulkanWindowTarget*>(GFX->getActiveRenderTarget());
      // Outside rendering (e.g. from a mouse event) the active target may be
      // a texture target: use the first window's.
      if (!target && WindowManager && WindowManager->getFirstWindow())
         target = dynamic_cast<GFXVulkanWindowTarget*>(WindowManager->getFirstWindow()->getGFXTarget());
      if (!target)
         return NULL;
      GBitmap* bitmap = target->captureBackBuffer();
      // Nothing copied at the last present: ask for the next one. Callers
      // that capture on demand must try again next frame.
      if (!bitmap && !isPending())
         target->requestCapture();
      return bitmap;
   }
};

/// Video capture (startVideoCapture) frames. The window target copies the back buffer out at
/// present when asked, ready the next frame: each capture asks for the next one and keeps the
/// one before, so the video runs a frame behind the screen.
class GFXVulkanFrameGrabber : public VideoFrameGrabber
{
   GBitmap* mLast;

   static GFXVulkanWindowTarget* _target()
   {
      GFXVulkanWindowTarget* target = dynamic_cast<GFXVulkanWindowTarget*>(GFX->getActiveRenderTarget());
      if (!target && WindowManager && WindowManager->getFirstWindow())
         target = dynamic_cast<GFXVulkanWindowTarget*>(WindowManager->getFirstWindow()->getGFXTarget());
      return target;
   }

protected:
   void captureBackBuffer() override
   {
      GFXVulkanWindowTarget* target = _target();
      if (!target)
         return;
      if (GBitmap* bitmap = target->captureBackBuffer())
      {
         delete mLast;
         mLast = bitmap;
      }
      target->requestCapture();
   }

   void makeBitmap() override
   {
      if (!mLast)
         return;
      // Frames go out at the encoder's size (mResolution), which can be larger than the back buffer:
      // Theora rounds both sides up to a multiple of 16 and reads rows that wide, so a narrower
      // frame shears and is read past its end. The edge pixels repeat into the extra columns and rows.
      const U32 srcW = mLast->getWidth(), srcH = mLast->getHeight();
      const U32 outW = mResolution.x > 0 ? (U32)mResolution.x : srcW;
      const U32 outH = mResolution.y > 0 ? (U32)mResolution.y : srcH;
      if (outW == srcW && outH == srcH)
      {
         pushNewBitmap(new GBitmap(*mLast));
         return;
      }
      GBitmap* out = new GBitmap(outW, outH, false, mLast->getFormat());
      const U32 bpp = mLast->getBytesPerPixel();
      const U32 copyW = getMin(srcW, outW);
      for (U32 y = 0; y < outH; y++)
      {
         const U8* src = mLast->getAddress(0, getMin(y, srcH - 1));
         U8* dst = out->getAddress(0, y);
         dMemcpy(dst, src, copyW * bpp);
         for (U32 x = copyW; x < outW; x++)
            dMemcpy(dst + x * bpp, src + (copyW - 1) * bpp, bpp);
      }
      pushNewBitmap(out);
   }

   void releaseTextures() override
   {
      delete mLast;
      mLast = NULL;
   }

   /// The copy made at a present is handed over at the next capture: a frame late.
   U32 getLatencyFrames() const override { return 1; }

public:
   GFXVulkanFrameGrabber() : mLast(NULL) {}
   ~GFXVulkanFrameGrabber() { delete mLast; }
};

static GFXVulkanFrameGrabber* sFrameGrabber = NULL;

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

static bool sDeviceLost = false;
static GFXVulkanDevice* sLostReporter = NULL;   ///< the device to ask what faulted, once it is made

void _vkReportFailure(VkResult result, const char* expr, const char* file, int line)
{
   if (result == VK_ERROR_DEVICE_LOST)
   {
      // Every call after a loss fails the same way: say it once.
      if (sDeviceLost)
         return;
      sDeviceLost = true;
      Con::errorf("Vulkan: %s returned VK_ERROR_DEVICE_LOST (%s:%d): the GPU device was lost, nothing more can be drawn; quitting.",
                  expr, file, line);
      if (sLostReporter)
         sLostReporter->reportDeviceLost();
      Platform::postQuitMessage(1);
      return;
   }
   if (sDeviceLost)
      return;
   Con::errorf("Vulkan: %s failed with %s (%s:%d)", expr, vkResultToString(result), file, line);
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

   // List real GPUs first, so the first Vulkan adapter (what a "Vulkan"
   // device pref picks) isn't a software renderer such as lavapipe.
   auto typeRank = [](VkPhysicalDeviceType t) {
      switch (t)
      {
      case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   return 0;
      case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 1;
      case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    return 2;
      case VK_PHYSICAL_DEVICE_TYPE_CPU:            return 4;
      default:                                     return 3;
      }
   };
   Vector<U32> order;
   for (U32 rank = 0; rank <= 4; rank++)
      for (U32 i = 0; i < deviceCount; i++)
      {
         VkPhysicalDeviceProperties p;
         vkGetPhysicalDeviceProperties(devices[i], &p);
         if (typeRank(p.deviceType) == rank)
            order.push_back(i);
      }

   for (U32 n = 0; n < order.size(); n++)
   {
      const U32 i = order[n];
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
      toAdd->mSoftware = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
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
     mDebugUtils(false),
     mDebugLabelDepth(0),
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
     mScopeSamples(VK_SAMPLE_COUNT_1_BIT),
     mCompletedFrame(0),
     mPresentCount(0),
     mCurrentConstBuffer(NULL),
     mCurrentDecl(NULL),
     mCurrentVkState(NULL),
     mDrawInstances(0),
     mRenderingTarget(NULL),
     mScopeColorCount(0),
     mBoundPipeline(VK_NULL_HANDLE),
     mViewportBound(false),
     mBoundStencilRef(U32_MAX),
     mDummyVertexBuffer(VK_NULL_HANDLE),
     mDummyVertexAllocation(VK_NULL_HANDLE)
{
   dMemset(&mDeviceProperties, 0, sizeof(mDeviceProperties));
   mClipRect.set(0, 0, 0, 0);
   mBoundViewport.set(0, 0, 0, 0);
   mScopeExtent.width = 0;
   mScopeExtent.height = 0;
   for (U32 i = 0; i < MaxTextureUnits; i++)
      mUnitImages[i] = NULL;
   for (U32 i = 0; i < MaxStorageUnits; i++)
   {
      mStorageImages[i] = NULL;
      mStorageMips[i] = 0;
   }
   for (U32 i = 0; i <= VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; i++)
      mDummyImages[i] = NULL;
   mDummyStorageImage = NULL;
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

   _createPipelineCache();
   GFXVulkanImage::openPool();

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
   if (!sFrameGrabber)
   {
      sFrameGrabber = new GFXVulkanFrameGrabber();
      VIDCAP->setFrameGrabber(sFrameGrabber);
   }

   _createBindless();
   _createDummyResources();
   _createAccel();
   _createGpuTimers();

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

   }
   // Labels and object names help any capture tool, so debug utils is on
   // whenever the loader has it; the messenger below comes only with
   // validation.
   if (hasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
   {
      extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
      debugUtils = true;
   }

   VkDebugUtilsMessengerCreateInfoEXT messengerInfo = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
   messengerInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                   VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
   messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
   // Performance messages (best-practices checks, unused shader outputs)
   // are wanted only in a best-practices run: when the layer's setting is on
   // (VK_KHRONOS_VALIDATION_VALIDATE_BEST_PRACTICES) or
   // $pref::Video::vulkanPerformanceWarnings is set. They print as warnings
   // and don't count as validation errors.
   const char* bestPractices = getenv("VK_KHRONOS_VALIDATION_VALIDATE_BEST_PRACTICES");
   if ((bestPractices && dStricmp(bestPractices, "true") == 0) ||
       Con::getBoolVariable("$pref::Video::vulkanPerformanceWarnings", false))
      messengerInfo.messageType |= VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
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
   if (debugUtils && validation)
      createInfo.pNext = &messengerInfo;

   if (!VK_CHECK(vkCreateInstance(&createInfo, NULL, &mInstance)))
      return false;
   volkLoadInstanceOnly(mInstance);

   if (debugUtils && validation)
      VK_CHECK(vkCreateDebugUtilsMessengerEXT(mInstance, &messengerInfo, NULL, &mDebugMessenger));
   mDebugUtils = debugUtils;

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
   // Ray tracing extensions, used when the device has all of them.
   const bool hasAccelExt = hasDeviceExtension(mPhysicalDevice, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
                            hasDeviceExtension(mPhysicalDevice, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
   const bool hasRayQueryExt = hasAccelExt && hasDeviceExtension(mPhysicalDevice, VK_KHR_RAY_QUERY_EXTENSION_NAME);
   const bool hasRtPipelineExt = hasAccelExt && hasDeviceExtension(mPhysicalDevice, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
   VkPhysicalDeviceAccelerationStructureFeaturesKHR supportedAccel = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
   VkPhysicalDeviceRayQueryFeaturesKHR supportedRayQuery = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
   if (hasRayQueryExt)
      supportedAccel.pNext = &supportedRayQuery;

   VkPhysicalDeviceVulkan13Features supported13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
   if (hasAccelExt)
      supported13.pNext = &supportedAccel;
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

   // Ray tracing groundwork: buffers read by address, and a bindless table
   // of sampled images that grows while frames that use it are in flight.
   const bool bindless = supported12.descriptorIndexing && supported12.runtimeDescriptorArray &&
                         supported12.descriptorBindingPartiallyBound &&
                         supported12.descriptorBindingSampledImageUpdateAfterBind &&
                         supported12.descriptorBindingUpdateUnusedWhilePending &&
                         supported12.shaderSampledImageArrayNonUniformIndexing;
   if (bindless)
   {
      f12.descriptorIndexing = VK_TRUE;
      f12.runtimeDescriptorArray = VK_TRUE;
      f12.descriptorBindingPartiallyBound = VK_TRUE;
      f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
      f12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
      f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
   }
   f12.bufferDeviceAddress = supported12.bufferDeviceAddress;

   const bool accel = hasAccelExt && supportedAccel.accelerationStructure && supported12.bufferDeviceAddress;
   const bool rayQuery = accel && hasRayQueryExt && supportedRayQuery.rayQuery;
   VkPhysicalDeviceRayQueryFeaturesKHR fRayQuery = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
   fRayQuery.rayQuery = VK_TRUE;
   VkPhysicalDeviceAccelerationStructureFeaturesKHR fAccel = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
   fAccel.accelerationStructure = VK_TRUE;
   if (rayQuery)
      fAccel.pNext = &fRayQuery;
   if (accel)
      f13.pNext = &fAccel;

   // Hair and fur as linear swept spheres (round segments between points of
   // varying radius), traced by the hardware. The extension needs the ray
   // tracing pipeline extension enabled, though not its feature: ray
   // queries trace them. $pref::Video::RT::curves false leaves both off.
   const bool hasLssExt = rayQuery && hasRtPipelineExt &&
                          hasDeviceExtension(mPhysicalDevice, VK_NV_RAY_TRACING_LINEAR_SWEPT_SPHERES_EXTENSION_NAME);
   VkPhysicalDeviceRayTracingLinearSweptSpheresFeaturesNV supportedLss = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_LINEAR_SWEPT_SPHERES_FEATURES_NV };
   if (hasLssExt)
   {
      VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
      query.pNext = &supportedLss;
      vkGetPhysicalDeviceFeatures2(mPhysicalDevice, &query);
   }
   const bool curves = hasLssExt && supportedLss.linearSweptSpheres &&
                       Con::getBoolVariable("$pref::Video::RT::curves", true);
   VkPhysicalDeviceRayTracingLinearSweptSpheresFeaturesNV fLss = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_LINEAR_SWEPT_SPHERES_FEATURES_NV };
   fLss.linearSweptSpheres = VK_TRUE;
   if (curves)
   {
      fLss.pNext = fAccel.pNext;
      fAccel.pNext = &fLss;
   }

   // Constant depth bias in depth units. Without it the bias scales with
   // the depth format: on D32F (AMD's stand-in for D24S8) it shrinks with
   // the primitive's exponent, eight times smaller at depth 0.1 than D24's.
   VkPhysicalDeviceDepthBiasControlFeaturesEXT supportedBias = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_BIAS_CONTROL_FEATURES_EXT };
   if (hasDeviceExtension(mPhysicalDevice, VK_EXT_DEPTH_BIAS_CONTROL_EXTENSION_NAME))
   {
      VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
      query.pNext = &supportedBias;
      vkGetPhysicalDeviceFeatures2(mPhysicalDevice, &query);
   }
   const bool depthBiasFloat = supportedBias.depthBiasControl && supportedBias.floatRepresentation;
   VkPhysicalDeviceDepthBiasControlFeaturesEXT fBias = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_BIAS_CONTROL_FEATURES_EXT };
   fBias.depthBiasControl = VK_TRUE;
   fBias.floatRepresentation = VK_TRUE;

   // Exact sampler border colours. Without it a border colour is rounded to
   // transparent black, opaque black or opaque white.
   VkPhysicalDeviceCustomBorderColorFeaturesEXT supportedBorder = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT };
   if (hasDeviceExtension(mPhysicalDevice, VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME))
   {
      VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
      query.pNext = &supportedBorder;
      vkGetPhysicalDeviceFeatures2(mPhysicalDevice, &query);
   }
   const bool customBorder = supportedBorder.customBorderColors;
   VkPhysicalDeviceCustomBorderColorFeaturesEXT fBorder = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT };
   fBorder.customBorderColors = VK_TRUE;
   fBorder.customBorderColorWithoutFormat = supportedBorder.customBorderColorWithoutFormat;

   // Points: shaders compiled from HLSL never write a point size, which
   // core Vulkan leaves undefined. maintenance5 makes it 1, as in D3D11.
   VkPhysicalDeviceMaintenance5FeaturesKHR supportedM5 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR };
   if (hasDeviceExtension(mPhysicalDevice, VK_KHR_MAINTENANCE_5_EXTENSION_NAME))
   {
      VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
      query.pNext = &supportedM5;
      vkGetPhysicalDeviceFeatures2(mPhysicalDevice, &query);
   }
   const bool maintenance5 = supportedM5.maintenance5;
   VkPhysicalDeviceMaintenance5FeaturesKHR fM5 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR };
   fM5.maintenance5 = VK_TRUE;

   // What faulted when the device is lost (the address, and whether it was ever mapped)
   VkPhysicalDeviceFaultFeaturesEXT supportedFault = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT };
   if (hasDeviceExtension(mPhysicalDevice, VK_EXT_DEVICE_FAULT_EXTENSION_NAME))
   {
      VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
      query.pNext = &supportedFault;
      vkGetPhysicalDeviceFeatures2(mPhysicalDevice, &query);
   }
   mDeviceFault = supportedFault.deviceFault;
   VkPhysicalDeviceFaultFeaturesEXT fFault = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT };
   fFault.deviceFault = VK_TRUE;

   f12.pNext = &f13;
   VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
   features.pNext = &f12;
   if (mDeviceFault)
   {
      fFault.pNext = features.pNext;
      features.pNext = &fFault;
   }
   if (depthBiasFloat)
   {
      fBias.pNext = features.pNext;
      features.pNext = &fBias;
   }
   if (customBorder)
   {
      fBorder.pNext = features.pNext;
      features.pNext = &fBorder;
   }
   if (maintenance5)
   {
      fM5.pNext = features.pNext;
      features.pNext = &fM5;
   }
   features.features.fillModeNonSolid = supported.features.fillModeNonSolid;
   features.features.depthClamp = supported.features.depthClamp;
   features.features.imageCubeArray = supported.features.imageCubeArray;
   features.features.samplerAnisotropy = supported.features.samplerAnisotropy;
   features.features.geometryShader = supported.features.geometryShader;
   features.features.occlusionQueryPrecise = supported.features.occlusionQueryPrecise;
   features.features.independentBlend = supported.features.independentBlend;
   features.features.textureCompressionBC = supported.features.textureCompressionBC;
   // Shaders build buffer device addresses from two 32-bit halves.
   features.features.shaderInt64 = supported.features.shaderInt64;
   // DXC declares RWTexture2D<float4> with an unknown format.
   features.features.shaderStorageImageWriteWithoutFormat = supported.features.shaderStorageImageWriteWithoutFormat;
   features.features.shaderStorageImageReadWithoutFormat = supported.features.shaderStorageImageReadWithoutFormat;

   mFeatures.fillModeNonSolid = supported.features.fillModeNonSolid;
   mFeatures.depthClamp = supported.features.depthClamp;
   mFeatures.imageCubeArray = supported.features.imageCubeArray;
   mFeatures.samplerAnisotropy = supported.features.samplerAnisotropy;
   mFeatures.geometryShader = supported.features.geometryShader;
   mFeatures.occlusionQueryPrecise = supported.features.occlusionQueryPrecise;
   mFeatures.depthBiasFloat = depthBiasFloat;
   mFeatures.customBorderColor = customBorder;
   mCustomBorderWithoutFormat = customBorder && supportedBorder.customBorderColorWithoutFormat;
   mCustomBorderSamplers = 0;
   mMaxCustomBorderSamplers = 0;
   if (customBorder)
   {
      VkPhysicalDeviceCustomBorderColorPropertiesEXT borderProps = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_PROPERTIES_EXT };
      VkPhysicalDeviceProperties2 props2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
      props2.pNext = &borderProps;
      vkGetPhysicalDeviceProperties2(mPhysicalDevice, &props2);
      mMaxCustomBorderSamplers = borderProps.maxCustomBorderColorSamplers;
   }
   mSamplerMirrorClamp = supported12.samplerMirrorClampToEdge;

   // Compute runs on the graphics queue, so that family must offer it.
   // Storage images are declared without a format, and the shader compiler
   // adds both the read and write capabilities for them, so both features
   // must be present (some Intel drivers lack the read one).
   mComputeSupported = mQueueFamily < familyCount && (families[mQueueFamily].queueFlags & VK_QUEUE_COMPUTE_BIT) &&
                       supported.features.shaderStorageImageWriteWithoutFormat &&
                       supported.features.shaderStorageImageReadWithoutFormat;

   mRayTracingCaps = RayTracingCaps();
   mRayTracingCaps.bufferDeviceAddress = supported12.bufferDeviceAddress;
   mRayTracingCaps.bindless = bindless;
   mRayTracingCaps.accelerationStructures = accel;
   mRayTracingCaps.rayQuery = rayQuery;
   mRayTracingCaps.rayTracingPipeline = false; // not enabled until an effect needs it
   mRayTracingCaps.int64 = supported.features.shaderInt64;
   mRayTracingCaps.curves = curves;
   if (accel)
   {
      VkPhysicalDeviceAccelerationStructurePropertiesKHR accelProps = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
      VkPhysicalDeviceProperties2 props2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
      props2.pNext = &accelProps;
      vkGetPhysicalDeviceProperties2(mPhysicalDevice, &props2);
      mRayTracingCaps.maxInstances = accelProps.maxInstanceCount;
      mRayTracingCaps.maxPrimitives = accelProps.maxPrimitiveCount;
      mScratchAlignment = std::max<VkDeviceSize>(1, accelProps.minAccelerationStructureScratchOffsetAlignment);
   }

   Vector<const char*> extensions;
   extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
   if (accel)
   {
      extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
      extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
   }
   if (rayQuery)
      extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
   if (curves)
   {
      extensions.push_back(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
      extensions.push_back(VK_NV_RAY_TRACING_LINEAR_SWEPT_SPHERES_EXTENSION_NAME);
   }
   if (depthBiasFloat)
      extensions.push_back(VK_EXT_DEPTH_BIAS_CONTROL_EXTENSION_NAME);
   if (customBorder)
      extensions.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
   if (maintenance5)
      extensions.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
   if (mDeviceFault)
      extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
   mFeatures.pointSizeOne = maintenance5;
   if (!maintenance5)
      Con::warnf("Vulkan: VK_KHR_maintenance5 is missing; point-list draws (editor grid dots, debug points) may not appear");
   Con::printf("Vulkan: compute %s, bindless %s, device addresses %s, acceleration structures %s, ray query %s%s, curves %s",
               mComputeSupported ? "yes" : "no", bindless ? "yes" : "no", supported12.bufferDeviceAddress ? "yes" : "no",
               accel ? "yes" : "no", rayQuery ? "yes" : "no", hasRtPipelineExt ? " (RT pipelines available, not enabled)" : "",
               curves ? "yes (linear swept spheres)" : (hasLssExt ? "off" : "no"));

   VkDeviceCreateInfo createInfo = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
   createInfo.pNext = &features;
   createInfo.queueCreateInfoCount = 1;
   createInfo.pQueueCreateInfos = &queueInfo;
   createInfo.enabledExtensionCount = extensions.size();
   createInfo.ppEnabledExtensionNames = extensions.address();

   if (!VK_CHECK(vkCreateDevice(mPhysicalDevice, &createInfo, NULL, &mDevice)))
      return false;
   volkLoadDevice(mDevice);
   vkGetDeviceQueue(mDevice, mQueueFamily, 0, &mQueue);
   sLostReporter = this;

   VmaVulkanFunctions functions = {};
   VmaAllocatorCreateInfo allocatorInfo = {};
   allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
   allocatorInfo.physicalDevice = mPhysicalDevice;
   allocatorInfo.device = mDevice;
   allocatorInfo.instance = mInstance;
   if (!VK_CHECK(vmaImportVulkanFunctionsFromVolk(&allocatorInfo, &functions)))
      return false;
   allocatorInfo.pVulkanFunctions = &functions;
   if (mRayTracingCaps.bufferDeviceAddress)
      allocatorInfo.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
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

      frame.transientRing.init(mAllocator, kTransientChunkSize,
                               VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                               // Per-frame tables shaders read by address.
                               (mRayTracingCaps.bufferDeviceAddress ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0));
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
      // An empty slot reads zeros on D3D11 (and from GL's texture 0); a new
      // image's memory is undefined, and terrain samples its ORM and macro
      // arrays even when no layer has one. Fill the stand-in with zeros.
      if (image->isValid())
      {
         static const U8 zeros[4] = { 0, 0, 0, 0 };
         VkCommandBuffer cmd = image->beginTransfer();
         for (U32 layer = 0; layer < image->layers; layer++)
            image->uploadLevel(cmd, 0, layer, zeros, 0);
         image->endTransfer(cmd);
      }
      mDummyImages[type] = image;
   }
   if (mComputeSupported)
   {
      mDummyStorageImage = new GFXVulkanImage();
      if (!mDummyStorageImage->create(GFXFormatR8G8B8A8, VK_IMAGE_VIEW_TYPE_2D, 1, 1, 1, 1, 1, VK_IMAGE_USAGE_STORAGE_BIT))
      {
         delete mDummyStorageImage;
         mDummyStorageImage = NULL;
      }
   }

   VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
   info.size = kDummyVertexBytes;
   info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
   VmaAllocationCreateInfo allocInfo = {};
   allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
   allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
   VmaAllocationInfo result;
   if (VK_CHECK(vmaCreateBuffer(mAllocator, &info, &allocInfo, &mDummyVertexBuffer, &mDummyVertexAllocation, &result)))
   {
      dMemset(result.pMappedData, 0, kDummyVertexBytes);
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
   if (mDummyStorageImage)
   {
      mDummyStorageImage->release();
      delete mDummyStorageImage;
      mDummyStorageImage = NULL;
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

VkImageView GFXVulkanDevice::getDummyStorageView() const
{
   return mDummyStorageImage ? mDummyStorageImage->getAttachmentView(0, 0) : VK_NULL_HANDLE;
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
   if (sFrameGrabber)
   {
      // At shutdown the video capture singleton may be gone before the device.
      if (VideoCapture* vidcap = ManagedSingleton<VideoCapture>::instanceOrNull())
         vidcap->setFrameGrabber(NULL);
      delete sFrameGrabber;
      sFrameGrabber = NULL;
   }
   if (mDevice)
   {
      // Close out any frame being recorded so its callbacks run.
      if (mRecording)
         submitFrame();
      waitIdle();
      // Resources still referenced (by script objects or statics that
      // outlive the device) give their Vulkan objects back now; their own
      // destructors, later, find nothing to free.
      for (GFXResource* r = mResourceListHead; r; r = r->getNextResource())
         r->zombify();
      // Kill the textures while this device's texture manager can still free
      // them, as the GL device does: pooled render targets still referenced
      // (a water object's reflection, say) are otherwise freed by the base
      // manager's destructor, through a pure virtual.
      if (mTextureManager)
         mTextureManager->kill();
      GFXVulkanImage::trimPool(true);

      for (U32 i = 0; i < mWindowTargets.size(); i++)
      {
         mWindowTargets[i]->_destroyAll();
         mWindowTargets[i]->mDevice = NULL;
      }
      mWindowTargets.clear();

      _destroyGpuTimers();
      _destroyAccel();
      _destroyDummyResources();

      for (Map<U64, PipelineEntry>::Iterator i = mPipelines.begin(); i != mPipelines.end(); ++i)
         vkDestroyPipeline(mDevice, i->value.pipeline, NULL);
      mPipelines.clear();
      for (Map<U32, VkPipeline>::Iterator i = mComputePipelines.begin(); i != mComputePipelines.end(); ++i)
         vkDestroyPipeline(mDevice, i->value, NULL);
      mComputePipelines.clear();
      for (Map<U32, VkSampler>::Iterator i = mSamplers.begin(); i != mSamplers.end(); ++i)
         vkDestroySampler(mDevice, i->value, NULL);
      mSamplers.clear();
      mCustomBorderSamplers = 0;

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
         if (frame.fence) vkDestroyFence(mDevice, frame.fence, NULL);
         if (frame.commandPool) vkDestroyCommandPool(mDevice, frame.commandPool, NULL);
         frame = FrameSlot();
      }

      _destroyBindless();

      if (mPipelineCache)
      {
         _savePipelineCache();
         vkDestroyPipelineCache(mDevice, mPipelineCache, NULL);
      }
      mPipelineCache = VK_NULL_HANDLE;

      if (mAllocator)
         vmaDestroyAllocator(mAllocator);
      mAllocator = VK_NULL_HANDLE;

      if (sLostReporter == this)
         sLostReporter = NULL;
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
   // The named objects involved (shader modules carry their file names).
   String names;
   for (U32 i = 0; i < data->objectCount; i++)
      if (data->pObjects[i].pObjectName && data->pObjects[i].pObjectName[0])
         names += String::ToString("%s'%s'", names.isEmpty() ? " [objects: " : ", ", data->pObjects[i].pObjectName);
   if (names.isNotEmpty())
      names += "]";
   if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
   {
      smValidationErrors++;
      Con::errorf("Vulkan validation: %s%s", data->pMessage, names.c_str());
   }
   else
      Con::warnf("Vulkan validation: %s%s", data->pMessage, names.c_str());
   return VK_FALSE;
}

void GFXVulkanDevice::setObjectName(VkObjectType type, U64 handle, const char* name)
{
   if (!mDebugUtils || !vkSetDebugUtilsObjectNameEXT || handle == 0 || !name)
      return;
   VkDebugUtilsObjectNameInfoEXT info = { VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT };
   info.objectType = type;
   info.objectHandle = handle;
   info.pObjectName = name;
   vkSetDebugUtilsObjectNameEXT(mDevice, &info);
}

static void fillDebugLabel(VkDebugUtilsLabelEXT& label, ColorI color, const char* name)
{
   label.pLabelName = name ? name : "";
   label.color[0] = color.red / 255.0f;
   label.color[1] = color.green / 255.0f;
   label.color[2] = color.blue / 255.0f;
   label.color[3] = color.alpha / 255.0f;
}

void GFXVulkanDevice::addBreadcrumb(const char* name)
{
   // Kept without debug utils too: they name the passes a lost frame recorded
   Vector<StringTableEntry>& crumbs = mFrames[mFrameSlot].breadcrumbs;
   if (name && name[0] && crumbs.size() < 2048 && (crumbs.empty() || crumbs.last() != StringTable->insert(name)))
      crumbs.push_back(StringTable->insert(name));
}

void GFXVulkanDevice::reportDeviceLost()
{
   // The frames the GPU had not finished: the one faulting is among them
   for (U32 s = 0; s < FramesInFlight; s++)
   {
      const FrameSlot& frame = mFrames[s];
      const bool recording = s == mFrameSlot && mRecording;
      if (frame.breadcrumbs.empty() || (!recording && frame.frameNumber <= mCompletedFrame))
         continue;
      String list;
      const U32 shown = getMin((U32)frame.breadcrumbs.size(), 160U);
      for (U32 i = frame.breadcrumbs.size() - shown; i < frame.breadcrumbs.size(); i++)
         list += String(i > frame.breadcrumbs.size() - shown ? ", " : "") + frame.breadcrumbs[i];
      Con::errorf("Vulkan: %s (%s%u events): %s",
                  recording ? "the frame being recorded had" : String::ToString("frame %llu recorded", (unsigned long long)frame.frameNumber).c_str(),
                  shown < frame.breadcrumbs.size() ? "the last 160 of " : "", frame.breadcrumbs.size(), list.c_str());
   }

   if (!mDeviceFault || !vkGetDeviceFaultInfoEXT)
   {
      Con::errorf("Vulkan: the driver can't say what faulted (no VK_EXT_device_fault)");
      return;
   }
   VkDeviceFaultCountsEXT counts = { VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT };
   if (vkGetDeviceFaultInfoEXT(mDevice, &counts, NULL) != VK_SUCCESS)
      return;
   Vector<VkDeviceFaultAddressInfoEXT> addresses;
   Vector<VkDeviceFaultVendorInfoEXT> vendor;
   addresses.setSize(counts.addressInfoCount);
   vendor.setSize(counts.vendorInfoCount);
   counts.vendorBinarySize = 0;
   VkDeviceFaultInfoEXT info = { VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT };
   info.pAddressInfos = addresses.address();
   info.pVendorInfos = vendor.address();
   const VkResult got = vkGetDeviceFaultInfoEXT(mDevice, &counts, &info);
   if (got != VK_SUCCESS && got != VK_INCOMPLETE)
      return;
   Con::errorf("Vulkan: device fault: %s", info.description);
   static const char* const kinds[] = { "none", "read of an invalid address", "write to an invalid address",
      "execution at an invalid address", "instruction pointer (unknown)", "instruction pointer (invalid)",
      "instruction pointer (fault)" };
   for (U32 i = 0; i < counts.addressInfoCount; i++)
   {
      const VkDeviceFaultAddressInfoEXT& a = addresses[i];
      const VkDeviceSize precision = a.addressPrecision ? a.addressPrecision : 1;
      const VkDeviceAddress lo = a.reportedAddress & ~(precision - 1);
      Con::errorf("Vulkan:   %s at 0x%llx (0x%llx..0x%llx)", a.addressType < 7 ? kinds[a.addressType] : "?",
                  (unsigned long long)a.reportedAddress, (unsigned long long)lo, (unsigned long long)(lo + precision));
   }
   for (U32 i = 0; i < counts.vendorInfoCount; i++)
      Con::errorf("Vulkan:   %s (code 0x%llx, data 0x%llx)", vendor[i].description,
                  (unsigned long long)vendor[i].vendorFaultCode, (unsigned long long)vendor[i].vendorFaultData);
}

void GFXVulkanDevice::enterDebugEvent(ColorI color, const char* name)
{
   if (mRecording)
      addBreadcrumb(name);
   // Outside a frame there is no command buffer to label; the matching
   // leave then finds depth 0 and does nothing.
   if (!mDebugUtils || !mRecording || !vkCmdBeginDebugUtilsLabelEXT)
      return;
   VkDebugUtilsLabelEXT label = { VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT };
   fillDebugLabel(label, color, name);
   vkCmdBeginDebugUtilsLabelEXT(mFrames[mFrameSlot].commandBuffer, &label);
   mDebugLabelDepth++;
}

void GFXVulkanDevice::leaveDebugEvent()
{
   if (mDebugLabelDepth == 0 || !mRecording)
      return;
   vkCmdEndDebugUtilsLabelEXT(mFrames[mFrameSlot].commandBuffer);
   mDebugLabelDepth--;
}

void GFXVulkanDevice::setDebugMarker(ColorI color, const char* name)
{
   if (mRecording)
      addBreadcrumb(name);
   if (!mDebugUtils || !mRecording || !vkCmdInsertDebugUtilsLabelEXT)
      return;
   VkDebugUtilsLabelEXT label = { VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT };
   fillDebugLabel(label, color, name);
   vkCmdInsertDebugUtilsLabelEXT(mFrames[mFrameSlot].commandBuffer, &label);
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
   const F64 waitStart = _cpuNowMs();
   VK_CHECK(vkWaitForFences(mDevice, 1, &frame.fence, VK_TRUE, UINT64_MAX));
   addCpuWait(_cpuNowMs() - waitStart);
   if (frame.frameNumber > mCompletedFrame)
      mCompletedFrame = frame.frameNumber;

   std::vector< std::function<void()> > deferred;
   deferred.swap(frame.deferred);
   for (size_t i = 0; i < deferred.size(); i++)
      deferred[i]();
   frame.breadcrumbs.clear();

   frame.transientRing.reset();
   frame.uniformRing.reset();
   GFXVulkanImage::trimPool();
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

   _beginAccelFrame(frame);
   _beginGpuTimerFrame(frame);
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

void GFXVulkanDevice::submitFrame(VkSemaphore signalSemaphore)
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

   _endGpuTimerFrame(frame);
   // A label must end in the command buffer it began in.
   for (; mDebugLabelDepth > 0; mDebugLabelDepth--)
      vkCmdEndDebugUtilsLabelEXT(frame.commandBuffer);
   VK_CHECK(vkEndCommandBuffer(frame.uploadBuffer));
   VK_CHECK(vkEndCommandBuffer(frame.commandBuffer));

   // Wait on every swapchain image acquired since the last submit, for
   // any window: this submit may be the first to write to it.
   VkSemaphoreSubmitInfo waitInfos[8];
   U32 waitCount = 0;
   for (U32 i = 0; i < mWindowTargets.size() && waitCount < 8; i++)
   {
      VkSemaphore acquired = mWindowTargets[i]->takePendingAcquire();
      if (!acquired)
         continue;
      VkSemaphoreSubmitInfo& waitInfo = waitInfos[waitCount++];
      waitInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
      waitInfo.semaphore = acquired;
      waitInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
   }

   VkSemaphoreSubmitInfo signalInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO };
   signalInfo.semaphore = signalSemaphore;
   signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

   VkCommandBufferSubmitInfo cmdInfo[2] = { { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO },
                                            { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO } };
   cmdInfo[0].commandBuffer = frame.uploadBuffer;
   cmdInfo[1].commandBuffer = frame.commandBuffer;

   VkSubmitInfo2 submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO_2 };
   submit.waitSemaphoreInfoCount = waitCount;
   submit.pWaitSemaphoreInfos = waitInfos;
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
   // A held swapchain image is fine: this submit consumes its acquire
   // semaphore, and present submits the rest of the frame.
   if (mRecording)
      submitFrame();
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
   submitFrame();
}

bool GFXVulkanDevice::isFrameDone(U64 frame) const
{
   if (frame <= mCompletedFrame)
      return true;
   if (mRecording && frame >= mFrameNumber)
      return false;
   // Frames finish in order: the oldest submitted slot at or past the frame
   // decides it.
   const FrameSlot* oldest = NULL;
   for (U32 i = 0; i < FramesInFlight; i++)
   {
      const FrameSlot& slot = mFrames[i];
      if (slot.frameNumber >= frame && !(mRecording && i == mFrameSlot) &&
          (!oldest || slot.frameNumber < oldest->frameNumber))
         oldest = &slot;
   }
   return !oldest || vkGetFenceStatus(mDevice, oldest->fence) == VK_SUCCESS;
}

bool GFXVulkanDevice::waitForFrame(U64 frame)
{
   if (frame <= mCompletedFrame)
      return true;
   if (mRecording && frame >= mFrameNumber)
   {
      if (mRenderingTarget)
         return false;
      submitFrame();
   }
   const FrameSlot* oldest = NULL;
   for (U32 i = 0; i < FramesInFlight; i++)
   {
      const FrameSlot& slot = mFrames[i];
      if (slot.frameNumber >= frame && (!oldest || slot.frameNumber < oldest->frameNumber))
         oldest = &slot;
   }
   if (oldest)
   {
      const F64 waitStart = _cpuNowMs();
      VK_CHECK(vkWaitForFences(mDevice, 1, &oldest->fence, VK_TRUE, UINT64_MAX));
      addCpuWait(_cpuNowMs() - waitStart);
   }
   return true;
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
      { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 512 },
      { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 256 }, // last: only with the extension
   };
   VkDescriptorPoolCreateInfo info = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
   info.maxSets = 1024;
   info.poolSizeCount = sizeof(sizes) / sizeof(sizes[0]) - (mRayTracingCaps.accelerationStructures ? 0 : 1);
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
      // The next draw or clear begins a scope with the new attachments.
      endRendering();

      if (mRTDeactivate)
      {
         mRTDeactivate->deactivate();
         mRTDeactivate = NULL;
      }

      mDeviceStatistics.mRenderTargetChanges++;
      mCurrentRT->activate();
      mRTDirty = false;
   }

   // The viewport is applied with each draw.
   mViewportDirty = false;
}

void GFXVulkanDevice::onWindowTargetReset(GFXVulkanWindowTarget* target)
{
   if (mRenderingTarget == target)
      endRendering();
}

GFXVulkanImage* GFXVulkanDevice::getDefaultDepthImage()
{
   for (U32 i = 0; i < mWindowTargets.size(); i++)
      if (GFXVulkanImage* depth = mWindowTargets[i]->getDepthImage())
         return depth;
   return NULL;
}

void GFXVulkanDevice::endRendering()
{
   if (!mRenderingTarget)
      return;
   VkCommandBuffer cmd = mFrames[mFrameSlot].commandBuffer;

   // A query has to end in the scope it began in.
   endActiveQueries();

   vkCmdEndRendering(cmd);

   for (U32 i = 0; i < mScopeColorCount; i++)
      if (mScopeColors[i].image)
         mScopeColors[i].image->endAttachment(cmd, mScopeColors[i].mip, mScopeColors[i].layer);
   if (mScopeDepth.image)
      mScopeDepth.image->endAttachment(cmd, mScopeDepth.mip, mScopeDepth.layer);

   mRenderingTarget = NULL;
   mScopeColorCount = 0;
   mScopeDepth = GFXVulkanAttachment();
}

void GFXVulkanDevice::endActiveQueries()
{
   VkCommandBuffer cmd = mFrames[mFrameSlot].commandBuffer;
   while (!mActiveQueries.empty())
      mActiveQueries.last()->endInScope(cmd);
}

bool GFXVulkanDevice::ensureRendering()
{
   _updateRenderTargets();
   return _beginRendering();
}

bool GFXVulkanDevice::_beginRendering()
{
   GFXTarget* target = mCurrentRT.getPointer();
   if (!target)
      return false;
   if (mRenderingTarget == target)
      return true;
   endRendering();

   GFXVulkanAttachment colors[MaxColorAttachments];
   U32 colorCount = 0;
   GFXVulkanAttachment depth;

   GFXVulkanWindowTarget* window = dynamic_cast<GFXVulkanWindowTarget*>(target);
   GFXVulkanTextureTarget* texTarget = window ? NULL : dynamic_cast<GFXVulkanTextureTarget*>(target);
   if (window)
   {
      if (!window->acquireImage())
         return false;
      window->getAttachments(colors, colorCount, depth);
   }
   else if (!texTarget || !texTarget->getAttachments(colors, colorCount, depth))
      return false;

   // All attachments of a scope share one sample count (D3D11 fails the
   // bind otherwise): keep the first one's, drop the others.
   VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
   bool haveSamples = false;
   for (U32 i = 0; i < colorCount && !haveSamples; i++)
      if (colors[i].view) { samples = colors[i].samples; haveSamples = true; }
   if (!haveSamples && depth.view)
      samples = depth.samples;
   bool mismatch = false;
   for (U32 i = 0; i < colorCount; i++)
      if (colors[i].view && colors[i].samples != samples) { colors[i] = GFXVulkanAttachment(); mismatch = true; }
   if (depth.view && depth.samples != samples) { depth = GFXVulkanAttachment(); mismatch = true; }
   if (mismatch)
   {
      static bool warned = false;
      if (!warned)
         Con::warnf("Vulkan: render target attachments with different sample counts; the mismatched ones are left out");
      warned = true;
   }

   VkCommandBuffer cmd = getCommandBuffer();
   if (window)
      window->transitionForRendering(cmd);
   for (U32 i = 0; i < colorCount; i++)
      if (colors[i].image)
         colors[i].image->beginAttachment(cmd, colors[i].mip, colors[i].layer);
   if (depth.image)
      depth.image->beginAttachment(cmd, depth.mip, depth.layer);

   // D3D11 renders to the intersection of its attachments.
   VkExtent2D extent = { U32_MAX, U32_MAX };
   VkRenderingAttachmentInfo colorInfos[MaxColorAttachments];
   for (U32 i = 0; i < colorCount; i++)
   {
      colorInfos[i] = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
      colorInfos[i].imageView = colors[i].view;
      colorInfos[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      colorInfos[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      colorInfos[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      if (colors[i].view)
      {
         extent.width = getMin(extent.width, colors[i].extent.width);
         extent.height = getMin(extent.height, colors[i].extent.height);
      }
   }

   VkRenderingAttachmentInfo depthInfo = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
   depthInfo.imageView = depth.view;
   depthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
   depthInfo.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
   depthInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
   if (depth.view)
   {
      extent.width = getMin(extent.width, depth.extent.width);
      extent.height = getMin(extent.height, depth.extent.height);
   }
   if (extent.width == U32_MAX)
      extent = { 1, 1 };

   VkRenderingInfo info = { VK_STRUCTURE_TYPE_RENDERING_INFO };
   info.renderArea.extent = extent;
   info.layerCount = 1;
   info.colorAttachmentCount = colorCount;
   info.pColorAttachments = colorInfos;
   if (depth.view)
   {
      info.pDepthAttachment = &depthInfo;
      if (_formatHasStencil(depth.format))
         info.pStencilAttachment = &depthInfo;
   }
   vkCmdBeginRendering(cmd, &info);

   mRenderingTarget = target;
   for (U32 i = 0; i < colorCount; i++)
      mScopeColors[i] = colors[i];
   mScopeColorCount = colorCount;
   mScopeDepth = depth;
   mScopeExtent = extent;
   mScopeSamples = samples;
   // The scissor covers the attachments, so it changes with them.
   mViewportBound = false;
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

   // Like D3D11's Clear*View: every bound colour target, the whole target,
   // not just the viewport.
   VkClearAttachment attachments[MaxColorAttachments + 1];
   U32 count = 0;
   if (flags & GFXClearTarget)
   {
      for (U32 i = 0; i < mScopeColorCount; i++)
      {
         if (!mScopeColors[i].view)
            continue;
         VkClearAttachment& a = attachments[count++];
         a.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
         a.colorAttachment = i;
         a.clearValue.color.float32[0] = color.red;
         a.clearValue.color.float32[1] = color.green;
         a.clearValue.color.float32[2] = color.blue;
         a.clearValue.color.float32[3] = color.alpha;
      }
   }

   VkImageAspectFlags depthAspect = 0;
   if (mScopeDepth.view)
   {
      if (flags & GFXClearZBuffer)
         depthAspect |= VK_IMAGE_ASPECT_DEPTH_BIT;
      if ((flags & GFXClearStencil) && _formatHasStencil(mScopeDepth.format))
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
   rect.rect.extent = mScopeExtent;
   rect.layerCount = 1;
   vkCmdClearAttachments(getCommandBuffer(), count, attachments, 1, &rect);
}

void GFXVulkanDevice::clearColorAttachment(const U32 attachment, const LinearColorF& color)
{
   _updateRenderTargets();
   if (!_beginRendering() || attachment >= mScopeColorCount || !mScopeColors[attachment].view)
      return;

   VkClearAttachment a = {};
   a.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   a.colorAttachment = attachment;
   a.clearValue.color.float32[0] = color.red;
   a.clearValue.color.float32[1] = color.green;
   a.clearValue.color.float32[2] = color.blue;
   a.clearValue.color.float32[3] = color.alpha;

   VkClearRect rect = {};
   rect.rect.extent = mScopeExtent;
   rect.layerCount = 1;
   vkCmdClearAttachments(getCommandBuffer(), 1, &a, 1, &rect);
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
   const VkFormat depthFormat = mScopeDepth.view ? mScopeDepth.format : VK_FORMAT_UNDEFINED;
   const U32 topo = topologyClass(primType);
   key = fnv1a(key, &shaderId, sizeof(shaderId));
   key = fnv1a(key, &stateHash, sizeof(stateHash));
   key = fnv1a(key, &declId, sizeof(declId));
   key = fnv1a(key, &mScopeColorCount, sizeof(mScopeColorCount));
   for (U32 i = 0; i < mScopeColorCount; i++)
   {
      const VkFormat colorFormat = mScopeColors[i].view ? mScopeColors[i].format : VK_FORMAT_UNDEFINED;
      key = fnv1a(key, &colorFormat, sizeof(colorFormat));
   }
   key = fnv1a(key, &depthFormat, sizeof(depthFormat));
   key = fnv1a(key, &mScopeSamples, sizeof(mScopeSamples));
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
   // D3D11 and GL take zBias as a fraction of the depth range, counted in
   // D24 steps (depthMul).
   VkDepthBiasRepresentationInfoEXT biasRep = { VK_STRUCTURE_TYPE_DEPTH_BIAS_REPRESENTATION_INFO_EXT };
   biasRep.depthBiasRepresentation = VK_DEPTH_BIAS_REPRESENTATION_FLOAT_EXT;
   if (desc.zBias != 0.0f || desc.zSlopeBias != 0.0f)
   {
      raster.depthBiasEnable = VK_TRUE;
      const F32 d24Steps = F32(S32(desc.zBias * F32((1 << 24) - 1)));
      if (mFeatures.depthBiasFloat)
      {
         // Float representation: the factor is in depth units, whatever
         // the depth format.
         raster.depthBiasConstantFactor = d24Steps / F32((1 << 24) - 1);
         raster.pNext = &biasRep;
      }
      else
         raster.depthBiasConstantFactor = d24Steps;
      raster.depthBiasSlopeFactor = desc.zSlopeBias;
   }
   raster.lineWidth = 1.0f;

   VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
   multisample.rasterizationSamples = mScopeSamples;

   VkPipelineDepthStencilStateCreateInfo depthStencil = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
   const bool hasDepth = mScopeDepth.view != VK_NULL_HANDLE;
   depthStencil.depthTestEnable = (hasDepth && desc.zEnable) ? VK_TRUE : VK_FALSE;
   depthStencil.depthWriteEnable = (hasDepth && desc.zEnable && desc.zWriteEnable) ? VK_TRUE : VK_FALSE;
   depthStencil.depthCompareOp = kCompareOps[desc.zFunc];
   if (hasDepth && desc.stencilEnable && _formatHasStencil(mScopeDepth.format))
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

   // The same blend for every target, as D3D11 has without independent
   // blending; formats that can't blend (some float formats) draw unblended.
   VkFormat colorFormats[MaxColorAttachments];
   VkPipelineColorBlendAttachmentState blends[MaxColorAttachments];
   for (U32 i = 0; i < mScopeColorCount; i++)
   {
      colorFormats[i] = mScopeColors[i].view ? mScopeColors[i].format : VK_FORMAT_UNDEFINED;
      blends[i] = blend;
      if (blend.blendEnable && colorFormats[i] != VK_FORMAT_UNDEFINED)
      {
         VkFormatProperties props;
         vkGetPhysicalDeviceFormatProperties(mPhysicalDevice, colorFormats[i], &props);
         if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT))
            blends[i].blendEnable = VK_FALSE;
      }
   }

   VkPipelineColorBlendStateCreateInfo colorBlend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
   colorBlend.attachmentCount = mScopeColorCount;
   colorBlend.pAttachments = blends;

   const VkDynamicState dynamicStates[] = {
      VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
      VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
   };
   VkPipelineDynamicStateCreateInfo dynamic = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
   dynamic.dynamicStateCount = sizeof(dynamicStates) / sizeof(dynamicStates[0]);
   dynamic.pDynamicStates = dynamicStates;

   VkPipelineRenderingCreateInfo rendering = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
   rendering.colorAttachmentCount = mScopeColorCount;
   rendering.pColorAttachmentFormats = colorFormats;
   if (hasDepth)
   {
      rendering.depthAttachmentFormat = mScopeDepth.format;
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

   Map<U32, VkPipeline>::Iterator compute = mComputePipelines.find(pipelineId);
   if (compute != mComputePipelines.end())
   {
      VkDevice device = mDevice;
      VkPipeline pipeline = compute->value;
      deferDestroy([device, pipeline]() { vkDestroyPipeline(device, pipeline, NULL); });
      mComputePipelines.erase(pipelineId);
   }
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
   _updateRenderTargets();
   if (mStateDirty)
      updateStates();
   if (mCurrentShaderConstBuffer)
      setShaderConstBufferInternal(mCurrentShaderConstBuffer);

   GFXVulkanShader* shader = static_cast<GFXVulkanShader*>(mCurrentShader.getPointer());
   if (!shader || !shader->isValid() || shader->isCompute() || !mCurrentDecl || !mCurrentVkState)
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
      if (!vb)
      {
         // setVertexBuffer(NULL) keeps the last declaration, so a draw that
         // builds its vertices from SV_VertexID still lists this stream.
         // D3D11 reads zeros from an empty slot; the dummy buffer does too.
         buffers[bindingCount] = mDummyVertexBuffer;
         offsets[bindingCount] = 0;
         strides[bindingCount] = 0;
         bindingCount++;
         continue;
      }
      if (!vb->getBinding(buffers[bindingCount], offsets[bindingCount]))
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

      // D3D11 runs without a scissor test. A viewport must be at least
      // 1 px; an empty one draws nothing there, so use an empty scissor.
      VkRect2D scissor = {};
      if (mViewport.extent.x > 0 && mViewport.extent.y > 0)
         scissor.extent = mScopeExtent;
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

   shader->bindResources(cmd, mCurrentConstBuffer, mUnitImages, mCurrentVkState);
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

//-----------------------------------------------------------------------------
// Pipeline cache on disk
//-----------------------------------------------------------------------------

const char* GFXVulkanDevice::smPipelineCacheFile = "data/cache/vulkanPipelines.bin";

void GFXVulkanDevice::_createPipelineCache()
{
   // The data starts with VkPipelineCacheHeaderVersionOne. Drivers are meant
   // to reject a mismatched cache themselves; check it here as well, since
   // not every driver has been careful about that.
   Vector<U8> initial;
   FileStream fs;
   if (Torque::FS::IsFile(smPipelineCacheFile) && fs.open(smPipelineCacheFile, Torque::FS::File::Read))
   {
      const U32 size = fs.getStreamSize();
      if (size >= sizeof(VkPipelineCacheHeaderVersionOne))
      {
         initial.setSize(size);
         fs.read(size, initial.address());
         VkPipelineCacheHeaderVersionOne header;
         dMemcpy(&header, initial.address(), sizeof(header));
         const bool matches = header.headerSize >= sizeof(header) && header.headerSize <= size &&
                              header.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
                              header.vendorID == mDeviceProperties.vendorID &&
                              header.deviceID == mDeviceProperties.deviceID &&
                              dMemcmp(header.pipelineCacheUUID, mDeviceProperties.pipelineCacheUUID, VK_UUID_SIZE) == 0;
         if (!matches)
         {
            Con::printf("Vulkan: %s is from another GPU or driver; starting an empty pipeline cache", smPipelineCacheFile);
            initial.clear();
         }
      }
      fs.close();
   }

   VkPipelineCacheCreateInfo cacheInfo = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
   cacheInfo.initialDataSize = initial.size();
   cacheInfo.pInitialData = initial.empty() ? NULL : initial.address();
   if (vkCreatePipelineCache(mDevice, &cacheInfo, NULL, &mPipelineCache) != VK_SUCCESS && !initial.empty())
   {
      // A damaged file: start empty rather than fail.
      Con::warnf("Vulkan: couldn't use %s; starting an empty pipeline cache", smPipelineCacheFile);
      cacheInfo.initialDataSize = 0;
      cacheInfo.pInitialData = NULL;
      VK_CHECK(vkCreatePipelineCache(mDevice, &cacheInfo, NULL, &mPipelineCache));
   }
   else if (!initial.empty())
      Con::printf("Vulkan: loaded %u bytes of cached pipelines", initial.size());
}

void GFXVulkanDevice::_savePipelineCache()
{
   size_t size = 0;
   if (vkGetPipelineCacheData(mDevice, mPipelineCache, &size, NULL) != VK_SUCCESS || size == 0)
      return;
   Vector<U8> data;
   data.setSize(size);
   if (vkGetPipelineCacheData(mDevice, mPipelineCache, &size, data.address()) != VK_SUCCESS)
      return;

   FileStream fs;
   if (!fs.open(smPipelineCacheFile, Torque::FS::File::Write))
   {
      Con::warnf("Vulkan: couldn't write %s", smPipelineCacheFile);
      return;
   }
   fs.write(U32(size), data.address());
   fs.close();
}

const char* GFXVulkanDevice::interpretDebugResult(long result)
{
   return vkResultToString(VkResult(result));
}

bool GFXVulkanDevice::canFilterLinear(VkFormat format)
{
   Map<U32, bool>::Iterator it = mLinearFilterable.find((U32)format);
   if (it != mLinearFilterable.end())
      return it->value;
   VkFormatProperties props;
   vkGetPhysicalDeviceFormatProperties(mPhysicalDevice, format, &props);
   const bool linear = (props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
   mLinearFilterable.insert((U32)format, linear);
   if (!linear)
      Con::printf("Vulkan: format %d can't be filtered linearly; its images are point sampled", (S32)format);
   return linear;
}

VkSampler GFXVulkanDevice::getPointSampler(const GFXSamplerStateDesc& desc)
{
   GFXSamplerStateDesc point = desc;
   auto toPoint = [](GFXTextureFilterType f) {
      return (f == GFXTextureFilterLinear || f == GFXTextureFilterAnisotropic) ? GFXTextureFilterPoint : f;
   };
   point.magFilter = toPoint(desc.magFilter);
   point.minFilter = toPoint(desc.minFilter);
   point.mipFilter = toPoint(desc.mipFilter);
   point.maxAnisotropy = 1;
   return getSampler(point);
}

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
   // GL applies maxAnisotropy whatever the filter; materials ask for it that
   // way (linear filter, maxAnisotropy from the preferences).
   const bool aniso = desc.magFilter == GFXTextureFilterAnisotropic || desc.minFilter == GFXTextureFilterAnisotropic ||
                      desc.mipFilter == GFXTextureFilterAnisotropic ||
                      (desc.maxAnisotropy > 1 && desc.minFilter == GFXTextureFilterLinear);
   if (aniso && mFeatures.samplerAnisotropy)
   {
      info.anisotropyEnable = VK_TRUE;
      info.maxAnisotropy = mClampF(F32(getMax(desc.maxAnisotropy, 1U)), 1.0f, mDeviceProperties.limits.maxSamplerAnisotropy);
      if (desc.minFilter == GFXTextureFilterAnisotropic || desc.magFilter == GFXTextureFilterAnisotropic ||
          desc.mipFilter == GFXTextureFilterAnisotropic)
      {
         info.magFilter = VK_FILTER_LINEAR;
         info.minFilter = VK_FILTER_LINEAR;
         info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
      }
   }
   if (desc.samplerFunc != GFXCmpNever)
   {
      info.compareEnable = VK_TRUE;
      info.compareOp = kCompareOps[desc.samplerFunc];
   }
   info.minLod = 0.0f;
   // A mip filter of None samples only the top level, as GL does. (D3D11 has
   // no None case: its filter chain falls through to anisotropic, all mips.)
   info.maxLod = desc.mipFilter == GFXTextureFilterNone ? 0.25f : VK_LOD_CLAMP_NONE;

   // Core Vulkan has three fixed border colours. Others need
   // VK_EXT_custom_border_color; without it, pick the closest fixed one.
   const ColorI& c = desc.borderColor;
   const bool transparentBlack = c.red == 0 && c.green == 0 && c.blue == 0 && c.alpha == 0;
   const bool opaqueBlack = c.red == 0 && c.green == 0 && c.blue == 0 && c.alpha == 255;
   const bool opaqueWhite = c.red == 255 && c.green == 255 && c.blue == 255 && c.alpha == 255;
   VkSamplerCustomBorderColorCreateInfoEXT customBorder = { VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT };
   if (transparentBlack)
      info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
   else if (opaqueBlack)
      info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
   else if (opaqueWhite)
      info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
   else if (mFeatures.customBorderColor && mCustomBorderWithoutFormat &&
            mCustomBorderSamplers < mMaxCustomBorderSamplers)
   {
      // Only samplers that can reach the border need the custom colour.
      const bool usesBorder = desc.addressModeU == GFXAddressBorder || desc.addressModeV == GFXAddressBorder ||
                              desc.addressModeW == GFXAddressBorder;
      if (usesBorder)
      {
         const LinearColorF lc(c);
         customBorder.customBorderColor.float32[0] = lc.red;
         customBorder.customBorderColor.float32[1] = lc.green;
         customBorder.customBorderColor.float32[2] = lc.blue;
         customBorder.customBorderColor.float32[3] = lc.alpha;
         customBorder.format = VK_FORMAT_UNDEFINED;
         info.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
         info.pNext = &customBorder;
         mCustomBorderSamplers++;
      }
      else
         info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
   }
   else
   {
      if (c.alpha < 128)
         info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
      else if (U32(c.red) + c.green + c.blue >= 384)
         info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
      else
         info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
      const bool usesBorder = desc.addressModeU == GFXAddressBorder || desc.addressModeV == GFXAddressBorder ||
                              desc.addressModeW == GFXAddressBorder;
      if (usesBorder && !mWarnedBorderColor)
      {
         mWarnedBorderColor = true;
         Con::warnf("Vulkan: border colour (%d %d %d %d) isn't supported by this device; using the closest of black, white or transparent",
                    c.red, c.green, c.blue, c.alpha);
      }
   }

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

GFXVertexBuffer* GFXVulkanDevice::allocComputeVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                                           const void* data)
{
   if (!mComputeSupported || !mRayTracingCaps.bufferDeviceAddress || !numVerts)
      return NULL;
   GFXVulkanVertexBuffer* buffer = new GFXVulkanVertexBuffer(this, numVerts, vertexFormat, vertSize, GFXBufferTypeStatic,
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
      // the positions a compute shader writes, for acceleration structure builds
      (mRayTracingCaps.accelerationStructures ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0));
   buffer->registerResourceWithDevice(this);
   if (!buffer->getDeviceAddress())
   {
      delete buffer;
      return NULL;
   }
   if (data)
   {
      void* dest;
      buffer->lock(0, numVerts, &dest);
      dMemcpy(dest, data, vertSize * numVerts);
      buffer->unlock();
   }
   return buffer;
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

void GFXVulkanDevice::copyResource(GFXTextureObject* pDst, GFXCubemap* pSrc, const U32 face)
{
   // One face of a cubemap, every mip, into a 2D texture (probe baking).
   AssertFatal(pDst && pSrc, "GFXVulkanDevice::copyResource - null texture");
   GFXVulkanImage& dst = static_cast<GFXVulkanTextureObject*>(pDst)->getImage();
   GFXVulkanImage& src = static_cast<GFXVulkanCubemap*>(pSrc)->getImage();
   if (!dst.isValid() || !src.isValid() || face >= src.layers)
      return;

   VkCommandBuffer cmd = dst.beginTransfer(true);
   dst.copyFrom(cmd, src, face, 0, 1, getMin(dst.mipLevels, src.mipLevels));
   dst.endTransfer(cmd);
}

//-----------------------------------------------------------------------------
// Compute
//-----------------------------------------------------------------------------

void GFXVulkanDevice::setStorageTexture(U32 unit, GFXTextureObject* texture, U32 mip)
{
   if (unit >= MaxStorageUnits)
      return;
   GFXVulkanTextureObject* tex = static_cast<GFXVulkanTextureObject*>(texture);
   GFXVulkanImage* image = tex ? &tex->getImage() : NULL;
   if (image && (!image->isValid() || !image->canStore() || mip >= image->mipLevels))
   {
      Con::errorf("GFXVulkanDevice::setStorageTexture - texture can't be written by compute (needs the UnorderedAccess profile flag)");
      image = NULL;
   }
   mStorageImages[unit] = image;
   mStorageMips[unit] = image ? mip : 0;
}

VkPipeline GFXVulkanDevice::_getComputePipeline(GFXVulkanShader* shader)
{
   Map<U32, VkPipeline>::Iterator it = mComputePipelines.find(shader->getPipelineId());
   if (it != mComputePipelines.end())
      return it->value;

   VkComputePipelineCreateInfo info = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
   info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
   info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
   info.stage.module = shader->getModule(GFXVulkanShader::StageCompute);
   info.stage.pName = "main";
   info.layout = shader->getPipelineLayout();

   VkPipeline pipeline = VK_NULL_HANDLE;
   if (!VK_CHECK(vkCreateComputePipelines(mDevice, mPipelineCache, 1, &info, NULL, &pipeline)))
      pipeline = VK_NULL_HANDLE;
   mComputePipelines.insert(shader->getPipelineId(), pipeline);
   return pipeline;
}

void GFXVulkanDevice::dispatch(U32 groupsX, U32 groupsY, U32 groupsZ)
{
   GFXVulkanShader* shader = static_cast<GFXVulkanShader*>(mCurrentShader.getPointer());
   if (!mComputeSupported || !shader || !shader->isCompute())
   {
      AssertWarn(false, "GFXVulkanDevice::dispatch - no compute shader is set");
      return;
   }
   if (groupsX == 0 || groupsY == 0 || groupsZ == 0)
      return;

   // Compute runs outside dynamic rendering, as copies do.
   endRendering();
   if (mStateDirty)
      updateStates();
   if (mCurrentShaderConstBuffer)
      setShaderConstBufferInternal(mCurrentShaderConstBuffer);

   VkPipeline pipeline = _getComputePipeline(shader);
   if (!pipeline)
      return;
   VkCommandBuffer cmd = getCommandBuffer();
   vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);

   // The written mips leave SHADER_READ_ONLY_OPTIMAL for the dispatch. While
   // they do, any texture unit naming the same image reads the dummy, as a
   // D3D11 SRV is unbound when the same resource is bound as a UAV.
   // An unset register writes the dummy storage image.
   GFXVulkanImage* images[MaxStorageUnits];
   U32 mips[MaxStorageUnits];
   for (U32 i = 0; i < MaxStorageUnits; i++)
   {
      images[i] = mStorageImages[i] ? mStorageImages[i] : mDummyStorageImage;
      mips[i] = mStorageImages[i] ? mStorageMips[i] : 0;
   }
   const Vector<U32>& storageUnits = shader->getStorageUnits();
   for (U32 i = 0; i < storageUnits.size(); i++)
   {
      GFXVulkanImage* image = images[storageUnits[i]];
      if (image && !image->attached)
      {
         image->beginStorage(cmd, mips[storageUnits[i]]);
         image->attached = true;
      }
   }

   shader->bindResources(cmd, mCurrentConstBuffer, mUnitImages, mCurrentVkState,
                         VK_PIPELINE_BIND_POINT_COMPUTE, images, mips);
   vkCmdDispatch(cmd, groupsX, groupsY, groupsZ);
   mDeviceStatistics.mDrawCalls++;

   for (U32 i = 0; i < storageUnits.size(); i++)
   {
      GFXVulkanImage* image = images[storageUnits[i]];
      if (image && image->attached)
      {
         image->endStorage(cmd, mips[storageUnits[i]]);
         image->attached = false;
      }
   }
}

U32 GFXVulkanDevice::getBindlessIndex(GFXTextureObject* texture) const
{
   GFXVulkanTextureObject* tex = static_cast<GFXVulkanTextureObject*>(texture);
   if (!tex || !tex->getImage().isValid() || tex->getImage().bindlessIndex == GFXVulkanImage::InvalidBindless)
      return U32_MAX;
   return tex->getImage().bindlessIndex;
}

U32 GFXVulkanDevice::getBindlessIndex(GFXCubemap* cubemap) const
{
   GFXVulkanCubemap* cube = static_cast<GFXVulkanCubemap*>(cubemap);
   if (!cube || !cube->getImage().isValid() || !(cube->getImage().bindlessIndex & BindlessCubeBit) ||
       cube->getImage().bindlessIndex == GFXVulkanImage::InvalidBindless)
      return U32_MAX;
   return cube->getImage().bindlessIndex & ~BindlessCubeBit;
}

//-----------------------------------------------------------------------------
// Bindless texture table
//-----------------------------------------------------------------------------

bool GFXVulkanDevice::_createBindless()
{
   if (!mRayTracingCaps.bindless)
      return false;

   VkPhysicalDeviceVulkan12Properties props12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES };
   VkPhysicalDeviceProperties2 props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
   props.pNext = &props12;
   vkGetPhysicalDeviceProperties2(mPhysicalDevice, &props);
   // Plenty for a level's textures; the limit is millions on desktop GPUs.
   mBindlessCapacity = getMin(16384U, getMin(props12.maxDescriptorSetUpdateAfterBindSampledImages,
                                              props12.maxPerStageDescriptorUpdateAfterBindSampledImages));

   // Cube maps (light cookies, probes) are few; they share the limit.
   mBindlessCubeCapacity = 1024;
   mBindlessCapacity -= getMin(mBindlessCapacity / 2, mBindlessCubeCapacity);

   // Binding 0: 2D textures (HLSL space2 t0); binding 1: cube maps (t1).
   VkDescriptorSetLayoutBinding bindings[2] = {};
   bindings[0].binding = 0;
   bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
   bindings[0].descriptorCount = mBindlessCapacity;
   bindings[0].stageFlags = VK_SHADER_STAGE_ALL;
   bindings[1] = bindings[0];
   bindings[1].binding = 1;
   bindings[1].descriptorCount = mBindlessCubeCapacity;
   const VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                                          VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                          VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
   const VkDescriptorBindingFlags bindingFlags[2] = { flags, flags };
   VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO };
   flagsInfo.bindingCount = 2;
   flagsInfo.pBindingFlags = bindingFlags;
   VkDescriptorSetLayoutCreateInfo layoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
   layoutInfo.pNext = &flagsInfo;
   layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
   layoutInfo.bindingCount = 2;
   layoutInfo.pBindings = bindings;
   if (!VK_CHECK(vkCreateDescriptorSetLayout(mDevice, &layoutInfo, NULL, &mBindlessLayout)))
   {
      mBindlessLayout = VK_NULL_HANDLE;
      return false;
   }

   VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, mBindlessCapacity + mBindlessCubeCapacity };
   VkDescriptorPoolCreateInfo poolInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
   poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
   poolInfo.maxSets = 1;
   poolInfo.poolSizeCount = 1;
   poolInfo.pPoolSizes = &size;
   VkDescriptorSetAllocateInfo allocInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
   allocInfo.descriptorSetCount = 1;
   allocInfo.pSetLayouts = &mBindlessLayout;
   if (!VK_CHECK(vkCreateDescriptorPool(mDevice, &poolInfo, NULL, &mBindlessPool)) ||
       !((allocInfo.descriptorPool = mBindlessPool), VK_CHECK(vkAllocateDescriptorSets(mDevice, &allocInfo, &mBindlessSet))))
   {
      _destroyBindless();
      return false;
   }

   mBindlessNext = 0;
   mBindlessFree.clear();
   mBindlessCubeNext = 0;
   mBindlessCubeFree.clear();
   Con::printf("Vulkan: bindless texture table with %u slots, %u for cube maps", mBindlessCapacity, mBindlessCubeCapacity);
   return true;
}

void GFXVulkanDevice::_destroyBindless()
{
   if (mBindlessPool)
      vkDestroyDescriptorPool(mDevice, mBindlessPool, NULL);
   if (mBindlessLayout)
      vkDestroyDescriptorSetLayout(mDevice, mBindlessLayout, NULL);
   mBindlessPool = VK_NULL_HANDLE;
   mBindlessLayout = VK_NULL_HANDLE;
   mBindlessSet = VK_NULL_HANDLE;
   mBindlessFree.clear();
   mBindlessNext = 0;
   mBindlessCubeFree.clear();
   mBindlessCubeNext = 0;
}

U32 GFXVulkanDevice::registerBindless(VkImageView view, VkImageViewType type)
{
   if (!mBindlessSet || !view)
      return GFXVulkanImage::InvalidBindless;

   const bool cube = type == VK_IMAGE_VIEW_TYPE_CUBE;
   Vector<U32>& freeSlots = cube ? mBindlessCubeFree : mBindlessFree;
   U32& next = cube ? mBindlessCubeNext : mBindlessNext;
   U32 index;
   if (!freeSlots.empty())
   {
      index = freeSlots.last();
      freeSlots.pop_back();
   }
   else if (next < (cube ? mBindlessCubeCapacity : mBindlessCapacity))
      index = next++;
   else
      return GFXVulkanImage::InvalidBindless; // full: the texture just isn't reachable by index

   // The slot is unused by every frame in flight, so it may be written now.
   VkDescriptorImageInfo imageInfo = {};
   imageInfo.imageView = view;
   imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
   VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
   write.dstSet = mBindlessSet;
   write.dstBinding = cube ? 1 : 0;
   write.dstArrayElement = index;
   write.descriptorCount = 1;
   write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
   write.pImageInfo = &imageInfo;
   vkUpdateDescriptorSets(mDevice, 1, &write, 0, NULL);
   return cube ? index | BindlessCubeBit : index;
}

void GFXVulkanDevice::releaseBindless(U32 index)
{
   if (index == GFXVulkanImage::InvalidBindless || !mBindlessSet)
      return;
   // Frames already recorded may still read the slot.
   if (index & BindlessCubeBit)
      deferDestroy([this, index]() { mBindlessCubeFree.push_back(index & ~BindlessCubeBit); });
   else
      deferDestroy([this, index]() { mBindlessFree.push_back(index); });
}
