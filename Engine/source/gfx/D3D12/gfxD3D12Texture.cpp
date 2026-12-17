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
#include "gfx/D3D12/gfxD3D12Api.h"
#include "gfx/D3D12/gfxD3D12Texture.h"
#include "gfx/D3D12/gfxD3D12Utils.h"
#include "gfx/gfxDevice.h"
#include "gfx/bitmap/gBitmap.h"
#include "gfx/bitmap/ddsFile.h"
#include "core/util/safeDelete.h"
#include "console/console.h"

//-----------------------------------------------------------------------------
// Formats
//-----------------------------------------------------------------------------

static GFXD3D12FormatInfo sFormats[GFXFormat_COUNT];
static bool sFormatsReady = false;

static const U32 kMappingDefault = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
static const U32 kMappingOpaque = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
   D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_0, D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1,
   D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);

static void setFormat(GFXFormat gfx, DXGI_FORMAT format, U32 texelBytes, U32 blockBytes = 0)
{
   GFXD3D12FormatInfo& info = sFormats[gfx];
   info.resource = format;
   info.srv = format;
   info.target = format;
   info.mapping = kMappingDefault;
   info.texelBytes = texelBytes;
   info.blockBytes = blockBytes;
   info.expandRGB = false;
   info.isDepth = false;
   info.hasStencil = false;
}

static void setDepthFormat(GFXFormat gfx, DXGI_FORMAT resource, DXGI_FORMAT srv, DXGI_FORMAT dsv, U32 texelBytes,
                           bool stencil)
{
   setFormat(gfx, resource, texelBytes);
   sFormats[gfx].srv = srv;
   sFormats[gfx].target = dsv;
   sFormats[gfx].isDepth = true;
   sFormats[gfx].hasStencil = stencil;
}

