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

// Compute over bound buffers on D3D11 (GFXDevice::supportsBufferCompute):
// DirectCompute cs_5_0 shaders that read raw buffers (ByteAddressBuffer,
// t slots) and write vertex buffers through raw views (RWByteAddressBuffer,
// u slots). TSComputeSkin skins shape instances with it.

#include "platform/platform.h"
#include "gfx/D3D11/gfxD3D11Device.h"
#include "gfx/D3D11/gfxD3D11VertexBuffer.h"
#include "gfx/gfxAccelStructure.h"
#include "console/console.h"
#include "platform/profiler.h"

namespace
{
   /// A raw buffer compute shaders read (GFXDevice::createComputeInput).
   class GFXD3D11ComputeInput : public GFXStorageBuffer
   {
   public:
      ID3D11Buffer* mBuffer = NULL;
      ID3D11ShaderResourceView* mView = NULL;
      U32 mSize = 0;
      bool mDynamic = false;

      ~GFXD3D11ComputeInput()
      {
         SAFE_RELEASE(mView);
         SAFE_RELEASE(mBuffer);
      }

      U64 getAddress() const override { return 0; }
      U32 getSize() const override { return mSize; }
      const String describeSelf() const override
      {
         return String::ToString("D3D11 compute input, %u bytes%s", mSize, mDynamic ? ", dynamic" : "");
      }
   };

   /// Raw views count 32-bit elements.
   U32 rawSize(U32 size)
   {
      return getMax((size + 3) & ~3u, 16u);
   }
}

bool GFXD3D11Device::supportsBufferCompute() const
{
   return mD3DDevice != NULL && !mComputeShaderTarget.isEmpty();
}

GFXStorageBuffer* GFXD3D11Device::createComputeInput(const void* data, U32 size, bool dynamic)
{
   if (!supportsBufferCompute() || !size)
      return NULL;

   const U32 bytes = rawSize(size);
   D3D11_BUFFER_DESC desc = {};
   desc.ByteWidth = bytes;
   // Dynamic inputs are rewritten with UpdateSubresource, which keeps each dispatch's copy apart.
   desc.Usage = dynamic || !data ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
   desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
   desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;

   // The initial data is padded to the buffer's size.
   Vector<U8> padded;
   D3D11_SUBRESOURCE_DATA init = {};
   if (data)
   {
      padded.setSize(bytes);
      dMemset(padded.address(), 0, bytes);
      dMemcpy(padded.address(), data, size);
      init.pSysMem = padded.address();
   }

   GFXD3D11ComputeInput* input = new GFXD3D11ComputeInput();
   input->mSize = bytes;
   input->mDynamic = dynamic;
   HRESULT hr = mD3DDevice->CreateBuffer(&desc, data ? &init : NULL, &input->mBuffer);
   if (SUCCEEDED(hr))
   {
      D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
      view.Format = DXGI_FORMAT_R32_TYPELESS;
      view.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
      view.BufferEx.FirstElement = 0;
      view.BufferEx.NumElements = bytes / 4;
      view.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
      hr = mD3DDevice->CreateShaderResourceView(input->mBuffer, &view, &input->mView);
   }
   if (FAILED(hr))
   {
      Con::errorf("GFXD3D11Device::createComputeInput - can't make a %u byte buffer (%s)", bytes, interpretDebugResult(hr));
      delete input;
      return NULL;
   }
   return input;
}

bool GFXD3D11Device::updateComputeInput(GFXStorageBuffer* buffer, const void* data, U32 size)
{
   GFXD3D11ComputeInput* input = static_cast<GFXD3D11ComputeInput*>(buffer);
   if (!input || !input->mDynamic || !data || !size || size > input->mSize)
      return false;
   D3D11_BOX box = {};
   box.left = 0;
   box.right = size;
   box.top = 0;
   box.bottom = 1;
   box.front = 0;
   box.back = 1;
   mD3DDeviceContext->UpdateSubresource(input->mBuffer, 0, &box, data, size, 0);
   return true;
}

void GFXD3D11Device::setComputeInput(U32 slot, GFXStorageBuffer* buffer)
{
   ID3D11ShaderResourceView* view = buffer ? static_cast<GFXD3D11ComputeInput*>(buffer)->mView : NULL;
   mD3DDeviceContext->CSSetShaderResources(slot, 1, &view);
}

