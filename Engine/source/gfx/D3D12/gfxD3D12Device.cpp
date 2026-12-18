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
#include "gfx/D3D12/gfxD3D12Pipeline.h"
#include "gfx/gfxAccelStructure.h"
#include "materials/shaderData.h"
#include "shaderGen/shaderGen.h"
#include "gfx/screenshot.h"
#include "gfx/video/videoCapture.h"
#include "core/util/safeDelete.h"
#include "windowManager/platformWindow.h"
#include "windowManager/platformWindowMgr.h"
#include "console/engineAPI.h"

#include <stdlib.h>

GFXAdapter::CreateDeviceInstanceDelegate GFXD3D12Device::mCreateDeviceInstance(GFXD3D12Device::createInstance);
GFXD3D12Device* GFXD3D12Device::smInstance = NULL;
bool GFXD3D12Device::smDeviceLost = false;
static VideoFrameGrabber* sFrameGrabber = NULL;   ///< movie frames (GFXD3D12FrameGrabber, below)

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
     mDsvHeap(NULL),
     mDsvDescSize(0),
     mCurrentDsv(0),
     mCurrentDsvFormat(0),
     mCurrentDsvStencil(false),
     mTargetImageCount(0),
     mDefaultDepth(NULL),
     mSrvHeap(NULL),
     mSrvDescSize(0),
     mSrvDirty(true),
     mRtvDescSize(0),
     mCurrentRtvCount(0),
     mDebugLayer(false),
     mAllowTearing(false),
     mDebugCallbackCookie(0),
     mDebugMessages(0),
     mVideoMemoryMB(0),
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
   for (U32 i = 0; i < GS_COUNT; i++)
      mModelViewProjSC[i] = NULL;
   for (U32 i = 0; i < 8; i++)
      mCurrentRtvFormats[i] = DXGI_FORMAT_UNKNOWN;
   mStateBlock = NULL;
   mVertexDecl = NULL;
   mComputeRootSignature = NULL;
   mNullUav = U32_MAX;
   mArenaState = D3D12_RESOURCE_STATE_COMMON;
   mArenaStateSerial = 0;
   mPersistentHeap = NULL;
   mPersistentGen = 1;
   mPersistentHigh = 2;   // view 0 stays unused: address 0 means none
   mBindlessNext = 0;
   mBindlessCubeNext = 0;
   mMipShaderFailed = false;
   mDevice5 = NULL;
   mCmdList4 = NULL;
   dMemset(mScratch, 0, sizeof(mScratch));
   mCompactInfo = NULL;
   mCompactReadback = NULL;
   mCompactMapped = NULL;
   mCompactInfoSerial = 0;
   mCompactCopyPending = false;
   for (U32 i = 0; i < MaxAccelUnits; i++)
      mBoundAccel[i] = 0;
   mAccelUpdateBarrierSerial = 0;
   for (U32 i = 0; i < StorageUnits; i++)
   {
      mStorageImages[i] = NULL;
      mStorageUavs[i] = U32_MAX;
   }
   for (U32 i = 0; i < FramesInFlight; i++)
      mSlotEpoch[i] = 0;
   mRootSignature = NULL;
   mViewPage = 0;
   mViewDescSize = 0;
   mSamplerHeap = NULL;
   mSamplerUsed = 0;
   mSamplerDescSize = 0;
   mSamplerGeneration = 0;
   mNullSrv = U32_MAX;
   for (U32 i = 0; i <= D3D12_SRV_DIMENSION_TEXTURECUBEARRAY; i++)
      mNullSrvs[i] = U32_MAX;
   dMemset(mSrvDims, 0, sizeof(mSrvDims));
   mTableDimKey = 0;
   mNullCbvBuffer = NULL;
   mNullCbv = 0;
   mHeapsBound = false;
   mRootSignatureBound = false;
   for (U32 i = 0; i < MaxAccelUnits; i++)
      mBoundAccel[i] = 0;
   mBoundPipeline = NULL;
   mBoundTopology = U32_MAX;
   mBoundSamplerTable = U32_MAX;
   mBoundStencilRef = U32_MAX;
   mScissorSet = false;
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

   if (sFrameGrabber)
   {
      // At shutdown the video capture singleton may be gone before the device.
      if (VideoCapture* vidcap = ManagedSingleton<VideoCapture>::instanceOrNull())
         vidcap->setFrameGrabber(NULL);
      delete sFrameGrabber;
      sFrameGrabber = NULL;
   }

   _releaseAll();
   smInstance = NULL;
}

/// The debug layer's messages, into the console.
static void __stdcall d3d12DebugMessage(D3D12_MESSAGE_CATEGORY category, D3D12_MESSAGE_SEVERITY severity,
                                        D3D12_MESSAGE_ID id, LPCSTR description, void* context)
{
   if (severity == D3D12_MESSAGE_SEVERITY_INFO || severity == D3D12_MESSAGE_SEVERITY_MESSAGE)
      return;
   // Clears without an optimized clear value given at creation: only slower,
   // and the engine clears targets to many colours.
   if (id == D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE ||
       id == D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE)
      return;
   static_cast<GFXD3D12Device*>(context)->noteDebugMessage();
   const bool error = severity == D3D12_MESSAGE_SEVERITY_CORRUPTION || severity == D3D12_MESSAGE_SEVERITY_ERROR;
   if (error)
      Con::errorf("D3D12 debug layer: [%d] %s", (S32)id, description);
   else
      Con::warnf("D3D12 debug layer: [%d] %s", (S32)id, description);
}

//-----------------------------------------------------------------------------
// PIX GPU captures from a script. TORQUE_D3D12_PIX=1 loads PIX's capturer
// (the newest under %ProgramFiles%\Microsoft PIX) before the device is made,
// as Microsoft's PIXLoadLatestWinPixGpuCapturerLibrary does; a game started
// from PIX has it already. pixCaptureFrames() then captures the next frames
// to a .wpix file, so a test can capture a chosen moment.
//-----------------------------------------------------------------------------

static void loadPixCapturer()
{
   if (GetModuleHandleW(L"WinPixGpuCapturer.dll"))
      return;
   WCHAR root[MAX_PATH];
   if (!GetEnvironmentVariableW(L"ProgramFiles", root, MAX_PATH))
      return;
   WCHAR pattern[MAX_PATH];
   swprintf_s(pattern, L"%s\\Microsoft PIX\\*", root);
   WIN32_FIND_DATAW found;
   HANDLE find = FindFirstFileW(pattern, &found);
   if (find == INVALID_HANDLE_VALUE)
   {
      Con::warnf("D3D12: TORQUE_D3D12_PIX is set but PIX is not installed");
      return;
   }
   // Version folders (2612.02) sort by name.
   WCHAR newest[MAX_PATH] = L"";
   do
   {
      if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != L'.' &&
          wcscmp(found.cFileName, newest) > 0)
         wcscpy_s(newest, found.cFileName);
   } while (FindNextFileW(find, &found));
   FindClose(find);
   WCHAR dll[MAX_PATH];
   swprintf_s(dll, L"%s\\Microsoft PIX\\%s\\WinPixGpuCapturer.dll", root, newest);
   if (LoadLibraryW(dll))
      Con::printf("D3D12: PIX GPU capturer loaded (PIX %ls)", newest);
   else
      Con::warnf("D3D12: could not load %ls", dll);
}

DefineEngineFunction(pixCaptureFrames, bool, (const char* fileName, S32 frames), (1),
   "Captures the next frames to a PIX .wpix file. Needs the D3D12 device and PIX's capturer: "
   "start with TORQUE_D3D12_PIX=1 or from PIX.\n"
   "@param fileName where the capture goes (a relative path is under the game folder)\n"
   "@param frames how many frames\n"
   "@return true if the capture was requested")
{
   HMODULE capturer = GetModuleHandleW(L"WinPixGpuCapturer.dll");
   if (!capturer || !GFXD3D12Device::getInstance())
   {
      Con::errorf("pixCaptureFrames: needs the D3D12 device with PIX's capturer loaded (TORQUE_D3D12_PIX=1)");
      return false;
   }
   typedef HRESULT(WINAPI* CaptureNextFrameFn)(PCWSTR, UINT32);
   CaptureNextFrameFn captureNextFrame = (CaptureNextFrameFn)GetProcAddress(capturer, "CaptureNextFrame");
   if (!captureNextFrame)
      return false;
   char full[1024];
   Platform::makeFullPathName(fileName, full, sizeof(full));
   WCHAR path[1024];
   if (!MultiByteToWideChar(CP_UTF8, 0, full, -1, path, 1024))
      return false;
   for (WCHAR* p = path; *p; p++)
      if (*p == L'/')
         *p = L'\\';
   const HRESULT hr = captureNextFrame(path, (UINT32)getMax(frames, 1));
   if (FAILED(hr))
   {
      Con::errorf("pixCaptureFrames: CaptureNextFrame failed (0x%08x)", (U32)hr);
      return false;
   }
   Con::printf("pixCaptureFrames: capturing %d frame(s) to %s", getMax(frames, 1), full);
   return true;
}