void GFXD3D12InitFormats()
{
   for (U32 i = 0; i < GFXFormat_COUNT; i++)
      setFormat((GFXFormat)i, DXGI_FORMAT_UNKNOWN, 0);

   // 8 bit. A8 reads (0,0,0,a) as on D3D11.
   setFormat(GFXFormatA8, DXGI_FORMAT_A8_UNORM, 1);
   setFormat(GFXFormatL8, DXGI_FORMAT_R8_UNORM, 1);

   // 16 bit
   setFormat(GFXFormatR5G6B5, DXGI_FORMAT_B5G6R5_UNORM, 2);
   setFormat(GFXFormatR5G5B5A1, DXGI_FORMAT_B5G5R5A1_UNORM, 2);
   setFormat(GFXFormatA8L8, DXGI_FORMAT_R8G8_UNORM, 2);
   setFormat(GFXFormatL16, DXGI_FORMAT_R16_UNORM, 2);
   setFormat(GFXFormatR16F, DXGI_FORMAT_R16_FLOAT, 2);

   // 24 bit is stored as 32; alpha reads as 1 even after the texture is
   // rendered to or copied into, as D3D11's B8G8R8X8 does.
   setFormat(GFXFormatR8G8B8, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
   sFormats[GFXFormatR8G8B8].expandRGB = true;
   sFormats[GFXFormatR8G8B8].mapping = kMappingOpaque;
   setFormat(GFXFormatR8G8B8_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 4);
   sFormats[GFXFormatR8G8B8_SRGB].expandRGB = true;
   sFormats[GFXFormatR8G8B8_SRGB].mapping = kMappingOpaque;

   // 32 bit
   setFormat(GFXFormatR8G8B8A8, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
   setFormat(GFXFormatR8G8B8X8, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
   sFormats[GFXFormatR8G8B8X8].mapping = kMappingOpaque;
   setFormat(GFXFormatB8G8R8A8, DXGI_FORMAT_B8G8R8A8_UNORM, 4);
   setFormat(GFXFormatR8G8B8A8_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 4);
   setFormat(GFXFormatR8G8B8A8_LINEAR_FORCE, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
   setFormat(GFXFormatR32F, DXGI_FORMAT_R32_FLOAT, 4);
   setFormat(GFXFormatR16G16, DXGI_FORMAT_R16G16_UNORM, 4);
   setFormat(GFXFormatR16G16F, DXGI_FORMAT_R16G16_FLOAT, 4);
   setFormat(GFXFormatR10G10B10A2, DXGI_FORMAT_R10G10B10A2_UNORM, 4);
   setFormat(GFXFormatR11G11B10, DXGI_FORMAT_R11G11B10_FLOAT, 4);

   // 64 and 128 bit
   setFormat(GFXFormatR16G16B16A16, DXGI_FORMAT_R16G16B16A16_UNORM, 8);
   setFormat(GFXFormatR16G16B16A16F, DXGI_FORMAT_R16G16B16A16_FLOAT, 8);
   setFormat(GFXFormatR32G32B32A32F, DXGI_FORMAT_R32G32B32A32_FLOAT, 16);

   // Depth: typeless resources so they can be sampled; the view reads depth.
   const GFXFormat d24Formats[] = { GFXFormatD24X8, GFXFormatD24S8, GFXFormatD24FS8 };
   for (U32 i = 0; i < 3; i++)
      setDepthFormat(d24Formats[i], DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS,
                     DXGI_FORMAT_D24_UNORM_S8_UINT, 4, true);
   setDepthFormat(GFXFormatD32FS8X24, DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,
                  DXGI_FORMAT_D32_FLOAT_S8X24_UINT, 8, true);
   setDepthFormat(GFXFormatD32, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_D32_FLOAT, 4, false);
   setDepthFormat(GFXFormatD16, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_D16_UNORM, 2, false);

   // Block compression
   setFormat(GFXFormatBC1, DXGI_FORMAT_BC1_UNORM, 0, 8);
   setFormat(GFXFormatBC2, DXGI_FORMAT_BC2_UNORM, 0, 16);
   setFormat(GFXFormatBC3, DXGI_FORMAT_BC3_UNORM, 0, 16);
   setFormat(GFXFormatBC4, DXGI_FORMAT_BC4_UNORM, 0, 8);
   setFormat(GFXFormatBC5, DXGI_FORMAT_BC5_UNORM, 0, 16);
   setFormat(GFXFormatBC1_SRGB, DXGI_FORMAT_BC1_UNORM_SRGB, 0, 8);
   setFormat(GFXFormatBC2_SRGB, DXGI_FORMAT_BC2_UNORM_SRGB, 0, 16);
   setFormat(GFXFormatBC3_SRGB, DXGI_FORMAT_BC3_UNORM_SRGB, 0, 16);

   sFormatsReady = true;
}

const GFXD3D12FormatInfo& GFXD3D12GetFormat(GFXFormat format)
{
   if (!sFormatsReady)
      GFXD3D12InitFormats();
   AssertFatal(format >= 0 && format < GFXFormat_COUNT, "GFXD3D12GetFormat - bad format");
   return sFormats[format];
}

static U32 fullMipChain(U32 size)
{
   U32 levels = 1;
   for (; size > 1; size >>= 1)
      levels++;
   return levels;
}

//-----------------------------------------------------------------------------
// GFXD3D12Image
//-----------------------------------------------------------------------------

static const U32 kShaderRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

GFXD3D12Image::GFXD3D12Image()
   : mResource(NULL),
     mState(D3D12_RESOURCE_STATE_COMMON),
     mSrv(U32_MAX),
     mBindless(U32_MAX),
     mFormat(GFXFormatR8G8B8A8),
     mViewType(View2D),
     mWidth(0),
     mHeight(0),
     mDepth(0),
     mMipLevels(0),
     mLayers(0),
     mUsage(0)
{
}

GFXD3D12Image::~GFXD3D12Image()
{
   release();
}

U32 GFXD3D12Image::getReadState() const
{
   return kShaderRead;
}

void GFXD3D12Image::release()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (device)
   {
      // A target bound now lets go of it; then its views go.
      device->forgetTargetImage(this);
      for (U32 i = 0; i < mTargetViews.size(); i++)
      {
         if (mTargetViews[i].key & BIT(31))
            device->freeDsv(mTargetViews[i].index);
         else if (mTargetViews[i].key & (BIT(30) | BIT(29)))
            device->freeSrv(mTargetViews[i].index);
         else
            device->freeRtv(mTargetViews[i].index);
      }
   }
   mTargetViews.clear();
   if (mBindless != U32_MAX)
   {
      if (device)
         device->releaseBindless(mBindless);
      mBindless = U32_MAX;
   }
   if (mSrv != U32_MAX)
   {
      if (device)
         device->freeSrv(mSrv);
      mSrv = U32_MAX;
   }
   if (mResource)
   {
      // Frames in flight may still sample it.
      if (device)
         device->releaseLater(mResource);
      else
         mResource->Release();
      mResource = NULL;
   }
}

bool GFXD3D12Image::create(GFXFormat format, ViewType viewType, U32 width, U32 height, U32 depth, U32 mips,
                           U32 layers, U32 usage, const wchar_t* name)
{
   release();
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device)
      return false;

   const GFXD3D12FormatInfo& info = GFXD3D12GetFormat(format);
   if (info.resource == DXGI_FORMAT_UNKNOWN)
   {
      Con::errorf("D3D12: texture format %d has no DXGI format", (S32)format);
      return false;
   }

   mFormat = format;
   mViewType = viewType;
   mUsage = usage;
   mWidth = getMax(width, 1U);
   mHeight = getMax(height, 1U);
   mDepth = viewType == View3D ? getMax(depth, 1U) : 1;
   mLayers = viewType == View3D ? 1 : getMax(layers, 1U);
   const U32 largest = getMax(mWidth, getMax(mHeight, mDepth));
   mMipLevels = mips ? getMin(mips, fullMipChain(largest)) : fullMipChain(largest);

   D3D12_RESOURCE_DESC desc = {};
   desc.Dimension = viewType == View3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width = mWidth;
   desc.Height = mHeight;
   desc.DepthOrArraySize = (UINT16)(viewType == View3D ? mDepth : mLayers);
   desc.MipLevels = (UINT16)mMipLevels;
   desc.Format = (DXGI_FORMAT)info.resource;
   desc.SampleDesc.Count = 1;
   desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
   if (usage & UsageRenderTarget)
      desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
   if (usage & UsageDepth)
      desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
   if (usage & UsageUnordered)
      desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

   // Committed resources start zeroed (textures arrays rely on it: a slot
   // nothing was set into reads zero, as on D3D11), and in the read state.
   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   if (!D3D12_CHECK(device->getD3DDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                                     (D3D12_RESOURCE_STATES)kShaderRead, NULL,
                                                                     IID_PPV_ARGS(&mResource))))
   {
      mResource = NULL;
      return false;
   }
   mResource->SetName(name);
   mState = kShaderRead;

   mSrv = device->allocSrv();
   if (mSrv == U32_MAX)
      return true;

   D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
   srv.Format = (DXGI_FORMAT)info.srv;
   srv.Shader4ComponentMapping = info.mapping;
   switch (viewType)
   {
   case View3D:
      srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
      srv.Texture3D.MipLevels = mMipLevels;
      break;
   case ViewCube:
      srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
      srv.TextureCube.MipLevels = mMipLevels;
      break;
   case ViewCubeArray:
      srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
      srv.TextureCubeArray.MipLevels = mMipLevels;
      srv.TextureCubeArray.NumCubes = getMax(mLayers / 6, 1U);
      break;
   case View2DArray:
      srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
      srv.Texture2DArray.MipLevels = mMipLevels;
      srv.Texture2DArray.ArraySize = mLayers;
      break;
   default:
      srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      srv.Texture2D.MipLevels = mMipLevels;
      break;
   }
   D3D12_CPU_DESCRIPTOR_HANDLE handle;
   handle.ptr = (SIZE_T)device->getSrvHandle(mSrv);
   device->getD3DDevice()->CreateShaderResourceView(mResource, &srv, handle);
   device->noteSrvDimension(mSrv, srv.ViewDimension);

   // Ray tracing reads 2D textures and cube maps by index.
   if ((viewType == View2D || viewType == ViewCube) && !(usage & UsageDepth))
      mBindless = device->registerBindless(mSrv, viewType == ViewCube);
   return true;
}

void GFXD3D12Image::transition(U32 state)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mResource || mState == state || !device || !device->getCommandList())
      return;
   D3D12_RESOURCE_BARRIER barrier = d3d12Transition(mResource, (D3D12_RESOURCE_STATES)mState, (D3D12_RESOURCE_STATES)state);
   device->getCommandList()->ResourceBarrier(1, &barrier);
   mState = state;
}

bool GFXD3D12Image::isDepth() const
{
   return GFXD3D12GetFormat(mFormat).isDepth;
}

