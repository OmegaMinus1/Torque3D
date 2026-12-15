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

#ifndef _GFXMETALRESOURCES_H_
#define _GFXMETALRESOURCES_H_

#include "gfx/gfxCardProfile.h"
#include "gfx/gfxStateBlock.h"
#include "gfx/gfxOcclusionQuery.h"
#include "gfx/gfxFence.h"
#include "gfx/gfxVertexFormat.h"

/// Card profiler. Milestone 1 (STATUS.md) fills the strings and memory size
/// from the MTLDevice (name, recommendedMaxWorkingSetSize) and answers
/// _queryFormat from its GPU family.
class GFXMetalCardProfiler : public GFXCardProfiler
{
   typedef GFXCardProfiler Parent;

public:
   GFXMetalCardProfiler(const String& adapterName, U32 videoMemoryMB);

   const String& getRendererString() const override { return mRendererString; }
   void init() override;

protected:
   void setupCardCapabilities() override;
   bool _queryCardCap(const String& query, U32& foundResult) override { return false; }
   bool _queryFormat(const GFXFormat fmt, const GFXTextureProfile* profile, bool& inOutAutogenMips) override;

private:
   String mRendererString;
   String mAdapterName;
   U32 mVideoMemoryMB;
};

struct GFXMetalStateBlockNative;

/// State block: its sampler states and depth-stencil states. Blending is
/// part of the render pipeline state (GFXMetalDevice::_getPipeline), and
/// culling, fill mode and depth bias are set on the encoder.
class GFXMetalStateBlock : public GFXStateBlock
{
public:
   explicit GFXMetalStateBlock(const GFXStateBlockDesc& desc);
   ~GFXMetalStateBlock();

   U32 getHashValue() const override { return mHash; }
   const GFXStateBlockDesc& getDesc() const override { return mDesc; }

   void zombify() override {}
   void resurrect() override {}

   /// The Metal states (gfxMetalNative.h).
   GFXMetalStateBlockNative* getNative() const { return mNative; }

private:
   GFXStateBlockDesc mDesc;
   U32 mHash;
   GFXMetalStateBlockNative* mNative;
};

/// Vertex declaration: the format's elements by semantic, matched to the
/// shader's inputs when a pipeline state is made (as on Vulkan).
class GFXMetalVertexDecl : public GFXVertexDecl
{
public:
   struct Element
   {
      String semantic;
      U32 index;
      U32 stream;
      U32 offset;
      GFXDeclType type;
   };

   explicit GFXMetalVertexDecl(const GFXVertexFormat* format);

   Vector<Element> elements;
   U32 streamMask;
   bool instancing;
   U32 id;
};

/// Occlusion query. Reports "not occluded" so nothing is culled by it;
/// milestone 2 backs it with a visibility result buffer
/// (MTLVisibilityResultModeCounting).
class GFXMetalOcclusionQuery : public GFXOcclusionQuery
{
public:
   GFXMetalOcclusionQuery(GFXDevice* device);
   ~GFXMetalOcclusionQuery();

   bool begin() override;
   void end() override;
   OcclusionQueryStatus getStatus(bool block, U32* data = NULL) override;

   const String describeSelf() const override;
   void zombify() override {}
   void resurrect() override {}

private:
   /// Its count in the device's visibility result buffer, or -1.
   S32 mSlot;
   /// The submission its last end() was recorded into; 0 before any.
   U64 mSerial;
   bool mBegun;
};

/// Fence: the submission it was issued in, done when the GPU has finished
/// that.
class GFXMetalFence : public GFXFence
{
public:
   GFXMetalFence(GFXDevice* device) : GFXFence(device), mSerial(0) {}

   void issue() override;
   FenceStatus getStatus() const override;
   void block() override;

   const String describeSelf() const override;
   void zombify() override {}
   void resurrect() override {}

private:
   U64 mSerial;
};

#endif // _GFXMETALRESOURCES_H_
