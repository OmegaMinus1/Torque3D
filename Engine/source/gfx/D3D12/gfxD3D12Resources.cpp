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
#include "gfx/D3D12/gfxD3D12Resources.h"
#include "gfx/D3D12/gfxD3D12Device.h"
#include "gfx/D3D12/gfxD3D12Pipeline.h"
#include "gfx/D3D12/gfxD3D12Utils.h"
#include "gfx/gfxTextureProfile.h"

//-----------------------------------------------------------------------------
// GFXD3D12CardProfiler
//-----------------------------------------------------------------------------

GFXD3D12CardProfiler::GFXD3D12CardProfiler(const String& adapterName, const String& driverVersion, U32 videoMemoryMB)
   : mRendererString("D3D12"),
     mAdapterName(adapterName),
     mDriverVersion(driverVersion),
     mVideoMemoryMB(videoMemoryMB)
{
}

void GFXD3D12CardProfiler::init()
{
   mCardDescription = mAdapterName;
   mChipSet = mAdapterName;
   mVersionString = mDriverVersion.isNotEmpty() ? mDriverVersion : String("unknown");
   mVideoMemory = mVideoMemoryMB;

   Parent::init();
}

void GFXD3D12CardProfiler::setupCardCapabilities()
{
   // D3D12 guarantees 16384 for 2D textures at feature level 11_0 and up.
   setCapability("maxTextureWidth", 16384);
   setCapability("maxTextureHeight", 16384);
   setCapability("maxTextureSize", 16384);
   // D3D12 has no GenerateMips: a bitmap's missing mips are built on the CPU at
   // upload, and a render target's are drawn level by level (generateMips).
   setCapability("autoMipMapLevel", 0);
}

bool GFXD3D12CardProfiler::_queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips)
{
   // Accept every format until CheckFeatureSupport answers for real.
   inOutAutogenMips = false;
   return true;
}

//-----------------------------------------------------------------------------
// Translation (as gfxD3D11EnumTranslate.cpp)
//-----------------------------------------------------------------------------

static D3D12_BLEND toBlend(GFXBlend b)
{
   switch (b)
   {
   case GFXBlendZero:         return D3D12_BLEND_ZERO;
   case GFXBlendOne:          return D3D12_BLEND_ONE;
   case GFXBlendSrcColor:     return D3D12_BLEND_SRC_COLOR;
   case GFXBlendInvSrcColor:  return D3D12_BLEND_INV_SRC_COLOR;
   case GFXBlendSrcAlpha:     return D3D12_BLEND_SRC_ALPHA;
   case GFXBlendInvSrcAlpha:  return D3D12_BLEND_INV_SRC_ALPHA;
   case GFXBlendDestAlpha:    return D3D12_BLEND_DEST_ALPHA;
   case GFXBlendInvDestAlpha: return D3D12_BLEND_INV_DEST_ALPHA;
   case GFXBlendDestColor:    return D3D12_BLEND_DEST_COLOR;
   case GFXBlendInvDestColor: return D3D12_BLEND_INV_DEST_COLOR;
   case GFXBlendSrcAlphaSat:  return D3D12_BLEND_SRC_ALPHA_SAT;
   default:                   return D3D12_BLEND_ONE;
   }
}

/// The alpha factor: colour factors are not allowed there.
static D3D12_BLEND toBlendAlpha(GFXBlend b)
{
   switch (b)
   {
   case GFXBlendSrcColor:     return D3D12_BLEND_SRC_ALPHA;
   case GFXBlendInvSrcColor:  return D3D12_BLEND_INV_SRC_ALPHA;
   case GFXBlendDestColor:    return D3D12_BLEND_DEST_ALPHA;
   case GFXBlendInvDestColor: return D3D12_BLEND_INV_DEST_ALPHA;
   default:                   return toBlend(b);
   }
}