bool GFXD3D12Device::_createDevice()
{   // TORQUE_D3D12_DEBUG=1: the debug layer and DRED; 2 adds GPU-based
   // validation (slow; for hunting bugs).
   const char* debugEnv = getenv("TORQUE_D3D12_DEBUG");
   const S32 debugLevel = debugEnv ? dAtoi(debugEnv) : 0;
   const char* pixEnv = getenv("TORQUE_D3D12_PIX");
   if (pixEnv && dAtoi(pixEnv) > 0)
      loadPixCapturer();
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
   mVideoMemoryMB = (U32)(desc.DedicatedVideoMemory >> 20);
   // The driver's version, as DXGI reports it for the user-mode driver.
   LARGE_INTEGER umd;
   if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
      mDriverVersion = String::ToString("%u.%u.%u.%u", (U32)HIWORD(umd.HighPart), (U32)LOWORD(umd.HighPart),
                                        (U32)HIWORD(umd.LowPart), (U32)LOWORD(umd.LowPart));
   const bool created = D3D12_CHECK(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&mD3DDevice)));
   adapter->Release();
   if (!created)
      return false;
   mD3DDevice->SetName(L"Torque D3D12 device");
   Con::printf("D3D12: %s, %u MB dedicated video memory, driver %s", getAdapter().getName(), mVideoMemoryMB, mDriverVersion.c_str());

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

   D3D12_DESCRIPTOR_HEAP_DESC dsvDesc = {};
   dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
   dsvDesc.NumDescriptors = MaxDsvs;
   if (!D3D12_CHECK(mD3DDevice->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&mDsvHeap))))
      return false;
   mDsvHeap->SetName(L"Torque DSV heap");
   mDsvDescSize = mD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
   mFreeDsvs.reserve(MaxDsvs);
   for (S32 i = MaxDsvs - 1; i >= 0; i--)
      mFreeDsvs.push_back((U32)i);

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

   D3D12_DESCRIPTOR_HEAP_DESC persistentDesc = {};
   persistentDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
   persistentDesc.NumDescriptors = PersistentViews;
   if (!D3D12_CHECK(mD3DDevice->CreateDescriptorHeap(&persistentDesc, IID_PPV_ARGS(&mPersistentHeap))))
      return false;
   mPersistentHeap->SetName(L"Torque persistent views (CPU)");

   return _createDrawResources();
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

   // Addresses in shaders: ResourceDescriptorHeap (6.6) over raw views, and 64-bit integers.
   D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1 = {};
   const bool int64 = SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options1, sizeof(options1))) &&
                      options1.Int64ShaderOps;
   mRayTracingCaps = RayTracingCaps();
   mRayTracingCaps.int64 = int64;
   mRayTracingCaps.bufferDeviceAddress = int64 && mShaderModel >= 0x66 && mBindingTier >= (U32)D3D12_RESOURCE_BINDING_TIER_3;
   // The bindless tables are read the same way.
   mRayTracingCaps.bindless = mRayTracingCaps.bufferDeviceAddress;
   mRayTracingCaps.maxBindlessTextures = mRayTracingCaps.bindless ? (U32)Bindless2DCount : 0;
   // DXR: acceleration structures from tier 1.0, inline ray queries (in any
   // stage) from 1.1. The ray tracing shaders also read by address.
   mRayTracingCaps.accelerationStructures = mRaytracingTier >= (U32)D3D12_RAYTRACING_TIER_1_0 &&
                                            mRayTracingCaps.bufferDeviceAddress;
   mRayTracingCaps.rayQuery = mRayTracingCaps.accelerationStructures &&
                              mRaytracingTier >= (U32)D3D12_RAYTRACING_TIER_1_1 && mShaderModel >= 0x65;
   if (mRayTracingCaps.accelerationStructures)
   {
      mRayTracingCaps.maxInstances = D3D12_RAYTRACING_MAX_INSTANCES_PER_TOP_LEVEL_ACCELERATION_STRUCTURE;
      mRayTracingCaps.maxPrimitives = D3D12_RAYTRACING_MAX_PRIMITIVES_PER_BOTTOM_LEVEL_ACCELERATION_STRUCTURE;
   }

   Con::printf("D3D12: feature level %u_%u, raytracing tier %u.%u, shader model %u.%u, binding tier %u: %s the ray tracing gate",
               (mFeatureLevel >> 12) & 0xF, (mFeatureLevel >> 8) & 0xF,
               mRaytracingTier / 10, mRaytracingTier % 10,
               mShaderModel >> 4, mShaderModel & 0xF, mBindingTier,
               mPassesRtGate ? "passes" : "fails");
}

/// Screenshots: the window target copies its back buffer out at present
/// while one is pending, as on Vulkan.
class GFXD3D12ScreenShot : public ScreenShot
{
protected:
   GBitmap* _captureBackBuffer() override
   {
      GFXD3D12WindowTarget* target = dynamic_cast<GFXD3D12WindowTarget*>(GFX->getActiveRenderTarget());
      // Outside rendering the active target may be a texture target: use
      // the first window's.
      if (!target && WindowManager && WindowManager->getFirstWindow())
         target = dynamic_cast<GFXD3D12WindowTarget*>(WindowManager->getFirstWindow()->getGFXTarget());
      if (!target)
         return NULL;
      GBitmap* bitmap = target->captureBackBuffer();
      // Nothing copied at the last present: ask for the next one.
      if (!bitmap && !isPending())
         target->requestCapture();
      return bitmap;
   }
};
/// Video capture (startVideoCapture, the movie maker) frames, as on Vulkan:
/// the window target copies the back buffer out at present when asked, ready
/// the next frame; each capture asks for the next one and keeps the one
/// before, so the video runs a frame behind the screen.
class GFXD3D12FrameGrabber : public VideoFrameGrabber
{
   GBitmap* mLast;

