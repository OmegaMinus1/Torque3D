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

#ifndef _GFXD3D12PIPELINE_H_
#define _GFXD3D12PIPELINE_H_

// The D3D12 pieces of state blocks and vertex declarations, which pipeline
// state objects are built from. For the backend's .cpp files: it includes
// the D3D12 headers through gfxD3D12Api.h.

#include "gfx/D3D12/gfxD3D12Api.h"
#include "gfx/gfxEnums.h"
#include "core/util/tVector.h"

/// A state block as D3D12 descriptions, made once when the block is.
struct GFXD3D12StateBlockData
{
   D3D12_BLEND_DESC blend;                   ///< RenderTarget[0]; the device copies it to the others
   D3D12_RASTERIZER_DESC raster;
   D3D12_DEPTH_STENCIL_DESC depthStencil;
   D3D12_SAMPLER_DESC samplers[GFX_TEXTURE_STAGE_COUNT];
   U64 samplerKey;                           ///< hash of samplers: blocks with equal keys share a table
   U32 stencilRef;
};

/// A vertex format as input elements, made once per format.
struct GFXD3D12VertexDeclData
{
   Vector<D3D12_INPUT_ELEMENT_DESC> elements;
};

D3D12_PRIMITIVE_TOPOLOGY GFXD3D12Topology(GFXPrimitiveType type);
D3D12_PRIMITIVE_TOPOLOGY_TYPE GFXD3D12TopologyType(GFXPrimitiveType type);
/// Vertices or indices a draw of primitiveCount primitives reads.
U32 GFXD3D12IndexCount(GFXPrimitiveType type, U32 primitiveCount);
/// FNV-1a, for cache keys.
U64 GFXD3D12Hash(U64 hash, const void* data, U32 size);
static const U64 GFXD3D12HashSeed = 14695981039346656037ULL;

#endif // _GFXD3D12PIPELINE_H_