U64 GFXD3D12Image::getRtv(U32 mip, U32 layer)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mResource || !device || !(mUsage & UsageRenderTarget) || mip >= mMipLevels)
      return 0;
   const U32 key = mip | (layer << 16);
   for (U32 i = 0; i < mTargetViews.size(); i++)
      if (mTargetViews[i].key == key)
         return device->getRtvHandle(mTargetViews[i].index);

   const U32 index = device->allocRtv();
   if (index == U32_MAX)
      return 0;
   D3D12_RENDER_TARGET_VIEW_DESC desc = {};
   desc.Format = (DXGI_FORMAT)GFXD3D12GetFormat(mFormat).target;
   if (mViewType == View3D)
   {
      desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
      desc.Texture3D.MipSlice = mip;
      desc.Texture3D.FirstWSlice = layer;
      desc.Texture3D.WSize = 1;
   }
   else if (mLayers > 1 || isCube())
   {
      desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
      desc.Texture2DArray.MipSlice = mip;
      desc.Texture2DArray.FirstArraySlice = layer;
      desc.Texture2DArray.ArraySize = 1;
   }
   else
   {
      desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
      desc.Texture2D.MipSlice = mip;
   }
   D3D12_CPU_DESCRIPTOR_HANDLE h;
   h.ptr = (SIZE_T)device->getRtvHandle(index);
   device->getD3DDevice()->CreateRenderTargetView(mResource, &desc, h);
   TargetView view = { key, index };
   mTargetViews.push_back(view);
   return (U64)h.ptr;
}

U64 GFXD3D12Image::getDsv(U32 mip, U32 layer)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mResource || !device || !(mUsage & UsageDepth) || mip >= mMipLevels || mViewType == View3D)
      return 0;
   const U32 key = mip | (layer << 16) | BIT(31);
   for (U32 i = 0; i < mTargetViews.size(); i++)
      if (mTargetViews[i].key == key)
         return device->getDsvHandle(mTargetViews[i].index);

   const U32 index = device->allocDsv();
   if (index == U32_MAX)
      return 0;
   D3D12_DEPTH_STENCIL_VIEW_DESC desc = {};
   desc.Format = (DXGI_FORMAT)GFXD3D12GetFormat(mFormat).target;
   if (mLayers > 1 || isCube())
   {
      desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
      desc.Texture2DArray.MipSlice = mip;
      desc.Texture2DArray.FirstArraySlice = layer;
      desc.Texture2DArray.ArraySize = 1;
   }
   else
   {
      desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
      desc.Texture2D.MipSlice = mip;
   }
   D3D12_CPU_DESCRIPTOR_HANDLE h;
   h.ptr = (SIZE_T)device->getDsvHandle(index);
   device->getD3DDevice()->CreateDepthStencilView(mResource, &desc, h);
   TargetView view = { key, index };
   mTargetViews.push_back(view);
   return (U64)h.ptr;
}

U32 GFXD3D12Image::getUav(U32 mip)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mResource || !device || !(mUsage & UsageUnordered) || mip >= mMipLevels)
      return U32_MAX;
   const U32 key = mip | BIT(30);
   for (U32 i = 0; i < mTargetViews.size(); i++)
      if (mTargetViews[i].key == key)
         return mTargetViews[i].index;

   const U32 index = device->allocSrv();
   if (index == U32_MAX)
      return U32_MAX;
   D3D12_UNORDERED_ACCESS_VIEW_DESC desc = {};
   desc.Format = (DXGI_FORMAT)GFXD3D12GetFormat(mFormat).srv;
   if (mViewType == View3D)
   {
      desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
      desc.Texture3D.MipSlice = mip;
      desc.Texture3D.WSize = UINT_MAX;
   }
   else if (mLayers > 1 || isCube())
   {
      desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
      desc.Texture2DArray.MipSlice = mip;
      desc.Texture2DArray.ArraySize = mLayers;
   }
   else
   {
      desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
      desc.Texture2D.MipSlice = mip;
   }
   D3D12_CPU_DESCRIPTOR_HANDLE h;
   h.ptr = (SIZE_T)device->getSrvHandle(index);
   device->getD3DDevice()->CreateUnorderedAccessView(mResource, NULL, &desc, h);
   TargetView view = { key, index };
   mTargetViews.push_back(view);
   return index;
}

U32 GFXD3D12Image::getMipSrv(U32 mip, U32 layer)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mResource || !device || mip >= mMipLevels || mViewType == View3D)
      return U32_MAX;
   const U32 key = mip | (layer << 16) | BIT(29);
   for (U32 i = 0; i < mTargetViews.size(); i++)
      if (mTargetViews[i].key == key)
         return mTargetViews[i].index;

   const U32 index = device->allocSrv();
   if (index == U32_MAX)
      return U32_MAX;
   const GFXD3D12FormatInfo& info = GFXD3D12GetFormat(mFormat);
   D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
   desc.Format = (DXGI_FORMAT)info.srv;
   desc.Shader4ComponentMapping = info.mapping;
   // A plain 2D view of the one layer: the mip shader reads a Texture2D.
   if (mLayers > 1 || isCube())
   {
      desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
      desc.Texture2DArray.MostDetailedMip = mip;
      desc.Texture2DArray.MipLevels = 1;
      desc.Texture2DArray.FirstArraySlice = layer;
      desc.Texture2DArray.ArraySize = 1;
   }
   else
   {
      desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      desc.Texture2D.MostDetailedMip = mip;
      desc.Texture2D.MipLevels = 1;
   }
   D3D12_CPU_DESCRIPTOR_HANDLE h;
   h.ptr = (SIZE_T)device->getSrvHandle(index);
   device->getD3DDevice()->CreateShaderResourceView(mResource, &desc, h);
   device->noteSrvDimension(index, desc.ViewDimension);
   TargetView view = { key, index };
   mTargetViews.push_back(view);
   return index;
}

void GFXD3D12Image::generateMips()
{
   if (GFXD3D12Device* device = GFXD3D12Device::getInstance())
      device->generateMips(*this);
}

void GFXD3D12Image::beginUpload()
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mResource || !device)
      return;
   // A level loading has no present for a while: reuse upload memory.
   device->maybeFlushUploads();
   transition(D3D12_RESOURCE_STATE_COPY_DEST);
}

void GFXD3D12Image::endUpload()
{
   transition(kShaderRead);
}