static D3D12_BLEND_OP toBlendOp(GFXBlendOp op)
{
   switch (op)
   {
   case GFXBlendOpSubtract:    return D3D12_BLEND_OP_SUBTRACT;
   case GFXBlendOpRevSubtract: return D3D12_BLEND_OP_REV_SUBTRACT;
   case GFXBlendOpMin:         return D3D12_BLEND_OP_MIN;
   case GFXBlendOpMax:         return D3D12_BLEND_OP_MAX;
   default:                    return D3D12_BLEND_OP_ADD;
   }
}

static D3D12_COMPARISON_FUNC toCmp(GFXCmpFunc f)
{
   switch (f)
   {
   case GFXCmpNever:        return D3D12_COMPARISON_FUNC_NEVER;
   case GFXCmpLess:         return D3D12_COMPARISON_FUNC_LESS;
   case GFXCmpEqual:        return D3D12_COMPARISON_FUNC_EQUAL;
   case GFXCmpLessEqual:    return D3D12_COMPARISON_FUNC_LESS_EQUAL;
   case GFXCmpGreater:      return D3D12_COMPARISON_FUNC_GREATER;
   case GFXCmpNotEqual:     return D3D12_COMPARISON_FUNC_NOT_EQUAL;
   case GFXCmpGreaterEqual: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
   default:                 return D3D12_COMPARISON_FUNC_ALWAYS;
   }
}

static D3D12_STENCIL_OP toStencilOp(GFXStencilOp op)
{
   switch (op)
   {
   case GFXStencilOpZero:    return D3D12_STENCIL_OP_ZERO;
   case GFXStencilOpReplace: return D3D12_STENCIL_OP_REPLACE;
   case GFXStencilOpIncrSat: return D3D12_STENCIL_OP_INCR_SAT;
   case GFXStencilOpDecrSat: return D3D12_STENCIL_OP_DECR_SAT;
   case GFXStencilOpInvert:  return D3D12_STENCIL_OP_INVERT;
   case GFXStencilOpIncr:    return D3D12_STENCIL_OP_INCR;
   case GFXStencilOpDecr:    return D3D12_STENCIL_OP_DECR;
   default:                  return D3D12_STENCIL_OP_KEEP;
   }
}

static D3D12_TEXTURE_ADDRESS_MODE toAddress(GFXTextureAddressMode m)
{
   switch (m)
   {
   case GFXAddressMirror:     return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
   case GFXAddressClamp:      return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
   case GFXAddressBorder:     return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
   case GFXAddressMirrorOnce: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
   default:                   return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
   }
}

static D3D12_FILTER toFilter(const GFXSamplerStateDesc& s)
{
   // As D3D11: point/linear per stage, anisotropic for anything else, with
   // comparison when the sampler has a compare function.
   const bool cmp = s.samplerFunc != GFXCmpNever;
   const bool magLinear = s.magFilter == GFXTextureFilterLinear;
   const bool minLinear = s.minFilter == GFXTextureFilterLinear;
   const bool mipLinear = s.mipFilter == GFXTextureFilterLinear;
   const bool known = (s.magFilter == GFXTextureFilterPoint || magLinear) &&
                      (s.minFilter == GFXTextureFilterPoint || minLinear) &&
                      (s.mipFilter == GFXTextureFilterPoint || mipLinear);
   if (!known)
      return cmp ? D3D12_FILTER_COMPARISON_ANISOTROPIC : D3D12_FILTER_ANISOTROPIC;
   const D3D12_FILTER_TYPE minT = minLinear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
   const D3D12_FILTER_TYPE magT = magLinear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
   const D3D12_FILTER_TYPE mipT = mipLinear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
   return D3D12_ENCODE_BASIC_FILTER(minT, magT, mipT, cmp ? D3D12_FILTER_REDUCTION_TYPE_COMPARISON
                                                          : D3D12_FILTER_REDUCTION_TYPE_STANDARD);
}

D3D12_PRIMITIVE_TOPOLOGY GFXD3D12Topology(GFXPrimitiveType type)
{
   switch (type)
   {
   case GFXPointList:     return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
   case GFXLineList:      return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
   case GFXLineStrip:     return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
   case GFXTriangleStrip: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
   default:               return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
   }
}