   static GFXD3D12WindowTarget* _target()
   {
      GFXD3D12WindowTarget* target = dynamic_cast<GFXD3D12WindowTarget*>(GFX->getActiveRenderTarget());
      if (!target && WindowManager && WindowManager->getFirstWindow())
         target = dynamic_cast<GFXD3D12WindowTarget*>(WindowManager->getFirstWindow()->getGFXTarget());
      return target;
   }

protected:
   void captureBackBuffer() override
   {
      GFXD3D12WindowTarget* target = _target();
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
      // Frames go out at the encoder's size (mResolution), which can be
      // larger than the back buffer (Theora rounds both sides up to a
      // multiple of 16): the edge pixels repeat into the extra columns and
      // rows.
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
   GFXD3D12FrameGrabber() : mLast(NULL) {}
   ~GFXD3D12FrameGrabber() { delete mLast; }
};


void GFXD3D12Device::init(const GFXVideoMode& mode, PlatformWindow* window){
   if (!_createDevice())
   {
      _releaseAll();
      AssertISV(false, "D3D12: the device could not be created (see the console log)");
      return;
   }

   mCardProfiler = new GFXD3D12CardProfiler(getAdapter().getName(), mDriverVersion, mVideoMemoryMB);
   mCardProfiler->init();

   // Colours are RGBA in memory, as on Vulkan and GL (gfxD3D12Texture.cpp:
   // GFXD3D12InitFormats), where D3D11 swizzles to BGRA.
   GFXVertexColor::setSwizzle(&Swizzles::rgba);
   mDeviceSwizzle32 = &Swizzles::rgba;
   mDeviceSwizzle24 = &Swizzles::rgb;
   GFXD3D12InitFormats();

   gScreenShot = new GFXD3D12ScreenShot();
   if (!sFrameGrabber)
   {
      sFrameGrabber = new GFXD3D12FrameGrabber();
      VIDCAP->setFrameGrabber(sFrameGrabber);
   }

   mInitialized = true;
   deviceInited();
}

void GFXD3D12Device::preDestroy()
{
   // Nothing may be freed while the GPU still uses it.
   if (mD3DDevice)
      flushAndWait();
   for (U32 i = 0; i < GS_COUNT; i++)
   {
      mGenericShaderBuffer[i] = NULL;
      mGenericShader[i] = NULL;
   }
   mCurrentShader = NULL;
   mDefaultStateBlock = NULL;
   mMipShader = NULL;
   mMipStateBlock = NULL;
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

   _destroyAccel();
   _destroyGpuTimers();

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
   d3d12Release(mDsvHeap);
   d3d12Release(mSrvHeap);
   for (U32 i = 0; i < mArena.size(); i++)
      d3d12Release(mArena[i].resource);
   mArena.clear();
   mArenaPending.clear();
   d3d12Release(mPersistentHeap);
   for (Map<U64, ID3D12PipelineState*>::Iterator i = mPipelines.begin(); i != mPipelines.end(); ++i)
      d3d12Release(i->value);
   mPipelines.clear();
   d3d12Release(mRootSignature);
   d3d12Release(mComputeRootSignature);
   for (U32 slot = 0; slot < FramesInFlight; slot++)
   {
      for (U32 i = 0; i < mViewPages[slot].size(); i++)
         d3d12Release(mViewPages[slot][i].heap);
      mViewPages[slot].clear();
   }
   d3d12Release(mSamplerHeap);
   d3d12Release(mNullCbvBuffer);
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

U64 GFXD3D12Device::getCompletedFenceValue() const
{
   return mFence ? mFence->GetCompletedValue() : mFenceValue;
}

void GFXD3D12Device::_waitForFence(U64 value)
{
   if (!mFence || mFence->GetCompletedValue() >= value)
      return;
   const F64 started = _cpuNowMs();
   if (SUCCEEDED(mFence->SetEventOnCompletion(value, (HANDLE)mFenceEvent)))
      WaitForSingleObject((HANDLE)mFenceEvent, INFINITE);
   mCpuWaitThisFrame += _cpuNowMs() - started;
}

void GFXD3D12Device::executeCommandList()
{
   if (!mCmdListOpen)
      return;
   // Every list ends with the targets' images back in the read state: the
   // next list starts with nothing bound (the target is activated again).
   _releaseTargetImages();
   _flushAccelReadback();
   // No query may stay open past the list's end.
   GFXD3D12OcclusionQuery::endActive();
   _endListEvents();
   mCmdListOpen = false;
   if (!D3D12_CHECK(mCmdList->Close()))
      return;
   ID3D12CommandList* lists[] = { mCmdList };
   mQueue->ExecuteCommandLists(1, lists);
}

void GFXD3D12Device::advanceFrame()
{
   _endGpuTimerFrame();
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
   _beginGpuTimerFrame();
   _beginAccelFrame();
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
   _restartListEvents();
   mListSerial++;
   mCurrentRtvCount = 0;
   mCurrentDsv = 0;
   mCurrentDsvFormat = 0;
   mRTDirty = true;
   mViewportDirty = true;
   // Constants live in upload memory recycled with their frame slot: a new
   // list must not point at an older frame's (the zero buffer until set).
   dMemset(mCbvAddress, 0, sizeof(mCbvAddress));
   mCbvDirty = 0x7;
   mSrvDirty = true;
   mHeapsBound = false;
   mRootSignatureBound = false;
   for (U32 i = 0; i < MaxAccelUnits; i++)
      mBoundAccel[i] = 0;
   mBoundPipeline = NULL;
   mBoundTopology = U32_MAX;
   mBoundSamplerTable = U32_MAX;
   mBoundStencilRef = U32_MAX;
   mScissorSet = false;
}

void GFXD3D12Device::_recycleFrame(U32 slot)
{
   // The GPU is done with the slot's descriptors: its first view page is
   // reused, pages a busy frame added go.
   Vector<ViewPage>& views = mViewPages[slot];
   while (views.size() > 1)
   {
      views.last().heap->Release();
      views.pop_back();
   }
   if (views.size())
      views[0].used = PersistentViews;
   if (slot == mFrameSlot)
      mViewPage = 0;
   mSlotEpoch[slot]++;
   _reclaimArena(slot);
   _recycleAccel(slot);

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
         _freePersistentView(pages[i].view);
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
      {
         _freePersistentView(mUploadPages[s][i].view);
         mUploadPages[s][i].resource->Release();
      }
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
         out.view = page.view;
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
   page.view = 0;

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
   if (mRayTracingCaps.bufferDeviceAddress)
      page.view = _allocPersistentView(page.resource, page.size, false);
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

//-----------------------------------------------------------------------------
// Addressable memory
//-----------------------------------------------------------------------------

U32 GFXD3D12Device::_allocPersistentView(ID3D12Resource* buffer, U64 size, bool withUav)
{
   U32 index;
   if (mFreePersistent.size())
   {
      index = mFreePersistent.last();
      mFreePersistent.pop_back();
   }
   else if (mPersistentHigh + 2 <= PersistentRawViews)
   {
      index = mPersistentHigh;
      mPersistentHigh += 2;
   }
   else
   {
      Con::errorf("D3D12: no room for more addressable buffers (%u views)", (U32)PersistentRawViews);
      return 0;
   }

   const U64 start = mPersistentHeap->GetCPUDescriptorHandleForHeapStart().ptr;
   D3D12_CPU_DESCRIPTOR_HANDLE handle;
   handle.ptr = (SIZE_T)(start + (U64)index * mViewDescSize);
   D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
   srv.Format = DXGI_FORMAT_R32_TYPELESS;
   srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
   srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   srv.Buffer.NumElements = (UINT)(size / 4);
   srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
   mD3DDevice->CreateShaderResourceView(buffer, &srv, handle);

   handle.ptr += mViewDescSize;
   D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {};
   uav.Format = DXGI_FORMAT_R32_TYPELESS;
   uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
   uav.Buffer.NumElements = withUav ? (UINT)(size / 4) : 0;
   uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
   mD3DDevice->CreateUnorderedAccessView(withUav ? buffer : NULL, NULL, &uav, handle);

   mPersistentGen++;
   // The page in use sees it now (nothing recorded reads a new index yet);
   // the others when they are bound next.
   if (mHeapsBound)
      _syncPersistentViews();
   return withUav ? index : (index | 0x80000000u);
}

void GFXD3D12Device::_freePersistentView(U32 index)
{
   // Upload pages and arena chunks go only when no recorded work uses them.
   index &= 0x7FFFFFFFu;
   if (index >= 2)
      mFreePersistent.push_back(index);
}

void GFXD3D12Device::_syncPersistentViews()
{
   U32 count = mPersistentHigh;
   if (mBindlessNext)
      count = Bindless2DBase + mBindlessNext;
   if (mBindlessCubeNext)
      count = BindlessCubeBase + mBindlessCubeNext;
   if (!mPersistentHeap || count <= 2)
      return;
   ViewPage& page = mViewPages[mFrameSlot][mViewPage];
   if (page.persistentGen == mPersistentGen)
      return;
   D3D12_CPU_DESCRIPTOR_HANDLE dst = page.heap->GetCPUDescriptorHandleForHeapStart();
   D3D12_CPU_DESCRIPTOR_HANDLE src = mPersistentHeap->GetCPUDescriptorHandleForHeapStart();
   mD3DDevice->CopyDescriptorsSimple(count, dst, src, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
   page.persistentGen = mPersistentGen;
}

U32 GFXD3D12Device::_arenaCurrentState()
{
   // Buffers decay to COMMON when a submitted list finishes.
   if (mArenaStateSerial != mListSerial)
   {
      mArenaState = D3D12_RESOURCE_STATE_COMMON;
      mArenaStateSerial = mListSerial;
   }
   return mArenaState;
}

void GFXD3D12Device::setArenaState(U32 state)
{
   const U32 from = _arenaCurrentState();
   if (from == state || !mCmdListOpen)
      return;
   Vector<D3D12_RESOURCE_BARRIER> barriers;
   barriers.setSize(mArena.size());
   for (U32 i = 0; i < mArena.size(); i++)
      barriers[i] = d3d12Transition(mArena[i].resource, (D3D12_RESOURCE_STATES)from, (D3D12_RESOURCE_STATES)state);
   if (barriers.size())
      mCmdList->ResourceBarrier(barriers.size(), barriers.address());
   mArenaState = state;
}

bool GFXD3D12Device::allocArena(U32 size, ArenaAlloc& out)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !size)
      return false;
   // 256 bytes apart: vertex buffers and constants may start anywhere in one.
   size = (size + 255) & ~255u;
   for (U32 c = 0; c < mArena.size(); c++)
   {
      Vector<ArenaRange>& free = mArena[c].free;
      for (U32 i = 0; i < free.size(); i++)
      {
         if (free[i].size < size)
            continue;
         out.chunk = c;
         out.offset = free[i].offset;
         out.size = size;
         free[i].offset += size;
         free[i].size -= size;
         if (!free[i].size)
            free.erase(i);
         return true;
      }
   }

   // A new chunk; a big request gets one of its own size.
   ArenaChunk chunk;
   chunk.size = getMax((U32)ArenaChunkBytes, (size + 0xFFFF) & ~0xFFFFu);
   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   D3D12_RESOURCE_DESC desc = {};
   desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width = chunk.size;
   desc.Height = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
   chunk.resource = NULL;
   if (!D3D12_CHECK(mD3DDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                        NULL, IID_PPV_ARGS(&chunk.resource))))
      return false;
   chunk.resource->SetName(L"Torque addressable memory");
   chunk.gpu = chunk.resource->GetGPUVirtualAddress();
   chunk.view = _allocPersistentView(chunk.resource, chunk.size, true);
   if (!chunk.view)
   {
      chunk.resource->Release();
      return false;
   }
   // The others may be in another state in this list already.
   const U32 current = _arenaCurrentState();
   if (current != D3D12_RESOURCE_STATE_COMMON && mCmdListOpen)
   {
      D3D12_RESOURCE_BARRIER b = d3d12Transition(chunk.resource, D3D12_RESOURCE_STATE_COMMON, (D3D12_RESOURCE_STATES)current);
      mCmdList->ResourceBarrier(1, &b);
   }
   if (size < chunk.size)
   {
      ArenaRange rest = { size, chunk.size - size };
      chunk.free.push_back(rest);
   }
   mArena.push_back(chunk);
   out.chunk = mArena.size() - 1;
   out.offset = 0;
   out.size = size;
   return true;
}

void GFXD3D12Device::freeArena(const ArenaAlloc& alloc)
{
   if (!alloc.size || alloc.chunk >= mArena.size())
      return;
   ArenaFree f = { alloc, mFrameSlot, mSlotEpoch[mFrameSlot] };
   mArenaPending.push_back(f);
}

U32 GFXD3D12Device::registerBindless(U32 srv, bool cube)
{
   if (!mRayTracingCaps.bindless || srv == U32_MAX || !mPersistentHeap)
      return U32_MAX;
   Vector<U32>& freeSlots = cube ? mBindlessCubeFree : mBindlessFree;
   U32& next = cube ? mBindlessCubeNext : mBindlessNext;
   U32 index;
   if (freeSlots.size())
   {
      index = freeSlots.last();
      freeSlots.pop_back();
   }
   else if (next < (cube ? (U32)BindlessCubeCount : (U32)Bindless2DCount))
      index = next++;
   else
      return U32_MAX;   // full: the texture just isn't reachable by index

   D3D12_CPU_DESCRIPTOR_HANDLE dst;
   dst.ptr = (SIZE_T)(mPersistentHeap->GetCPUDescriptorHandleForHeapStart().ptr +
                      (U64)((cube ? BindlessCubeBase : Bindless2DBase) + index) * mViewDescSize);
   D3D12_CPU_DESCRIPTOR_HANDLE src;
   src.ptr = (SIZE_T)getSrvHandle(srv);
   mD3DDevice->CopyDescriptorsSimple(1, dst, src, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
   mPersistentGen++;
   if (mHeapsBound)
      _syncPersistentViews();
   return cube ? (index | BindlessCubeBit) : index;
}

void GFXD3D12Device::releaseBindless(U32 index)
{
   // Work recorded this frame may still name the slot: it is reused once
   // this slot's frame comes round again.
   if (index == U32_MAX)
      return;
   BindlessFree f = { index, mFrameSlot, mSlotEpoch[mFrameSlot] };
   mBindlessPending.push_back(f);
}

U32 GFXD3D12Device::getBindlessIndex(GFXTextureObject* texture) const
{
   if (!texture)
      return U32_MAX;
   const U32 index = static_cast<GFXD3D12TextureObject*>(texture)->getImage().getBindless();
   return (index & BindlessCubeBit) ? U32_MAX : index;
}

U32 GFXD3D12Device::getBindlessIndex(GFXCubemap* cubemap) const
{
   if (!cubemap)
      return U32_MAX;
   const U32 index = static_cast<GFXD3D12Cubemap*>(cubemap)->getImage().getBindless();
   return (index == U32_MAX || !(index & BindlessCubeBit)) ? U32_MAX : (index & ~BindlessCubeBit);
}

void GFXD3D12Device::_reclaimArena(U32 slot)
{
   for (U32 p = 0; p < mBindlessPending.size(); )
   {
      const BindlessFree& f = mBindlessPending[p];
      if (f.slot != slot || mSlotEpoch[slot] <= f.epoch)
      {
         p++;
         continue;
      }
      if (f.index & BindlessCubeBit)
         mBindlessCubeFree.push_back(f.index & ~BindlessCubeBit);
      else
         mBindlessFree.push_back(f.index);
      mBindlessPending.erase(p);
   }

   // The slot's earlier frame is done, and the other slot's before it.
   for (U32 p = 0; p < mArenaPending.size(); )
   {
      const ArenaFree& f = mArenaPending[p];
      if (f.slot != slot || mSlotEpoch[slot] <= f.epoch)
      {
         p++;
         continue;
      }
      Vector<ArenaRange>& free = mArena[f.alloc.chunk].free;
      U32 i = 0;
      while (i < free.size() && free[i].offset < f.alloc.offset)
         i++;
      ArenaRange r = { f.alloc.offset, f.alloc.size };
      free.insert(i, r);
      if (i + 1 < free.size() && free[i].offset + free[i].size == free[i + 1].offset)
      {
         free[i].size += free[i + 1].size;
         free.erase(i + 1);
      }
      if (i > 0 && free[i - 1].offset + free[i - 1].size == free[i].offset)
      {
         free[i - 1].size += free[i].size;
         free.erase(i);
      }
      mArenaPending.erase(p);
   }
}

/// A part of the arena that shaders read by address.
class GFXD3D12StorageBuffer : public GFXStorageBuffer
{
public:
   GFXD3D12StorageBuffer() : mAddress(0), mSize(0) { dMemset(&mAlloc, 0, sizeof(mAlloc)); }
   ~GFXD3D12StorageBuffer()
   {
      if (GFXD3D12Device* device = GFXD3D12Device::getInstance())
         device->freeArena(mAlloc);
   }
   U64 getAddress() const override { return mAddress; }
   U32 getSize() const override { return mSize; }
   const String describeSelf() const override { return String::ToString("storage buffer, %u bytes", mSize); }

   GFXD3D12Device::ArenaAlloc mAlloc;
   U64 mAddress;
   U32 mSize;
};

GFXStorageBuffer* GFXD3D12Device::createStorageBuffer(const void* data, U32 size)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !size)
      return NULL;
   if (data)
      maybeFlushUploads();
   GFXD3D12StorageBuffer* buffer = new GFXD3D12StorageBuffer();
   if (!allocArena(size, buffer->mAlloc))
   {
      delete buffer;
      return NULL;
   }
   buffer->mSize = size;
   buffer->mAddress = getArenaShaderAddress(buffer->mAlloc);
   if (data && mCmdListOpen)
   {
      UploadAlloc upload;
      if (allocUpload(size, 16, upload))
      {
         dMemcpy(upload.cpu, data, size);
         setArenaState(D3D12_RESOURCE_STATE_COPY_DEST);
         mCmdList->CopyBufferRegion(mArena[buffer->mAlloc.chunk].resource, buffer->mAlloc.offset, upload.resource,
                                    upload.offset, size);
      }
   }
   return buffer;
}