void GFXD3D12Image::uploadLevel(U32 mip, U32 layer, const U8* data, U32 srcRowPitch, U32 x, U32 y, U32 w, U32 h, U32 d)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!mResource || !device || !device->getCommandList() || !data || mip >= mMipLevels || layer >= mLayers)
      return;
   const GFXD3D12FormatInfo& info = GFXD3D12GetFormat(mFormat);
   if (info.isDepth)
      return;

   const U32 levelW = getLevelWidth(mip);
   const U32 levelH = getLevelHeight(mip);
   if (w == 0) w = levelW;
   if (h == 0) h = levelH;
   if (d == 0) d = getLevelDepth(mip);
   const U32 sub = subresource(mip, layer);

   // Where the rows go in upload memory.
   D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {};
   U32 rows, rowBytes;
   if (x == 0 && y == 0 && w == levelW && h == levelH)
   {
      const D3D12_RESOURCE_DESC desc = mResource->GetDesc();
      UINT numRows = 0;
      UINT64 rowSize = 0, total = 0;
      device->getD3DDevice()->GetCopyableFootprints(&desc, sub, 1, 0, &fp, &numRows, &rowSize, &total);
      rows = numRows;
      rowBytes = (U32)rowSize;
      d = fp.Footprint.Depth;
   }
   else
   {
      const U32 blockW = info.blockBytes ? (w + 3) / 4 : w;
      rows = info.blockBytes ? (h + 3) / 4 : h;
      rowBytes = info.blockBytes ? blockW * info.blockBytes : w * info.texelBytes;
      fp.Footprint.Format = (DXGI_FORMAT)info.resource;
      fp.Footprint.Width = info.blockBytes ? blockW * 4 : w;
      fp.Footprint.Height = info.blockBytes ? rows * 4 : h;
      fp.Footprint.Depth = d;
      fp.Footprint.RowPitch = (rowBytes + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
   }

   const U32 srcTexel = info.expandRGB ? 3 : info.texelBytes;
   if (srcRowPitch == 0)
      srcRowPitch = info.blockBytes ? rowBytes : w * srcTexel;

   GFXD3D12Device::UploadAlloc upload;
   const U64 bytes = (U64)fp.Footprint.RowPitch * rows * d;
   if (!device->allocUpload(bytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, upload))
      return;

   for (U32 slice = 0; slice < d; slice++)
   {
      for (U32 row = 0; row < rows; row++)
      {
         const U8* src = data + ((U64)slice * rows + row) * srcRowPitch;
         U8* dst = upload.cpu + ((U64)slice * rows + row) * fp.Footprint.RowPitch;
         if (info.expandRGB)
         {
            for (U32 i = 0; i < w; i++)
            {
               dst[i * 4 + 0] = src[i * 3 + 0];
               dst[i * 4 + 1] = src[i * 3 + 1];
               dst[i * 4 + 2] = src[i * 3 + 2];
               dst[i * 4 + 3] = 255;
            }
         }
         else
            dMemcpy(dst, src, getMin(srcRowPitch, rowBytes));
      }
   }
   fp.Offset = upload.offset;

   transition(D3D12_RESOURCE_STATE_COPY_DEST);
   D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
   dstLoc.pResource = mResource;
   dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dstLoc.SubresourceIndex = sub;
   D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
   srcLoc.pResource = upload.resource;
   srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   srcLoc.PlacedFootprint = fp;
   device->getCommandList()->CopyTextureRegion(&dstLoc, x, y, 0, &srcLoc, NULL);
}

void GFXD3D12Image::copyFrom(GFXD3D12Image& src, U32 srcLayer, U32 dstLayer, U32 layerCount, U32 mips)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || !device->getCommandList() || !isValid() || !src.isValid() || &src == this)
      return;
   mips = getMin(mips, getMin(mMipLevels, src.mMipLevels));
   if (mips == 0)
      return;
   const bool blocks = GFXD3D12GetFormat(mFormat).blockBytes != 0;

   src.transition(D3D12_RESOURCE_STATE_COPY_SOURCE);
   transition(D3D12_RESOURCE_STATE_COPY_DEST);
   for (U32 l = 0; l < layerCount; l++)
   {
      if (srcLayer + l >= src.mLayers || dstLayer + l >= mLayers)
         break;
      for (U32 mip = 0; mip < mips; mip++)
      {
         D3D12_TEXTURE_COPY_LOCATION s = {};
         s.pResource = src.mResource;
         s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         s.SubresourceIndex = src.subresource(mip, srcLayer + l);
         D3D12_TEXTURE_COPY_LOCATION dl = {};
         dl.pResource = mResource;
         dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         dl.SubresourceIndex = subresource(mip, dstLayer + l);

         const U32 w = getMin(getLevelWidth(mip), src.getLevelWidth(mip));
         const U32 h = getMin(getLevelHeight(mip), src.getLevelHeight(mip));
         const U32 dd = getMin(getLevelDepth(mip), src.getLevelDepth(mip));
         if (w == getLevelWidth(mip) && w == src.getLevelWidth(mip) && h == getLevelHeight(mip) &&
             h == src.getLevelHeight(mip) && dd == getLevelDepth(mip) && dd == src.getLevelDepth(mip))
            device->getCommandList()->CopyTextureRegion(&dl, 0, 0, 0, &s, NULL);
         else if (!blocks)
         {
            D3D12_BOX box = { 0, 0, 0, w, h, dd };
            device->getCommandList()->CopyTextureRegion(&dl, 0, 0, 0, &s, &box);
         }
      }
   }
   src.transition(kShaderRead);
   transition(kShaderRead);
}