D3D12_PRIMITIVE_TOPOLOGY_TYPE GFXD3D12TopologyType(GFXPrimitiveType type)
{
   switch (type)
   {
   case GFXPointList: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
   case GFXLineList:
   case GFXLineStrip: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
   default:           return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
   }
}

U32 GFXD3D12IndexCount(GFXPrimitiveType type, U32 primitiveCount)
{
   switch (type)
   {
   case GFXPointList:     return primitiveCount;
   case GFXLineList:      return primitiveCount * 2;
   case GFXLineStrip:     return primitiveCount + 1;
   case GFXTriangleStrip: return primitiveCount + 2;
   default:               return primitiveCount * 3;
   }
}

U64 GFXD3D12Hash(U64 hash, const void* data, U32 size)
{
   const U8* bytes = (const U8*)data;
   for (U32 i = 0; i < size; i++)
   {
      hash ^= bytes[i];
      hash *= 1099511628211ULL;
   }
   return hash;
}

//-----------------------------------------------------------------------------
// GFXD3D12StateBlock
//-----------------------------------------------------------------------------

GFXD3D12StateBlock::GFXD3D12StateBlock(const GFXStateBlockDesc& desc)
   : mSamplerTable(U32_MAX),
     mSamplerGeneration(U32_MAX),
     mDesc(desc),
     mHash(desc.getHashValue()),
     mData(new GFXD3D12StateBlockData)
{
   GFXD3D12StateBlockData& d = *mData;
   dMemset(&d, 0, sizeof(d));

   // Blend, as D3D11 (gfxD3D11StateBlock.cpp)
   D3D12_RENDER_TARGET_BLEND_DESC& rt = d.blend.RenderTarget[0];
   rt.BlendEnable = mDesc.blendEnable;
   rt.BlendOp = toBlendOp(mDesc.blendOp);
   rt.SrcBlend = toBlend(mDesc.blendSrc);
   rt.DestBlend = toBlend(mDesc.blendDest);
   if (mDesc.separateAlphaBlendEnable)
   {
      rt.BlendOpAlpha = toBlendOp(mDesc.separateAlphaBlendOp);
      rt.SrcBlendAlpha = toBlendAlpha(mDesc.separateAlphaBlendSrc);
      rt.DestBlendAlpha = toBlendAlpha(mDesc.separateAlphaBlendDest);
   }
   else
   {
      rt.BlendOpAlpha = rt.BlendOp;
      rt.SrcBlendAlpha = toBlendAlpha(mDesc.blendSrc);
      rt.DestBlendAlpha = toBlendAlpha(mDesc.blendDest);
   }
   rt.LogicOp = D3D12_LOGIC_OP_NOOP;
   rt.RenderTargetWriteMask = (mDesc.colorWriteRed ? D3D12_COLOR_WRITE_ENABLE_RED : 0) |
                              (mDesc.colorWriteGreen ? D3D12_COLOR_WRITE_ENABLE_GREEN : 0) |
                              (mDesc.colorWriteBlue ? D3D12_COLOR_WRITE_ENABLE_BLUE : 0) |
                              (mDesc.colorWriteAlpha ? D3D12_COLOR_WRITE_ENABLE_ALPHA : 0);

   // Depth and stencil
   d.depthStencil.DepthEnable = mDesc.zEnable;
   d.depthStencil.DepthWriteMask = mDesc.zWriteEnable ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
   d.depthStencil.DepthFunc = toCmp(mDesc.zFunc);
   d.depthStencil.StencilEnable = mDesc.stencilEnable;
   d.depthStencil.StencilReadMask = (UINT8)mDesc.stencilMask;
   d.depthStencil.StencilWriteMask = (UINT8)mDesc.stencilWriteMask;
   d.depthStencil.FrontFace.StencilFunc = toCmp(mDesc.stencilFunc);
   d.depthStencil.FrontFace.StencilFailOp = toStencilOp(mDesc.stencilFailOp);
   d.depthStencil.FrontFace.StencilDepthFailOp = toStencilOp(mDesc.stencilZFailOp);
   d.depthStencil.FrontFace.StencilPassOp = toStencilOp(mDesc.stencilPassOp);
   if (mDesc.stencilEnable)
      d.depthStencil.BackFace = d.depthStencil.FrontFace;
   else
   {
      d.depthStencil.BackFace.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS;
      d.depthStencil.BackFace.StencilFailOp = D3D12_STENCIL_OP_KEEP;
      d.depthStencil.BackFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
      d.depthStencil.BackFace.StencilPassOp = D3D12_STENCIL_OP_KEEP;
   }
   d.stencilRef = mDesc.stencilRef;

   // Rasterizer. GFXCullCW culls front faces, as on D3D11.
   d.raster.FillMode = mDesc.fillMode == GFXFillWireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
   d.raster.CullMode = mDesc.cullMode == GFXCullCW    ? D3D12_CULL_MODE_FRONT
                     : mDesc.cullMode == GFXCullCCW   ? D3D12_CULL_MODE_BACK
                                                      : D3D12_CULL_MODE_NONE;
   d.raster.FrontCounterClockwise = FALSE;
   d.raster.DepthBias = (INT)(mDesc.zBias * (F32)((1 << 24) - 1));   // assumes 24-bit depth, as D3D11
   d.raster.DepthBiasClamp = 0.0f;
   d.raster.SlopeScaledDepthBias = mDesc.zSlopeBias;
   d.raster.DepthClipEnable = mDesc.zEnable;
   d.raster.MultisampleEnable = FALSE;
   d.raster.AntialiasedLineEnable = FALSE;
   d.raster.ForcedSampleCount = 0;
   d.raster.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

   // Samplers
   for (U32 i = 0; i < GFX_TEXTURE_STAGE_COUNT; i++)
   {
      const GFXSamplerStateDesc& s = mDesc.samplers[i];
      D3D12_SAMPLER_DESC& sd = d.samplers[i];
      sd.Filter = toFilter(s);
      sd.AddressU = toAddress(s.addressModeU);
      sd.AddressV = toAddress(s.addressModeV);
      sd.AddressW = toAddress(s.addressModeW);
      sd.MipLODBias = s.mipLODBias;
      sd.MaxAnisotropy = mClamp(s.maxAnisotropy, 1, 16);
      sd.ComparisonFunc = toCmp(s.samplerFunc);
      const LinearColorF bc = LinearColorF(s.borderColor);
      sd.BorderColor[0] = bc.red;
      sd.BorderColor[1] = bc.green;
      sd.BorderColor[2] = bc.blue;
      sd.BorderColor[3] = bc.alpha;
      sd.MinLOD = 0.0f;
      sd.MaxLOD = D3D12_FLOAT32_MAX;
   }
   d.samplerKey = GFXD3D12Hash(GFXD3D12HashSeed, d.samplers, sizeof(d.samplers));
}