GFXVertexBuffer* GFXD3D12Device::allocComputeVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat, U32 vertSize,
                                                          const void* data)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !numVerts || !vertSize)
      return NULL;
   GFXD3D12VertexBuffer* buffer = new GFXD3D12VertexBuffer(this, numVerts, vertexFormat, vertSize, GFXBufferTypeStatic, NULL);
   if (!buffer->makeAddressable())
   {
      delete buffer;
      return NULL;
   }
   buffer->registerResourceWithDevice(this);
   if (data)
   {
      void* dest = NULL;
      buffer->lock(0, numVerts, &dest);
      if (dest)
         dMemcpy(dest, data, vertSize * numVerts);
      buffer->unlock();
   }
   return buffer;
}

U64 GFXD3D12Device::allocFrameStorage(const void* data, U32 size)
{
   if (!mRayTracingCaps.bufferDeviceAddress || !size)
      return 0;
   UploadAlloc upload;
   if (!allocUpload(size, 16, upload) || !upload.view)
      return 0;
   if (data)
      dMemcpy(upload.cpu, data, size);
   return ((U64)upload.view << 32) | upload.offset;
}

void GFXD3D12Device::storageBufferBarrier()
{
   // Dispatches leave the arena in the unordered access state: their writes
   // are done before what follows reads or writes it. (Draws move it to the
   // read state, which orders them too.)
   if (!mCmdListOpen || !mArena.size() || _arenaCurrentState() != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
      return;
   D3D12_RESOURCE_BARRIER b = {};
   b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
   b.UAV.pResource = NULL;
   mCmdList->ResourceBarrier(1, &b);
}

void GFXD3D12Device::storageBufferWriteBarrier()
{
   // Nothing to add: earlier lists finish before the next starts using the
   // arena (it decays to COMMON in between), and within a list the move to
   // the unordered access state orders the reads before it.
}
void GFXD3D12Device::setConstantBuffer(U32 stage, U32 slot, U64 gpuAddress)
{
   if (stage >= 4 || slot >= 4)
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

U32 GFXD3D12Device::allocDsv()
{
   if (mFreeDsvs.empty())
   {
      Con::errorf("D3D12: the DSV heap is full (%u views)", (U32)MaxDsvs);
      return U32_MAX;
   }
   const U32 index = mFreeDsvs.last();
   mFreeDsvs.pop_back();
   return index;
}

void GFXD3D12Device::freeDsv(U32 index)
{
   if (index < MaxDsvs)
      mFreeDsvs.push_back(index);
}

U64 GFXD3D12Device::getDsvHandle(U32 index) const
{
   return (U64)mDsvHeap->GetCPUDescriptorHandleForHeapStart().ptr + (U64)index * mDsvDescSize;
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

void GFXD3D12Device::_releaseTargetImages()
{
   for (U32 i = 0; i < mTargetImageCount; i++)
      mTargetImages[i]->transition(mTargetImages[i]->getReadState());
   mTargetImageCount = 0;
   // The units that sampled nothing while they were bound may read them now.
   mSrvDirty = true;
}

void GFXD3D12Device::forgetTargetImage(GFXD3D12Image* image)
{
   for (U32 i = 0; i < mTargetImageCount; i++)
   {
      if (mTargetImages[i] != image)
         continue;
      mTargetImages[i] = mTargetImages[--mTargetImageCount];
      i--;
   }
   if (mDefaultDepth == image)
      mDefaultDepth = NULL;
   for (U32 i = 0; i < StorageUnits; i++)
      if (mStorageImages[i] == image)
      {
         mStorageImages[i] = NULL;
         mStorageUavs[i] = U32_MAX;
      }
}

void GFXD3D12Device::setRenderTargetViews(const U64* rtvs, const U32* formats, U32 count, U64 dsv, U32 dsvFormat,
                                          GFXD3D12Image* const* images, GFXD3D12Image* depthImage)
{
   if (!mCmdListOpen)
      return;

   // The last target's images go back to being textures, unless this one
   // binds them again (then they stay as they are: no barrier pair).
   GFXD3D12Image* keep[9];
   U32 keepCount = 0;
   for (U32 i = 0; images && i < count; i++)
      if (images[i])
         keep[keepCount++] = images[i];
   if (depthImage)
      keep[keepCount++] = depthImage;
   for (U32 i = 0; i < mTargetImageCount; i++)
   {
      bool kept = false;
      for (U32 j = 0; j < keepCount; j++)
         kept |= keep[j] == mTargetImages[i];
      if (!kept)
         mTargetImages[i]->transition(mTargetImages[i]->getReadState());
   }
   mTargetImageCount = 0;
   for (U32 i = 0; images && i < count; i++)
      if (images[i])
      {
         images[i]->transition(D3D12_RESOURCE_STATE_RENDER_TARGET);
         mTargetImages[mTargetImageCount++] = images[i];
      }
   if (depthImage)
   {
      depthImage->transition(D3D12_RESOURCE_STATE_DEPTH_WRITE);
      mTargetImages[mTargetImageCount++] = depthImage;
   }
   mSrvDirty = true;

   mCurrentRtvCount = getMin(count, 8U);
   D3D12_CPU_DESCRIPTOR_HANDLE handles[8];
   for (U32 i = 0; i < 8; i++)
      mCurrentRtvFormats[i] = i < mCurrentRtvCount ? formats[i] : DXGI_FORMAT_UNKNOWN;
   for (U32 i = 0; i < mCurrentRtvCount; i++)
   {
      mCurrentRtvs[i] = rtvs[i];
      handles[i].ptr = (SIZE_T)rtvs[i];
   }
   mCurrentDsv = dsv;
   mCurrentDsvFormat = dsv ? dsvFormat : DXGI_FORMAT_UNKNOWN;
   mCurrentDsvStencil = dsvFormat == DXGI_FORMAT_D24_UNORM_S8_UINT || dsvFormat == DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
   D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle;
   dsvHandle.ptr = (SIZE_T)dsv;
   mCmdList->OMSetRenderTargets(mCurrentRtvCount, mCurrentRtvCount ? handles : NULL, FALSE, dsv ? &dsvHandle : NULL);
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

// The command list's BeginEvent/SetMarker take PIX's event data. This writes
// the pix3.h record (WINPIX_EVENT_PIX3BLOB_VERSION) that PIXBeginEvent(list,
// colour, name) makes, without WinPixEventRuntime: an event header, the colour
// and the name as an ANSI string in 8-byte chunks. PIX, RenderDoc and Nsight
// read it; the older wide-string data shows in PIX as deprecated.
namespace
{
   enum { PixBlobVersion = 2, PixBeginEventNoArgs = 0x002, PixSetMarkerNoArgs = 0x008, PixRecordQwords = 64 };

   UINT buildPixRecord(UINT64 (&out)[PixRecordQwords], U32 type, ColorI color, const char* name)
   {
      UINT64* dst = out;
      UINT64* const limit = out + PixRecordQwords - 2;
      *dst++ = ((UINT64)type & 0x3FF) << 10;   // timestamp 0: the GPU times it
      *dst++ = 0xFF000000ull | ((UINT64)color.red << 16) | ((UINT64)color.green << 8) | (UINT64)color.blue;
      // String info: alignment 0, copied in 8-byte chunks, ANSI, not a shortcut.
      *dst++ = (8ull << 55) | (1ull << 54);
      const char* s = name ? name : "";
      bool ended = false;
      while (dst < limit && !ended)
      {
         UINT64 chunk = 0;
         for (U32 k = 0; k < 8; k++)
         {
            const UINT64 ch = (U8)s[k];
            if (!ch)
            {
               ended = true;
               break;
            }
            chunk |= ch << (8 * k);
         }
         *dst++ = chunk;
         s += 8;
      }
      if (!ended)
         *dst++ = 0;   // too long: cut, still terminated
      *dst = 0;
      return (UINT)((U8*)dst - (U8*)out);
   }
}

void GFXD3D12Device::_beginListEvent(const char* name, ColorI color)
{
   UINT64 record[PixRecordQwords];
   const UINT size = buildPixRecord(record, PixBeginEventNoArgs, color, name);
   mCmdList->BeginEvent(PixBlobVersion, record, size);
}
void GFXD3D12Device::_endListEvents()
{
   if (!mCmdList || !mCmdListOpen)
      return;
   for (U32 i = 0; i < mDebugEvents.size(); i++)
      mCmdList->EndEvent();
}

void GFXD3D12Device::_restartListEvents()
{
   for (U32 i = 0; i < mDebugEvents.size(); i++)
      _beginListEvent(mDebugEvents[i].name.c_str(), mDebugEvents[i].color);
}

void GFXD3D12Device::enterDebugEvent(ColorI color, const char* name)
{
   // Guards against a leave that never comes.
   if (!mCmdList || mDebugEvents.size() >= 64)
      return;
   DebugEvent ev;
   ev.name = name ? name : "";
   ev.color = color;
   mDebugEvents.push_back(ev);
   if (mCmdListOpen)
      _beginListEvent(name, color);
}

void GFXD3D12Device::leaveDebugEvent()
{
   if (mDebugEvents.empty())
      return;
   mDebugEvents.pop_back();
   if (mCmdListOpen)
      mCmdList->EndEvent();
}

void GFXD3D12Device::setDebugMarker(ColorI color, const char* name)
{
   if (!mCmdList || !mCmdListOpen)
      return;
   UINT64 record[PixRecordQwords];
   const UINT size = buildPixRecord(record, PixSetMarkerNoArgs, color, name);
   mCmdList->SetMarker(PixBlobVersion, record, size);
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
   // Pipeline states and sampler tables are picked from it at draw time.
   mStateBlock = static_cast<GFXD3D12StateBlock*>(block);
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
   mVertexDecl = static_cast<const GFXD3D12VertexDecl*>(decl);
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
   if (!mScissorSet && mCmdListOpen)
   {
      // D3D12 clips to the scissor rect always; the engine never sets one
      // (D3D11 runs with the scissor test off): cover any target.
      const D3D12_RECT all = { 0, 0, D3D12_VIEWPORT_BOUNDS_MAX, D3D12_VIEWPORT_BOUNDS_MAX };
      mCmdList->RSSetScissorRects(1, &all);
      mScissorSet = true;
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

   D3D12_CLEAR_FLAGS dsFlags = (D3D12_CLEAR_FLAGS)0;
   if (flags & GFXClearZBuffer)
      dsFlags |= D3D12_CLEAR_FLAG_DEPTH;
   if ((flags & GFXClearStencil) && mCurrentDsvStencil)
      dsFlags |= D3D12_CLEAR_FLAG_STENCIL;
   if (dsFlags && mCurrentDsv)
   {
      D3D12_CPU_DESCRIPTOR_HANDLE h;
      h.ptr = (SIZE_T)mCurrentDsv;
      mCmdList->ClearDepthStencilView(h, dsFlags, z, (UINT8)stencil, 0, NULL);
   }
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
   if (_prepareDraw(primType, false))
   {
      // Stream 0's frequency is the instance count, as on D3D11.
      const U32 instances = mVBFrequency[0] ? mVBFrequency[0] : 1;
      mCmdList->DrawInstanced(GFXD3D12IndexCount(primType, primitiveCount), instances, vertexStart, 0);
   }

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount * (mVBFrequency[0] > 1 ? mVBFrequency[0] : 1);
}

void GFXD3D12Device::drawIndexedPrimitive(GFXPrimitiveType primType, U32 startVertex, U32 minIndex, U32 numVerts,
                                          U32 startIndex, U32 primitiveCount)
{
   if (_prepareDraw(primType, true))
   {
      const U32 instances = mVBFrequency[0] ? mVBFrequency[0] : 1;
      mCmdList->DrawIndexedInstanced(GFXD3D12IndexCount(primType, primitiveCount), instances, startIndex, startVertex, 0);
   }

   mDeviceStatistics.mDrawCalls++;
   mDeviceStatistics.mPolyCount += primitiveCount * (mVBFrequency[0] > 1 ? mVBFrequency[0] : 1);
}

//-----------------------------------------------------------------------------
// Shaders
//-----------------------------------------------------------------------------

void GFXD3D12Device::setShader(GFXShader* shader, bool force)
{
   if (shader)
      mCurrentShader = shader;
   else
      setupGenericShaders();
}

void GFXD3D12Device::setupGenericShaders(GenericShaderType type)
{
   AssertFatal(type != GSTargetRestore, "");

   // The same fixed-function shaders as the D3D11 and Vulkan devices.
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
// Root signature, descriptor heaps, pipeline states
//-----------------------------------------------------------------------------

static bool createViewPage(ID3D12Device* device, ID3D12DescriptorHeap** heap)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc = {};
   desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
   desc.NumDescriptors = GFXD3D12Device::ViewPageSize;
   desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
   if (!D3D12_CHECK(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(heap))))
      return false;
   (*heap)->SetName(L"Torque view heap (shader visible)");
   return true;
}

static bool createSamplerHeap(ID3D12Device* device, ID3D12DescriptorHeap** heap)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc = {};
   desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
   desc.NumDescriptors = GFXD3D12Device::SamplerHeapSize;
   desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
   if (!D3D12_CHECK(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(heap))))
      return false;
   (*heap)->SetName(L"Torque sampler heap");
   return true;
}

bool GFXD3D12Device::_createDrawResources()
{
   // One root signature for every graphics shader: b0..b3 per stage as root
   // constant buffer views (the D3D11 register layout), and tables of 16
   // textures and 16 samplers that every stage sees.
   D3D12_ROOT_PARAMETER params[RootParamCount] = {};
   const D3D12_SHADER_VISIBILITY stages[3] = { D3D12_SHADER_VISIBILITY_VERTEX, D3D12_SHADER_VISIBILITY_PIXEL,
                                               D3D12_SHADER_VISIBILITY_GEOMETRY };
   for (U32 stage = 0; stage < 3; stage++)
      for (U32 slot = 0; slot < 4; slot++)
      {
         D3D12_ROOT_PARAMETER& p = params[RootCbvFirst + stage * 4 + slot];
         p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
         p.Descriptor.ShaderRegister = slot;
         p.Descriptor.RegisterSpace = 0;
         p.ShaderVisibility = stages[stage];
      }

   D3D12_DESCRIPTOR_RANGE srvRange = {};
   srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
   srvRange.NumDescriptors = TableSize;
   srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
   params[RootSrvTable].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
   params[RootSrvTable].DescriptorTable.NumDescriptorRanges = 1;
   params[RootSrvTable].DescriptorTable.pDescriptorRanges = &srvRange;
   params[RootSrvTable].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

   D3D12_DESCRIPTOR_RANGE samplerRange = {};
   samplerRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
   samplerRange.NumDescriptors = TableSize;
   samplerRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
   params[RootSamplerTable].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
   params[RootSamplerTable].DescriptorTable.NumDescriptorRanges = 1;
   params[RootSamplerTable].DescriptorTable.pDescriptorRanges = &samplerRange;
   params[RootSamplerTable].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

   // RaytracingAccelerationStructure t0 and t1 in space1, as root views.
   const bool accel = mRayTracingCaps.accelerationStructures;
   for (U32 i = 0; i < MaxAccelUnits; i++)
   {
      D3D12_ROOT_PARAMETER& p = params[RootAccelFirst + i];
      p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      p.Descriptor.ShaderRegister = i;
      p.Descriptor.RegisterSpace = 1;
      p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
   }

   D3D12_ROOT_SIGNATURE_DESC rsDesc = {};
   rsDesc.NumParameters = accel ? (U32)RootParamCount : (U32)RootAccelFirst;
   rsDesc.pParameters = params;
   rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
   if (mRayTracingCaps.bufferDeviceAddress)
      rsDesc.Flags |= D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED;

   ID3DBlob* blob = NULL;
   ID3DBlob* errors = NULL;
   if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)))
   {
      Con::errorf("D3D12: the root signature does not serialize: %s",
                  errors ? (const char*)errors->GetBufferPointer() : "no message");
      d3d12Release(errors);
      return false;
   }
   d3d12Release(errors);
   const bool rsOk = D3D12_CHECK(mD3DDevice->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                                 IID_PPV_ARGS(&mRootSignature)));
   blob->Release();
   if (!rsOk)
      return false;
   mRootSignature->SetName(L"Torque graphics root signature");

   // Shader-visible heaps: a page of views per frame slot to start with,
   // and the sampler heap.
   mViewDescSize = mD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
   for (U32 slot = 0; slot < FramesInFlight; slot++)
   {
      ViewPage page = { NULL, PersistentViews, 0 };
      if (!createViewPage(mD3DDevice, &page.heap))
         return false;
      mViewPages[slot].push_back(page);
   }
   mSamplerDescSize = mD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
   if (!createSamplerHeap(mD3DDevice, &mSamplerHeap))
      return false;

   // What unbound units and constant buffers read: a null texture view of
   // each kind a shader may declare, and a buffer of zeros as big as a
   // constant buffer can be.
   static const D3D12_SRV_DIMENSION nullDims[] = {
      D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_SRV_DIMENSION_TEXTURE2DARRAY, D3D12_SRV_DIMENSION_TEXTURE3D,
      D3D12_SRV_DIMENSION_TEXTURECUBE, D3D12_SRV_DIMENSION_TEXTURECUBEARRAY };
   for (U32 i = 0; i < sizeof(nullDims) / sizeof(nullDims[0]); i++)
   {
      const U32 slot = allocSrv();
      D3D12_SHADER_RESOURCE_VIEW_DESC nullDesc = {};
      nullDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      nullDesc.ViewDimension = nullDims[i];
      nullDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      switch (nullDims[i])
      {
      case D3D12_SRV_DIMENSION_TEXTURE2DARRAY:
         nullDesc.Texture2DArray.MipLevels = 1;
         nullDesc.Texture2DArray.ArraySize = 1;
         break;
      case D3D12_SRV_DIMENSION_TEXTURE3D:
         nullDesc.Texture3D.MipLevels = 1;
         break;
      case D3D12_SRV_DIMENSION_TEXTURECUBE:
         nullDesc.TextureCube.MipLevels = 1;
         break;
      case D3D12_SRV_DIMENSION_TEXTURECUBEARRAY:
         nullDesc.TextureCubeArray.MipLevels = 1;
         nullDesc.TextureCubeArray.NumCubes = 1;
         break;
      default:
         nullDesc.Texture2D.MipLevels = 1;
         break;
      }
      D3D12_CPU_DESCRIPTOR_HANDLE nullHandle;
      nullHandle.ptr = (SIZE_T)getSrvHandle(slot);
      mD3DDevice->CreateShaderResourceView(NULL, &nullDesc, nullHandle);
      noteSrvDimension(slot, nullDims[i]);
      mNullSrvs[nullDims[i]] = slot;
   }
   mNullSrv = mNullSrvs[D3D12_SRV_DIMENSION_TEXTURE2D];

   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   D3D12_RESOURCE_DESC bufDesc = {};
   bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   bufDesc.Width = D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16;
   bufDesc.Height = 1;
   bufDesc.DepthOrArraySize = 1;
   bufDesc.MipLevels = 1;
   bufDesc.SampleDesc.Count = 1;
   bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if (!D3D12_CHECK(mD3DDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufDesc, D3D12_RESOURCE_STATE_COMMON,
                                                        NULL, IID_PPV_ARGS(&mNullCbvBuffer))))
      return false;
   mNullCbvBuffer->SetName(L"Torque zero constants");
   mNullCbv = mNullCbvBuffer->GetGPUVirtualAddress();

   // Compute: b0-b3, the same texture and sampler tables, and u0-u7.
   D3D12_ROOT_PARAMETER cparams[ComputeParamCount] = {};
   for (U32 slot = 0; slot < 4; slot++)
   {
      cparams[slot].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      cparams[slot].Descriptor.ShaderRegister = slot;
      cparams[slot].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
   }
   D3D12_DESCRIPTOR_RANGE uavRange = {};
   uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
   uavRange.NumDescriptors = StorageUnits;
   uavRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
   const D3D12_DESCRIPTOR_RANGE* ranges[3] = { &srvRange, &samplerRange, &uavRange };
   for (U32 i = 0; i < 3; i++)
   {
      D3D12_ROOT_PARAMETER& p = cparams[ComputeSrvTable + i];
      p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      p.DescriptorTable.NumDescriptorRanges = 1;
      p.DescriptorTable.pDescriptorRanges = ranges[i];
      p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
   }
   for (U32 i = 0; i < MaxAccelUnits; i++)
   {
      D3D12_ROOT_PARAMETER& p = cparams[ComputeAccelFirst + i];
      p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      p.Descriptor.ShaderRegister = i;
      p.Descriptor.RegisterSpace = 1;
      p.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
   }
   D3D12_ROOT_SIGNATURE_DESC crsDesc = {};
   crsDesc.NumParameters = accel ? (U32)ComputeParamCount : (U32)ComputeAccelFirst;
   crsDesc.pParameters = cparams;
   if (mRayTracingCaps.bufferDeviceAddress)
      crsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED;
   blob = NULL;
   errors = NULL;
   if (FAILED(D3D12SerializeRootSignature(&crsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)))
   {
      Con::errorf("D3D12: the compute root signature does not serialize: %s",
                  errors ? (const char*)errors->GetBufferPointer() : "no message");
      d3d12Release(errors);
      return false;
   }
   d3d12Release(errors);
   const bool crsOk = D3D12_CHECK(mD3DDevice->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                                  IID_PPV_ARGS(&mComputeRootSignature)));
   blob->Release();
   if (!crsOk)
      return false;
   mComputeRootSignature->SetName(L"Torque compute root signature");

   mNullUav = allocSrv();
   D3D12_UNORDERED_ACCESS_VIEW_DESC nullUav = {};
   nullUav.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
   nullUav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
   D3D12_CPU_DESCRIPTOR_HANDLE nullUavHandle;
   nullUavHandle.ptr = (SIZE_T)getSrvHandle(mNullUav);
   mD3DDevice->CreateUnorderedAccessView(NULL, NULL, &nullUav, nullUavHandle);

   _createAccel();
   _createGpuTimers();
   return true;
}

