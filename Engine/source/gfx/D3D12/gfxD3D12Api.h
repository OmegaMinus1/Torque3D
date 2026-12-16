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

#ifndef _GFXD3D12API_H_
#define _GFXD3D12API_H_

// The D3D12 and DXGI headers, for the backend's .cpp files only: the device
// header forward-declares the interfaces it keeps, so the rest of the engine
// never sees Windows headers through it.

#include "platform/tmm_off.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include "platform/tmm_on.h"

#include "gfx/D3D12/gfxD3D12Device.h"

#define GFXD3D12 static_cast<GFXD3D12Device*>(GFXDevice::get())

/// Checks an HRESULT. Failures are logged; a removed device is reported once
/// (with DRED's breadcrumbs when the debug layer is on) and the game quits.
#define D3D12_CHECK(expr) GFXD3D12Device::checkResult((S32)(expr), #expr, __FILE__, __LINE__)

template<class T> inline void d3d12Release(T*& p)
{
   if (p)
   {
      p->Release();
      p = NULL;
   }
}

/// A transition barrier for every subresource of a resource.
inline D3D12_RESOURCE_BARRIER d3d12Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
   D3D12_RESOURCE_BARRIER b = {};
   b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   b.Transition.pResource = resource;
   b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   b.Transition.StateBefore = before;
   b.Transition.StateAfter = after;
   return b;
}

#endif // _GFXD3D12API_H_