bool GFXD3D12Image::readback(U32 mips, U32 layerCount, Vector<U8>& out, Vector<U32>& offsets)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   const GFXD3D12FormatInfo& info = GFXD3D12GetFormat(mFormat);
   if (!device || !device->getCommandList() || !isValid() || info.blockBytes || info.isDepth || !info.texelBytes)
      return false;
   mips = getMin(mips, mMipLevels);
   layerCount = getMin(layerCount, mLayers);

   // Where each subresource lands in the readback buffer.
   const D3D12_RESOURCE_DESC desc = mResource->GetDesc();
   Vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints;
   Vector<U32> rowCounts;
   U64 total = 0;
   for (U32 mip = 0; mip < mips; mip++)
      for (U32 layer = 0; layer < layerCount; layer++)
      {
         D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
         UINT numRows = 0;
         UINT64 rowSize = 0, bytes = 0;
         const U64 base = (total + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1) & ~(U64)(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
         device->getD3DDevice()->GetCopyableFootprints(&desc, subresource(mip, layer), 1, base, &fp, &numRows, &rowSize, &bytes);
         footprints.push_back(fp);
         rowCounts.push_back(numRows);
         total = fp.Offset + bytes;
      }

   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = D3D12_HEAP_TYPE_READBACK;
   D3D12_RESOURCE_DESC bufDesc = {};
   bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   bufDesc.Width = total < 16 ? 16 : total;
   bufDesc.Height = 1;
   bufDesc.DepthOrArraySize = 1;
   bufDesc.MipLevels = 1;
   bufDesc.SampleDesc.Count = 1;
   bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   ID3D12Resource* buffer = NULL;
   if (!D3D12_CHECK(device->getD3DDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufDesc,
                                                                     D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                                     IID_PPV_ARGS(&buffer))))
      return false;
   buffer->SetName(L"Torque texture readback");

   // In the frame's command list, after whatever drew into the texture.
   transition(D3D12_RESOURCE_STATE_COPY_SOURCE);
   U32 index = 0;
   for (U32 mip = 0; mip < mips; mip++)
      for (U32 layer = 0; layer < layerCount; layer++, index++)
      {
         D3D12_TEXTURE_COPY_LOCATION s = {};
         s.pResource = mResource;
         s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         s.SubresourceIndex = subresource(mip, layer);
         D3D12_TEXTURE_COPY_LOCATION dl = {};
         dl.pResource = buffer;
         dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
         dl.PlacedFootprint = footprints[index];
         device->getCommandList()->CopyTextureRegion(&dl, 0, 0, 0, &s, NULL);
      }
   transition(kShaderRead);
   device->flushAndWait();

   void* mapped = NULL;
   D3D12_RANGE readRange = { 0, (SIZE_T)total };
   if (!D3D12_CHECK(buffer->Map(0, &readRange, &mapped)))
   {
      buffer->Release();
      return false;
   }

   // Pack the rows tightly.
   offsets.clear();
   U32 packed = 0;
   for (U32 mip = 0; mip < mips; mip++)
      for (U32 layer = 0; layer < layerCount; layer++)
      {
         offsets.push_back(packed);
         packed += getLevelWidth(mip) * getLevelHeight(mip) * getLevelDepth(mip) * info.texelBytes;
         packed = (packed + 15) & ~15U;
      }
   out.setSize(getMax(packed, 16U));

   index = 0;
   for (U32 mip = 0; mip < mips; mip++)
      for (U32 layer = 0; layer < layerCount; layer++, index++)
      {
         const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp = footprints[index];
         const U32 rowBytes = getLevelWidth(mip) * info.texelBytes;
         const U32 rows = rowCounts[index];
         U8* dst = out.address() + offsets[index];
         for (U32 slice = 0; slice < fp.Footprint.Depth; slice++)
            for (U32 row = 0; row < rows; row++)
            {
               const U8* src = (const U8*)mapped + fp.Offset + ((U64)slice * rows + row) * fp.Footprint.RowPitch;
               dMemcpy(dst, src, rowBytes);
               dst += rowBytes;
            }
      }

   D3D12_RANGE noWrite = { 0, 0 };
   buffer->Unmap(0, &noWrite);
   buffer->Release();   // the GPU is done with it: flushAndWait
   return true;
}

//-----------------------------------------------------------------------------
// GFXD3D12TextureObject
//-----------------------------------------------------------------------------

GFXD3D12TextureObject::GFXD3D12TextureObject(GFXDevice* device, GFXTextureProfile* profile)
   : GFXTextureObject(device, profile),
     mLocked(false)
{
   mLockRect.pitch = 0;
   mLockRect.bits = NULL;
}

GFXD3D12TextureObject::~GFXD3D12TextureObject()
{
   mImage.release();
   kill();
}

GFXLockedRect* GFXD3D12TextureObject::lock(U32 mipLevel, RectI* inRect, U32 faceIndex)
{
   AssertFatal(!mLocked, "GFXD3D12TextureObject::lock - already locked");

   const U32 levelW = getMax(1, mTextureSize.x >> mipLevel);
   const U32 levelH = getMax(1, mTextureSize.y >> mipLevel);
   if (inRect)
      mLockArea = *inRect;
   else
      mLockArea.set(0, 0, levelW, levelH);

   // The caller writes in the texture's own format (3 bytes for RGB); the
   // locked memory starts uninitialized, as on D3D11.
   const GFXD3D12FormatInfo& info = GFXD3D12GetFormat(mFormat);
   U32 pitch, rows;
   if (info.blockBytes)
   {
      pitch = ((mLockArea.extent.x + 3) / 4) * info.blockBytes;
      rows = (mLockArea.extent.y + 3) / 4;
   }
   else
   {
      pitch = mLockArea.extent.x * (info.expandRGB ? 3 : getMax(info.texelBytes, 1U));
      rows = mLockArea.extent.y;
   }

   mLockBuffer.setSize(pitch * rows);
   mLockRect.pitch = pitch;
   mLockRect.bits = mLockBuffer.address();
   mLocked = true;
   return &mLockRect;
}

void GFXD3D12TextureObject::unlock(U32 mipLevel, U32 faceIndex)
{
   AssertFatal(mLocked, "GFXD3D12TextureObject::unlock - not locked");
   mLocked = false;
   if (mImage.isValid() && mLockBuffer.size())
   {
      mImage.beginUpload();
      mImage.uploadLevel(mipLevel, faceIndex, mLockBuffer.address(), mLockRect.pitch, mLockArea.point.x,
                         mLockArea.point.y, mLockArea.extent.x, mLockArea.extent.y);
      mImage.endUpload();
   }
   mLockRect.bits = NULL;
}

bool GFXD3D12TextureObject::copyToBmp(GBitmap* bmp)
{
   if (!bmp || !mImage.isValid())
      return false;
   PROFILE_SCOPE(GFXD3D12TextureObject_copyToBmp);

   // The formats D3D11 reads back.
   const bool fp16 = mFormat == GFXFormatR16G16B16A16F;
   if (!fp16 && mFormat != GFXFormatR8G8B8A8 && mFormat != GFXFormatR8G8B8A8_LINEAR_FORCE &&
       mFormat != GFXFormatR8G8B8A8_SRGB && mFormat != GFXFormatR8G8B8 && mFormat != GFXFormatB8G8R8A8)
   {
      Con::errorf("GFXD3D12TextureObject::copyToBmp - unsupported source format %d", (S32)mFormat);
      return false;
   }
   if (bmp->getWidth() != getWidth() || bmp->getHeight() != getHeight())
   {
      Con::errorf("GFXD3D12TextureObject::copyToBmp - size mismatch");
      return false;
   }

   const U32 faces = (mImage.isCube() && bmp->getNumFaces() == 6) ? 6 : 1;
   const U32 mips = getMin(mImage.getMipLevels(), bmp->getNumMipLevels());
   Vector<U8> data;
   Vector<U32> offsets;
   if (!mImage.readback(mips, faces, data, offsets))
      return false;

   const U32 srcBpp = GFXD3D12GetFormat(mFormat).texelBytes;
   const U32 dstBpp = GFXFormat_getByteSize(bmp->getFormat());
   const bool bgra = mFormat == GFXFormatB8G8R8A8;
   bmp->setHasTransparency(mHasTransparency);

   for (U32 mip = 0; mip < mips; mip++)
      for (U32 face = 0; face < faces; face++)
      {
         const U8* src = data.address() + offsets[mip * faces + face];
         U8* dst = bmp->getWritableBits(mip, face);
         if (!dst)
            continue;
         const U32 pixels = bmp->getWidth(mip) * bmp->getHeight(mip);
         if (fp16 || (srcBpp == dstBpp && !bgra))
         {
            dMemcpy(dst, src, pixels * getMin(srcBpp, dstBpp));
            continue;
         }
         for (U32 i = 0; i < pixels; i++, src += srcBpp, dst += dstBpp)
         {
            dst[0] = src[bgra ? 2 : 0];
            dst[1] = src[1];
            dst[2] = src[bgra ? 0 : 2];
            if (dstBpp >= 4)
               dst[3] = src[3];
         }
      }
   return true;
}