void GFXD3D12Device::_bindHeaps()
{
   ID3D12DescriptorHeap* heaps[2] = { mViewPages[mFrameSlot][mViewPage].heap, mSamplerHeap };
   mCmdList->SetDescriptorHeaps(2, heaps);
   _syncPersistentViews();
   mHeapsBound = true;
   // Tables point into the heaps that were bound.
   mSrvDirty = true;
   mBoundSamplerTable = U32_MAX;
}

void GFXD3D12Device::_allocViews(U32 count, U64& cpu, U64& gpu)
{
   Vector<ViewPage>& pages = mViewPages[mFrameSlot];
   if (pages[mViewPage].used + count > ViewPageSize)
   {
      // A busy frame: the next page, a new one if the slot has no more.
      mViewPage++;
      if (mViewPage >= pages.size())
      {
         ViewPage page = { NULL, PersistentViews, 0 };
         if (!createViewPage(mD3DDevice, &page.heap))
         {
            // Out of memory: reuse the page; draws may read wrong textures.
            mViewPage--;
            pages[mViewPage].used = PersistentViews;
         }
         else
            pages.push_back(page);
      }
      pages[mViewPage].used = PersistentViews;
      _bindHeaps();
   }
   ViewPage& page = pages[mViewPage];
   cpu = (U64)page.heap->GetCPUDescriptorHandleForHeapStart().ptr + (U64)page.used * mViewDescSize;
   gpu = (U64)page.heap->GetGPUDescriptorHandleForHeapStart().ptr + (U64)page.used * mViewDescSize;
   page.used += count;
}

