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
#include "gfx/D3D12/gfxD3D12Device.h"
#include "gfx/D3D12/gfxD3D12Utils.h"
#include "gfx/D3D12/gfxD3D12Buffer.h"
#include "gfx/D3D12/gfxD3D12Texture.h"
#include "gfx/D3D12/gfxD3D12Shader.h"
#include "gfx/D3D12/gfxD3D12Target.h"
#include "gfx/D3D12/gfxD3D12Resources.h"
#include "gfx/D3D12/gfxD3D12Api.h"
#include "gfx/screenshot.h"
#include "core/util/safeDelete.h"
#include "windowManager/platformWindow.h"

#include <stdlib.h>

GFXAdapter::CreateDeviceInstanceDelegate GFXD3D12Device::mCreateDeviceInstance(GFXD3D12Device::createInstance);
GFXD3D12Device* GFXD3D12Device::smInstance = NULL;
bool GFXD3D12Device::smDeviceLost = false;

GFXDevice* GFXD3D12Device::createInstance(U32 adapterIndex)
{
   return new GFXD3D12Device(adapterIndex);
}

//-----------------------------------------------------------------------------
// Lifecycle
//-----------------------------------------------------------------------------

GFXD3D12Device::GFXD3D12Device(U32 adapterIndex)
   : mAdapterIndex(adapterIndex),
     mPixVersion(5.0f),
     mD3DDevice(NULL),
     mFactory(NULL),
     mQueue(NULL),
     mCmdList(NULL),
     mCmdListOpen(false),
     mFence(NULL),
     mFenceEvent(NULL),
     mFenceValue(0),
     mFrameSlot(0),
     mUploadPage(0),
     mUploadBytes(0),
     mVolatilePending(false),
     mCbvDirty(0),
     mCurrentIB(NULL),
     mListSerial(1),
     mRtvHeap(NULL),
     mSrvHeap(NULL),
     mSrvDescSize(0),
     mSrvDirty(true),
     mRtvDescSize(0),
     mCurrentRtvCount(0),
     mDebugLayer(false),
     mAllowTearing(false),
     mDebugCallbackCookie(0),
     mDebugMessages(0),
     mFeatureLevel(0),
     mRaytracingTier(0),
     mShaderModel(0),
     mBindingTier(0),
     mPassesRtGate(false)
{
   for (U32 i = 0; i < FramesInFlight; i++)
   {
      mAllocators[i] = NULL;
      mFrameFence[i] = 0;
   }
   for (U32 i = 0; i < 8; i++)
      mCurrentRtvs[i] = 0;
   dMemset(mCbvAddress, 0, sizeof(mCbvAddress));
   for (U32 i = 0; i < GFX_TEXTURE_STAGE_COUNT; i++)
      mCurrentSrv[i] = U32_MAX;
   for (U32 i = 0; i < VERTEX_STREAM_COUNT; i++)
   {
      mCurrentVB[i] = NULL;
      mVBFrequency[i] = 0;
   }
   mClipRect.set(0, 0, 0, 0);
   mTextureManager = new GFXD3D12TextureManager();
   smInstance = this;
}

GFXD3D12Device::~GFXD3D12Device()
{
   for (VertexDeclMap::Iterator i = mVertexDecls.begin(); i != mVertexDecls.end(); ++i)
      delete i->value;
   mVertexDecls.clear();

   SAFE_DELETE(mCardProfiler);
   SAFE_DELETE(gScreenShot);

   // As on Vulkan: textures still cached by profile (a water object's
   // reflection, say) are otherwise freed by the base manager's destructor,
   // through a pure virtual.
   if (mTextureManager)
      mTextureManager->kill();

   _releaseAll();
   smInstance = NULL;
}

/// The debug layer's messages, into the console.
static void __stdcall d3d12DebugMessage(D3D12_MESSAGE_CATEGORY category, D3D12_MESSAGE_SEVERITY severity,
                                        D3D12_MESSAGE_ID id, LPCSTR description, void* context)
{
   if (severity == D3D12_MESSAGE_SEVERITY_INFO || severity == D3D12_MESSAGE_SEVERITY_MESSAGE)
      return;
   static_cast<GFXD3D12Device*>(context)->noteDebugMessage();
   const bool error = severity == D3D12_MESSAGE_SEVERITY_CORRUPTION || severity == D3D12_MESSAGE_SEVERITY_ERROR;
   if (error)
      Con::errorf("D3D12 debug layer: [%d] %s", (S32)id, description);
   else
      Con::warnf("D3D12 debug layer: [%d] %s", (S32)id, description);
}

