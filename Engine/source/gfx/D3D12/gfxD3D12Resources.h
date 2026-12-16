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

#ifndef _GFXD3D12RESOURCES_H_
#define _GFXD3D12RESOURCES_H_

#include "gfx/gfxCardProfile.h"
#include "gfx/gfxStateBlock.h"
#include "gfx/gfxOcclusionQuery.h"
#include "gfx/gfxFence.h"
#include "gfx/gfxVertexFormat.h"

/// Card profiler. Milestone 1 (STATUS.md) fills the strings and memory size
/// from DXGI_ADAPTER_DESC1 and answers _queryFormat with
/// CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT).
class GFXD3D12CardProfiler : public GFXCardProfiler
{
   typedef GFXCardProfiler Parent;

public:
   GFXD3D12CardProfiler(const String& adapterName);

   const String& getRendererString() const override { return mRendererString; }
   void init() override;

protected:
   void setupCardCapabilities() override;
   bool _queryCardCap(const String& query, U32& foundResult) override { return false; }
   bool _queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips) override;

private:
   String mRendererString;
   String mAdapterName;
};

struct GFXD3D12StateBlockData;   // gfxD3D12Pipeline.h
struct GFXD3D12VertexDeclData;

/// State block: its blend, rasterizer, depth-stencil and sampler
/// descriptions (GFXD3D12StateBlockData), which pipeline states and sampler
/// tables are made from.
class GFXD3D12StateBlock : public GFXStateBlock
{
public:
   explicit GFXD3D12StateBlock(const GFXStateBlockDesc& desc);
   ~GFXD3D12StateBlock();

   U32 getHashValue() const override { return mHash; }
   const GFXStateBlockDesc& getDesc() const override { return mDesc; }
   const GFXD3D12StateBlockData& getData() const { return *mData; }

   void zombify() override {}
   void resurrect() override {}

   /// The device's sampler table for these samplers, valid while the
   /// sampler heap generation matches.
   U32 mSamplerTable;
   U32 mSamplerGeneration;

private:
   GFXStateBlockDesc mDesc;
   U32 mHash;
   GFXD3D12StateBlockData* mData;
};

/// Vertex declaration: the format's input elements, with a number that
/// names it in pipeline cache keys.
class GFXD3D12VertexDecl : public GFXVertexDecl
{
public:
   explicit GFXD3D12VertexDecl(const GFXVertexFormat* format);
   ~GFXD3D12VertexDecl();
   const GFXD3D12VertexDeclData& getData() const { return *mData; }
   U32 getId() const { return mId; }

private:
   GFXD3D12VertexDeclData* mData;
   U32 mId;
};

/// Occlusion query. Reports "not occluded" so nothing is culled by it;
/// milestone 2 backs it with a D3D12_QUERY_HEAP_TYPE_OCCLUSION heap.
class GFXD3D12OcclusionQuery : public GFXOcclusionQuery
{
public:
   GFXD3D12OcclusionQuery(GFXDevice* device);

   bool begin() override;
   void end() override;
   OcclusionQueryStatus getStatus(bool block, U32* data = NULL) override;

   const String describeSelf() const override;
   void zombify() override {}
   void resurrect() override {}
};

/// Fence. Always reports "processed"; milestone 1 backs it with an
/// ID3D12Fence value signalled on the direct queue.
class GFXD3D12Fence : public GFXFence
{
public:
   GFXD3D12Fence(GFXDevice* device) : GFXFence(device), mIssued(false) {}

   void issue() override { mIssued = true; }
   FenceStatus getStatus() const override { return mIssued ? Processed : Unset; }
   void block() override {}

   const String describeSelf() const override;
   void zombify() override {}
   void resurrect() override {}

private:
   bool mIssued;
};

#endif // _GFXD3D12RESOURCES_H_