U32 GFXD3D12Device::_getSamplerTable(GFXD3D12StateBlock* block)
{
   if (block->mSamplerGeneration == mSamplerGeneration)
      return block->mSamplerTable;

   const GFXD3D12StateBlockData& data = block->getData();
   Map<U64, U32>::Iterator found = mSamplerTables.find(data.samplerKey);
   if (found == mSamplerTables.end())
   {
      if (mSamplerUsed + TableSize > SamplerHeapSize)
      {
         // Full: start a new heap. Recorded draws keep the old one until
         // their frames are done.
         ID3D12DescriptorHeap* fresh = NULL;
         if (createSamplerHeap(mD3DDevice, &fresh))
         {
            releaseLater(mSamplerHeap);
            mSamplerHeap = fresh;
         }
         mSamplerUsed = 0;
         mSamplerTables.clear();
         mSamplerGeneration++;
         if (mHeapsBound)
            _bindHeaps();
      }

      const U32 base = mSamplerUsed;
      mSamplerUsed += TableSize;
      for (U32 i = 0; i < TableSize; i++)
      {
         D3D12_CPU_DESCRIPTOR_HANDLE h;
         h.ptr = mSamplerHeap->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)(base + i) * mSamplerDescSize;
         mD3DDevice->CreateSampler(&data.samplers[i], h);
      }
      found = mSamplerTables.insert(data.samplerKey, base);
   }

   block->mSamplerTable = found->value;
   block->mSamplerGeneration = mSamplerGeneration;
   return block->mSamplerTable;
}

ID3D12PipelineState* GFXD3D12Device::_getPipeline(GFXPrimitiveType primType)
{
   GFXD3D12Shader* shader = static_cast<GFXD3D12Shader*>(mCurrentShader.getPointer());
   const D3D12_PRIMITIVE_TOPOLOGY_TYPE topologyType = GFXD3D12TopologyType(primType);

   struct Key
   {
      U32 shader, decl, state, topology, count, depth;
      U32 formats[8];
   } key;
   dMemset(&key, 0, sizeof(key));
   key.shader = shader->getSerial();
   key.decl = mVertexDecl->getId();
   key.state = mStateBlock->getHashValue();
   key.topology = topologyType;
   key.count = mCurrentRtvCount;
   key.depth = mCurrentDsvFormat;
   for (U32 i = 0; i < mCurrentRtvCount; i++)
      key.formats[i] = mCurrentRtvFormats[i];
   const U64 hash = GFXD3D12Hash(GFXD3D12HashSeed, &key, sizeof(key));

   Map<U64, ID3D12PipelineState*>::Iterator found = mPipelines.find(hash);
   if (found != mPipelines.end())
      return found->value;

   const GFXD3D12StateBlockData& state = mStateBlock->getData();
   const GFXD3D12VertexDeclData& decl = mVertexDecl->getData();

   D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
   desc.pRootSignature = mRootSignature;
   const Vector<U8>& vs = shader->getCode(GFXD3D12Shader::StageVertex);
   const Vector<U8>& ps = shader->getCode(GFXD3D12Shader::StagePixel);
   const Vector<U8>& gs = shader->getCode(GFXD3D12Shader::StageGeometry);
   desc.VS.pShaderBytecode = vs.address();
   desc.VS.BytecodeLength = vs.size();
   if (!ps.empty())
   {
      desc.PS.pShaderBytecode = ps.address();
      desc.PS.BytecodeLength = ps.size();
   }
   if (!gs.empty())
   {
      desc.GS.pShaderBytecode = gs.address();
      desc.GS.BytecodeLength = gs.size();
   }

   // The block's blend for every target, without blending where the format
   // can't blend (D3D11 ignores it there; D3D12 refuses the pipeline).
   desc.BlendState = state.blend;
   desc.BlendState.IndependentBlendEnable = mCurrentRtvCount > 1;
   for (U32 i = 0; i < mCurrentRtvCount; i++)
   {
      desc.BlendState.RenderTarget[i] = state.blend.RenderTarget[0];
      if (desc.BlendState.RenderTarget[i].BlendEnable &&
          !(getFormatSupport(mCurrentRtvFormats[i]) & D3D12_FORMAT_SUPPORT1_BLENDABLE))
         desc.BlendState.RenderTarget[i].BlendEnable = FALSE;
      desc.RTVFormats[i] = (DXGI_FORMAT)mCurrentRtvFormats[i];
   }
   desc.NumRenderTargets = mCurrentRtvCount;
   desc.SampleMask = UINT_MAX;
   desc.RasterizerState = state.raster;

   // Without a depth buffer depth and stencil are off (D3D11 ignores them
   // there; D3D12 refuses the pipeline), and stencil without stencil bits.
   desc.DepthStencilState = state.depthStencil;
   desc.DSVFormat = (DXGI_FORMAT)mCurrentDsvFormat;
   if (!mCurrentDsvFormat)
   {
      desc.DepthStencilState.DepthEnable = FALSE;
      desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
      desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
   }
   if (!mCurrentDsvStencil)
      desc.DepthStencilState.StencilEnable = FALSE;

   desc.InputLayout.pInputElementDescs = decl.elements.address();
   desc.InputLayout.NumElements = decl.elements.size();
   desc.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
   desc.PrimitiveTopologyType = topologyType;
   desc.SampleDesc.Count = 1;

   ID3D12PipelineState* pso = NULL;
   if (FAILED(mD3DDevice->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso))))
   {
      // Kept as NULL so the draws that need it skip without trying again.
      Con::errorf("D3D12: no pipeline state for %s / %s", shader->getVertexShaderFile().c_str(),
                  shader->getPixelShaderFile().c_str());
      pso = NULL;
   }
   mPipelines.insert(hash, pso);
   return pso;
}

U32 GFXD3D12Device::_unitSrv(U32 unit, U32 dim) const
{
   // A unit sampling an image being written reads nothing, as D3D11 unbinds
   // it: a bound target, or a storage texture of the next dispatch.
   U32 srv = mCurrentSrv[unit];
   for (U32 t = 0; t < mTargetImageCount && srv != U32_MAX; t++)
      if (mTargetImages[t]->getSrv() == srv)
         srv = U32_MAX;
   for (U32 s = 0; s < StorageUnits && srv != U32_MAX; s++)
      if (mStorageImages[s] && mStorageImages[s]->getSrv() == srv)
         srv = U32_MAX;

   // Nothing, or a view of another kind than the shader reads (a 2D view for
   // a TextureCube is undefined), reads the null view of the shader's kind.
   const U32 nullSrv = dim <= D3D12_SRV_DIMENSION_TEXTURECUBEARRAY && mNullSrvs[dim] != U32_MAX ? mNullSrvs[dim] : mNullSrv;
   if (srv == U32_MAX)
      return nullSrv;
   if (dim && mSrvDims[srv] && mSrvDims[srv] != dim && nullSrv != mNullSrv)
   {
      static U32 sReported[D3D12_SRV_DIMENSION_TEXTURECUBEARRAY + 1] = {};
      const U32 bit = 1u << getMin((U32)mSrvDims[srv], 31u);
      if (!(sReported[dim] & bit))
      {
         sReported[dim] |= bit;
         Con::warnf("D3D12: texture unit %u of %s has a view of dimension %u where the shader reads %u; it reads nothing",
                    unit, mCurrentShader ? mCurrentShader->getPixelShaderFile().c_str() : "", (U32)mSrvDims[srv], dim);
      }
      return nullSrv;
   }
   return srv;
}