bool GFXD3D12Device::_createDevice()
{
   // TORQUE_D3D12_DEBUG=1: the debug layer and DRED; 2 adds GPU-based
   // validation (slow; for hunting bugs).
   const char* debugEnv = getenv("TORQUE_D3D12_DEBUG");
   const S32 debugLevel = debugEnv ? dAtoi(debugEnv) : 0;
   if (debugLevel > 0)
   {
      ID3D12Debug1* debug = NULL;
      if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
      {
         debug->EnableDebugLayer();
         if (debugLevel > 1)
            debug->SetEnableGPUBasedValidation(TRUE);
         debug->Release();
         mDebugLayer = true;
         Con::printf("D3D12: debug layer on%s", debugLevel > 1 ? ", with GPU-based validation" : "");
      }
      else
         Con::warnf("D3D12: TORQUE_D3D12_DEBUG is set but there is no debug layer (install the Graphics Tools optional feature)");

      ID3D12DeviceRemovedExtendedDataSettings* dred = NULL;
      if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dred))))
      {
         dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
         dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
         dred->Release();
      }
   }

   if (!D3D12_CHECK(CreateDXGIFactory2(mDebugLayer ? DXGI_CREATE_FACTORY_DEBUG : 0, IID_PPV_ARGS(&mFactory))))
      return false;

   // The adapter enumerateAdapters listed, found again by its LUID.
   LUID luid;
   dMemcpy(&luid, &getAdapter().mLUID, sizeof(luid));
   IDXGIAdapter1* adapter = NULL;
   if (!D3D12_CHECK(mFactory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter))))
      return false;

   DXGI_ADAPTER_DESC1 desc;
   adapter->GetDesc1(&desc);
   const bool created = D3D12_CHECK(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&mD3DDevice)));
   adapter->Release();
   if (!created)
      return false;
   mD3DDevice->SetName(L"Torque D3D12 device");
   Con::printf("D3D12: %s, %u MB dedicated video memory", getAdapter().getName(), (U32)(desc.DedicatedVideoMemory >> 20));

   if (mDebugLayer)
   {
      ID3D12InfoQueue1* infoQueue = NULL;
      if (SUCCEEDED(mD3DDevice->QueryInterface(IID_PPV_ARGS(&infoQueue))))
      {
         DWORD cookie = 0;
         infoQueue->RegisterMessageCallback(d3d12DebugMessage, D3D12_MESSAGE_CALLBACK_FLAG_NONE, this, &cookie);
         mDebugCallbackCookie = cookie;
         infoQueue->Release();
      }
      else
         Con::warnf("D3D12: no ID3D12InfoQueue1 (Windows 11 needed): debug layer messages go to the debugger only");
   }

   IDXGIFactory5* factory5 = NULL;
   if (SUCCEEDED(mFactory->QueryInterface(IID_PPV_ARGS(&factory5))))
   {
      BOOL tearing = FALSE;
      if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing))))
         mAllowTearing = tearing != FALSE;
      factory5->Release();
   }

   _logCapabilities();

   D3D12_COMMAND_QUEUE_DESC queueDesc = {};
   queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
   if (!D3D12_CHECK(mD3DDevice->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&mQueue))))
      return false;
   mQueue->SetName(L"Torque direct queue");

   for (U32 i = 0; i < FramesInFlight; i++)
   {
      if (!D3D12_CHECK(mD3DDevice->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&mAllocators[i]))))
         return false;
      mAllocators[i]->SetName(i ? L"Torque frame allocator 1" : L"Torque frame allocator 0");
   }
   if (!D3D12_CHECK(mD3DDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, mAllocators[0], NULL,
                                                   IID_PPV_ARGS(&mCmdList))))
      return false;
   mCmdList->SetName(L"Torque frame command list");
   mCmdListOpen = true;

   if (!D3D12_CHECK(mD3DDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&mFence))))
      return false;
   mFence->SetName(L"Torque frame fence");
   mFenceEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
   if (!mFenceEvent)
      return false;

   D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
   rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
   rtvDesc.NumDescriptors = MaxRtvs;
   if (!D3D12_CHECK(mD3DDevice->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&mRtvHeap))))
      return false;
   mRtvHeap->SetName(L"Torque RTV heap");
   mRtvDescSize = mD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
   mFreeRtvs.reserve(MaxRtvs);
   for (S32 i = MaxRtvs - 1; i >= 0; i--)
      mFreeRtvs.push_back((U32)i);

   D3D12_DESCRIPTOR_HEAP_DESC srvDesc = {};
   srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
   srvDesc.NumDescriptors = MaxSrvs;
   if (!D3D12_CHECK(mD3DDevice->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&mSrvHeap))))
      return false;
   mSrvHeap->SetName(L"Torque SRV heap (CPU)");
   mSrvDescSize = mD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
   mFreeSrvs.reserve(MaxSrvs);
   for (S32 i = MaxSrvs - 1; i >= 0; i--)
      mFreeSrvs.push_back((U32)i);

   return true;
}