void GFXD3D11Device::setComputeOutput(U32 slot, GFXVertexBuffer* buffer)
{
   AssertFatal(slot < 8, "GFXD3D11Device::setComputeOutput - bad slot");
   GFXD3D11VertexBuffer* vb = static_cast<GFXD3D11VertexBuffer*>(buffer);
   ID3D11UnorderedAccessView* view = vb ? vb->uav : NULL;
   if (vb && !view)
   {
      Con::errorf("GFXD3D11Device::setComputeOutput - the vertex buffer wasn't made by allocComputeVertexBuffer");
      return;
   }

   if (vb)
   {
      // A buffer can't be read by the input assembler and written by a compute shader at once: take it off
      // the streams it is on (the next draw that sets it binds it again).
      for (U32 s = 0; s < VERTEX_STREAM_COUNT; s++)
      {
         if (mCurrentVertexBuffer[s].getPointer() != buffer)
            continue;
         mCurrentVertexBuffer[s] = NULL;
         mVertexBufferDirty[s] = false;
         ID3D11Buffer* none = NULL;
         const UINT zero = 0;
         mD3DDeviceContext->IASetVertexBuffers(s, 1, &none, &zero, &zero);
         if (s == 0)
            mVolatileVB = NULL;
      }
   }

   mD3DDeviceContext->CSSetUnorderedAccessViews(slot, 1, &view, NULL);
   if (view)
      mComputeOutputMask |= BIT(slot);
   else
      mComputeOutputMask &= ~BIT(slot);
}

void GFXD3D11Device::dispatch(U32 groupsX, U32 groupsY, U32 groupsZ)
{
   PROFILE_SCOPE(GFXD3D11Device_dispatch);
   if (!mLastCompShader || !groupsX || !groupsY || !groupsZ)
      return;
   if (mCurrentShaderConstBuffer)
      setShaderConstBufferInternal(mCurrentShaderConstBuffer);

   mD3DDeviceContext->Dispatch(groupsX, groupsY, groupsZ);

   // Outputs last one dispatch: unbound, so the draws that read them can bind them as vertex buffers. D3D11
   // orders the dispatch's writes before those reads.
   for (U32 slot = 0; mComputeOutputMask; slot++)
   {
      if (!(mComputeOutputMask & BIT(slot)))
         continue;
      ID3D11UnorderedAccessView* none = NULL;
      mD3DDeviceContext->CSSetUnorderedAccessViews(slot, 1, &none, NULL);
      mComputeOutputMask &= ~BIT(slot);
   }
}

GFXVertexBuffer* GFXD3D11Device::allocComputeVertexBuffer(U32 numVerts, const GFXVertexFormat* vertexFormat,
                                                         U32 vertSize, const void* data)
{
   if (!supportsBufferCompute() || !numVerts || (vertSize & 3))
      return NULL;

   GFXD3D11VertexBuffer* res = new GFXD3D11VertexBuffer(this, numVerts, vertexFormat, vertSize,
                                                        GFXBufferTypeStatic);
   vertexFormat->getDecl();

   const U32 bytes = vertSize * numVerts;
   D3D11_BUFFER_DESC desc = {};
   desc.ByteWidth = bytes;
   desc.Usage = D3D11_USAGE_DEFAULT;
   desc.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_UNORDERED_ACCESS;
   desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
   D3D11_SUBRESOURCE_DATA init = {};
   init.pSysMem = data;
   HRESULT hr = mD3DDevice->CreateBuffer(&desc, data ? &init : NULL, &res->vb);
   if (SUCCEEDED(hr))
   {
      D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
      view.Format = DXGI_FORMAT_R32_TYPELESS;
      view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
      view.Buffer.FirstElement = 0;
      view.Buffer.NumElements = bytes / 4;
      view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
      hr = mD3DDevice->CreateUnorderedAccessView(res->vb, &view, &res->uav);
   }
   if (FAILED(hr))
   {
      Con::errorf("GFXD3D11Device::allocComputeVertexBuffer - can't make a %u byte buffer (%s)", bytes,
                  interpretDebugResult(hr));
      SAFE_RELEASE(res->uav);
      SAFE_RELEASE(res->vb);
      delete res;
      return NULL;
   }
   res->mNumVerts = numVerts;
   res->registerResourceWithDevice(this);
   return res;
}