void GFXD3D12TextureObject::updateTextureSlot(const GFXTexHandle& texHandle, const U32 slot, const S32 face)
{
   GFXD3D12TextureObject* src = static_cast<GFXD3D12TextureObject*>(texHandle.getPointer());
   if (!src || !mImage.isValid())
      return;
   // Slices as the D3D11 device picks them: the face indexes cubemaps, the
   // slot indexes arrays; a plain 2D source is always slice 0.
   const bool srcIsCube = src->mImage.isCube();
   const bool dstIsCube = mImage.isCube();
   const U32 srcArraySize = srcIsCube ? src->mImage.getLayers() / 6 : src->mImage.getLayers();
   const U32 dstArraySize = dstIsCube ? mImage.getLayers() / 6 : mImage.getLayers();
   const U32 faceCount = srcIsCube ? 6 : 1;
   const U32 startFace = face >= 0 ? U32(face) : 0;
   const U32 endFace = face >= 0 ? U32(face) + 1 : faceCount;

   for (U32 f = startFace; f < endFace; f++)
   {
      const U32 srcSlice = srcIsCube ? (srcArraySize > 1 ? f + slot * 6 : f) : (srcArraySize > 1 ? f + slot : 0);
      const U32 dstSlice = dstIsCube ? (dstArraySize > 1 ? f + slot * 6 : f) : (dstArraySize > 1 ? f + slot : 0);
      mImage.copyFrom(src->mImage, srcSlice, dstSlice, 1, mImage.getMipLevels());
   }
}

void GFXD3D12TextureObject::copyTo(GFXTextureObject* dstTex)
{
   GFXD3D12TextureObject* dst = static_cast<GFXD3D12TextureObject*>(dstTex);
   if (!dst)
      return;
   dst->mImage.copyFrom(mImage, 0, 0, getMin(mImage.getLayers(), dst->mImage.getLayers()), dst->mImage.getMipLevels());
}

void GFXD3D12TextureObject::generateMipMaps()
{
   mImage.generateMips();
}

//-----------------------------------------------------------------------------
// GFXD3D12TextureManager
//-----------------------------------------------------------------------------

GFXD3D12TextureManager::GFXD3D12TextureManager()
{
}

GFXD3D12TextureManager::~GFXD3D12TextureManager()
{
   // As the D3D11 manager does: destroy the table now, so texture objects
   // still alive don't call back into a half-destroyed manager.
   SAFE_DELETE_ARRAY(mHashTable);
}

void GFXD3D12TextureManager::_createImage(GFXD3D12TextureObject* tex, U32 height, U32 width, U32 depth,
                                          GFXFormat format, U32 numMipLevels, U32 arraySize)
{
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   GFXTextureProfile* profile = tex->mProfile;

   U32 usage = 0;
   if (GFXD3D12GetFormat(format).isDepth)
      usage |= GFXD3D12Image::UsageDepth;   // a depth format is never a colour target
   else if (profile->isRenderTarget())
   {
      if (!(device->getFormatSupport(GFXD3D12GetFormat(format).target) & D3D12_FORMAT_SUPPORT1_RENDER_TARGET))
         format = GFXFormatR8G8B8A8; // as D3D11 does
      usage |= GFXD3D12Image::UsageRenderTarget;
   }
   if (profile->isZTarget())
      usage |= GFXD3D12Image::UsageDepth;
   if (profile->isUnorderedAccess())
   {
      if (device->getFormatSupport(GFXD3D12GetFormat(format).srv) & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW)
         usage |= GFXD3D12Image::UsageUnordered;
      else
         Con::warnf("GFXD3D12TextureManager - format %d can't be an unordered access view ('%s')", (S32)format,
                    profile->getName().c_str());
   }

   GFXD3D12Image::ViewType viewType;
   U32 layers = getMax(arraySize, 1U);
   if (depth > 0)
      viewType = GFXD3D12Image::View3D;
   else if (tex->isCubeMap())
   {
      viewType = layers > 1 ? GFXD3D12Image::ViewCubeArray : GFXD3D12Image::ViewCube;
      layers *= 6;
   }
   else
      viewType = layers > 1 ? GFXD3D12Image::View2DArray : GFXD3D12Image::View2D;

   tex->mImage.create(format, viewType, width, height, depth, numMipLevels, layers, usage, L"Torque texture");

   tex->mTextureSize.set(width, height, depth);
   tex->mMipLevels = tex->mImage.isValid() ? tex->mImage.getMipLevels() : getMax(numMipLevels, 1U);
   tex->mFormat = format;
   tex->mArraySize = getMax(arraySize, 1U);
}

GFXTextureObject* GFXD3D12TextureManager::_createTextureObject(U32 height, U32 width, U32 depth, GFXFormat format,
                                                               GFXTextureProfile* profile, U32 numMipLevels,
                                                               bool forceMips, S32 antialiasLevel,
                                                               U32 arraySize, GFXTextureObject* inTex)
{
   GFXD3D12TextureObject* tex;
   if (inTex)
   {
      AssertFatal(dynamic_cast<GFXD3D12TextureObject*>(inTex), "GFXD3D12TextureManager::_createTextureObject - bad inTex type");
      tex = static_cast<GFXD3D12TextureObject*>(inTex);
      tex->release();
   }
   else
   {
      tex = new GFXD3D12TextureObject(GFX, profile);
      tex->registerResourceWithDevice(GFX);
   }

   // Multisampled targets come with render targets (milestone 3).
   tex->mProfile = profile;
   tex->mAntialiasLevel = antialiasLevel;
   _createImage(tex, height, width, depth, format, numMipLevels, arraySize);
   return tex;
}