void GFXD3D12Device::_logCapabilities()
{
   const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0 };
   D3D12_FEATURE_DATA_FEATURE_LEVELS fl = {};
   fl.NumFeatureLevels = sizeof(levels) / sizeof(levels[0]);
   fl.pFeatureLevelsRequested = levels;
   if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &fl, sizeof(fl))))
      mFeatureLevel = (U32)fl.MaxSupportedFeatureLevel;

   D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5 = {};
   if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))))
      mRaytracingTier = (U32)options5.RaytracingTier;

   D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
   if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))))
      mBindingTier = (U32)options.ResourceBindingTier;

   // The highest shader model: ask from the top down; a runtime that doesn't
   // know a model refuses it with E_INVALIDARG.
   const U32 models[] = { 0x69, 0x68, 0x67, 0x66, 0x65, 0x64, 0x63, 0x62, 0x61, 0x60 };
   for (U32 i = 0; i < sizeof(models) / sizeof(models[0]); i++)
   {
      D3D12_FEATURE_DATA_SHADER_MODEL sm = { (D3D_SHADER_MODEL)models[i] };
      if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm))))
      {
         mShaderModel = (U32)sm.HighestShaderModel;
         break;
      }
   }

   // WORKLIST.md decision 1: 12_1, DXR 1.1 (inline ray queries), SM 6.6, binding tier 3.
   mPassesRtGate = mFeatureLevel >= (U32)D3D_FEATURE_LEVEL_12_1 &&
                   mRaytracingTier >= (U32)D3D12_RAYTRACING_TIER_1_1 &&
                   mShaderModel >= 0x66 &&
                   mBindingTier >= (U32)D3D12_RESOURCE_BINDING_TIER_3;

   Con::printf("D3D12: feature level %u_%u, raytracing tier %u.%u, shader model %u.%u, binding tier %u: %s the ray tracing gate",
               (mFeatureLevel >> 12) & 0xF, (mFeatureLevel >> 8) & 0xF,
               mRaytracingTier / 10, mRaytracingTier % 10,
               mShaderModel >> 4, mShaderModel & 0xF, mBindingTier,
               mPassesRtGate ? "passes" : "fails");
}

void GFXD3D12Device::init(const GFXVideoMode& mode, PlatformWindow* window)
{
   if (!_createDevice())
   {
      _releaseAll();
      AssertISV(false, "D3D12: the device could not be created (see the console log)");
      return;
   }

   mCardProfiler = new GFXD3D12CardProfiler(getAdapter().getName());
   mCardProfiler->init();

   // Colours are RGBA in memory, as on Vulkan and GL (gfxD3D12Texture.cpp:
   // GFXD3D12InitFormats), where D3D11 swizzles to BGRA.
   GFXVertexColor::setSwizzle(&Swizzles::rgba);
   mDeviceSwizzle32 = &Swizzles::rgba;
   mDeviceSwizzle24 = &Swizzles::rgb;
   GFXD3D12InitFormats();

   gScreenShot = new ScreenShot();

   mInitialized = true;
   deviceInited();
}

void GFXD3D12Device::preDestroy()
{
   // Nothing may be freed while the GPU still uses it.
   if (mD3DDevice)
      flushAndWait();
   Parent::preDestroy();
}

void GFXD3D12Device::_releaseAll()
{
   if (mQueue && mFence && !smDeviceLost)
   {
      // Last frames still on the GPU: wait for them.
      mFenceValue++;
      if (SUCCEEDED(mQueue->Signal(mFence, mFenceValue)))
         _waitForFence(mFenceValue);
   }

   if (mDebugLayer)
      Con::printf("D3D12: the debug layer reported %u errors and warnings", mDebugMessages);

   for (U32 i = 0; i < FramesInFlight; i++)
   {
      for (U32 j = 0; j < mDeferredRelease[i].size(); j++)
         mDeferredRelease[i][j]->Release();
      mDeferredRelease[i].clear();
   }
   _releaseUploadPages();
   d3d12Release(mRtvHeap);
   d3d12Release(mSrvHeap);
   d3d12Release(mCmdList);
   for (U32 i = 0; i < FramesInFlight; i++)
      d3d12Release(mAllocators[i]);
   d3d12Release(mFence);
   if (mFenceEvent)
   {
      CloseHandle((HANDLE)mFenceEvent);
      mFenceEvent = NULL;
   }
   d3d12Release(mQueue);
   d3d12Release(mD3DDevice);
   d3d12Release(mFactory);
}

//-----------------------------------------------------------------------------
// Frames, fences and descriptors
//-----------------------------------------------------------------------------

void GFXD3D12Device::_waitForFence(U64 value)
{
   if (!mFence || mFence->GetCompletedValue() >= value)
      return;
   if (SUCCEEDED(mFence->SetEventOnCompletion(value, (HANDLE)mFenceEvent)))
      WaitForSingleObject((HANDLE)mFenceEvent, INFINITE);
}

void GFXD3D12Device::executeCommandList()
{
   if (!mCmdListOpen)
      return;
   mCmdListOpen = false;
   if (!D3D12_CHECK(mCmdList->Close()))
      return;
   ID3D12CommandList* lists[] = { mCmdList };
   mQueue->ExecuteCommandLists(1, lists);
}

