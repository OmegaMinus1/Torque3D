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
// one thread a 32-bit word, each bit a texel of a maskSize grid over the
// diffuse texture, set where its alpha reaches the threshold. Rows run
// along u; the mask wraps as the texture does.

Texture2D diffuseTex : register(t0);
SamplerState diffuseSampler : register(s0);

uniform uint2 maskAddress;   // where the mask goes (device address, low and high)
uniform int2 maskSize;       // texels across and down, powers of two
uniform float maskThreshold; // texture alpha that passes (alphaRef over the base colour's alpha)
uniform float maskMip;       // the texture mip sampled (the top: lower ones blur the cut-out)

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   const uint words = (uint)(maskSize.x * maskSize.y) / 32;
   if (id.x >= words)
      return;
   uint bits = 0;
   for (uint b = 0; b < 32; b++)
   {
      const uint texel = id.x * 32 + b;
      const float2 uv = (float2(texel % (uint)maskSize.x, texel / (uint)maskSize.x) + 0.5) / float2(maskSize);
      if (diffuseTex.SampleLevel(diffuseSampler, uv, maskMip).a >= maskThreshold)
         bits |= 1u << b;
   }
   vk::RawBufferStore<uint>((uint64_t(maskAddress.y) << 32 | maskAddress.x) + uint64_t(id.x) * 4, bits, 4);
}