bool GFXD3D12TextureManager::_loadTexture(GFXTextureObject* aTexture, GBitmap* bmp)
{
   PROFILE_SCOPE(GFXD3D12TextureManager_loadTextureBitmap);
   GFXD3D12TextureObject* texture = static_cast<GFXD3D12TextureObject*>(aTexture);
   GFXD3D12Image& image = texture->mImage;
   if (!image.isValid())
      return false;

   const bool isCube = texture->isCubeMap() && bmp->getNumFaces() > 1;
   const U32 numFaces = isCube ? 6 : 1;
   const GFXD3D12FormatInfo& info = GFXD3D12GetFormat(image.getGFXFormat());

   // Levels the bitmap doesn't have are built here on the CPU from the top
   // level: D3D12 has no GenerateMips. (Render targets draw theirs on the GPU,
   // GFXD3D12Device::generateMips.)
   GBitmap* extruded = NULL;
   const GBitmap* src = bmp;
   if (bmp->getNumMipLevels() < image.getMipLevels() && !info.blockBytes)
   {
      PROFILE_SCOPE(GFXD3D12TextureManager_extrudeMips);
      extruded = new GBitmap(bmp->getWidth(), bmp->getHeight(), false, bmp->getFormat(), bmp->getNumFaces());
      for (U32 face = 0; face < bmp->getNumFaces(); face++)
         dMemcpy(extruded->getWritableBits(0, face), bmp->getBits(0, face),
                 bmp->getWidth() * bmp->getHeight() * bmp->getBytesPerPixel());
      extruded->extrudeMipLevels(false);
      src = extruded;
   }
   const U32 levels = getMin(src->getNumMipLevels(), image.getMipLevels());

   image.beginUpload();
   for (U32 face = 0; face < numFaces; face++)
   {
      for (U32 mip = 0; mip < levels; mip++)
      {
         const U32 w = src->getWidth(mip);
         const U32 h = src->getHeight(mip);
         const U32 srcPitch = info.blockBytes ? 0 : w * src->getBytesPerPixel();
         image.uploadLevel(mip, face, src->getBits(mip, face), srcPitch, 0, 0, w, h);
      }
   }
   image.endUpload();

   delete extruded;
   return true;
}

// Uncompressed 32-bit DDS data in these formats is stored B,G,R,A in memory
// (A8R8G8B8 loads as GFXFormatR8G8B8A8, which is BGRA on D3D11), while the
// texture is R8G8B8A8: swap red and blue as Vulkan and GL do.
static bool ddsNeedsRedBlueSwap(GFXFormat fmt)
{
   return fmt == GFXFormatR8G8B8A8 || fmt == GFXFormatR8G8B8X8 || fmt == GFXFormatR8G8B8A8_SRGB ||
          fmt == GFXFormatR8G8B8A8_LINEAR_FORCE || fmt == GFXFormatB8G8R8A8;
}

static const U8* ddsLevelData(DDSFile* dds, U32 face, U32 mip, Vector<U8>& swapped)
{
   const U8* data = dds->mSurfaces[face]->mMips[mip];
   if (!ddsNeedsRedBlueSwap(dds->getFormat()) || dds->mBytesPerPixel != 4)
      return data;
   const U32 bytes = dds->getSurfaceSize(mip);
   swapped.setSize(bytes);
   for (U32 i = 0; i + 3 < bytes; i += 4)
   {
      swapped[i] = data[i + 2];
      swapped[i + 1] = data[i + 1];
      swapped[i + 2] = data[i];
      swapped[i + 3] = data[i + 3];
   }
   return swapped.address();
}

bool GFXD3D12TextureManager::_loadTexture(GFXTextureObject* aTexture, DDSFile* dds)
{
   PROFILE_SCOPE(GFXD3D12TextureManager_loadTextureDDS);
   GFXD3D12TextureObject* texture = static_cast<GFXD3D12TextureObject*>(aTexture);
   GFXD3D12Image& image = texture->mImage;
   if (!image.isValid())
      return false;

   const bool isCube = texture->isCubeMap() && dds->isCubemap();
   const U32 numFaces = isCube ? 6 : 1;
   const U32 levels = getMin(dds->getMipLevels() ? dds->getMipLevels() : 1, image.getMipLevels());

   Vector<U8> swapped;
   image.beginUpload();
   for (U32 face = 0; face < numFaces && face < (U32)dds->mSurfaces.size(); face++)
   {
      for (U32 mip = 0; mip < levels && mip < (U32)dds->mSurfaces[face]->mMips.size(); mip++)
         image.uploadLevel(mip, face, ddsLevelData(dds, face, mip, swapped), 0);
   }
   image.endUpload();
   return true;
}

bool GFXD3D12TextureManager::_loadTexture(GFXTextureObject* aTexture, void* raw)
{
   PROFILE_SCOPE(GFXD3D12TextureManager_loadTextureRaw);
   GFXD3D12TextureObject* texture = static_cast<GFXD3D12TextureObject*>(aTexture);
   GFXD3D12Image& image = texture->mImage;

   // Only volume textures come through here, as on D3D11.
   if (!image.isValid() || texture->getDepth() < 1)
      return false;

   image.beginUpload();
   image.uploadLevel(0, 0, (const U8*)raw, 0);
   image.endUpload();
   return true;
}

bool GFXD3D12TextureManager::_refreshTexture(GFXTextureObject* texture)
{
   GFXD3D12TextureObject* realTex = static_cast<GFXD3D12TextureObject*>(texture);

   if (texture->mProfile->doStoreBitmap())
   {
      if (texture->mBitmap)
         _loadTexture(texture, texture->mBitmap);
      if (texture->mDDS)
         _loadTexture(texture, texture->mDDS);
   }
   if (texture->mProfile->isRenderTarget() || texture->mProfile->isDynamic() || texture->mProfile->isZTarget())
   {
      realTex->release();
      _createImage(realTex, texture->getHeight(), texture->getWidth(), texture->getDepth(), texture->mFormat,
                   texture->mMipLevels, texture->mArraySize);
   }
   return true;
}

bool GFXD3D12TextureManager::_freeTexture(GFXTextureObject* texture, bool zombify)
{
   // D3D12 keeps resources across a device reset: nothing to give up when zombifying.
   if (zombify)
      return true;
   static_cast<GFXD3D12TextureObject*>(texture)->release();
   return true;
}

//-----------------------------------------------------------------------------
// GFXD3D12Cubemap
//-----------------------------------------------------------------------------

GFXD3D12Cubemap::GFXD3D12Cubemap()
{
   mMipMapLevels = 0;
}

GFXD3D12Cubemap::~GFXD3D12Cubemap()
{
   mImage.release();
}

void GFXD3D12Cubemap::_create(U32 size, GFXFormat format, U32 mipLevels, bool renderTarget)
{
   mImage.create(format, GFXD3D12Image::ViewCube, size, size, 1, mipLevels, 6,
                 renderTarget ? GFXD3D12Image::UsageRenderTarget : 0, L"Torque cubemap");
   mMipMapLevels = mImage.isValid() ? mImage.getMipLevels() : 0;
   mInitialized = mImage.isValid();
}