void GFXD3D12Device::advanceFrame()
{
   executeCommandList();

   mFenceValue++;
   D3D12_CHECK(mQueue->Signal(mFence, mFenceValue));
   mFrameFence[mFrameSlot] = mFenceValue;

   mFrameSlot = (mFrameSlot + 1) % FramesInFlight;
   _waitForFence(mFrameFence[mFrameSlot]);
   _recycleFrame(mFrameSlot);

   D3D12_CHECK(mAllocators[mFrameSlot]->Reset());
   D3D12_CHECK(mCmdList->Reset(mAllocators[mFrameSlot], NULL));
   mCmdListOpen = true;
   _invalidateCommandListState();
}

void GFXD3D12Device::flushAndWait()
{
   executeCommandList();

   mFenceValue++;
   D3D12_CHECK(mQueue->Signal(mFence, mFenceValue));
   _waitForFence(mFenceValue);
   for (U32 i = 0; i < FramesInFlight; i++)
   {
      mFrameFence[i] = mFenceValue;
      _recycleFrame(i);
   }

   D3D12_CHECK(mAllocators[mFrameSlot]->Reset());
   D3D12_CHECK(mCmdList->Reset(mAllocators[mFrameSlot], NULL));
   mCmdListOpen = true;
   _invalidateCommandListState();
}

void GFXD3D12Device::_invalidateCommandListState()
{
   mListSerial++;
   mCurrentRtvCount = 0;
   mRTDirty = true;
   mViewportDirty = true;
   mCbvDirty = 0x7;
   mSrvDirty = true;
}

void GFXD3D12Device::_recycleFrame(U32 slot)
{
   for (U32 i = 0; i < mDeferredRelease[slot].size(); i++)
      mDeferredRelease[slot][i]->Release();
   mDeferredRelease[slot].clear();

   Vector<UploadPage>& pages = mUploadPages[slot];
   for (U32 i = 0; i < pages.size(); i++)
      pages[i].used = 0;
   // A load can grow a slot far past a normal frame: give back the pages
   // beyond what a frame needs.
   U64 kept = 0;
   for (U32 i = 0; i < pages.size(); )
   {
      kept += pages[i].size;
      if (kept > UploadKeepBytes && i > 0)
      {
         pages[i].resource->Release();
         pages.erase(i);
         continue;
      }
      i++;
   }
   if (slot == mFrameSlot)
   {
      mUploadPage = 0;
      mUploadBytes = 0;
      mVolatilePending = false;
   }
}

void GFXD3D12Device::_releaseUploadPages()
{
   for (U32 s = 0; s < FramesInFlight; s++)
   {
      for (U32 i = 0; i < mUploadPages[s].size(); i++)
         mUploadPages[s][i].resource->Release();
      mUploadPages[s].clear();
   }
   mUploadPage = 0;
   mUploadBytes = 0;
}

bool GFXD3D12Device::allocUpload(U64 size, U64 align, UploadAlloc& out)
{
   if (!mD3DDevice || size == 0)
      return false;
   if (align < 16)
      align = 16;

   Vector<UploadPage>& pages = mUploadPages[mFrameSlot];
   for (; mUploadPage < pages.size(); mUploadPage++)
   {
      UploadPage& page = pages[mUploadPage];
      const U64 offset = (page.used + align - 1) & ~(align - 1);
      if (offset + size <= page.size)
      {
         page.used = offset + size;
         out.cpu = page.cpu + offset;
         out.gpu = page.gpu + offset;
         out.resource = page.resource;
         out.offset = offset;
         mUploadBytes += size;
         return true;
      }
   }

   // A new page, big enough for this request.
   UploadPage page;
   page.size = (size + align + 0xFFFF) & ~(U64)0xFFFF;
   if (page.size < UploadPageBytes)
      page.size = UploadPageBytes;
   page.used = 0;
   page.resource = NULL;

   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = D3D12_HEAP_TYPE_UPLOAD;
   D3D12_RESOURCE_DESC desc = {};
   desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width = page.size;
   desc.Height = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if (!D3D12_CHECK(mD3DDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                        NULL, IID_PPV_ARGS(&page.resource))))
      return false;
   page.resource->SetName(L"Torque upload page");
   D3D12_RANGE noRead = { 0, 0 };
   void* cpu = NULL;
   if (!D3D12_CHECK(page.resource->Map(0, &noRead, &cpu)))
   {
      page.resource->Release();
      return false;
   }
   page.cpu = (U8*)cpu;
   page.gpu = page.resource->GetGPUVirtualAddress();
   pages.push_back(page);
   mUploadPage = pages.size() - 1;
   return allocUpload(size, align, out);
}

void GFXD3D12Device::maybeFlushUploads()
{
   if (mUploadBytes < UploadFlushBytes || mVolatilePending || !mCmdListOpen)
      return;
   flushAndWait();
}

void GFXD3D12Device::releaseLater(IUnknown* object)
{
   if (object)
      mDeferredRelease[mFrameSlot].push_back(object);
}

void GFXD3D12Device::setConstantBuffer(U32 stage, U32 slot, U64 gpuAddress)
{
   if (stage >= 3 || slot >= 4)
      return;
   if (mCbvAddress[stage][slot] != gpuAddress)
   {
      mCbvAddress[stage][slot] = gpuAddress;
      mCbvDirty |= BIT(stage);
   }
}