GFXD3D12StateBlock::~GFXD3D12StateBlock()
{
   delete mData;
}

//-----------------------------------------------------------------------------
// GFXD3D12VertexDecl
//-----------------------------------------------------------------------------

static DXGI_FORMAT toDeclFormat(GFXDeclType type)
{
   switch (type)
   {
   case GFXDeclType_Float:  return DXGI_FORMAT_R32_FLOAT;
   case GFXDeclType_Float2: return DXGI_FORMAT_R32G32_FLOAT;
   case GFXDeclType_Float3: return DXGI_FORMAT_R32G32B32_FLOAT;
   case GFXDeclType_Float4: return DXGI_FORMAT_R32G32B32A32_FLOAT;
   case GFXDeclType_Color:  return DXGI_FORMAT_R8G8B8A8_UNORM;   // RGBA swizzle
   case GFXDeclType_UByte4: return DXGI_FORMAT_R8G8B8A8_UINT;
   default:                 return DXGI_FORMAT_UNKNOWN;
   }
}

static U32 sNextDeclId = 1;

GFXD3D12VertexDecl::GFXD3D12VertexDecl(const GFXVertexFormat* format)
   : mData(new GFXD3D12VertexDeclData),
     mId(sNextDeclId++)
{
   // As D3D11's allocVertexDecl: elements packed per stream in order, the
   // instance data on stream 1 when the format has instancing.
   for (U32 i = 0; i < format->getElementCount(); i++)
   {
      const GFXVertexElement& element = format->getElement(i);
      D3D12_INPUT_ELEMENT_DESC e = {};
      e.InputSlot = element.getStreamIndex();
      e.AlignedByteOffset = D3D12_APPEND_ALIGNED_ELEMENT;
      e.Format = toDeclFormat(element.getType());
      if (format->hasInstancing() && e.InputSlot == 1)
      {
         e.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
         e.InstanceDataStepRate = 1;
      }
      else
      {
         e.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
         e.InstanceDataStepRate = 0;
      }

      e.SemanticIndex = 0;
      if (element.isSemantic(GFXSemantic::POSITION))
         e.SemanticName = "POSITION";
      else if (element.isSemantic(GFXSemantic::NORMAL))
         e.SemanticName = "NORMAL";
      else if (element.isSemantic(GFXSemantic::COLOR))
         e.SemanticName = "COLOR";
      else if (element.isSemantic(GFXSemantic::TANGENT))
         e.SemanticName = "TANGENT";
      else if (element.isSemantic(GFXSemantic::BINORMAL))
         e.SemanticName = "BINORMAL";
      else if (element.isSemantic(GFXSemantic::BLENDWEIGHT))
      {
         e.SemanticName = "BLENDWEIGHT";
         e.SemanticIndex = element.getSemanticIndex();
      }
      else if (element.isSemantic(GFXSemantic::BLENDINDICES))
      {
         e.SemanticName = "BLENDINDICES";
         e.SemanticIndex = element.getSemanticIndex();
      }
      else
      {
         // Everything else is a texture coordinate.
         e.SemanticName = "TEXCOORD";
         e.SemanticIndex = element.getSemanticIndex();
      }
      mData->elements.push_back(e);
   }
}