void GFXD3D12Device::setStorageTexture(U32 unit, GFXTextureObject* texture, U32 mip)
{
   if (unit >= StorageUnits)
      return;
   GFXD3D12Image* image = texture ? &static_cast<GFXD3D12TextureObject*>(texture)->getImage() : NULL;
   const U32 uav = image ? image->getUav(mip) : U32_MAX;
   if (image && uav == U32_MAX)
      Con::errorf("D3D12: setStorageTexture - texture '%s' (format %d) has no unordered access view",
                  texture->mProfile ? texture->mProfile->getName().c_str() : "", (S32)texture->getFormat());
   mStorageImages[unit] = uav != U32_MAX ? image : NULL;
   mStorageUavs[unit] = uav;
}

ID3D12PipelineState* GFXD3D12Device::_getComputePipeline(GFXD3D12Shader* shader)
{
   struct Key
   {
      U32 kind;
      U32 shader;
   } key = { 0xC0DEC0DE, shader->getSerial() };
   const U64 hash = GFXD3D12Hash(GFXD3D12HashSeed, &key, sizeof(key));
   Map<U64, ID3D12PipelineState*>::Iterator found = mPipelines.find(hash);
   if (found != mPipelines.end())
      return found->value;

   const Vector<U8>& cs = shader->getCode(GFXD3D12Shader::StageCompute);
   D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
   desc.pRootSignature = mComputeRootSignature;
   desc.CS.pShaderBytecode = cs.address();
   desc.CS.BytecodeLength = cs.size();
   ID3D12PipelineState* pso = NULL;
   if (FAILED(mD3DDevice->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso))))
   {
      Con::errorf("D3D12: no compute pipeline state for %s", shader->getComputeShaderFile().c_str());
      pso = NULL;
   }
   mPipelines.insert(hash, pso);
   return pso;
}