U32 GFXD3D12Device::allocRtv()
{
   if (mFreeRtvs.empty())
   {
      Con::errorf("D3D12: the RTV heap is full (%u views)", (U32)MaxRtvs);
      return U32_MAX;
   }
   const U32 index = mFreeRtvs.last();
   mFreeRtvs.pop_back();
   return index;
}

void GFXD3D12Device::freeRtv(U32 index)
{
   if (index < MaxRtvs)
      mFreeRtvs.push_back(index);
}

U64 GFXD3D12Device::getRtvHandle(U32 index) const
{
   return (U64)mRtvHeap->GetCPUDescriptorHandleForHeapStart().ptr + (U64)index * mRtvDescSize;
}

U32 GFXD3D12Device::allocSrv()
{
   if (mFreeSrvs.empty())
   {
      Con::errorf("D3D12: the SRV heap is full (%u views)", (U32)MaxSrvs);
      return U32_MAX;
   }
   const U32 index = mFreeSrvs.last();
   mFreeSrvs.pop_back();
   return index;
}

void GFXD3D12Device::freeSrv(U32 index)
{
   if (index >= MaxSrvs)
      return;
   // Views are copied into the shader-visible heap when a draw is recorded,
   // so the slot can be reused at once; units still naming it let go.
   for (U32 i = 0; i < GFX_TEXTURE_STAGE_COUNT; i++)
      if (mCurrentSrv[i] == index)
         setTextureSrv(i, U32_MAX);
   mFreeSrvs.push_back(index);
}

U64 GFXD3D12Device::getSrvHandle(U32 index) const
{
   return (U64)mSrvHeap->GetCPUDescriptorHandleForHeapStart().ptr + (U64)index * mSrvDescSize;
}

void GFXD3D12Device::setTextureSrv(U32 unit, U32 srv)
{
   if (unit >= GFX_TEXTURE_STAGE_COUNT || mCurrentSrv[unit] == srv)
      return;
   mCurrentSrv[unit] = srv;
   mSrvDirty = true;
}

U32 GFXD3D12Device::getFormatSupport(U32 dxgiFormat) const
{
   D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
   support.Format = (DXGI_FORMAT)dxgiFormat;
   if (!mD3DDevice || dxgiFormat == DXGI_FORMAT_UNKNOWN ||
       FAILED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))))
      return 0;
   return (U32)support.Support1;
}

void GFXD3D12Device::setRenderTargetViews(const U64* rtvs, U32 count)
{
   mCurrentRtvCount = getMin(count, 8U);
   D3D12_CPU_DESCRIPTOR_HANDLE handles[8];
   for (U32 i = 0; i < mCurrentRtvCount; i++)
   {
      mCurrentRtvs[i] = rtvs[i];
      handles[i].ptr = (SIZE_T)rtvs[i];
   }
   mCmdList->OMSetRenderTargets(mCurrentRtvCount, mCurrentRtvCount ? handles : NULL, FALSE, NULL);
}

//-----------------------------------------------------------------------------
// Errors and device removal
//-----------------------------------------------------------------------------

static const char* d3d12DredOpName(D3D12_AUTO_BREADCRUMB_OP op)
{
   switch (op)
   {
   case D3D12_AUTO_BREADCRUMB_OP_SETMARKER: return "SetMarker";
   case D3D12_AUTO_BREADCRUMB_OP_BEGINEVENT: return "BeginEvent";
   case D3D12_AUTO_BREADCRUMB_OP_ENDEVENT: return "EndEvent";
   case D3D12_AUTO_BREADCRUMB_OP_DRAWINSTANCED: return "DrawInstanced";
   case D3D12_AUTO_BREADCRUMB_OP_DRAWINDEXEDINSTANCED: return "DrawIndexedInstanced";
   case D3D12_AUTO_BREADCRUMB_OP_DISPATCH: return "Dispatch";
   case D3D12_AUTO_BREADCRUMB_OP_COPYBUFFERREGION: return "CopyBufferRegion";
   case D3D12_AUTO_BREADCRUMB_OP_COPYTEXTUREREGION: return "CopyTextureRegion";
   case D3D12_AUTO_BREADCRUMB_OP_COPYRESOURCE: return "CopyResource";
   case D3D12_AUTO_BREADCRUMB_OP_RESOLVESUBRESOURCE: return "ResolveSubresource";
   case D3D12_AUTO_BREADCRUMB_OP_CLEARRENDERTARGETVIEW: return "ClearRenderTargetView";
   case D3D12_AUTO_BREADCRUMB_OP_CLEARDEPTHSTENCILVIEW: return "ClearDepthStencilView";
   case D3D12_AUTO_BREADCRUMB_OP_RESOURCEBARRIER: return "ResourceBarrier";
   case D3D12_AUTO_BREADCRUMB_OP_PRESENT: return "Present";
   case D3D12_AUTO_BREADCRUMB_OP_BUILDRAYTRACINGACCELERATIONSTRUCTURE: return "BuildRaytracingAccelerationStructure";
   case D3D12_AUTO_BREADCRUMB_OP_DISPATCHRAYS: return "DispatchRays";
   default: return "other";
   }
}