void GFXD3D12Cubemap::initStatic(GFXTexHandle* faces)
{
   AssertFatal(faces && faces[0], "GFXD3D12Cubemap::initStatic - no faces");
   GFXD3D12TextureObject* first = static_cast<GFXD3D12TextureObject*>(faces[0].getPointer());
   _create(first->getWidth(), first->getFormat(), first->getMipLevels(), false);
   if (!mImage.isValid())
      return;

   for (U32 face = 0; face < 6; face++)
   {
      GFXD3D12TextureObject* tex = static_cast<GFXD3D12TextureObject*>(faces[face].getPointer());
      if (tex)
         mImage.copyFrom(tex->getImage(), 0, face, 1, mMipMapLevels);
   }
}

void GFXD3D12Cubemap::initStatic(DDSFile* dds)
{
   AssertFatal(dds && dds->isCubemap(), "GFXD3D12Cubemap::initStatic - not a cubemap DDS");
   _create(dds->getWidth(), dds->getFormat(), getMax(dds->getMipLevels(), 1U), false);
   if (!mImage.isValid())
      return;

   Vector<U8> swapped;
   mImage.beginUpload();
   for (U32 i = 0; i < 6 && i < (U32)dds->mSurfaces.size(); i++)
   {
      const U32 face = zUpFaceIndex(i);
      for (U32 mip = 0; mip < mMipMapLevels && mip < (U32)dds->mSurfaces[i]->mMips.size(); mip++)
         mImage.uploadLevel(mip, face, ddsLevelData(dds, i, mip, swapped), 0);
   }
   mImage.endUpload();
}

void GFXD3D12Cubemap::initDynamic(U32 texSize, GFXFormat faceFormat, U32 mipLevels)
{
   _create(texSize, faceFormat, mipLevels, true);
}

void GFXD3D12Cubemap::generateMipMaps()
{
   mImage.generateMips();
}

void GFXD3D12Cubemap::setToTexUnit(U32 tuNum)
{
   if (GFXD3D12Device* device = GFXD3D12Device::getInstance())
      device->setTextureSrv(tuNum, mImage.getSrv());
}

//-----------------------------------------------------------------------------
// GFXD3D12CubemapArray
//-----------------------------------------------------------------------------

GFXD3D12CubemapArray::GFXD3D12CubemapArray()
{
   mMipMapLevels = 0;
}

GFXD3D12CubemapArray::~GFXD3D12CubemapArray()
{
   mImage.release();
}

void GFXD3D12CubemapArray::_create(U32 cubemapCount, U32 size, GFXFormat format)
{
   mNumCubemaps = cubemapCount;
   mSize = size;
   mFormat = format;
   if (mMipMapLevels == 0)
      mMipMapLevels = fullMipChain(size);
   mImage.create(format, GFXD3D12Image::ViewCubeArray, size, size, 1, mMipMapLevels, 6 * getMax(cubemapCount, 1U), 0,
                 L"Torque cubemap array");
}

void GFXD3D12CubemapArray::init(GFXCubemapHandle* cubemaps, const U32 cubemapCount)
{
   AssertFatal(cubemaps && cubemaps[0], "GFXD3D12CubemapArray::init - no cubemaps");
   setCubeTexSize(cubemaps);
   _create(cubemapCount, cubemaps[0]->getSize(), cubemaps[0]->getFormat());
   if (!mImage.isValid())
      return;

   for (U32 i = 0; i < cubemapCount; i++)
   {
      GFXD3D12Cubemap* cube = static_cast<GFXD3D12Cubemap*>(cubemaps[i].getPointer());
      if (cube)
         mImage.copyFrom(cube->getImage(), 0, i * 6, 6, mMipMapLevels);
   }
}

void GFXD3D12CubemapArray::init(const U32 cubemapCount, const U32 cubemapFaceSize, const GFXFormat format)
{
   setCubeTexSize(cubemapFaceSize);
   _create(cubemapCount, cubemapFaceSize, format);
}

void GFXD3D12CubemapArray::updateTexture(const GFXCubemapHandle& cubemap, const U32 slot)
{
   GFXD3D12Cubemap* cube = static_cast<GFXD3D12Cubemap*>(cubemap.getPointer());
   if (!cube || slot >= mNumCubemaps)
      return;
   if (mSize != cube->getSize() || mFormat != cube->getFormat() || mMipMapLevels != cube->getMipMapLevels())
   {
      mMipMapLevels = cube->getMipMapLevels();
      _create(mNumCubemaps, cube->getSize(), cube->getFormat());
   }
   mImage.copyFrom(cube->getImage(), 0, slot * 6, 6, mMipMapLevels);
}

void GFXD3D12CubemapArray::copyTo(GFXCubemapArray* pDstCubemap)
{
   GFXD3D12CubemapArray* dst = static_cast<GFXD3D12CubemapArray*>(pDstCubemap);
   if (!dst || !mImage.isValid())
      return;
   if (dst->getSize() != mSize || dst->getFormat() != mFormat || dst->getMipMapLevels() != mMipMapLevels)
      dst->init(mNumCubemaps, mSize, mFormat);
   dst->mImage.copyFrom(mImage, 0, 0, getMin(mImage.getLayers(), dst->mImage.getLayers()), mMipMapLevels);
}

void GFXD3D12CubemapArray::setToTexUnit(U32 tuNum)
{
   if (GFXD3D12Device* device = GFXD3D12Device::getInstance())
      device->setTextureSrv(tuNum, mImage.getSrv());
}

//-----------------------------------------------------------------------------
// GFXD3D12TextureArray
//-----------------------------------------------------------------------------

GFXD3D12TextureArray::GFXD3D12TextureArray()
{
}

GFXD3D12TextureArray::~GFXD3D12TextureArray()
{
   mImage.release();
}

void GFXD3D12TextureArray::init()
{
   // An array view even for one layer: the shaders declare Texture2DArray.
   // The resource starts zeroed, so slots nothing is set into read zero.
   mImage.create(mFormat, GFXD3D12Image::View2DArray, mWidth, mHeight, 1, mMipLevels, mArraySize, 0,
                 L"Torque texture array");
   if (mImage.isValid())
      mMipLevels = mImage.getMipLevels();
}

void GFXD3D12TextureArray::Release()
{
   mImage.release();
   GFXTextureArray::Release();
}

void GFXD3D12TextureArray::_setTexture(const GFXTexHandle& texture, U32 slot)
{
   GFXD3D12TextureObject* tex = static_cast<GFXD3D12TextureObject*>(texture.getPointer());
   if (!tex || !mImage.isValid() || slot >= mImage.getLayers())
      return;
   mImage.copyFrom(tex->getImage(), 0, slot, 1, mMipLevels);
}

void GFXD3D12TextureArray::setToTexUnit(U32 tuNum)
{
   if (GFXD3D12Device* device = GFXD3D12Device::getInstance())
      device->setTextureSrv(tuNum, mImage.getSrv());
}
