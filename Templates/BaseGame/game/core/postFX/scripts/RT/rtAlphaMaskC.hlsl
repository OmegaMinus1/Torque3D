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

// Bakes an alpha-tested material's cut-out into a bit mask (RTSceneManager's
// alpha masks), so ray queries test one bit instead of sampling the texture:
// one thread a 32-bit word, each bit a cell of a maskSize grid over the
// diffuse texture's top mip, set where any texel in the cell reaches the
// threshold. Not the cell's average: a leaf's tip a texel or two wide would
// fall under the threshold and the leaves end short, cut along a row. Rows
// run along u; the mask wraps as the texture does.

Texture2D diffuseTex : register(t0);
SamplerState diffuseSampler : register(s0);

uniform uint2 maskAddress;   // where the mask goes (device address, low and high)
uniform int2 maskSize;       // cells across and down, powers of two
uniform float maskThreshold; // texture alpha that passes (alphaRef over the base colour's alpha)
uniform float maskMip;       // the texture mip read (the top: lower ones blur the cut-out)

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint words = (uint)(maskSize.x * maskSize.y) / 32;
   if (id.x >= words)
      return;
   uint texW, texH, mips;
   diffuseTex.GetDimensions((uint)maskMip, texW, texH, mips);
   // The texels a cell covers (a texture smaller than the mask repeats),
   // at most 4 x 4 of them read.
   const uint2 cell = max(uint2(texW, texH) / uint2(maskSize), 1u);
   const uint2 step = max(cell / 4u, 1u);
   uint bits = 0;
   for (uint b = 0; b < 32; b++)
   {
      const uint texel = id.x * 32 + b;
      const uint2 origin = uint2(texel % (uint)maskSize.x, texel / (uint)maskSize.x) * cell;
      bool pass = false;
      for (uint y = 0; y < cell.y && !pass; y += step.y)
         for (uint x = 0; x < cell.x && !pass; x += step.x)
            pass = diffuseTex.Load(int3((origin + uint2(x, y)) % uint2(texW, texH), (int)maskMip)).a >= maskThreshold;
      if (pass)
         bits |= 1u << b;
   }
   vk::RawBufferStore<uint>((uint64_t(maskAddress.y) << 32 | maskAddress.x) + uint64_t(id.x) * 4, bits, 4);
}