void GFXD3D12Device::_reportDeviceRemoved()
{
   if (!mD3DDevice)
      return;
   const HRESULT reason = mD3DDevice->GetDeviceRemovedReason();
   Con::errorf("D3D12: device removed, reason 0x%08X", (U32)reason);

   ID3D12DeviceRemovedExtendedData* dred = NULL;
   if (FAILED(mD3DDevice->QueryInterface(IID_PPV_ARGS(&dred))))
   {
      Con::errorf("D3D12: no DRED breadcrumbs (set TORQUE_D3D12_DEBUG=1 to record them)");
      return;
   }

   D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT crumbs = {};
   if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&crumbs)))
   {
      for (const D3D12_AUTO_BREADCRUMB_NODE* node = crumbs.pHeadAutoBreadcrumbNode; node; node = node->pNext)
      {
         const U32 done = node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0;
         if (done >= node->BreadcrumbCount)
            continue;   // this list finished
         Con::errorf("D3D12: command list '%s' stopped after %u of %u operations; next: %s",
                     node->pCommandListDebugNameA ? node->pCommandListDebugNameA : "?", done, node->BreadcrumbCount,
                     d3d12DredOpName(node->pCommandHistory[done]));
      }
   }

   D3D12_DRED_PAGE_FAULT_OUTPUT fault = {};
   if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&fault)) && fault.PageFaultVA)
      Con::errorf("D3D12: page fault at GPU address 0x%llX", (unsigned long long)fault.PageFaultVA);
   dred->Release();
}

bool GFXD3D12Device::checkResult(S32 result, const char* expr, const char* file, int line)
{
   const HRESULT hr = (HRESULT)result;
   if (SUCCEEDED(hr))
      return true;

   const bool removed = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
                        hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
   if (removed)
   {
      // Every call after a removal fails the same way: say it once.
      if (smDeviceLost)
         return false;
      smDeviceLost = true;
      Con::errorf("D3D12: %s returned 0x%08X (%s:%d): the GPU device was removed, nothing more can be drawn; quitting.",
                  expr, (U32)hr, file, line);
      if (smInstance)
         smInstance->_reportDeviceRemoved();
      Platform::postQuitMessage(1);
      return false;
   }
   if (!smDeviceLost)
      Con::errorf("D3D12: %s failed with 0x%08X (%s:%d)", expr, (U32)hr, file, line);
   return false;
}

void GFXD3D12Device::enumerateVideoModes()
{
   mVideoModes.clear();
   for (U32 i = 0; i < getAdapter().mAvailableModes.size(); i++)
      mVideoModes.push_back(getAdapter().mAvailableModes[i]);
}

//-----------------------------------------------------------------------------
// Debug events
//-----------------------------------------------------------------------------

void GFXD3D12Device::enterDebugEvent(ColorI color, const char* name)
{
   // PIX markers (PIXBeginEvent on the command list) later.
}

void GFXD3D12Device::leaveDebugEvent()
{
}

void GFXD3D12Device::setDebugMarker(ColorI color, const char* name)
{
}

GFXFormat GFXD3D12Device::selectSupportedFormat(GFXTextureProfile* profile, const Vector<GFXFormat>& formats,
                                                bool texture, bool mustblend, bool mustfilter)
{
   // As D3D11 does with CheckFormatSupport.
   U32 features = 0;
   if (texture)
      features |= D3D12_FORMAT_SUPPORT1_TEXTURE2D;
   if (mustblend)
      features |= D3D12_FORMAT_SUPPORT1_BLENDABLE;
   if (mustfilter)
      features |= D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE;

   for (U32 i = 0; i < formats.size(); i++)
   {
      const GFXD3D12FormatInfo& info = GFXD3D12GetFormat(formats[i]);
      if (info.resource == DXGI_FORMAT_UNKNOWN)
         continue;
      if (getFormatSupport(info.isDepth ? info.target : info.srv) & features)
         return formats[i];
   }
   return GFXFormatR8G8B8A8;
}

//-----------------------------------------------------------------------------
// Resource creation
//-----------------------------------------------------------------------------

GFXCubemap* GFXD3D12Device::createCubemap()
{
   GFXD3D12Cubemap* cube = new GFXD3D12Cubemap();
   cube->registerResourceWithDevice(this);
   return cube;
}

GFXCubemapArray* GFXD3D12Device::createCubemapArray()
{
   GFXD3D12CubemapArray* cubeArray = new GFXD3D12CubemapArray();
   cubeArray->registerResourceWithDevice(this);
   return cubeArray;
}

GFXTextureArray* GFXD3D12Device::createTextureArray()
{
   GFXD3D12TextureArray* texArray = new GFXD3D12TextureArray();
   texArray->registerResourceWithDevice(this);
   return texArray;
}

GFXTextureTarget* GFXD3D12Device::allocRenderToTextureTarget(bool genMips)
{
   GFXD3D12TextureTarget* target = new GFXD3D12TextureTarget(genMips);
   target->registerResourceWithDevice(this);
   return target;
}