GFXD3D12VertexDecl::~GFXD3D12VertexDecl()
{
   delete mData;
}

//-----------------------------------------------------------------------------
// GFXD3D12OcclusionQuery
//-----------------------------------------------------------------------------

GFXD3D12OcclusionQuery* GFXD3D12OcclusionQuery::smActive = NULL;

GFXD3D12OcclusionQuery::GFXD3D12OcclusionQuery(GFXDevice* device)
   : GFXOcclusionQuery(device),
     mHeap(NULL),
     mReadback(NULL),
     mLatest(-1),
     mActive(-1)
{
   for (U32 i = 0; i < SlotCount; i++)
      mSlotFence[i] = 0;
}

GFXD3D12OcclusionQuery::~GFXD3D12OcclusionQuery()
{
   if (smActive == this)
      endActive();
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (device)
   {
      // The GPU may still be writing them.
      if (mHeap)
         device->releaseLater(mHeap);
      if (mReadback)
         device->releaseLater(mReadback);
   }
   else
   {
      if (mHeap)
         mHeap->Release();
      if (mReadback)
         mReadback->Release();
   }
}

bool GFXD3D12OcclusionQuery::_create()
{
   if (mHeap)
      return true;
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || !device->getD3DDevice())
      return false;

   D3D12_QUERY_HEAP_DESC heapDesc = {};
   heapDesc.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION;
   heapDesc.Count = SlotCount;
   if (!D3D12_CHECK(device->getD3DDevice()->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&mHeap))))
   {
      mHeap = NULL;
      return false;
   }

   D3D12_HEAP_PROPERTIES heap = {};
   heap.Type = D3D12_HEAP_TYPE_READBACK;
   D3D12_RESOURCE_DESC desc = {};
   desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width = SlotCount * sizeof(U64);
   desc.Height = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if (!D3D12_CHECK(device->getD3DDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                                    D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                                    IID_PPV_ARGS(&mReadback))))
   {
      mReadback = NULL;
      mHeap->Release();
      mHeap = NULL;
      return false;
   }
   return true;
}