void GFXD3D12Device::dispatch(U32 groupsX, U32 groupsY, U32 groupsZ)
{
   if (mStateDirty)
      updateStates();
   if (!mCmdListOpen || smDeviceLost || !groupsX || !groupsY || !groupsZ)
      return;
   GFXD3D12Shader* shader = static_cast<GFXD3D12Shader*>(mCurrentShader.getPointer());
   if (!shader || !shader->isValidForDispatch())
      return;
   ID3D12PipelineState* pso = _getComputePipeline(shader);
   if (!pso)
      return;

   // The bound targets become textures again (a dispatch may read them);
   // the next draw binds them once more.
   _releaseTargetImages();
   mRTDirty = true;

   if (mCurrentShaderConstBuffer)
      setShaderConstBufferInternal(mCurrentShaderConstBuffer);

   // Samplers: the state block's, or the defaults when none was set.
   GFXD3D12StateBlock* block = mStateBlock;
   if (!block)
   {
      if (mDefaultStateBlock.isNull())
         mDefaultStateBlock = createStateBlock(GFXStateBlockDesc());
      block = static_cast<GFXD3D12StateBlock*>(mDefaultStateBlock.getPointer());
   }

   if (!mHeapsBound)
      _bindHeaps();
   const U32 samplerTable = _getSamplerTable(block);
   // Graphics tables are written again for the next draw (heaps may move).
   mSrvDirty = true;

   // Storage textures move to the unordered access state for the dispatch.
   for (U32 i = 0; i < StorageUnits; i++)
      if (mStorageImages[i])
         mStorageImages[i]->transition(D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

   U64 cpu, gpu;
   _allocViews(TableSize + StorageUnits, cpu, gpu);
   D3D12_CPU_DESCRIPTOR_HANDLE srcs[TableSize + StorageUnits];
   UINT ones[TableSize + StorageUnits];
   for (U32 i = 0; i < TableSize; i++)
   {
      srcs[i].ptr = (SIZE_T)getSrvHandle(_unitSrv(i, shader->getTextureDim(i)));
      ones[i] = 1;
   }
   for (U32 i = 0; i < StorageUnits; i++)
   {
      srcs[TableSize + i].ptr = (SIZE_T)getSrvHandle(mStorageUavs[i] != U32_MAX ? mStorageUavs[i] : mNullUav);
      ones[TableSize + i] = 1;
   }
   D3D12_CPU_DESCRIPTOR_HANDLE dst;
   dst.ptr = (SIZE_T)cpu;
   const UINT dstCount = TableSize + StorageUnits;
   mD3DDevice->CopyDescriptors(1, &dst, &dstCount, TableSize + StorageUnits, srcs, ones,
                               D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

   mCmdList->SetComputeRootSignature(mComputeRootSignature);
   for (U32 slot = 0; slot < 4; slot++)
   {
      const U64 address = mCbvAddress[GFXD3D12Shader::StageCompute][slot];
      mCmdList->SetComputeRootConstantBufferView(slot, address ? address : mNullCbv);
   }
   D3D12_GPU_DESCRIPTOR_HANDLE table;
   table.ptr = gpu;
   mCmdList->SetComputeRootDescriptorTable(ComputeSrvTable, table);
   table.ptr = gpu + (U64)TableSize * mViewDescSize;
   mCmdList->SetComputeRootDescriptorTable(ComputeUavTable, table);
   table.ptr = mSamplerHeap->GetGPUDescriptorHandleForHeapStart().ptr + (U64)samplerTable * mSamplerDescSize;
   mCmdList->SetComputeRootDescriptorTable(ComputeSamplerTable, table);
   if (mRayTracingCaps.accelerationStructures)
      for (U32 i = 0; i < MaxAccelUnits; i++)
         mCmdList->SetComputeRootShaderResourceView(ComputeAccelFirst + i, _boundAccelAddress(i));
   mCmdList->SetPipelineState(pso);
   mBoundPipeline = NULL;   // the graphics pipeline is set again at the next draw

   // Shaders may write addressable memory (they read it through its UAVs).
   if (mArena.size())
      setArenaState(D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
   mCmdList->Dispatch(groupsX, groupsY, groupsZ);

   // Back to the read state: the barrier makes the writes visible to all
   // later work, the next dispatch on the same texture included.
   for (U32 i = 0; i < StorageUnits; i++)
      if (mStorageImages[i])
         mStorageImages[i]->transition(mStorageImages[i]->getReadState());
}
void GFXD3D12Device::generateMips(GFXD3D12Image& image)
{
   if (!mCmdListOpen || smDeviceLost || !image.isValid() || image.getMipLevels() < 2)
      return;
   // Levels are drawn, so 3D textures, depth and formats without render
   // target views keep their mips as they are. No level in the demo asks for
   // one (every FPSGameplay level checked); say so once per format if one does.
   if (image.isDepth() || image.getViewType() == GFXD3D12Image::View3D || !image.getRtv(1, 0))
   {
      static U64 sWarned[4] = { 0, 0, 0, 0 };
      const U32 fmt = (U32)image.getGFXFormat();
      if (fmt < 256 && !(sWarned[fmt / 64] & (1ull << (fmt % 64))))
      {
         sWarned[fmt / 64] |= 1ull << (fmt % 64);
         Con::warnf("D3D12: mips of a %s texture (GFX format %u, %ux%u) are not generated",
                    image.isDepth() ? "depth" : image.getViewType() == GFXD3D12Image::View3D ? "3D" : "non-renderable",
                    fmt, image.getLevelWidth(0), image.getLevelHeight(0));
      }
      return;
   }
   if (mMipShader.isNull())
   {
      if (mMipShaderFailed)
         return;
      ShaderData* shaderData = new ShaderData();
      shaderData->setField("DXVertexShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/d3d12MipDownV.hlsl"));
      shaderData->setField("DXPixelShaderFile", ShaderGen::smCommonShaderPath + String("/fixedFunction/d3d12MipDownP.hlsl"));
      shaderData->setField("pixVersion", "5.0");
      shaderData->registerObject();
      Sim::getRootGroup()->addObject(shaderData);
      mMipShader = shaderData->getShader();
      GFXD3D12Shader* compiled = static_cast<GFXD3D12Shader*>(mMipShader.getPointer());
      if (!compiled || !compiled->isValidForDraw() || compiled->getCode(GFXD3D12Shader::StagePixel).empty())
      {
         Con::errorf("D3D12: the mip generation shaders did not compile: textures keep their mips empty");
         mMipShader = NULL;
         mMipShaderFailed = true;
         return;
      }
      GFXStateBlockDesc desc;
      desc.samplersDefined = true;
      desc.samplers[0] = GFXSamplerStateDesc::getClampLinear();
      mMipStateBlock = createStateBlock(desc);
      Con::printf("D3D12: mip generation shaders ready (first use: %ux%u, %u mips, %u layers)",
                  image.getLevelWidth(0), image.getLevelHeight(0), image.getMipLevels(), image.getLayers());
   }
   GFXD3D12Shader* shader = static_cast<GFXD3D12Shader*>(mMipShader.getPointer());

   // A pipeline state per target format.
   const U32 format = GFXD3D12GetFormat(image.getGFXFormat()).target;
   struct Key
   {
      U32 kind;
      U32 shader;
      U32 format;
   } key = { 0x3195D0E1, shader->getSerial(), format };
   const U64 hash = GFXD3D12Hash(GFXD3D12HashSeed, &key, sizeof(key));
   Map<U64, ID3D12PipelineState*>::Iterator found = mPipelines.find(hash);
   ID3D12PipelineState* pso = found != mPipelines.end() ? found->value : NULL;
   if (found == mPipelines.end())
   {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
      desc.pRootSignature = mRootSignature;
      const Vector<U8>& vs = shader->getCode(GFXD3D12Shader::StageVertex);
      const Vector<U8>& ps = shader->getCode(GFXD3D12Shader::StagePixel);
      desc.VS.pShaderBytecode = vs.address();
      desc.VS.BytecodeLength = vs.size();
      desc.PS.pShaderBytecode = ps.address();
      desc.PS.BytecodeLength = ps.size();
      desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      desc.SampleMask = UINT_MAX;
      desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      desc.RasterizerState.DepthClipEnable = TRUE;
      desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      desc.NumRenderTargets = 1;
      desc.RTVFormats[0] = (DXGI_FORMAT)format;
      desc.SampleDesc.Count = 1;
      if (FAILED(mD3DDevice->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso))))
      {
         Con::errorf("D3D12: no mip generation pipeline for DXGI format %u", format);
         pso = NULL;
      }
      mPipelines.insert(hash, pso);
   }
   if (!pso)
      return;

   // The image may be the bound target: every bound image goes back to
   // shader read, and the next draw binds the target again.
   _releaseTargetImages();
   image.transition(image.getReadState());
   mRTDirty = true;

   // A root signature that indexes the heap directly wants the heaps first.
   if (!mHeapsBound)
      _bindHeaps();
   if (!mRootSignatureBound)
   {
      mCmdList->SetGraphicsRootSignature(mRootSignature);
      mRootSignatureBound = true;
      mCbvDirty = 0x7;
      for (U32 i = 0; i < MaxAccelUnits; i++)
         mBoundAccel[i] = 0;
   }
   if (!mHeapsBound)
      _bindHeaps();
   const U32 samplerTable = _getSamplerTable(static_cast<GFXD3D12StateBlock*>(mMipStateBlock.getPointer()));
   D3D12_GPU_DESCRIPTOR_HANDLE samplers;
   samplers.ptr = mSamplerHeap->GetGPUDescriptorHandleForHeapStart().ptr + (U64)samplerTable * mSamplerDescSize;
   mCmdList->SetGraphicsRootDescriptorTable(RootSamplerTable, samplers);
   mBoundSamplerTable = samplerTable;
   mCmdList->SetPipelineState(pso);
   mBoundPipeline = pso;
   mCmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   mBoundTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;

   // Each level goes render target -> back to shader read on its own, so the
   // level being drawn and the one it reads are never in the same state.
   ID3D12Resource* resource = image.getResource();
   const U32 readState = image.getReadState();
   for (U32 layer = 0; layer < image.getLayers(); layer++)
   {
      for (U32 mip = 1; mip < image.getMipLevels(); mip++)
      {
         const U32 srcView = image.getMipSrv(mip - 1, layer);
         const U64 rtv = image.getRtv(mip, layer);
         if (srcView == U32_MAX || !rtv)
            break;

         D3D12_RESOURCE_BARRIER b = d3d12Transition(resource, (D3D12_RESOURCE_STATES)readState,
                                                    D3D12_RESOURCE_STATE_RENDER_TARGET);
         b.Transition.Subresource = image.subresource(mip, layer);
         mCmdList->ResourceBarrier(1, &b);

         U64 cpu, gpu;
         _allocViews(TableSize, cpu, gpu);
         D3D12_CPU_DESCRIPTOR_HANDLE srcs[TableSize];
         UINT ones[TableSize];
         for (U32 i = 0; i < TableSize; i++)
         {
            srcs[i].ptr = (SIZE_T)getSrvHandle(i == 0 ? srcView : mNullSrv);
            ones[i] = 1;
         }
         D3D12_CPU_DESCRIPTOR_HANDLE dst;
         dst.ptr = (SIZE_T)cpu;
         const UINT dstCount = TableSize;
         mD3DDevice->CopyDescriptors(1, &dst, &dstCount, TableSize, srcs, ones, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
         D3D12_GPU_DESCRIPTOR_HANDLE table;
         table.ptr = gpu;
         mCmdList->SetGraphicsRootDescriptorTable(RootSrvTable, table);

         D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle;
         rtvHandle.ptr = (SIZE_T)rtv;
         mCmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, NULL);
         const U32 w = image.getLevelWidth(mip);
         const U32 h = image.getLevelHeight(mip);
         D3D12_VIEWPORT vp = { 0.0f, 0.0f, (F32)w, (F32)h, 0.0f, 1.0f };
         mCmdList->RSSetViewports(1, &vp);
         const D3D12_RECT rect = { 0, 0, (LONG)w, (LONG)h };
         mCmdList->RSSetScissorRects(1, &rect);
         mCmdList->DrawInstanced(3, 1, 0, 0);

         b = d3d12Transition(resource, D3D12_RESOURCE_STATE_RENDER_TARGET, (D3D12_RESOURCE_STATES)readState);
         b.Transition.Subresource = image.subresource(mip, layer);
         mCmdList->ResourceBarrier(1, &b);
      }
   }

   // The engine's targets, viewport, scissor and texture table come back at
   // the next draw.
   mCurrentRtvCount = 0;
   mCurrentDsv = 0;
   mViewportDirty = true;
   mScissorSet = false;
   mSrvDirty = true;
}
bool GFXD3D12Device::_prepareDraw(GFXPrimitiveType primType, bool indexed)
{
   if (mStateDirty)
      updateStates();
   if (!mCmdListOpen || smDeviceLost)
      return false;
   _updateRenderTargets();
   // Draws read addressable memory as vertices or through its views.
   if (mArena.size())
      setArenaState(ArenaReadState);

   GFXD3D12Shader* shader = static_cast<GFXD3D12Shader*>(mCurrentShader.getPointer());
   if (!shader || !shader->isValidForDraw() || !mVertexDecl || !mStateBlock || !mCurrentVB[0] ||
       (indexed && !mCurrentIB))
      return false;
   // Volatile data written in an earlier frame moves into this one's memory;
   // data whose memory was recycled is gone, and the draw with it.
   if (!mCurrentVB[0]->prepareForDraw() || (indexed && !mCurrentIB->prepareForDraw()))
      return false;
   if (mCurrentRtvCount == 0 && !mCurrentDsv)
      return false;

   // Constants go to upload memory at every draw, as on D3D11.
   if (mCurrentShaderConstBuffer)
      setShaderConstBufferInternal(mCurrentShaderConstBuffer);

   ID3D12PipelineState* pso = _getPipeline(primType);
   if (!pso)
      return false;

   // A root signature that indexes the heap directly wants the heaps first.
   if (!mHeapsBound)
      _bindHeaps();
   if (!mRootSignatureBound)
   {
      mCmdList->SetGraphicsRootSignature(mRootSignature);
      mRootSignatureBound = true;
      mCbvDirty = 0x7;
      mSrvDirty = true;
      mBoundSamplerTable = U32_MAX;
      for (U32 i = 0; i < MaxAccelUnits; i++)
         mBoundAccel[i] = 0;
   }
   if (!mHeapsBound)
      _bindHeaps();

   // Samplers first: a new sampler heap binds the heaps again, which marks
   // the texture table to be written again too.
   const U32 samplerTable = _getSamplerTable(mStateBlock);

   // A shader that reads other kinds of textures may need other null views.
   if (shader->getTextureDimKey() != mTableDimKey)
   {
      mTableDimKey = shader->getTextureDimKey();
      mSrvDirty = true;
   }
   if (mSrvDirty)
   {
      U64 cpu, gpu;
      _allocViews(TableSize, cpu, gpu);
      D3D12_CPU_DESCRIPTOR_HANDLE srcs[TableSize];
      UINT ones[TableSize];
      for (U32 i = 0; i < TableSize; i++)
      {
         srcs[i].ptr = (SIZE_T)getSrvHandle(_unitSrv(i, shader->getTextureDim(i)));
         ones[i] = 1;
      }
      D3D12_CPU_DESCRIPTOR_HANDLE dst;
      dst.ptr = (SIZE_T)cpu;
      const UINT dstCount = TableSize;
      mD3DDevice->CopyDescriptors(1, &dst, &dstCount, TableSize, srcs, ones, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
      D3D12_GPU_DESCRIPTOR_HANDLE table;
      table.ptr = gpu;
      mCmdList->SetGraphicsRootDescriptorTable(RootSrvTable, table);
      mSrvDirty = false;
   }

   if (mBoundSamplerTable != samplerTable)
   {
      D3D12_GPU_DESCRIPTOR_HANDLE table;
      table.ptr = mSamplerHeap->GetGPUDescriptorHandleForHeapStart().ptr + (U64)samplerTable * mSamplerDescSize;
      mCmdList->SetGraphicsRootDescriptorTable(RootSamplerTable, table);
      mBoundSamplerTable = samplerTable;
   }

   for (U32 stage = 0; stage < 3; stage++)
   {
      if (!(mCbvDirty & BIT(stage)))
         continue;
      for (U32 slot = 0; slot < 4; slot++)
      {
         const U64 address = mCbvAddress[stage][slot] ? mCbvAddress[stage][slot] : mNullCbv;
         mCmdList->SetGraphicsRootConstantBufferView(RootCbvFirst + stage * 4 + slot, address);
      }
   }
   mCbvDirty = 0;

   // The structures bound now (a top-level one moves to its next buffer
   // with every build).
   if (mRayTracingCaps.accelerationStructures)
      for (U32 i = 0; i < MaxAccelUnits; i++)
      {
         const U64 address = _boundAccelAddress(i);
         if (address != mBoundAccel[i])
         {
            mCmdList->SetGraphicsRootShaderResourceView(RootAccelFirst + i, address);
            mBoundAccel[i] = address;
         }
      }

   if (pso != mBoundPipeline)
   {
      mCmdList->SetPipelineState(pso);
      mBoundPipeline = pso;
   }
   const U32 stencilRef = mStateBlock->getData().stencilRef;
   if (stencilRef != mBoundStencilRef)
   {
      mCmdList->OMSetStencilRef(stencilRef);
      mBoundStencilRef = stencilRef;
   }
   const U32 topology = GFXD3D12Topology(primType);
   if (topology != mBoundTopology)
   {
      mCmdList->IASetPrimitiveTopology((D3D12_PRIMITIVE_TOPOLOGY)topology);
      mBoundTopology = topology;
   }

   // Vertex and index buffers, at every draw: a volatile buffer moves with
   // each lock.
   D3D12_VERTEX_BUFFER_VIEW views[VERTEX_STREAM_COUNT] = {};
   U32 streams = 0;
   for (U32 i = 0; i < VERTEX_STREAM_COUNT; i++)
   {
      GFXD3D12VertexBuffer* vb = mCurrentVB[i];
      if (!vb || (i > 0 && !vb->prepareForDraw()) || !vb->getGpuAddress())
         continue;
      views[i].BufferLocation = vb->getGpuAddress();
      views[i].SizeInBytes = vb->getByteSize();
      views[i].StrideInBytes = vb->mVertexSize;
      vb->noteRead();
      streams = i + 1;
   }
   mCmdList->IASetVertexBuffers(0, streams, views);

   if (indexed)
   {
      D3D12_INDEX_BUFFER_VIEW ib = {};
      ib.BufferLocation = mCurrentIB->getGpuAddress();
      ib.SizeInBytes = mCurrentIB->getByteSize();
      ib.Format = DXGI_FORMAT_R16_UINT;
      mCurrentIB->noteRead();
      mCmdList->IASetIndexBuffer(&ib);
   }
   return true;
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