GFXWindowTarget* GFXD3D12Device::allocWindowTarget(PlatformWindow* window)
{
   AssertFatal(window, "GFXD3D12Device::allocWindowTarget - no window");
   // The first window makes the device, as on the other backends.
   if (!mInitialized)
      init(window->getVideoMode(), window);
   GFXD3D12WindowTarget* target = new GFXD3D12WindowTarget(window);
   target->registerResourceWithDevice(this);
   return target;
}

GFXShader* GFXD3D12Device::createShader()
{
   GFXD3D12Shader* shader = new GFXD3D12Shader();
   shader->registerResourceWithDevice(this);
   return shader;
}

GFXFence* GFXD3D12Device::createFence()
{
   GFXD3D12Fence* fence = new GFXD3D12Fence(this);
   fence->registerResourceWithDevice(this);
   return fence;
}

GFXOcclusionQuery* GFXD3D12Device::createOcclusionQuery()
{
   GFXD3D12OcclusionQuery* query = new GFXD3D12OcclusionQuery(this);
   query->registerResourceWithDevice(this);
   return query;
}

GFXStateBlockRef GFXD3D12Device::createStateBlockInternal(const GFXStateBlockDesc& desc)
{
   return new GFXD3D12StateBlock(desc);
}

GFXVertexBuffer* GFXD3D12Device::allocVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                                   GFXBufferType bufferType, void* data)
{
   GFXD3D12VertexBuffer* buffer = new GFXD3D12VertexBuffer(this, numVerts, vertexFormat, vertSize, bufferType, data);
   buffer->registerResourceWithDevice(this);
   return buffer;
}

GFXPrimitiveBuffer* GFXD3D12Device::allocPrimitiveBuffer(U32 numIndices, U32 numPrimitives,
                                                         GFXBufferType bufferType, void* data)
{
   GFXD3D12PrimitiveBuffer* buffer = new GFXD3D12PrimitiveBuffer(this, numIndices, numPrimitives, bufferType, data);
   buffer->registerResourceWithDevice(this);
   return buffer;
}

GFXVertexDecl* GFXD3D12Device::allocVertexDecl(const GFXVertexFormat* vertexFormat)
{
   const String& key = vertexFormat->getDescription();
   VertexDeclMap::Iterator i = mVertexDecls.find(key);
   if (i != mVertexDecls.end())
      return i->value;

   GFXD3D12VertexDecl* decl = new GFXD3D12VertexDecl(vertexFormat);
   mVertexDecls.insert(key, decl);
   return decl;
}

//-----------------------------------------------------------------------------
// State
//-----------------------------------------------------------------------------