bool GFXD3D12OcclusionQuery::begin()
{
   if (GFXDevice::getDisableOcclusionQuery())
      return true;
   if (mActive >= 0)
      return true;
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device || !device->isCommandListOpen() || !_create())
      return true;

   endActive();

   // The oldest slot that isn't the newest result.
   S32 slot = -1;
   for (S32 i = 0; i < SlotCount; i++)
   {
      if (i == mLatest)
         continue;
      if (slot < 0 || mSlotFence[i] < mSlotFence[slot])
         slot = i;
   }

   device->getCommandList()->BeginQuery(mHeap, D3D12_QUERY_TYPE_OCCLUSION, slot);
   mSlotFence[slot] = device->getRecordingFenceValue();
   mActive = slot;
   smActive = this;
   return true;
}

void GFXD3D12OcclusionQuery::end()
{
   if (smActive == this)
      endActive();
}

void GFXD3D12OcclusionQuery::endActive()
{
   GFXD3D12OcclusionQuery* query = smActive;
   smActive = NULL;
   if (!query || query->mActive < 0)
      return;
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   const U32 slot = (U32)query->mActive;
   query->mActive = -1;
   if (!device || !device->isCommandListOpen())
   {
      query->mSlotFence[slot] = 0;
      return;
   }
   ID3D12GraphicsCommandList* list = device->getCommandList();
   list->EndQuery(query->mHeap, D3D12_QUERY_TYPE_OCCLUSION, slot);
   list->ResolveQueryData(query->mHeap, D3D12_QUERY_TYPE_OCCLUSION, slot, 1, query->mReadback,
                          slot * sizeof(U64));
   // The list that holds the end is the one that signals this value.
   query->mSlotFence[slot] = device->getRecordingFenceValue();
   query->mLatest = (S32)slot;
}

GFXOcclusionQuery::OcclusionQueryStatus GFXD3D12OcclusionQuery::getStatus(bool block, U32* data)
{
   if (GFXDevice::getDisableOcclusionQuery())
      return NotOccluded;
   if (!mHeap || mLatest < 0)
      return Unset;
   GFXD3D12Device* device = GFXD3D12Device::getInstance();
   if (!device)
      return Error;
   const U64 completed = device->getCompletedFenceValue();

   S32 slot = mLatest;
   if (block)
   {
      // As on Vulkan: the newest result the GPU has finished rather than a
      // wait for the frame in flight (the shadow pass asks every frame).
      slot = -1;
      for (S32 i = 0; i < SlotCount; i++)
         if (i != mActive && mSlotFence[i] != 0 && mSlotFence[i] <= completed &&
             (slot < 0 || mSlotFence[i] > mSlotFence[slot]))
            slot = i;
      if (slot < 0)
         return NotOccluded;
   }
   else if (mSlotFence[slot] > completed)
      return Waiting;

   U64* samples = NULL;
   D3D12_RANGE read = { slot * sizeof(U64), (slot + 1) * sizeof(U64) };
   if (FAILED(mReadback->Map(0, &read, (void**)&samples)) || !samples)
      return Error;
   const U64 count = samples[slot];
   D3D12_RANGE written = { 0, 0 };
   mReadback->Unmap(0, &written);

   if (data)
      *data = (U32)std::min<U64>(count, 0xFFFFFFFFull);
   return count > 0 ? NotOccluded : Occluded;
}

const String GFXD3D12OcclusionQuery::describeSelf() const
{
   return String::ToString("D3D12 occlusion query, latest slot %d", mLatest);
}
//-----------------------------------------------------------------------------
// GFXD3D12Fence
//-----------------------------------------------------------------------------

const String GFXD3D12Fence::describeSelf() const
{
   return String("D3D12 fence (skeleton)");
}
