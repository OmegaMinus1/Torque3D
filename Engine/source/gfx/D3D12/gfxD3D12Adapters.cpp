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

// Adapter enumeration: the only part of the D3D12 skeleton that calls DXGI
// and D3D12, kept apart so the rest of the backend has no Windows headers
// until it needs them.

#include "platform/platform.h"
#include "gfx/D3D12/gfxD3D12Device.h"
#include "console/console.h"

#include "platform/tmm_off.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3d12.h>
#include "platform/tmm_on.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

/// WORKLIST.md decision 1, as GFXD3D12Device checks it once made: feature level
/// 12_1, DXR tier 1.1 (inline ray queries), shader model 6.6, binding tier 3.
static bool passesRayTracingGate(ID3D12Device* device)
{
   const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_12_1 };
   D3D12_FEATURE_DATA_FEATURE_LEVELS fl = { 1, levels, D3D_FEATURE_LEVEL_12_0 };
   if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &fl, sizeof(fl))) ||
       fl.MaxSupportedFeatureLevel < D3D_FEATURE_LEVEL_12_1)
      return false;
   D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {};
   if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof(o5))) ||
       o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
      return false;
   D3D12_FEATURE_DATA_D3D12_OPTIONS o = {};
   if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &o, sizeof(o))) ||
       o.ResourceBindingTier < D3D12_RESOURCE_BINDING_TIER_3)
      return false;
   D3D12_FEATURE_DATA_SHADER_MODEL sm = { D3D_SHADER_MODEL_6_6 };
   return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm))) &&
          sm.HighestShaderModel >= D3D_SHADER_MODEL_6_6;
}

void GFXD3D12Device::enumerateAdapters(Vector<GFXAdapter*>& adapterList)
{
#ifdef TORQUE_TESTS_ENABLED
   return;
#endif

   IDXGIFactory1* factory = NULL;
   if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))))
   {
      Con::printf("D3D12: no DXGI factory, D3D12 adapter unavailable");
      return;
   }

   IDXGIAdapter1* adapter = NULL;
   for (UINT adapterIndex = 0; factory->EnumAdapters1(adapterIndex, &adapter) != DXGI_ERROR_NOT_FOUND; ++adapterIndex)
   {
      DXGI_ADAPTER_DESC1 desc;
      adapter->GetDesc1(&desc);

      // Feature level 12_0 is the floor. A real device is made and dropped
      // here, so a GPU or driver that can't run D3D12 is never offered, and
      // automatic selection knows which adapters pass the ray tracing gate.
      ID3D12Device* probe = NULL;
      if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), (void**)&probe)) || !probe)
      {
         adapter->Release();
         continue;
      }
      const bool gate = passesRayTracingGate(probe);
      probe->Release();

      GFXAdapter* toAdd = new GFXAdapter;
      toAdd->mType = Direct3D12;
      toAdd->mIndex = adapterIndex;
      toAdd->mCreateDeviceInstanceDelegate = mCreateDeviceInstance;
      toAdd->mShaderModel = 6.0f;
      toAdd->mRayTracingGate = gate;
      // The Microsoft Basic Render Driver (WARP): automatic selection takes it last.
      toAdd->mSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
      dMemcpy(&toAdd->mLUID, &desc.AdapterLuid, sizeof(toAdd->mLUID));

      char name[GFXAdapter::MaxAdapterNameLen];
      if (!WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), NULL, NULL))
         dStrcpy(name, "Unknown adapter", sizeof(name));
      dSprintf(toAdd->mName, sizeof(toAdd->mName), "%s (D3D12)", name);

      // Full-screen modes of the adapter's first output, as D3D11 lists them.
      IDXGIOutput* output = NULL;
      if (SUCCEEDED(adapter->EnumOutputs(0, &output)))
      {
         const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
         UINT numModes = 0;
         if (SUCCEEDED(output->GetDisplayModeList(format, 0, &numModes, NULL)) && numModes)
         {
            Vector<DXGI_MODE_DESC> modes;
            modes.setSize(numModes);
            if (SUCCEEDED(output->GetDisplayModeList(format, 0, &numModes, modes.address())))
            {
               for (UINT m = 0; m < numModes; m++)
               {
                  GFXVideoMode vm;
                  vm.fullScreen = true;
                  vm.bitDepth = 32;
                  vm.refreshRate = modes[m].RefreshRate.Denominator ?
                     modes[m].RefreshRate.Numerator / modes[m].RefreshRate.Denominator : 0;
                  vm.resolution.set(modes[m].Width, modes[m].Height);
                  toAdd->mAvailableModes.push_back(vm);
               }
            }
         }
         output->Release();
      }

      Con::printf("D3D12: found %s%s", toAdd->mName, gate ? ", passes the ray tracing gate" : "");
      adapterList.push_back(toAdd);
      adapter->Release();
   }

   factory->Release();
}