void GFXD3D12Device::setStateBlockInternal(GFXStateBlock* block, bool force)
{
   GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Device::setShaderConstBufferInternal(GFXShaderConstBuffer* buffer)
{
   // As on D3D11, the buffer is (re)activated at every draw: its values go
   // into upload memory then, so later changes don't touch recorded draws.
   if (buffer)
      static_cast<GFXD3D12ShaderConstBuffer*>(buffer)->activate();
}

void GFXD3D12Device::setTextureInternal(U32 textureUnit, const GFXTextureObject* texture)
{
   GFXD3D12TextureObject* tex = const_cast<GFXD3D12TextureObject*>(static_cast<const GFXD3D12TextureObject*>(texture));
   setTextureSrv(textureUnit, tex ? tex->getImage().getSrv() : U32_MAX);
}

void GFXD3D12Device::setVertexDecl(const GFXVertexDecl* decl)
{
}

void GFXD3D12Device::setVertexStream(U32 stream, GFXVertexBuffer* buffer)
{
   if (stream < VERTEX_STREAM_COUNT)
      mCurrentVB[stream] = static_cast<GFXD3D12VertexBuffer*>(buffer);
}

void GFXD3D12Device::setVertexStreamFrequency(U32 stream, U32 frequency)
{
   // Stream 0's frequency is the instance count, as on D3D11.
   if (stream < VERTEX_STREAM_COUNT)
      mVBFrequency[stream] = frequency;
}

void GFXD3D12Device::initStates()
{
}

//-----------------------------------------------------------------------------
// Frames and targets
//-----------------------------------------------------------------------------

bool GFXD3D12Device::beginSceneInternal()
{
   mCanCurrentlyRender = mCmdListOpen && !smDeviceLost;
   return mCanCurrentlyRender;
}

void GFXD3D12Device::endSceneInternal()
{
   mCanCurrentlyRender = false;
}

void GFXD3D12Device::_updateRenderTargets()
{
   if (mRTDirty || (mCurrentRT && mCurrentRT->isPendingState()))
   {
      if (mRTDeactivate)
      {
         mRTDeactivate->deactivate();
         mRTDeactivate = NULL;
      }

      mDeviceStatistics.mRenderTargetChanges++;
      if (mCurrentRT)
         mCurrentRT->activate();
      mRTDirty = false;
   }

   if (mViewportDirty && mCmdListOpen && mViewport.extent.x > 0 && mViewport.extent.y > 0)
   {
      D3D12_VIEWPORT vp;
      vp.TopLeftX = (F32)mViewport.point.x;
      vp.TopLeftY = (F32)mViewport.point.y;
      vp.Width = (F32)mViewport.extent.x;
      vp.Height = (F32)mViewport.extent.y;
      vp.MinDepth = 0.0f;
      vp.MaxDepth = 1.0f;
      mCmdList->RSSetViewports(1, &vp);
   }
   mViewportDirty = false;
}

void GFXD3D12Device::setClipRect(const RectI& inRect)
{
   // As D3D11: the rect goes through the view matrix (tiled screenshots),
   // is clipped to the target, and sets an orthographic projection.
   Point3F pos(inRect.point.x, inRect.point.y, 0.0f);
   Point3F extent(inRect.extent.x, inRect.extent.y, 0.0f);
   getViewMatrix().mulP(pos);
   getViewMatrix().mulV(extent);
   RectI rect(pos.x, pos.y, extent.x, extent.y);

   if (mCurrentRT)
      rect.intersect(RectI(Point2I(0, 0), mCurrentRT->getSize()));
   mClipRect = rect;

   const F32 l = F32(mClipRect.point.x);
   const F32 r = F32(mClipRect.point.x + mClipRect.extent.x);
   const F32 b = F32(mClipRect.point.y + mClipRect.extent.y);
   const F32 t = F32(mClipRect.point.y);

   MatrixF proj(true);
   if (r != l && t != b)
   {
      proj.setColumn(0, Point4F(2.0f / (r - l), 0.0f, 0.0f, 0.0f));
      proj.setColumn(1, Point4F(0.0f, 2.0f / (t - b), 0.0f, 0.0f));
      proj.setColumn(2, Point4F(0.0f, 0.0f, 1.0f, 0.0f));
      proj.setColumn(3, Point4F((l + r) / (l - r), (t + b) / (b - t), 1.0f, 1.0f));
   }
   setProjectionMatrix(proj);

   MatrixF world(true);
   setWorldMatrix(world);

   setViewport(mClipRect);
}

//-----------------------------------------------------------------------------
// Drawing
//-----------------------------------------------------------------------------

void GFXD3D12Device::copyResource(GFXTextureObject* pDst, GFXCubemap* pSrc, const U32 face)
{
   GFXD3D12TextureObject* dst = static_cast<GFXD3D12TextureObject*>(pDst);
   GFXD3D12Cubemap* src = static_cast<GFXD3D12Cubemap*>(pSrc);
   if (!dst || !src || face >= 6)
      return;
   dst->getImage().copyFrom(src->getImage(), face, 0, 1, dst->getImage().getMipLevels());
}

void GFXD3D12Device::clear(U32 flags, const LinearColorF& color, F32 z, U32 stencil)
{
   // Render target changes are applied here, as on the other devices.
   _updateRenderTargets();
   if (!mCmdListOpen)
      return;

   if (flags & GFXClearTarget)
   {
      const FLOAT c[4] = { color.red, color.green, color.blue, color.alpha };
      for (U32 i = 0; i < mCurrentRtvCount; i++)
      {
         D3D12_CPU_DESCRIPTOR_HANDLE h;
         h.ptr = (SIZE_T)mCurrentRtvs[i];
         mCmdList->ClearRenderTargetView(h, c, 0, NULL);
      }
   }

   // Milestone 3: depth and stencil targets.
   if (flags & (GFXClearZBuffer | GFXClearStencil))
      GFXD3D12_NOT_IMPLEMENTED();
}

void GFXD3D12Device::clearColorAttachment(const U32 attachment, const LinearColorF& color)
{
   _updateRenderTargets();
   if (!mCmdListOpen || attachment >= mCurrentRtvCount)
      return;
   const FLOAT c[4] = { color.red, color.green, color.blue, color.alpha };
   D3D12_CPU_DESCRIPTOR_HANDLE h;
   h.ptr = (SIZE_T)mCurrentRtvs[attachment];
   mCmdList->ClearRenderTargetView(h, c, 0, NULL);
}

void GFXD3D12Device::drawPrimitive(GFXPrimitiveType primType, U32 vertexStart, U32 primitiveCount)
{
   if (mStateDirty)
      updateStates();
   GFXD3D12_NOT_IMPLEMENTED();

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount;
}

void GFXD3D12Device::drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                                          U32 startIndex, U32 primitiveCount)
{
   if (mStateDirty)
      updateStates();
   GFXD3D12_NOT_IMPLEMENTED();

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount;
}

//-----------------------------------------------------------------------------
// Registration with GFXInit
//-----------------------------------------------------------------------------

class GFXD3D12RegisterDevice
{
public:
   GFXD3D12RegisterDevice()
   {
      GFXInit::getRegisterDeviceSignal().notify(&GFXD3D12Device::enumerateAdapters);
   }
};

static GFXD3D12RegisterDevice pD3D12RegisterDevice;
